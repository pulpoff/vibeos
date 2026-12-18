/* Settings (the units, the screen, the trips, the connection) and the first run's steps: what the app needs, the
 * units, the car */
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>

/* ---- the units ---- */

typedef struct {
  const char        *title;
  const char *const *labels;
  int                n;
  int              (*get) (ObdUnits *u);
  void             (*set) (ObdUnits *u, int v);
} UnitRow;

#define UNIT_ACCESSORS(field, type)                                                                                   \
  static int get_##field (ObdUnits *u) { return u->field; }                                                           \
  static void set_##field (ObdUnits *u, int v) { u->field = (type) v; }

UNIT_ACCESSORS (speed, ObdSpeedUnits)
UNIT_ACCESSORS (consumption, ObdConsumptionUnits)
UNIT_ACCESSORS (volume, ObdVolumeUnits)
UNIT_ACCESSORS (pressure, ObdPressureUnits)
UNIT_ACCESSORS (temperature, ObdTemperatureUnits)
UNIT_ACCESSORS (flow, ObdFlowUnits)
UNIT_ACCESSORS (acceleration, ObdAccelerationUnits)
UNIT_ACCESSORS (power, ObdPowerUnits)
UNIT_ACCESSORS (torque, ObdTorqueUnits)

static const char *const speed_labels[] = { N_("Kilometres (km/h, km)"), N_("Miles (mph, mi)"), NULL };
static const char *const consumption_labels[] = { "L/100 km", "km/L", N_("mpg (US)"), NULL };
static const char *const volume_labels[] = { N_("Litres"), N_("Gallons (US)"), NULL };
static const char *const pressure_labels[] = { "kPa", "psi", "bar", NULL };
static const char *const temperature_labels[] = { "°C", "°F", NULL };
static const char *const flow_labels[] = { "g/s", "kg/h", NULL };
static const char *const acceleration_labels[] = { "g", "m/s²", NULL };
static const char *const power_labels[] = { N_("hp"), "kW", NULL };
static const char *const torque_labels[] = { "N·m", "lb·ft", NULL };

static const UnitRow unit_rows[] = {
  { N_("Speed and distance"), speed_labels, 2, get_speed, set_speed },
  { N_("Fuel consumption"), consumption_labels, 3, get_consumption, set_consumption },
  { N_("Volume"), volume_labels, 2, get_volume, set_volume },
  { N_("Pressure"), pressure_labels, 3, get_pressure, set_pressure },
  { N_("Temperature"), temperature_labels, 2, get_temperature, set_temperature },
  { N_("Air flow"), flow_labels, 2, get_flow, set_flow },
  { N_("Acceleration"), acceleration_labels, 2, get_acceleration, set_acceleration },
  { N_("Power"), power_labels, 2, get_power, set_power },
  { N_("Torque"), torque_labels, 2, get_torque, set_torque },
};

static const char *
unit_label (const UnitRow *r, int v)
{
  /* the words are translated; a symbol has no translation and stays as it is */
  return _(r->labels[v]);
}

static void
row_update (GtkWidget *row)
{
  const UnitRow *r = g_object_get_data (G_OBJECT (row), "obd-unit");
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), unit_label (r, r->get (obd_units_get ())));
}

static void
on_unit_picked (GtkWidget *picker, guint index, gpointer data)
{
  GtkWidget *row = data;
  const UnitRow *r = g_object_get_data (G_OBJECT (row), "obd-unit");

  r->set (obd_units_get (), index);
  obd_store_save ();
  row_update (row);
  g_signal_emit_by_name (obd->session, "values-changed");
}

static void
push_settings (GtkWidget *page)
{
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  obd_push (page);
}

static void
on_unit (GtkWidget *row, gpointer data)
{
  const UnitRow *r = g_object_get_data (G_OBJECT (row), "obd-unit");
  const char *labels[4];

  for (int i = 0; i < r->n; i++)
    labels[i] = unit_label (r, i);
  labels[r->n] = NULL;
  push_settings (vibeos_settings_picker_new (_(r->title), labels, r->get (obd_units_get ()), on_unit_picked, row));
}

