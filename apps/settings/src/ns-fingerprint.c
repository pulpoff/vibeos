/* Fingerprint (Lock screen): setting up fingerprints and keeping them, as LineageOS 22 (Android 15's Settings) does
 * for a sensor in the power key, above fprintd's D-Bus API (ns-fprint.c), so any device fprintd has works the same.
 *
 * The row is on the Lock screen page, after the screen lock's own rows, and only on a phone where fprintd names a
 * device: on one without (the S10e, the S20) the page is what it was. Its summary is Android's: "Setup needed", or
 * how many fingerprints there are.
 *
 * Android's flow, page by page (com.android.settings.biometrics.fingerprint):
 * - no PIN or pattern (Swipe): "Choose a screen lock" with "PIN • Fingerprint" and "Pattern • Fingerprint"
 *   (ChooseLockGeneric for a fingerprint: no lock without a secret on offer). The PIN or pattern is set as Set PIN does
 *   it (ns-pattern.c), and the flow goes on with it.
 * - a PIN or pattern: the current one first (ConfirmLock), on the shell's own PIN pad or pattern grid: polkit's prompt
 *   for fprintd's enrolment action, which is what lets this process add or delete fingerprints (ns-fpauth.c). Asked
 *   once: fprintd's own checks then find it kept. A PIN just set is not asked for again.
 * - no fingerprint yet: the introduction (FingerprintEnrollIntroduction): "Set up your fingerprint", how it works,
 *   you're in control, keep in mind; "No thanks" and "I agree".
 * - where the sensor is (FingerprintEnrollFindSensor, the side sensor's): "Touch the power button without pressing
 *   it", a drawing of the phone's edge with the power key lit. The enrolment starts here, as Android's does, and its
 *   first touch goes on to
 * - the enrolment (FingerprintEnrollEnrolling): the ring of progress around the fingerprint, filled by the device's
 *   steps (num-enroll-stages), "Touch the sensor", "Lift, then touch again", then the tip and the edges of the finger
 *   (the side sensor's stages, ns-fpmodel.c); a tick for each step; help for a touch that did not count, the ring
 *   shaken; "Lift finger, then touch sensor again" for a finger kept on the sensor past a step (2.5 s); the error
 *   dialogs for an enrolment that ends otherwise ("Can't complete fingerprint setup", with Try again; "Fingerprint
 *   setup timed out" after a minute without a touch).
 * - "Fingerprint added" (FingerprintEnrollFinish): "Add another" while there are fewer than 5, and "Done".
 * - the list (FingerprintSettings): the fingerprints by their names, "Finger 1" and on (the framework's
 *   fingerprint_name_template, the lowest number free), renamed by a tap, deleted by the bin (with Android's
 *   warning, the last one's too); "Add fingerprint", off at 5 ("You can add up to 5 fingerprints").
 * fprintd knows fingers, not names: the names are vibeos.Shell fingerprint-names, finger name to name, in the order
 * the fingerprints were added (ns-fpmodel.c).
 *
 * The sensor is powered only while fprintd holds the device for this process: from the page that finds the sensor
 * until the enrolment ends, and for a delete. Leaving the page, "Do it later", the screen going off (Android ends the
 * enrolment when its screen goes away), or a minute without a touch end the enrolment and let the device go. The power
 * key is the sensor, and a press of it instead of a touch would turn the screen off: while the enrolment runs the shell
 * knows it (vibeos.Shell FingerprintEnrolling), and a press shows Android's "To end setup, turn off screen" with Turn
 * off instead (extension/sidefps.js, Android's SideFpsEventHandler).
 *
 * Swipe from a PIN or pattern deletes the fingerprints, as Android's "Remove all types of device unlock?" says
 * (ns-shell.c asks, ns_fingerprint_delete_all deletes them).
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "ns-fingerprint.h"
#include "ns-dots.h"
#include "ns-fpauth.h"
#include "ns-fpmodel.h"
#include "ns-fprint.h"
#include "ns-pattern.h"
#include "ns-ui.h"

#include <math.h>
#include <string.h>

#define APP_ID "vibeos.Settings"
#define NAMES_KEY "fingerprint-names"
/* the ring around the fingerprint, and the glyph in it, in px */
#define RING_RADIUS_MAX 110.0
#define RING_WIDTH 8.0
#define RING_MS 250
/* the side sensor's help shake (SfpsEnrollmentFeatureImpl): 0, 40, -40, 40, 0 px over 550 ms */
#define SHAKE_MS 550
#define SHAKE_PX 40.0
/* the power key's light on the drawing, once the sensor waits for the finger: one pulse this long */
#define PULSE_MS 1600

/* --- the fingerprint, as VibeOS draws it ---------------------------------------------------------------------- */

/* ridges as nested arcs, open below, each broken once: VibeOS's own glyph, not Android's */
static void
draw_glyph (cairo_t *cr, double cx, double cy, double r, const GdkRGBA *colour)
{
  static const struct {
    double scale, gap_from, gap_to;   /* the gap, in turns from the top (clockwise) */
  } ridges[] = {
    { 1.00, 0.30, 0.37 }, { 0.80, 0.62, 0.69 }, { 0.60, 0.20, 0.27 }, { 0.40, 0.70, 0.78 }, { 0.20, 0.0, 0.0 },
  };

  cairo_save (cr);
  gdk_cairo_set_source_rgba (cr, colour);
  cairo_set_line_width (cr, MAX (1.5, r * 0.085));
  cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
  for (guint i = 0; i < G_N_ELEMENTS (ridges); i++) {
    double rx = r * ridges[i].scale * 0.78, ry = r * ridges[i].scale;
    /* open at the bottom: from 0.40 to 0.60 of a turn (from the top) nothing */
    double open_from = 0.40, open_to = 0.60;

    for (int part = 0; part < 2; part++) {
      double from = part == 0 ? open_to : 0.0, to = part == 0 ? 1.0 : open_from;

      if (ridges[i].gap_to > ridges[i].gap_from) {
        /* the gap cuts one of the two parts in two */
        if (ridges[i].gap_from >= from && ridges[i].gap_to <= to) {
          double pieces[2][2] = { { from, ridges[i].gap_from }, { ridges[i].gap_to, to } };

          for (int k = 0; k < 2; k++) {
            cairo_new_sub_path (cr);
            cairo_save (cr);
            cairo_translate (cr, cx, cy);
            cairo_scale (cr, rx, ry);
            cairo_arc (cr, 0, 0, 1, (pieces[k][0] - 0.25) * 2 * G_PI, (pieces[k][1] - 0.25) * 2 * G_PI);
            cairo_restore (cr);
          }
          continue;
        }
      }
      cairo_new_sub_path (cr);
      cairo_save (cr);
      cairo_translate (cr, cx, cy);
      cairo_scale (cr, rx, ry);
      cairo_arc (cr, 0, 0, 1, (from - 0.25) * 2 * G_PI, (to - 0.25) * 2 * G_PI);
      cairo_restore (cr);
    }
  }
  /* the core: a short stroke down the middle */
  cairo_move_to (cr, cx, cy - r * 0.08);
  cairo_line_to (cr, cx, cy + r * 0.30);
  cairo_stroke (cr);
  cairo_restore (cr);
}


static void
glyph_draw (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  GdkRGBA c = vibeos_color (VIBEOS_PRIMARY);

  draw_glyph (cr, width / 2.0, height / 2.0, MIN (width, height) / 2.0 - 2, &c);
}


/* the header's icon, as a glif page's: the fingerprint, at the start */
static GtkWidget *
glyph_new (int size)
{
  GtkWidget *a = gtk_drawing_area_new ();

  gtk_widget_set_size_request (a, size, size);
  gtk_widget_set_halign (a, GTK_ALIGN_START);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (a), glyph_draw, NULL, NULL);
  return a;
}


/* a tick, as the PIN pad's (feedbackd, if it is running): one for each step of the enrolment */
static void
tick (void)
{
  GApplication *app = g_application_get_default ();

  ns_dots_tick (app ? g_application_get_dbus_connection (app) : NULL, APP_ID);
}


/* --- a page of the flow: Android's glif layout (an icon, a header, a line under it, the page's own part, the
 * buttons at the foot), under the bar's back arrow ---------------------------------------------------------------- */

typedef struct {
  NsPage    *page;
  GtkWidget *column;      /* the scrolled part: the header and what follows it */
  GtkWidget *header, *message;
  GtkWidget *secondary, *primary;
} Glif;

