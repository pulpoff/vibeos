/* The vehicle's identifiers (the VIN, each ECU's name, calibration IDs and check numbers) and the emission
 * readiness monitors, since the codes were cleared and in this drive cycle */
#include "obd-ui.h"

#include <glib/gi18n.h>

typedef struct {
  GtkWidget    *page, *list;
  GCancellable *cancel;
  gboolean      readiness;
} Info;

static void
info_free (Info *i)
{
  g_cancellable_cancel (i->cancel);
  g_object_unref (i->cancel);
  g_free (i);
}

static GtkWidget *
row (Info *i, const char *title, const char *summary, const char *value)
{
  GtkWidget *r = vibeos_list_row_new (title, summary);

  if (value)
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (r), value);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (r), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (i->list), r);
  return r;
}

static void
on_copy (GtkWidget *r, gpointer data)
{
  const char *text = g_object_get_data (G_OBJECT (r), "obd-copy");

  gdk_clipboard_set_text (gtk_widget_get_clipboard (r), text);
  obd_toast (_("Copied"));
}

static void
copyable (GtkWidget *r, const char *text)
{
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (r), TRUE);
  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (r), "obd-fa-copy-symbolic");
  g_object_set_data_full (G_OBJECT (r), "obd-copy", g_strdup (text), g_free);
  g_signal_connect (r, "clicked", G_CALLBACK (on_copy), NULL);
}

static void
identifiers (Info *i, ObdVehicleInfo *info)
{
  g_autofree char *voltage = obd_format_now (OBD_APP_ID (OBD_APP_VOLTAGE), NULL);
  g_autofree char *volts = g_strdup_printf ("%s V", voltage);

  if (info->vin) {
    int year = obd_vin_year (info->vin);
    const char *region = obd_vin_region (info->vin);
    g_autofree char *summary = NULL;
    GtkWidget *r;
    if (year && region)
      /* TRANSLATORS: what a VIN says: "Model year 2019 · made in Europe" */
      summary = g_strdup_printf (_("Model year %d · made in %s"), year, region);
    r = row (i, _("VIN"), info->vin, NULL);
    if (summary) {
      g_autofree char *both = g_strdup_printf ("%s\n%s", info->vin, summary);
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (r), both);
    }
    copyable (r, info->vin);
  } else {
    row (i, _("VIN"), _("The car does not report it"), NULL);
  }
  row (i, _("Protocol"), NULL, obd_proto_name (obd_session_get_protocol (obd->session)));
  row (i, _("Adapter"), NULL, obd_session_get_adapter (obd->session) ? obd_session_get_adapter (obd->session)
                                                                       : "—");
  row (i, _("Adapter voltage"), NULL, volts);

  for (guint k = 0; k < info->ecus->len; k++) {
    ObdEcuInfo *e = info->ecus->pdata[k];
    g_autofree char *name = obd_ecu_name (e->ecu);
    g_autofree char *header = g_strdup_printf (e->ecu > 0xff ? "%s · %X" : "%s · %02X", name, e->ecu);
    g_autofree char *pids = g_strdup_printf ("%d", e->n_pids);
    vibeos_card_list_add_group (VIBEOS_CARD_LIST (i->list), header);
    if (e->name && *e->name)
      copyable (row (i, _("ECU name"), e->name, NULL), e->name);
    for (int c = 0; e->calibrations && e->calibrations[c]; c++)
      copyable (row (i, _("Calibration ID"), e->calibrations[c], NULL), e->calibrations[c]);
    for (int c = 0; e->cvns && e->cvns[c]; c++)
      copyable (row (i, _("Calibration verification number"), e->cvns[c], NULL), e->cvns[c]);
    if (e->obd_standard)
      row (i, _("OBD standard"), e->obd_standard, NULL);
    if (e->fuel_type)
      row (i, _("Fuel type"), NULL, e->fuel_type);
    row (i, _("Sensors it reports"), NULL, pids);
  }
}

static const char *
state_name (ObdMonitorState s)
{
  switch (s) {
  case OBD_MON_COMPLETE: return _("Complete");
  case OBD_MON_INCOMPLETE: return _("Not complete");
  default: return _("Not supported");
  }
}

