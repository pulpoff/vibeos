/* The codes' dialogs (ussd-dialog.h). */
#include "ussd-dialog.h"
#include "calls-client.h"
#include "dialer-window.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define RESPONSE_REPLACED 100   /* a dialog closed as the next one takes its place */

typedef struct {
  GtkWidget *window;            /* weak: where the dialogs go */
  VibeosDialog *dialog;         /* weak: the one up */
  gboolean connected;           /* to the client's ussd-message and ussd-failed */
} Ui;

static Ui ui;

/* ---- the spinner: Material 3's indeterminate circular progress indicator (as Settings' ns-ui.c draws it, at a
 * dialog's size): an arc in the primary colour turns steadily, its head running ahead (10° to 270°) in the first half
 * of each cycle and its tail catching up in the second. It draws only while mapped. */

#define SPINNER_SIZE     40
#define SPINNER_STROKE   4
#define SPINNER_TURN_MS  1568.0
#define SPINNER_CYCLE_MS 1333.0
#define SPINNER_MIN_DEG  10.0
#define SPINNER_MAX_DEG  270.0

struct _UssdSpinner {
  GtkWidget parent;
  guint tick;
  gint64 start;
};

G_DECLARE_FINAL_TYPE (UssdSpinner, ussd_spinner, USSD, SPINNER, GtkWidget)
G_DEFINE_FINAL_TYPE (UssdSpinner, ussd_spinner, GTK_TYPE_WIDGET)

static gboolean
spinner_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer unused)
{
  gtk_widget_queue_draw (widget);
  return G_SOURCE_CONTINUE;
}

static void
ussd_spinner_map (GtkWidget *widget)
{
  UssdSpinner *self = USSD_SPINNER (widget);

  GTK_WIDGET_CLASS (ussd_spinner_parent_class)->map (widget);
  self->tick = gtk_widget_add_tick_callback (widget, spinner_tick, NULL, NULL);
}

static void
ussd_spinner_unmap (GtkWidget *widget)
{
  UssdSpinner *self = USSD_SPINNER (widget);

  if (self->tick)
    gtk_widget_remove_tick_callback (widget, self->tick);
  self->tick = 0;
  GTK_WIDGET_CLASS (ussd_spinner_parent_class)->unmap (widget);
}

static void
ussd_spinner_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = SPINNER_SIZE;
}

static double
ease (double x)
{
  return x * x * (3 - 2 * x);
}

static void
ussd_spinner_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  UssdSpinner *self = USSD_SPINNER (widget);
  GdkFrameClock *clock = gtk_widget_get_frame_clock (widget);
  gint64 now = clock ? gdk_frame_clock_get_frame_time (clock) : g_get_monotonic_time ();
  double ms, cycles, p, run = SPINNER_MAX_DEG - SPINNER_MIN_DEG, base, tail, head, w, h, r, a0, a1;
  g_autoptr(GskPathBuilder) builder = gsk_path_builder_new ();
  g_autoptr(GskPath) path = NULL;
  GskStroke *stroke;
  GdkRGBA ink = vibeos_color (VIBEOS_PRIMARY);

  if (!self->start)
    self->start = now;
  ms = (now - self->start) / 1000.0;
  cycles = floor (ms / SPINNER_CYCLE_MS);
  p = fmod (ms, SPINNER_CYCLE_MS) / SPINNER_CYCLE_MS;
  /* each cycle leaves the tail `run` further on */
  base = fmod (cycles * run + ms / SPINNER_TURN_MS * 360.0, 360.0);
  tail = base;
  head = base + SPINNER_MAX_DEG;
  if (p < 0.5)
    head = base + SPINNER_MIN_DEG + run * ease (p * 2);
  else
    tail = base + run * ease ((p - 0.5) * 2);
  w = gtk_widget_get_width (widget);
  h = gtk_widget_get_height (widget);
  r = (MIN (w, h) - SPINNER_STROKE) / 2.0;
  a0 = tail * G_PI / 180.0;     /* 0 at the top, clockwise */
  a1 = head * G_PI / 180.0;
  gsk_path_builder_move_to (builder, w / 2 + r * sin (a0), h / 2 - r * cos (a0));
  gsk_path_builder_svg_arc_to (builder, r, r, 0, head - tail > 180, TRUE, w / 2 + r * sin (a1), h / 2 - r * cos (a1));
  path = gsk_path_builder_to_path (builder);
  stroke = gsk_stroke_new (SPINNER_STROKE);
  gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
  gtk_snapshot_append_stroke (snapshot, path, stroke, &ink);
  gsk_stroke_free (stroke);
}

static void
ussd_spinner_class_init (UssdSpinnerClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->map = ussd_spinner_map;
  widget_class->unmap = ussd_spinner_unmap;
  widget_class->measure = ussd_spinner_measure;
  widget_class->snapshot = ussd_spinner_snapshot;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_PROGRESS_BAR);
}

static void
ussd_spinner_init (UssdSpinner *self)
{
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_CENTER);
}

/* ---- one dialog at a time */