static Glif
glif_new (const char *header, const char *message, gboolean scroll, const char *secondary, const char *primary)
{
  Glif g = { 0 };
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  g.column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_add_css_class (g.column, "ns-glif");
  gtk_box_append (GTK_BOX (g.column), glyph_new (40));
  g.header = gtk_label_new (header);
  gtk_widget_add_css_class (g.header, "ns-glif-header");
  gtk_label_set_wrap (GTK_LABEL (g.header), TRUE);
  gtk_label_set_xalign (GTK_LABEL (g.header), 0);
  gtk_box_append (GTK_BOX (g.column), g.header);
  g.message = gtk_label_new (message);
  gtk_widget_add_css_class (g.message, "ns-glif-message");
  gtk_label_set_wrap (GTK_LABEL (g.message), TRUE);
  gtk_label_set_xalign (GTK_LABEL (g.message), 0);
  gtk_widget_set_visible (g.message, message && *message);
  gtk_box_append (GTK_BOX (g.column), g.message);
  if (scroll) {
    GtkWidget *scroller = ns_scroller_new (g.column);

    gtk_widget_set_vexpand (scroller, TRUE);
    gtk_box_append (GTK_BOX (box), scroller);
  } else {
    gtk_widget_set_vexpand (g.column, TRUE);
    gtk_box_append (GTK_BOX (box), g.column);
  }

  /* the foot: the way out at the start, the way on at the end (FooterBarMixin) */
  gtk_widget_add_css_class (buttons, "ns-glif-buttons");
  if (secondary) {
    GtkWidget *text;

    g.secondary = vibeos_text_button_new (secondary);
    /* a long one (German's "Weiteren Fingerabdruck hinzufügen" at a large font) takes two lines, never more room
     * than the screen has: unwrapped, it made the window wider than the screen */
    text = gtk_widget_get_first_child (g.secondary);
    if (GTK_IS_LABEL (text)) {
      gtk_label_set_wrap (GTK_LABEL (text), TRUE);
      gtk_label_set_natural_wrap_mode (GTK_LABEL (text), GTK_NATURAL_WRAP_WORD);
      gtk_label_set_xalign (GTK_LABEL (text), 0);
    }
    gtk_box_append (GTK_BOX (buttons), g.secondary);
  }
  gtk_widget_set_hexpand (spacer, TRUE);
  gtk_box_append (GTK_BOX (buttons), spacer);
  if (primary) {
    g.primary = ns_button_new (primary, TRUE);
    gtk_box_append (GTK_BOX (buttons), g.primary);
  }
  gtk_box_append (GTK_BOX (box), buttons);
  /* the bar has no title: the header is the page's */
  g.page = ns_page_new_fixed ("", box);
  return g;
}


/* a label of the glif's own part */
static GtkWidget *
glif_text (GtkWidget *column, const char *text, const char *css)
{
  GtkWidget *l = gtk_label_new (text);

  gtk_label_set_wrap (GTK_LABEL (l), TRUE);
  gtk_label_set_xalign (GTK_LABEL (l), 0);
  gtk_widget_add_css_class (l, css);
  gtk_box_append (GTK_BOX (column), l);
  return l;
}


/* --- the flow ------------------------------------------------------------------------------------------------- */

typedef enum {
  ENROL_IDLE,       /* the device not held */
  ENROL_CLAIMING,   /* Claim, then EnrollStart: up to a second and more on the POCO (the sensor powers up) */
  ENROL_ARMED,      /* fprintd waits for the finger */
  ENROL_STOPPING,   /* EnrollStop, then Release */
} EnrolState;

typedef struct {
  int             refs;
  NsFprintDevice *dev;
  GSettings      *shell;        /* vibeos.Shell, for the names (NULL without the key: the finger's name shows) */
  NsPage         *origin;       /* the page the flow goes back to: Lock screen, or the list (weak) */
  char          **enrolled;
  char           *secret;       /* a PIN or pattern just set ("PIN • Fingerprint"), until polkit has had it */
  GCancellable   *cancel;       /* the authorization and the list: cancelled with the origin */

  /* the enrolment, on its page */
  NsPage         *page;         /* weak */
  GtkWidget      *header, *message, *art, *help, *spinner;
  EnrolState      state;
  gboolean        ring;         /* past the first step: the ring, no longer the power key */
  gboolean        quit;         /* the page went or the screen went off: no new start */
  char           *finger;
  int             done, total;  /* samples taken, of the device's (fprintd's check left out) */
  int             passed;       /* enroll-stage-passed since EnrollStart, the check's included */
  gboolean        told_shell;   /* the shell knows a fingerprint is being set up here (shell_enrolling) */
  gint64          armed_at;     /* when EnrollStart returned */
  gint64          last_at;      /* when EnrollStart returned or the last status came */
  double          shown;        /* the ring as drawn */
  double          from;         /* where its animation started */
  gint64          anim_start, shake_start, pulse_start;
  guint           tick_id, hint_id, timeout_id;
  gulong          status_id;
  guint           saver_sub;
  GtkWidget      *dialog;
} Fp;

static void enrol_page_new (Fp *fp);
static void enrol_stop (Fp *fp);
static void finish_page_new (Fp *fp);
static void manage_page_new (Fp *fp);
static void intro_page_new (Fp *fp);

static Fp *
fp_ref (Fp *fp)
{
  fp->refs++;
  return fp;
}

static void
fp_unref (Fp *fp)
{
  if (--fp->refs > 0)
    return;
  g_cancellable_cancel (fp->cancel);
  g_clear_object (&fp->cancel);
  g_clear_object (&fp->dev);
  g_clear_object (&fp->shell);
  g_clear_weak_pointer (&fp->origin);
  g_clear_weak_pointer (&fp->page);
  g_strfreev (fp->enrolled);
  if (fp->secret) {
    explicit_bzero (fp->secret, strlen (fp->secret));
    g_free (fp->secret);
  }
  g_free (fp->finger);
  g_free (fp);
}

static Fp *
fp_new (NsFprintDevice *dev, NsPage *origin)
{
  Fp *fp = g_new0 (Fp, 1);
  GSettings *shell = ns_settings ("vibeos.Shell");

  fp->refs = 1;
  fp->dev = g_object_ref (dev);
  fp->cancel = g_cancellable_new ();
  if (shell && ns_has_key (shell, NAMES_KEY))
    fp->shell = g_steal_pointer (&shell);
  g_clear_object (&shell);
  g_set_weak_pointer (&fp->origin, origin);
  return fp;
}

/* the page lives as long as it is open: the flow with it */
static void
fp_hold (Fp *fp, NsPage *page)
{
  g_object_set_data_full (G_OBJECT (page), "ns-fingerprint", fp_ref (fp), (GDestroyNotify) fp_unref);
}

static gboolean
fp_full (Fp *fp)
{
  return g_strv_length (fp->enrolled) >= NS_FP_MAX;
}

static GVariant *
names_get (Fp *fp)
{
  return fp->shell ? g_settings_get_value (fp->shell, NAMES_KEY) : NULL;
}

/* the fingerprint's name as the list shows it */
static char *
name_of (Fp *fp, const char *finger)
{
  g_autoptr (GVariant) names = names_get (fp);
  const char *name;

  if (names && g_variant_lookup (names, finger, "&s", &name))
    return g_strdup (name);
  return g_strdup (finger);
}

/* the names follow what fprintd has: a fingerprint deleted elsewhere loses its name, one added elsewhere gets one */
static void
names_sync (Fp *fp)
{
  g_autoptr (GVariant) names = names_get (fp);

  if (!fp->shell)
    return;
  g_settings_set_value (fp->shell, NAMES_KEY,
                        /* android: Framework fingerprint_name_template */
                        ns_fp_names_sync (names, (const char *const *) fp->enrolled, _("Finger %d")));
}


/* --- the error dialogs (FingerprintErrorDialog) --------------------------------------------------------------- */

typedef void (*Answered) (Fp *fp, gboolean again);

typedef struct {
  Fp       *fp;
  Answered  answered;
} Dialog;

static void
dialog_response (VibeosDialog *d, int response, Dialog *dlg)
{
  Fp *fp = dlg->fp;

  fp->dialog = NULL;
  dlg->answered (fp, response == VIBEOS_RESPONSE_OK);
}

static void
dialog_free (Dialog *dlg)
{
  fp_unref (dlg->fp);
  g_free (dlg);
}

