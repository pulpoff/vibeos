/* pod-player: see pod-player.h */
#include "pod-player.h"
#include "pod-download.h"
#include "pod-net.h"
#include "pod-parse.h"
#include "pod-refresh.h"
#include "pod-settings.h"

#include <gio/gunixfdlist.h>
#include <gst/gst.h>
#include <json-glib/json-glib.h>
#include <unistd.h>

#define TICK_MS 250
#define SAVE_EVERY_US (5 * G_USEC_PER_SEC)
#define FADE_MS 10000
/* playbin's flags: sound, and its own volume */
#define PLAY_FLAG_AUDIO 0x2
#define PLAY_FLAG_SOFT_VOLUME 0x10

struct _PodPlayer {
  GObject      parent_instance;
  GstElement  *playbin;
  guint        bus_watch, tick;
  PodEpisode  *episode;
  PodPlayerState state;
  gboolean     want_play, prerolled, buffering, seek_pending;
  gboolean     opened;          /* the pipeline given the episode (a loaded one waits for play: no network meanwhile) */
  gint64       pending_seek, position, duration, last_counted, outro_at;
  gint64       last_saved;
  double       speed, volume;
  GPtrArray   *chapters;
  int          chapter;
  GCancellable *chapters_cancel;
  /* the sleep timer: when it ends (monotonic µs), or at the episode's end; off */
  gboolean     sleep_on, sleep_end_of_episode;
  gint64       sleep_until;
  /* logind's sleep inhibitor */
  int          inhibit_fd;
  gboolean     inhibit_pending;
};

enum { STATE_CHANGED, EPISODE_CHANGED, POSITION, CHAPTERS_CHANGED, SLEEP_CHANGED, BLOCKED, ERROR, SEEKED,
       N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (PodPlayer, pod_player, G_TYPE_OBJECT)

static void
pod_player_class_init (PodPlayerClass *klass)
{
  GType type = G_TYPE_FROM_CLASS (klass);

  signals[STATE_CHANGED] = g_signal_new ("state-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 0);
  signals[EPISODE_CHANGED] = g_signal_new ("episode-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                           G_TYPE_NONE, 0);
  signals[POSITION] = g_signal_new ("position", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                    G_TYPE_INT64);
  signals[CHAPTERS_CHANGED] = g_signal_new ("chapters-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                            G_TYPE_NONE, 0);
  signals[SLEEP_CHANGED] = g_signal_new ("sleep-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 0);
  signals[BLOCKED] = g_signal_new ("blocked", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                   POD_TYPE_EPISODE);
  signals[ERROR] = g_signal_new ("error", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                 G_TYPE_STRING);
  signals[SEEKED] = g_signal_new ("seeked", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                  G_TYPE_INT64);
}

static void
pod_player_init (PodPlayer *self)
{
  self->speed = 1;
  self->volume = 1;
  self->chapter = -1;
  self->inhibit_fd = -1;
}

/* ---- chapters as the store keeps them ----------------------------------------------------------------------- */

GPtrArray *
pod_chapters_from_json (const char *json)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonArray *array;
  GPtrArray *chapters;

  if (!json || !json_parser_load_from_data (parser, json, -1, NULL) || !JSON_NODE_HOLDS_ARRAY (json_parser_get_root (parser)))
    return NULL;
  array = json_node_get_array (json_parser_get_root (parser));
  chapters = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_chapter_free);
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonObject *o = json_array_get_object_element (array, i);
      PodChapter *c;

      if (!o)
        continue;
      c = pod_chapter_new (json_object_get_int_member_with_default (o, "start", 0),
                           json_object_get_string_member_with_default (o, "title", ""));
      c->url = g_strdup (json_object_get_string_member_with_default (o, "url", NULL));
      c->image = g_strdup (json_object_get_string_member_with_default (o, "image", NULL));
      g_ptr_array_add (chapters, c);
    }
  if (!chapters->len)
    g_clear_pointer (&chapters, g_ptr_array_unref);
  return chapters;
}

char *
pod_chapters_to_json (GPtrArray *chapters)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonNode) root = NULL;

