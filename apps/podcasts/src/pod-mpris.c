/* pod-mpris: see pod-mpris.h */
#include "pod-mpris.h"
#include "pod-net.h"
#include "pod-player.h"
#include "pod-settings.h"

#include <string.h>

#define PATH "/org/mpris/MediaPlayer2"
#define IFACE "org.mpris.MediaPlayer2"
#define PLAYER_IFACE "org.mpris.MediaPlayer2.Player"
#define NO_TRACK "/org/mpris/MediaPlayer2/TrackList/NoTrack"

static const char XML[] =
  "<node>"
  " <interface name='org.mpris.MediaPlayer2'>"
  "  <method name='Raise'/>"
  "  <method name='Quit'/>"
  "  <property name='CanQuit' type='b' access='read'/>"
  "  <property name='CanRaise' type='b' access='read'/>"
  "  <property name='HasTrackList' type='b' access='read'/>"
  "  <property name='Identity' type='s' access='read'/>"
  "  <property name='DesktopEntry' type='s' access='read'/>"
  "  <property name='SupportedUriSchemes' type='as' access='read'/>"
  "  <property name='SupportedMimeTypes' type='as' access='read'/>"
  " </interface>"
  " <interface name='org.mpris.MediaPlayer2.Player'>"
  "  <method name='Next'/>"
  "  <method name='Previous'/>"
  "  <method name='Pause'/>"
  "  <method name='PlayPause'/>"
  "  <method name='Stop'/>"
  "  <method name='Play'/>"
  "  <method name='Seek'><arg direction='in' name='Offset' type='x'/></method>"
  "  <method name='SetPosition'><arg direction='in' name='TrackId' type='o'/>"
  "   <arg direction='in' name='Position' type='x'/></method>"
  "  <method name='OpenUri'><arg direction='in' name='Uri' type='s'/></method>"
  "  <signal name='Seeked'><arg name='Position' type='x'/></signal>"
  "  <property name='PlaybackStatus' type='s' access='read'/>"
  "  <property name='LoopStatus' type='s' access='read'/>"
  "  <property name='Rate' type='d' access='readwrite'/>"
  "  <property name='Shuffle' type='b' access='read'/>"
  "  <property name='Metadata' type='a{sv}' access='read'/>"
  "  <property name='Volume' type='d' access='read'/>"
  "  <property name='Position' type='x' access='read'/>"
  "  <property name='MinimumRate' type='d' access='read'/>"
  "  <property name='MaximumRate' type='d' access='read'/>"
  "  <property name='CanGoNext' type='b' access='read'/>"
  "  <property name='CanGoPrevious' type='b' access='read'/>"
  "  <property name='CanPlay' type='b' access='read'/>"
  "  <property name='CanPause' type='b' access='read'/>"
  "  <property name='CanSeek' type='b' access='read'/>"
  "  <property name='CanControl' type='b' access='read'/>"
  " </interface>"
  "</node>";

typedef struct {
  GDBusConnection *bus;
  GDBusNodeInfo   *info;
  guint            root, player, name;
  void           (*raise) (gpointer data);
  gpointer         raise_data;
  /* what it last told, so that only changes are */
  char            *status, *track, *art;
  double           rate;
  gboolean         can_play, can_next;
} Mpris;

static Mpris *mpris;

static const char *
status_of (PodPlayer *p)
{
  switch (pod_player_get_state (p))
    {
    case POD_PLAYER_PLAYING:
    case POD_PLAYER_BUFFERING:
      return pod_player_is_playing (p) ? "Playing" : "Paused";
    case POD_PLAYER_PAUSED:
      return "Paused";
    case POD_PLAYER_STOPPED:
    default:
      return pod_player_get_episode (p) ? "Paused" : "Stopped";
    }
}

static char *
track_of (PodEpisode *e)
{
  return e ? g_strdup_printf ("/vibeos/Podcasts/Episode/%" G_GINT64_FORMAT, e->id) : g_strdup (NO_TRACK);
}

static gboolean
can_next (PodPlayer *p)
{
  PodEpisode *e = pod_player_get_episode (p);

  if (!e)
    return FALSE;
  if (g_settings_get_enum (pod_settings (), "hardware-forward") == 1)
    {
      g_autoptr (PodEpisode) next = pod_store_queue_next (pod_store_get_default (), e->in_queue ? e : NULL);

      return next && next->id != e->id;
    }
  return TRUE;
}

