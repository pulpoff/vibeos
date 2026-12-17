/* The Device and System tabs (info-tabs.h): what the device is (its device tree's model and compatibles on a phone,
 * DMI on a computer), its screen (the monitor the window is on), memory and storage; then VibeOS, Debian, the
 * kernel, the firmware, OpenGL, administrator access and the uptime. */
#include "info-format.h"
#include "info-socdb.h"
#include "info-sysfs.h"
#include "info-tabs.h"

#include <glib/gi18n.h>
#include <grp.h>
#include <math.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

/* ---- Device ---------------------------------------------------------------------------------------------------- */

/* what DMI says when a maker left the field to fill */
static char *
dmi (const char *field)
{
  static const char *const placeholders[] = {
    "To Be Filled By O.E.M.", "To be filled by O.E.M.", "Default string", "System manufacturer",
    "System Product Name", "System Version", "Not Specified", "Not Applicable", "None", "0123456789", "Type1ProductConfigId",
    "Base Board Product Name", "Base Board Manufacturer", "x.x", NULL,
  };
  g_autofree char *path = g_strdup_printf ("/sys/class/dmi/id/%s", field);
  char *value = info_read_line (path);

  if (value && g_strv_contains (placeholders, value))
    g_clear_pointer (&value, g_free);
  return value;
}

static const char *
chassis (gint64 type)
{
  switch (type)
    {
    case 3: case 4: case 6: case 7: return _("Desktop");
    case 8: case 9: case 10: case 14: return _("Laptop");
    case 13: return _("All-in-one");
    case 30: return _("Tablet");
    case 31: case 32: return _("Convertible");
    case 35: case 36: return _("Mini PC");
    case 17: case 23: case 28: return _("Server");
    default: return NULL;
    }
}

/* the maker behind a compatible's prefix: "samsung,beyond0lte" -> "Samsung" */
static char *
maker_of (const char *compatible)
{
  const char *comma = compatible ? strchr (compatible, ',') : NULL;
  g_autofree char *prefix = NULL;
  const char *name;

  if (!comma)
    return NULL;
  prefix = g_strndup (compatible, comma - compatible);
  name = info_socdb_vendor (prefix);
  return g_strdup (name ? name : prefix);
}

static void
storage_rows (InfoTable *t, const char *id, const char *total_label, const char *free_label, const char *path)
{
  g_autofree char *full = info_path (path);
  struct statvfs fs;
  guint64 total, avail;
  g_autofree char *total_text = NULL, *avail_text = NULL;

  if (statvfs (full, &fs) != 0 || fs.f_blocks == 0)
    {
      info_table_add (t, INFO_ITEM_ROW, id, total_label, NULL);
      return;
    }
  total = (guint64) fs.f_blocks * fs.f_frsize;
  avail = (guint64) fs.f_bavail * fs.f_frsize;
  total_text = info_format_size (total);
  avail_text = info_format_size (avail);
  info_table_add (t, INFO_ITEM_ROW, id, total_label, total_text);
  {
    g_autofree char *free_id = g_strconcat (id, ".free", NULL);

    info_table_take (t, INFO_ITEM_ROW, free_id, free_label,
                     info_format_part (avail_text, avail / 1024, total / 1024));
  }
}