  json_builder_begin_array (b);
  for (guint i = 0; chapters && i < chapters->len; i++)
    {
      PodChapter *c = g_ptr_array_index (chapters, i);

      json_builder_begin_object (b);
      json_builder_set_member_name (b, "start");
      json_builder_add_int_value (b, c->start_ms);
      json_builder_set_member_name (b, "title");
      json_builder_add_string_value (b, c->title ? c->title : "");
      if (c->url)
        {
          json_builder_set_member_name (b, "url");
          json_builder_add_string_value (b, c->url);
        }
      if (c->image)
        {
          json_builder_set_member_name (b, "image");
          json_builder_add_string_value (b, c->image);
        }
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  root = json_builder_get_root (b);
  return json_to_string (root, FALSE);
}

/* the chapter playing at the position: the last one begun (half a second early, as a seek to its start lands) */
static int
chapter_at (PodPlayer *self)
{
  int now = -1;

  for (guint i = 0; self->chapters && i < self->chapters->len; i++)
    if (((PodChapter *) g_ptr_array_index (self->chapters, i))->start_ms <= self->position + 500)
      now = i;
  return now;
}

static void
set_chapters (PodPlayer *self, GPtrArray *chapters)
{
  g_clear_pointer (&self->chapters, g_ptr_array_unref);
  self->chapters = chapters;
  self->chapter = chapter_at (self);
  g_signal_emit (self, signals[CHAPTERS_CHANGED], 0);
}

static void
on_chapters_fetched (GObject *source, GAsyncResult *result, gpointer data)
{
  PodPlayer *self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  GPtrArray *chapters;
  gsize size;
  const char *bytes;

  if (!fetch || !fetch->body || !self->episode)
    return;
  bytes = g_bytes_get_data (fetch->body, &size);
  chapters = pod_chapters_parse_json (bytes, size, NULL);
  if (!chapters)
    return;
  {
    g_autofree char *json = pod_chapters_to_json (chapters);

    pod_store_set_chapters (pod_store_get_default (), self->episode, json);
  }
  set_chapters (self, chapters);
}

static void
read_id3_in_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  GPtrArray *chapters = pod_chapters_read_file (data);

  g_task_return_pointer (task, chapters, chapters ? (GDestroyNotify) g_ptr_array_unref : NULL);
}

static void
on_id3_read (GObject *source, GAsyncResult *result, gpointer data)
{
  PodPlayer *self = POD_PLAYER (source);
  GPtrArray *chapters = g_task_propagate_pointer (G_TASK (result), NULL);
  PodEpisode *episode = data;

  if (!chapters)
    return;
  if (self->episode != episode || self->chapters)
    {
      g_ptr_array_unref (chapters);
      return;
    }
  {
    g_autofree char *json = pod_chapters_to_json (chapters);

    pod_store_set_chapters (pod_store_get_default (), episode, json);
  }
  set_chapters (self, chapters);
}

static void
load_chapters (PodPlayer *self)
{
  PodEpisode *e = self->episode;

  g_cancellable_cancel (self->chapters_cancel);
  g_clear_object (&self->chapters_cancel);
  set_chapters (self, pod_chapters_from_json (e->chapters));
  if (self->chapters)
    return;
  self->chapters_cancel = g_cancellable_new ();
  /* a small file, fetched where pictures may be */
  if (e->chapters_url && (!e->chapters_type || g_strrstr (e->chapters_type, "json"))
      && pod_settings_net_allowed (POD_NET_IMAGES))
    pod_net_fetch (e->chapters_url, NULL, NULL, 4 * 1024 * 1024, self->chapters_cancel, on_chapters_fetched, self);
  else if (pod_episode_is_downloaded (e))
    {
      GTask *task = g_task_new (self, self->chapters_cancel, on_id3_read, e);

      g_task_set_task_data (task, g_strdup (e->file), g_free);
      g_task_run_in_thread (task, read_id3_in_thread);
      g_object_unref (task);
    }
}

/* ---- the sleep inhibitor ---------------------------------------------------------------------------------------- */