static GVariant *
metadata (PodPlayer *p)
{
  GVariantBuilder b;
  PodEpisode *e = pod_player_get_episode (p);
  g_autofree char *track = track_of (e);

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  g_variant_builder_add (&b, "{sv}", "mpris:trackid", g_variant_new_object_path (track));
  if (e)
    {
      const char *artist[] = { e->feed_title ? e->feed_title : "", NULL };
      gint64 length = pod_player_get_duration (p);

      g_variant_builder_add (&b, "{sv}", "xesam:title", g_variant_new_string (e->title ? e->title : ""));
      g_variant_builder_add (&b, "{sv}", "xesam:artist", g_variant_new_strv (artist, -1));
      g_variant_builder_add (&b, "{sv}", "xesam:album", g_variant_new_string (e->feed_title ? e->feed_title : ""));
      if (length > 0)
        g_variant_builder_add (&b, "{sv}", "mpris:length", g_variant_new_int64 (length * 1000));
      if (pod_episode_get_image (e))
        {
          g_autofree char *path = pod_net_image_path (pod_episode_get_image (e));

          /* the cover once it is in the cache (the lists load it) */
          if (g_file_test (path, G_FILE_TEST_EXISTS))
            {
              g_autofree char *uri = g_filename_to_uri (path, NULL, NULL);

              if (uri)
                g_variant_builder_add (&b, "{sv}", "mpris:artUrl", g_variant_new_string (uri));
            }
        }
      if (e->link)
        g_variant_builder_add (&b, "{sv}", "xesam:url", g_variant_new_string (e->link));
    }
  return g_variant_builder_end (&b);
}

static GVariant *
get_property (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
              GError **error, gpointer data)
{
  PodPlayer *p = pod_player_get_default ();

  if (!strcmp (iface, IFACE))
    {
      if (!strcmp (name, "CanQuit"))
        return g_variant_new_boolean (FALSE);
      if (!strcmp (name, "CanRaise"))
        return g_variant_new_boolean (mpris->raise != NULL);
      if (!strcmp (name, "HasTrackList"))
        return g_variant_new_boolean (FALSE);
      if (!strcmp (name, "Identity"))
        return g_variant_new_string ("Podcasts");
      if (!strcmp (name, "DesktopEntry"))
        return g_variant_new_string ("vibeos.Podcasts");
      if (!strcmp (name, "SupportedUriSchemes") || !strcmp (name, "SupportedMimeTypes"))
        return g_variant_new_strv (NULL, 0);
    }
  else if (!strcmp (iface, PLAYER_IFACE))
    {
      gboolean loaded = pod_player_get_episode (p) != NULL;

      if (!strcmp (name, "PlaybackStatus"))
        return g_variant_new_string (status_of (p));
      if (!strcmp (name, "LoopStatus"))
        return g_variant_new_string ("None");
      if (!strcmp (name, "Rate"))
        return g_variant_new_double (pod_player_get_speed (p));
      if (!strcmp (name, "Shuffle"))
        return g_variant_new_boolean (FALSE);
      if (!strcmp (name, "Metadata"))
        return metadata (p);
      if (!strcmp (name, "Volume"))
        return g_variant_new_double (1.0);
      if (!strcmp (name, "Position"))
        return g_variant_new_int64 (pod_player_get_position (p) * 1000);
      if (!strcmp (name, "MinimumRate"))
        return g_variant_new_double (0.5);
      if (!strcmp (name, "MaximumRate"))
        return g_variant_new_double (3.5);
      if (!strcmp (name, "CanGoNext"))
        return g_variant_new_boolean (can_next (p));
      if (!strcmp (name, "CanGoPrevious") || !strcmp (name, "CanPlay") || !strcmp (name, "CanPause")
          || !strcmp (name, "CanSeek"))
        return g_variant_new_boolean (loaded);
      if (!strcmp (name, "CanControl"))
        return g_variant_new_boolean (TRUE);
    }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "No property %s", name);
  return NULL;
}

static gboolean
set_property (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
              GVariant *value, GError **error, gpointer data)
{
  if (!strcmp (iface, PLAYER_IFACE) && !strcmp (name, "Rate"))
    {
      double rate = g_variant_get_double (value);

      /* 0 means pause, as MPRIS says */
      if (rate <= 0)
        pod_player_pause (pod_player_get_default ());
      else
        pod_player_set_speed (pod_player_get_default (), rate);
      return TRUE;
    }
  g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_PROPERTY_READ_ONLY, "%s is read-only", name);
  return FALSE;
}

