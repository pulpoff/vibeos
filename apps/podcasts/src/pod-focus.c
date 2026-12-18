/* pod-focus: see pod-focus.h */
#include "pod-focus.h"
#include "pod-player.h"
#include "pod-settings.h"

#define CALLS_NAME "vibeos.Dialer.Calls"
#define CALLS_PATH "/vibeos/Dialer/Calls"
#define CALLS_IFACE "vibeos.Dialer.Calls"
#define CLOCK_NAME "vibeos.Clock.Alarms"
#define ALARMS_PATH "/vibeos/Clock/Alarms"
#define ALARMS_IFACE "vibeos.Clock.Alarms"
#define TIMERS_PATH "/vibeos/Clock/Timers"
#define TIMERS_IFACE "vibeos.Clock.Timers"
/* as the Phone's call-types.h has them: up to 5 (on hold) a call is there; 6 and 7 it is going */
#define CALL_DISCONNECTING 6
#define TIMER_RINGING 3
#define BACK_MS 3000

typedef struct {
  GDBusConnection *bus;
  guint calls_signal, alarms_signal, timers_signal, calls_watch, clock_watch;
  gboolean call, alarm, timer;
  gboolean paused_by_us;
  GCancellable *cancellable;
} Focus;

static Focus *focus;

gboolean
pod_focus_interrupted (void)
{
  return focus && (focus->call || focus->alarm || focus->timer);
}

static void
on_player_state (PodPlayer *player, gpointer data)
{
  /* the user played it again during the call: it is theirs, not to be resumed after */
  if (focus && focus->paused_by_us && pod_player_is_playing (player))
    focus->paused_by_us = FALSE;
}

static void
update (void)
{
  PodPlayer *player = pod_player_get_default ();
  gboolean now = pod_focus_interrupted ();


  if (now && pod_player_is_playing (player)
      && g_settings_get_boolean (pod_settings (), "pause-for-interruptions"))
    {
      pod_player_pause (player);
      focus->paused_by_us = TRUE;
    }
  else if (!now && focus->paused_by_us)
    {
      focus->paused_by_us = FALSE;
      if (g_settings_get_boolean (pod_settings (), "resume-after-call") && pod_player_get_episode (player)
          && !pod_player_is_playing (player))
        {
          gint64 back_to = MAX (pod_player_get_position (player) - BACK_MS, 0);

          pod_player_play (player);
          pod_player_seek (player, back_to);
        }
    }
}

/* ---- calls ------------------------------------------------------------------------------------------------------ */

static void
read_calls (GVariant *calls)
{
  GVariantIter iter;
  GVariant *call;
  gboolean any = FALSE;

  g_variant_iter_init (&iter, calls);
  while ((call = g_variant_iter_next_value (&iter)))
    {
      guint32 state = CALL_DISCONNECTING;

      if (g_variant_lookup (call, "state", "u", &state) && state < CALL_DISCONNECTING)
        any = TRUE;
      g_variant_unref (call);
    }
  if (any != focus->call)
    {
      focus->call = any;
      update ();
    }
}

static void
on_calls_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                  const char *signal, GVariant *params, gpointer data)
{
  g_autoptr (GVariant) changed = NULL;
  g_autoptr (GVariant) calls = NULL;
  const char *which = NULL;

  g_variant_get (params, "(&s@a{sv}@as)", &which, &changed, NULL);
  if (g_strcmp0 (which, CALLS_IFACE))
    return;
  calls = g_variant_lookup_value (changed, "Calls", G_VARIANT_TYPE ("aa{sv}"));
  if (calls)
    read_calls (calls);
}

static void
on_calls_got (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  g_autoptr (GVariant) value = NULL;

  if (!reply || !focus)
    return;
  g_variant_get (reply, "(v)", &value);
  if (g_variant_is_of_type (value, G_VARIANT_TYPE ("aa{sv}")))
    read_calls (value);
}

static void
on_calls_appeared (GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
  g_dbus_connection_call (bus, CALLS_NAME, CALLS_PATH, "org.freedesktop.DBus.Properties", "Get",
                          g_variant_new ("(ss)", CALLS_IFACE, "Calls"), G_VARIANT_TYPE ("(v)"),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, focus->cancellable, on_calls_got, NULL);
}

static void
on_calls_vanished (GDBusConnection *bus, const char *name, gpointer data)
{
  if (focus && focus->call)
    {
      focus->call = FALSE;
      update ();
    }
}

/* ---- the Clock -------------------------------------------------------------------------------------------------- */