static void
present (VibeosDialog *dialog, GtkWidget *parent)
{
  GtkWidget *window = parent ? GTK_WIDGET (gtk_widget_get_root (parent)) : ui.window;

  if (ui.dialog)
    vibeos_dialog_respond (ui.dialog, RESPONSE_REPLACED);
  if (!window)
    {
      g_object_ref_sink (dialog);
      g_object_unref (dialog);
      return;
    }
  g_set_weak_pointer (&ui.window, window);
  g_set_weak_pointer (&ui.dialog, dialog);
  vibeos_dialog_present (dialog, window);
}

static gboolean
make_selectable (gpointer data)
{
  GtkWidget *label = data;
  GtkWidget *scroll = gtk_widget_get_ancestor (label, GTK_TYPE_SCROLLED_WINDOW);

  gtk_widget_set_focusable (label, TRUE);
  if (scroll)
    gtk_widget_set_can_focus (scroll, TRUE);
  g_object_unref (label);
  return G_SOURCE_REMOVE;
}

/* the network's text: selectable, and scrolling when it is long. It can take the focus only once the dialog is up: a
 * selectable label given the dialog's first focus would select all of itself, and the reply's field is to have it.
 * Until then its scrolled window is out of the focus chain altogether: GTK's says it took the focus even when neither
 * it nor its child could, which ended the dialog's search for a first focus (no keyboard for the answer, and Escape
 * went to the page under the scrim) */
static GtkWidget *
text_view (const char *text)
{
  GtkWidget *label = gtk_label_new (text);
  GtkWidget *scroll = gtk_scrolled_window_new ();

  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_yalign (GTK_LABEL (label), 0);
  gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  gtk_widget_set_focusable (label, FALSE);
  g_timeout_add (400, make_selectable, g_object_ref (label));
  gtk_widget_add_css_class (label, "ussd-text");
  gtk_widget_set_focusable (scroll, FALSE);
  gtk_widget_set_can_focus (scroll, FALSE);
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 360);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), label);
  return scroll;
}

/* ---- the dialogs */

static void
show_error (const char *message)
{
  VibeosDialog *dialog = vibeos_dialog_new (NULL);

  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  present (dialog, NULL);
}

static void
on_asked (const GError *error, gpointer data)
{
  if (error)
    show_error (error->message);
}

static void
on_progress_response (VibeosDialog *dialog, int response, gpointer data)
{
  if (response == VIBEOS_RESPONSE_CANCEL)
    calls_client_ussd_cancel (calls_client_get ());
}

/* "Running USSD code…", until the network answers or Cancel */
static void
show_progress (GtkWidget *parent)
{
  VibeosDialog *dialog = vibeos_dialog_new (NULL);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *spinner = g_object_new (ussd_spinner_get_type (), NULL);
  GtkWidget *label = gtk_label_new (_("Running USSD code…"));

  gtk_accessible_update_property (GTK_ACCESSIBLE (spinner), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Running USSD code…"),
                                  -1);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_add_css_class (label, "ussd-progress-text");
  gtk_widget_add_css_class (row, "ussd-progress");
  gtk_box_append (GTK_BOX (row), spinner);
  gtk_box_append (GTK_BOX (row), label);
  vibeos_dialog_set_content (dialog, row);
  /* only Cancel ends it: a stray tap would leave the answer to come with nothing to show it */
  vibeos_dialog_set_dismissable (dialog, FALSE);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  g_signal_connect (dialog, "response", G_CALLBACK (on_progress_response), NULL);
  present (dialog, parent);
}

static void
on_copy (GtkWidget *button, VibeosDialog *dialog)
{
  GtkWidget *window = ui.window;

  gdk_clipboard_set_text (gtk_widget_get_clipboard (button), g_object_get_data (G_OBJECT (button), "ussd-text"));
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
  if (window)
    dialer_window_show_message (window, _("Text copied"));
}

/* the network's text, with nothing to answer */
static void
show_message (const char *text)
{
  VibeosDialog *dialog = vibeos_dialog_new (NULL);
  GtkWidget *copy;

  vibeos_dialog_set_content (dialog, text_view (text));
  copy = vibeos_dialog_add_neutral_button (dialog, _("Copy"));
  g_object_set_data_full (G_OBJECT (copy), "ussd-text", g_strdup (text), g_free);
  g_signal_connect (copy, "clicked", G_CALLBACK (on_copy), dialog);
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  present (dialog, NULL);
}

static void
on_reply_changed (GtkEditable *entry, GtkWidget *send)
{
  gtk_widget_set_sensitive (send, *gtk_editable_get_text (entry) != '\0');
}

static void
on_reply_activate (GtkEntry *entry, VibeosDialog *dialog)
{
  if (*gtk_editable_get_text (GTK_EDITABLE (entry)))
    vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
on_request_response (VibeosDialog *dialog, int response, GtkWidget *entry)
{
  g_autofree char *text = g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry)));

  if (response == VIBEOS_RESPONSE_OK)
    {
      g_strstrip (text);
      show_progress (NULL);
      calls_client_ussd_respond (calls_client_get (), text, on_asked, NULL);
    }
  else if (response == VIBEOS_RESPONSE_CANCEL)
    calls_client_ussd_cancel (calls_client_get ());
}