/* over the enrolment's page; @again ("Try again") or none, and "OK" */
static void
error_dialog (Fp *fp, const char *title, const char *message, gboolean again, Answered answered)
{
  VibeosDialog *d = vibeos_dialog_new (title);
  Dialog *dlg = g_new0 (Dialog, 1);
  GtkWidget *parent = fp->page ? GTK_WIDGET (fp->page) : GTK_WIDGET (ns_ui_get_list_detail ());
  VibeosListDetail *ld = ns_ui_get_list_detail ();

  dlg->fp = fp_ref (fp);
  dlg->answered = answered;
  vibeos_dialog_set_message (d, message);
  if (again) {
    /* android: Settings security_settings_fingerprint_enroll_dialog_ok */
    vibeos_dialog_add_button (d, _("OK"), VIBEOS_RESPONSE_CANCEL);
    /* android: Settings security_settings_fingerprint_enroll_dialog_try_again */
    vibeos_dialog_add_button (d, _("Try again"), VIBEOS_RESPONSE_OK);
  } else {
    vibeos_dialog_add_button (d, _("OK"), VIBEOS_RESPONSE_CANCEL);
  }
  g_signal_connect_data (d, "response", G_CALLBACK (dialog_response), dlg,
                         (GClosureNotify) (void (*) (void)) dialog_free, 0);
  if (ld && vibeos_list_detail_is_split (ld) && gtk_widget_is_ancestor (parent, vibeos_list_detail_get_detail_pane (ld)))
    vibeos_dialog_set_anchor (d, vibeos_list_detail_get_detail_pane (ld));
  fp->dialog = GTK_WIDGET (d);
  vibeos_dialog_present (d, parent);
}


/* --- the enrolment -------------------------------------------------------------------------------------------- */

static gboolean
ring_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  Fp *fp = data;
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  double target = ns_fp_progress (fp->done, fp->total);
  double t = CLAMP ((now - fp->anim_start) / (RING_MS * 1000.0), 0.0, 1.0);
  gboolean moving = t < 1.0;

  fp->shown = fp->from + (target - fp->from) * (1 - (1 - t) * (1 - t));
  if (fp->shake_start && now - fp->shake_start < SHAKE_MS * 1000)
    moving = TRUE;
  else
    fp->shake_start = 0;
  /* the power key's pulse, while the sensor waits on the first page */
  if (!fp->ring && fp->state == ENROL_ARMED)
    moving = TRUE;
  gtk_widget_queue_draw (widget);
  if (moving)
    return G_SOURCE_CONTINUE;
  fp->tick_id = 0;
  return G_SOURCE_REMOVE;
}

static void
animate (Fp *fp)
{
  if (!fp->art)
    return;
  if (!fp->tick_id)
    fp->tick_id = gtk_widget_add_tick_callback (fp->art, ring_tick, fp, NULL);
}

static void
ring_to (Fp *fp)
{
  fp->from = fp->shown;
  fp->anim_start = g_get_monotonic_time ();
  animate (fp);
}

/* AOSP's help animator: 0, 40, -40, 40, 0 over 550 ms, accelerating */
static double
shake_offset (Fp *fp)
{
  double t, k;

  if (!fp->shake_start)
    return 0;
  t = CLAMP ((g_get_monotonic_time () - fp->shake_start) / (SHAKE_MS * 1000.0), 0.0, 1.0);
  t = t * t;
  k = t * 4;
  if (k < 1)
    return SHAKE_PX * k;
  if (k < 2)
    return SHAKE_PX * (1 - 2 * (k - 1));
  if (k < 3)
    return -SHAKE_PX + 2 * SHAKE_PX * (k - 2);
  return SHAKE_PX * (1 - (k - 3));
}

/* the phone from the front, its edge with the volume key (raised) and under it the power key (flat), lit while the
 * sensor waits for the finger; the fingerprint beside it. The power key is on the phone's right edge (the POCO X3's),
 * whatever the language's direction. */
static void
draw_phone (Fp *fp, cairo_t *cr, int width, int height)
{
  GdkRGBA outline = vibeos_color (VIBEOS_OUTLINE), screen = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);
  GdkRGBA key = vibeos_color (VIBEOS_PRIMARY), glyph = vibeos_color (VIBEOS_PRIMARY);
  double h = MIN (height * 0.86, 300.0), w = h * 0.47;
  double x = (width - w) / 2.0 - 12, y = (height - h) / 2.0, rad = w * 0.14;
  double key_y = y + h * 0.42, key_h = h * 0.11;
  gboolean waiting = fp->state == ENROL_ARMED;

  /* the body */
  cairo_new_sub_path (cr);
  cairo_arc (cr, x + w - rad, y + rad, rad, -G_PI / 2, 0);
  cairo_arc (cr, x + w - rad, y + h - rad, rad, 0, G_PI / 2);
  cairo_arc (cr, x + rad, y + h - rad, rad, G_PI / 2, G_PI);
  cairo_arc (cr, x + rad, y + rad, rad, G_PI, 3 * G_PI / 2);
  cairo_close_path (cr);
  gdk_cairo_set_source_rgba (cr, &screen);
  cairo_fill_preserve (cr);
  gdk_cairo_set_source_rgba (cr, &outline);
  cairo_set_line_width (cr, 3);
  cairo_stroke (cr);
  /* the volume key, raised from the edge */
  cairo_rectangle (cr, x + w, y + h * 0.20, 5, h * 0.17);
  gdk_cairo_set_source_rgba (cr, &outline);
  cairo_fill (cr);
  /* the power key, flat: lit, and a pulse from it, while the sensor waits */
  if (waiting) {
    double t = fmod ((g_get_monotonic_time () - fp->pulse_start) / (PULSE_MS * 1000.0), 1.0);

    cairo_save (cr);
    cairo_set_source_rgba (cr, key.red, key.green, key.blue, 0.35 * (1 - t));
    cairo_arc (cr, x + w, key_y + key_h / 2, key_h * (0.6 + 1.2 * t), 0, 2 * G_PI);
    cairo_fill (cr);
    cairo_restore (cr);
  }
  cairo_rectangle (cr, x + w - 1.5, key_y, 4, key_h);
  if (waiting)
    gdk_cairo_set_source_rgba (cr, &key);
  else
    gdk_cairo_set_source_rgba (cr, &outline);
  cairo_fill (cr);
  if (!waiting)
    glyph = vibeos_color (VIBEOS_OUTLINE);
  draw_glyph (cr, x + w + 34 + shake_offset (fp), key_y + key_h / 2, 18, &glyph);
}

static void
draw_ring (Fp *fp, cairo_t *cr, int width, int height)
{
  GdkRGBA track = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), fill = vibeos_color (VIBEOS_PRIMARY);
  GdkRGBA glyph = vibeos_color (fp->state == ENROL_ARMED ? VIBEOS_PRIMARY : VIBEOS_OUTLINE);
  double r = MIN (MIN (width, height) / 2.0 - RING_WIDTH, RING_RADIUS_MAX);
  double cx = width / 2.0 + shake_offset (fp), cy = height / 2.0;

  cairo_set_line_width (cr, RING_WIDTH);
  cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
  gdk_cairo_set_source_rgba (cr, &track);
  cairo_arc (cr, cx, cy, r, 0, 2 * G_PI);
  cairo_stroke (cr);
  if (fp->shown > 0) {
    gdk_cairo_set_source_rgba (cr, &fill);
    cairo_arc (cr, cx, cy, r, -G_PI / 2, -G_PI / 2 + 2 * G_PI * fp->shown);
    cairo_stroke (cr);
  }
  draw_glyph (cr, cx, cy, r * 0.55, &glyph);
}

static void
art_draw (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  Fp *fp = data;

  if (fp->ring)
    draw_ring (fp, cr, width, height);
  else
    draw_phone (fp, cr, width, height);
}

/* the header and the line under it for where the enrolment is */
static void
enrol_texts (Fp *fp)
{
  NsFpStage stage;

  if (!fp->page)
    return;
  if (!fp->ring) {
    /* android: Settings security_settings_sfps_enroll_find_sensor_title */
    gtk_label_set_text (GTK_LABEL (fp->header), _("Touch the power button without pressing it"));
    /* android: Settings security_settings_sfps_enroll_find_sensor_message */
    gtk_label_set_text (GTK_LABEL (fp->message), _("The fingerprint sensor is on the power button. It’s the flat "
                                                   "button next to the raised volume button on the edge of the "
                                                   "phone."));
    gtk_widget_set_visible (fp->message, TRUE);
    return;
  }
  stage = ns_fp_stage (fp->done, fp->total);
  gtk_label_set_text (GTK_LABEL (fp->header), _(ns_fp_stage_title (stage)));
  gtk_label_set_text (GTK_LABEL (fp->message), *ns_fp_stage_message (stage) ? _(ns_fp_stage_message (stage)) : "");
  gtk_widget_set_visible (fp->message, *ns_fp_stage_message (stage) != '\0');
}