static void
on_currency_response (VibeosDialog *d, int response, GtkWidget *entry)
{
  ObdUnits *u = obd_units_get ();
  GtkWidget *row = g_object_get_data (G_OBJECT (entry), "obd-row");
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry))));

  if (response == VIBEOS_RESPONSE_OK && *text) {
    g_free (u->currency);
    u->currency = g_steal_pointer (&text);
    obd_store_save ();
    if (row)
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), u->currency);
  }
  g_object_unref (entry);
}

static void
on_currency (GtkWidget *row, gpointer data)
{
  VibeosDialog *d = vibeos_dialog_new (_("Currency"));
  GtkWidget *entry = gtk_entry_new ();

  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), obd_units_get ()->currency);
  gtk_entry_set_max_length (GTK_ENTRY (entry), 8);
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Currency"), -1);
  g_object_set_data (G_OBJECT (entry), "obd-row", row);
  vibeos_dialog_set_content (d, entry);
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Save"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_currency_response), g_object_ref (entry));
  vibeos_dialog_present (d, obd->window);
}

static void
units_rows (GtkWidget *group, gboolean all)
{
  for (guint i = 0; i < (all ? G_N_ELEMENTS (unit_rows) : 3); i++) {
    GtkWidget *row = vibeos_list_row_new (_(unit_rows[i].title), NULL);
    g_object_set_data (G_OBJECT (row), "obd-unit", (gpointer) &unit_rows[i]);
    g_signal_connect (row, "clicked", G_CALLBACK (on_unit), NULL);
    g_signal_connect (row, "map", G_CALLBACK (row_update), NULL);
    row_update (row);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  }
  {
    GtkWidget *row = vibeos_list_row_new (_("Currency"), obd_units_get ()->currency);
    g_signal_connect (row, "clicked", G_CALLBACK (on_currency), NULL);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  }
}

/* ---- Settings ---- */

static GtkWidget *
switch_row (GtkWidget *group, const char *icon, const char *title, const char *summary, gboolean on,
            GCallback changed)
{
  GtkWidget *row = vibeos_settings_row_switch (group, icon, title, summary, NULL, NULL);
  GtkWidget *sw = vibeos_settings_row_get_switch (row);

  vibeos_switch_set_active (VIBEOS_SWITCH (sw), on);
  g_signal_connect (sw, "notify::active", changed, NULL);
  return row;
}

static void
on_screen (GObject *sw, GParamSpec *pspec, gpointer data)
{
  obd_store_get ()->keep_screen_on = vibeos_switch_get_active (VIBEOS_SWITCH (sw));
  obd_store_save ();
  obd_update_inhibit ();
}

static void
on_animate (GObject *sw, GParamSpec *pspec, gpointer data)
{
  obd_store_get ()->animate_gauges = vibeos_switch_get_active (VIBEOS_SWITCH (sw));
  obd_store_save ();
}

static void
on_always (GObject *sw, GParamSpec *pspec, gpointer data)
{
  obd_store_get ()->stats_always = vibeos_switch_get_active (VIBEOS_SWITCH (sw));
  obd_store_save ();
  obd_session_set_trip_always (obd->session, obd_store_get ()->stats_always);
}

static void
on_connection (GtkWidget *row, gpointer data)
{
  obd_push (obd_connection_new (obd_store_car ()));
}

static void
on_cars (GtkWidget *row, gpointer data)
{
  obd_push (obd_cars_new ());
}

static void
on_about (GtkWidget *row, gpointer data)
{
  obd_show_about (row);
}

static void
on_connection_map (GtkWidget *row, gpointer data)
{
  ObdLinkTarget *t = &obd_store_car ()->connection.link;
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), t->name ? t->name : obd_link_kind_name (t->kind));
}

static void
on_cars_map (GtkWidget *row, gpointer data)
{
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), obd_store_car ()->name);
}

