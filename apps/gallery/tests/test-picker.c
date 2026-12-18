/* test-picker: vibeos.Gallery.Picker1 end to end. The Gallery (GAL_BINARY) runs as D-Bus activation runs it, on a
 * bus of its own (GTestDBus) and a headless weston of its own (never the desktop's: without weston the test is
 * skipped), with a home of test pictures; the test asks as another app asks, and GAL_PICK_AUTO plays the user
 * (gal-window.h). A Gallery for each case, since its steps are its environment's.
 *
 * The pictures, newest first: Camera/IMG_a.jpg, Trip/b.jpg, Trip/c.png, Trip/d.jpg; and Videos/clip.mp4, newer than
 * all of them. The albums the pick shows, pictures only: Camera, then Trip. */
#include "gal-test-images.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>

static char *home, *runtime, *gallery;
static GSubprocess *weston;
static GTestDBus *test_bus;
static GDBusConnection *bus;

#define WAYLAND_SOCKET "gal-pick-test"

static char *a, *b, *c, *d, *clip;

/* the test's weston and Galleries go when the test does, one that stopped at a failed check too */
static void
die_with_test (gpointer data)
{
  prctl (PR_SET_PDEATHSIG, SIGTERM);
}

/* ---- the Gallery ---- */

typedef struct {
  GSubprocess *process;
  GString     *log;
  gboolean     on_bus, exited, eof;   /* eof: its output read to the end */
  guint        watch;
} Gallery;

static gboolean weston_exited;

static void
on_exited (GObject *source, GAsyncResult *result, gpointer data)
{
  *(gboolean *) data = TRUE;
}

static void
on_line (GObject *source, GAsyncResult *result, gpointer data)
{
  Gallery *g = data;
  g_autofree char *line = g_data_input_stream_read_line_finish_utf8 (G_DATA_INPUT_STREAM (source), result, NULL,
                                                                     NULL);

  if (!line)
    {
      g->eof = TRUE;
      return;
    }
  g_string_append (g->log, line);
  g_string_append_c (g->log, '\n');
  if (g_test_verbose ())
    g_printerr ("  gallery: %s\n", line);
  g_data_input_stream_read_line_async (G_DATA_INPUT_STREAM (source), G_PRIORITY_DEFAULT, NULL, on_line, g);
}

static void
on_appeared (GDBusConnection *connection, const char *name, const char *owner, gpointer data)
{
  ((Gallery *) data)->on_bus = TRUE;
}