static void
on_inhibited (GObject *source, GAsyncResult *result, gpointer data)
{
  PodPlayer *self = data;
  g_autoptr (GUnixFDList) fds = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), &fds,
                                                                                 result, NULL);

  self->inhibit_pending = FALSE;
  if (!reply || !fds)
    return;
  {
    int fd = g_unix_fd_list_get (fds, 0, NULL);

    /* playing stopped while it was asked for: let it go at once */
    if (self->state != POD_PLAYER_PLAYING && self->state != POD_PLAYER_BUFFERING)
      close (fd);
    else if (self->inhibit_fd < 0)
      self->inhibit_fd = fd;
    else
      close (fd);
  }
}

static void
sync_inhibit (PodPlayer *self)
{
  gboolean want = self->state == POD_PLAYER_PLAYING || self->state == POD_PLAYER_BUFFERING;
  GDBusConnection *bus;

  if (!want && self->inhibit_fd >= 0)
    {
      close (self->inhibit_fd);
      self->inhibit_fd = -1;
    }
  if (!want || self->inhibit_fd >= 0 || self->inhibit_pending || g_getenv ("POD_NO_INHIBIT"))
    return;
  bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (!bus)
    return;
  self->inhibit_pending = TRUE;
  g_dbus_connection_call_with_unix_fd_list (bus, "org.freedesktop.login1", "/org/freedesktop/login1",
                                            "org.freedesktop.login1.Manager", "Inhibit",
                                            g_variant_new ("(ssss)", "sleep", "Podcasts", "An episode is playing",
                                                           "block"),
                                            G_VARIANT_TYPE ("(h)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                                            on_inhibited, self);
  g_object_unref (bus);
}

/* ---- state ------------------------------------------------------------------------------------------------------ */

static void
set_state (PodPlayer *self, PodPlayerState state)
{
  if (self->state == state)
    return;
  self->state = state;
  sync_inhibit (self);
  g_signal_emit (self, signals[STATE_CHANGED], 0);
}

static gint64
query_position (PodPlayer *self)
{
  gint64 pos = 0;

  if (self->seek_pending || !self->prerolled)
    return self->pending_seek >= 0 ? self->pending_seek : self->position;
  if (gst_element_query_position (self->playbin, GST_FORMAT_TIME, &pos) && pos >= 0)
    return pos / GST_MSECOND;
  return self->position;
}

static void
update_duration (PodPlayer *self)
{
  gint64 dur = 0;

  if (gst_element_query_duration (self->playbin, GST_FORMAT_TIME, &dur) && dur > 0)
    {
      self->duration = dur / GST_MSECOND;
      if (self->episode)
        pod_store_set_duration (pod_store_get_default (), self->episode, self->duration);
    }
}

static void
save_position (PodPlayer *self)
{
  if (!self->episode || self->episode->state == POD_STATE_PLAYED)
    return;
  self->last_saved = g_get_monotonic_time ();
  pod_store_set_position (pod_store_get_default (), self->episode, self->position, TRUE);
}

static void
do_seek (PodPlayer *self, gint64 position_ms)
{
  GstSeekFlags flags = GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE;

  if (!self->prerolled)
    {
      self->pending_seek = position_ms;
      return;
    }
  self->seek_pending = TRUE;
  self->pending_seek = position_ms;
  if (!gst_element_seek (self->playbin, self->speed, GST_FORMAT_TIME, flags, GST_SEEK_TYPE_SET,
                         position_ms * GST_MSECOND, GST_SEEK_TYPE_NONE, GST_CLOCK_TIME_NONE))
    {
      self->seek_pending = FALSE;
      self->pending_seek = -1;
    }
}

static void
update_chapter (PodPlayer *self)
{
  int now = chapter_at (self);

  if (now != self->chapter)
    {
      self->chapter = now;
      g_signal_emit (self, signals[CHAPTERS_CHANGED], 0);
    }
}

static void on_ended (PodPlayer *self);

static void
apply_volume (PodPlayer *self, double factor)
{
  g_object_set (self->playbin, "volume", CLAMP (self->volume * factor, 0, 1), NULL);
}

static gboolean
tick (gpointer data)
{
  PodPlayer *self = data;
  gint64 pos = query_position (self), now = g_get_monotonic_time ();

  /* the time listened: what the position moved by while playing, not a seek's jump */
  if (self->state == POD_PLAYER_PLAYING && self->episode && self->last_counted >= 0)
    {
      gint64 moved = pos - self->last_counted;

      if (moved > 0 && moved < 4 * TICK_MS * MAX (self->speed, 1))
        pod_store_add_played (pod_store_get_default (), self->episode, moved);
    }
  self->last_counted = pos;
  self->position = pos;
  g_signal_emit (self, signals[POSITION], 0, pos);
  update_chapter (self);
  if (now - self->last_saved >= SAVE_EVERY_US)
    save_position (self);
  /* the podcast's outro skipped: the end comes early */
  if (self->outro_at > 0 && pos >= self->outro_at && self->state == POD_PLAYER_PLAYING)
    {
      on_ended (self);
      return G_SOURCE_CONTINUE;
    }
  if (self->sleep_on && !self->sleep_end_of_episode)
    {
      gint64 left = (self->sleep_until - now) / 1000;

      if (left <= 0)
        {
          self->sleep_on = FALSE;
          pod_player_pause (self);
          apply_volume (self, 1);
          g_signal_emit (self, signals[SLEEP_CHANGED], 0);
        }
      else if (left < FADE_MS && g_settings_get_boolean (pod_settings (), "sleep-timer-fade"))
        apply_volume (self, (double) left / FADE_MS);
    }
  return G_SOURCE_CONTINUE;
}

static void
sync_tick (PodPlayer *self)
{
  gboolean want = self->state == POD_PLAYER_PLAYING;

  if (want && !self->tick)
    {
      self->last_counted = query_position (self);
      self->tick = g_timeout_add (TICK_MS, tick, self);
    }
  else if (!want && self->tick)
    g_clear_handle_id (&self->tick, g_source_remove);
}

static void
go (PodPlayer *self)
{
  GstState target = self->want_play && !self->buffering ? GST_STATE_PLAYING : GST_STATE_PAUSED;

  gst_element_set_state (self->playbin, target);
  if (self->want_play)
    set_state (self, self->buffering || !self->prerolled ? POD_PLAYER_BUFFERING : POD_PLAYER_PLAYING);
  else
    set_state (self, POD_PLAYER_PAUSED);
  sync_tick (self);
}

/* ---- the bus ---------------------------------------------------------------------------------------------------- */

static void
on_toc (PodPlayer *self, GstToc *toc)
{
  GList *entries = gst_toc_get_entries (toc);
  GPtrArray *chapters;

  if (self->chapters)
    return;
  /* an edition holds the chapters, or they are the TOC's own entries */
  if (entries && gst_toc_entry_get_entry_type (entries->data) == GST_TOC_ENTRY_TYPE_EDITION)
    entries = gst_toc_entry_get_sub_entries (entries->data);
  chapters = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_chapter_free);
  for (GList *l = entries; l; l = l->next)
    {
      gint64 start = 0, stop = 0;
      GstTagList *tags = gst_toc_entry_get_tags (l->data);
      g_autofree char *title = NULL;

      gst_toc_entry_get_start_stop_times (l->data, &start, &stop);
      if (tags)
        gst_tag_list_get_string (tags, GST_TAG_TITLE, &title);
      g_ptr_array_add (chapters, pod_chapter_new (start / GST_MSECOND, title ? title : ""));
    }
  if (chapters->len)
    set_chapters (self, chapters);
  else
    g_ptr_array_unref (chapters);
}

static gboolean
on_bus (GstBus *bus, GstMessage *msg, gpointer data)
{
  PodPlayer *self = data;

  switch (GST_MESSAGE_TYPE (msg))
    {
    case GST_MESSAGE_ASYNC_DONE:
      if (!self->prerolled)
        {
          self->prerolled = TRUE;
          update_duration (self);
          if (self->pending_seek >= 0 || self->speed != 1)
            do_seek (self, MAX (self->pending_seek, 0));
          go (self);
        }
      else if (self->seek_pending)
        {
          self->seek_pending = FALSE;
          self->position = self->pending_seek;
          self->pending_seek = -1;
          self->last_counted = self->position;
          g_signal_emit (self, signals[SEEKED], 0, self->position);
          g_signal_emit (self, signals[POSITION], 0, self->position);
          update_chapter (self);
        }
      break;
    case GST_MESSAGE_DURATION_CHANGED:
      update_duration (self);
      break;
    case GST_MESSAGE_BUFFERING:
      {
        int percent = 100;

        gst_message_parse_buffering (msg, &percent);
        if ((percent < 100) != self->buffering)
          {
            self->buffering = percent < 100;
            if (self->prerolled)
              go (self);
          }
      }
      break;
    case GST_MESSAGE_STATE_CHANGED:
      if (GST_MESSAGE_SRC (msg) == GST_OBJECT (self->playbin))
        {
          GstState old, now;

          gst_message_parse_state_changed (msg, &old, &now, NULL);
          if (now == GST_STATE_PLAYING && self->want_play)
            {
              set_state (self, POD_PLAYER_PLAYING);
              sync_tick (self);
            }
        }
      break;
    case GST_MESSAGE_TOC:
      {
        GstToc *toc = NULL;

        gst_message_parse_toc (msg, &toc, NULL);
        if (toc)
          {
            on_toc (self, toc);
            gst_toc_unref (toc);
          }
      }
      break;
    case GST_MESSAGE_EOS:
      on_ended (self);
      break;
    case GST_MESSAGE_ERROR:
      {
        g_autoptr (GError) error = NULL;
        g_autofree char *debug = NULL;

        gst_message_parse_error (msg, &error, &debug);
        g_warning ("playing %s: %s (%s)", self->episode ? self->episode->title : "?", error->message,
                   debug ? debug : "");
        save_position (self);
        self->want_play = FALSE;
        gst_element_set_state (self->playbin, GST_STATE_NULL);
        self->prerolled = self->opened = FALSE;
        set_state (self, POD_PLAYER_PAUSED);
        sync_tick (self);
        g_signal_emit (self, signals[ERROR], 0, error->message);
      }
      break;
    default:
      break;
    }
  return G_SOURCE_CONTINUE;
}

static GstElement *
make_sink (void)
{
  const char *name = g_getenv ("POD_AUDIO_SINK");
  GstElement *sink;

  if (name && *name)
    {
      sink = gst_element_factory_make (name, NULL);
      if (sink && g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "sync"))
        g_object_set (sink, "sync", TRUE, NULL);
      return sink;
    }
  sink = gst_element_factory_make ("pulsesink", NULL);
  if (sink)
    {
      /* a role, so that the phone's policy treats it as media (ducked under directions, its own volume) */
      GstStructure *props = gst_structure_new ("props", "media.role", G_TYPE_STRING, "music",
                                               "application.id", G_TYPE_STRING, "vibeos.Podcasts",
                                               "application.name", G_TYPE_STRING, "Podcasts", NULL);

      g_object_set (sink, "stream-properties", props, "client-name", "Podcasts", NULL);
      gst_structure_free (props);
      return sink;
    }
  return gst_element_factory_make ("autoaudiosink", NULL);
}

