/* MPRIS and making way, on a session bus of the test's own: the player seen and driven as the shell's media controls,
 * the lock screen and a headset do it; and the episode paused for a call (a fake Phone call service), an alarm and a
 * timer (a fake Clock), and played again after. */
#include "pod-focus.h"
#include "pod-mpris.h"
#include "pod-player.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-test-server.h"

#include <glib/gstdio.h>
#include <string.h>

static PodTestServer *server;
static char *tmp;
static GDBusConnection *bus;
static PodEpisode *ep[4];
static gboolean raised;

static gboolean
wait_for (gboolean (*cond) (gpointer), gpointer data, guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (!cond (data) && g_get_monotonic_time () < end)
    pod_test_spin (20);
  return cond (data);
}

static gboolean
is_playing (gpointer data)
{
  return pod_player_get_state (pod_player_get_default ()) == POD_PLAYER_PLAYING;
}

static gboolean
not_playing (gpointer data)
{
  return !pod_player_is_playing (pod_player_get_default ());
}

typedef struct {
  GVariant *reply;
  gboolean done;
} Call;

static void
on_called (GObject *source, GAsyncResult *result, gpointer data)
{
  Call *c = data;
  g_autoptr (GError) error = NULL;

  c->reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  g_assert_no_error (error);
  c->done = TRUE;
}

/* asynchronously, the service being in this process: a synchronous call would wait on the loop that answers it */
static GVariant *
call_on (const char *iface, const char *method, GVariant *params)
{
  Call c = { 0 };

  g_dbus_connection_call (bus, POD_MPRIS_NAME, "/org/mpris/MediaPlayer2", iface, method, params, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 3000, NULL, on_called, &c);
  g_assert_true (pod_test_wait (&c.done, 5));
  return c.reply;
}

static void
call (const char *method, GVariant *params)
{
  g_autoptr (GVariant) reply = call_on ("org.mpris.MediaPlayer2.Player", method, params);
}

static GVariant *
get (const char *iface, const char *name)
{
  g_autoptr (GVariant) reply = call_on ("org.freedesktop.DBus.Properties", "Get", g_variant_new ("(ss)", iface, name));
  GVariant *value;

  g_variant_get (reply, "(v)", &value);
  return value;
}

static char *
status (void)
{
  g_autoptr (GVariant) v = get ("org.mpris.MediaPlayer2.Player", "PlaybackStatus");

  return g_variant_dup_string (v, NULL);
}

static void
on_props (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
          GVariant *params, gpointer data)
{
  (*(guint *) data)++;
}

static void
raise_window (gpointer data)
{
  raised = TRUE;
}

static void
test_identity (void)
{
  g_autoptr (GVariant) identity = get ("org.mpris.MediaPlayer2", "Identity");
  g_autoptr (GVariant) desktop = get ("org.mpris.MediaPlayer2", "DesktopEntry");
  g_autoptr (GVariant) can_raise = get ("org.mpris.MediaPlayer2", "CanRaise");
  g_autofree char *s = status ();

  g_assert_cmpstr (g_variant_get_string (identity, NULL), ==, "Podcasts");
  g_assert_cmpstr (g_variant_get_string (desktop, NULL), ==, "vibeos.Podcasts");
  g_assert_true (g_variant_get_boolean (can_raise));
  /* nothing loaded */
  g_assert_cmpstr (s, ==, "Stopped");
  {
    g_autoptr (GVariant) can_play = get ("org.mpris.MediaPlayer2.Player", "CanPlay");

    g_assert_false (g_variant_get_boolean (can_play));
  }
  {
    g_autoptr (GVariant) reply = call_on ("org.mpris.MediaPlayer2", "Raise", NULL);
  }
  g_assert_true (raised);
}

