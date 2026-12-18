/* My cars: each with its name, make, fuel, engine and prices, and the adapter and settings it connects with; the
 * one in use is the one connected to */
#include "obd-ui.h"

#include <glib/gi18n.h>

/* makes, for the car's name; every car with OBD-II or EOBD reads the same with any of them */
static const char *const makes[] = {
  "Acura", "Alfa Romeo", "Audi", "BMW", "Buick", "BYD", "Cadillac", "Chevrolet", "Chrysler", "Citroën", "Cupra",
  "Dacia", "Daewoo", "Daihatsu", "Dodge", "DS", "Fiat", "Ford", "Genesis", "GMC", "Great Wall", "Haval", "Honda",
  "Hyundai", "Infiniti", "Isuzu", "Jaguar", "Jeep", "Kia", "Lada", "Lancia", "Land Rover", "Lexus", "Lincoln",
  "Mazda", "Mercedes-Benz", "MG", "Mini", "Mitsubishi", "Nissan", "Opel", "Peugeot", "Porsche", "Ram", "Renault",
  "Rover", "Saab", "SEAT", "Škoda", "Smart", "SsangYong", "Subaru", "Suzuki", "Tesla", "Toyota", "Vauxhall",
  "Volkswagen", "Volvo", NULL
};

static const char *
fuel_name (ObdFuel fuel)
{
  static const char *const names[] = { N_("Petrol"), N_("Diesel"), N_("Electric"), N_("Ethanol"), N_("Methanol"),
                                       N_("LPG"), N_("CNG (methane)"), N_("Flex fuel"), N_("Hybrid") };
  return _(names[fuel]);
}

typedef struct {
  char      *id;
  GtkWidget *page, *name, *make, *fuel, *engine, *cylinders, *price, *energy, *connection, *use;
} CarPage;

static ObdCar *
car_of (CarPage *c)
{
  return obd_store_find_car (c->id);
}

static void
car_update (CarPage *c)
{
  ObdCar *car = car_of (c);
  ObdUnits *u = obd_units_get ();
  g_autofree char *engine = NULL, *cyl = NULL, *price = NULL, *energy = NULL, *link = NULL;

  if (!car)
    return;
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->name), car->name);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->make), car->brand && *car->brand ? car->brand : _("Any"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->fuel), fuel_name (car->fuel));
  engine = car->displacement > 0 ? g_strdup_printf ("%.1f L", car->displacement) : g_strdup (_("Not set"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->engine), engine);
  cyl = car->cylinders > 0 ? g_strdup_printf ("%d", car->cylinders) : g_strdup (_("Not set"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->cylinders), cyl);
  price = car->fuel_price > 0
            ? g_strdup_printf ("%.2f %s / %s", car->fuel_price * (u->volume == OBD_VOL_GALLONS ? 3.785411784 : 1),
                               u->currency, car->fuel == OBD_FUEL_METHANE ? "kg"
                                                                          : obd_units_symbol (u, OBD_Q_VOLUME))
            : g_strdup (_("Not set"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->price), price);
  energy = car->energy_price > 0 ? g_strdup_printf ("%.2f %s / kWh", car->energy_price, u->currency)
                                 : g_strdup (_("Not set"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->energy), energy);
  gtk_widget_set_visible (c->energy, car->fuel == OBD_FUEL_ELECTRIC || car->fuel == OBD_FUEL_HYBRID);
  gtk_widget_set_visible (c->price, car->fuel != OBD_FUEL_ELECTRIC);
  link = car->connection.link.name ? g_strdup_printf ("%s · %s", obd_link_kind_name (car->connection.link.kind),
                                                      car->connection.link.name)
                                   : g_strdup (obd_link_kind_name (car->connection.link.kind));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->connection), link);
  gtk_widget_set_visible (c->use, g_strcmp0 (obd_store_get ()->current, car->id) != 0);
}

/* a value typed: the name, the engine, the prices */

typedef struct {
  CarPage   *c;
  GtkWidget *entry;
  int        what;
} Field;

enum { F_NAME, F_ENGINE, F_CYLINDERS, F_PRICE, F_ENERGY };