static void
help_show (Fp *fp, const char *text, gboolean shake)
{
  if (!fp->page)
    return;
  gtk_label_set_text (GTK_LABEL (fp->help), text ? text : "");
  if (shake && text) {
    fp->shake_start = g_get_monotonic_time ();
    animate (fp);
  }
}

static void
quiet (Fp *fp, gboolean waiting)
{
  if (!fp->page)
    return;
  gtk_widget_set_visible (fp->spinner, waiting);
  if (fp->state == ENROL_ARMED && !fp->pulse_start)
    fp->pulse_start = g_get_monotonic_time ();
  animate (fp);
  gtk_widget_queue_draw (fp->art);
}

static void
timers_clear (Fp *fp)
{
  g_clear_handle_id (&fp->hint_id, g_source_remove);
  g_clear_handle_id (&fp->timeout_id, g_source_remove);
}

/* "Lift finger, then touch sensor again": a finger kept on the sensor past a step */
static gboolean
hint_fired (gpointer data)
{
  Fp *fp = data;

  fp->hint_id = 0;
  /* android: Settings security_settings_fingerprint_enroll_lift_touch_again */
  help_show (fp, _("Lift finger, then touch sensor again"), FALSE);
  return G_SOURCE_REMOVE;
}

static void enrol_back (Fp *fp, gboolean again);

/* a minute without a touch: the enrolment ends, the device goes ("Fingerprint setup timed out") */
static void
timed_out (Fp *fp)
{
  /* android: Settings security_settings_fingerprint_enroll_error_dialog_title */
  error_dialog (fp, _("Fingerprint setup timed out"),
                /* android: Settings security_settings_fingerprint_enroll_error_timeout_dialog_message */
                _("You can set up your fingerprint later."), FALSE, enrol_back);
}

static gboolean
timeout_fired (gpointer data)
{
  Fp *fp = data;

  fp->timeout_id = 0;
  enrol_stop (fp);
  timed_out (fp);
  return G_SOURCE_REMOVE;
}

static void
timeout_restart (Fp *fp)
{
  g_clear_handle_id (&fp->timeout_id, g_source_remove);
  fp->timeout_id = g_timeout_add_seconds (NS_FP_TIMEOUT_S, timeout_fired, fp);
}

static void
released (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (!reply && !ns_fprint_error_is (error, "ClaimDevice"))
    g_debug ("Fingerprint: Release: %s", error->message);
  fp_unref (fp);
}

/* the shell, while an enrolment runs (from fprintd's yes to EnrollStart until the device goes): a press of the power
 * key, the side sensor, shows Android's toast and leaves the screen on (extension/sidefps.js). Told once each way;
 * the shell forgets it as well when this process leaves the bus, and nothing is told without a shell. */
static void
shell_enrolling (Fp *fp, gboolean on)
{
  GApplication *app = g_application_get_default ();
  GDBusConnection *bus = app ? g_application_get_dbus_connection (app) : NULL;

  if (fp->told_shell == on || !bus)
    return;
  fp->told_shell = on;
  g_dbus_connection_call (bus, "vibeos.Shell", "/vibeos/Shell", "vibeos.Shell", "FingerprintEnrolling",
                          g_variant_new ("(sb)", APP_ID, on), NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, -1, NULL, NULL,
                          NULL);
}

static void
release (Fp *fp)
{
  shell_enrolling (fp, FALSE);
  fp->state = ENROL_IDLE;
  ns_fprint_device_call (fp->dev, "Release", NULL, NULL, released, fp_ref (fp));
}

static void
stopped (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  /* NoActionInProgress: it had ended already. Either way the device goes now */
  release (fp);
  fp_unref (fp);
}

/* the enrolment ends here (fprintd's enroll-failed for it is the normal cancel, not shown) and the device goes */
static void
enrol_stop (Fp *fp)
{
  timers_clear (fp);
  switch (fp->state) {
  case ENROL_ARMED:
    fp->state = ENROL_STOPPING;
    ns_fprint_device_call (fp->dev, "EnrollStop", NULL, NULL, stopped, fp_ref (fp));
    break;
  case ENROL_CLAIMING:
    /* the claim's answer sees it and lets the device go */
    fp->quit = TRUE;
    break;
  default:
    break;
  }
}

static void enrol_start (Fp *fp);

static void
started (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (fp->quit || !fp->page) {
    /* gone meanwhile: stopped, or never started */
    fp->state = reply ? ENROL_ARMED : fp->state;
    if (reply)
      enrol_stop (fp);
    else
      release (fp);
    fp_unref (fp);
    return;
  }
  if (!reply) {
    g_warning ("Fingerprint: EnrollStart: %s", error->message);
    release (fp);
    /* polkit said no (the prompt cancelled): back, nothing to say */
    if (ns_fprint_error_is (error, "PermissionDenied"))
      ns_pop (GTK_WIDGET (fp->page));
    else
      /* android: Settings security_settings_fingerprint_enroll_error_unable_to_process_dialog_title */
      error_dialog (fp, _("Can’t complete fingerprint setup"),
                    /* android: Settings security_settings_fingerprint_enroll_error_generic_dialog_message */
                    _("Something went wrong. You can set up your fingerprint later."), FALSE, enrol_back);
    fp_unref (fp);
    return;
  }
  fp->state = ENROL_ARMED;
  shell_enrolling (fp, TRUE);
  /* the steps: the device's, read once it is claimed (fprintd's duplicate check counted in until it passes) */
  fp->total = ns_fprint_device_get_stages (fp->dev);
  fp->passed = 0;
  fp->armed_at = g_get_monotonic_time ();
  fp->last_at = fp->armed_at;
  quiet (fp, FALSE);
  enrol_texts (fp);
  timeout_restart (fp);
  fp_unref (fp);
}

static void
claimed (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (!reply) {
    fp->state = ENROL_IDLE;
    g_warning ("Fingerprint: Claim: %s", error->message);
    if (!fp->quit && fp->page)
      error_dialog (fp, _("Can’t complete fingerprint setup"),
                    _("Something went wrong. You can set up your fingerprint later."), FALSE, enrol_back);
    fp_unref (fp);
    return;
  }
  if (fp->quit || !fp->page) {
    release (fp);
    fp_unref (fp);
    return;
  }
  ns_fprint_device_call (fp->dev, "EnrollStart", g_variant_new ("(s)", fp->finger), NULL, started, fp);
}

/* fprintd's EnrollStop after a done status (a duplicate): it wants one before the next EnrollStart */
static void
stopped_for_start (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, NULL);

  if (fp->quit || !fp->page)
    release (fp);
  else
    ns_fprint_device_call (fp->dev, "EnrollStart", g_variant_new ("(s)", fp->finger), NULL, started, fp_ref (fp));
  fp_unref (fp);
}

/* the device held, the enrolment of fp->finger started: "Touch the sensor" only once fprintd waits for it */
static void
enrol_start (Fp *fp)
{
  fp->done = 0;
  fp->shown = 0;
  fp->from = 0;
  if (fp->state == ENROL_IDLE) {
    fp->state = ENROL_CLAIMING;
    quiet (fp, TRUE);
    ns_fprint_device_call (fp->dev, "Claim", g_variant_new ("(s)", ""), NULL, claimed, fp_ref (fp));
  } else {
    /* held still (another try after a duplicate): the enrolment again, once fprintd's ended one is stopped */
    fp->state = ENROL_CLAIMING;
    quiet (fp, TRUE);
    ns_fprint_device_call (fp->dev, "EnrollStop", NULL, NULL, stopped_for_start, fp_ref (fp));
  }
  enrol_texts (fp);
}

/* a dialog's answer: Try again on this page, or back where the enrolment came from */
static void
enrol_back (Fp *fp, gboolean again)
{
  if (!fp->page)
    return;
  if (again) {
    help_show (fp, NULL, FALSE);
    enrol_start (fp);
    ring_to (fp);
    return;
  }
  ns_pop (GTK_WIDGET (fp->page));
}

static void
enrolment_done (Fp *fp)
{
  g_autoptr (GVariant) names = names_get (fp);
  g_autofree char *name = NULL;
  char **more;
  guint n = g_strv_length (fp->enrolled);

  /* the list as fprintd has it now, the new one last */
  more = g_new0 (char *, n + 2);
  for (guint i = 0; i < n; i++)
    more[i] = g_strdup (fp->enrolled[i]);
  more[n] = g_strdup (fp->finger);
  g_strfreev (fp->enrolled);
  fp->enrolled = more;
  if (fp->shell) {
    /* android: Framework fingerprint_name_template */
    name = ns_fp_unique_name (names, _("Finger %d"));
    g_settings_set_value (fp->shell, NAMES_KEY, ns_fp_names_set (names, fp->finger, name));
  }
}

