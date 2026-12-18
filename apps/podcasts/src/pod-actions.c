/* pod-actions: see pod-actions.h */
#include "pod-actions.h"
#include "pod-download.h"
#include "pod-player.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <vibeos.h>

/* ---- mobile data, asked as the original asks ---------------------------------------------------------------- */

enum { ASK_CANCEL, ASK_ONCE, ASK_ALWAYS };

typedef struct {
  GtkWidget  *from;             /* weak */
  PodEpisode *episode;
  PodNetUse   use;
} Ask;

static void
ask_free (Ask *ask)
{
  g_clear_weak_pointer (&ask->from);
  g_clear_object (&ask->episode);
  g_free (ask);
}

static void
on_asked (VibeosDialog *dialog, int response, Ask *ask)
{
  if (response == ASK_ONCE || response == ASK_ALWAYS)
    {
      if (response == ASK_ALWAYS)
        g_settings_set_boolean (pod_settings (), ask->use == POD_NET_STREAM ? "mobile-streaming" : "mobile-download",
                                TRUE);
      else
        pod_settings_allow_once (ask->use);
      if (ask->use == POD_NET_STREAM)
        pod_player_play_episode (pod_player_get_default (), ask->episode);
      else
        pod_downloader_add (pod_downloader_get_default (), ask->episode, FALSE);
    }
  ask_free (ask);
}

static void
ask_mobile (GtkWidget *from, PodEpisode *episode, PodNetUse use)
{
  gboolean stream = use == POD_NET_STREAM;
  VibeosDialog *dialog = vibeos_dialog_new (stream ? _("Stream over mobile data?") : _("Download over mobile data?"));
  Ask *ask = g_new0 (Ask, 1);

  vibeos_dialog_set_message (dialog,
                             stream ? _("Streaming over mobile data is off in Settings. This episode can stream this "
                                        "once, or streaming can be allowed from now on.")
                                    : _("Downloading over mobile data is off in Settings. This episode can download "
                                        "this once, or downloads can be allowed from now on."));
  vibeos_dialog_add_button (dialog, _("Cancel"), ASK_CANCEL);
  vibeos_dialog_add_button (dialog, _("Always"), ASK_ALWAYS);
  vibeos_dialog_add_button (dialog, stream ? _("Stream once") : _("Download once"), ASK_ONCE);
  g_set_weak_pointer (&ask->from, from);
  ask->episode = g_object_ref (episode);
  ask->use = use;
  g_signal_connect (dialog, "response", G_CALLBACK (on_asked), ask);
  vibeos_dialog_present (dialog, from);
}

/* ---- one episode --------------------------------------------------------------------------------------------- */

void
pod_action_play (GtkWidget *from, PodEpisode *episode)
{
  PodPlayer *player = pod_player_get_default ();
  PodEpisode *current = pod_player_get_episode (player);

  if (current && current->id == episode->id && pod_player_is_playing (player))
    {
      pod_player_pause (player);
      return;
    }
  /* a video's sound plays here; its picture is for the Video Player (the original plays videos in its own player) */
  pod_player_play_episode (player, episode);
}

void
pod_action_primary (GtkWidget *from, PodEpisode *episode)
{
  PodPlayer *player = pod_player_get_default ();
  PodEpisode *current = pod_player_get_episode (player);

  if (current && current->id == episode->id && pod_player_is_playing (player))
    pod_player_pause (player);
  else if (episode->download == POD_DOWNLOAD_RUNNING || episode->download == POD_DOWNLOAD_QUEUED)
    pod_downloader_cancel (pod_downloader_get_default (), episode);
  else if (pod_episode_is_downloaded (episode) || (current && current->id == episode->id)
           || g_settings_get_boolean (pod_settings (), "prefer-streaming") || pod_episode_is_video (episode))
    pod_action_play (from, episode);
  else
    pod_action_download (from, episode);
}

void
pod_action_download (GtkWidget *from, PodEpisode *episode)
{
  if (pod_episode_is_downloaded (episode))
    return;
  pod_downloader_add (pod_downloader_get_default (), episode, FALSE);
}