PodPlayer *
pod_player_get_default (void)
{
  static PodPlayer *player;

  if (!player)
    {
      GstElement *filter;
      GstBus *bus;

      gst_init (NULL, NULL);
      player = g_object_new (POD_TYPE_PLAYER, NULL);
      player->playbin = gst_element_factory_make ("playbin", "podcast");
      if (!player->playbin)
        {
          g_warning ("GStreamer's playbin is not there: nothing can play");
          return player;
        }
      g_object_set (player->playbin, "flags", PLAY_FLAG_AUDIO | PLAY_FLAG_SOFT_VOLUME, "audio-sink", make_sink (),
                    NULL);
      /* other speeds at the voice's own pitch */
      filter = gst_element_factory_make ("scaletempo", NULL);
      if (filter)
        g_object_set (player->playbin, "audio-filter", filter, NULL);
      bus = gst_element_get_bus (player->playbin);
      player->bus_watch = gst_bus_add_watch (bus, on_bus, player);
      gst_object_unref (bus);
      player->speed = g_settings_get_double (pod_settings (), "speed");
    }
  return player;
}

/* ---- loading ---------------------------------------------------------------------------------------------------- */

static double
speed_for (PodEpisode *episode)
{
  g_autoptr (PodFeed) feed = pod_store_feed (pod_store_get_default (), episode->feed_id);

  if (feed && feed->speed > 0)
    return feed->speed;
  return g_settings_get_double (pod_settings (), "speed");
}

