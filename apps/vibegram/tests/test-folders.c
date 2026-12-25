/* The chat list's folders swiped (vg-chat-list-page.c's pager over vg-swipe.h) in the app on a headless weston
 * (run-ui.sh) on the fake backend, whose folders are All chats, People and Channels. The finger is the pager's drag
 * gesture's, as GTK calls it (list:swipe):
 *   a drag along the list is the list's: no folder made beside it;
 *   one from the screen's edges is the shell's back gesture's: nothing moves;
 *   a short slow one goes back, and has made the next folder (only it) and asked for its chats;
 *   one held halfway: the pages halfway, the line under the tabs between the two tabs;
 *   one past a third goes on to the next folder, whose chats are there; a short fling too, to the last; past the
 *   last nothing; a fling back the other way;
 *   a tap on a tab, at once, as before;
 *   with Reduce animations on, the folder changes at once as the finger is lifted;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of a swipe held halfway and of the folders. */
#include "vg-app.h"
#include "vg-pages.h"
#include "vg-window.h"

#include <math.h>
#include <string.h>
#include <vibeos.h>

static GtkWidget *window;
static guint warnings;

static GLogWriterOutput
log_writer (GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
  const char *message = "";

  for (gsize i = 0; i < n_fields; i++)
    if (g_str_equal (fields[i].key, "MESSAGE") && fields[i].length < 0)
      message = fields[i].value;
  /* libvibeos's stylesheet has an @media rule GTK reads from 4.20 on: older ones (a desk's) say so, harmlessly */
  if ((level & G_LOG_LEVEL_WARNING) && gtk_get_minor_version () < 20 && strstr (message, "Unknown @ rule"))
    return G_LOG_WRITER_HANDLED;
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    warnings++;
  return g_log_writer_default (level, fields, n_fields, data);
}

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
step (const char *what)
{
  gint64 end = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;

  while (vg_window_step (window, what, NULL, NULL) == 0)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (50);
    }
  pump (50);
}