void
pod_action_delete (GtkWidget *from, PodEpisode *episode)
{
  PodPlayer *player = pod_player_get_default ();
  PodEpisode *current = pod_player_get_episode (player);

  /* the one playing from its file: it stops first */
  if (current && current->id == episode->id && pod_episode_is_downloaded (episode))
    pod_player_stop (player);
  pod_downloader_delete (pod_downloader_get_default (), episode);
  pod_window_toast (from, _("Download deleted"));
}

static void
one (PodEpisode *episode, GPtrArray **out)
{
  *out = g_ptr_array_new ();
  g_ptr_array_add (*out, episode);
}

typedef struct {
  GPtrArray *episodes;
  PodState   state;
  gboolean   queue;
} Undo;

static void
undo_free (gpointer data)
{
  Undo *u = data;

  g_ptr_array_unref (u->episodes);
  g_free (u);
}

static void
on_undo_queue (gpointer data)
{
  Undo *u = data;

  if (u->queue)
    pod_store_queue_add (pod_store_get_default (), u->episodes, POD_ENQUEUE_BACK, 0);
  else
    pod_store_queue_remove (pod_store_get_default (), u->episodes);
}

static void
on_undo_state (gpointer data)
{
  Undo *u = data;

  pod_store_set_states (pod_store_get_default (), u->episodes, u->state);
}

static Undo *
undo_new (GPtrArray *episodes)
{
  Undo *u = g_new0 (Undo, 1);

  u->episodes = g_ptr_array_new_with_free_func (g_object_unref);
  for (guint i = 0; i < episodes->len; i++)
    g_ptr_array_add (u->episodes, g_object_ref (episodes->pdata[i]));
  return u;
}

void
pod_action_toggle_queue (GtkWidget *from, PodEpisode *episode)
{
  g_autoptr (GPtrArray) list = NULL;
  PodEpisode *current = pod_player_get_episode (pod_player_get_default ());
  Undo *u;

  one (episode, &list);
  u = undo_new (list);
  if (episode->in_queue)
    {
      pod_store_queue_remove (pod_store_get_default (), list);
      u->queue = TRUE;
      pod_window_toast_action (from, _("Removed from the queue"), _("Undo"), on_undo_queue, u, undo_free);
    }
  else
    {
      pod_store_queue_add (pod_store_get_default (), list, g_settings_get_enum (pod_settings (), "enqueue-position"),
                           current ? current->id : 0);
      u->queue = FALSE;
      pod_window_toast_action (from, _("Added to the queue"), _("Undo"), on_undo_queue, u, undo_free);
    }
}

void
pod_action_toggle_played (GtkWidget *from, PodEpisode *episode)
{
  PodStore *store = pod_store_get_default ();
  g_autoptr (GPtrArray) list = NULL;
  Undo *u;

  one (episode, &list);
  u = undo_new (list);
  u->state = episode->state;
  if (episode->state == POD_STATE_PLAYED)
    {
      pod_store_set_state (store, episode, POD_STATE_UNPLAYED);
      undo_free (u);
      return;
    }
  pod_store_set_completed (store, episode);
  /* played: out of the queue, as the original does (and its download, when cleanup says so) */
  pod_store_queue_remove (store, list);
  pod_cleanup ();
  pod_window_toast_action (from, _("Marked as played"), _("Undo"), on_undo_state, u, undo_free);
}

void
pod_action_toggle_favorite (GtkWidget *from, PodEpisode *episode)
{
  pod_store_set_favorite (pod_store_get_default (), episode, !episode->favorite);
  pod_window_toast (from, episode->favorite ? _("Added to favorites") : _("Removed from favorites"));
}

void
pod_action_remove_from_inbox (GtkWidget *from, PodEpisode *episode)
{
  g_autoptr (GPtrArray) list = NULL;
  Undo *u;

  if (episode->state != POD_STATE_NEW)
    return;
  one (episode, &list);
  u = undo_new (list);
  u->state = POD_STATE_NEW;
  pod_store_set_state (pod_store_get_default (), episode, POD_STATE_UNPLAYED);
  pod_window_toast_action (from, _("Removed from the inbox"), _("Undo"), on_undo_state, u, undo_free);
}