/* what was playing is left: its place kept, or marked played when it was all but over */
static void
leave_episode (PodPlayer *self)
{
  guint smart;

  if (!self->episode)
    return;
  self->position = query_position (self);
  smart = g_settings_get_uint (pod_settings (), "smart-mark-played");
  if (smart && self->duration > 0 && self->position > 0 && self->duration - self->position < (gint64) smart * 1000)
    {
      g_autoptr (GPtrArray) one = g_ptr_array_new ();

      pod_store_set_completed (pod_store_get_default (), self->episode);
      g_ptr_array_add (one, self->episode);
      pod_store_queue_remove (pod_store_get_default (), one);
    }
  else
    save_position (self);
}

static gboolean
load (PodPlayer *self, PodEpisode *episode, gboolean play)
{
  g_autofree char *uri = NULL;
  g_autoptr (PodFeed) feed = NULL;
  gint64 start;

  if (!self->playbin)
    return FALSE;
  if (pod_episode_is_downloaded (episode) && g_file_test (episode->file, G_FILE_TEST_EXISTS))
    uri = gst_filename_to_uri (episode->file, NULL);
  else
    {
      if (play && !pod_settings_net_allowed (POD_NET_STREAM))
        {
          g_signal_emit (self, signals[BLOCKED], 0, episode);
          return FALSE;
        }
      uri = g_strdup (episode->url);
    }
  if (!uri)
    return FALSE;
  leave_episode (self);
  gst_element_set_state (self->playbin, GST_STATE_NULL);
  g_set_object (&self->episode, episode);
  feed = pod_store_feed (pod_store_get_default (), episode->feed_id);
  self->prerolled = self->seek_pending = self->buffering = FALSE;
  self->duration = episode->duration_ms;
  start = episode->state == POD_STATE_PLAYED ? 0 : episode->position_ms;
  if (start <= 0 && feed && feed->skip_intro > 0)
    start = feed->skip_intro * 1000;
  self->position = start;
  self->pending_seek = start > 0 ? start : -1;
  self->last_counted = -1;
  self->outro_at = 0;
  if (feed && feed->skip_outro > 0 && episode->duration_ms > feed->skip_outro * 1000)
    self->outro_at = episode->duration_ms - feed->skip_outro * 1000;
  self->speed = speed_for (episode);
  self->want_play = play;
  self->last_saved = g_get_monotonic_time ();
  apply_volume (self, 1);
  g_object_set (self->playbin, "uri", uri, NULL);
  /* loaded paused (the app's start): opened when it is played, so that nothing is fetched before */
  self->opened = play;
  if (play)
    gst_element_set_state (self->playbin, GST_STATE_PAUSED);
  set_state (self, play ? POD_PLAYER_BUFFERING : POD_PLAYER_PAUSED);
  load_chapters (self);
  g_signal_emit (self, signals[EPISODE_CHANGED], 0);
  g_signal_emit (self, signals[POSITION], 0, self->position);
  pod_store_set_meta (pod_store_get_default (), "last-episode", NULL);
  {
    g_autofree char *id = g_strdup_printf ("%" G_GINT64_FORMAT, episode->id);

    pod_store_set_meta (pod_store_get_default (), "last-episode", id);
  }
  return TRUE;
}