static void
on_status (NsFprintDevice *dev, const char *result, gboolean done, gpointer data)
{
  Fp *fp = data;
  const char *help;
  NsFpEvent event;
  gint64 idle_ms;

  /* only this enrolment's: not the cancel's enroll-failed after EnrollStop */
  if (fp->state != ENROL_ARMED || !fp->page)
    return;
  event = ns_fp_enroll_event (result, done, &help);
  g_debug ("Fingerprint: %s%s", result, done ? " (done)" : "");
  idle_ms = (g_get_monotonic_time () - fp->last_at) / 1000;
  fp->last_at = g_get_monotonic_time ();
  if (done)
    timers_clear (fp);
  else
    timeout_restart (fp);
  if (done && ns_fp_is_timeout (result, idle_ms)) {
    /* the sensor's own time-out: said as Android says its sensor's, not as a failure */
    release (fp);
    timed_out (fp);
    return;
  }
  switch (event) {
  case NS_FP_EVENT_PROGRESS:
    if (ns_fp_is_check (fp->passed++, (g_get_monotonic_time () - fp->armed_at) / 1000)) {
      /* fprintd's duplicate check, before any touch: no sample, and one step fewer to take */
      if (fp->total > 1)
        fp->total--;
      g_debug ("Fingerprint: fprintd's check passed, %d samples to take", fp->total);
      break;
    }
    fp->done++;
    /* the first step leaves the power key's page for the ring (Android's enrolment opens with it) */
    fp->ring = TRUE;
    tick ();
    help_show (fp, NULL, FALSE);
    enrol_texts (fp);
    ring_to (fp);
    g_clear_handle_id (&fp->hint_id, g_source_remove);
    fp->hint_id = g_timeout_add (NS_FP_HINT_MS, hint_fired, fp);
    break;
  case NS_FP_EVENT_HELP:
    g_clear_handle_id (&fp->hint_id, g_source_remove);
    help_show (fp, _(help), TRUE);
    break;
  case NS_FP_EVENT_DUPLICATE:
    /* fprintd ended it: this finger is set up already. Said, and the enrolment starts over (the device still held) */
    fp->state = ENROL_CLAIMING;
    help_show (fp, _(help), TRUE);
    enrol_start (fp);
    ring_to (fp);
    break;
  case NS_FP_EVENT_COMPLETED:
    fp->done = fp->total;
    ring_to (fp);
    enrolment_done (fp);
    release (fp);
    /* the finish page in this one's place */
    fp->quit = TRUE;
    finish_page_new (fp);
    break;
  case NS_FP_EVENT_FAILED:
    /* ended: the device goes, and Try again claims it again */
    release (fp);
    /* android: Settings security_settings_fingerprint_enroll_error_unable_to_process_dialog_title */
    error_dialog (fp, _("Can’t complete fingerprint setup"),
                  /* android: Settings security_settings_fingerprint_enroll_error_unable_to_process_message */
                  _("You can try again now or set up your fingerprint later."), TRUE, enrol_back);
    break;
  case NS_FP_EVENT_ERROR:
  default:
    release (fp);
    error_dialog (fp, _("Can’t complete fingerprint setup"),
                  _("Something went wrong. You can set up your fingerprint later."), FALSE, enrol_back);
    break;
  }
}

/* the screen went off (org.gnome.ScreenSaver's ActiveChanged, the shell's): the enrolment ends, as Android's when its
 * screen goes away; a press of the power key instead of a touch does that */
static void
on_saver (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
          GVariant *parameters, gpointer data)
{
  Fp *fp = data;
  gboolean active = FALSE;

  if (g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(b)")))
    g_variant_get (parameters, "(b)", &active);
  if (!active || !fp->page)
    return;
  fp->quit = TRUE;
  enrol_stop (fp);
  ns_pop (GTK_WIDGET (fp->page));
}

/* the enrolment's signals and drawing let go of (its page went, or another takes its place) */
static void
enrol_detach (Fp *fp)
{
  GApplication *app = g_application_get_default ();
  GDBusConnection *bus = app ? g_application_get_dbus_connection (app) : NULL;

  if (fp->status_id)
    g_signal_handler_disconnect (fp->dev, fp->status_id);
  fp->status_id = 0;
  if (bus && fp->saver_sub)
    g_dbus_connection_signal_unsubscribe (bus, fp->saver_sub);
  fp->saver_sub = 0;
  /* the page may have gone first, the art with it (a weak pointer): its tick went with it */
  if (fp->tick_id && fp->art)
    gtk_widget_remove_tick_callback (fp->art, fp->tick_id);
  fp->tick_id = 0;
  g_clear_weak_pointer (&fp->art);
}

/* the enrolment's page went: whatever it held goes. A page that closes late (its slide out) after another took its
 * place leaves that one alone. */
static void
enrol_page_gone (GtkWidget *page, Fp *fp)
{
  if (page != GTK_WIDGET (fp->page))
    return;
  fp->quit = TRUE;
  enrol_stop (fp);
  if (fp->dialog)
    ns_dialog_close (fp->dialog);
  enrol_detach (fp);
}

static void
later_clicked (GtkButton *button, Fp *fp)
{
  if (fp->page)
    ns_pop (GTK_WIDGET (fp->page));
}

/* "find the sensor", then the ring: one page, the enrolment's */
static void
enrol_page_new (Fp *fp)
{
  /* android: Settings security_settings_fingerprint_enroll_enrolling_skip */
  Glif g = glif_new ("", "", FALSE, _("Do it later"), NULL);
  GApplication *app = g_application_get_default ();
  GDBusConnection *bus = app ? g_application_get_dbus_connection (app) : NULL;
  GtkWidget *box;

  enrol_detach (fp);
  g_free (fp->finger);
  fp->finger = g_strdup (ns_fp_next_finger ((const char *const *) fp->enrolled));
  fp->quit = FALSE;
  fp->ring = FALSE;
  fp->done = 0;
  fp->total = -1;
  fp->shown = 0;
  fp->pulse_start = 0;
  g_set_weak_pointer (&fp->page, g.page);
  fp->header = g.header;
  fp->message = g.message;
  /* a new one: no tick of an old one's is running for it */
  fp->tick_id = 0;
  g_set_weak_pointer (&fp->art, gtk_drawing_area_new ());
  gtk_widget_set_vexpand (fp->art, TRUE);
  gtk_widget_set_size_request (fp->art, -1, 260);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (fp->art), art_draw, fp, NULL);
  gtk_box_append (GTK_BOX (g.column), fp->art);
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  fp->spinner = ns_spinner_new ();
  gtk_widget_set_halign (fp->spinner, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), fp->spinner);
  fp->help = gtk_label_new ("");
  gtk_label_set_wrap (GTK_LABEL (fp->help), TRUE);
  gtk_label_set_justify (GTK_LABEL (fp->help), GTK_JUSTIFY_CENTER);
  gtk_label_set_lines (GTK_LABEL (fp->help), 2);
  gtk_widget_add_css_class (fp->help, "ns-glif-help");
  gtk_box_append (GTK_BOX (box), fp->help);
  gtk_box_append (GTK_BOX (g.column), box);
  g_signal_connect (g.secondary, "clicked", G_CALLBACK (later_clicked), fp);
  fp_hold (fp, g.page);
  g_signal_connect (g.page, "destroy", G_CALLBACK (enrol_page_gone), fp);
  fp->status_id = g_signal_connect (fp->dev, "enroll-status", G_CALLBACK (on_status), fp);
  if (bus)
    fp->saver_sub = g_dbus_connection_signal_subscribe (bus, NULL, "org.gnome.ScreenSaver", "ActiveChanged",
                                                        "/org/gnome/ScreenSaver", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                        on_saver, fp, NULL);
  ns_push (g.page);
  if (!fp->finger) {
    /* all ten fingers taken (enrolled elsewhere): nothing to add */
    error_dialog (fp, _("Can’t complete fingerprint setup"),
                  _("Something went wrong. You can set up your fingerprint later."), FALSE, enrol_back);
    return;
  }
  enrol_start (fp);
}


/* --- Fingerprint added ---------------------------------------------------------------------------------------- */

static void
finish_done (GtkButton *button, Fp *fp)
{
  if (fp->origin)
    ns_pop_to (fp->origin);
}

