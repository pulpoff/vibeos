/* VibeGram: a messaging app for VibeOS, on TDLib.
 *
 * One instance (vibeos.VibeGram on the session bus). With "Run in the background" on, it holds itself: closing the
 * window leaves it running, so that new messages are notified, and --background starts it with no window (the
 * autostart entry's). A notification's tap opens its chat (app.open-chat).
 *
 * VIBEGRAM_FAKE=1 runs it on the fake backend (no account, a made-up world, for tests and speed measurements);
 * VIBEGRAM_START walks the window through screens (vg-window.c). */
#include "vg-app.h"
#include "call/vg-call-media.h"
#include "call/vg-call-ui.h"
#include "vg-config.h"
#include "vg-window.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <vibeos.h>

static gboolean background_start;

static GtkWidget *
window (GtkApplication *application)
{
  GtkWindow *active = gtk_application_get_active_window (application);

  if (active)
    return GTK_WIDGET (active);
  return vg_window_new ();
}

static void
on_activate (GApplication *application, gpointer data)
{
  if (background_start)
    {
      background_start = FALSE;
      return;
    }
  gtk_window_present (GTK_WINDOW (window (GTK_APPLICATION (application))));
}

static void
on_open_chat (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  GtkWidget *w = window (vg_app ()->app);

  background_start = FALSE;
  gtk_window_present (GTK_WINDOW (w));
  vg_window_show_chat (w, g_variant_get_int64 (parameter));
}

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  g_application_quit (G_APPLICATION (vg_app ()->app));
}

static void
on_startup (GApplication *application, gpointer data)
{
  static const GActionEntry actions[] = {
    { "open-chat", on_open_chat, "x", NULL, NULL, { 0 } },
    { "quit", on_quit, NULL, NULL, NULL, { 0 } },
  };

  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  g_action_map_add_action_entries (G_ACTION_MAP (application), actions, G_N_ELEMENTS (actions), NULL);
  vg_app_setup (GTK_APPLICATION (application));
  vg_call_ui_init (GTK_APPLICATION (application));
}

static void
on_shutdown (GApplication *application, gpointer data)
{
  vg_app_shutdown ();
}

static int
on_local_options (GApplication *application, GVariantDict *options, gpointer data)
{
  if (g_variant_dict_contains (options, "version"))
    {
      g_print ("VibeGram %s (TDLib %s)\n", VG_VERSION, VG_TDLIB_VERSION);
      return 0;
    }
  if (g_variant_dict_contains (options, "show-call"))
    {
      /* the running VibeGram shows its call; without one, nothing to show */
      if (g_application_register (application, NULL, NULL) && g_application_get_is_remote (application))
        g_action_group_activate_action (G_ACTION_GROUP (application), "show-call", NULL);
      return 0;
    }
  background_start = g_variant_dict_contains (options, "background");
  /* already running: --background has nothing to do */
  if (background_start && g_application_register (application, NULL, NULL) &&
      g_application_get_is_remote (application))
    return 0;
  return -1;
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) application = NULL;

  /* the calls' DTLS cap, before anything (TDLib) has started OpenSSL */
  vg_call_media_early_init ();
  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  g_set_application_name (_("VibeGram"));

  application = gtk_application_new ("vibeos.VibeGram", G_APPLICATION_DEFAULT_FLAGS);
  g_application_add_main_option (G_APPLICATION (application), "background", 0, 0, G_OPTION_ARG_NONE,
                                 _("Start with no window, to notify new messages"), NULL);
  g_application_add_main_option (G_APPLICATION (application), "version", 0, 0, G_OPTION_ARG_NONE,
                                 _("Show the version"), NULL);
  /* the call screen's desktop file (vibeos.VibeGram.Call): the shell starts it for a call that comes while the phone
   * is asleep or locked */
  g_application_add_main_option (G_APPLICATION (application), "show-call", 0, 0, G_OPTION_ARG_NONE,
                                 _("Show the call under way"), NULL);
  g_signal_connect (application, "handle-local-options", G_CALLBACK (on_local_options), NULL);
  g_signal_connect (application, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (application, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (application, "shutdown", G_CALLBACK (on_shutdown), NULL);
  return g_application_run (G_APPLICATION (application), argc, argv);
}