static void
on_alarms_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                   const char *signal, GVariant *params, gpointer data)
{
  g_autoptr (GVariant) changed = NULL;
  g_autoptr (GVariant) ringing = NULL;
  const char *which = NULL;
  gboolean rings;

  g_variant_get (params, "(&s@a{sv}@as)", &which, &changed, NULL);
  if (g_strcmp0 (which, ALARMS_IFACE))
    return;
  ringing = g_variant_lookup_value (changed, "Ringing", G_VARIANT_TYPE_VARDICT);
  if (!ringing)
    return;
  /* an empty dictionary: nothing rings */
  rings = g_variant_n_children (ringing) > 0;
  if (rings != focus->alarm)
    {
      focus->alarm = rings;
      update ();
    }
}

static void
on_alarm_got (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  g_autoptr (GVariant) value = NULL;

  if (!reply || !focus)
    return;
  g_variant_get (reply, "(v)", &value);
  if (g_variant_is_of_type (value, G_VARIANT_TYPE_VARDICT) && (g_variant_n_children (value) > 0) != focus->alarm)
    {
      focus->alarm = g_variant_n_children (value) > 0;
      update ();
    }
}

static void
on_timers_got (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  g_autoptr (GVariantIter) timers = NULL;
  GVariant *timer;
  gboolean rings = FALSE;

  if (!reply || !focus)
    return;
  g_variant_get (reply, "(aa{sv})", &timers);
  while ((timer = g_variant_iter_next_value (timers)))
    {
      guint32 state = 0;

      if (g_variant_lookup (timer, "state", "u", &state) && state == TIMER_RINGING)
        rings = TRUE;
      g_variant_unref (timer);
    }
  if (rings != focus->timer)
    {
      focus->timer = rings;
      update ();
    }
}

static void
ask_timers (GDBusConnection *bus)
{
  g_dbus_connection_call (bus, CLOCK_NAME, TIMERS_PATH, TIMERS_IFACE, "GetTimers", NULL, G_VARIANT_TYPE ("(aa{sv})"),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, focus->cancellable, on_timers_got, NULL);
}

static void
on_timers_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                   const char *signal, GVariant *params, gpointer data)
{
  ask_timers (bus);
}

static void
on_clock_appeared (GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
  g_dbus_connection_call (bus, CLOCK_NAME, ALARMS_PATH, "org.freedesktop.DBus.Properties", "Get",
                          g_variant_new ("(ss)", ALARMS_IFACE, "Ringing"), G_VARIANT_TYPE ("(v)"),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, 2000, focus->cancellable, on_alarm_got, NULL);
  ask_timers (bus);
}

static void
on_clock_vanished (GDBusConnection *bus, const char *name, gpointer data)
{
  if (focus && (focus->alarm || focus->timer))
    {
      focus->alarm = focus->timer = FALSE;
      update ();
    }
}

void
pod_focus_start (GDBusConnection *bus)
{
  if (focus || !bus)
    return;
  focus = g_new0 (Focus, 1);
  focus->bus = g_object_ref (bus);
  focus->cancellable = g_cancellable_new ();
  focus->calls_signal = g_dbus_connection_signal_subscribe (bus, CALLS_NAME, "org.freedesktop.DBus.Properties",
                                                            "PropertiesChanged", CALLS_PATH, NULL,
                                                            G_DBUS_SIGNAL_FLAGS_NONE, on_calls_changed, NULL, NULL);
  focus->alarms_signal = g_dbus_connection_signal_subscribe (bus, CLOCK_NAME, "org.freedesktop.DBus.Properties",
                                                             "PropertiesChanged", ALARMS_PATH, NULL,
                                                             G_DBUS_SIGNAL_FLAGS_NONE, on_alarms_changed, NULL, NULL);
  focus->timers_signal = g_dbus_connection_signal_subscribe (bus, CLOCK_NAME, TIMERS_IFACE, "Changed", TIMERS_PATH,
                                                             NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_timers_changed, NULL,
                                                             NULL);
  focus->calls_watch = g_bus_watch_name_on_connection (bus, CALLS_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                       on_calls_appeared, on_calls_vanished, NULL, NULL);
  focus->clock_watch = g_bus_watch_name_on_connection (bus, CLOCK_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                       on_clock_appeared, on_clock_vanished, NULL, NULL);
  g_signal_connect (pod_player_get_default (), "state-changed", G_CALLBACK (on_player_state), NULL);
}

void
pod_focus_stop (void)
{
  if (!focus)
    return;
  g_signal_handlers_disconnect_by_func (pod_player_get_default (), on_player_state, NULL);
  g_cancellable_cancel (focus->cancellable);
  g_object_unref (focus->cancellable);
  g_dbus_connection_signal_unsubscribe (focus->bus, focus->calls_signal);
  g_dbus_connection_signal_unsubscribe (focus->bus, focus->alarms_signal);
  g_dbus_connection_signal_unsubscribe (focus->bus, focus->timers_signal);
  g_bus_unwatch_name (focus->calls_watch);
  g_bus_unwatch_name (focus->clock_watch);
  g_object_unref (focus->bus);
  g_clear_pointer (&focus, g_free);
}