static void
finish_another (GtkButton *button, Fp *fp)
{
  NsPage *finish = ns_page_of (GTK_WIDGET (button));

  fp_ref (fp);
  ns_pop (GTK_WIDGET (finish));
  enrol_page_new (fp);
  fp_unref (fp);
}

static void
finish_page_new (Fp *fp)
{
  gboolean more = !fp_full (fp);
  /* the page's title; the list's summary for one is the same English (ngettext) */
  /* android: Settings security_settings_fingerprint_enroll_finish_title */
  Glif g = glif_new (C_("fingerprint finish", "Fingerprint added"),
                     more
                     /* android: Settings security_settings_fingerprint_enroll_finish_v2_add_fingerprint_message */
                     ? _("Now you can use your fingerprint to unlock your phone or verify it’s you, like when you "
                         "sign in to apps or approve a purchase.\n\nAdd another fingerprint so it’s easier to unlock "
                         "when you hold your phone in different ways.")
                     /* android: Settings security_settings_fingerprint_enroll_finish_v2_message */
                     : _("Now you can use your fingerprint to unlock your phone or verify it’s you, like when you "
                         "sign in to apps or approve a purchase"),
                     FALSE,
                     /* android: Settings fingerprint_enroll_button_add */
                     more ? _("Add another") : NULL,
                     /* android: Settings security_settings_fingerprint_enroll_done */
                     _("Done"));
  NsPage *enrol = fp->page;

  fp_hold (fp, g.page);
  if (g.secondary)
    g_signal_connect (g.secondary, "clicked", G_CALLBACK (finish_another), fp);
  g_signal_connect (g.primary, "clicked", G_CALLBACK (finish_done), fp);
  /* in the enrolment's place: its page closes first */
  if (enrol)
    ns_pop (GTK_WIDGET (enrol));
  ns_push (g.page);
}


/* --- Set up your fingerprint ---------------------------------------------------------------------------------- */

/* the device's name, as About has it (Android: DeviceHelper.getDeviceName, the device name of About phone) */
static char *
device_name (void)
{
  g_autofree char *info = NULL;

  if (g_file_get_contents ("/etc/machine-info", &info, NULL, NULL)) {
    g_auto (GStrv) lines = g_strsplit (info, "\n", -1);

    for (guint i = 0; lines[i]; i++)
      if (g_str_has_prefix (lines[i], "PRETTY_HOSTNAME=")) {
        g_autofree char *value = g_shell_unquote (lines[i] + strlen ("PRETTY_HOSTNAME="), NULL);

        if (value && *value)
          return g_steal_pointer (&value);
      }
  }
  return g_strdup (g_get_host_name ());
}

static void
intro_item (GtkWidget *column, const char *icon, const char *text)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *image = icon ? gtk_image_new_from_icon_name (icon) : glyph_new (24);
  GtkWidget *label = gtk_label_new (text);

  if (icon)
    gtk_image_set_pixel_size (GTK_IMAGE (image), 24);
  gtk_widget_set_valign (image, GTK_ALIGN_START);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_add_css_class (label, "ns-glif-item");
  gtk_box_append (GTK_BOX (row), image);
  gtk_box_append (GTK_BOX (row), label);
  gtk_box_append (GTK_BOX (column), row);
}

static void
intro_no (GtkButton *button, Fp *fp)
{
  ns_pop (GTK_WIDGET (button));
}

static void
intro_agree (GtkButton *button, Fp *fp)
{
  if (fp_full (fp)) {
    ns_pop (GTK_WIDGET (button));
    return;
  }
  enrol_page_new (fp);
}

static void
intro_page_new (Fp *fp)
{
  g_autofree char *device = device_name ();
  /* android: Settings security_settings_fingerprint_enroll_introduction_v3_message */
  g_autofree char *message = g_strdup_printf (_("Use your fingerprint to unlock your %s or verify it’s you, like "
                                                "when you sign in to apps or approve a purchase"), device);
  gboolean full = fp_full (fp);
  /* android: Settings security_settings_fingerprint_enroll_introduction_title */
  Glif g = glif_new (_("Set up your fingerprint"), message, TRUE,
                     /* android: Settings security_settings_fingerprint_enroll_introduction_no_thanks */
                     full ? NULL : _("No thanks"),
                     /* android: Settings security_settings_fingerprint_enroll_introduction_agree */
                     full ? _("Done") : _("I agree"));

  if (full)
    /* android: Settings fingerprint_intro_error_max */
    glif_text (g.column, _("You’ve added the maximum number of fingerprints"), "ns-glif-error");
  /* android: Settings security_settings_fingerprint_v2_enroll_introduction_footer_title_2 */
  glif_text (g.column, _("How it works"), "ns-glif-section");
  /* android: Settings security_settings_fingerprint_v2_enroll_introduction_footer_message_2 */
  intro_item (g.column, NULL, _("Fingerprint Unlock creates a unique model of your fingerprint to verify it’s you. "
                                "To create this fingerprint model during setup, you will take images of your "
                                "fingerprint from different positions."));
  intro_item (g.column, "system-lock-screen-symbolic",
              /* Android's says "Pixel Imprint" here: VibeOS's own words for where the model is */
              _("Images used to create your fingerprint model are never stored. The fingerprint model is stored on "
                "your phone and never leaves the phone."));
  /* android: Settings security_settings_fingerprint_enroll_introduction_footer_title_1 */
  glif_text (g.column, _("You’re in control"), "ns-glif-section");
  /* android: Settings security_settings_fingerprint_v2_enroll_introduction_footer_message_4 */
  intro_item (g.column, "user-trash-symbolic", _("You can delete your fingerprint images and model, or turn off "
                                                 "Fingerprint Unlock at any time in Settings. Fingerprint images and "
                                                 "models are stored on the phone until you delete them."));
  /* android: Settings security_settings_fingerprint_enroll_introduction_footer_title_2 */
  glif_text (g.column, _("Keep in mind"), "ns-glif-section");
  intro_item (g.column, "dialog-information-symbolic",
              /* android: Settings security_settings_fingerprint_v2_enroll_introduction_footer_message_5 */
              _("Your phone can be unlocked when you don’t intend to, like if someone holds it up to your finger."));
  intro_item (g.column, "dialog-information-symbolic",
              /* android: Settings security_settings_fingerprint_v2_enroll_introduction_footer_message_1 */
              _("Using your fingerprint to unlock your phone may be less secure than a strong pattern or PIN"));
  fp_hold (fp, g.page);
  if (g.secondary)
    g_signal_connect (g.secondary, "clicked", G_CALLBACK (intro_no), fp);
  g_signal_connect (g.primary, "clicked", G_CALLBACK (intro_agree), fp);
  ns_push (g.page);
}


/* --- the list (FingerprintSettings) --------------------------------------------------------------------------- */

typedef struct {
  Fp   *fp;
  char *finger;
} Item;

static void
item_free (Item *it)
{
  fp_unref (it->fp);
  g_free (it->finger);
  g_free (it);
}

static Item *
item_new (Fp *fp, const char *finger)
{
  Item *it = g_new0 (Item, 1);

  it->fp = fp_ref (fp);
  it->finger = g_strdup (finger);
  return it;
}

static void manage_fill (NsPage *page);

static void
renamed (const char *text, gpointer data)
{
  Item *it = data;
  Fp *fp = it->fp;
  g_autofree char *name = text ? g_strstrip (g_strdup (text)) : NULL;

  if (name && *name && fp->shell) {
    g_autoptr (GVariant) names = names_get (fp);

    g_settings_set_value (fp->shell, NAMES_KEY, ns_fp_names_set (names, it->finger, name));
  }
  if (fp->origin)
    manage_fill (fp->origin);
  item_free (it);
}

static void
rename_tapped (GtkWidget *row, gpointer data)
{
  Item *it = data;
  g_autofree char *name = name_of (it->fp, it->finger);

  /* android: Settings security_settings_fingerprint_enroll_dialog_name_label, security_settings_fingerprint_enroll_dialog_ok */
  ns_ask (row, _("Name"), NULL, name, FALSE, _("OK"), renamed, item_new (it->fp, it->finger));
}

static void
delete_released (GObject *source, GAsyncResult *res, gpointer data)
{
  Item *it = data;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, NULL);

  if (it->fp->origin) {
    ns_page_set_busy (it->fp->origin, FALSE);
    manage_fill (it->fp->origin);
  }
  item_free (it);
}