InfoTable *
info_tab_device (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  InfoTable *t = info_table_new ();
  g_auto(GStrv) compat = info_read_strv ("/proc/device-tree/compatible");
  guint n = compat ? g_strv_length (compat) : 0;
  g_autofree char *dt_model = info_read_line ("/proc/device-tree/model");
  g_autofree char *meminfo = info_read ("/proc/meminfo");
  gint64 total = -1, avail = -1, swap = -1, swap_free = -1;

  if (dt_model || n > 0)
    {
      info_table_add (t, INFO_ITEM_ROW, "model", _("Model"), dt_model);
      info_table_take (t, INFO_ITEM_ROW, "maker", _("Manufacturer"), n ? maker_of (compat[0]) : NULL);
      info_table_add (t, INFO_ITEM_ROW, "board", _("Board"), n ? compat[0] : NULL);
      info_table_add (t, INFO_ITEM_ROW, "hardware", _("Hardware"), n > 1 ? compat[n - 1] : NULL);
    }
  else
    {
      g_autofree char *vendor = dmi ("sys_vendor"), *product = dmi ("product_name");
      g_autofree char *version = dmi ("product_version"), *family = dmi ("product_family");
      g_autofree char *board_vendor = dmi ("board_vendor"), *board = dmi ("board_name");
      g_autofree char *model = NULL, *board_text = NULL;
      gint64 type = 0;

      /* Lenovo names the model in product_version and its machine type in product_name */
      if (product && version && vendor && !g_ascii_strcasecmp (vendor, "LENOVO"))
        model = g_strdup_printf ("%s (%s)", version, product);
      else
        model = g_strdup (product ? product : family);
      if (board)
        board_text = board_vendor && g_strcmp0 (board_vendor, vendor) ? g_strdup_printf ("%s %s", board_vendor, board)
                                                                       : g_strdup (board);
      info_table_add (t, INFO_ITEM_ROW, "model", _("Model"), model);
      info_table_add (t, INFO_ITEM_ROW, "maker", _("Manufacturer"), vendor);
      info_table_add (t, INFO_ITEM_ROW, "board", _("Board"), board_text);
      info_read_int ("/sys/class/dmi/id/chassis_type", &type);
      /* TRANSLATORS: what kind of computer it is: Desktop, Laptop, Tablet */
      info_table_add (t, INFO_ITEM_ROW, "hardware", _("Type"), chassis (type));
    }

  /* the screen: the monitor the window is on */
  if (env->width_mm > 0 && env->height_mm > 0)
    {
      double inches = hypot (env->width_mm, env->height_mm) / 25.4;

      /* TRANSLATORS: a screen's diagonal in inches */
      info_table_take (t, INFO_ITEM_ROW, "screen.size", _("Screen size"), g_strdup_printf (_("%.2f inches"), inches));
    }
  else
    info_table_add (t, INFO_ITEM_ROW, "screen.size", _("Screen size"), NULL);
  /* TRANSLATORS: a screen's resolution: "1080 x 2280 pixels" */
  info_table_take (t, INFO_ITEM_ROW, "screen.resolution", _("Screen resolution"),
                   env->px_width > 0 ? g_strdup_printf (_("%d x %d pixels"), env->px_width, env->px_height) : NULL);
  if (env->px_width > 0 && env->width_mm > 0 && env->height_mm > 0)
    {
      double dpi = hypot (env->px_width, env->px_height) / (hypot (env->width_mm, env->height_mm) / 25.4);

      /* TRANSLATORS: a screen's density in dots per inch */
      info_table_take (t, INFO_ITEM_ROW, "screen.density", _("Screen density"), g_strdup_printf (_("%d dpi"),
                                                                                                 (int) lround (dpi)));
    }
  else
    info_table_add (t, INFO_ITEM_ROW, "screen.density", _("Screen density"), NULL);
  /* TRANSLATORS: the display size the system draws at, in percent */
  info_table_take (t, INFO_ITEM_ROW, "screen.scale", _("Display scale"),
                   env->scale > 0 ? g_strdup_printf (_("%d%%"), (int) lround (env->scale * 100)) : NULL);
  /* TRANSLATORS: a screen's refresh rate in hertz */
  info_table_take (t, INFO_ITEM_ROW, "screen.refresh", _("Refresh rate"),
                   env->refresh_mhz > 0 ? g_strdup_printf (_("%.0f Hz"), env->refresh_mhz / 1000.0) : NULL);

  if (meminfo)
    {
      g_auto(GStrv) lines = g_strsplit (meminfo, "\n", -1);

      for (guint i = 0; lines[i]; i++)
        {
          gint64 v = g_ascii_strtoll (strchrnul (lines[i], ':') + (strchr (lines[i], ':') ? 1 : 0), NULL, 10);

          if (g_str_has_prefix (lines[i], "MemTotal:"))
            total = v;
          else if (g_str_has_prefix (lines[i], "MemAvailable:"))
            avail = v;
          else if (g_str_has_prefix (lines[i], "SwapTotal:"))
            swap = v;
          else if (g_str_has_prefix (lines[i], "SwapFree:"))
            swap_free = v;
        }
    }
  info_table_take (t, INFO_ITEM_ROW, "ram", _("Total RAM"), total > 0 ? info_format_mb (total) : NULL);
  if (avail >= 0 && total > 0)
    {
      g_autofree char *mb = info_format_mb (avail);

      info_table_take (t, INFO_ITEM_ROW, "ram.free", _("Available RAM"), info_format_part (mb, avail, total));
    }
  else
    info_table_add (t, INFO_ITEM_ROW, "ram.free", _("Available RAM"), NULL);
  if (swap > 0)
    {
      g_autofree char *all = info_format_mb (swap), *left = info_format_mb (MAX (swap_free, 0));

      /* TRANSLATORS: the swap space and how much of it is free: "3071 MB (1429 MB free)" */
      info_table_take (t, INFO_ITEM_ROW, "swap", _("Swap"), g_strdup_printf (_("%s (%s free)"), all, left));
    }

  storage_rows (t, "storage", _("Internal storage"), _("Available storage"), "/");
  /* a home on a storage of its own (a card, a partition) */
  if (!g_strcmp0 (info_root_get (), "/"))
    {
      struct stat root_st, home_st;

      if (stat ("/", &root_st) == 0 && stat (g_get_home_dir (), &home_st) == 0 && root_st.st_dev != home_st.st_dev)
        storage_rows (t, "home", _("Home storage"), _("Available in home"), g_get_home_dir ());
    }
  return t;
}

