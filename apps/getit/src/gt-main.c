/* vibeos-getit: Getit, VibeOS's BitTorrent client, after the Android app most phones use for torrents.
 *
 * The app is the window; the downloads are the daemon's (vibeos-getit-daemon, gt-daemon.c), so they go on with the
 * window closed. vibeos.Getit is D-Bus activatable and the system's app for .torrent files and magnet: links: a file
 * or link opened with it shows the add page.
 *
 * Getit finds no torrents: they come only from a .torrent file, a magnet link or a web address the user gives. */
#include "gt-window.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <vibeos.h>

#define GT_APP_ID "vibeos.Getit"

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer app)
{
  g_application_quit (app);
}

static GtkWidget *
the_window (GApplication *app)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

  return window ? GTK_WIDGET (window) : gt_window_new (GTK_APPLICATION (app));
}

/* app.show-torrent("ID"): a finished download's notification */
static void
on_show_torrent (GSimpleAction *action, GVariant *parameter, gpointer app)
{
  GtkWidget *window = the_window (app);

  gt_window_show_torrent (window, g_variant_get_string (parameter, NULL));
  gtk_window_present (GTK_WINDOW (window));
}

static void
on_startup (GApplication *app, gpointer data)
{
  static const GActionEntry actions[] = {
    { "quit", on_quit, NULL, NULL, NULL },
    { "show-torrent", on_show_torrent, "s", NULL, NULL },
  };
  static const char *const quit_accels[] = { "<Control>q", NULL };

  g_action_map_add_action_entries (G_ACTION_MAP (app), actions, G_N_ELEMENTS (actions), app);
  gtk_application_set_accels_for_action (GTK_APPLICATION (app), "app.quit", quit_accels);
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Getit/getit.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

static void
on_activate (GApplication *app, gpointer data)
{
  gtk_window_present (GTK_WINDOW (the_window (app)));
}

static void
on_open (GApplication *app, GFile **files, int n_files, const char *hint, gpointer data)
{
  GtkWidget *window = the_window (app);

  gtk_window_present (GTK_WINDOW (window));
  for (int i = 0; i < n_files; i++)
    {
      g_autofree char *uri = g_file_get_uri (files[i]);
      gt_window_open_uri (window, uri);
    }
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain ("vibeos-getit", LOCALEDIR);
  bind_textdomain_codeset ("vibeos-getit", "UTF-8");
  textdomain ("vibeos-getit");
  g_set_application_name (_("Getit"));
  app = gtk_application_new (GT_APP_ID, G_APPLICATION_HANDLES_OPEN);
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "open", G_CALLBACK (on_open), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