static void
deleted (GObject *source, GAsyncResult *res, gpointer data)
{
  Item *it = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (!reply)
    g_warning ("Fingerprint: DeleteEnrolledFinger %s: %s", it->finger, error->message);
  ns_fprint_device_call (it->fp->dev, "Release", NULL, NULL, delete_released, it);
}

static void
delete_claimed (GObject *source, GAsyncResult *res, gpointer data)
{
  Item *it = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (!reply) {
    g_warning ("Fingerprint: Claim: %s", error->message);
    if (it->fp->origin)
      ns_page_set_busy (it->fp->origin, FALSE);
    item_free (it);
    return;
  }
  ns_fprint_device_call (it->fp->dev, "DeleteEnrolledFinger", g_variant_new ("(s)", it->finger), NULL, deleted, it);
}

static void
delete_answered (gboolean yes, gpointer data)
{
  Item *it = data;

  if (!yes) {
    item_free (it);
    return;
  }
  if (it->fp->origin)
    ns_page_set_busy (it->fp->origin, TRUE);
  ns_fprint_device_call (it->fp->dev, "Claim", g_variant_new ("(s)", ""), NULL, delete_claimed, it);
}

static void
delete_tapped (GtkButton *button, Item *it)
{
  Fp *fp = it->fp;
  g_autofree char *name = name_of (fp, it->finger);
  /* android: Settings fingerprint_delete_title */
  g_autofree char *title = g_strdup_printf (_("Delete '%s'"), name);
  /* android: Settings fingerprint_v2_delete_message */
  g_autofree char *message = g_strdup_printf (_("This deletes the fingerprint images and model associated with '%s' "
                                                "that are stored on your phone"), name);

  if (g_strv_length (fp->enrolled) == 1) {
    g_autofree char *more = message;

    /* android: Settings fingerprint_last_delete_message */
    message = g_strconcat (more, "\n\n", _("You won't be able to use your fingerprint to unlock your phone or "
                                            "verify it's you in apps."), NULL);
  }
  /* android: Settings security_settings_fingerprint_enroll_dialog_delete */
  ns_confirm (GTK_WIDGET (button), title, message, _("Delete"), TRUE, delete_answered, item_new (fp, it->finger));
}

static void
add_tapped (GtkWidget *row, gpointer data)
{
  Fp *fp = data;

  if (!fp_full (fp))
    enrol_page_new (fp);
}

static void
listed (GObject *source, GAsyncResult *res, gpointer data)
{
  NsPage *page = data;
  Fp *fp = g_object_get_data (G_OBJECT (page), "ns-fingerprint");
  GtkWidget *group = g_object_get_data (G_OBJECT (page), "ns-fingerprint-list");
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);
  g_auto (GStrv) order = NULL;
  g_autoptr (GVariant) names = NULL;
  GtkWidget *add;
  g_autofree char *max = NULL;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || !fp || !group) {
    g_object_unref (page);
    return;
  }
  g_strfreev (fp->enrolled);
  fp->enrolled = ns_fprint_fingers (reply, error);
  names_sync (fp);
  ns_group_clear (group);
  names = names_get (fp);
  order = ns_fp_sorted (names, (const char *const *) fp->enrolled);
  for (guint i = 0; order[i]; i++) {
    g_autofree char *name = name_of (fp, order[i]);
    GtkWidget *row = ns_row (group, NULL, name, NULL);
    GtkWidget *bin = vibeos_icon_button_new ("user-trash-symbolic");
    Item *it = item_new (fp, order[i]);

    gtk_widget_set_tooltip_text (bin, _("Delete"));
    g_signal_connect_data (bin, "clicked", G_CALLBACK (delete_tapped), it, (GClosureNotify) (void (*) (void)) item_free,
                           0);
    ns_row_suffix (row, bin);
    ns_row_on_activate (row, rename_tapped, it);
  }
  /* android: Settings fingerprint_add_title */
  add = ns_row (group, "list-add-symbolic", _("Add fingerprint"), NULL);
  if (fp_full (fp)) {
    /* android: Settings fingerprint_add_max */
    max = g_strdup_printf (_("You can add up to %d fingerprints"), NS_FP_MAX);
    ns_row_set_subtitle (add, max);
    gtk_widget_set_sensitive (add, FALSE);
  }
  ns_row_on_activate (add, add_tapped, fp);
  g_object_unref (page);
}

static void
manage_fill (NsPage *page)
{
  Fp *fp = g_object_get_data (G_OBJECT (page), "ns-fingerprint");

  if (fp)
    ns_fprint_device_call (fp->dev, "ListEnrolledFingers", g_variant_new ("(s)", ""), fp->cancel, listed,
                           g_object_ref (page));
}

static void
manage_page_new (Fp *fp)
{
  GtkWidget *c, *group;
  g_autofree char *device = device_name ();
  g_autofree char *footer = NULL;
  /* android: Settings security_settings_fingerprint_preference_title */
  NsPage *page = ns_page_new (_("Fingerprint"), &c);

  group = ns_group (c, NULL);
  g_object_set_data (G_OBJECT (page), "ns-fingerprint-list", group);
  footer = g_strdup_printf (_("Use your fingerprint to unlock your %s or verify it’s you, like when you sign in to "
                              "apps or approve a purchase"), device);
  ns_footnote (c, footer);
  fp_hold (fp, page);
  /* the list's page is where the flow from "Add fingerprint" comes back to */
  g_set_weak_pointer (&fp->origin, page);
  ns_page_on_back (page, manage_fill);
  ns_push (page);
  manage_fill (page);
}


/* --- the way in: the PIN or pattern first ---------------------------------------------------------------------- */

/* fingerprints there are: the list, or none yet: the introduction */
static void
flow_listed (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || !fp->origin) {
    fp_unref (fp);
    return;
  }
  g_strfreev (fp->enrolled);
  fp->enrolled = ns_fprint_fingers (reply, error);
  names_sync (fp);
  if (g_strv_length (fp->enrolled) > 0)
    manage_page_new (fp);
  else
    intro_page_new (fp);
  fp_unref (fp);
}

static void
authorized (GObject *source, GAsyncResult *res, gpointer data)
{
  Fp *fp = data;
  g_autoptr (GError) error = NULL;
  gboolean ok = ns_fp_authorize_finish (res, &error);

  if (fp->secret) {
    explicit_bzero (fp->secret, strlen (fp->secret));
    g_clear_pointer (&fp->secret, g_free);
  }
  if (!ok || !fp->origin) {
    /* the prompt cancelled, or polkit said no: nothing happens */
    if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      g_warning ("Fingerprint: not authorized: %s", error->message);
    fp_unref (fp);
    return;
  }
  ns_fprint_device_call (fp->dev, "ListEnrolledFingers", g_variant_new ("(s)", ""), fp->cancel, flow_listed, fp);
}

/* the PIN or pattern confirmed (the shell's prompt), or the one just set given to polkit */
static void
flow_authorize (Fp *fp)
{
  ns_fp_authorize (fp->secret, fp->cancel, authorized, fp_ref (fp));
}


/* "Choose a screen lock": a PIN or pattern first (Swipe has none) */

static void
chosen_secret (const char *secret, gpointer data)
{
  Fp *fp = data;

  /* the new one, while the pattern page is still up: kept until the flow goes on, when this page is on top again */
  if (secret)
    fp->secret = g_strdup (secret);
}

/* the screen lock is set: this page is done (the flow comes back to Lock screen from here on), and the flow goes
 * on with the new secret. From an idle: not from inside the pattern page's closing. */
static gboolean
choose_continue (gpointer data)
{
  Fp *fp = data;
  NsPage *top = ns_top_page ();

  if (top && g_object_get_data (G_OBJECT (top), "ns-fingerprint-choose"))
    ns_pop (GTK_WIDGET (top));
  flow_authorize (fp);
  fp_unref (fp);
  return G_SOURCE_REMOVE;
}

static void
choose_back (NsPage *page)
{
  Fp *fp = g_object_get_data (G_OBJECT (page), "ns-fingerprint");

  if (fp && fp->secret)
    g_idle_add (choose_continue, fp_ref (fp));
}

static void
choose_tapped (GtkWidget *row, gpointer data)
{
  Fp *fp = data;
  gboolean pin = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "ns-pin"));

  ns_pattern_dialog_present_secret (row, pin, chosen_secret, fp);
}