void
pod_action_open_url (GtkWidget *from, const char *url)
{
  g_autoptr (GtkUriLauncher) launcher = NULL;
  GtkRoot *root;

  if (!url || !*url)
    return;
  launcher = gtk_uri_launcher_new (url);
  root = from ? gtk_widget_get_root (from) : NULL;
  gtk_uri_launcher_launch (launcher, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, NULL, NULL);
}

/* ---- the menu ------------------------------------------------------------------------------------------------ */

typedef struct {
  GtkWidget  *from;             /* weak */
  PodEpisode *episode;
} MenuItem;

static GPtrArray *menu_items;

static MenuItem *
item_for (GtkWidget *from, PodEpisode *episode)
{
  MenuItem *item = g_new0 (MenuItem, 1);

  g_set_weak_pointer (&item->from, from);
  item->episode = g_object_ref (episode);
  /* kept until the next menu: VibeosMenu does not free what it is given */
  if (!menu_items)
    menu_items = g_ptr_array_new ();
  g_ptr_array_add (menu_items, item);
  return item;
}

static void
menu_items_clear (void)
{
  for (guint i = 0; menu_items && i < menu_items->len; i++)
    {
      MenuItem *item = menu_items->pdata[i];

      g_clear_weak_pointer (&item->from);
      g_object_unref (item->episode);
      g_free (item);
    }
  if (menu_items)
    g_ptr_array_set_size (menu_items, 0);
}

#define ITEM(name, body)                                                                                               \
  static void name (gpointer data)                                                                                     \
  {                                                                                                                    \
    MenuItem *item = data;                                                                                             \
    GtkWidget *from = item->from;                                                                                      \
    PodEpisode *episode = item->episode;                                                                               \
    if (!from)                                                                                                         \
      return;                                                                                                          \
    body;                                                                                                              \
  }

ITEM (menu_play, pod_action_play (from, episode))
ITEM (menu_download, pod_action_download (from, episode))
ITEM (menu_delete, pod_action_delete (from, episode))
ITEM (menu_cancel, pod_downloader_cancel (pod_downloader_get_default (), episode))
ITEM (menu_queue, pod_action_toggle_queue (from, episode))
ITEM (menu_played, pod_action_toggle_played (from, episode))
ITEM (menu_favorite, pod_action_toggle_favorite (from, episode))
ITEM (menu_inbox, pod_action_remove_from_inbox (from, episode))
ITEM (menu_podcast, pod_window_open_feed (from, episode->feed_id))
ITEM (menu_details, pod_window_open_episode (from, episode))
ITEM (menu_website, pod_action_open_url (from, episode->link))
ITEM (menu_reset, pod_store_set_position (pod_store_get_default (), episode, 0, FALSE))

void
pod_action_episode_menu (GtkWidget *from, GtkWidget *anchor, PodEpisode *episode)
{
  VibeosMenu *menu = vibeos_menu_new ();
  PodPlayer *player = pod_player_get_default ();
  PodEpisode *current = pod_player_get_episode (player);
  gboolean playing = current && current->id == episode->id && pod_player_is_playing (player);

  menu_items_clear ();
  vibeos_menu_append (menu, playing ? _("Pause") : pod_episode_is_downloaded (episode) ? _("Play") : _("Stream"),
                      menu_play, item_for (from, episode));
  if (episode->download == POD_DOWNLOAD_RUNNING || episode->download == POD_DOWNLOAD_QUEUED)
    vibeos_menu_append (menu, _("Cancel download"), menu_cancel, item_for (from, episode));
  else if (pod_episode_is_downloaded (episode))
    vibeos_menu_append (menu, _("Delete download"), menu_delete, item_for (from, episode));
  else
    vibeos_menu_append (menu, _("Download"), menu_download, item_for (from, episode));
  vibeos_menu_append (menu, episode->in_queue ? _("Remove from queue") : _("Add to queue"), menu_queue,
                      item_for (from, episode));
  if (episode->state == POD_STATE_NEW)
    vibeos_menu_append (menu, _("Remove from inbox"), menu_inbox, item_for (from, episode));
  vibeos_menu_append (menu, episode->state == POD_STATE_PLAYED ? _("Mark as unplayed") : _("Mark as played"),
                      menu_played, item_for (from, episode));
  if (pod_episode_in_progress (episode))
    vibeos_menu_append (menu, _("Reset playback position"), menu_reset, item_for (from, episode));
  vibeos_menu_append (menu, episode->favorite ? _("Remove from favorites") : _("Add to favorites"), menu_favorite,
                      item_for (from, episode));
  vibeos_menu_append (menu, _("Episode details"), menu_details, item_for (from, episode));
  vibeos_menu_append (menu, _("Open podcast"), menu_podcast, item_for (from, episode));
  if (episode->link && *episode->link)
    vibeos_menu_append (menu, _("Visit website"), menu_website, item_for (from, episode));
  vibeos_menu_present (menu, anchor ? anchor : from);
}