static void
call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
      GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  PodPlayer *p = pod_player_get_default ();

  if (!strcmp (method, "Raise"))
    {
      if (mpris->raise)
        mpris->raise (mpris->raise_data);
    }
  else if (!strcmp (method, "Quit") || !strcmp (method, "OpenUri"))
    {
      g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_NOT_SUPPORTED, "Not supported");
      return;
    }
  else if (!strcmp (method, "Play"))
    pod_player_play (p);
  else if (!strcmp (method, "Pause"))
    pod_player_pause (p);
  else if (!strcmp (method, "PlayPause"))
    pod_player_toggle (p);
  else if (!strcmp (method, "Stop"))
    pod_player_pause (p);
  else if (!strcmp (method, "Next"))
    {
      if (g_settings_get_enum (pod_settings (), "hardware-forward") == 1)
        pod_player_next (p, FALSE);
      else
        pod_player_skip_forward (p);
    }
  else if (!strcmp (method, "Previous"))
    {
      if (g_settings_get_enum (pod_settings (), "hardware-previous") == 1)
        pod_player_seek (p, 0);
      else
        pod_player_skip_back (p);
    }
  else if (!strcmp (method, "Seek"))
    {
      gint64 offset;

      g_variant_get (params, "(x)", &offset);
      pod_player_seek (p, pod_player_get_position (p) + offset / 1000);
    }
  else if (!strcmp (method, "SetPosition"))
    {
      const char *track;
      gint64 at;
      g_autofree char *current = track_of (pod_player_get_episode (p));

      g_variant_get (params, "(&ox)", &track, &at);
      /* only for the episode playing, and within it (MPRIS ignores the others) */
      if (!strcmp (track, current) && at >= 0
          && (pod_player_get_duration (p) <= 0 || at / 1000 <= pod_player_get_duration (p)))
        pod_player_seek (p, at / 1000);
    }
  g_dbus_method_invocation_return_value (invocation, NULL);
}

static const GDBusInterfaceVTable vtable = { call, get_property, set_property };

/* the properties that changed since it last told, in one PropertiesChanged */
static void
tell (gboolean force_metadata)
{
  PodPlayer *p = pod_player_get_default ();
  GVariantBuilder changed;
  const char *status = status_of (p);
  g_autofree char *track = track_of (pod_player_get_episode (p));
  PodEpisode *e = pod_player_get_episode (p);
  g_autofree char *art = NULL;
  gboolean any = FALSE, playable = e != NULL, next = can_next (p);

  if (!mpris || !mpris->bus)
    return;
  if (e && pod_episode_get_image (e))
    {
      g_autofree char *path = pod_net_image_path (pod_episode_get_image (e));

      if (g_file_test (path, G_FILE_TEST_EXISTS))
        art = g_steal_pointer (&path);
    }
  g_variant_builder_init (&changed, G_VARIANT_TYPE ("a{sv}"));
  if (g_strcmp0 (status, mpris->status))
    {
      g_free (mpris->status);
      mpris->status = g_strdup (status);
      g_variant_builder_add (&changed, "{sv}", "PlaybackStatus", g_variant_new_string (status));
      any = TRUE;
    }
  if (force_metadata || g_strcmp0 (track, mpris->track) || g_strcmp0 (art, mpris->art))
    {
      g_free (mpris->track);
      mpris->track = g_strdup (track);
      g_free (mpris->art);
      mpris->art = g_strdup (art);
      g_variant_builder_add (&changed, "{sv}", "Metadata", metadata (p));
      any = TRUE;
    }
  if (pod_player_get_speed (p) != mpris->rate)
    {
      mpris->rate = pod_player_get_speed (p);
      g_variant_builder_add (&changed, "{sv}", "Rate", g_variant_new_double (mpris->rate));
      any = TRUE;
    }
  if (playable != mpris->can_play)
    {
      mpris->can_play = playable;
      g_variant_builder_add (&changed, "{sv}", "CanPlay", g_variant_new_boolean (playable));
      g_variant_builder_add (&changed, "{sv}", "CanPause", g_variant_new_boolean (playable));
      g_variant_builder_add (&changed, "{sv}", "CanSeek", g_variant_new_boolean (playable));
      g_variant_builder_add (&changed, "{sv}", "CanGoPrevious", g_variant_new_boolean (playable));
      any = TRUE;
    }
  if (next != mpris->can_next)
    {
      mpris->can_next = next;
      g_variant_builder_add (&changed, "{sv}", "CanGoNext", g_variant_new_boolean (next));
      any = TRUE;
    }
  if (!any)
    {
      g_variant_builder_clear (&changed);
      return;
    }
  g_dbus_connection_emit_signal (mpris->bus, NULL, PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                 g_variant_new ("(sa{sv}as)", PLAYER_IFACE, &changed, NULL), NULL);
}