void
pod_player_play_episode (PodPlayer *self, PodEpisode *episode)
{
  if (self->episode && self->episode->id == episode->id && self->state != POD_PLAYER_STOPPED)
    {
      pod_player_play (self);
      return;
    }
  if (load (self, episode, TRUE) && episode->state == POD_STATE_PLAYED)
    pod_store_set_state (pod_store_get_default (), episode, POD_STATE_UNPLAYED);
}

void
pod_player_load_episode (PodPlayer *self, PodEpisode *episode)
{
  if (!self->episode)
    load (self, episode, FALSE);
}

void
pod_player_play (PodPlayer *self)
{
  if (!self->episode || !self->playbin)
    return;
  if (self->state == POD_PLAYER_STOPPED)
    {
      g_autoptr (PodEpisode) again = g_object_ref (self->episode);

      g_clear_object (&self->episode);
      load (self, again, TRUE);
      return;
    }
  /* a streamed episode loaded paused (the app's start) asks before it plays over mobile data */
  if (!pod_episode_is_downloaded (self->episode) && !pod_settings_net_allowed (POD_NET_STREAM))
    {
      g_signal_emit (self, signals[BLOCKED], 0, self->episode);
      return;
    }
  apply_volume (self, 1);
  self->want_play = TRUE;
  if (!self->opened)
    {
      self->opened = TRUE;
      gst_element_set_state (self->playbin, GST_STATE_PAUSED);
    }
  if (self->prerolled)
    go (self);
  else
    set_state (self, POD_PLAYER_BUFFERING);
}