/* ---- many ------------------------------------------------------------------------------------------------------ */

void
pod_action_batch (GtkWidget *from, GPtrArray *episodes, PodBatch what)
{
  PodStore *store = pod_store_get_default ();
  PodDownloader *downloader = pod_downloader_get_default ();
  PodEpisode *current = pod_player_get_episode (pod_player_get_default ());
  g_autofree char *text = NULL;
  guint n = episodes->len;

  if (!n)
    return;
  switch (what)
    {
    case POD_BATCH_QUEUE:
      pod_store_queue_add (store, episodes, g_settings_get_enum (pod_settings (), "enqueue-position"),
                           current ? current->id : 0);
      text = g_strdup_printf (g_dngettext (NULL, "%u episode added to the queue", "%u episodes added to the queue", n),
                              n);
      break;
    case POD_BATCH_UNQUEUE:
      pod_store_queue_remove (store, episodes);
      text = g_strdup_printf (g_dngettext (NULL, "%u episode removed from the queue",
                                           "%u episodes removed from the queue", n), n);
      break;
    case POD_BATCH_PLAYED:
      for (guint i = 0; i < n; i++)
        pod_store_set_completed (store, episodes->pdata[i]);
      pod_store_queue_remove (store, episodes);
      pod_cleanup ();
      text = g_strdup_printf (g_dngettext (NULL, "%u episode marked as played", "%u episodes marked as played", n), n);
      break;
    case POD_BATCH_UNPLAYED:
      pod_store_set_states (store, episodes, POD_STATE_UNPLAYED);
      text = g_strdup_printf (g_dngettext (NULL, "%u episode marked as unplayed", "%u episodes marked as unplayed", n),
                              n);
      break;
    case POD_BATCH_DOWNLOAD:
      for (guint i = 0; i < n; i++)
        pod_downloader_add (downloader, episodes->pdata[i], FALSE);
      break;
    case POD_BATCH_DELETE:
      for (guint i = 0; i < n; i++)
        {
          PodEpisode *e = episodes->pdata[i];

          if (current && current->id == e->id && pod_episode_is_downloaded (e))
            pod_player_stop (pod_player_get_default ());
          pod_downloader_delete (downloader, e);
        }
      text = g_strdup_printf (g_dngettext (NULL, "%u download deleted", "%u downloads deleted", n), n);
      break;
    case POD_BATCH_FAVORITE:
    case POD_BATCH_UNFAVORITE:
      for (guint i = 0; i < n; i++)
        pod_store_set_favorite (store, episodes->pdata[i], what == POD_BATCH_FAVORITE);
      break;
    case POD_BATCH_INBOX_OUT:
      {
        g_autoptr (GPtrArray) news = g_ptr_array_new ();

        for (guint i = 0; i < n; i++)
          if (((PodEpisode *) episodes->pdata[i])->state == POD_STATE_NEW)
            g_ptr_array_add (news, episodes->pdata[i]);
        pod_store_set_states (store, news, POD_STATE_UNPLAYED);
        text = g_strdup_printf (g_dngettext (NULL, "%u episode removed from the inbox",
                                             "%u episodes removed from the inbox", news->len), news->len);
      }
      break;
    }
  if (text)
    pod_window_toast (from, text);
}

/* ---- podcasts ------------------------------------------------------------------------------------------------- */

typedef struct {
  GtkWidget *from;              /* weak */
  gint64     feed_id;
} Remove;