static gboolean
iterate_until (gboolean (*done) (gpointer), gpointer data, guint seconds)
{
  gint64 end = g_get_monotonic_time () + seconds * G_USEC_PER_SEC;

  while (!done (data) && g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (10000);
  return done (data);
}

static gboolean
is_on_bus (gpointer data)
{
  return ((Gallery *) data)->on_bus;
}

static Gallery *
gallery_start (const char *steps)
{
  g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE
                                                                       | G_SUBPROCESS_FLAGS_STDERR_MERGE);
  g_autofree char *cache = g_build_filename (home, ".cache", NULL);
  g_autofree char *config = g_build_filename (home, ".config", NULL);
  g_autofree char *data = g_build_filename (home, ".local", "share", NULL);
  g_autoptr(GError) error = NULL;
  g_autoptr(GDataInputStream) out = NULL;
  Gallery *g = g_new0 (Gallery, 1);
  const char *const unset[] = { "DISPLAY", "LANGUAGE", "AT_SPI_BUS_ADDRESS", "GAL_START", "VIBEOS_SHOT" };

  g_subprocess_launcher_set_child_setup (launcher, die_with_test, NULL, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (unset); i++)
    g_subprocess_launcher_unsetenv (launcher, unset[i]);
  g_subprocess_launcher_setenv (launcher, "HOME", home, TRUE);
  g_subprocess_launcher_setenv (launcher, "XDG_CACHE_HOME", cache, TRUE);
  g_subprocess_launcher_setenv (launcher, "XDG_CONFIG_HOME", config, TRUE);
  g_subprocess_launcher_setenv (launcher, "XDG_DATA_HOME", data, TRUE);
  g_subprocess_launcher_setenv (launcher, "XDG_RUNTIME_DIR", runtime, TRUE);
  g_subprocess_launcher_setenv (launcher, "WAYLAND_DISPLAY", WAYLAND_SOCKET, TRUE);
  g_subprocess_launcher_setenv (launcher, "GDK_BACKEND", "wayland", TRUE);
  g_subprocess_launcher_setenv (launcher, "GSK_RENDERER", "cairo", TRUE);
  g_subprocess_launcher_setenv (launcher, "GTK_A11Y", "none", TRUE);
  g_subprocess_launcher_setenv (launcher, "NO_AT_BRIDGE", "1", TRUE);
  g_subprocess_launcher_setenv (launcher, "GIO_USE_VFS", "local", TRUE);
  g_subprocess_launcher_setenv (launcher, "GSETTINGS_BACKEND", "memory", TRUE);
  g_subprocess_launcher_setenv (launcher, "G_MESSAGES_DEBUG", "vibeos-gallery", TRUE);
  if (steps)
    g_subprocess_launcher_setenv (launcher, "GAL_PICK_AUTO", steps, TRUE);
  else
    g_subprocess_launcher_unsetenv (launcher, "GAL_PICK_AUTO");
  g->log = g_string_new (NULL);
  g->process = g_subprocess_launcher_spawn (launcher, &error, gallery, "--gapplication-service", NULL);
  g_assert_no_error (error);
  g_subprocess_wait_async (g->process, NULL, on_exited, &g->exited);
  out = g_data_input_stream_new (g_subprocess_get_stdout_pipe (g->process));
  g_data_input_stream_read_line_async (out, G_PRIORITY_DEFAULT, NULL, on_line, g);
  g->watch = g_bus_watch_name_on_connection (bus, "vibeos.Gallery", G_BUS_NAME_WATCHER_FLAGS_NONE, on_appeared, NULL,
                                             g, NULL);
  g_assert_true (iterate_until (is_on_bus, g, 20));
  return g;
}

static gboolean
has_exited (gpointer data)
{
  return *(gboolean *) data;
}

static void
gallery_stop (Gallery *g)
{
  g_bus_unwatch_name (g->watch);
  g_dbus_connection_call_sync (bus, "vibeos.Gallery", "/vibeos/Gallery", "org.gtk.Actions", "Activate",
                               g_variant_new ("(sava{sv})", "quit", NULL, NULL), NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
                               NULL, NULL);
  if (!iterate_until (has_exited, &g->exited, 10))
    {
      g_subprocess_force_exit (g->process);
      iterate_until (has_exited, &g->exited, 10);
    }
  g_object_unref (g->process);
  /* its last lines read before the log goes: a read still pending would write into it once freed (a crash now and
   * then, after any test). Still pending after that (its output held open by another process), it is left. */
  if (!iterate_until (has_exited, &g->eof, 10))
    return;
  g_string_free (g->log, TRUE);
  g_free (g);
}

typedef struct {
  Gallery    *g;
  const char *text;
} LogWait;

static gboolean
log_has (gpointer data)
{
  LogWait *w = data;

  return strstr (w->g->log->str, w->text) != NULL;
}

static gboolean
gallery_wait_log (Gallery *g, const char *text, guint seconds)
{
  LogWait w = { g, text };

  return iterate_until (log_has, &w, seconds);
}

/* ---- asking ---- */

typedef struct {
  GVariant *reply;
  GError   *error;
  gboolean  done;
} Answer;

static void
on_answer (GObject *source, GAsyncResult *result, gpointer data)
{
  Answer *answer = data;

  answer->reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &answer->error);
  answer->done = TRUE;
}

static gboolean
is_answered (gpointer data)
{
  return ((Answer *) data)->done;
}

static void
pick_async (GVariant *options, Answer *answer)
{
  memset (answer, 0, sizeof *answer);
  g_dbus_connection_call (bus, "vibeos.Gallery", "/vibeos/Gallery", "vibeos.Gallery.Picker1", "Pick",
                          g_variant_new ("(@a{sv})", options), G_VARIANT_TYPE ("(ua{sv})"), G_DBUS_CALL_FLAGS_NONE,
                          G_MAXINT, NULL, on_answer, answer);
}