/* ---- System --------------------------------------------------------------------------------------------------- */

/* the version of the first of `names` dpkg has installed */
static void
read_packages (InfoState *state)
{
  static const char *const names[] = { "vibeos", "vibeos-session", "libvibeos-1-0", NULL };
  g_autofree char *status = NULL;
  g_auto(GStrv) stanzas = NULL;
  int best = G_N_ELEMENTS (names);

  if (state->packages_read)
    return;
  state->packages_read = TRUE;
  /* a few megabytes on a phone: read whole, once */
  {
    g_autofree char *path = info_path ("/var/lib/dpkg/status");

    if (!g_file_get_contents (path, &status, NULL, NULL))
      return;
  }
  stanzas = g_strsplit (status, "\n\n", -1);
  for (guint i = 0; stanzas[i]; i++)
    {
      const char *stanza = stanzas[i];
      g_autofree char *package = NULL, *version = NULL, *installed = NULL;

      for (const char *line = stanza; *line;)
        {
          const char *end = strchrnul (line, '\n');

          if (g_str_has_prefix (line, "Package: "))
            package = g_strndup (line + 9, end - line - 9);
          else if (g_str_has_prefix (line, "Version: "))
            version = g_strndup (line + 9, end - line - 9);
          else if (g_str_has_prefix (line, "Status: "))
            installed = g_strndup (line + 8, end - line - 8);
          line = *end ? end + 1 : end;
        }
      if (!package || !version || !installed || !g_str_has_suffix (installed, " installed"))
        continue;
      for (int k = 0; k < best && names[k]; k++)
        if (!strcmp (package, names[k]))
          {
            best = k;
            g_free (state->package_version);
            g_free (state->package_name);
            state->package_version = g_steal_pointer (&version);
            state->package_name = g_steal_pointer (&package);
            break;
          }
    }
}

static char *
os_release (const char *key)
{
  g_autofree char *text = info_read ("/etc/os-release");

  if (!text)
    text = info_read ("/usr/lib/os-release");
  return text ? info_keyfile_get (text, key) : NULL;
}

/* androidboot.bootloader= on the kernel's command line (Samsung's and others' bootloaders put their version there) */
static char *
bootloader (void)
{
  g_autofree char *cmdline = info_read_line ("/proc/cmdline");
  g_auto(GStrv) words = g_strsplit (cmdline ? cmdline : "", " ", -1);

  for (guint i = 0; words[i]; i++)
    if (g_str_has_prefix (words[i], "androidboot.bootloader=") && words[i][23])
      return g_strdup (words[i] + 23);
  return NULL;
}

static char *
firmware (void)
{
  g_autofree char *vendor = dmi ("bios_vendor"), *version = dmi ("bios_version"), *date = dmi ("bios_date");
  g_autoptr(GString) out = g_string_new (NULL);

  if (!vendor && !version)
    return NULL;
  if (info_exists ("/sys/firmware/efi"))
    g_string_append (out, "UEFI, ");
  if (vendor)
    g_string_append_printf (out, "%s ", vendor);
  if (version)
    g_string_append_printf (out, "%s ", version);
  if (date)
    g_string_append_printf (out, "(%s)", date);
  g_strchomp (out->str);
  return g_strdup (out->str);
}

