/* The home screen: a grid of what the app does, and under it the connection: the car's protocol, VIN, ECU and
 * calibration, the adapter's and the car's state, and Connect (or the Demo), or Disconnect */
#include "obd-ui.h"

#include <glib/gi18n.h>

typedef struct {
  const char *key, *icon, *label;
  gboolean    car;            /* needs the car: dimmed while not connected */
  GtkWidget *(*open) (void);
} Tile;

static GtkWidget *live_list (void) { return obd_live_new (FALSE); }
static GtkWidget *live_all (void) { return obd_live_new (TRUE); }

static const Tile tiles[] = {
  { "dash", "obd-fa-gauge-high-symbolic", N_("Dashboard"), TRUE, obd_dash_new },
  { "live", "obd-fa-chart-line-symbolic", N_("Live data"), TRUE, live_list },
  { "all", "obd-fa-table-list-symbolic", N_("All sensors"), TRUE, live_all },
  { "codes", "obd-fa-triangle-exclamation-symbolic", N_("Trouble codes"), TRUE, obd_codes_new },
  { "freeze", "obd-fa-snowflake-symbolic", N_("Freeze frame"), TRUE, obd_freeze_new },
  { "tests", "obd-fa-list-check-symbolic", N_("Monitor tests"), TRUE, obd_tests_new },
  { "cars", "obd-fa-car-symbolic", N_("My cars"), FALSE, obd_cars_new },
  { "settings", "obd-fa-gear-symbolic", N_("Settings"), FALSE, obd_settings_new },
  { "stats", "obd-fa-gas-pump-symbolic", N_("Statistics"), FALSE, obd_stats_new },
  { "info", "obd-fa-microchip-symbolic", N_("ECU identifiers"), TRUE, obd_info_new },
  { "record", "obd-fa-floppy-disk-symbolic", N_("Data recording"), FALSE, obd_record_new },
  { "perf", "obd-fa-stopwatch-symbolic", N_("Acceleration tests"), TRUE, obd_perf_new },
  { "readiness", "obd-fa-smog-symbolic", N_("Emission tests"), TRUE, obd_readiness_new },
};

typedef struct {
  GtkWidget *page, *bar, *grid, *tiles[G_N_ELEMENTS (tiles)];
  GtkWidget *info, *rows[4], *adapter, *ecu, *buttons, *connect, *demo, *disconnect, *car;
} Home;

void
obd_open_page (const char *key)
{
  if (!g_strcmp0 (key, "connection")) {
    obd_push (obd_connection_new (obd_store_car ()));
    return;
  }
  if (key && g_str_has_prefix (key, "code:")) {
    obd_show_code (key + 5);
    return;
  }
  if (!g_strcmp0 (key, "terminal")) {
    obd_push (obd_terminal_new ());
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS (tiles); i++)
    if (!g_strcmp0 (key, tiles[i].key)) {
      obd_push (tiles[i].open ());
      return;
    }
}

static void
on_tile (GtkWidget *tile, gpointer data)
{
  const Tile *t = &tiles[GPOINTER_TO_UINT (data)];

  if (t->car && !obd_need_connection ())
    return;
  vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (obd->stack), t->open (), tile);
}

static GtkWidget *
tile_new (guint index)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *icon = gtk_image_new_from_icon_name (tiles[index].icon);
  GtkWidget *label = gtk_label_new (_(tiles[index].label));
  GtkWidget *tile;

  /* the icon in its circle: the image's own box, the circle's size (obd2.css) */
  gtk_widget_add_css_class (icon, "obd-tile-icon");
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 24);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 10);
  gtk_label_set_lines (GTK_LABEL (label), 2);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (label, "obd-tile-label");
  gtk_widget_add_css_class (label, "vibeos-label-large");
  gtk_box_append (GTK_BOX (box), icon);
  gtk_box_append (GTK_BOX (box), label);
  tile = vibeos_pressable_new (box);
  gtk_widget_set_size_request (tile, 96, -1);
  gtk_widget_add_css_class (tile, "obd-tile");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (tile), VIBEOS_RIPPLE_BOUNDED, 16);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tile), GTK_ACCESSIBLE_PROPERTY_LABEL, _(tiles[index].label), -1);
  g_signal_connect (tile, "clicked", G_CALLBACK (on_tile), GUINT_TO_POINTER (index));
  return tile;
}

