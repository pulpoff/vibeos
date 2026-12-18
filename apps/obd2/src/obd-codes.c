/* The trouble codes (stored, pending and permanent, each ECU's, cleared after asking), the freeze frame, and the
 * noncontinuous monitors' tests (service 06) */
#include "obd-ui.h"

#include "obd-dtc.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <math.h>

/* a page that reads something once it shows, again on Refresh, and shows a list of what came */
typedef struct {
  GtkWidget    *page, *list;
  GCancellable *cancel;
  gpointer      data;
} Reader;

static void
reader_free (Reader *r)
{
  g_cancellable_cancel (r->cancel);
  g_object_unref (r->cancel);
  g_free (r);
}

static Reader *
reader_new (const char *title, VibeosTopBar **bar)
{
  Reader *r = g_new0 (Reader, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  r->cancel = g_cancellable_new ();
  r->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (r->list), 8, 16);
  gtk_box_append (GTK_BOX (box), r->list);
  r->page = obd_page_new (title, vibeos_clamp_new (box, 900), TRUE, bar);
  g_object_set_data_full (G_OBJECT (r->page), "obd-reader", r, (GDestroyNotify) reader_free);
  return r;
}

static GtkWidget *
info_row (Reader *r, const char *title, const char *summary, const char *value)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  if (value)
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), value);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (r->list), row);
  return row;
}

static void
reading (Reader *r)
{
  GtkWidget *row, *spinner = gtk_spinner_new ();

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (r->list));
  row = info_row (r, _("Reading…"), NULL, NULL);
  gtk_spinner_start (GTK_SPINNER (spinner));
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), spinner);
}

static void
failed (Reader *r, const GError *error)
{
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (r->list));
  info_row (r, _("Could not read it"), error ? error->message : NULL, NULL);
}

/* ---- trouble codes ---- */

static const char *
kind_name (ObdCodeKind kind)
{
  switch (kind) {
  case OBD_CODE_STORED: return _("Stored");
  case OBD_CODE_PENDING: return _("Pending");
  default: return _("Permanent");
  }
}

static const char *
kind_note (ObdCodeKind kind)
{
  switch (kind) {
  case OBD_CODE_STORED:
    return _("Confirmed: the fault was seen on more than one drive, and the check engine light may be on.");
  case OBD_CODE_PENDING:
    return _("Seen once and not yet confirmed. It goes when the fault does not come again.");
  default:
    return _("Clearing does not remove it: it goes by itself once the monitor that set it has passed.");
  }
}

static void codes_read (Reader *r);

static void
on_search_web (GtkWidget *button, const char *code)
{
  g_autofree char *uri = g_strdup_printf ("https://duckduckgo.com/?q=%s+OBD2", code);
  g_autoptr (GtkUriLauncher) launcher = gtk_uri_launcher_new (uri);
  gtk_uri_launcher_launch (launcher, GTK_WINDOW (obd->window), NULL, NULL, NULL);
}

static void show_code (const ObdCode *c);

static void
on_code (GtkWidget *row, gpointer data)
{
  show_code (g_object_get_data (G_OBJECT (row), "obd-code"));
}

/* for the tests' pictures (OBD2_SHOT_PAGE=code:P0420): a code's sheet, as the first control unit's stored code */
void
obd_show_code (const char *code)
{
  ObdCode c = { .kind = OBD_CODE_STORED, .ecu = 0x7e8 };

  g_strlcpy (c.code, code, sizeof c.code);
  show_code (&c);
}