static void
on_field (VibeosDialog *d, int response, Field *f)
{
  ObdCar *car = car_of (f->c);
  const char *text = gtk_editable_get_text (GTK_EDITABLE (f->entry));
  g_autofree char *dot = g_strdelimit (g_strdup (text), ",", '.');
  double v = g_ascii_strtod (dot, NULL);

  if (response == VIBEOS_RESPONSE_OK && car) {
    switch (f->what) {
    case F_NAME: {
      g_autofree char *name = g_strstrip (g_strdup (text));
      if (*name) {
        g_free (car->name);
        car->name = g_steal_pointer (&name);
      }
      break;
    }
    case F_ENGINE:
      car->displacement = CLAMP (v, 0, 20);
      break;
    case F_CYLINDERS:
      car->cylinders = CLAMP ((int) v, 0, 16);
      break;
    case F_PRICE:
      car->fuel_price = MAX (v, 0) / (obd_units_get ()->volume == OBD_VOL_GALLONS && car->fuel != OBD_FUEL_METHANE
                                        ? 3.785411784 : 1);
      break;
    default:
      car->energy_price = MAX (v, 0);
      break;
    }
    obd_store_save ();
    car_update (f->c);
    if (!g_strcmp0 (obd_store_get ()->current, car->id)) {
      ObdCarSpec spec;
      obd_car_spec (car, &spec);
      obd_session_set_car (obd->session, &spec);
    }
  }
  g_free (f);
}

