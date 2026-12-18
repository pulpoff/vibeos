/* Statistics (this trip as it goes, the trips kept, their totals) and the acceleration tests */
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <math.h>

static char *
when (gint64 t)
{
  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_local (t);
  return dt ? g_date_time_format (dt, "%x %H:%M") : g_strdup ("");
}

static char *
duration (double seconds)
{
  int s = (int) seconds;
  return s >= 3600 ? g_strdup_printf ("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60)
                   : g_strdup_printf ("%d:%02d", s / 60, s % 60);
}

static char *
with_unit (ObdQuantity q, double v, int digits)
{
  ObdUnits *u = obd_units_get ();
  g_autofree char *num = obd_units_format (u, q, v, digits);
  const char *sym = obd_units_symbol (u, q);
  return g_strdup_printf ("%s %s", num, sym);
}

/* ---- statistics ---- */

typedef struct {
  GtkWidget *page, *list, *rows[7];
  gint64     shown;
} Stats;

static void
stats_trip (Stats *s)
{
  const ObdTrip *t = obd_session_get_trip (obd->session);
  ObdCarSpec spec;
  g_autofree char *d = with_unit (OBD_Q_DISTANCE, t->distance, 2), *time = duration (t->seconds);
  g_autofree char *v = with_unit (OBD_Q_SPEED, obd_trip_avg_speed (t), 1);
  g_autofree char *f = with_unit (OBD_Q_VOLUME, t->fuel, 2);
  g_autofree char *c = with_unit (OBD_Q_CONSUMPTION, obd_trip_avg_consumption (t), 1);
  g_autofree char *m = with_unit (OBD_Q_SPEED, t->max_speed, 0), *cost = NULL;

  obd_car_spec (obd_store_car (), &spec);
  cost = with_unit (OBD_Q_MONEY, t->fuel * spec.fuel_price, 2);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[0]), d);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[1]), time);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[2]), v);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[3]), m);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[4]), f);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[5]), c);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->rows[6]), cost);
}

static void
on_stats_values (ObdSession *session, GtkWidget *page)
{
  Stats *s = g_object_get_data (G_OBJECT (page), "obd-stats");
  gint64 t = g_get_monotonic_time ();

  if (t - s->shown < 500000)
    return;
  s->shown = t;
  stats_trip (s);
}

static GtkWidget *
value_row (GtkWidget *list, const char *title)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  return row;
}

static void stats_fill (Stats *s);

static void
on_new_trip (GtkWidget *button, Stats *s)
{
  obd_save_trip ();
  obd_session_reset_trip (obd->session);
  stats_fill (s);
  obd_toast (_("A new trip started"));
}

static void
stats_fill (Stats *s)
{
  static const char *const titles[] = { N_("Distance"), N_("Time"), N_("Average speed"), N_("Top speed"),
                                        N_("Fuel used"), N_("Average consumption"), N_("Fuel cost") };
  ObdStore *store = obd_store_get ();
  ObdCar *car = obd_store_car ();
  double distance = 0, fuel = 0, cost = 0, seconds = 0;
  int count = 0, shown = 0;
  GtkWidget *row, *button;

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (s->list));
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (s->list), _("This trip"));
  for (int i = 0; i < 7; i++)
    s->rows[i] = value_row (s->list, _(titles[i]));
  row = vibeos_list_row_new (_("Start a new trip"), store->stats_always
                                                      ? _("Trips add up whenever the car is connected")
                                                      : _("Trips add up while this or the dashboard shows"));
  button = obd_tonal_button_new (_("New trip"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_new_trip), s);
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), button);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (s->list), row);
  stats_trip (s);

  for (guint i = 0; i < store->trips->len; i++) {
    ObdTripRecord *t = store->trips->pdata[i];
    if (g_strcmp0 (t->car, car->id))
      continue;
    distance += t->distance;
    fuel += t->fuel;
    cost += t->cost;
    seconds += t->seconds;
    count++;
  }
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (s->list), _("All trips"));
  {
    g_autofree char *n = g_strdup_printf ("%d", count), *d = with_unit (OBD_Q_DISTANCE, distance, 1);
    g_autofree char *f = with_unit (OBD_Q_VOLUME, fuel, 1);
    g_autofree char *c = with_unit (OBD_Q_CONSUMPTION, distance >= 0.1 && fuel > 0 ? fuel / distance * 100 : NAN, 1);
    g_autofree char *m = with_unit (OBD_Q_MONEY, cost, 2), *time = duration (seconds);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (value_row (s->list, _("Trips"))), n);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (value_row (s->list, _("Distance"))), d);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (value_row (s->list, _("Time"))), time);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (value_row (s->list, _("Fuel used"))), f);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (value_row (s->list, _("Average consumption"))), c);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (value_row (s->list, _("Fuel cost"))), m);
  }
  if (count)
    vibeos_card_list_add_group (VIBEOS_CARD_LIST (s->list), _("Trips"));
  for (int i = store->trips->len - 1; i >= 0 && shown < 100; i--) {
    ObdTripRecord *t = store->trips->pdata[i];
    g_autofree char *title = NULL, *summary = NULL, *d = NULL, *time = NULL, *c = NULL;
    if (g_strcmp0 (t->car, car->id))
      continue;
    title = when (t->started);
    d = with_unit (OBD_Q_DISTANCE, t->distance, 1);
    time = duration (t->seconds);
    c = with_unit (OBD_Q_CONSUMPTION, t->distance >= 0.1 && t->fuel > 0 ? t->fuel / t->distance * 100 : NAN, 1);
    summary = g_strdup_printf ("%s · %s · %s", d, time, c);
    row = value_row (s->list, title);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-road-symbolic");
    vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), summary);
    shown++;
  }
}

