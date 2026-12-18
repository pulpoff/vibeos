/* The GPU (info-gpu.h) */
#include "info-gpu.h"
#include "info-socdb.h"
#include "info-sysfs.h"

#include <stdlib.h>
#include <string.h>

void
info_gpu_free (InfoGpu *gpu)
{
  if (!gpu)
    return;
  g_free (gpu->driver);
  g_free (gpu->device);
  g_free (gpu->card);
  g_free (gpu->devfreq);
  g_free (gpu->governor);
  g_free (gpu);
}

static char *
basename_of_link (const char *path)
{
  g_autofree char *target = info_link (path);

  return target ? g_path_get_basename (target) : NULL;
}

/* the DRM card that renders: a GPU's driver, with a render node */
static void
find_card (InfoGpu *gpu)
{
  g_autoptr(GPtrArray) cards = info_dir ("/sys/class/drm", "card");
  int best = 0;

  for (guint i = 0; i < cards->len; i++)
    {
      const char *name = g_ptr_array_index (cards, i);
      g_autofree char *dir = NULL, *device_link = NULL, *driver_link = NULL, *drm = NULL, *driver = NULL;
      g_autoptr(GPtrArray) nodes = NULL;
      int score;

      if (strchr (name, '-'))
        continue;   /* a connector, card1-DSI-2 */
      dir = g_strdup_printf ("/sys/class/drm/%s", name);
      device_link = g_strdup_printf ("%s/device", dir);
      driver_link = g_strdup_printf ("%s/device/driver", dir);
      drm = g_strdup_printf ("%s/device/drm", dir);
      driver = basename_of_link (driver_link);
      nodes = info_dir (drm, "renderD");
      score = (info_socdb_gpu_vendor (driver) ? 2 : 0) + (nodes->len ? 1 : 0);
      if (score > best)
        {
          best = score;
          g_free (gpu->driver);
          g_free (gpu->card);
          g_free (gpu->device);
          gpu->driver = g_steal_pointer (&driver);
          gpu->card = g_steal_pointer (&dir);
          gpu->device = info_link (device_link);
        }
    }
}

static void
find_devfreq (InfoGpu *gpu)
{
  g_autoptr(GPtrArray) all = info_dir ("/sys/class/devfreq", NULL);
  g_autofree char *base = gpu->device ? g_path_get_basename (gpu->device) : NULL;
  const char *fallback = NULL;

  for (guint i = 0; i < all->len; i++)
    {
      const char *name = g_ptr_array_index (all, i);
      g_autofree char *path = g_strdup_printf ("/sys/class/devfreq/%s", name);
      g_autofree char *target = info_link (path);
      g_autofree char *lower = g_ascii_strdown (name, -1);

      /* the GPU's own: under its device, or named after it */
      if ((gpu->device && target && g_str_has_prefix (target, gpu->device)
           && target[strlen (gpu->device)] == '/')
          || (base && !strcmp (name, base)))
        {
          gpu->devfreq = g_steal_pointer (&path);
          return;
        }
      if (!fallback && (strstr (lower, "gpu") || strstr (lower, "kgsl") || strstr (lower, "mali")
                        || strstr (lower, "g3d")))
        fallback = name;
    }
  if (fallback)
    gpu->devfreq = g_strdup_printf ("/sys/class/devfreq/%s", fallback);
}

InfoGpu *
info_gpu_read (void)
{
  InfoGpu *gpu = g_new0 (InfoGpu, 1);

  find_card (gpu);
  /* Android-style kernels: Qualcomm's kgsl, Arm's Mali kbase */
  if (!gpu->driver && info_exists ("/sys/class/kgsl/kgsl-3d0"))
    {
      gpu->driver = g_strdup ("kgsl-3d");
      gpu->device = g_strdup ("/sys/class/kgsl/kgsl-3d0");
      if (info_exists ("/sys/class/kgsl/kgsl-3d0/devfreq"))
        gpu->devfreq = g_strdup ("/sys/class/kgsl/kgsl-3d0/devfreq");
    }
  if (!gpu->driver && info_exists ("/sys/class/misc/mali0"))
    {
      gpu->driver = g_strdup ("mali");
      gpu->device = info_link ("/sys/class/misc/mali0/device");
    }
  if (!gpu->devfreq)
    find_devfreq (gpu);
  info_gpu_refresh (gpu);
  return gpu;
}

static gboolean
readf_int (gint64 *value, const char *dir, const char *file)
{
  return dir && info_read_intf (value, "%s/%s", dir, file);
}

