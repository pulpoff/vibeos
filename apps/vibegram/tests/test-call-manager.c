/* VgCallManager against the made-up TDLib of call-fake.h: two accounts (and a third that calls), the calls
 * connected for real, on test media.
 *
 * What is looked at: a call placed, answered and hung up on both sides; declined; missed (the caller gives up, and
 * TDLib's timeout); one call at a time (a second caller turned away); phone calls (a call that comes during one is
 * turned away, one cannot be placed, an answered one puts ours on hold); signaling before the callee is ready;
 * TDLib's errors; a call from before a restart. */
#include "call-fake.h"

static gboolean
a_waiting (void)
{
  return vg_call_manager_phase (A.m) == VG_CALL_WAITING && vg_call_manager_received (A.m);
}
static gboolean a_ringing (void) { return vg_call_manager_phase (A.m) == VG_CALL_RINGING; }
static gboolean b_ringing (void) { return vg_call_manager_phase (B.m) == VG_CALL_RINGING; }
static gboolean c_ringing (void) { return vg_call_manager_phase (C.m) == VG_CALL_RINGING; }
static gboolean
both_connected (void)
{
  return vg_call_manager_phase (A.m) == VG_CALL_ACTIVE && vg_call_manager_phase (B.m) == VG_CALL_ACTIVE &&
         vg_call_manager_net (A.m) == VG_CALL_NET_CONNECTED && vg_call_manager_net (B.m) == VG_CALL_NET_CONNECTED;
}
static gboolean a_ended (void) { return vg_call_manager_phase (A.m) == VG_CALL_ENDED; }
static gboolean b_ended (void) { return vg_call_manager_phase (B.m) == VG_CALL_ENDED; }
static gboolean c_ended (void) { return vg_call_manager_phase (C.m) == VG_CALL_ENDED; }
static gboolean both_ended (void) { return a_ended () && b_ended (); }
static gboolean a_hears_b_muted (void) { return vg_call_manager_remote_muted (A.m); }
static gboolean a_hears_b (void) { return !vg_call_manager_remote_muted (A.m); }
static gboolean b_hears_a_muted (void) { return vg_call_manager_remote_muted (B.m); }

static void
place_and_answer (gboolean video)
{
  g_autoptr (GError) error = NULL;

  g_assert_true (vg_call_manager_call (A.m, USER_B, video, &error));
  g_assert_no_error (error);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_REQUESTING);
  g_assert_true (wait_for (b_ringing, 3000));
  g_assert_true (wait_for (a_waiting, 3000));
  g_assert_cmpint (vg_call_manager_user (B.m), ==, USER_A);
  g_assert_cmpint (vg_call_manager_is_video (B.m), ==, video);
  g_assert_false (vg_call_manager_outgoing (B.m));
  g_assert_true (vg_call_manager_accept (B.m, video, &error));
  g_assert_no_error (error);
  g_assert_true (wait_for (both_connected, 25000));
  g_assert_nonnull (vg_call_manager_emojis (A.m));
  g_assert_cmpuint (g_strv_length ((char **) vg_call_manager_emojis (A.m)), ==, 4);
}

static void
test_call (void)
{
  setup ();
  place_and_answer (FALSE);
  g_assert_null (vg_call_manager_emojis (C.m));
  /* the far end's mute, by MediaState over the data channel */
  vg_call_manager_set_muted (A.m, TRUE);
  g_assert_true (wait_for (b_hears_a_muted, 5000));
  wait_for (NULL, 1200);
  g_assert_cmpint (vg_call_manager_duration (A.m), >=, 1);
  vg_call_manager_hang_up (B.m);
  g_assert_true (wait_for (both_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (A.m), ==, VG_CALL_END_HUNG_UP);
  g_assert_cmpint (vg_call_manager_end (B.m), ==, VG_CALL_END_HUNG_UP);
  g_assert_cmpuint (A.missed + B.missed, ==, 0);
  vg_call_manager_dismiss (A.m);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_IDLE);
  teardown ();
}

static gboolean a_sees_video (void) { return vg_call_manager_remote_video (A.m) == VG_CALL_VIDEO_ACTIVE; }
static gboolean b_sees_video (void) { return vg_call_manager_remote_video (B.m) == VG_CALL_VIDEO_ACTIVE; }
static gboolean a_sees_suspended (void) { return vg_call_manager_remote_video (A.m) == VG_CALL_VIDEO_SUSPENDED; }