static void
on_clear_response (VibeosDialog *d, int response, Stats *s)
{
  ObdStore *store = obd_store_get ();
  ObdCar *car = obd_store_car ();

  if (response != VIBEOS_RESPONSE_OK)
    return;
  for (int i = store->trips->len - 1; i >= 0; i--)
    if (!g_strcmp0 (((ObdTripRecord *) store->trips->pdata[i])->car, car->id))
      g_ptr_array_remove_index (store->trips, i);
  obd_store_save ();
  stats_fill (s);
}

static void
menu_clear (gpointer data)
{
  VibeosDialog *d = vibeos_dialog_new (_("Clear the trips?"));

  vibeos_dialog_set_message (d, _("The trips kept for this car are deleted."));
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Clear"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_clear_response), data);
  vibeos_dialog_present (d, obd->window);
}

static void
stats_menu (VibeosMenu *menu, gpointer data)
{
  vibeos_menu_append (menu, _("Clear the trips"), menu_clear, data);
}

GtkWidget *
obd_stats_new (void)
{
  Stats *s = g_new0 (Stats, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  VibeosTopBar *bar;

  s->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (s->list), 0, 16);
  gtk_box_append (GTK_BOX (box), s->list);
  s->page = obd_page_new (_("Statistics"), vibeos_clamp_new (box, 900), TRUE, &bar);
  obd_add_menu (bar, stats_menu, s);
  g_object_set_data_full (G_OBJECT (s->page), "obd-stats", s, g_free);
  /* the trip adds up while this shows */
  obd_page_watch (s->page, OBD_APP_ID (OBD_APP_DISTANCE));
  obd_page_watch (s->page, OBD_APP_ID (OBD_APP_FUEL_USED));
  g_signal_connect_object (obd->session, "values-changed", G_CALLBACK (on_stats_values), s->page, 0);
  stats_fill (s);
  return s->page;
}

/* ---- acceleration tests ---- */

typedef struct {
  GtkWidget *page, *test, *state, *time, *speed, *button, *results;
  ObdPerf    perf;
  ObdPerfKind kind;
  gboolean   running;
} Perf;

static void perf_results (Perf *p);

static const char *
state_text (Perf *p)
{
  switch (p->perf.state) {
  case OBD_PERF_WAITING:
    return p->kind == OBD_PERF_100_0 ? _("Speed up past 100 km/h")
           : (p->kind == OBD_PERF_60_100 || p->kind == OBD_PERF_80_120 || p->kind == OBD_PERF_100_200)
             ? _("Slow down below the start speed")
             : _("Stop the car");
  case OBD_PERF_READY:
    return p->kind == OBD_PERF_100_0 ? _("Brake when ready") : _("Go when ready");
  case OBD_PERF_RUNNING:
    return _("Running…");
  case OBD_PERF_DONE:
    return _("Done");
  default:
    return p->perf.why ? _(p->perf.why) : _("Failed");
  }
}

static void
perf_show (Perf *p)
{
  g_autofree char *t = g_strdup_printf ("%.2f s", p->perf.state >= OBD_PERF_RUNNING ? p->perf.time : 0.0);
  const char *unit;
  g_autofree char *v = obd_format_now (OBD_SENSOR_ID (1, 0x0d, 0), &unit), *speed = NULL;

  speed = g_strdup_printf ("%s %s", v, unit);
  gtk_label_set_text (GTK_LABEL (p->state), p->running ? state_text (p) : _("Choose a test, then Start"));
  gtk_label_set_text (GTK_LABEL (p->time), t);
  gtk_label_set_text (GTK_LABEL (p->speed), speed);
  gtk_label_set_text (GTK_LABEL (gtk_widget_get_first_child (p->button)), p->running ? _("Cancel") : _("Start"));
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (p->test), obd_perf_name (p->kind));
}

