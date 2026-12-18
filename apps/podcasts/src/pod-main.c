/* vibeos-podcasts: Podcasts.
 *
 * One process plays, downloads and refreshes, with its window or without: closing the window while an episode plays
 * leaves it playing (the app stays while it plays, and for a while after it was paused, so that the shell's media
 * controls and the lock screen can carry on with it), and while downloads or a refresh run.
 *
 *   vibeos-podcasts            the window
 *   vibeos-podcasts --refresh  the periodic refresh, from the user timer (vibeos-podcasts-refresh.timer): when the
 *                              update interval has passed, the podcasts are refreshed and the auto downloads made,
 *                              without a window; in the app's process if it is running
 *
 * POD_STEPS in the environment walks the window through screens (pod-window.h), for screenshots. */
#include "pod-download.h"
#include "pod-focus.h"
#include "pod-mpris.h"
#include "pod-player.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <string.h>
#include <vibeos.h>

#define POD_APP_ID "vibeos.Podcasts"
/* held this long after the episode was paused with no window (minutes) */
#define LINGER_MINUTES 15

static gboolean background_start;       /* --refresh started this process: no window */
static gboolean held_playing, held_work;
static guint linger;

static void
release_playing (GApplication *app)
{
  if (held_playing)
    {
      held_playing = FALSE;
      g_application_release (app);
    }
}

static gboolean
on_linger_over (gpointer data)
{
  linger = 0;
  release_playing (data);
  return G_SOURCE_REMOVE;
}

/* held while an episode plays, and a while after a pause */
static void
on_player_state (PodPlayer *player, GApplication *app)
{
  gboolean playing = pod_player_is_playing (player);

  g_clear_handle_id (&linger, g_source_remove);
  if (playing && !held_playing)
    {
      held_playing = TRUE;
      g_application_hold (app);
    }
  else if (!playing && held_playing)
    {
      if (pod_player_get_episode (player))
        linger = g_timeout_add_seconds (LINGER_MINUTES * 60, on_linger_over, app);
      else
        release_playing (app);
    }
}

/* held while downloads or a refresh run */
static void
on_work_changed (GApplication *app)
{
  gboolean busy = pod_downloader_busy (pod_downloader_get_default ())
                  || pod_refresher_busy (pod_refresher_get_default ());

  if (busy && !held_work)
    {
      held_work = TRUE;
      g_application_hold (app);
    }
  else if (!busy && held_work)
    {
      held_work = FALSE;
      g_application_release (app);
    }
}

static void
on_refresh_finished (PodRefresher *refresher, guint found, GApplication *app)
{
  /* the auto downloads it started hold the app on their own */
  on_work_changed (app);
}

static void
raise_window (gpointer data)
{
  g_application_activate (G_APPLICATION (data));
}

static void
refresh_if_due (GApplication *app)
{
  PodRefresher *refresher = pod_refresher_get_default ();

  if (pod_refresher_due (refresher))
    pod_refresher_refresh_all (refresher, FALSE);
  else
    /* not due: what is waiting to download may go now (Wi-Fi came) */
    pod_auto_download ();
  on_work_changed (app);
}

static void
on_refresh_action (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  refresh_if_due (data);
}