static void
test_control (void)
{
  PodPlayer *p = pod_player_get_default ();
  guint changes = 0;
  guint sub = g_dbus_connection_signal_subscribe (bus, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                                  "/org/mpris/MediaPlayer2", NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_props,
                                                  &changes, NULL);
  g_autofree char *s = NULL;

  pod_player_load_episode (p, ep[1]);
  pod_test_spin (200);
  g_assert_cmpuint (changes, >, 0);
  /* what the shell shows */
  {
    g_autoptr (GVariant) meta = get ("org.mpris.MediaPlayer2.Player", "Metadata");
    const char *title = NULL, *album = NULL, *track = NULL;
    g_autofree const char **artist = NULL;

    g_assert_true (g_variant_lookup (meta, "xesam:title", "&s", &title));
    g_assert_cmpstr (title, ==, "Episode 1");
    g_assert_true (g_variant_lookup (meta, "xesam:album", "&s", &album));
    g_assert_cmpstr (album, ==, "Tone Talk");
    g_assert_true (g_variant_lookup (meta, "xesam:artist", "^a&s", &artist));
    g_assert_cmpstr (artist[0], ==, "Tone Talk");
    g_assert_true (g_variant_lookup (meta, "mpris:trackid", "&o", &track));
    g_assert_true (g_str_has_prefix (track, "/vibeos/Podcasts/Episode/"));
  }
  s = status ();
  g_assert_cmpstr (s, ==, "Paused");
  g_clear_pointer (&s, g_free);
  /* the media controls' play button */
  call ("PlayPause", NULL);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  s = status ();
  g_assert_cmpstr (s, ==, "Playing");
  g_clear_pointer (&s, g_free);
  /* the length, once known */
  {
    g_autoptr (GVariant) meta = get ("org.mpris.MediaPlayer2.Player", "Metadata");
    gint64 length = 0;

    g_assert_true (g_variant_lookup (meta, "mpris:length", "x", &length));
    g_assert_cmpint (length, >=, 2900000);
  }
  /* a headset's next and previous: skips by default */
  call ("Pause", NULL);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  call ("SetPosition", g_variant_new ("(ox)", "/vibeos/Podcasts/Episode/0", (gint64) 2000000));
  pod_test_spin (200);
  g_assert_cmpint (pod_player_get_position (p), <, 1500);
  {
    g_autofree char *track = g_strdup_printf ("/vibeos/Podcasts/Episode/%" G_GINT64_FORMAT, ep[1]->id);

    call ("SetPosition", g_variant_new ("(ox)", track, (gint64) 1000000));
  }
  pod_test_spin (300);
  g_assert_cmpint (pod_player_get_position (p), >=, 950);
  g_assert_cmpint (pod_player_get_position (p), <=, 1100);
  call ("Seek", g_variant_new ("(x)", (gint64) 500000));
  pod_test_spin (300);
  g_assert_cmpint (pod_player_get_position (p), >=, 1450);
  call ("Previous", NULL);
  pod_test_spin (300);
  g_assert_cmpint (pod_player_get_position (p), <, 200);
  /* Previous as "restart" and Next as "next episode" (Settings > Playback) */
  g_settings_set_enum (pod_settings (), "hardware-forward", 1);
  {
    g_autoptr (GPtrArray) both = g_ptr_array_new ();

    g_ptr_array_add (both, ep[1]);
    g_ptr_array_add (both, ep[2]);
    pod_store_queue_add (pod_store_get_default (), both, POD_ENQUEUE_BACK, 0);
    pod_test_spin (100);
    {
      g_autoptr (GVariant) can = get ("org.mpris.MediaPlayer2.Player", "CanGoNext");

      g_assert_true (g_variant_get_boolean (can));
    }
  }
  call ("Next", NULL);
  g_assert_true (pod_player_get_episode (p) == ep[2]);
  /* the episode left is not marked played */
  g_assert_cmpint (ep[1]->state, !=, POD_STATE_PLAYED);
  g_settings_reset (pod_settings (), "hardware-forward");
  /* the speed, as Rate */
  {
    GVariant *rate = g_variant_new_double (1.5);
    g_autoptr (GVariant) now = NULL;

    g_autoptr (GVariant) reply = call_on ("org.freedesktop.DBus.Properties", "Set",
                                          g_variant_new ("(ssv)", "org.mpris.MediaPlayer2.Player", "Rate", rate));

    pod_test_spin (100);
    g_assert_cmpfloat (pod_player_get_speed (p), ==, 1.5);
    now = get ("org.mpris.MediaPlayer2.Player", "Rate");
    g_assert_cmpfloat (g_variant_get_double (now), ==, 1.5);
    pod_player_set_speed (p, 1.0);
  }
  call ("Stop", NULL);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  g_dbus_connection_signal_unsubscribe (bus, sub);
  pod_store_queue_clear (pod_store_get_default ());
}

