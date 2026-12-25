/* The app's call manager (vg-calls.h). */
#include "vg-calls.h"

static VgCallManager *manager;
static VgCallPhone *phone;

static void
on_create (VgEvent *answer, gpointer owner)
{
  if (answer->json && JSON_NODE_HOLDS_OBJECT (answer->json))
    vg_call_manager_answer (owner, VG_CALL_REQUEST_CREATE, json_node_get_object (answer->json));
}

static void
on_accept (VgEvent *answer, gpointer owner)
{
  if (answer->json && JSON_NODE_HOLDS_OBJECT (answer->json))
    vg_call_manager_answer (owner, VG_CALL_REQUEST_ACCEPT, json_node_get_object (answer->json));
}

static void
on_other (VgEvent *answer, gpointer owner)
{
  /* discardCall's and sendCallSignalingData's failures: the type only (the call is told by its updates) */
  if (g_strcmp0 (answer->type, "error") == 0)
    g_message ("[call] TDLib's error %d to a call's request", answer->error_code);
}

static void
send (JsonObject *request, VgCallRequest kind, gpointer backend)
{
  VgTd *td = backend;

  vg_td_send (td, request, kind == VG_CALL_REQUEST_CREATE ? on_create : kind == VG_CALL_REQUEST_ACCEPT ? on_accept
                           : on_other, manager);
}

static void
on_update (VgStore *store, const char *type, JsonObject *update, gpointer data)
{
  if (g_str_equal (type, "updateCall") || g_str_equal (type, "updateNewCallSignalingData"))
    vg_call_manager_update (manager, update);
}

static void
on_phone (VgCallPhoneState state, gpointer user)
{
  if (manager)
    vg_call_manager_set_phone (manager, state);
}

/* whether calls can be made here, found once the app is up (GStreamer's registry is read then, not before the first
 * frame): without gstreamer1.0-plugins-bad's WebRTC parts the Call buttons are dimmed and say why, and a call that
 * comes is a missed call */
static gboolean
check_media (gpointer data)
{
  const char *note = vg_call_media_unavailable_note ();

  if (note)
    g_message ("[call] calls are off on this device: %s", note);
  return G_SOURCE_REMOVE;
}

void
vg_calls_init (VgTd *td, VgStore *store)
{
  if (manager || !td)
    return;
  g_idle_add_full (G_PRIORITY_LOW, check_media, NULL, NULL);
  manager = vg_call_manager_new (send, td);
  g_signal_connect (store, "update", G_CALLBACK (on_update), NULL);
  phone = vg_call_phone_new (on_phone, NULL);
}

VgCallManager *
vg_calls_get (void)
{
  return manager;
}

void
vg_calls_shutdown (void)
{
  g_clear_pointer (&phone, vg_call_phone_free);
  /* its dispose hangs up a call that is up, before TDLib closes */
  g_clear_object (&manager);
}