static void
on_remove_answer (VibeosDialog *dialog, int response, Remove *r)
{
  if (response == 1)
    {
      PodStore *store = pod_store_get_default ();
      PodQuery query = { .feed_id = r->feed_id, .downloads = TRUE };
      g_autoptr (GPtrArray) downloads = pod_store_episodes (store, &query);
      PodEpisode *current = pod_player_get_episode (pod_player_get_default ());

      if (current && current->feed_id == r->feed_id)
        pod_player_stop (pod_player_get_default ());
      for (guint i = 0; i < downloads->len; i++)
        pod_downloader_delete (pod_downloader_get_default (), downloads->pdata[i]);
      pod_store_remove_feed (store, r->feed_id);
      if (r->from)
        {
          GtkWidget *from = r->from;

          /* off the podcast's page, which is no more */
          pod_window_show_tab (from, POD_TAB_SUBSCRIPTIONS);
          pod_window_toast (from, _("Podcast removed"));
        }
    }
  g_clear_weak_pointer (&r->from);
  g_free (r);
}

void
pod_action_remove_feed (GtkWidget *from, gint64 feed_id)
{
  g_autoptr (PodFeed) feed = pod_store_feed (pod_store_get_default (), feed_id);
  VibeosDialog *dialog;
  g_autofree char *message = NULL;
  Remove *r;

  if (!feed)
    return;
  dialog = vibeos_dialog_new (_("Remove podcast?"));
  /* TRANSLATORS: %s is the podcast's title */
  message = g_strdup_printf (_("“%s”, its episodes and their downloads will be removed from this device."),
                             pod_feed_get_title (feed));
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("Cancel"), 0);
  vibeos_dialog_add_button (dialog, _("Remove"), 1);
  r = g_new0 (Remove, 1);
  g_set_weak_pointer (&r->from, from);
  r->feed_id = feed_id;
  g_signal_connect (dialog, "response", G_CALLBACK (on_remove_answer), r);
  vibeos_dialog_present (dialog, from);
}

static void
on_refreshed (PodRefresher *refresher, guint found, gpointer data)
{
  GtkWidget *window = data;
  g_autofree char *text = NULL;

  g_signal_handlers_disconnect_by_func (refresher, on_refreshed, data);
  if (found)
    text = g_strdup_printf (g_dngettext (NULL, "%u new episode", "%u new episodes", found), found);
  pod_window_toast (window, found ? text : _("No new episodes"));
  g_object_unref (window);
}

void
pod_action_refresh_all (GtkWidget *from)
{
  PodRefresher *refresher = pod_refresher_get_default ();
  GtkRoot *root = gtk_widget_get_root (from);

  if (!root || pod_refresher_busy (refresher))
    return;
  g_signal_connect (refresher, "finished", G_CALLBACK (on_refreshed), g_object_ref (root));
  pod_refresher_refresh_all (refresher, TRUE);
}

/* ---- the window's watch ----------------------------------------------------------------------------------------- */

static void
on_player_blocked (PodPlayer *player, PodEpisode *episode, GtkWidget *window)
{
  ask_mobile (window, episode, POD_NET_STREAM);
}

static void
on_download_blocked (PodDownloader *downloader, PodEpisode *episode, GtkWidget *window)
{
  ask_mobile (window, episode, POD_NET_DOWNLOAD);
}

static void
on_player_error (PodPlayer *player, const char *message, GtkWidget *window)
{
  pod_window_toast (window, _("The episode could not be played"));
}

static void
on_download_finished (PodDownloader *downloader, PodEpisode *episode, gboolean ok, GtkWidget *window)
{
  g_autofree char *text = NULL;

  /* a failure the user did not cause (a cancel leaves no error) */
  if (ok || episode->download != POD_DOWNLOAD_FAILED)
    return;
  /* TRANSLATORS: %s is the episode's title */
  text = g_strdup_printf (_("Download failed: %s"), episode->title ? episode->title : "");
  pod_window_toast (window, text);
}

void
pod_actions_watch (GtkWidget *window)
{
  g_signal_connect_object (pod_player_get_default (), "blocked", G_CALLBACK (on_player_blocked), window, 0);
  g_signal_connect_object (pod_player_get_default (), "error", G_CALLBACK (on_player_error), window, 0);
  g_signal_connect_object (pod_downloader_get_default (), "blocked", G_CALLBACK (on_download_blocked), window, 0);
  g_signal_connect_object (pod_downloader_get_default (), "finished", G_CALLBACK (on_download_finished), window, 0);
}