/* ---- making way: a fake Phone and a fake Clock on the bus ------------------------------------------------- */

static GVariant *calls_now, *ringing_now;
static GVariant *timers_now;

static const char CALLS_XML[] =
  "<node><interface name='vibeos.Dialer.Calls'><property name='Calls' type='aa{sv}' access='read'/></interface></node>";
static const char CLOCK_XML[] =
  "<node><interface name='vibeos.Clock.Alarms'><property name='Ringing' type='a{sv}' access='read'/></interface>"
  "<interface name='vibeos.Clock.Timers'><method name='GetTimers'><arg type='aa{sv}' direction='out'/></method>"
  "<signal name='Changed'/></interface></node>";

static GVariant *
fake_get (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *name,
          GError **error, gpointer data)
{
  if (!strcmp (name, "Calls"))
    return g_variant_ref (calls_now);
  return g_variant_ref (ringing_now);
}

static void
fake_call (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *method,
           GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  g_dbus_method_invocation_return_value (invocation, g_variant_new ("(@aa{sv})", timers_now));
}

static const GDBusInterfaceVTable fake_vtable = { fake_call, fake_get, NULL };

static GVariant *
one_call (guint state)
{
  GVariantBuilder calls, call;

  g_variant_builder_init (&calls, G_VARIANT_TYPE ("aa{sv}"));
  if (state < 99)
    {
      g_variant_builder_init (&call, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&call, "{sv}", "id", g_variant_new_uint32 (1));
      g_variant_builder_add (&call, "{sv}", "number", g_variant_new_string ("+490000000"));
      g_variant_builder_add (&call, "{sv}", "state", g_variant_new_uint32 (state));
      g_variant_builder_add_value (&calls, g_variant_builder_end (&call));
    }
  return g_variant_ref_sink (g_variant_builder_end (&calls));
}

static void
set_calls (guint state)
{
  GVariantBuilder changed;

  g_clear_pointer (&calls_now, g_variant_unref);
  calls_now = one_call (state);
  g_variant_builder_init (&changed, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&changed, "{sv}", "Calls", calls_now);
  g_dbus_connection_emit_signal (bus, NULL, "/vibeos/Dialer/Calls", "org.freedesktop.DBus.Properties",
                                 "PropertiesChanged", g_variant_new ("(sa{sv}as)", "vibeos.Dialer.Calls", &changed,
                                                                     NULL), NULL);
}

static void
set_alarm (gboolean rings)
{
  GVariantBuilder changed, ringing;

  g_variant_builder_init (&ringing, G_VARIANT_TYPE_VARDICT);
  if (rings)
    g_variant_builder_add (&ringing, "{sv}", "id", g_variant_new_string ("alarm-1"));
  g_clear_pointer (&ringing_now, g_variant_unref);
  ringing_now = g_variant_ref_sink (g_variant_builder_end (&ringing));
  g_variant_builder_init (&changed, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&changed, "{sv}", "Ringing", ringing_now);
  g_dbus_connection_emit_signal (bus, NULL, "/vibeos/Clock/Alarms", "org.freedesktop.DBus.Properties",
                                 "PropertiesChanged", g_variant_new ("(sa{sv}as)", "vibeos.Clock.Alarms", &changed,
                                                                     NULL), NULL);
}