void
pod_player_pause (PodPlayer *self)
{
  if (!self->episode || !self->playbin)
    return;
  self->want_play = FALSE;
  self->position = query_position (self);
  if (self->prerolled)
    go (self);
  else
    set_state (self, POD_PLAYER_PAUSED);
  save_position (self);
}

void
pod_player_toggle (PodPlayer *self)
{
  if (self->want_play && self->state != POD_PLAYER_PAUSED)
    pod_player_pause (self);
  else
    pod_player_play (self);
}

void
pod_player_stop (PodPlayer *self)
{
  if (!self->episode)
    return;
  leave_episode (self);
  self->want_play = FALSE;
  gst_element_set_state (self->playbin, GST_STATE_NULL);
  self->prerolled = self->opened = FALSE;
  g_clear_object (&self->episode);
  set_chapters (self, NULL);
  set_state (self, POD_PLAYER_STOPPED);
  sync_tick (self);
  pod_store_set_meta (pod_store_get_default (), "last-episode", NULL);
  g_signal_emit (self, signals[EPISODE_CHANGED], 0);
}

void
pod_player_seek (PodPlayer *self, gint64 position_ms)
{
  if (!self->episode)
    return;
  if (self->duration > 0)
    position_ms = MIN (position_ms, self->duration - 500);
  position_ms = MAX (position_ms, 0);
  self->position = position_ms;
  self->last_counted = -1;
  do_seek (self, position_ms);
  g_signal_emit (self, signals[POSITION], 0, position_ms);
  if (!self->prerolled)
    g_signal_emit (self, signals[SEEKED], 0, position_ms);
  update_chapter (self);
  if (!self->want_play)
    save_position (self);
}

void
pod_player_skip_forward (PodPlayer *self)
{
  pod_player_seek (self, query_position (self) + g_settings_get_uint (pod_settings (), "skip-forward") * 1000);
}

void
pod_player_skip_back (PodPlayer *self)
{
  pod_player_seek (self, query_position (self) - g_settings_get_uint (pod_settings (), "skip-back") * 1000);
}

void
pod_player_next (PodPlayer *self, gboolean played)
{
  PodStore *store = pod_store_get_default ();
  g_autoptr (PodEpisode) next = NULL;
  g_autoptr (PodEpisode) current = self->episode ? g_object_ref (self->episode) : NULL;

  next = current && current->in_queue ? pod_store_queue_next (store, current) : pod_store_queue_next (store, NULL);
  if (next && current && next->id == current->id)
    g_clear_object (&next);
  if (current && played)
    {
      g_autoptr (GPtrArray) one = g_ptr_array_new ();

      pod_store_set_completed (store, current);
      g_ptr_array_add (one, current);
      pod_store_queue_remove (store, one);
    }
  if (next)
    load (self, next, TRUE);
  else if (played)
    pod_player_stop (self);
}