static void
on_state (PodPlayer *p, gpointer data)
{
  tell (FALSE);
}

static void
on_episode (PodPlayer *p, gpointer data)
{
  tell (TRUE);
}

static void
on_seeked (PodPlayer *p, gint64 ms, gpointer data)
{
  if (mpris && mpris->bus)
    g_dbus_connection_emit_signal (mpris->bus, NULL, PATH, PLAYER_IFACE, "Seeked", g_variant_new ("(x)", ms * 1000),
                                   NULL);
}

/* the episode's length learnt as it plays, its cover come into the cache, the queue changed (CanGoNext) */
static void
on_episode_changed (PodEpisode *e, gpointer data)
{
  tell (TRUE);
}

static PodEpisode *watched;

static void
watch_episode (PodPlayer *p, gpointer data)
{
  if (watched)
    g_signal_handlers_disconnect_by_func (watched, on_episode_changed, NULL);
  g_clear_object (&watched);
  watched = pod_player_get_episode (p) ? g_object_ref (pod_player_get_episode (p)) : NULL;
  if (watched)
    g_signal_connect (watched, "changed", G_CALLBACK (on_episode_changed), NULL);
}

static void
on_queue (PodStore *store, gpointer data)
{
  tell (FALSE);
}

void
pod_mpris_start (GDBusConnection *bus, void (*raise) (gpointer data), gpointer data)
{
  PodPlayer *p = pod_player_get_default ();
  g_autoptr (GError) error = NULL;

  if (mpris || !bus)
    return;
  mpris = g_new0 (Mpris, 1);
  mpris->bus = g_object_ref (bus);
  mpris->raise = raise;
  mpris->raise_data = data;
  mpris->rate = -1;
  mpris->can_play = mpris->can_next = -1;
  mpris->info = g_dbus_node_info_new_for_xml (XML, NULL);
  mpris->root = g_dbus_connection_register_object (bus, PATH, mpris->info->interfaces[0], &vtable, NULL, NULL, &error);
  mpris->player = g_dbus_connection_register_object (bus, PATH, mpris->info->interfaces[1], &vtable, NULL, NULL,
                                                     error ? NULL : &error);
  if (error)
    g_warning ("MPRIS: %s", error->message);
  mpris->name = g_bus_own_name_on_connection (bus, POD_MPRIS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL,
                                              NULL);
  g_signal_connect (p, "state-changed", G_CALLBACK (on_state), NULL);
  g_signal_connect (p, "episode-changed", G_CALLBACK (watch_episode), NULL);
  g_signal_connect (p, "episode-changed", G_CALLBACK (on_episode), NULL);
  g_signal_connect (p, "seeked", G_CALLBACK (on_seeked), NULL);
  g_signal_connect (pod_store_get_default (), "queue-changed", G_CALLBACK (on_queue), NULL);
  watch_episode (p, NULL);
  tell (TRUE);
}

void
pod_mpris_stop (void)
{
  PodPlayer *p;

  if (!mpris)
    return;
  p = pod_player_get_default ();
  g_signal_handlers_disconnect_by_func (p, on_state, NULL);
  g_signal_handlers_disconnect_by_func (p, watch_episode, NULL);
  g_signal_handlers_disconnect_by_func (p, on_episode, NULL);
  g_signal_handlers_disconnect_by_func (p, on_seeked, NULL);
  g_signal_handlers_disconnect_by_func (pod_store_get_default (), on_queue, NULL);
  if (watched)
    g_signal_handlers_disconnect_by_func (watched, on_episode_changed, NULL);
  g_clear_object (&watched);
  g_bus_unown_name (mpris->name);
  g_dbus_connection_unregister_object (mpris->bus, mpris->root);
  g_dbus_connection_unregister_object (mpris->bus, mpris->player);
  g_dbus_node_info_unref (mpris->info);
  g_object_unref (mpris->bus);
  g_free (mpris->status);
  g_free (mpris->track);
  g_free (mpris->art);
  g_clear_pointer (&mpris, g_free);
}