static void
on_perf_values (ObdSession *session, GtkWidget *page)
{
  Perf *p = g_object_get_data (G_OBJECT (page), "obd-perf");
  double v = obd_session_value (session, OBD_SENSOR_ID (1, 0x0d, 0));

  if (p->running && obd_perf_feed (&p->perf, obd_session_now (session), v) && p->perf.state == OBD_PERF_DONE) {
    g_autofree char *msg = g_strdup_printf (_("%s: %.2f s"), obd_perf_name (p->kind), p->perf.time);
    p->running = FALSE;
    obd_store_add_result (&p->perf, obd_store_car ()->id);
    obd_store_save ();
    obd_toast (msg);
    perf_results (p);
  } else if (p->running && p->perf.state == OBD_PERF_FAILED) {
    p->running = FALSE;
    obd_toast (state_text (p));
  }
  perf_show (p);
}

static void
on_start (GtkWidget *button, Perf *p)
{
  p->running = !p->running;
  if (p->running)
    obd_perf_start (&p->perf, p->kind);
  perf_show (p);
}

static void
on_kind_picked (GtkWidget *picker, guint index, gpointer data)
{
  Perf *p = data;
  p->kind = index;
  p->running = FALSE;
  perf_show (p);
  perf_results (p);
  obd_pop ();
}

static void
on_test (GtkWidget *row, Perf *p)
{
  const char *labels[OBD_N_PERF + 1];
  GtkWidget *page;

  for (int i = 0; i < OBD_N_PERF; i++)
    labels[i] = obd_perf_name (i);
  labels[OBD_N_PERF] = NULL;
  page = vibeos_settings_picker_new (_("Test"), labels, p->kind, on_kind_picked, p);
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  obd_push (page);
}

static void
perf_results (Perf *p)
{
  ObdStore *store = obd_store_get ();
  ObdCar *car = obd_store_car ();
  double best = INFINITY;
  int count = 0;

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (p->results));
  for (guint i = 0; i < store->results->len; i++) {
    ObdPerfRecord *r = store->results->pdata[i];
    if (r->kind == p->kind && !g_strcmp0 (r->car, car->id))
      best = MIN (best, r->time);
  }
  for (int i = store->results->len - 1; i >= 0 && count < 50; i--) {
    ObdPerfRecord *r = store->results->pdata[i];
    g_autofree char *title = NULL, *value = NULL, *summary = NULL;
    GtkWidget *row;
    if (r->kind != p->kind || g_strcmp0 (r->car, car->id))
      continue;
    if (!count)
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (p->results), _("Results"));
    title = when (r->when);
    value = g_strdup_printf ("%.2f s", r->time);
    if (r->end_speed > 0) {
      g_autofree char *sp = with_unit (OBD_Q_SPEED, r->end_speed, 0);
      summary = g_strdup_printf (_("At the end: %s"), sp);
    }
    row = value_row (p->results, title);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), value);
    if (r->time == best) {
      g_autofree char *both = summary ? g_strdup_printf ("%s · %s", _("Best"), summary) : g_strdup (_("Best"));
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), both);
    } else if (summary) {
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), summary);
    }
    count++;
  }
}

GtkWidget *
obd_perf_new (void)
{
  Perf *p = g_new0 (Perf, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *list = vibeos_card_list_new ();
  GtkWidget *panel = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  VibeosTopBar *bar;

  p->test = vibeos_list_row_new (_("Test"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (p->test), "obd-fa-stopwatch-symbolic");
  g_signal_connect (p->test, "clicked", G_CALLBACK (on_test), p);
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 0);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), p->test);
  gtk_box_append (GTK_BOX (box), list);

  gtk_widget_add_css_class (panel, "obd-perf-panel");
  p->time = obd_label_new ("0.00 s", "obd-perf-time");
  p->state = obd_label_new ("", "obd-perf-state");
  p->speed = obd_label_new ("", "obd-perf-speed");
  gtk_box_append (GTK_BOX (panel), p->time);
  gtk_box_append (GTK_BOX (panel), p->state);
  gtk_box_append (GTK_BOX (panel), p->speed);
  p->button = obd_filled_button_new (_("Start"));
  gtk_widget_set_halign (p->button, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (p->button, "obd-perf-button");
  gtk_box_append (GTK_BOX (panel), p->button);
  g_signal_connect (p->button, "clicked", G_CALLBACK (on_start), p);
  gtk_box_append (GTK_BOX (box), panel);
  gtk_box_append (GTK_BOX (box), obd_label_new (_("The car reports its speed a few times a second in whole km/h, so "
                                                  "a time is good to about a tenth of a second. Only where it is "
                                                  "safe and allowed."), "obd-note"));
  p->results = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (p->results), 0, 16);
  gtk_box_append (GTK_BOX (box), p->results);

  p->page = obd_page_new (_("Acceleration tests"), vibeos_clamp_new (box, 900), TRUE, &bar);
  obd_add_menu (bar, NULL, NULL);
  g_object_set_data_full (G_OBJECT (p->page), "obd-perf", p, g_free);
  obd_page_watch (p->page, OBD_SENSOR_ID (1, 0x0d, 0));
  g_signal_connect_object (obd->session, "values-changed", G_CALLBACK (on_perf_values), p->page, 0);
  perf_show (p);
  perf_results (p);
  return p->page;
}