static void
show_code (const ObdCode *c)
{
  GtkWidget *sheet = vibeos_sheet_new (c->code);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *list = vibeos_card_list_new (), *button;
  GtkWidget *title = vibeos_card_list_new ();
  g_autofree char *ecu = obd_ecu_name (c->ecu);
  const char *explanation = obd_dtc_explanation (c->code);
  GtkWidget *rows[] = {
    vibeos_list_row_new (obd_dtc_description (c->code), NULL),
    vibeos_list_row_new (_("System"), NULL),
    vibeos_list_row_new (_("Kind"), kind_note (c->kind)),
    vibeos_list_row_new (_("Control unit"), NULL),
  };

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (rows[1]), obd_dtc_system_name (c->code[0]));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (rows[1]), obd_dtc_is_generic (c->code)
                                                          ? _("A standard code: it means the same in every car")
                                                          : _("The maker's own code: its meaning is the maker's"));
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (rows[2]), kind_name (c->kind));
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (rows[3]), ecu);
  /* the code's title; what it means at length (OBDex's: the sheet then as tall as the window, and scrolling); the
   * rest */
  for (guint i = 0; i < G_N_ELEMENTS (rows); i++) {
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (rows[i]), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (i ? list : title), rows[i]);
  }
  gtk_box_append (GTK_BOX (box), title);
  if (explanation) {
    GtkWidget *text = gtk_label_new (explanation);
    gtk_label_set_wrap (GTK_LABEL (text), TRUE);
    gtk_label_set_xalign (GTK_LABEL (text), 0);
    gtk_label_set_selectable (GTK_LABEL (text), TRUE);
    gtk_widget_add_css_class (text, "obd-code-text");
    gtk_box_append (GTK_BOX (box), text);
  }
  gtk_box_append (GTK_BOX (box), list);
  button = obd_tonal_button_new (_("Search the web"));
  g_object_set_data_full (G_OBJECT (button), "obd-code", g_strdup (c->code), g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (on_search_web), g_object_get_data (G_OBJECT (button), "obd-code"));
  gtk_widget_set_halign (button, GTK_ALIGN_END);
  gtk_widget_add_css_class (button, "obd-sheet-button");
  gtk_box_append (GTK_BOX (box), button);
  if (explanation) {
    GtkWidget *scroller = spongy_scroll_view_new ();
    spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), box);
    gtk_widget_set_vexpand (scroller, TRUE);
    vibeos_sheet_set_full_height (VIBEOS_SHEET (sheet), TRUE);
    vibeos_sheet_set_content (VIBEOS_SHEET (sheet), scroller);
  } else {
    vibeos_sheet_set_content (VIBEOS_SHEET (sheet), box);
  }
  vibeos_sheet_present (VIBEOS_SHEET (sheet), obd->window);
}

static void
on_codes (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (ObdCodes) codes = obd_session_read_codes_finish (OBD_SESSION (source), result, &error);
  Reader *r;
  g_autofree char *count = NULL;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  r = data;
  if (!codes) {
    failed (r, error);
    return;
  }
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (r->list));
  count = g_strdup_printf ("%d", codes->count);
  {
    GtkWidget *mil = info_row (r, _("Check engine light"), NULL, codes->mil ? _("On") : _("Off"));
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (mil), "obd-fa-triangle-exclamation-symbolic");
    if (codes->mil)
      gtk_widget_add_css_class (mil, "obd-off");
  }
  info_row (r, _("Codes the car counts"), NULL, count);
  for (ObdCodeKind kind = OBD_CODE_STORED; kind <= OBD_CODE_PERMANENT; kind++) {
    gboolean header = FALSE;
    for (guint i = 0; i < codes->codes->len; i++) {
      ObdCode *c = &g_array_index (codes->codes, ObdCode, i);
      GtkWidget *row;
      g_autofree char *title = NULL, *ecu = NULL;
      if (c->kind != kind)
        continue;
      if (!header) {
        vibeos_card_list_add_group (VIBEOS_CARD_LIST (r->list), kind_name (kind));
        header = TRUE;
      }
      ecu = obd_ecu_name (c->ecu);
      title = g_strdup_printf ("%s · %s", c->code, ecu);
      row = vibeos_list_row_new (title, obd_dtc_description (c->code));
      vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-triangle-exclamation-symbolic");
      vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
      g_object_set_data_full (G_OBJECT (row), "obd-code", g_memdup2 (c, sizeof *c), g_free);
      g_signal_connect (row, "clicked", G_CALLBACK (on_code), NULL);
      vibeos_card_list_append (VIBEOS_CARD_LIST (r->list), row);
    }
  }
  if (!codes->codes->len) {
    GtkWidget *row;
    vibeos_card_list_add_group (VIBEOS_CARD_LIST (r->list), NULL);
    row = info_row (r, _("No trouble codes"), _("Neither stored, pending nor permanent ones"), NULL);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-circle-check-symbolic");
  }
}