static void
test_video_call (void)
{
  setup ();
  place_and_answer (TRUE);
  g_assert_true (vg_call_manager_speaker (A.m));
  g_assert_true (vg_call_manager_speaker (B.m));
  g_assert_true (wait_for (a_sees_video, 10000));
  g_assert_true (wait_for (b_sees_video, 10000));
  /* a phone call is answered on B: B on hold, A told muted and the camera paused */
  vg_call_manager_set_phone (B.m, VG_CALL_PHONE_RINGING);
  g_assert_false (vg_call_manager_held (B.m));
  vg_call_manager_set_phone (B.m, VG_CALL_PHONE_IN_CALL);
  g_assert_true (vg_call_manager_held (B.m));
  g_assert_true (wait_for (a_hears_b_muted, 5000));
  g_assert_true (wait_for (a_sees_suspended, 5000));
  g_assert_cmpint (vg_call_manager_phase (B.m), ==, VG_CALL_ACTIVE);
  vg_call_manager_set_phone (B.m, VG_CALL_PHONE_IDLE);
  g_assert_false (vg_call_manager_held (B.m));
  g_assert_true (wait_for (a_hears_b, 5000));
  g_assert_true (wait_for (a_sees_video, 5000));
  vg_call_manager_hang_up (A.m);
  g_assert_true (wait_for (both_ended, 3000));
  teardown ();
}