static void
set_timer (guint state)
{
  GVariantBuilder timers, timer;

  g_variant_builder_init (&timers, G_VARIANT_TYPE ("aa{sv}"));
  g_variant_builder_init (&timer, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&timer, "{sv}", "state", g_variant_new_uint32 (state));
  g_variant_builder_add_value (&timers, g_variant_builder_end (&timer));
  g_clear_pointer (&timers_now, g_variant_unref);
  timers_now = g_variant_ref_sink (g_variant_builder_end (&timers));
  g_dbus_connection_emit_signal (bus, NULL, "/vibeos/Clock/Timers", "vibeos.Clock.Timers", "Changed", NULL, NULL);
}

static void
test_focus (void)
{
  PodPlayer *p = pod_player_get_default ();
  g_autoptr (GDBusNodeInfo) calls_info = g_dbus_node_info_new_for_xml (CALLS_XML, NULL);
  g_autoptr (GDBusNodeInfo) clock_info = g_dbus_node_info_new_for_xml (CLOCK_XML, NULL);
  guint o1, o2, o3, n1, n2;
  gint64 before;

  calls_now = one_call (99);
  set_alarm (FALSE);
  set_timer (0);
  o1 = g_dbus_connection_register_object (bus, "/vibeos/Dialer/Calls", calls_info->interfaces[0], &fake_vtable, NULL,
                                          NULL, NULL);
  o2 = g_dbus_connection_register_object (bus, "/vibeos/Clock/Alarms", clock_info->interfaces[0], &fake_vtable, NULL,
                                          NULL, NULL);
  o3 = g_dbus_connection_register_object (bus, "/vibeos/Clock/Timers", clock_info->interfaces[1], &fake_vtable, NULL,
                                          NULL, NULL);
  n1 = g_bus_own_name_on_connection (bus, "vibeos.Dialer.Calls", 0, NULL, NULL, NULL, NULL);
  n2 = g_bus_own_name_on_connection (bus, "vibeos.Clock.Alarms", 0, NULL, NULL, NULL, NULL);
  pod_focus_start (bus);
  pod_test_spin (300);
  g_assert_false (pod_focus_interrupted ());

  /* a call rings: paused; over: on again, a little back (from its download: a stream's seeks take their time) */
  {
    g_autoptr (GBytes) wav = pod_test_tone_wav (3, 660);
    g_autofree char *path = g_build_filename (tmp, "tone-3.wav", NULL);

    g_assert_true (g_file_set_contents (path, g_bytes_get_data (wav, NULL), g_bytes_get_size (wav), NULL));
    pod_store_set_download (pod_store_get_default (), ep[3], POD_DOWNLOAD_DONE, path, g_bytes_get_size (wav), NULL);
  }
  pod_player_play_episode (p, ep[3]);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_test_spin (800);
  set_calls (2);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  g_assert_true (pod_focus_interrupted ());
  before = pod_player_get_position (p);
  /* answered: still paused */
  set_calls (4);
  pod_test_spin (300);
  g_assert_false (pod_player_is_playing (p));
  set_calls (99);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  g_assert_false (pod_focus_interrupted ());
  g_assert_cmpint (pod_player_get_position (p), <, before);

  /* an alarm */
  set_alarm (TRUE);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  set_alarm (FALSE);
  g_assert_true (wait_for (is_playing, NULL, 5000));

  /* a timer */
  set_timer (3);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  set_timer (0);
  g_assert_true (wait_for (is_playing, NULL, 5000));

  /* paused by the user during the call: stays paused after it */
  set_calls (2);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  pod_player_play (p);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  pod_player_pause (p);
  set_calls (99);
  pod_test_spin (500);
  g_assert_false (pod_player_is_playing (p));

  /* without resume-after-call */
  g_settings_set_boolean (pod_settings (), "resume-after-call", FALSE);
  pod_player_play (p);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  set_calls (1);
  g_assert_true (wait_for (not_playing, NULL, 3000));
  set_calls (99);
  pod_test_spin (500);
  g_assert_false (pod_player_is_playing (p));
  g_settings_reset (pod_settings (), "resume-after-call");

  /* without pause-for-interruptions: plays on */
  g_settings_set_boolean (pod_settings (), "pause-for-interruptions", FALSE);
  pod_player_play (p);
  g_assert_true (wait_for (is_playing, NULL, 5000));
  set_calls (2);
  pod_test_spin (500);
  g_assert_true (pod_player_is_playing (p));
  set_calls (99);
  g_settings_reset (pod_settings (), "pause-for-interruptions");
  pod_player_pause (p);

  pod_focus_stop ();
  g_bus_unown_name (n1);
  g_bus_unown_name (n2);
  g_dbus_connection_unregister_object (bus, o1);
  g_dbus_connection_unregister_object (bus, o2);
  g_dbus_connection_unregister_object (bus, o3);
}