static void
codes_read (Reader *r)
{
  reading (r);
  obd_session_read_codes (obd->session, r->cancel, on_codes, r);
}

static void
on_refresh (GtkWidget *button, Reader *r)
{
  codes_read (r);
}

static void
on_cleared (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  Reader *r = data;

  if (!obd_session_clear_codes_finish (OBD_SESSION (source), result, &error)) {
    VibeosDialog *d;
    if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      return;
    d = vibeos_dialog_new (_("Not cleared"));
    vibeos_dialog_set_message (d, error->message);
    vibeos_dialog_add_button (d, _("OK"), VIBEOS_RESPONSE_OK);
    vibeos_dialog_present (d, obd->window);
    codes_read (r);
    return;
  }
  obd_toast (_("The trouble codes are cleared"));
  codes_read (r);
}

static void
on_clear_response (VibeosDialog *dialog, int response, Reader *r)
{
  if (response != VIBEOS_RESPONSE_OK)
    return;
  reading (r);
  obd_session_clear_codes (obd->session, r->cancel, on_cleared, r);
}

static void
on_clear (GtkWidget *button, Reader *r)
{
  VibeosDialog *d = vibeos_dialog_new (_("Clear the trouble codes?"));

  vibeos_dialog_set_message (d, _("This turns the check engine light off and erases the freeze frame and the "
                                  "readiness monitors' results, which then take some driving to be ready again; "
                                  "a car is not ready for an emissions inspection until they are. A fault that is "
                                  "still there comes back. Switch the engine off and leave the ignition on."));
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Clear"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_clear_response), r);
  vibeos_dialog_present (d, obd->window);
}

GtkWidget *
obd_codes_new (void)
{
  VibeosTopBar *bar;
  Reader *r = reader_new (_("Trouble codes"), &bar);

  obd_add_action (bar, "obd-fa-arrows-rotate-symbolic", _("Read again"), G_CALLBACK (on_refresh), r);
  obd_add_menu (bar, NULL, NULL);
  {
    /* under the codes, as the step it is: it asks first */
    GtkWidget *clear = obd_filled_button_new (_("Clear trouble codes"));
    gtk_widget_set_halign (clear, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (clear, "obd-clear");
    g_signal_connect (clear, "clicked", G_CALLBACK (on_clear), r);
    gtk_box_append (GTK_BOX (gtk_widget_get_parent (r->list)), clear);
  }
  codes_read (r);
  return r->page;
}

/* ---- the freeze frame ---- */

static void freeze_read (Reader *r);

static void
on_freeze (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (ObdFreezeFrame) frame = obd_session_read_freeze_finish (OBD_SESSION (source), result, &error);
  Reader *r;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  r = data;
  if (!frame) {
    failed (r, error);
    return;
  }
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (r->list));
  if (!frame->code[0] && !frame->values->len) {
    GtkWidget *row = info_row (r, _("No freeze frame"),
                               _("The car keeps one when a fault sets a trouble code: what its sensors read then"),
                               NULL);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-snowflake-symbolic");
    return;
  }
  if (frame->code[0]) {
    g_autofree char *ecu = obd_ecu_name (frame->ecu);
    GtkWidget *row = info_row (r, frame->code, obd_dtc_description (frame->code), ecu);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-triangle-exclamation-symbolic");
  }
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (r->list), _("What the sensors read then"));
  for (guint i = 0; i < frame->values->len; i++) {
    ObdFrameValue *v = &g_array_index (frame->values, ObdFrameValue, i);
    const ObdSensor *s = obd_sensor_find (v->id);
    const char *unit = "";
    g_autofree char *num = v->text ? g_strdup (v->text) : obd_format (s, v->value, &unit);
    g_autofree char *text = unit && *unit ? g_strdup_printf ("%s %s", num, unit) : g_strdup (num);
    if (s && s->quantity == OBD_Q_TEXT)
      info_row (r, obd_sensor_name (s), text, NULL);
    else
      info_row (r, s ? obd_sensor_name (s) : "", NULL, text);
  }
}