/* amdgpu's pp_dpm_sclk: "0: 500Mhz", "1: 1800Mhz *" */
static void
amd_clocks (InfoGpu *gpu, const char *text)
{
  g_auto(GStrv) lines = g_strsplit (text, "\n", -1);

  for (guint i = 0; lines[i]; i++)
    {
      const char *colon = strchr (lines[i], ':');
      gint64 hz;

      if (!colon)
        continue;
      hz = g_ascii_strtoll (colon + 1, NULL, 10) * 1000000;
      if (hz <= 0)
        continue;
      if (gpu->min_hz < 0 || hz < gpu->min_hz)
        gpu->min_hz = hz;
      gpu->max_hz = MAX (gpu->max_hz, hz);
      if (strchr (lines[i], '*'))
        gpu->cur_hz = hz;
    }
}

void
info_gpu_refresh (InfoGpu *gpu)
{
  g_autofree char *device = gpu->card ? g_strdup_printf ("%s/device", gpu->card) : NULL;
  gint64 v;

  gpu->cur_hz = gpu->min_hz = gpu->max_hz = -1;
  gpu->load = -1;
  g_clear_pointer (&gpu->governor, g_free);
  if (!gpu->driver)
    return;

  if (gpu->devfreq)
    {
      readf_int (&gpu->cur_hz, gpu->devfreq, "cur_freq");
      readf_int (&gpu->min_hz, gpu->devfreq, "min_freq");
      readf_int (&gpu->max_hz, gpu->devfreq, "max_freq");
      gpu->governor = info_readf ("%s/governor", gpu->devfreq);
      /* some vendor kernels say the load: "23@156000000Hz" or "23" */
      if (readf_int (&v, gpu->devfreq, "load") || readf_int (&v, gpu->devfreq, "gpu_load"))
        gpu->load = (int) CLAMP (v, 0, 100);
    }

  if (!strcmp (gpu->driver, "i915"))
    {
      if (readf_int (&v, gpu->card, "gt_cur_freq_mhz") || readf_int (&v, gpu->card, "gt_act_freq_mhz"))
        gpu->cur_hz = v * 1000000;
      if (readf_int (&v, gpu->card, "gt_RPn_freq_mhz") || readf_int (&v, gpu->card, "gt_min_freq_mhz"))
        gpu->min_hz = v * 1000000;
      if (readf_int (&v, gpu->card, "gt_RP0_freq_mhz") || readf_int (&v, gpu->card, "gt_max_freq_mhz"))
        gpu->max_hz = v * 1000000;
    }
  else if (!strcmp (gpu->driver, "xe"))
    {
      g_autofree char *freq = g_strdup_printf ("%s/tile0/gt0/freq0", device);

      if (readf_int (&v, freq, "cur_freq") || readf_int (&v, freq, "act_freq"))
        gpu->cur_hz = v * 1000000;
      if (readf_int (&v, freq, "rpn_freq"))
        gpu->min_hz = v * 1000000;
      if (readf_int (&v, freq, "rp0_freq"))
        gpu->max_hz = v * 1000000;
    }
  else if (!strcmp (gpu->driver, "amdgpu"))
    {
      g_autofree char *path = g_strdup_printf ("%s/pp_dpm_sclk", device);
      g_autofree char *text = info_read (path);

      if (text)
        amd_clocks (gpu, text);
      if (readf_int (&v, device, "gpu_busy_percent"))
        gpu->load = (int) CLAMP (v, 0, 100);
    }
  else if (!strcmp (gpu->driver, "kgsl-3d"))
    {
      if (readf_int (&v, gpu->device, "gpuclk"))
        gpu->cur_hz = v;
      if (readf_int (&v, gpu->device, "max_gpuclk"))
        gpu->max_hz = v;
      if (readf_int (&v, gpu->device, "gpu_busy_percentage"))
        gpu->load = (int) CLAMP (v, 0, 100);
    }
  else if (!strcmp (gpu->driver, "mali"))
    {
      /* Samsung's and others' Mali kernels: /sys/kernel/gpu, clocks in MHz */
      if (gpu->cur_hz < 0 && info_read_int ("/sys/kernel/gpu/gpu_clock", &v))
        gpu->cur_hz = v * 1000000;
      if (gpu->max_hz < 0 && info_read_int ("/sys/kernel/gpu/gpu_max_clock", &v))
        gpu->max_hz = v * 1000000;
      if (gpu->min_hz < 0 && info_read_int ("/sys/kernel/gpu/gpu_min_clock", &v))
        gpu->min_hz = v * 1000000;
      if (info_read_int ("/sys/kernel/gpu/gpu_busy", &v) || readf_int (&v, gpu->device, "utilization"))
        gpu->load = (int) CLAMP (v, 0, 100);
    }
}