GtkWidget *
obd_settings_new (void)
{
  ObdStore *store = obd_store_get ();
  GtkWidget *content, *page = vibeos_settings_page_new (_("Settings"), &content), *group, *row;

  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  group = vibeos_settings_group (content, _("Car"));
  row = vibeos_list_row_new (_("My cars"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-car-symbolic");
  g_signal_connect (row, "clicked", G_CALLBACK (on_cars), NULL);
  g_signal_connect (row, "map", G_CALLBACK (on_cars_map), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  row = vibeos_list_row_new (_("Connection"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-plug-symbolic");
  g_signal_connect (row, "clicked", G_CALLBACK (on_connection), NULL);
  g_signal_connect (row, "map", G_CALLBACK (on_connection_map), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);

  group = vibeos_settings_group (content, _("Units"));
  units_rows (group, TRUE);

  group = vibeos_settings_group (content, _("Screen"));
  switch_row (group, "obd-fa-eye-symbolic", _("Keep the screen on"), _("While connected to the car"),
              store->keep_screen_on, G_CALLBACK (on_screen));
  switch_row (group, "obd-fa-gauge-high-symbolic", _("Move gauges smoothly"), _("Off: a needle jumps to each value"),
              store->animate_gauges, G_CALLBACK (on_animate));

  group = vibeos_settings_group (content, _("Trips"));
  switch_row (group, "obd-fa-road-symbolic", _("Count every trip"),
              _("Add up the distance and fuel whenever the car is connected, not only while a screen shows them"),
              store->stats_always, G_CALLBACK (on_always));

  group = vibeos_settings_group (content, NULL);
  row = vibeos_list_row_new (_("About OBD2"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-circle-info-symbolic");
  g_signal_connect (row, "clicked", G_CALLBACK (on_about), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  vibeos_settings_footnote (content, _("The fuel used is worked out from the engine's air flow, unless the car "
                                       "reports its fuel rate; set the car's fuel and engine size in My cars for "
                                       "it to be right."));
  return page;
}

/* ---- the first run ---- */

typedef struct {
  GtkWidget *page, *stack, *back, *next, *dots;
  int        step;
} Welcome;

#define STEPS 3

static void
finish (Welcome *w)
{
  obd_store_get ()->set_up = TRUE;
  obd_store_save ();
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (obd->stack), obd_home_new ());
}

static void
show_step (Welcome *w)
{
  g_autofree char *name = g_strdup_printf ("%d", w->step);
  g_autofree char *dots = g_strdup_printf (_("Step %d of %d"), w->step + 1, STEPS);

  gtk_stack_set_visible_child_name (GTK_STACK (w->stack), name);
  gtk_widget_set_visible (w->back, w->step > 0);
  gtk_label_set_text (GTK_LABEL (gtk_widget_get_first_child (w->next)), w->step == STEPS - 1 ? _("Done") : _("Next"));
  gtk_label_set_text (GTK_LABEL (w->dots), dots);
}

static void
on_next (GtkWidget *b, Welcome *w)
{
  if (w->step == STEPS - 1) {
    finish (w);
    return;
  }
  gtk_stack_set_transition_type (GTK_STACK (w->stack), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT);
  w->step++;
  show_step (w);
}

static void
on_back (GtkWidget *b, Welcome *w)
{
  gtk_stack_set_transition_type (GTK_STACK (w->stack), GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
  w->step = MAX (w->step - 1, 0);
  show_step (w);
}

static void
on_demo (GtkWidget *b, Welcome *w)
{
  finish (w);
  obd_connect (TRUE);
}

static GtkWidget *
step_box (const char *icon, const char *title, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *image;

  gtk_widget_add_css_class (box, "obd-welcome-step");
  if (icon) {
    image = gtk_image_new_from_icon_name (icon);
    gtk_image_set_pixel_size (GTK_IMAGE (image), 72);
    gtk_widget_add_css_class (image, "obd-welcome-icon");
    gtk_box_append (GTK_BOX (box), image);
  }
  gtk_box_append (GTK_BOX (box), obd_label_new (title, "obd-welcome-title"));
  if (text)
    gtk_box_append (GTK_BOX (box), obd_label_new (text, "obd-welcome-text"));
  return box;
}

static GtkWidget *
scrolled (GtkWidget *child)
{
  GtkWidget *scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), vibeos_clamp_new (child, 600));
  gtk_widget_set_vexpand (scroller, TRUE);
  return scroller;
}

/* the units in one go */

static const struct {
  const char *name;
  ObdUnits    u;
} presets[] = {
  { N_("Metric: km/h, L/100 km, °C"), { OBD_UNITS_METRIC, OBD_CONS_L100KM, OBD_VOL_LITRES, OBD_PRES_KPA, OBD_FLOW_GS,
                                        OBD_TEMP_C, OBD_ACCEL_G, OBD_POWER_KW, OBD_TORQUE_NM } },
  { N_("Metric: km/h, km/L, °C"), { OBD_UNITS_METRIC, OBD_CONS_KML, OBD_VOL_LITRES, OBD_PRES_KPA, OBD_FLOW_GS,
                                    OBD_TEMP_C, OBD_ACCEL_G, OBD_POWER_KW, OBD_TORQUE_NM } },
  { N_("US: mph, mpg, °F"), { OBD_UNITS_IMPERIAL, OBD_CONS_MPG, OBD_VOL_GALLONS, OBD_PRES_PSI, OBD_FLOW_GS,
                              OBD_TEMP_F, OBD_ACCEL_G, OBD_POWER_HP, OBD_TORQUE_LBFT } },
  { N_("UK: mph, L/100 km, °C"), { OBD_UNITS_IMPERIAL, OBD_CONS_L100KM, OBD_VOL_LITRES, OBD_PRES_PSI, OBD_FLOW_GS,
                                   OBD_TEMP_C, OBD_ACCEL_G, OBD_POWER_HP, OBD_TORQUE_NM } },
};

static void
on_preset (GtkWidget *row, gpointer data)
{
  int i = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "obd-preset"));
  ObdUnits *u = obd_units_get ();
  char *currency = u->currency;

  *u = presets[i].u;
  u->currency = currency;
  if (i == 2 || i == 3) {
    g_free (u->currency);
    u->currency = g_strdup (i == 2 ? "$" : "£");
  }
  obd_store_save ();
  vibeos_settings_mark_only (row);
}

static GtkWidget *
units_step (void)
{
  GtkWidget *box = step_box ("obd-fa-gauge-high-symbolic", _("Units"), _("Each can be changed later in Settings."));
  GtkWidget *list = vibeos_card_list_new ();
  ObdUnits *u = obd_units_get ();

  for (guint i = 0; i < G_N_ELEMENTS (presets); i++) {
    GtkWidget *row = vibeos_list_row_new (_(presets[i].name), NULL);
    gboolean on = u->speed == presets[i].u.speed && u->consumption == presets[i].u.consumption
                  && u->temperature == presets[i].u.temperature;
    vibeos_settings_row_set_mark (row, vibeos_settings_mark_new (on));
    g_object_set_data (G_OBJECT (row), "obd-preset", GINT_TO_POINTER (i));
    g_signal_connect (row, "clicked", G_CALLBACK (on_preset), NULL);
    vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  }
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), NULL);
  {
    GtkWidget *row = vibeos_list_row_new (_("Currency"), u->currency);
    g_signal_connect (row, "clicked", G_CALLBACK (on_currency), NULL);
    vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  }
  gtk_box_append (GTK_BOX (box), list);
  return scrolled (box);
}

static void
on_car_row (GtkWidget *row, gpointer data)
{
  obd_push (obd_car_page_new (obd_store_car ()));
}

static void
on_link_row (GtkWidget *row, gpointer data)
{
  obd_push (obd_connection_new (obd_store_car ()));
}

static GtkWidget *
car_step (void)
{
  GtkWidget *box = step_box ("obd-fa-car-symbolic", _("Your car"),
                             _("Its fuel and engine size are for the fuel used; the adapter is how it connects."));
  GtkWidget *list = vibeos_card_list_new (), *row;

  row = vibeos_list_row_new (_("Car"), _("Name, make, fuel, engine"));
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-car-symbolic");
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_signal_connect (row, "clicked", G_CALLBACK (on_car_row), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  row = vibeos_list_row_new (_("Adapter"), _("Bluetooth, Bluetooth LE, Wi-Fi or USB"));
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-plug-symbolic");
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_signal_connect (row, "clicked", G_CALLBACK (on_link_row), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  gtk_box_append (GTK_BOX (box), list);
  return scrolled (box);
}

static void
welcome_free (Welcome *w)
{
  g_free (w);
}

GtkWidget *
obd_welcome_new (void)
{
  Welcome *w = g_new0 (Welcome, 1);
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *first, *buttons, *demo, *spacer;

  w->page = page;
  gtk_widget_add_css_class (page, "obd-welcome");
  /* a bar without a title: the window's own buttons, and About */
  {
    GtkWidget *bar = vibeos_top_bar_new ("");
    obd_add_menu (VIBEOS_TOP_BAR (bar), NULL, NULL);
    gtk_box_append (GTK_BOX (page), bar);
  }
  w->stack = gtk_stack_new ();
  gtk_stack_set_transition_duration (GTK_STACK (w->stack), 220);
  gtk_widget_set_vexpand (w->stack, TRUE);

  first = step_box ("vibeos.Obd2", _("OBD2"),
                    _("Reads what a car tells its own diagnostics: the engine's sensors live, as gauges and charts; "
                      "the trouble codes behind the check engine light, and clearing them; whether the car is ready "
                      "for an emissions test; fuel used and trips."));
  gtk_box_append (GTK_BOX (first),
                  obd_label_new (_("It needs an ELM327 adapter in the car's OBD-II socket, usually under the "
                                   "dashboard by the driver's knees: Bluetooth, Bluetooth LE, Wi-Fi or USB. Petrol "
                                   "cars from 2001 in Europe and 1996 in the US have the socket, diesels from "
                                   "2004."), "obd-welcome-text"));
  demo = obd_tonal_button_new (_("Try the demo car"));
  gtk_widget_set_halign (demo, GTK_ALIGN_CENTER);
  g_signal_connect (demo, "clicked", G_CALLBACK (on_demo), w);
  gtk_box_append (GTK_BOX (first), demo);
  gtk_stack_add_named (GTK_STACK (w->stack), scrolled (first), "0");
  gtk_stack_add_named (GTK_STACK (w->stack), units_step (), "1");
  gtk_stack_add_named (GTK_STACK (w->stack), car_step (), "2");
  gtk_box_append (GTK_BOX (page), w->stack);

  buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (buttons, "obd-welcome-buttons");
  w->back = vibeos_text_button_new (_("Back"));
  g_signal_connect (w->back, "clicked", G_CALLBACK (on_back), w);
  w->dots = obd_label_new ("", "obd-welcome-dots");
  gtk_label_set_wrap (GTK_LABEL (w->dots), FALSE);
  spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer, TRUE);
  w->next = obd_filled_button_new (_("Next"));
  g_signal_connect (w->next, "clicked", G_CALLBACK (on_next), w);
  gtk_box_append (GTK_BOX (buttons), w->back);
  gtk_box_append (GTK_BOX (buttons), w->dots);
  gtk_box_append (GTK_BOX (buttons), spacer);
  gtk_box_append (GTK_BOX (buttons), w->next);
  gtk_box_append (GTK_BOX (page), vibeos_clamp_new (buttons, 600));
  g_object_set_data_full (G_OBJECT (page), "obd-welcome", w, (GDestroyNotify) welcome_free);
  show_step (w);
  return page;
}