/* the network's question (a menu): its text, the answer's field, Cancel and Send */
static void
show_request (const char *text)
{
  VibeosDialog *dialog = vibeos_dialog_new (NULL);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *entry = gtk_entry_new ();
  GtkWidget *send;

  gtk_box_append (GTK_BOX (box), text_view (text));
  gtk_entry_set_input_purpose (GTK_ENTRY (entry), GTK_INPUT_PURPOSE_PHONE);
  gtk_entry_set_max_length (GTK_ENTRY (entry), 160);
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Reply"), -1);
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_widget_add_css_class (entry, "ussd-reply");
  gtk_box_append (GTK_BOX (box), entry);
  vibeos_dialog_set_content (dialog, box);
  /* a stray tap must not end the network's session: Cancel does */
  vibeos_dialog_set_dismissable (dialog, FALSE);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  send = vibeos_dialog_add_button (dialog, _("Send"), VIBEOS_RESPONSE_OK);
  gtk_widget_set_sensitive (send, FALSE);
  g_signal_connect (entry, "changed", G_CALLBACK (on_reply_changed), send);
  g_signal_connect (entry, "activate", G_CALLBACK (on_reply_activate), dialog);
  g_signal_connect (dialog, "response", G_CALLBACK (on_request_response), entry);
  present (dialog, NULL);
}

/* ---- the service's words */

static void
on_ussd_message (CallsClient *client, const char *text, gboolean needs_reply, gpointer data)
{
  if (!ui.window)
    return;
  if (needs_reply)
    show_request (text);
  else
    show_message (text);
}

static void
on_ussd_failed (CallsClient *client, const char *message, gpointer data)
{
  if (ui.window)
    show_error (message);
}

static void
connect_client (GtkWidget *parent)
{
  if (parent)
    g_set_weak_pointer (&ui.window, GTK_WIDGET (gtk_widget_get_root (parent)));
  if (ui.connected)
    return;
  ui.connected = TRUE;
  g_signal_connect (calls_client_get (), "ussd-message", G_CALLBACK (on_ussd_message), NULL);
  g_signal_connect (calls_client_get (), "ussd-failed", G_CALLBACK (on_ussd_failed), NULL);
}

void
ussd_dialog_run (GtkWidget *parent, const char *code)
{
  connect_client (parent);
  show_progress (parent);
  calls_client_ussd_initiate (calls_client_get (), code, on_asked, NULL);
}

void
ussd_dialog_show (GtkWidget *parent, const char *kind, const char *text)
{
  connect_client (parent);
  if (g_str_equal (kind, "request"))
    show_request (text);
  else if (g_str_equal (kind, "error"))
    show_error (text);
  else
    show_message (text);
}

/* ---- *#06# */

static void
on_device_ids (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_auto(GStrv) ids = calls_client_get_device_ids_finish (CALLS_CLIENT (source), result, &error);
  g_autofree char *text = NULL;
  VibeosDialog *dialog;

  if (!ids || !ids[0])
    {
      show_error (_("The IMEI cannot be read now. Try again once the mobile network is on."));
      return;
    }
  text = g_strjoinv ("\n", ids);
  dialog = vibeos_dialog_new (_("IMEI"));
  vibeos_dialog_set_content (dialog, text_view (text));
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  present (dialog, NULL);
}

void
ussd_dialog_show_imei (GtkWidget *parent)
{
  connect_client (parent);
  calls_client_get_device_ids (calls_client_get (), NULL, on_device_ids, NULL);
}

/* ---- what is not sent */

void
ussd_dialog_show_unsupported (GtkWidget *parent, MmiKind kind, MmiService service)
{
  VibeosDialog *dialog = vibeos_dialog_new (NULL);
  const char *what, *nothing = _("Nothing was sent to the network.");
  g_autofree char *message = NULL;

  switch (kind)
    {
    case MMI_SUPPLEMENTARY:
      what = service == MMI_SS_FORWARDING ? _("Call forwarding codes are not supported yet.")
             : service == MMI_SS_BARRING ? _("Call barring codes are not supported yet.")
             : service == MMI_SS_WAITING ? _("Call waiting codes are not supported yet.")
             : _("Caller ID codes are not supported yet.");
      break;
    case MMI_SIM:
      what = _("Changing the SIM PIN with a code is not supported yet.");
      break;
    case MMI_CALLER_ID_CALL:
      what = _("Hiding or showing your number for one call is not supported yet.");
      nothing = _("No call was made.");
      break;
    case MMI_CALL_CONTROL:
      what = _("Call control codes are not supported yet.");
      break;
    case MMI_INVALID:
      what = _("This code is not valid.");
      break;
    default:
      what = _("This code does nothing on this phone.");
      break;
    }
  message = g_strdup_printf ("%s %s", what, nothing);
  connect_client (parent);
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  present (dialog, parent);
}
