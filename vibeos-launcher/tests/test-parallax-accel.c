/* The parallax's accelerometer when it comes late or moves (parallax.c), on IIO devices of the test's own
 * (VIBEOS_ACCEL_DIR), with the GPU and the pictures left out (the layers have no texture):
 *   - none when the launcher starts (the Galaxy S9's sensor hub, brought up while the session ran): nothing is
 *     followed or polled while it runs; shown again, the accelerometer that has come since is followed;
 *   - the one followed gone and back under another device number (a hub's driver bound again): followed again
 *     2 s after its readings stop, while it runs;
 *   - stopped, a new one is not looked for. */
#include "parallax.h"
#include "gfx.h"
#include "image.h"
#include "pieces.h"

#include <glib.h>
#include <glib/gstdio.h>

/* ---- the GPU and the pictures, left out ---- */

GfxTex *gfx_target_new (int w, int h) { return NULL; }
void gfx_tex_free (GfxTex *t) { }
void gfx_pass_begin (GfxTex *target, GfxColor clear) { }
void gfx_pass_end (void) { }
void gfx_save (void) { }
void gfx_restore (void) { }
void gfx_translate (float x, float y) { }
void gfx_scale (float sx, float sy, float px, float py) { }
void gfx_image (GfxTex *t, float x, float y, float w, float h, float radius, float alpha) { }
void gfx_image_piece (GfxTex *t, float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) { }
void gfx_image_opaque (GfxTex *t, float x, float y, float w, float h) { }
GdkPixbuf *image_load (const char *path, int w, int h, gboolean cover) { return NULL; }
GfxTex *image_texture (GdkPixbuf *pb) { return NULL; }
GArray *pieces_find (const guint8 *pixels, int w, int h, int stride, int tile) { return NULL; }

/* ---- the test's IIO devices ---- */

static char *iio;            /* VIBEOS_ACCEL_DIR, set before any thread starts */
static char *tilting;        /* the device whose readings swing, NULL for none */
static int swing;
static guint wakes;

static char *
device_path (const char *name)
{
  return g_build_filename (iio, name, NULL);
}

static void
device_write (const char *name, int x, int y, int z)
{
  g_autofree char *dev = device_path (name);
  int v[3] = { x, y, z };
  const char *axes[] = { "x", "y", "z" };
  for (int i = 0; i < 3; i++) {
    g_autofree char *f = g_strdup_printf ("%s/in_accel_%s_raw", dev, axes[i]);
    g_autofree char *s = g_strdup_printf ("%d\n", v[i]);
    g_assert_true (g_file_set_contents (f, s, -1, NULL));
  }
}

static void
device_add (const char *name)
{
  g_autofree char *dev = device_path (name);
  g_assert_cmpint (g_mkdir (dev, 0700), ==, 0);
  device_write (name, 0, 0, 4096);        /* flat on a table: 1 g at 4096 a g */
}

static void
device_remove (const char *name)
{
  g_autofree char *dev = device_path (name);
  const char *axes[] = { "x", "y", "z" };
  for (int i = 0; i < 3; i++) {
    g_autofree char *f = g_strdup_printf ("%s/in_accel_%s_raw", dev, axes[i]);
    g_assert_cmpint (g_unlink (f), ==, 0);
  }
  g_assert_cmpint (g_rmdir (dev), ==, 0);
}

/* the tilting device's right edge dips and comes back, again and again: a parallax that follows it moves */
static gboolean
swing_step (gpointer data)
{
  if (tilting) {
    int x = ++swing % 2 ? 1400 : -1400;
    device_write (tilting, x, -1000, 3700);
  }
  return G_SOURCE_CONTINUE;
}

static void
on_wake (void *data)
{
  wakes++;
}

/* the main loop for ms; the wakes it saw */
static guint
run_for (int ms)
{
  guint before = wakes;
  gint64 end = g_get_monotonic_time () + ms * 1000;
  while (g_get_monotonic_time () < end)
    g_main_context_iteration (NULL, FALSE), g_usleep (2000);
  return wakes - before;
}

static void
test_late_and_moved (void)
{
  g_autofree char *set = g_dir_make_tmp ("test-parallax-set-XXXXXX", NULL);
  g_autofree char *json = g_build_filename (set, "parallax.json", NULL);
  g_assert_true (g_file_set_contents (json, "{\"range\": 30, \"tilt\": 0.2, \"layers\": "
                                      "[{\"file\": \"back.png\", \"depth\": 0}, {\"file\": \"front.png\", \"depth\": 1}]}",
                                      -1, NULL));
  guint swinger = g_timeout_add (150, swing_step, NULL);

  /* no accelerometer as the launcher starts: shown, nothing moves and nothing is polled */
  Parallax *p = parallax_new (set, on_wake, NULL);
  g_assert_nonnull (p);
  parallax_resize (p, 1080, 2400, 3);
  parallax_run (p, true);
  g_assert_cmpuint (run_for (300), ==, 0);

  /* one comes while it is shown: not looked for then (nothing polls), but as it is shown again */
  device_add ("iio:device4");
  tilting = "iio:device4";
  g_assert_cmpuint (run_for (2500), ==, 0);
  parallax_run (p, false);
  parallax_run (p, true);
  g_assert_cmpuint (run_for (1500), >, 2);

  /* its device gone and back as another: nothing to follow at first, then the new one, 2 s after the readings stop */
  tilting = NULL;
  device_remove ("iio:device4");
  device_add ("iio:device7");
  tilting = "iio:device7";
  run_for (300);                           /* the easing's last steps */
  g_assert_cmpuint (run_for (1200), <=, 1);  /* at most the frame of the picture at rest, as the steps stop */
  g_assert_cmpuint (run_for (2500), >, 2);

  /* stopped: a device that comes in place of the one followed is not looked for, and nothing moves */
  parallax_run (p, false);
  tilting = NULL;
  device_remove ("iio:device7");
  device_add ("iio:device9");
  tilting = "iio:device9";
  g_assert_cmpuint (run_for (2500), ==, 0);
  /* shown again: followed */
  parallax_run (p, true);
  g_assert_cmpuint (run_for (1500), >, 2);

  parallax_free (p);
  g_source_remove (swinger);
  tilting = NULL;
  device_remove ("iio:device9");
  g_unlink (json);
  g_rmdir (set);
}

/* a still picture never follows a sensor, one there or not */
static void
test_still_picture (void)
{
  device_add ("iio:device0");
  tilting = "iio:device0";
  guint swinger = g_timeout_add (150, swing_step, NULL);
  Parallax *p = parallax_new_image ("/nonexistent/still.png");
  parallax_set_wake (p, on_wake, NULL);
  parallax_resize (p, 1080, 2400, 3);
  parallax_run (p, true);
  g_assert_cmpuint (run_for (1000), ==, 0);
  parallax_free (p);
  g_source_remove (swinger);
  tilting = NULL;
  device_remove ("iio:device0");
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  iio = g_dir_make_tmp ("test-parallax-iio-XXXXXX", NULL);
  g_assert_nonnull (iio);
  g_setenv ("VIBEOS_ACCEL_DIR", iio, TRUE);
  g_test_add_func ("/parallax/accel-late-and-moved", test_late_and_moved);
  g_test_add_func ("/parallax/still-picture", test_still_picture);
  int ret = g_test_run ();
  g_rmdir (iio);
  g_free (iio);
  return ret;
}