static void
test_declined (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  g_assert_true (wait_for (b_ringing, 3000));
  vg_call_manager_hang_up (B.m);
  g_assert_cmpint (vg_call_manager_end (B.m), ==, VG_CALL_END_DECLINED);
  g_assert_true (wait_for (a_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (A.m), ==, VG_CALL_END_DECLINED);
  g_assert_cmpuint (B.missed, ==, 0);
  teardown ();
}

static void
test_missed (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  /* the caller gives up: missed on the callee's side */
  g_assert_true (vg_call_manager_call (A.m, USER_B, TRUE, &error));
  g_assert_true (wait_for (b_ringing, 3000));
  vg_call_manager_hang_up (A.m);
  g_assert_true (wait_for (b_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (B.m), ==, VG_CALL_END_MISSED);
  g_assert_cmpuint (B.missed, ==, 1);
  vg_call_manager_dismiss (A.m);
  vg_call_manager_dismiss (B.m);

  /* hung up before TDLib answered createCall: the call is discarded when its id comes */
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  vg_call_manager_hang_up (A.m);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_ENDED);
  wait_for (NULL, 300);
  g_assert_true (((Call *) calls->pdata[calls->len - 1])->over);
  vg_call_manager_dismiss (A.m);
  vg_call_manager_dismiss (B.m);

  /* no answer: TDLib's timeout error */
  B.offline = TRUE;
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  wait_for (NULL, 100);
  {
    Call *call = calls->pdata[calls->len - 1];
    JsonObject *s = state_object ("callStateError"), *e = state_object ("error");

    json_object_set_int_member (e, "code", 4005000);
    json_object_set_string_member (e, "message", "Call timed out");
    json_object_set_object_member (s, "error", e);
    call->over = TRUE;
    update_call (&A, call, s);
  }
  g_assert_true (wait_for (a_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (A.m), ==, VG_CALL_END_MISSED);
  teardown ();
}

static void
test_busy (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  place_and_answer (FALSE);
  /* C calls B during A and B's call: turned away at once, A and B go on */
  g_assert_true (vg_call_manager_call (C.m, USER_B, FALSE, &error));
  g_assert_true (wait_for (c_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (C.m), ==, VG_CALL_END_DECLINED);
  g_assert_cmpuint (B.missed, ==, 1);
  g_assert_true (both_connected ());
  /* B cannot place a second call */
  g_assert_false (vg_call_manager_call (B.m, USER_C, FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_BUSY);
  g_clear_error (&error);
  vg_call_manager_hang_up (A.m);
  g_assert_true (wait_for (both_ended, 3000));
  teardown ();
}

static void
test_phone_call (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  /* during a phone call: ours cannot be placed, theirs is turned away */
  vg_call_manager_set_phone (A.m, VG_CALL_PHONE_IN_CALL);
  g_assert_false (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  g_assert_error (error, G_IO_ERROR, G_IO_ERROR_BUSY);
  g_clear_error (&error);
  g_assert_true (vg_call_manager_call (C.m, USER_A, FALSE, &error));
  g_assert_true (wait_for (c_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (C.m), ==, VG_CALL_END_DECLINED);
  g_assert_cmpuint (A.missed, ==, 1);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_IDLE);
  vg_call_manager_set_phone (A.m, VG_CALL_PHONE_IDLE);
  vg_call_manager_dismiss (C.m);

  /* a phone call rings while ours rings: ours rings on; the phone call is answered: ours is declined */
  g_assert_true (vg_call_manager_call (C.m, USER_A, FALSE, &error));
  g_assert_true (wait_for (a_ringing, 3000));
  vg_call_manager_set_phone (A.m, VG_CALL_PHONE_RINGING);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_RINGING);
  vg_call_manager_set_phone (A.m, VG_CALL_PHONE_IN_CALL);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_ENDED);
  g_assert_cmpint (vg_call_manager_end (A.m), ==, VG_CALL_END_BUSY);
  g_assert_true (wait_for (c_ended, 3000));
  vg_call_manager_set_phone (A.m, VG_CALL_PHONE_IDLE);
  vg_call_manager_dismiss (A.m);
  vg_call_manager_dismiss (C.m);

  /* ours not answered yet, a phone call is answered: ours is cancelled */
  g_assert_true (vg_call_manager_call (A.m, USER_C, FALSE, &error));
  g_assert_true (wait_for (c_ringing, 3000));
  vg_call_manager_set_phone (A.m, VG_CALL_PHONE_IN_CALL);
  g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_ENDED);
  g_assert_true (wait_for (c_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (C.m), ==, VG_CALL_END_MISSED);
  teardown ();
}

static void
test_errors (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  A.fail_create = TRUE;
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  g_assert_true (wait_for (a_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (A.m), ==, VG_CALL_END_ERROR);
  g_assert_nonnull (vg_call_manager_error (A.m));
  vg_call_manager_dismiss (A.m);
  A.fail_create = FALSE;

  /* a ready call this run does not know (one from before a restart): hung up as disconnected */
  {
    Call *call = g_new0 (Call, 1);

    call->caller = &C;
    call->callee = &A;
    call->caller_id = next_id++;
    call->callee_id = next_id++;
    call->ready = TRUE;
    g_ptr_array_add (calls, call);
    update_call (&A, call, ready_state ());
    wait_for (NULL, 300);
    g_assert_true (call->over);
    g_assert_cmpint (vg_call_manager_phase (A.m), ==, VG_CALL_IDLE);
  }

  teardown ();
}

static void
test_old_far_end (void)
{
  g_autoptr (GError) error = NULL;
  Call *call;
  JsonObject *ready, *protocol;
  JsonArray *versions;

  setup ();
  B.offline = TRUE;
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  wait_for (NULL, 100);
  call = calls->pdata[calls->len - 1];
  call->ready = TRUE;
  ready = ready_state ();
  protocol = json_object_get_object_member (ready, "protocol");
  versions = json_array_new ();
  json_array_add_string_element (versions, "4.0.0");
  json_array_add_string_element (versions, "2.4.4");
  json_object_set_array_member (protocol, "library_versions", versions);
  update_call (&A, call, ready);
  g_assert_true (wait_for (a_ended, 3000));
  g_assert_cmpint (vg_call_manager_end (A.m), ==, VG_CALL_END_ERROR);
  g_assert_true (call->over);
  teardown ();
}

int
main (int argc, char **argv)
{
  g_setenv ("VIBEGRAM_CALL_TEST_MEDIA", "1", TRUE);
  vg_call_media_early_init ();
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ())
    {
      g_test_skip ("no display");
      return 77;
    }
  if (!vg_call_media_available ())
    {
      g_print ("test-call-manager: skipped: GStreamer's WebRTC elements are not all here\n");
      return 77;
    }
  for (guint i = 0; i < sizeof key; i++)
    key[i] = (guint8) (i * 11 + 5);
  g_test_add_func ("/call/manager/call", test_call);
  g_test_add_func ("/call/manager/video-and-hold", test_video_call);
  g_test_add_func ("/call/manager/declined", test_declined);
  g_test_add_func ("/call/manager/missed", test_missed);
  g_test_add_func ("/call/manager/busy", test_busy);
  g_test_add_func ("/call/manager/phone-call", test_phone_call);
  g_test_add_func ("/call/manager/errors", test_errors);
  g_test_add_func ("/call/manager/old-far-end", test_old_far_end);
  return g_test_run ();
}
