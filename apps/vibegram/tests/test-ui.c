/* The app on a headless weston (run-ui.sh) of one size, VIBEGRAM_TEST_NAME's, on the fake backend: signed in with
 * the phone number and the code, then each screen in turn as VIBEGRAM_START would walk to it (vg_window_step): the
 * chat list, a chat, a reply, the archive, the search, the settings, the PIN pad, the theme dark, the ⋮ menu. Each is
 * checked to show without a warning; with VIBEGRAM_TEST_SHOTS=DIR, a picture of each: DIR/NAME-SCREEN.png. */
#include "vg-app.h"
#include "vg-window.h"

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
  pump (150);
}

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  /* the pictures decoded on the workers, and the frames after them */
  pump (900);
  g_assert_cmpuint (warnings, ==, 0);
  if (!dir || !*dir)
    return;
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("%s-%s.png", g_getenv ("VIBEGRAM_TEST_NAME"), screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("ui: %s\n", path);
}

static void
on_activate (GApplication *app, gpointer data)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  gboolean tablet;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  app = gtk_application_new ("vibeos.VibeGramTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);
  tablet = gtk_widget_get_width (window) >= 840;

  /* signing in, light first (the system's scheme is VibeOS's dark by default), dark after */
  step ("theme:light");
  step ("login:");
  shot ("login-phone");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  shot ("login-code");
  step ("login:code:12345");
  step ("ready");
  shot ("chats");

  /* a chat (the first after the three pinned; the long one, of 5000 messages, is the first of all), a reply */
  step ("chat:3");
  shot ("chat");
  step ("chatpage:reply");
  step ("chatpage:text:Hello there");
  shot ("reply");
  step ("chatpage:top");
  shot ("chat-older");
  if (!tablet)
    step ("back");

  /* a group's chat: senders and their pictures */
  step ("chat:5");
  shot ("group");
  if (!tablet)
    step ("back");

  step ("archive");
  shot ("archive");
  step ("back");

  step ("list:search:Novak");
  pump (1200);
  shot ("search");
  step ("back");

  step ("settings");
  shot ("settings");
  step ("back");
  step ("settings:pin");
  shot ("pin");
  step ("back");
  step ("back");

  step ("theme:dark");
  step ("chat:4");
  shot ("chat-dark");
  if (!tablet)
    step ("back");
  shot ("chats-dark");

  step ("list:menu");
  shot ("menu");

  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