/* "OpenGL ES 3.2 Mesa 25.0.4" -> "3.2 (Mesa 25.0.4)"; "4.6 (Compatibility Profile) Mesa 25.0.4" -> "4.6 (Mesa 25.0.4)" */
static char *
gl_version (const char *version)
{
  const char *p = version;
  const char *mesa;
  g_autofree char *number = NULL;

  if (!version)
    return NULL;
  if (g_str_has_prefix (p, "OpenGL ES "))
    p += 10;
  number = g_strndup (p, strcspn (p, " "));
  mesa = strstr (p, "Mesa ");
  if (mesa)
    return g_strdup_printf ("%s (%s)", number, mesa);
  return g_steal_pointer (&number);
}

static char *
admin_access (void)
{
  static const char *const admin_groups[] = { "sudo", "wheel", "admin", NULL };
  gid_t groups[256];
  int n;

  if (getuid () == 0)
    /* TRANSLATORS: Administrator access: the app runs as root */
    return g_strdup (_("Yes (root)"));
  n = getgroups (G_N_ELEMENTS (groups), groups);
  for (int i = 0; i < n; i++)
    {
      struct group *g = getgrgid (groups[i]);

      if (g && g_strv_contains (admin_groups, g->gr_name))
        /* TRANSLATORS: Administrator access: the user may run commands as root with sudo */
        return g_strdup_printf (_("Yes (%s group)"), g->gr_name);
    }
  return g_strdup (_("No"));
}

InfoTable *
info_tab_system (InfoState *state, const InfoPrefs *prefs, const InfoEnv *env)
{
  InfoTable *t = info_table_new ();
  g_autofree char *pretty = os_release ("PRETTY_NAME");
  g_autofree char *debian = info_read_line ("/etc/debian_version");
  g_autofree char *release = info_read_line ("/proc/sys/kernel/osrelease");
  g_autofree char *version = info_read_line ("/proc/sys/kernel/version");
  g_autofree char *arch = info_read_line ("/proc/sys/kernel/arch");
  g_autofree char *uptime = info_read_line ("/proc/uptime");
  g_autofree char *boot = bootloader ();
  g_autofree char *fw = firmware ();
  const char *vibeos;

  read_packages (state);
  vibeos = state->package_version ? info_without_epoch (state->package_version) : env->vibeos_release;
  info_table_add (t, INFO_ITEM_ROW, "vibeos", _("VibeOS version"), vibeos && *vibeos ? vibeos : NULL);
  info_table_add (t, INFO_ITEM_ROW, "debian", _("Debian version"), debian);
  info_table_add (t, INFO_ITEM_ROW, "os", _("Operating system"), pretty);
  /* the firmware of a computer, the bootloader of a phone */
  if (fw)
    info_table_add (t, INFO_ITEM_ROW, "firmware", _("Firmware"), fw);
  else
    info_table_add (t, INFO_ITEM_ROW, "bootloader", _("Bootloader"), boot);
  if (!arch && !g_strcmp0 (info_root_get (), "/"))
    {
      struct utsname u;

      if (uname (&u) == 0)
        arch = g_strdup (u.machine);
    }
  info_table_add (t, INFO_ITEM_ROW, "kernel.arch", _("Kernel architecture"), arch);
  info_table_take (t, INFO_ITEM_ROW, "kernel", _("Kernel version"),
                   release ? (version ? g_strdup_printf ("%s\n%s", release, version) : g_strdup (release)) : NULL);
  info_table_add (t, INFO_ITEM_ROW, "gtk", _("GTK version"), env->gtk_version);
  info_table_take (t, INFO_ITEM_ROW, "gl", env->gl_version && env->gl_es ? _("OpenGL ES") : _("OpenGL"),
                   gl_version (env->gl_version));
  /* TRANSLATORS: whether the user can act as root (sudo): the original's "Root access" */
  info_table_take (t, INFO_ITEM_ROW, "admin", _("Administrator access"), admin_access ());
  info_table_take (t, INFO_ITEM_ROW, "uptime", _("System uptime"),
                   uptime ? info_format_uptime ((gint64) g_ascii_strtod (uptime, NULL)) : NULL);
  return t;
}