static void
freeze_read (Reader *r)
{
  reading (r);
  obd_session_read_freeze (obd->session, r->cancel, on_freeze, r);
}

static void
on_freeze_refresh (GtkWidget *button, Reader *r)
{
  freeze_read (r);
}

GtkWidget *
obd_freeze_new (void)
{
  VibeosTopBar *bar;
  Reader *r = reader_new (_("Freeze frame"), &bar);

  obd_add_action (bar, "obd-fa-arrows-rotate-symbolic", _("Read again"), G_CALLBACK (on_freeze_refresh), r);
  obd_add_menu (bar, NULL, NULL);
  freeze_read (r);
  return r->page;
}

/* ---- the noncontinuous monitors ---- */

static void tests_read (Reader *r);

static char *
limits (const ObdTestResult *t)
{
  return g_strdup_printf ("%.*f – %.*f %s", t->digits, t->min, t->digits, t->max, t->unit);
}

static void
on_tests (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GArray) tests = obd_session_read_tests_finish (OBD_SESSION (source), result, &error);
  Reader *r;
  int last_mid = -1, failing = 0;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  r = data;
  if (!tests) {
    failed (r, error);
    return;
  }
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (r->list));
  for (guint i = 0; i < tests->len; i++)
    failing += !g_array_index (tests, ObdTestResult, i).passed;
  {
    g_autofree char *summary = g_strdup_printf (ngettext ("%u test, %d out of its limits",
                                                          "%u tests, %d out of their limits", tests->len),
                                                tests->len, failing);
    GtkWidget *row = info_row (r, tests->len ? summary : _("No results"),
                               _("The car tests these systems now and then as it drives; each result has the "
                                 "limits it must be within"),
                               NULL);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-list-check-symbolic");
  }
  for (guint i = 0; i < tests->len; i++) {
    ObdTestResult *t = &g_array_index (tests, ObdTestResult, i);
    g_autofree char *name = obd_test_tid_name (t->mid, t->tid), *lim = limits (t), *value = NULL;
    GtkWidget *row, *mark;
    if (t->mid != last_mid) {
      g_autofree char *mid = obd_test_mid_name (t->mid);
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (r->list), mid);
      last_mid = t->mid;
    }
    value = g_strdup_printf ("%.*f %s", t->digits, t->value, t->unit);
    row = info_row (r, name, lim, value);
    mark = gtk_image_new_from_icon_name (t->passed ? "obd-fa-circle-check-symbolic" : "obd-fa-circle-xmark-symbolic");
    gtk_widget_add_css_class (mark, t->passed ? "obd-pass" : "obd-fail");
    gtk_accessible_update_property (GTK_ACCESSIBLE (mark), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                    t->passed ? _("Passed") : _("Failed"), -1);
    vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (row), mark);
  }
}

static void
tests_read (Reader *r)
{
  reading (r);
  obd_session_read_tests (obd->session, r->cancel, on_tests, r);
}

static void
on_tests_refresh (GtkWidget *button, Reader *r)
{
  tests_read (r);
}

GtkWidget *
obd_tests_new (void)
{
  VibeosTopBar *bar;
  Reader *r = reader_new (_("Monitor tests"), &bar);

  obd_add_action (bar, "obd-fa-arrows-rotate-symbolic", _("Read again"), G_CALLBACK (on_tests_refresh), r);
  obd_add_menu (bar, NULL, NULL);
  tests_read (r);
  return r->page;
}
