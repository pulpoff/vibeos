/* Fingerprint: Android's rules for setting one up and keeping it, apart from the pages (ns-fpmodel.h).
 *
 * The stages are the side sensor's (SfpsEnrollmentFeatureImpl, config_sfps_enroll_stage_thresholds), as the POCO X3's
 * sensor is in the power key; their first, the finger's centre, is said the way the sensor on a phone's back says it
 * ("Lift, then touch again"), as LineageOS says it on that phone. The steps are fprintd's num-enroll-stages: the
 * device's own samples and, for a device that can identify (a match-on-chip sensor), fprintd's check for a fingerprint
 * set up already, which passes as the first step.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "ns-fpmodel.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>

/* the fingers a new fingerprint is enrolled as, in this order: fprintd keeps one print per finger name, and the name
 * means nothing to the owner here (the list shows the names of fingerprint-names) */
static const char *const fingers[] = {
  "right-index-finger", "left-index-finger", "right-thumb", "left-thumb", "right-middle-finger",
  "left-middle-finger", "right-ring-finger", "left-ring-finger", "right-little-finger", "left-little-finger",
};


gboolean
ns_fp_is_finger (const char *name)
{
  for (guint i = 0; i < G_N_ELEMENTS (fingers); i++)
    if (!g_strcmp0 (name, fingers[i]))
      return TRUE;
  return FALSE;
}


static gboolean
listed (const char *const *list, const char *name)
{
  return list && g_strv_contains (list, name);
}


const char *
ns_fp_next_finger (const char *const *enrolled)
{
  for (guint i = 0; i < G_N_ELEMENTS (fingers); i++)
    if (!listed (enrolled, fingers[i]))
      return fingers[i];
  return NULL;
}


/* FingerprintEnrollEnrolling.getStageThresholdSteps: Math.round (steps * threshold) */
static int
threshold (int total, double fraction)
{
  return (int) floor (total * fraction + 0.5);
}


gboolean
ns_fp_is_check (int passed_before, gint64 ms_since_start)
{
  return passed_before == 0 && ms_since_start >= 0 && ms_since_start < NS_FP_CHECK_MS;
}


gboolean
ns_fp_is_timeout (const char *status, gint64 ms_idle)
{
  return !g_strcmp0 (status, "enroll-unknown-error") && ms_idle >= NS_FP_DEVICE_TIMEOUT_MS;
}


NsFpStage
ns_fp_stage (int done, int total)
{
  if (done <= 0 || total <= 0)
    return NS_FP_STAGE_TOUCH;
  if (done < threshold (total, 0.36))
    return NS_FP_STAGE_LIFT;
  if (done < threshold (total, 0.52))
    return NS_FP_STAGE_TIP;
  if (done < threshold (total, 0.76))
    return NS_FP_STAGE_LEFT_EDGE;
  return NS_FP_STAGE_RIGHT_EDGE;
}


const char *
ns_fp_stage_title (NsFpStage stage)
{
  switch (stage) {
  case NS_FP_STAGE_TOUCH:
    /* android: Settings security_settings_fingerprint_enroll_start_title */
    return N_("Touch the sensor");
  case NS_FP_STAGE_LIFT:
    /* android: Settings security_settings_fingerprint_enroll_repeat_title */
    return N_("Lift, then touch again");
  case NS_FP_STAGE_TIP:
    /* android: Settings security_settings_sfps_enroll_fingertip_title */
    return N_("Place the tip of your finger on the sensor");
  case NS_FP_STAGE_LEFT_EDGE:
    /* android: Settings security_settings_sfps_enroll_left_edge_title */
    return N_("Place the left edge of your finger on the sensor");
  case NS_FP_STAGE_RIGHT_EDGE:
  default:
    /* android: Settings security_settings_sfps_enroll_right_edge_title */
    return N_("Finally, place the right edge of your finger on the sensor");
  }
}


const char *
ns_fp_stage_message (NsFpStage stage)
{
  switch (stage) {
  case NS_FP_STAGE_TOUCH:
    /* android: Settings security_settings_fingerprint_enroll_start_message */
    return N_("Put your finger on the sensor and lift after you feel a vibration");
  case NS_FP_STAGE_LIFT:
    /* the side sensor's (a press would turn the screen off) */
    /* android: Settings security_settings_sfps_enroll_start_message */
    return N_("Without pressing the button, keep your fingerprint on the sensor until you feel a vibration.\n\n"
              "Move your finger slightly each time. This helps capture more of your fingerprint.");
  default:
    /* the edges: the header says it all (the side sensor's stages have no line under it) */
    return "";
  }
}


double
ns_fp_progress (int done, int total)
{
  if (total <= 0)
    return 0.0;
  return CLAMP ((double) MAX (done, 0) / total, 0.0, 1.0);
}


/* the help line for fprintd's retries, as Android says the HAL's acquired messages (FingerprintManager) */
static const char *
retry_help (const char *status)
{
  if (!g_strcmp0 (status, "enroll-swipe-too-short") || !g_strcmp0 (status, "enroll-too-fast"))
    /* android: Framework fingerprint_acquired_too_fast */
    return N_("Press firmly on the sensor");
  if (!g_strcmp0 (status, "enroll-finger-not-centered"))
    /* android: Framework fingerprint_acquired_partial */
    return N_("Press firmly on the sensor");
  if (!g_strcmp0 (status, "enroll-remove-and-retry"))
    /* the POCO's TA gives it for a part of the finger sampled already (and for a dirty sensor): Android's for a
     * finger that did not move between samples */
    /* android: Framework fingerprint_acquired_immobile */
    return N_("Change the position of your finger slightly each time");
  /* enroll-retry-scan, and a retry of a later fprintd */
  /* android: Framework fingerprint_acquired_insufficient */
  return N_("Fingerprint not recognized. Try again.");
}