static void
set_row (GtkWidget *row, const char *value)
{
  gtk_widget_set_visible (row, value != NULL);
  if (value)
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), value);
}

static void
on_info (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *page = data;
  Home *h = g_object_get_data (G_OBJECT (page), "obd-home");
  g_autoptr (ObdVehicleInfo) info = obd_session_read_info_finish (OBD_SESSION (source), result, NULL);

  if (h && info) {
    ObdEcuInfo *e = info->ecus->len ? info->ecus->pdata[0] : NULL;
    set_row (h->rows[1], info->vin);
    set_row (h->rows[2], e && e->name && *e->name ? e->name : NULL);
    set_row (h->rows[3], e && e->calibrations && e->calibrations[0] ? e->calibrations[0] : NULL);
  }
  g_object_unref (page);
}

static void
update (Home *h)
{
  ObdState state = obd_session_get_state (obd->session);
  gboolean connected = state == OBD_STATE_CONNECTED, busy = state != OBD_STATE_DISCONNECTED && !connected;
  ObdCar *car = obd_store_car ();
  g_autofree char *car_text = NULL;

  for (guint i = 0; i < G_N_ELEMENTS (tiles); i++)
    gtk_widget_set_opacity (h->tiles[i], tiles[i].car && !connected ? 0.45 : 1);
  if (connected)
    car_text = g_strdup_printf ("%s · %s", car->name,
                                obd_session_is_demo (obd->session) ? _("Demo")
                                                                   : obd_link_kind_name (car->connection.link.kind));
  else
    car_text = g_strdup (car->name);
  vibeos_list_row_set_title (VIBEOS_LIST_ROW (h->car), car_text);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (h->car), car->connection.link.name ? car->connection.link.name
                                                                                     : NULL);

  set_row (h->rows[0], connected ? obd_proto_name (obd_session_get_protocol (obd->session)) : NULL);
  if (!connected)
    for (int i = 1; i < 4; i++)
      set_row (h->rows[i], NULL);

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (h->adapter), state >= OBD_STATE_ADAPTER ? _("Connected")
                                                         : busy                       ? _("Connecting…")
                                                                                      : _("Disconnected"));
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (h->ecu), connected                 ? _("Connected")
                                                     : state == OBD_STATE_ECU ? _("Connecting…")
                                                                              : _("Disconnected"));
  if (state >= OBD_STATE_ADAPTER) {
    gtk_widget_add_css_class (h->adapter, "obd-on");
    gtk_widget_remove_css_class (h->adapter, "obd-off");
  } else {
    gtk_widget_add_css_class (h->adapter, "obd-off");
    gtk_widget_remove_css_class (h->adapter, "obd-on");
  }
  if (connected) {
    gtk_widget_add_css_class (h->ecu, "obd-on");
    gtk_widget_remove_css_class (h->ecu, "obd-off");
  } else {
    gtk_widget_add_css_class (h->ecu, "obd-off");
    gtk_widget_remove_css_class (h->ecu, "obd-on");
  }
  gtk_widget_set_visible (h->connect, !connected && !busy);
  gtk_widget_set_visible (h->demo, !connected && !busy);
  gtk_widget_set_visible (h->disconnect, connected || busy);
}

static void
on_state (ObdSession *session, GtkWidget *page)
{
  Home *h = g_object_get_data (G_OBJECT (page), "obd-home");

  update (h);
  if (obd_session_get_state (session) == OBD_STATE_CONNECTED)
    obd_session_read_info (session, NULL, on_info, g_object_ref (page));
}

static void
on_connect (GtkWidget *button, gpointer data)
{
  obd_connect (FALSE);
}

static void
on_demo (GtkWidget *button, gpointer data)
{
  obd_connect (TRUE);
}