static void
ask (CarPage *c, int what, const char *title, const char *note, const char *value, gboolean number)
{
  Field *f = g_new0 (Field, 1);
  VibeosDialog *d = vibeos_dialog_new (title);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);

  f->c = c;
  f->what = what;
  f->entry = gtk_entry_new ();
  gtk_widget_add_css_class (f->entry, "vibeos-entry");
  gtk_editable_set_text (GTK_EDITABLE (f->entry), value ? value : "");
  gtk_accessible_update_property (GTK_ACCESSIBLE (f->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  if (number)
    gtk_entry_set_input_purpose (GTK_ENTRY (f->entry), GTK_INPUT_PURPOSE_NUMBER);
  gtk_entry_set_activates_default (GTK_ENTRY (f->entry), TRUE);
  if (note)
    gtk_box_append (GTK_BOX (box), obd_label_new (note, "vibeos-dialog-message"));
  gtk_box_append (GTK_BOX (box), f->entry);
  vibeos_dialog_set_content (d, box);
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Save"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_field), f);
  vibeos_dialog_present (d, obd->window);
}

static void
on_name (GtkWidget *row, CarPage *c)
{
  ask (c, F_NAME, _("Name"), NULL, car_of (c)->name, FALSE);
}

static void
on_engine (GtkWidget *row, CarPage *c)
{
  g_autofree char *v = g_strdup_printf ("%.1f", car_of (c)->displacement);
  ask (c, F_ENGINE, _("Engine size, litres"),
       _("Worked out from the air flow, the fuel used needs it when the car reports no mass air flow."), v, TRUE);
}

static void
on_cylinders (GtkWidget *row, CarPage *c)
{
  g_autofree char *v = g_strdup_printf ("%d", car_of (c)->cylinders);
  ask (c, F_CYLINDERS, _("Cylinders"), NULL, v, TRUE);
}

static void
on_price (GtkWidget *row, CarPage *c)
{
  ObdCar *car = car_of (c);
  g_autofree char *v = g_strdup_printf ("%.2f", car->fuel_price * (obd_units_get ()->volume == OBD_VOL_GALLONS
                                                                   && car->fuel != OBD_FUEL_METHANE ? 3.785411784 : 1));
  ask (c, F_PRICE, _("Fuel price"), _("For the trips' costs, in the currency of Settings."), v, TRUE);
}

static void
on_energy (GtkWidget *row, CarPage *c)
{
  g_autofree char *v = g_strdup_printf ("%.2f", car_of (c)->energy_price);
  ask (c, F_ENERGY, _("Electricity price, per kWh"), NULL, v, TRUE);
}

static void
push_settings (GtkWidget *page)
{
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  obd_push (page);
}

static void
on_make_picked (GtkWidget *picker, guint index, gpointer data)
{
  CarPage *c = data;
  ObdCar *car = car_of (c);

  g_free (car->brand);
  car->brand = g_strdup (index ? makes[index - 1] : "");
  obd_store_save ();
  car_update (c);
  obd_pop ();
}

static void
on_make (GtkWidget *row, CarPage *c)
{
  ObdCar *car = car_of (c);
  g_autoptr (GPtrArray) labels = g_ptr_array_new ();
  guint selected = 0;

  g_ptr_array_add (labels, (gpointer) _("Any (OBD-II / EOBD)"));
  for (int i = 0; makes[i]; i++) {
    g_ptr_array_add (labels, (gpointer) makes[i]);
    if (!g_strcmp0 (car->brand, makes[i]))
      selected = i + 1;
  }
  g_ptr_array_add (labels, NULL);
  push_settings (vibeos_settings_picker_new (_("Make"), (const char *const *) labels->pdata, selected,
                                            on_make_picked, c));
}

static void
on_fuel_picked (GtkWidget *picker, guint index, gpointer data)
{
  CarPage *c = data;
  ObdCar *car = car_of (c);
  ObdCarSpec spec;

  car->fuel = index;
  obd_store_save ();
  car_update (c);
  if (!g_strcmp0 (obd_store_get ()->current, car->id)) {
    obd_car_spec (car, &spec);
    obd_session_set_car (obd->session, &spec);
  }
}

static void
on_fuel (GtkWidget *row, CarPage *c)
{
  const char *labels[OBD_N_FUELS + 1];

  for (int i = 0; i < OBD_N_FUELS; i++)
    labels[i] = fuel_name (i);
  labels[OBD_N_FUELS] = NULL;
  push_settings (vibeos_settings_picker_new (_("Fuel"), labels, car_of (c)->fuel, on_fuel_picked, c));
}

static void
on_connection (GtkWidget *row, CarPage *c)
{
  obd_push (obd_connection_new (car_of (c)));
}

static void
on_use (GtkWidget *row, CarPage *c)
{
  ObdStore *store = obd_store_get ();
  ObdCarSpec spec;

  if (obd_session_get_state (obd->session) != OBD_STATE_DISCONNECTED) {
    obd_save_trip ();
    obd_session_disconnect (obd->session);
  }
  g_free (store->current);
  store->current = g_strdup (c->id);
  obd_store_save ();
  obd_car_spec (car_of (c), &spec);
  obd_session_set_car (obd->session, &spec);
  obd_session_reset_trip (obd->session);
  car_update (c);
  obd_toast (_("This car is in use"));
}

static void
on_delete_response (VibeosDialog *d, int response, CarPage *c)
{
  if (response != VIBEOS_RESPONSE_OK)
    return;
  if (!g_strcmp0 (obd_store_get ()->current, c->id) && obd_session_get_state (obd->session) != OBD_STATE_DISCONNECTED)
    obd_session_disconnect (obd->session);
  obd_store_remove_car (c->id);
  obd_store_save ();
  obd_pop ();
}

static void
on_delete (GtkWidget *row, CarPage *c)
{
  VibeosDialog *d = vibeos_dialog_new (_("Delete this car?"));

  vibeos_dialog_set_message (d, _("Its settings, dashboard and trips are deleted."));
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Delete"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_delete_response), c);
  vibeos_dialog_present (d, obd->window);
}

static void
car_page_free (CarPage *c)
{
  g_free (c->id);
  g_free (c);
}

static GtkWidget *
row_new (GtkWidget *group, const char *icon, const char *title, GCallback cb, gpointer data)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);

  if (icon)
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), icon);
  g_signal_connect (row, "clicked", cb, data);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

