/* Fingerprint's rules (ns-fpmodel.c): the finger a new fingerprint takes, the enrolment's stages and ring for the
 * POCO X3's 27 steps (26 samples and fprintd's duplicate check) and for a device of fewer, each enroll status as
 * Android takes it, and the names the list shows.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "../src/ns-fpmodel.h"

#include <string.h>

static void
test_fingers (void)
{
  const char *none[] = { NULL };
  const char *one[] = { "right-index-finger", NULL };
  const char *two[] = { "left-index-finger", "right-index-finger", NULL };
  const char *all[] = { "right-index-finger", "left-index-finger", "right-thumb", "left-thumb", "right-middle-finger",
                        "left-middle-finger", "right-ring-finger", "left-ring-finger", "right-little-finger",
                        "left-little-finger", NULL };

  g_assert_cmpstr (ns_fp_next_finger (none), ==, "right-index-finger");
  g_assert_cmpstr (ns_fp_next_finger (NULL), ==, "right-index-finger");
  g_assert_cmpstr (ns_fp_next_finger (one), ==, "left-index-finger");
  g_assert_cmpstr (ns_fp_next_finger (two), ==, "right-thumb");
  g_assert_null (ns_fp_next_finger (all));
  g_assert_true (ns_fp_is_finger ("left-little-finger"));
  g_assert_false (ns_fp_is_finger ("any"));
}

static void
test_stages (void)
{
  /* 27: round (27 * 0.36) = 10, round (27 * 0.52) = 14, round (27 * 0.76) = 21 */
  g_assert_cmpint (ns_fp_stage (0, 27), ==, NS_FP_STAGE_TOUCH);
  g_assert_cmpint (ns_fp_stage (1, 27), ==, NS_FP_STAGE_LIFT);
  g_assert_cmpint (ns_fp_stage (9, 27), ==, NS_FP_STAGE_LIFT);
  g_assert_cmpint (ns_fp_stage (10, 27), ==, NS_FP_STAGE_TIP);
  g_assert_cmpint (ns_fp_stage (13, 27), ==, NS_FP_STAGE_TIP);
  g_assert_cmpint (ns_fp_stage (14, 27), ==, NS_FP_STAGE_LEFT_EDGE);
  g_assert_cmpint (ns_fp_stage (20, 27), ==, NS_FP_STAGE_LEFT_EDGE);
  g_assert_cmpint (ns_fp_stage (21, 27), ==, NS_FP_STAGE_RIGHT_EDGE);
  g_assert_cmpint (ns_fp_stage (26, 27), ==, NS_FP_STAGE_RIGHT_EDGE);
  /* the virtual device's 5 (and fprintd's check: 6): round 2.16 = 2, 3.12 = 3, 4.56 = 5 */
  g_assert_cmpint (ns_fp_stage (1, 6), ==, NS_FP_STAGE_LIFT);
  g_assert_cmpint (ns_fp_stage (2, 6), ==, NS_FP_STAGE_TIP);
  g_assert_cmpint (ns_fp_stage (3, 6), ==, NS_FP_STAGE_LEFT_EDGE);
  g_assert_cmpint (ns_fp_stage (5, 6), ==, NS_FP_STAGE_RIGHT_EDGE);
  /* before the device said how many */
  g_assert_cmpint (ns_fp_stage (3, -1), ==, NS_FP_STAGE_TOUCH);
  g_assert_cmpstr (ns_fp_stage_title (NS_FP_STAGE_TOUCH), ==, "Touch the sensor");
  g_assert_cmpstr (ns_fp_stage_title (NS_FP_STAGE_LIFT), ==, "Lift, then touch again");
  g_assert_cmpstr (ns_fp_stage_message (NS_FP_STAGE_TIP), ==, "");

  /* the POCO: 26 samples (27 stages less fprintd's check), empty until the first touch */
  g_assert_cmpfloat_with_epsilon (ns_fp_progress (0, 26), 0.0, 1e-9);
  g_assert_cmpfloat_with_epsilon (ns_fp_progress (13, 26), 0.5, 1e-9);
  g_assert_cmpfloat_with_epsilon (ns_fp_progress (26, 26), 1.0, 1e-9);
  g_assert_cmpfloat_with_epsilon (ns_fp_progress (40, 27), 1.0, 1e-9);
  g_assert_cmpfloat_with_epsilon (ns_fp_progress (5, -1), 0.0, 1e-9);
}