static void
monitors (Info *i, const ObdReadiness *r, const char *header)
{
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (i->list), header);
  for (int m = 0; m < r->n_monitors; m++) {
    const ObdMonitor *mon = &r->monitors[m];
    GtkWidget *rw, *mark;
    if (mon->state == OBD_MON_NOT_AVAILABLE)
      continue;
    rw = row (i, _(mon->name), NULL, state_name (mon->state));
    mark = gtk_image_new_from_icon_name (mon->state == OBD_MON_COMPLETE ? "obd-fa-circle-check-symbolic"
                                                                         : "obd-fa-circle-minus-symbolic");
    gtk_widget_add_css_class (mark, mon->state == OBD_MON_COMPLETE ? "obd-pass" : "obd-pending");
    vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (rw), mark);
  }
}

static void
readiness (Info *i, ObdVehicleInfo *info)
{
  ObdEcuInfo *e = NULL;
  int incomplete = 0;
  g_autofree char *count = NULL, *summary = NULL;
  GtkWidget *r;

  for (guint k = 0; k < info->ecus->len && !e; k++)
    if (((ObdEcuInfo *) info->ecus->pdata[k])->has_since_clear)
      e = info->ecus->pdata[k];
  if (!e) {
    row (i, _("The car does not report its monitors"), NULL, NULL);
    return;
  }
  for (int m = 0; m < e->since_clear.n_monitors; m++)
    incomplete += e->since_clear.monitors[m].state == OBD_MON_INCOMPLETE;
  summary = incomplete ? g_strdup_printf (ngettext ("%d monitor is not complete yet",
                                                    "%d monitors are not complete yet", incomplete), incomplete)
                       : g_strdup (_("Every monitor is complete"));
  r = row (i, incomplete ? _("Not ready") : _("Ready"), summary, NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (r), "obd-fa-smog-symbolic");
  count = g_strdup_printf ("%d", e->since_clear.dtc_count);
  row (i, _("Check engine light"), NULL, e->since_clear.mil ? _("On") : _("Off"));
  row (i, _("Codes stored"), NULL, count);
  row (i, _("Engine"), NULL, e->since_clear.compression ? _("Compression ignition (diesel)")
                                                         : _("Spark ignition (petrol)"));
  monitors (i, &e->since_clear, _("Since the codes were cleared"));
  if (e->has_this_cycle)
    monitors (i, &e->this_cycle, _("This drive cycle"));
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (i->list), NULL);
  row (i, _("A monitor is complete once the car has tested that system on a drive. An inspection may allow one or "
            "two not complete, depending on the car's age and the country."), NULL, NULL);
}

static void
on_info (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (ObdVehicleInfo) info = obd_session_read_info_finish (OBD_SESSION (source), result, &error);
  Info *i;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  i = data;
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (i->list));
  if (!info) {
    row (i, _("Could not read it"), error ? error->message : NULL, NULL);
    return;
  }
  if (i->readiness)
    readiness (i, info);
  else
    identifiers (i, info);
}

static void
info_read (Info *i)
{
  GtkWidget *r, *spinner = gtk_spinner_new ();

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (i->list));
  r = row (i, _("Reading…"), NULL, NULL);
  gtk_spinner_start (GTK_SPINNER (spinner));
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (r), spinner);
  obd_session_read_info (obd->session, i->cancel, on_info, i);
}

static void
on_refresh (GtkWidget *button, Info *i)
{
  info_read (i);
}

static GtkWidget *
info_new (const char *title, gboolean ready)
{
  Info *i = g_new0 (Info, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  VibeosTopBar *bar;

  i->readiness = ready;
  i->cancel = g_cancellable_new ();
  i->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (i->list), 8, 16);
  gtk_box_append (GTK_BOX (box), i->list);
  i->page = obd_page_new (title, vibeos_clamp_new (box, 900), TRUE, &bar);
  obd_add_action (bar, "obd-fa-arrows-rotate-symbolic", _("Read again"), G_CALLBACK (on_refresh), i);
  obd_add_menu (bar, NULL, NULL);
  g_object_set_data_full (G_OBJECT (i->page), "obd-info", i, (GDestroyNotify) info_free);
  obd_page_watch (i->page, OBD_APP_ID (OBD_APP_VOLTAGE));
  info_read (i);
  return i->page;
}

GtkWidget *
obd_info_new (void)
{
  return info_new (_("ECU identifiers"), FALSE);
}

GtkWidget *
obd_readiness_new (void)
{
  return info_new (_("Emission tests"), TRUE);
}