static void
on_disconnect (GtkWidget *button, gpointer data)
{
  obd_session_disconnect (obd->session);
}

static void
on_car (GtkWidget *row, gpointer data)
{
  vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (obd->stack), obd_cars_new (), row);
}

static void
on_map (GtkWidget *page, Home *h)
{
  update (h);
}

static void
fill_menu (VibeosMenu *menu, gpointer data)
{
  vibeos_menu_append (menu, _("Settings"), (VibeosMenuAction) (void (*) (void)) obd_open_page, (gpointer) "settings");
}

GtkWidget *
obd_home_new (void)
{
  Home *h = g_new0 (Home, 1);
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *list, *clamp;
  VibeosTopBar *bar;
  static const char *const labels[] = { N_("OBD2 protocol"), N_("VIN"), N_("ECU name"), N_("Calibration ID") };

  /* as many columns as the window's width takes, 3 to 7: it follows the window as it is resized */
  h->grid = gtk_flow_box_new ();
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (h->grid), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (h->grid), 3);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (h->grid), 7);
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (h->grid), GTK_SELECTION_NONE);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (h->grid), 4);
  gtk_widget_add_css_class (h->grid, "obd-tiles");
  for (guint i = 0; i < G_N_ELEMENTS (tiles); i++) {
    h->tiles[i] = tile_new (i);
    gtk_flow_box_append (GTK_FLOW_BOX (h->grid), h->tiles[i]);
    /* the tile takes the focus itself, not the flow box's child around it */
    gtk_widget_set_focusable (gtk_widget_get_parent (h->tiles[i]), FALSE);
  }
  gtk_box_append (GTK_BOX (content), h->grid);

  list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 8);
  h->car = vibeos_list_row_new ("", NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (h->car), "obd-fa-car-symbolic");
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (h->car));
  g_signal_connect (h->car, "clicked", G_CALLBACK (on_car), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), h->car);
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), NULL);
  for (int i = 0; i < 4; i++) {
    h->rows[i] = vibeos_list_row_new (_(labels[i]), NULL);
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (h->rows[i]), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (list), h->rows[i]);
  }
  h->adapter = vibeos_list_row_new (_("Adapter"), NULL);
  h->ecu = vibeos_list_row_new (_("Car"), NULL);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (h->adapter), FALSE);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (h->ecu), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), h->adapter);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), h->ecu);
  gtk_box_append (GTK_BOX (content), list);

  h->buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (h->buttons, "obd-home-buttons");
  h->connect = obd_filled_button_new (_("Connect"));
  h->demo = obd_tonal_button_new (_("Demo"));
  h->disconnect = obd_tonal_button_new (_("Disconnect"));
  gtk_widget_set_hexpand (h->connect, TRUE);
  gtk_widget_set_hexpand (h->demo, TRUE);
  gtk_widget_set_hexpand (h->disconnect, TRUE);
  g_signal_connect (h->connect, "clicked", G_CALLBACK (on_connect), NULL);
  g_signal_connect (h->demo, "clicked", G_CALLBACK (on_demo), NULL);
  g_signal_connect (h->disconnect, "clicked", G_CALLBACK (on_disconnect), NULL);
  gtk_box_append (GTK_BOX (h->buttons), h->connect);
  gtk_box_append (GTK_BOX (h->buttons), h->demo);
  gtk_box_append (GTK_BOX (h->buttons), h->disconnect);
  gtk_box_append (GTK_BOX (content), h->buttons);

  clamp = vibeos_clamp_new (content, 840);
  h->page = obd_page_new (_("OBD2"), clamp, TRUE, &bar);
  vibeos_top_bar_set_back (bar, FALSE);
  obd_add_menu (bar, fill_menu, NULL);
  g_object_set_data_full (G_OBJECT (h->page), "obd-home", h, g_free);
  g_signal_connect_object (obd->session, "state-changed", G_CALLBACK (on_state), h->page, 0);
  g_signal_connect (h->page, "map", G_CALLBACK (on_map), h);
  update (h);
  return h->page;
}