static void
wait_answer (Answer *answer)
{
  g_assert_true (iterate_until (is_answered, answer, 30));
}

/* Pick with `options`, to its answer: the response, and the uris as paths (NULL when none came) */
static guint
pick (GVariant *options, char ***paths)
{
  Answer answer;
  g_autoptr(GVariant) results = NULL;
  g_autofree const char **uris = NULL;
  guint response;

  pick_async (options, &answer);
  wait_answer (&answer);
  g_assert_no_error (answer.error);
  g_variant_get (answer.reply, "(u@a{sv})", &response, &results);
  g_variant_unref (answer.reply);
  *paths = NULL;
  if (g_variant_lookup (results, "uris", "^a&s", &uris))
    {
      guint n = g_strv_length ((char **) uris);

      *paths = g_new0 (char *, n + 1);
      for (guint i = 0; i < n; i++)
        (*paths)[i] = g_filename_from_uri (uris[i], NULL, NULL);
    }
  return response;
}

static GVariant *
options (gboolean multiple, const char *const *types)
{
  GVariantBuilder builder;

  g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
  if (multiple)
    g_variant_builder_add (&builder, "{sv}", "multiple", g_variant_new_boolean (TRUE));
  if (types)
    g_variant_builder_add (&builder, "{sv}", "mime-types", g_variant_new_strv (types, -1));
  return g_variant_builder_end (&builder);
}

static void
assert_paths (char **paths, const char *const *expected)
{
  g_assert_nonnull (paths);
  g_assert_cmpuint (g_strv_length (paths), ==, g_strv_length ((char **) expected));
  for (guint i = 0; expected[i]; i++)
    g_assert_cmpstr (paths[i], ==, expected[i]);
}

/* ---- the cases ---- */