static void
test_check (void)
{
  /* the POCO's check passes before any touch: at once after EnrollStart */
  g_assert_true (ns_fp_is_check (0, 0));
  g_assert_true (ns_fp_is_check (0, 300));
  /* a first touch takes longer than that: a sample (a device without the check) */
  g_assert_false (ns_fp_is_check (0, NS_FP_CHECK_MS));
  g_assert_false (ns_fp_is_check (0, 4000));
  /* only the first */
  g_assert_false (ns_fp_is_check (1, 10));
}

static void
test_timeout (void)
{
  /* the POCO's sensor ends an untouched enrolment after 60 s (120 s before the first touch): a time-out */
  g_assert_true (ns_fp_is_timeout ("enroll-unknown-error", 60000));
  g_assert_true (ns_fp_is_timeout ("enroll-unknown-error", 120000));
  g_assert_true (ns_fp_is_timeout ("enroll-unknown-error", NS_FP_DEVICE_TIMEOUT_MS));
  /* sooner, it failed */
  g_assert_false (ns_fp_is_timeout ("enroll-unknown-error", 2000));
  /* other statuses are what they say */
  g_assert_false (ns_fp_is_timeout ("enroll-failed", 60000));
  g_assert_false (ns_fp_is_timeout ("enroll-data-full", 60000));
  g_assert_false (ns_fp_is_timeout (NULL, 60000));
}

static void
test_events (void)
{
  const char *help;

  g_assert_cmpint (ns_fp_enroll_event ("enroll-stage-passed", FALSE, &help), ==, NS_FP_EVENT_PROGRESS);
  g_assert_null (help);
  g_assert_cmpint (ns_fp_enroll_event ("enroll-retry-scan", FALSE, &help), ==, NS_FP_EVENT_HELP);
  g_assert_cmpstr (help, ==, "Fingerprint not recognized. Try again.");
  g_assert_cmpint (ns_fp_enroll_event ("enroll-swipe-too-short", FALSE, &help), ==, NS_FP_EVENT_HELP);
  g_assert_cmpstr (help, ==, "Press firmly on the sensor");
  g_assert_cmpint (ns_fp_enroll_event ("enroll-finger-not-centered", FALSE, &help), ==, NS_FP_EVENT_HELP);
  g_assert_cmpstr (help, ==, "Press firmly on the sensor");
  g_assert_cmpint (ns_fp_enroll_event ("enroll-remove-and-retry", FALSE, &help), ==, NS_FP_EVENT_HELP);
  g_assert_cmpstr (help, ==, "Change the position of your finger slightly each time");
  g_assert_cmpint (ns_fp_enroll_event ("enroll-too-fast", FALSE, &help), ==, NS_FP_EVENT_HELP);
  g_assert_cmpint (ns_fp_enroll_event ("enroll-duplicate", TRUE, &help), ==, NS_FP_EVENT_DUPLICATE);
  g_assert_cmpstr (help, ==, "Try another fingerprint");
  g_assert_cmpint (ns_fp_enroll_event ("enroll-completed", TRUE, &help), ==, NS_FP_EVENT_COMPLETED);
  g_assert_cmpint (ns_fp_enroll_event ("enroll-failed", TRUE, &help), ==, NS_FP_EVENT_FAILED);
  g_assert_null (help);
  g_assert_cmpint (ns_fp_enroll_event ("enroll-data-full", TRUE, &help), ==, NS_FP_EVENT_ERROR);
  g_assert_cmpint (ns_fp_enroll_event ("enroll-disconnected", TRUE, &help), ==, NS_FP_EVENT_ERROR);
  g_assert_cmpint (ns_fp_enroll_event ("enroll-unknown-error", TRUE, &help), ==, NS_FP_EVENT_ERROR);
  g_assert_null (help);
}