NsFpEvent
ns_fp_enroll_event (const char *status, gboolean done, const char **help)
{
  *help = NULL;
  if (!g_strcmp0 (status, "enroll-stage-passed"))
    return NS_FP_EVENT_PROGRESS;
  if (!g_strcmp0 (status, "enroll-completed"))
    return NS_FP_EVENT_COMPLETED;
  if (!g_strcmp0 (status, "enroll-duplicate")) {
    /* android: Framework fingerprint_acquired_already_enrolled */
    *help = N_("Try another fingerprint");
    return NS_FP_EVENT_DUPLICATE;
  }
  if (!g_strcmp0 (status, "enroll-failed"))
    return NS_FP_EVENT_FAILED;
  if (!done && status && g_str_has_prefix (status, "enroll-")) {
    *help = retry_help (status);
    return NS_FP_EVENT_HELP;
  }
  /* enroll-data-full, enroll-disconnected, enroll-unknown-error, anything else that ends it */
  return NS_FP_EVENT_ERROR;
}


/* --- the names ------------------------------------------------------------------------------------------------ */

GVariant *
ns_fp_names_set (GVariant *names, const char *finger, const char *name)
{
  GVariantBuilder b;
  GVariantIter iter;
  const char *f, *n;
  gboolean placed = FALSE;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{ss}"));
  if (names) {
    g_variant_iter_init (&iter, names);
    while (g_variant_iter_next (&iter, "{&s&s}", &f, &n)) {
      if (!g_strcmp0 (f, finger)) {
        if (!placed)
          g_variant_builder_add (&b, "{ss}", f, name);
        placed = TRUE;
      } else {
        g_variant_builder_add (&b, "{ss}", f, n);
      }
    }
  }
  if (!placed)
    g_variant_builder_add (&b, "{ss}", finger, name);
  return g_variant_builder_end (&b);
}


static gboolean
name_taken (GVariant *names, const char *name)
{
  GVariantIter iter;
  const char *f, *n;

  if (!names)
    return FALSE;
  g_variant_iter_init (&iter, names);
  while (g_variant_iter_next (&iter, "{&s&s}", &f, &n))
    if (!g_strcmp0 (n, name))
      return TRUE;
  return FALSE;
}


char *
ns_fp_unique_name (GVariant *names, const char *format)
{
  for (int i = 1;; i++) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
    char *name = g_strdup_printf (format, i);
#pragma GCC diagnostic pop
    if (!name_taken (names, name))
      return name;
    g_free (name);
  }
}


GVariant *
ns_fp_names_sync (GVariant *names, const char *const *enrolled, const char *format)
{
  GVariantBuilder b;
  GVariantIter iter;
  const char *f, *n;
  g_autoptr (GVariant) kept = NULL;

  /* the names of the fingers fprintd still has, in their order */
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{ss}"));
  if (names) {
    g_variant_iter_init (&iter, names);
    while (g_variant_iter_next (&iter, "{&s&s}", &f, &n))
      if (listed (enrolled, f))
        g_variant_builder_add (&b, "{ss}", f, n);
  }
  kept = g_variant_ref_sink (g_variant_builder_end (&b));
  /* then one for each finger without a name (enrolled elsewhere: fprintd-enroll), in the order fingers are taken */
  for (guint i = 0; i < G_N_ELEMENTS (fingers); i++) {
    const char *name;

    if (!listed (enrolled, fingers[i]) || g_variant_lookup (kept, fingers[i], "&s", &name))
      continue;
    {
      g_autofree char *unique = ns_fp_unique_name (kept, format);
      GVariant *more = g_variant_ref_sink (ns_fp_names_set (kept, fingers[i], unique));

      g_variant_unref (kept);
      kept = more;
    }
  }
  /* floating, as the others' */
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{ss}"));
  g_variant_iter_init (&iter, kept);
  while (g_variant_iter_next (&iter, "{&s&s}", &f, &n))
    g_variant_builder_add (&b, "{ss}", f, n);
  return g_variant_builder_end (&b);
}


char **
ns_fp_sorted (GVariant *names, const char *const *enrolled)
{
  GPtrArray *out = g_ptr_array_new ();
  GVariantIter iter;
  const char *f, *n;

  if (names) {
    g_variant_iter_init (&iter, names);
    while (g_variant_iter_next (&iter, "{&s&s}", &f, &n))
      if (listed (enrolled, f))
        g_ptr_array_add (out, g_strdup (f));
  }
  for (guint i = 0; enrolled && enrolled[i]; i++) {
    gboolean seen = FALSE;

    for (guint k = 0; k < out->len && !seen; k++)
      seen = !g_strcmp0 (out->pdata[k], enrolled[i]);
    if (!seen)
      g_ptr_array_add (out, g_strdup (enrolled[i]));
  }
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}