static void
choose_page_new (Fp *fp)
{
  GtkWidget *c, *group, *row;
  /* android: Settings lock_settings_picker_new_lock_title */
  NsPage *page = ns_page_new (_("Choose a screen lock"), &c);

  /* android: Settings fingerprint_unlock_title */
  ns_note (c, _("You can unlock your phone using your fingerprint. For security, this option requires a backup screen "
                "lock."));
  group = ns_group (c, NULL);
  /* android: Settings fingerprint_unlock_set_unlock_pattern */
  row = ns_row (group, NULL, _("Pattern • Fingerprint"), NULL);
  ns_row_on_activate (row, choose_tapped, fp);
  /* android: Settings fingerprint_unlock_set_unlock_pin */
  row = ns_row (group, NULL, _("PIN • Fingerprint"), NULL);
  g_object_set_data (G_OBJECT (row), "ns-pin", GINT_TO_POINTER (TRUE));
  ns_row_on_activate (row, choose_tapped, fp);
  fp_hold (fp, page);
  g_object_set_data (G_OBJECT (page), "ns-fingerprint-choose", GINT_TO_POINTER (TRUE));
  ns_page_on_back (page, choose_back);
  ns_push (page);
}


/* --- the row on the Lock screen page --------------------------------------------------------------------------- */

typedef struct {
  GtkWidget      *row;
  NsPage         *page;
  GCancellable   *cancel;
  NsFprintDevice *dev;
} Row;

static void
row_free (Row *r)
{
  g_cancellable_cancel (r->cancel);
  g_clear_object (&r->cancel);
  g_clear_object (&r->dev);
  g_free (r);
}

/* the screen lock asks for a secret: a PIN or a pattern (not Swipe), as Lock screen's own reading */
static gboolean
lock_secure (void)
{
  int swipe = ns_screen_lock_swipe ();
  g_autoptr (GSettings) shell = ns_settings ("vibeos.Shell");
  g_autofree char *type = shell && ns_has_key (shell, "lock-type") ? g_settings_get_string (shell, "lock-type")
                                                                   : NULL;

  return !(swipe > 0 || (swipe < 0 && !g_strcmp0 (type, "swipe")));
}

static void
row_tapped (GtkWidget *widget, gpointer data)
{
  Row *r = data;
  Fp *fp;

  if (!r->dev)
    return;
  fp = fp_new (r->dev, r->page);
  if (lock_secure ())
    flow_authorize (fp);
  else
    choose_page_new (fp);
  fp_unref (fp);
}

static void
row_listed (GObject *source, GAsyncResult *res, gpointer data)
{
  Row *r = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = NULL;
  g_auto (GStrv) fingers = NULL;
  guint n;

  reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  fingers = ns_fprint_fingers (reply, error);
  n = g_strv_length (fingers);
  if (n == 0) {
    /* android: Settings security_settings_fingerprint_preference_summary_none */
    ns_row_set_subtitle (r->row, _("Setup needed"));
  } else {
    /* android: Settings security_settings_fingerprint_preference_summary */
    g_autofree char *summary = g_strdup_printf (g_dngettext (NULL, "Fingerprint added", "%d fingerprints added", n),
                                                n);
    ns_row_set_subtitle (r->row, summary);
  }
  gtk_widget_set_visible (r->row, TRUE);
}

static void
row_refresh (Row *r)
{
  if (r->dev)
    ns_fprint_device_call (r->dev, "ListEnrolledFingers", g_variant_new ("(s)", ""), r->cancel, row_listed, r);
}

static void
row_found (GObject *source, GAsyncResult *res, gpointer data)
{
  Row *r = data;
  g_autoptr (GError) error = NULL;
  NsFprintDevice *dev = ns_fprint_find_finish (res, &error);

  if (!dev) {
    if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      g_debug ("Fingerprint: no device: %s", error->message);
    return;
  }
  r->dev = dev;
  row_refresh (r);
}

static void
page_back (NsPage *page)
{
  Row *r = g_object_get_data (G_OBJECT (page), "ns-fingerprint-row");

  if (r)
    row_refresh (r);
}

GtkWidget *
ns_fingerprint_row (GtkWidget *group, NsPage *page)
{
  Row *r = g_new0 (Row, 1);

  /* android: Settings security_settings_fingerprint_preference_title */
  r->row = ns_row (group, NULL, _("Fingerprint"), NULL);
  r->page = page;
  r->cancel = g_cancellable_new ();
  /* shown once fprintd names a device: a phone without a sensor has no row */
  gtk_widget_set_visible (r->row, FALSE);
  ns_row_on_activate (r->row, row_tapped, r);
  g_object_set_data_full (G_OBJECT (page), "ns-fingerprint-row", r, (GDestroyNotify) row_free);
  ns_page_on_back (page, page_back);
  ns_fprint_find (r->cancel, row_found, r);
  return r->row;
}


/* --- Swipe from a PIN or pattern: the fingerprints go with it (ns-shell.c) ------------------------------------ */

static void
any_listed (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);
  g_auto (GStrv) fingers = ns_fprint_fingers (reply, error);

  g_task_return_boolean (task, fingers && fingers[0]);
}

static void
any_found (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (NsFprintDevice) dev = ns_fprint_find_finish (res, NULL);

  if (!dev) {
    g_task_return_boolean (task, FALSE);
    return;
  }
  ns_fprint_device_call (dev, "ListEnrolledFingers", g_variant_new ("(s)", ""), g_task_get_cancellable (task),
                         any_listed, g_steal_pointer (&task));
}

void
ns_fingerprint_any (GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
  ns_fprint_find (cancellable, any_found, g_task_new (NULL, cancellable, callback, user_data));
}

gboolean
ns_fingerprint_any_finish (GAsyncResult *result)
{
  return g_task_propagate_boolean (G_TASK (result), NULL);
}

typedef struct {
  NsFprintDevice *dev;
  char           *secret;
  GError         *error;        /* DeleteEnrolledFingers2's, told once the device is let go */
} DeleteAll;

static void
delete_all_free (DeleteAll *d)
{
  g_clear_object (&d->dev);
  if (d->secret) {
    explicit_bzero (d->secret, strlen (d->secret));
    g_free (d->secret);
  }
  g_clear_error (&d->error);
  g_free (d);
}

static void
all_released (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  DeleteAll *d = g_task_get_task_data (task);
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, NULL);

  if (d->error)
    g_task_return_error (task, g_steal_pointer (&d->error));
  else
    g_task_return_boolean (task, TRUE);
}

static void
all_deleted (GObject *source, GAsyncResult *res, gpointer data)
{
  GTask *task = data;
  DeleteAll *d = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  /* none left to delete is what was wanted */
  if (!reply && !ns_fprint_error_is (error, "NoEnrolledPrints"))
    d->error = g_steal_pointer (&error);
  ns_fprint_device_call (d->dev, "Release", NULL, NULL, all_released, task);
}

static void
all_claimed (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  DeleteAll *d = g_task_get_task_data (task);
  GError *error = NULL;
  g_autoptr (GVariant) reply = ns_fprint_device_call_finish (NS_FPRINT_DEVICE (source), res, &error);

  if (!reply) {
    g_task_return_error (task, error);
    return;
  }
  ns_fprint_device_call (d->dev, "DeleteEnrolledFingers2", NULL, NULL, all_deleted, g_steal_pointer (&task));
}

static void
all_authorized (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  DeleteAll *d = g_task_get_task_data (task);
  GError *error = NULL;
  gboolean ok = ns_fp_authorize_finish (res, &error);

  if (d->secret) {
    explicit_bzero (d->secret, strlen (d->secret));
    g_clear_pointer (&d->secret, g_free);
  }
  if (!ok) {
    g_task_return_error (task, error ? error : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                                                                    "not authorized"));
    return;
  }
  ns_fprint_device_call (d->dev, "Claim", g_variant_new ("(s)", ""), NULL, all_claimed, g_steal_pointer (&task));
}

static void
all_found (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  DeleteAll *d = g_task_get_task_data (task);
  GError *error = NULL;

  d->dev = ns_fprint_find_finish (res, &error);
  if (!d->dev) {
    /* no sensor, no fingerprints */
    if (error)
      g_task_return_error (task, error);
    else
      g_task_return_boolean (task, TRUE);
    return;
  }
  ns_fp_authorize (d->secret, g_task_get_cancellable (task), all_authorized, g_steal_pointer (&task));
}

void
ns_fingerprint_delete_all (const char *secret, GCancellable *cancellable, GAsyncReadyCallback callback,
                           gpointer user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);
  DeleteAll *d = g_new0 (DeleteAll, 1);

  d->secret = g_strdup (secret);
  g_task_set_task_data (task, d, (GDestroyNotify) delete_all_free);
  ns_fprint_find (cancellable, all_found, task);
}

gboolean
ns_fingerprint_delete_all_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}