static GVariant *
parse (const char *text)
{
  return g_variant_ref_sink (g_variant_new_parsed (text));
}

static void
test_names (void)
{
  const char *two[] = { "left-index-finger", "right-index-finger", NULL };
  const char *three[] = { "left-index-finger", "right-index-finger", "right-thumb", NULL };
  g_autoptr (GVariant) empty = g_variant_ref_sink (g_variant_new_array (G_VARIANT_TYPE ("{ss}"), NULL, 0));
  g_autoptr (GVariant) synced = NULL, renamed = NULL, gap = NULL, more = NULL, again = NULL;
  g_auto (GStrv) order = NULL;
  g_autofree char *next = NULL, *text = NULL;

  /* enrolled elsewhere: named in the order fingers are taken */
  synced = g_variant_ref_sink (ns_fp_names_sync (empty, two, "Finger %d"));
  text = g_variant_print (synced, FALSE);
  g_assert_cmpstr (text, ==, "{'right-index-finger': 'Finger 1', 'left-index-finger': 'Finger 2'}");
  g_clear_pointer (&text, g_free);

  renamed = g_variant_ref_sink (ns_fp_names_set (synced, "right-index-finger", "Thumb"));
  text = g_variant_print (renamed, FALSE);
  g_assert_cmpstr (text, ==, "{'right-index-finger': 'Thumb', 'left-index-finger': 'Finger 2'}");
  g_clear_pointer (&text, g_free);
  /* the lowest number no name has */
  next = ns_fp_unique_name (renamed, "Finger %d");
  g_assert_cmpstr (next, ==, "Finger 1");
  g_clear_pointer (&next, g_free);
  next = ns_fp_unique_name (synced, "Finger %d");
  g_assert_cmpstr (next, ==, "Finger 3");

  /* a finger deleted elsewhere loses its name; the order stays the one they were added in */
  gap = parse ("{'right-thumb': 'Finger 3', 'left-index-finger': 'Finger 2', 'gone': 'Finger 1'}");
  more = g_variant_ref_sink (ns_fp_names_sync (gap, three, "Finger %d"));
  text = g_variant_print (more, FALSE);
  g_assert_cmpstr (text, ==,
                   "{'right-thumb': 'Finger 3', 'left-index-finger': 'Finger 2', 'right-index-finger': 'Finger 1'}");
  order = ns_fp_sorted (more, three);
  g_assert_cmpstr (order[0], ==, "right-thumb");
  g_assert_cmpstr (order[1], ==, "left-index-finger");
  g_assert_cmpstr (order[2], ==, "right-index-finger");
  g_assert_null (order[3]);
  g_clear_pointer (&order, g_strfreev);
  /* one without a name comes last */
  order = ns_fp_sorted (gap, three);
  g_assert_cmpstr (order[2], ==, "right-index-finger");
  /* nothing enrolled: nothing named */
  again = g_variant_ref_sink (ns_fp_names_sync (more, NULL, "Finger %d"));
  g_assert_cmpuint (g_variant_n_children (again), ==, 0);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/fpmodel/fingers", test_fingers);
  g_test_add_func ("/fpmodel/stages", test_stages);
  g_test_add_func ("/fpmodel/check", test_check);
  g_test_add_func ("/fpmodel/timeout", test_timeout);
  g_test_add_func ("/fpmodel/events", test_events);
  g_test_add_func ("/fpmodel/names", test_names);
  return g_test_run ();
}