GtkWidget *
obd_car_page_new (ObdCar *car)
{
  CarPage *c = g_new0 (CarPage, 1);
  GtkWidget *content, *group;

  c->id = g_strdup (car->id);
  c->page = vibeos_settings_page_new (_("Car"), &content);
  g_signal_connect (vibeos_settings_page_get_bar (c->page), "back", G_CALLBACK (obd_pop), NULL);
  group = vibeos_settings_group (content, NULL);
  c->name = row_new (group, "obd-fa-car-symbolic", _("Name"), G_CALLBACK (on_name), c);
  c->make = row_new (group, NULL, _("Make"), G_CALLBACK (on_make), c);
  c->fuel = row_new (group, "obd-fa-gas-pump-symbolic", _("Fuel"), G_CALLBACK (on_fuel), c);
  c->engine = row_new (group, NULL, _("Engine size"), G_CALLBACK (on_engine), c);
  c->cylinders = row_new (group, NULL, _("Cylinders"), G_CALLBACK (on_cylinders), c);
  group = vibeos_settings_group (content, _("Costs"));
  c->price = row_new (group, NULL, _("Fuel price"), G_CALLBACK (on_price), c);
  c->energy = row_new (group, NULL, _("Electricity price"), G_CALLBACK (on_energy), c);
  group = vibeos_settings_group (content, _("Adapter"));
  c->connection = row_new (group, "obd-fa-plug-symbolic", _("Connection"), G_CALLBACK (on_connection), c);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (c->connection));
  group = vibeos_settings_group (content, NULL);
  c->use = row_new (group, "obd-fa-check-symbolic", _("Use this car"), G_CALLBACK (on_use), c);
  row_new (group, "obd-fa-trash-can-symbolic", _("Delete this car"), G_CALLBACK (on_delete), c);
  vibeos_settings_footnote (content, _("The make names the car. Every car with OBD-II or EOBD answers the same "
                                       "standard questions, whatever its make; its maker's own sensors are not "
                                       "read."));
  g_object_set_data_full (G_OBJECT (c->page), "obd-car", c, (GDestroyNotify) car_page_free);
  g_signal_connect_swapped (c->page, "map", G_CALLBACK (car_update), c);
  car_update (c);
  return c->page;
}

/* ---- the list ---- */

typedef struct {
  GtkWidget *page, *list;
} Cars;

static void
on_car (GtkWidget *row, gpointer data)
{
  ObdCar *car = obd_store_find_car (g_object_get_data (G_OBJECT (row), "obd-id"));
  if (car)
    vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (obd->stack), obd_car_page_new (car), row);
}

static void
cars_fill (Cars *c)
{
  ObdStore *store = obd_store_get ();

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (c->list));
  for (guint i = 0; i < store->cars->len; i++) {
    ObdCar *car = store->cars->pdata[i];
    gboolean current = !g_strcmp0 (store->current, car->id);
    g_autofree char *summary = g_strdup_printf ("%s · %s%s%s", car->brand && *car->brand ? car->brand : _("Any make"),
                                                fuel_name (car->fuel), current ? " · " : "", current ? _("In use") : "");
    GtkWidget *row = vibeos_list_row_new (car->name, summary);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-car-symbolic");
    vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
    g_object_set_data_full (G_OBJECT (row), "obd-id", g_strdup (car->id), g_free);
    g_signal_connect (row, "clicked", G_CALLBACK (on_car), NULL);
    vibeos_card_list_append (VIBEOS_CARD_LIST (c->list), row);
  }
}

static void
on_add (GtkWidget *button, Cars *c)
{
  ObdStore *store = obd_store_get ();
  g_autofree char *name = g_strdup_printf (_("Car %u"), store->cars->len + 1);
  ObdCar *car = obd_car_new (name);

  g_ptr_array_add (store->cars, car);
  obd_store_save ();
  cars_fill (c);
  obd_push (obd_car_page_new (car));
}

GtkWidget *
obd_cars_new (void)
{
  Cars *c = g_new0 (Cars, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  VibeosTopBar *bar;

  c->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (c->list), 8, 16);
  gtk_box_append (GTK_BOX (box), c->list);
  c->page = obd_page_new (_("My cars"), vibeos_clamp_new (box, 900), TRUE, &bar);
  obd_add_action (bar, "obd-fa-plus-symbolic", _("Add a car"), G_CALLBACK (on_add), c);
  obd_add_menu (bar, NULL, NULL);
  g_object_set_data_full (G_OBJECT (c->page), "obd-cars", c, g_free);
  g_signal_connect_swapped (c->page, "map", G_CALLBACK (cars_fill), c);
  obd_store_car ();
  cars_fill (c);
  return c->page;
}