static void
on_subscribed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *final = NULL;
  g_autoptr (PodParsed) parsed = pod_preview_finish (result, &final, NULL, NULL);
  PodQuery all = { .sort = POD_SORT_DATE_OLD };
  g_autoptr (GPtrArray) episodes = NULL;

  g_assert_nonnull (parsed);
  all.feed_id = pod_subscribe (final, parsed);
  episodes = pod_store_episodes (pod_store_get_default (), &all);
  for (int n = 1; n <= 3; n++)
    ep[n] = g_object_ref (episodes->pdata[n - 1]);
  *(gboolean *) data = TRUE;
}

int
main (int argc, char **argv)
{
  g_autoptr (GTestDBus) dbus = NULL;
  g_autofree char *url = NULL;
  gboolean done = FALSE;
  int status;

  tmp = g_dir_make_tmp ("pod-mpris-XXXXXX", NULL);
  g_setenv ("POD_DATA_DIR", tmp, TRUE);
  g_setenv ("POD_CACHE_DIR", tmp, TRUE);
  g_setenv ("POD_AUDIO_SINK", "fakesink", TRUE);
  g_setenv ("POD_NO_INHIBIT", "1", TRUE);
  g_unsetenv ("POD_METERED");
  g_test_init (&argc, &argv, NULL);
  dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (dbus);
  bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_assert_nonnull (bus);
  pod_store_set_default (pod_store_new (":memory:", NULL));
  server = pod_test_server_new ();
  url = pod_test_server_url (server, "/feed.xml");
  pod_preview (url, NULL, on_subscribed, &done);
  g_assert_true (pod_test_wait (&done, 10));
  /* streamed from the test server (pod-player.c's way when nothing is downloaded) */
  g_settings_set_uint (pod_settings (), "smart-mark-played", 0);
  pod_mpris_start (bus, raise_window, NULL);
  /* the name owned */
  for (int i = 0; i < 50; i++)
    {
      g_autoptr (GVariant) owned = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                                                "org.freedesktop.DBus", "NameHasOwner",
                                                                g_variant_new ("(s)", POD_MPRIS_NAME),
                                                                G_VARIANT_TYPE ("(b)"), 0, -1, NULL, NULL);
      gboolean has = FALSE;

      g_variant_get (owned, "(b)", &has);
      if (has)
        break;
      pod_test_spin (20);
    }
  g_test_add_func ("/mpris/identity", test_identity);
  g_test_add_func ("/mpris/control", test_control);
  g_test_add_func ("/focus/calls-and-alarms", test_focus);
  status = g_test_run ();
  pod_player_stop (pod_player_get_default ());
  pod_mpris_stop ();
  for (int n = 1; n <= 3; n++)
    g_object_unref (ep[n]);
  g_object_unref (bus);
  g_test_dbus_down (dbus);
  pod_test_server_free (server);
  pod_test_remove_tree (tmp);
  return status;
}