static void
test_one (void)
{
  Gallery *g = gallery_start ("select:1");
  g_auto(GStrv) paths = NULL;

  /* the second picture (the video is not offered): one tap, one picture */
  g_assert_cmpuint (pick (options (FALSE, NULL), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { b, NULL });
  g_assert_true (gallery_wait_log (g, "pick: picked 1", 5));
  gallery_stop (g);
}

static void
test_several (void)
{
  /* the newest on Photos, then the Trip album's last: one selection across the pages; Done */
  Gallery *g = gallery_start ("select:0;album:1;select:2;done");
  g_auto(GStrv) paths = NULL;

  g_assert_cmpuint (pick (options (TRUE, NULL), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { a, d, NULL });
  gallery_stop (g);

  /* everything on Photos: the pictures, newest first, never the video */
  g = gallery_start ("select:0,1,2,3,4;done");
  g_clear_pointer (&paths, g_strfreev);
  g_assert_cmpuint (pick (options (TRUE, NULL), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { a, b, c, d, NULL });
  gallery_stop (g);

  /* Done with nothing selected does nothing; the pick goes on until cancelled */
  g = gallery_start ("done;cancel");
  g_clear_pointer (&paths, g_strfreev);
  g_assert_cmpuint (pick (options (TRUE, NULL), &paths), ==, 1);
  g_assert_null (paths);
  gallery_stop (g);
}

static void
test_cancel (void)
{
  Gallery *g = gallery_start ("cancel");
  g_auto(GStrv) paths = NULL;
  Answer answer, second;
  GVariantBuilder builder;
  g_autoptr(GVariant) reply = NULL;
  guint response;

  /* the user cancels: 1, nothing picked */
  g_assert_cmpuint (pick (options (FALSE, NULL), &paths), ==, 1);
  g_assert_null (paths);
  gallery_stop (g);

  /* the caller cancels its own pick by its handle_token: 2. Another token, or another pick while it is open,
   * changes nothing */
  g = gallery_start (NULL);
  g_variant_builder_init (&builder, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&builder, "{sv}", "handle_token", g_variant_new_string ("t1"));
  pick_async (g_variant_builder_end (&builder), &answer);
  g_assert_true (gallery_wait_log (g, "pick: opened", 10));
  pick_async (options (FALSE, NULL), &second);
  wait_answer (&second);
  g_assert_error (second.error, G_DBUS_ERROR, G_DBUS_ERROR_LIMITS_EXCEEDED);
  g_clear_error (&second.error);
  reply = g_dbus_connection_call_sync (bus, "vibeos.Gallery", "/vibeos/Gallery", "vibeos.Gallery.Picker1", "Cancel",
                                       g_variant_new ("(s)", "other"), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
  g_assert_nonnull (reply);
  g_clear_pointer (&reply, g_variant_unref);
  /* still open */
  g_main_context_iteration (NULL, FALSE);
  g_assert_false (answer.done);
  reply = g_dbus_connection_call_sync (bus, "vibeos.Gallery", "/vibeos/Gallery", "vibeos.Gallery.Picker1", "Cancel",
                                       g_variant_new ("(s)", "t1"), NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
  g_assert_nonnull (reply);
  wait_answer (&answer);
  g_assert_no_error (answer.error);
  g_variant_get (answer.reply, "(u@a{sv})", &response, NULL);
  g_variant_unref (answer.reply);
  g_assert_cmpuint (response, ==, 2);
  g_assert_true (gallery_wait_log (g, "pick: abandoned", 5));
  gallery_stop (g);
}

static void
test_types (void)
{
  Gallery *g = gallery_start ("select:0,1,2,3;done");
  g_auto(GStrv) paths = NULL;

  /* the PNGs only */
  g_assert_cmpuint (pick (options (TRUE, (const char *[]) { "image/png", NULL }), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { c, NULL });
  gallery_stop (g);

  /* videos when asked for */
  g = gallery_start ("select:0");
  g_clear_pointer (&paths, g_strfreev);
  g_assert_cmpuint (pick (options (FALSE, (const char *[]) { "video/*", NULL }), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { clip, NULL });
  gallery_stop (g);

  /* pictures and videos: the video is the newest */
  g = gallery_start ("select:0,1;done");
  g_clear_pointer (&paths, g_strfreev);
  g_assert_cmpuint (pick (options (TRUE, (const char *[]) { "image/*", "video/mp4", NULL }), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { clip, a, NULL });
  gallery_stop (g);
}

static void
test_bad_options (void)
{
  Gallery *g = gallery_start (NULL);
  static const char *const bad[] = { "{'multiple': <'yes'>}", "{'mime-types': <@as []>}",
                                     "{'mime-types': <['image']>}", "{'mime-types': <['/png']>}",
                                     "{'title': <1>}" };

  for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
    {
      Answer answer;

      pick_async (g_variant_new_parsed (bad[i]), &answer);
      wait_answer (&answer);
      g_assert_error (answer.error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS);
      g_clear_error (&answer.error);
    }
  /* no window was opened */
  g_assert_null (strstr (g->log->str, "pick: opened"));
  gallery_stop (g);
}

static void
test_caller_vanishes (void)
{
  Gallery *g = gallery_start (NULL);
  g_autoptr(GSubprocess) caller = NULL;
  g_autoptr(GError) error = NULL;
  g_auto(GStrv) paths = NULL;

  /* another app asks, then goes away mid-pick */
  caller = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error, "gdbus",
                             "call", "--session", "--dest", "vibeos.Gallery", "--object-path", "/vibeos/Gallery",
                             "--method", "vibeos.Gallery.Picker1.Pick", "--timeout", "600", "{}", NULL);
  g_assert_no_error (error);
  g_assert_true (gallery_wait_log (g, "pick: opened", 10));
  g_subprocess_force_exit (caller);
  g_subprocess_wait (caller, NULL, NULL);
  /* its window closes by itself, unanswered */
  g_assert_true (gallery_wait_log (g, "left the bus, its pick is closed", 10));
  g_assert_true (gallery_wait_log (g, "pick: abandoned", 5));
  g_assert_null (strstr (g->log->str, "pick: cancelled"));
  /* and the Gallery goes on: the next pick works */
  gallery_stop (g);
  g = gallery_start ("select:0");
  g_assert_cmpuint (pick (options (FALSE, NULL), &paths), ==, 0);
  assert_paths (paths, (const char *[]) { a, NULL });
  gallery_stop (g);
}

/* ---- the place ---- */

static char *
picture (const char *dir, const char *name, gint64 mtime)
{
  g_autofree char *folder = g_build_filename (home, dir, NULL);
  char *path = g_build_filename (folder, name, NULL);

  g_mkdir_with_parents (folder, 0755);
  if (g_str_has_suffix (name, ".png"))
    gal_test_write_png (path, 32, 32, 0x808080);
  else if (g_str_has_suffix (name, ".jpg"))
    gal_test_write_jpeg (path, 64, 48, 0xff0000, 0x00ff00, NULL);
  else
    g_assert_true (g_file_set_contents (path, "not really a video", -1, NULL));
  gal_test_set_mtime (path, mtime);
  return path;
}

static gboolean
weston_ready (gpointer data)
{
  g_autofree char *socket = g_build_filename (runtime, WAYLAND_SOCKET, NULL);

  return g_file_test (socket, G_FILE_TEST_EXISTS) || weston_exited;
}

static gboolean
start_weston (void)
{
  g_autofree char *program = g_find_program_in_path ("weston");
  g_autoptr(GSubprocessLauncher) launcher = NULL;
  g_autofree char *socket = NULL;

  if (!program)
    return FALSE;
  launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
  g_subprocess_launcher_set_child_setup (launcher, die_with_test, NULL, NULL);
  g_subprocess_launcher_setenv (launcher, "XDG_RUNTIME_DIR", runtime, TRUE);
  g_subprocess_launcher_setenv (launcher, "HOME", home, TRUE);
  g_subprocess_launcher_unsetenv (launcher, "WAYLAND_DISPLAY");
  g_subprocess_launcher_unsetenv (launcher, "DISPLAY");
  weston = g_subprocess_launcher_spawn (launcher, NULL, program, "--no-config", "--backend=headless",
                                        "--renderer=pixman", "--shell=kiosk", "--width=412", "--height=915",
                                        "--socket=" WAYLAND_SOCKET, "--idle-time=0", NULL);
  if (!weston)
    return FALSE;
  g_subprocess_wait_async (weston, NULL, on_exited, &weston_exited);
  iterate_until (weston_ready, NULL, 10);
  socket = g_build_filename (runtime, WAYLAND_SOCKET, NULL);
  return g_file_test (socket, G_FILE_TEST_EXISTS);
}

int
main (int argc, char **argv)
{
  g_autofree char *root = NULL;
  int status;

  g_test_init (&argc, &argv, NULL);
  gallery = g_strdup (g_getenv ("GAL_BINARY"));
  root = gal_test_mkdtemp ();
  home = g_build_filename (root, "home", NULL);
  runtime = g_build_filename (root, "run", NULL);
  g_mkdir_with_parents (home, 0755);
  g_mkdir_with_parents (runtime, 0700);
  if (!gallery || !start_weston ())
    {
      g_printerr ("skipped: needs weston and GAL_BINARY\n");
      gal_test_rmdir (root);
      return 77;
    }
  clip = picture ("Videos", "clip.mp4", 1765000600);
  a = picture ("Pictures/Camera", "IMG_a.jpg", 1765000500);
  b = picture ("Pictures/Trip", "b.jpg", 1765000400);
  c = picture ("Pictures/Trip", "c.png", 1765000300);
  d = picture ("Pictures/Trip", "d.jpg", 1765000200);

  test_bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (test_bus);
  bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_dbus_connection_set_exit_on_close (bus, FALSE);

  g_test_add_func ("/picker/one", test_one);
  g_test_add_func ("/picker/several", test_several);
  g_test_add_func ("/picker/cancel", test_cancel);
  g_test_add_func ("/picker/types", test_types);
  g_test_add_func ("/picker/bad-options", test_bad_options);
  g_test_add_func ("/picker/caller-vanishes", test_caller_vanishes);
  status = g_test_run ();

  g_clear_object (&bus);
  g_test_dbus_down (test_bus);
  g_clear_object (&test_bus);
  g_subprocess_force_exit (weston);
  iterate_until (has_exited, &weston_exited, 10);
  g_clear_object (&weston);
  gal_test_rmdir (root);
  return status;
}
