/* VibeGram on a device without GStreamer's WebRTC parts: gstreamer1.0-plugins-bad, which VibeGram only recommends
 * (Debian can hold it back), not installed; VIBEGRAM_CALL_NO_WEBRTC=1 takes webrtcbin away here.
 *
 * What is looked at: calls are off with a note ("Calls need gstreamer1.0-plugins-bad"), and nothing fails: placing a
 * call is refused with that note and asks nothing of TDLib; a call that comes is declined at once (discardCall, not
 * as a lost connection) and is a missed call, never a ring that cannot be answered; the manager stays idle. */
#include "call/vg-call-manager.h"

#include <string.h>

static GPtrArray *sent;   /* the requests the manager gave TDLib */
static guint missed;

static void
on_send (JsonObject *request, VgCallRequest kind, gpointer backend)
{
  g_ptr_array_add (sent, request);
}

static void
on_missed (VgCallManager *m, gint64 user, gboolean video, gpointer data)
{
  g_assert_cmpint (user, ==, 2002);
  g_assert_true (video);
  missed++;
}

static JsonObject *
incoming (int id, gboolean video)
{
  JsonObject *u = json_object_new (), *c = json_object_new (), *s = json_object_new ();

  json_object_set_string_member (s, "@type", "callStatePending");
  json_object_set_boolean_member (s, "is_created", TRUE);
  json_object_set_boolean_member (s, "is_received", TRUE);
  json_object_set_string_member (c, "@type", "call");
  json_object_set_int_member (c, "id", id);
  json_object_set_int_member (c, "user_id", 2002);
  json_object_set_boolean_member (c, "is_outgoing", FALSE);
  json_object_set_boolean_member (c, "is_video", video);
  json_object_set_object_member (c, "state", s);
  json_object_set_string_member (u, "@type", "updateCall");
  json_object_set_object_member (u, "call", c);
  return u;
}

static void
test_no_webrtc (void)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (VgCallManager) m = NULL;
  JsonObject *u, *r;

  /* calls off, with the note */
  g_assert_false (vg_call_media_available ());
  g_assert_cmpstr (vg_call_media_unavailable_note (), ==, "Calls need gstreamer1.0-plugins-bad");

  sent = g_ptr_array_new_with_free_func ((GDestroyNotify) json_object_unref);
  m = vg_call_manager_new (on_send, NULL);
  g_signal_connect (m, "missed", G_CALLBACK (on_missed), NULL);

  /* placing one: refused with the note, nothing asked of TDLib */
  g_assert_false (vg_call_manager_call (m, 2002, FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_assert_cmpstr (error->message, ==, "Calls need gstreamer1.0-plugins-bad");
  g_assert_cmpuint (sent->len, ==, 0);
  g_assert_cmpint (vg_call_manager_phase (m), ==, VG_CALL_IDLE);

  /* one comes: declined at once and missed; nothing rings */
  u = incoming (77, TRUE);
  vg_call_manager_update (m, u);
  json_object_unref (u);
  g_assert_cmpint (vg_call_manager_phase (m), ==, VG_CALL_IDLE);
  g_assert_cmpuint (missed, ==, 1);
  g_assert_cmpuint (sent->len, ==, 1);
  r = g_ptr_array_index (sent, 0);
  g_assert_cmpstr (json_object_get_string_member (r, "@type"), ==, "discardCall");
  g_assert_cmpint (json_object_get_int_member (r, "call_id"), ==, 77);
  g_assert_false (json_object_get_boolean_member (r, "is_disconnected"));

  /* the same call's next update: nothing more */
  u = incoming (77, TRUE);
  vg_call_manager_update (m, u);
  json_object_unref (u);
  g_assert_cmpuint (missed, ==, 1);
  g_assert_cmpuint (sent->len, ==, 1);

  g_clear_object (&m);
  g_clear_pointer (&sent, g_ptr_array_unref);
}

int
main (int argc, char **argv)
{
  g_setenv ("VIBEGRAM_CALL_NO_WEBRTC", "1", TRUE);
  g_setenv ("VIBEGRAM_CALL_TEST_MEDIA", "1", TRUE);
  g_setenv ("LANGUAGE", "C", TRUE);
  vg_call_media_early_init ();
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/call/no-webrtc", test_no_webrtc);
  return g_test_run ();
}