#define WAIT_FOR(cond, seconds)                                                                                       \
  G_STMT_START {                                                                                                      \
    gint64 wait_end = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;                                           \
    while (!(cond))                                                                                                   \
      {                                                                                                               \
        if (g_get_monotonic_time () > wait_end)                                                                       \
          g_error ("%s:%d: still not so after %d s: %s", __FILE__, __LINE__, (int) (seconds), #cond);              \
        pump (20);                                                                                                    \
      }                                                                                                               \
  } G_STMT_END

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  if (!dir || !*dir)
    return;
  pump (400);
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("folders-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("folders: %s\n", path);
}

static VgListSwipe
state (void)
{
  VgListSwipe s;

  g_assert_true (vg_chat_list_page_get_swipe (vg_window_get_list_page (window), &s));
  return s;
}

/* a swipe from x (px of the pager), `dx` across and `dy` along over `ms`, and its settling */
static void
swipe (double x, double dx, double dy, double ms)
{
  g_autofree char *s = g_strdup_printf ("list:swipe:%g:%g:%g:%g", x, dx, dy, ms);

  step (s);
  WAIT_FOR (!state ().settling, 5);
  pump (50);
}

static double
width (void)
{
  return gtk_widget_get_width (vg_window_get_list_page (window));
}

static void
assert_at_rest (int tab, int list)
{
  VgListSwipe s = state ();

  g_assert_cmpint (s.tab, ==, tab);
  g_assert_cmpint (s.list, ==, list);
  g_assert_cmpfloat (s.shift, ==, 0);
  g_assert_false (s.settling);
}

static void
on_activate (GApplication *app)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  VgListSwipe s;
  double rest_line, w, half_line;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  app = gtk_application_new ("vibeos.VibeGramFoldersTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  /* the folders' tabs, and the main list's chats */
  WAIT_FOR (vg_window_get_list_page (window) && state ().rows > 10 && state ().line_width > 0, 10);
  pump (300);
  w = width ();
  assert_at_rest (0, VG_LIST_MAIN);
  s = state ();
  g_assert_cmpint (s.left, ==, G_MININT);
  g_assert_cmpint (s.right, ==, G_MININT);
  rest_line = s.line;

  /* along the list: the list's, nothing made beside */
  swipe (w / 2, -6, -160, 200);
  assert_at_rest (0, VG_LIST_MAIN);
  g_assert_cmpint (state ().right, ==, G_MININT);

  /* from the edges: the shell's back gesture */
  swipe (10, -w * 0.8, 0, 150);
  assert_at_rest (0, VG_LIST_MAIN);
  swipe (w - 10, -w * 0.8, 0, 150);
  assert_at_rest (0, VG_LIST_MAIN);
  g_assert_cmpint (state ().right, ==, G_MININT);

  /* short of a third, slowly: back; People made beside, nothing before All chats */
  swipe (w / 2, -w * 0.25, 0, 1500);
  assert_at_rest (0, VG_LIST_MAIN);
  g_assert_cmpint (state ().right, ==, 1);
  g_assert_cmpint (state ().left, ==, G_MININT);

  /* held halfway: the pages and the line under the tabs halfway */
  step ("list:swipe:180:-90:0:900:hold");
  s = state ();
  g_assert_cmpfloat_with_epsilon (s.shift, 90 / w, 1e-6);
  step ("list:swipeend:0");
  WAIT_FOR (!state ().settling, 5);
  {
    g_autofree char *hold = g_strdup_printf ("list:swipe:%g:%g:0:2000:hold", w / 2, -w / 2);

    step (hold);
  }
  s = state ();
  g_assert_cmpfloat_with_epsilon (s.shift, 0.5, 1e-6);
  half_line = s.line;
  g_assert_cmpfloat (half_line, >, rest_line);
  shot ("halfway");
  step ("list:swipeend:0");
  WAIT_FOR (!state ().settling, 5);
  /* half is past a third: on to People */
  assert_at_rest (1, 1);
  g_assert_cmpint (state ().left, ==, VG_LIST_MAIN);
  g_assert_cmpfloat (state ().line, >, half_line);
  WAIT_FOR (state ().rows > 0, 10);

  /* a short fling: on to Channels, the last */
  swipe (w / 2, -w * 0.12, 0, 60);
  assert_at_rest (2, 2);
  WAIT_FOR (state ().rows > 0, 10);
  shot ("channels");
  /* nothing past the last */
  swipe (w / 2, -w * 0.6, 0, 400);
  assert_at_rest (2, 2);
  /* past a third the other way, then flung back: stays */
  swipe (w / 2, w * 0.45, 0, 2000);
  assert_at_rest (1, 1);
  {
    g_autofree char *fling = g_strdup_printf ("list:swipe:%g:%g:0:1500:hold", w / 2, w * 0.4);

    step (fling);
  }
  step ("list:swipeend:-2000");
  WAIT_FOR (!state ().settling, 5);
  assert_at_rest (1, 1);
  /* a fling back */
  swipe (w / 2, w * 0.1, 0, 50);
  assert_at_rest (0, VG_LIST_MAIN);

  /* a tap on a tab: the list at once, the tab's pill sliding to it (SLIDE_MS; waited for, as an emulated build is
   * slow) */
  step ("list:tab:2");
  assert_at_rest (2, 2);
  step ("list:tab:0");
  assert_at_rest (0, VG_LIST_MAIN);
  WAIT_FOR (fabs (state ().line - rest_line) <= 0.5, 5);

  /* Reduce animations: the folder changes as the finger is lifted */
  g_object_set (gtk_settings_get_default (), "gtk-enable-animations", FALSE, NULL);
  {
    g_autofree char *slow = g_strdup_printf ("list:swipe:%g:%g:0:2000", w / 2, -w * 0.4);

    step (slow);
  }
  assert_at_rest (1, 1);
  g_object_set (gtk_settings_get_default (), "gtk-enable-animations", TRUE, NULL);

  pump (300);
  g_assert_cmpuint (warnings, ==, 0);
  g_print ("folders: swiped along, from the edges, short, halfway, on, flung, past the end, back, tapped\n");
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