static void
on_startup (GApplication *app, gpointer data)
{
  GDBusConnection *bus = g_application_get_dbus_connection (app);
  g_autofree char *last = NULL;

  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Podcasts/podcasts.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/lists.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/add.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/player.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/feeds.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/settings.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  pod_store_get_default ();
  g_signal_connect (pod_player_get_default (), "state-changed", G_CALLBACK (on_player_state), app);
  g_signal_connect_swapped (pod_downloader_get_default (), "idle", G_CALLBACK (on_work_changed), app);
  g_signal_connect_swapped (pod_refresher_get_default (), "started", G_CALLBACK (on_work_changed), app);
  g_signal_connect (pod_refresher_get_default (), "finished", G_CALLBACK (on_refresh_finished), app);
  /* the shell's media controls, the lock screen, a headset; and making way for calls and alarms */
  pod_mpris_start (bus, raise_window, app);
  pod_focus_start (bus);
  /* the last episode waits in the mini player, where it was left */
  last = background_start ? NULL : pod_store_get_meta (pod_store_get_default (), "last-episode");
  if (last)
    {
      g_autoptr (PodEpisode) episode = pod_store_episode (pod_store_get_default (), g_ascii_strtoll (last, NULL, 10));

      if (episode)
        pod_player_load_episode (pod_player_get_default (), episode);
    }
  /* downloads the app was closed in the middle of */
  pod_downloader_resume_all (pod_downloader_get_default ());
  on_work_changed (app);
}

static void
on_activate (GApplication *app, gpointer data)
{
  GtkWindow *window;
  const char *steps = g_getenv ("POD_STEPS");

  if (background_start)
    {
      background_start = FALSE;
      refresh_if_due (app);
      return;
    }
  window = gtk_application_get_active_window (GTK_APPLICATION (app));
  if (!window)
    {
      window = GTK_WINDOW (pod_window_new (GTK_APPLICATION (app)));
      if (steps && *steps)
        pod_window_run_steps (GTK_WIDGET (window), steps);
      /* an interval passed while the app was closed: as the original, new episodes are looked for on opening */
      if (pod_refresher_due (pod_refresher_get_default ()))
        pod_refresher_refresh_all (pod_refresher_get_default (), FALSE);
    }
  gtk_window_present (window);
}

static int
on_local_options (GApplication *app, GVariantDict *options, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *why = NULL;

  /* Its settings not there yet, or older than the app: the package is being installed or upgraded, and dpkg's trigger
   * has not compiled the schemas yet. Reading them would abort the app (a timer's refresh did, at its install on the
   * S10e, 2026-12-18): a refresh waits for the next time, quietly; the window says why it cannot open. */
  if (!pod_settings_available (&why))
    {
      if (g_variant_dict_contains (options, "refresh"))
        {
          g_printerr ("vibeos-podcasts: no refresh now, %s: Podcasts is being installed or upgraded\n", why);
          return 0;
        }
      g_printerr ("vibeos-podcasts: cannot start, %s\n", why);
      return 1;
    }
  if (!g_variant_dict_contains (options, "refresh"))
    return -1;
  /* set before registering, which starts the app up: no episode loaded for a refresh */
  background_start = TRUE;
  if (!g_application_register (app, NULL, &error))
    {
      g_printerr ("vibeos-podcasts: %s\n", error->message);
      return 1;
    }
  /* running already: it refreshes, this one goes */
  if (g_application_get_is_remote (app))
    {
      g_action_group_activate_action (G_ACTION_GROUP (app), "refresh", NULL);
      return 0;
    }
  return -1;
}

static void
on_shutdown (GApplication *app, gpointer data)
{
  PodPlayer *player = pod_player_get_default ();

  /* its place kept */
  if (pod_player_get_episode (player))
    pod_player_pause (player);
  pod_mpris_stop ();
  pod_focus_stop ();
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  g_autoptr (GSimpleAction) refresh = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  app = gtk_application_new (POD_APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_application_add_main_option (G_APPLICATION (app), "refresh", 0, 0, G_OPTION_ARG_NONE,
                                 "Look for new episodes when the update interval has passed, without a window", NULL);
  g_signal_connect (app, "handle-local-options", G_CALLBACK (on_local_options), NULL);
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);
  refresh = g_simple_action_new ("refresh", NULL);
  g_signal_connect (refresh, "activate", G_CALLBACK (on_refresh_action), app);
  g_action_map_add_action (G_ACTION_MAP (app), G_ACTION (refresh));
  return g_application_run (G_APPLICATION (app), argc, argv);
}