static void
on_ended (PodPlayer *self)
{
  PodStore *store = pod_store_get_default ();
  g_autoptr (PodEpisode) done = self->episode ? g_object_ref (self->episode) : NULL;
  g_autoptr (PodEpisode) next = NULL;
  g_autoptr (GPtrArray) one = g_ptr_array_new ();
  gboolean sleep_now = self->sleep_on && self->sleep_end_of_episode;

  if (!done)
    return;
  next = done->in_queue ? pod_store_queue_next (store, done) : pod_store_queue_next (store, NULL);
  if (next && next->id == done->id)
    g_clear_object (&next);
  pod_store_set_completed (store, done);
  g_ptr_array_add (one, done);
  pod_store_queue_remove (store, one);
  self->want_play = FALSE;
  gst_element_set_state (self->playbin, GST_STATE_NULL);
  self->prerolled = self->opened = FALSE;
  if (sleep_now)
    {
      self->sleep_on = FALSE;
      g_signal_emit (self, signals[SLEEP_CHANGED], 0);
    }
  pod_cleanup ();
  if (next && !sleep_now && g_settings_get_boolean (pod_settings (), "continuous"))
    {
      g_clear_object (&self->episode);
      if (load (self, next, TRUE))
        return;
    }
  /* nothing more: the next one (or this one again) waits in the mini player */
  g_clear_object (&self->episode);
  set_chapters (self, NULL);
  set_state (self, POD_PLAYER_STOPPED);
  sync_tick (self);
  if (next)
    load (self, next, FALSE);
  else
    {
      pod_store_set_meta (store, "last-episode", NULL);
      g_signal_emit (self, signals[EPISODE_CHANGED], 0);
    }
}

void
pod_player_set_speed (PodPlayer *self, double speed)
{
  speed = CLAMP (speed, 0.5, 3.5);
  if (ABS (speed - self->speed) < 0.001)
    return;
  self->speed = speed;
  /* a new speed is a seek to where it is, at that rate */
  if (self->prerolled)
    do_seek (self, query_position (self));
  g_signal_emit (self, signals[STATE_CHANGED], 0);
}

double
pod_player_get_speed (PodPlayer *self)
{
  return self->speed;
}

void
pod_player_set_volume (PodPlayer *self, double volume)
{
  self->volume = CLAMP (volume, 0, 1);
  apply_volume (self, 1);
}

PodPlayerState
pod_player_get_state (PodPlayer *self)
{
  return self->state;
}

gboolean
pod_player_is_playing (PodPlayer *self)
{
  return self->want_play && (self->state == POD_PLAYER_PLAYING || self->state == POD_PLAYER_BUFFERING);
}

PodEpisode *
pod_player_get_episode (PodPlayer *self)
{
  return self->episode;
}

gint64
pod_player_get_position (PodPlayer *self)
{
  return self->episode ? query_position (self) : 0;
}

gint64
pod_player_get_duration (PodPlayer *self)
{
  return self->duration;
}

GPtrArray *
pod_player_get_chapters (PodPlayer *self)
{
  return self->chapters;
}

int
pod_player_get_chapter (PodPlayer *self)
{
  return self->chapter;
}

void
pod_player_seek_chapter (PodPlayer *self, int index)
{
  if (!self->chapters || index < 0 || index >= (int) self->chapters->len)
    return;
  pod_player_seek (self, ((PodChapter *) g_ptr_array_index (self->chapters, index))->start_ms);
}

/* ---- the sleep timer --------------------------------------------------------------------------------------------- */

/* a minute, in µs (POD_TEST_MINUTE_MS shortens it for the tests) */
static gint64
minute_us (void)
{
  const char *test = g_getenv ("POD_TEST_MINUTE_MS");

  return test ? g_ascii_strtoll (test, NULL, 10) * 1000 : 60 * G_USEC_PER_SEC;
}

void
pod_player_set_sleep (PodPlayer *self, int minutes)
{
  self->sleep_on = minutes >= 0;
  self->sleep_end_of_episode = minutes == 0;
  self->sleep_until = g_get_monotonic_time () + (gint64) MAX (minutes, 0) * minute_us ();
  if (minutes > 0)
    g_settings_set_uint (pod_settings (), "sleep-timer-minutes", minutes);
  apply_volume (self, 1);
  g_signal_emit (self, signals[SLEEP_CHANGED], 0);
}

gboolean
pod_player_sleep_active (PodPlayer *self)
{
  return self->sleep_on;
}

gint64
pod_player_sleep_left (PodPlayer *self)
{
  if (!self->sleep_on || self->sleep_end_of_episode)
    return 0;
  return MAX ((self->sleep_until - g_get_monotonic_time ()) / 1000, 0);
}

void
pod_player_sleep_extend (PodPlayer *self, int minutes)
{
  if (!self->sleep_on || self->sleep_end_of_episode)
    return;
  self->sleep_until += (gint64) minutes * minute_us ();
  apply_volume (self, 1);
  g_signal_emit (self, signals[SLEEP_CHANGED], 0);
}
