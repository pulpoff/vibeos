/* Connecting: the progress while it goes, why it did not; the connection's settings (the kind, the adapter, the
 * protocol, the adapter's mode, commands of one's own), the adapters to choose from, and the adapter's terminal */
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>


/* ---- the adapter's log, for the terminal ---- */

#define LOG_LINES 400

static GQueue log_lines = G_QUEUE_INIT;

static void
on_traffic (ObdSession *session, gboolean sent, const char *text, gpointer data)
{
  g_autofree char *clean = g_strdup (text);

  g_strdelimit (clean, "\r\n", ' ');
  g_strstrip (clean);
  g_queue_push_tail (&log_lines, g_strdup_printf ("%s %s", sent ? "»" : "«", clean));
  while (g_queue_get_length (&log_lines) > LOG_LINES)
    g_free (g_queue_pop_head (&log_lines));
}

/* ---- connecting ---- */

static VibeosDialog *progress;
static GtkWidget *progress_label;

static void
on_progress_state (ObdSession *session, gpointer data)
{
  ObdState state = obd_session_get_state (session);

  if (!progress)
    return;
  if (state == OBD_STATE_CONNECTED) {
    vibeos_dialog_respond (progress, VIBEOS_RESPONSE_OK);
    obd_toast (obd_session_is_demo (session) ? _("Connected to the demo car") : _("Connected"));
    g_debug ("connected");
    if (g_getenv ("OBD2_SHOT_PAGE"))
      obd_open_page (g_getenv ("OBD2_SHOT_PAGE"));
    return;
  }
  if (state == OBD_STATE_DISCONNECTED) {
    const char *why = obd_session_get_status (session);
    VibeosDialog *d;
    vibeos_dialog_respond (progress, VIBEOS_RESPONSE_OK);
    if (!why || !*why)
      return;
    d = vibeos_dialog_new (_("Could not connect"));
    vibeos_dialog_set_message (d, why);
    vibeos_dialog_add_button (d, _("OK"), VIBEOS_RESPONSE_OK);
    vibeos_dialog_present (d, obd->window);
    return;
  }
  gtk_label_set_text (GTK_LABEL (progress_label), obd_session_get_status (session));
}

static void
on_progress_response (VibeosDialog *dialog, int response, gpointer data)
{
  g_signal_handlers_disconnect_by_func (obd->session, on_progress_state, NULL);
  progress = NULL;
  progress_label = NULL;
  if (response == VIBEOS_RESPONSE_CANCEL && obd_session_get_state (obd->session) != OBD_STATE_CONNECTED)
    obd_session_disconnect (obd->session);
}

void
obd_connect (gboolean demo)
{
  static gboolean logging;
  ObdCar *car = obd_store_car ();
  ObdConnection c = car->connection;
  ObdCarSpec spec;
  GtkWidget *box, *spinner;

  if (!logging) {
    g_signal_connect (obd->session, "traffic", G_CALLBACK (on_traffic), NULL);
    logging = TRUE;
  }
  if (demo) {
    c = (ObdConnection) { .link = { .kind = OBD_LINK_DEMO }, .mode = OBD_ADAPTER_STANDARD };
  } else if ((c.link.kind == OBD_LINK_BLUETOOTH || c.link.kind == OBD_LINK_BLE || c.link.kind == OBD_LINK_USB)
             && !c.link.address) {
    obd_toast (_("Choose the adapter first"));
    obd_push (obd_connection_new (car));
    return;
  }
  obd_car_spec (car, &spec);
  obd_session_set_car (obd->session, &spec);
  obd_session_set_trip_always (obd->session, obd_store_get ()->stats_always);
  obd_session_connect (obd->session, &c);

  if (progress)
    return;
  progress = vibeos_dialog_new (demo ? _("Demo") : car->connection.link.name ? car->connection.link.name
                                                                              : obd_link_kind_name (c.link.kind));
  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  spinner = gtk_spinner_new ();
  gtk_spinner_start (GTK_SPINNER (spinner));
  gtk_widget_set_size_request (spinner, 32, 32);
  progress_label = obd_label_new (obd_session_get_status (obd->session), "vibeos-dialog-message");
  gtk_label_set_xalign (GTK_LABEL (progress_label), 0);
  gtk_widget_set_hexpand (progress_label, TRUE);
  gtk_box_append (GTK_BOX (box), spinner);
  gtk_box_append (GTK_BOX (box), progress_label);
  vibeos_dialog_set_content (progress, box);
  vibeos_dialog_add_button (progress, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  g_signal_connect (progress, "response", G_CALLBACK (on_progress_response), NULL);
  g_signal_connect (obd->session, "state-changed", G_CALLBACK (on_progress_state), NULL);
  vibeos_dialog_present (progress, obd->window);
  /* the session may be done already (a link that failed at once) */
  if (obd_session_get_state (obd->session) == OBD_STATE_DISCONNECTED)
    on_progress_state (obd->session, NULL);
}

/* ---- the connection's settings ---- */

typedef struct {
  ObdCar    *car;
  GtkWidget *page, *kind, *adapter, *speed, *protocol, *mode, *init;
} Conn;

static void
push_settings (GtkWidget *page)
{
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  obd_push (page);
}

static const char *const mode_names[] = { N_("Standard"), N_("Fast"), N_("Compatible") };
static const char *const mode_notes[] = {
  N_("One sensor a request; the adapter adapts its waits"),
  N_("Several sensors a request and the shortest waits: for the original adapters and good copies"),
  N_("Long waits and a pause between requests: for slow or picky copies"),
};
static const guint bauds[] = { 9600, 38400, 57600, 115200, 230400, 500000 };

static void
conn_update (Conn *c)
{
  ObdLinkTarget *t = &c->car->connection.link;
  g_autofree char *adapter = NULL, *speed = NULL;

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (c->kind), obd_link_kind_name (t->kind));
  switch (t->kind) {
  case OBD_LINK_WIFI:
    vibeos_list_row_set_title (VIBEOS_LIST_ROW (c->adapter), _("Address"));
    adapter = g_strdup_printf ("%s:%u", t->address ? t->address : OBD_WIFI_HOST, t->port ? t->port : OBD_WIFI_PORT);
    break;
  case OBD_LINK_USB:
    vibeos_list_row_set_title (VIBEOS_LIST_ROW (c->adapter), _("Port"));
    adapter = g_strdup (t->address ? t->address : _("Not chosen"));
    speed = g_strdup_printf (_("%u baud"), t->port ? t->port : OBD_USB_BAUD);
    break;
  default:
    vibeos_list_row_set_title (VIBEOS_LIST_ROW (c->adapter), _("Adapter"));
    adapter = t->address ? g_strdup_printf ("%s\n%s", t->name ? t->name : t->address, t->address)
                         : g_strdup (_("Not chosen"));
    break;
  }
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->adapter), adapter);
  gtk_widget_set_visible (c->speed, t->kind == OBD_LINK_USB);
  if (speed)
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (c->speed), speed);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->protocol), c->car->connection.protocol
                                                                ? obd_proto_name (c->car->connection.protocol)
                                                                : _("Automatic"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->mode), _(mode_names[c->car->connection.mode]));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->init), c->car->connection.init && *c->car->connection.init
                                                            ? c->car->connection.init : _("None"));
}

static void
on_kind_picked (GtkWidget *picker, guint index, gpointer data)
{
  Conn *c = data;
  ObdLinkKind kinds[] = { OBD_LINK_BLUETOOTH, OBD_LINK_BLE, OBD_LINK_WIFI, OBD_LINK_USB };
  ObdLinkTarget *t = &c->car->connection.link;

  if (t->kind != kinds[index]) {
    t->kind = kinds[index];
    g_clear_pointer (&t->address, g_free);
    g_clear_pointer (&t->name, g_free);
    t->port = 0;
  }
  obd_store_save ();
  conn_update (c);
}

static void
on_kind (GtkWidget *row, Conn *c)
{
  const char *labels[] = { obd_link_kind_name (OBD_LINK_BLUETOOTH), obd_link_kind_name (OBD_LINK_BLE),
                           obd_link_kind_name (OBD_LINK_WIFI), obd_link_kind_name (OBD_LINK_USB), NULL };
  int k = c->car->connection.link.kind;

  push_settings (vibeos_settings_picker_new (_("Connection type"), labels,
                                            k == OBD_LINK_BLE ? 1 : k == OBD_LINK_WIFI ? 2 : k == OBD_LINK_USB ? 3 : 0,
                                            on_kind_picked, c));
}

/* Bluetooth's devices */

typedef struct {
  Conn      *conn;
  GtkWidget *page, *list;
  guint      timer;
  gboolean   searching;
  char      *shown;          /* the addresses listed, to redo the list only when they change */
} Devices;

static void
on_device (GtkWidget *row, Devices *d)
{
  ObdLinkTarget *t = &d->conn->car->connection.link;

  t->kind = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "obd-kind"));
  g_free (t->address);
  t->address = g_strdup (g_object_get_data (G_OBJECT (row), "obd-address"));
  g_free (t->name);
  t->name = g_strdup (g_object_get_data (G_OBJECT (row), "obd-name"));
  obd_store_save ();
  conn_update (d->conn);
  obd_pop ();
}

static int
likely_first (gconstpointer a, gconstpointer b)
{
  const ObdLinkDevice *x = *(ObdLinkDevice **) a, *y = *(ObdLinkDevice **) b;
  if (x->likely != y->likely)
    return y->likely - x->likely;
  if (x->paired != y->paired)
    return y->paired - x->paired;
  return g_utf8_collate (x->name, y->name);
}

static gboolean
devices_refresh (gpointer data)
{
  Devices *d = data;
  g_autoptr (GPtrArray) all = obd_link_list_bluetooth ();
  g_autoptr (GString) shown = g_string_new (NULL);
  gboolean paired_group = FALSE, found_group = FALSE;

  g_ptr_array_sort (all, likely_first);
  for (guint i = 0; i < all->len; i++)
    g_string_append_printf (shown, "%s%d;", ((ObdLinkDevice *) all->pdata[i])->address,
                            ((ObdLinkDevice *) all->pdata[i])->paired);
  if (!g_strcmp0 (shown->str, d->shown))
    return G_SOURCE_CONTINUE;
  g_free (d->shown);
  d->shown = g_strdup (shown->str);
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (d->list));
  if (!all->len) {
    GtkWidget *row = vibeos_list_row_new (d->searching ? _("Searching…") : _("Bluetooth is off"),
                                          d->searching ? _("Switch the adapter on: plug it in, with the ignition on")
                                                       : _("Switch Bluetooth on in Settings"));
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (d->list), row);
  }
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 0; i < all->len; i++) {
      ObdLinkDevice *dev = all->pdata[i];
      GtkWidget *row;
      g_autofree char *summary = NULL;
      if (dev->paired != (pass == 0))
        continue;
      if (pass == 0 && !paired_group) {
        vibeos_card_list_add_group (VIBEOS_CARD_LIST (d->list), _("Paired"));
        paired_group = TRUE;
      } else if (pass == 1 && !found_group) {
        vibeos_card_list_add_group (VIBEOS_CARD_LIST (d->list), _("Found"));
        found_group = TRUE;
      }
      summary = g_strdup_printf ("%s · %s", dev->address, obd_link_kind_name (dev->kind));
      row = vibeos_list_row_new (dev->name, summary);
      vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), dev->kind == OBD_LINK_BLE ? "obd-fa-bluetooth-b-symbolic"
                                                                               : "obd-fa-bluetooth-b-symbolic");
      if (dev->likely)
        vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), _("Adapter"));
      g_object_set_data_full (G_OBJECT (row), "obd-address", g_strdup (dev->address), g_free);
      g_object_set_data_full (G_OBJECT (row), "obd-name", g_strdup (dev->name), g_free);
      g_object_set_data (G_OBJECT (row), "obd-kind", GINT_TO_POINTER (dev->kind));
      g_signal_connect (row, "clicked", G_CALLBACK (on_device), d);
      vibeos_card_list_append (VIBEOS_CARD_LIST (d->list), row);
    }
  return G_SOURCE_CONTINUE;
}

static void
on_devices_map (GtkWidget *page, Devices *d)
{
  d->searching = obd_link_discover (TRUE);
  g_clear_pointer (&d->shown, g_free);
  devices_refresh (d);
  d->timer = g_timeout_add_seconds (2, devices_refresh, d);
}

static void
on_devices_unmap (GtkWidget *page, Devices *d)
{
  g_clear_handle_id (&d->timer, g_source_remove);
  if (d->searching)
    obd_link_discover (FALSE);
  d->searching = FALSE;
}

static void
devices_free (Devices *d)
{
  g_clear_handle_id (&d->timer, g_source_remove);
  g_free (d->shown);
  g_free (d);
}

static GtkWidget *
devices_new (Conn *c)
{
  Devices *d = g_new0 (Devices, 1);
  GtkWidget *content;

  d->conn = c;
  d->page = vibeos_settings_page_new (_("Choose the adapter"), &content);
  vibeos_settings_note (content, _("Plug the adapter into the car's OBD-II socket (under the dashboard, by the "
                                   "driver's knees) and switch the ignition on. A Bluetooth adapter asks to be "
                                   "paired the first time, often with the PIN 1234 or 0000."));
  d->list = vibeos_card_list_new ();
  gtk_box_append (GTK_BOX (content), d->list);
  g_object_set_data_full (G_OBJECT (d->page), "obd-devices", d, (GDestroyNotify) devices_free);
  g_signal_connect (d->page, "map", G_CALLBACK (on_devices_map), d);
  g_signal_connect (d->page, "unmap", G_CALLBACK (on_devices_unmap), d);
  return d->page;
}

/* the serial ports */

static void
on_port (GtkWidget *row, Conn *c)
{
  ObdLinkTarget *t = &c->car->connection.link;

  g_free (t->address);
  t->address = g_strdup (g_object_get_data (G_OBJECT (row), "obd-address"));
  g_free (t->name);
  t->name = g_strdup (g_object_get_data (G_OBJECT (row), "obd-name"));
  obd_store_save ();
  conn_update (c);
  obd_pop ();
}

static GtkWidget *
ports_new (Conn *c)
{
  GtkWidget *content, *page = vibeos_settings_page_new (_("Port"), &content), *group;
  g_autoptr (GPtrArray) ports = obd_link_list_serial ();

  vibeos_settings_note (content, _("A USB adapter is a serial port. Reading it needs the user to be in the dialout "
                                   "group."));
  group = vibeos_settings_group (content, NULL);
  if (!ports->len) {
    GtkWidget *row = vibeos_list_row_new (_("No serial port"), _("Plug the adapter in, then open this again"));
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  }
  for (guint i = 0; i < ports->len; i++) {
    ObdLinkDevice *dev = ports->pdata[i];
    GtkWidget *row = vibeos_list_row_new (dev->name, dev->address);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-usb-symbolic");
    g_object_set_data_full (G_OBJECT (row), "obd-address", g_strdup (dev->address), g_free);
    g_object_set_data_full (G_OBJECT (row), "obd-name", g_strdup (dev->name), g_free);
    g_signal_connect (row, "clicked", G_CALLBACK (on_port), c);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  }
  return page;
}

/* Wi-Fi's address, and the commands of one's own: a dialog with fields */

typedef struct {
  Conn      *conn;
  GtkWidget *a, *b;
  int        what;
} Fields;

static void
on_fields (VibeosDialog *dialog, int response, Fields *f)
{
  ObdConnection *c = &f->conn->car->connection;

  if (response == VIBEOS_RESPONSE_OK) {
    const char *a = gtk_editable_get_text (GTK_EDITABLE (f->a));
    if (f->what == 0) {
      const char *b = gtk_editable_get_text (GTK_EDITABLE (f->b));
      guint64 port = g_ascii_strtoull (b, NULL, 10);
      g_free (c->link.address);
      c->link.address = g_strdup (*a ? a : OBD_WIFI_HOST);
      c->link.port = port > 0 && port < 65536 ? port : OBD_WIFI_PORT;
      g_free (c->link.name);
      c->link.name = g_strdup_printf ("%s:%u", c->link.address, c->link.port);
    } else {
      g_free (c->init);
      c->init = *a ? g_ascii_strup (a, -1) : NULL;
    }
    obd_store_save ();
    conn_update (f->conn);
  }
  g_free (f);
}

static GtkWidget *
entry_new (const char *text, const char *hint)
{
  GtkWidget *entry = gtk_entry_new ();
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), text ? text : "");
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), hint);
  gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  return entry;
}

static void
on_adapter (GtkWidget *row, Conn *c)
{
  ObdLinkTarget *t = &c->car->connection.link;

  if (t->kind == OBD_LINK_WIFI) {
    Fields *f = g_new0 (Fields, 1);
    VibeosDialog *d = vibeos_dialog_new (_("Wi-Fi adapter"));
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
    g_autofree char *port = g_strdup_printf ("%u", t->port ? t->port : OBD_WIFI_PORT);
    f->conn = c;
    f->a = entry_new (t->address ? t->address : OBD_WIFI_HOST, _("Address"));
    f->b = entry_new (port, _("Port"));
    gtk_entry_set_input_purpose (GTK_ENTRY (f->b), GTK_INPUT_PURPOSE_DIGITS);
    gtk_box_append (GTK_BOX (box), obd_label_new (_("Join the adapter's Wi-Fi network first. Most adapters are at "
                                                    "192.168.0.10, port 35000."), "vibeos-dialog-message"));
    gtk_box_append (GTK_BOX (box), f->a);
    gtk_box_append (GTK_BOX (box), f->b);
    vibeos_dialog_set_content (d, box);
    vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
    vibeos_dialog_add_button (d, _("Save"), VIBEOS_RESPONSE_OK);
    g_signal_connect (d, "response", G_CALLBACK (on_fields), f);
    vibeos_dialog_present (d, obd->window);
  } else if (t->kind == OBD_LINK_USB) {
    push_settings (ports_new (c));
  } else {
    push_settings (devices_new (c));
  }
}

static void
on_speed_picked (GtkWidget *picker, guint index, gpointer data)
{
  Conn *c = data;
  c->car->connection.link.port = bauds[index];
  obd_store_save ();
  conn_update (c);
}

static void
on_speed (GtkWidget *row, Conn *c)
{
  g_autoptr (GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
  guint now = c->car->connection.link.port ? c->car->connection.link.port : OBD_USB_BAUD, selected = 1;

  for (guint i = 0; i < G_N_ELEMENTS (bauds); i++) {
    g_ptr_array_add (labels, g_strdup_printf (_("%u baud"), bauds[i]));
    if (bauds[i] == now)
      selected = i;
  }
  g_ptr_array_add (labels, NULL);
  push_settings (vibeos_settings_picker_new (_("Baud rate"), (const char *const *) labels->pdata, selected,
                                            on_speed_picked, c));
}

static void
on_protocol_picked (GtkWidget *picker, guint index, gpointer data)
{
  Conn *c = data;
  c->car->connection.protocol = index;
  obd_store_save ();
  conn_update (c);
}

static void
on_protocol (GtkWidget *row, Conn *c)
{
  /* the OBD-II buses; J1939 (trucks) and the user's own CAN are not */
  const char *labels[OBD_PROTO_CAN_29_250 + 2];

  labels[0] = _("Automatic");
  for (int p = 1; p <= OBD_PROTO_CAN_29_250; p++)
    labels[p] = obd_proto_name (p);
  labels[OBD_PROTO_CAN_29_250 + 1] = NULL;
  push_settings (vibeos_settings_picker_new (_("Protocol"), labels, c->car->connection.protocol,
                                            on_protocol_picked, c));
}

static void
on_mode_picked (GtkWidget *picker, guint index, gpointer data)
{
  Conn *c = data;
  c->car->connection.mode = index;
  obd_store_save ();
  conn_update (c);
}

static void
on_mode (GtkWidget *row, Conn *c)
{
  char *labels[4] = { NULL };

  for (int i = 0; i < 3; i++)
    labels[i] = g_strdup_printf ("%s — %s", _(mode_names[i]), _(mode_notes[i]));
  push_settings (vibeos_settings_picker_new (_("Adapter mode"), (const char *const *) labels, c->car->connection.mode,
                                            on_mode_picked, c));
  for (int i = 0; i < 3; i++)
    g_free (labels[i]);
}

static void
on_init (GtkWidget *row, Conn *c)
{
  Fields *f = g_new0 (Fields, 1);
  VibeosDialog *d = vibeos_dialog_new (_("Commands after connecting"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);

  f->conn = c;
  f->what = 1;
  f->a = entry_new (c->car->connection.init, "ATSH7E0; ATCRA7E8");
  gtk_box_append (GTK_BOX (box), obd_label_new (_("Sent to the adapter after its usual setup, with ; between them. "
                                                  "For those who know their adapter."), "vibeos-dialog-message"));
  gtk_box_append (GTK_BOX (box), f->a);
  vibeos_dialog_set_content (d, box);
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Save"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_fields), f);
  vibeos_dialog_present (d, obd->window);
}

static void
on_terminal (GtkWidget *row, gpointer data)
{
  obd_push (obd_terminal_new ());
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
obd_connection_new (ObdCar *car)
{
  Conn *c = g_new0 (Conn, 1);
  GtkWidget *content, *group;

  c->car = car;
  c->page = vibeos_settings_page_new (_("Connection"), &content);
  g_signal_connect (vibeos_settings_page_get_bar (c->page), "back", G_CALLBACK (obd_pop), NULL);
  group = vibeos_settings_group (content, _("Adapter"));
  c->kind = row_new (group, "obd-fa-plug-symbolic", _("Connection type"), G_CALLBACK (on_kind), c);
  c->adapter = row_new (group, "obd-fa-bluetooth-b-symbolic", _("Adapter"), G_CALLBACK (on_adapter), c);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (c->adapter));
  c->speed = row_new (group, NULL, _("Baud rate"), G_CALLBACK (on_speed), c);
  group = vibeos_settings_group (content, _("Car"));
  c->protocol = row_new (group, NULL, _("Protocol"), G_CALLBACK (on_protocol), c);
  c->mode = row_new (group, NULL, _("Adapter mode"), G_CALLBACK (on_mode), c);
  c->init = row_new (group, NULL, _("Commands after connecting"), G_CALLBACK (on_init), c);
  group = vibeos_settings_group (content, NULL);
  row_new (group, "obd-fa-terminal-symbolic", _("Terminal"), G_CALLBACK (on_terminal), NULL);
  vibeos_settings_footnote (content, _("The protocol is the car's bus. Automatic finds it; a car set to the wrong one "
                                       "does not answer."));
  g_object_set_data_full (G_OBJECT (c->page), "obd-conn", c, g_free);
  conn_update (c);
  return c->page;
}

/* ---- the terminal ---- */

typedef struct {
  GtkWidget *view, *entry, *scroller;
  GtkTextBuffer *buffer;
  GCancellable *cancel;
} Term;

static void
term_scroll_end (Term *t)
{
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (t->buffer, &end);
  gtk_text_view_scroll_to_iter (GTK_TEXT_VIEW (t->view), &end, 0, FALSE, 0, 1);
}

static void
term_add (Term *t, const char *line)
{
  GtkTextIter end;
  gtk_text_buffer_get_end_iter (t->buffer, &end);
  gtk_text_buffer_insert (t->buffer, &end, line, -1);
  gtk_text_buffer_insert (t->buffer, &end, "\n", -1);
}

static void
on_term_traffic (ObdSession *session, gboolean sent, const char *text, GtkWidget *page)
{
  Term *t = g_object_get_data (G_OBJECT (page), "obd-term");
  g_autofree char *clean = g_strdup (text);

  g_strdelimit (clean, "\r\n", ' ');
  g_strstrip (clean);
  {
    g_autofree char *line = g_strdup_printf ("%s %s", sent ? "»" : "«", clean);
    term_add (t, line);
  }
  term_scroll_end (t);
}

static void
on_sent (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *reply = obd_session_send_raw_finish (OBD_SESSION (source), result, &error);

  if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    obd_toast (error->message);
}

static void
on_send (GtkWidget *widget, GtkWidget *page)
{
  Term *t = g_object_get_data (G_OBJECT (page), "obd-term");
  const char *text = gtk_editable_get_text (GTK_EDITABLE (t->entry));

  if (!*text)
    return;
  if (!obd_connected ()) {
    obd_toast (_("Not connected"));
    return;
  }
  obd_session_send_raw (obd->session, text, t->cancel, on_sent, NULL);
  gtk_editable_set_text (GTK_EDITABLE (t->entry), "");
}

static void
term_free (Term *t)
{
  g_cancellable_cancel (t->cancel);
  g_object_unref (t->cancel);
  g_free (t);
}

GtkWidget *
obd_terminal_new (void)
{
  Term *t = g_new0 (Term, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *send, *page;
  VibeosTopBar *bar;

  t->cancel = g_cancellable_new ();
  t->view = gtk_text_view_new ();
  t->buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (t->view));
  gtk_text_view_set_editable (GTK_TEXT_VIEW (t->view), FALSE);
  gtk_text_view_set_monospace (GTK_TEXT_VIEW (t->view), TRUE);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (t->view), GTK_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (t->view, "obd-terminal");
  for (GList *l = log_lines.head; l; l = l->next)
    term_add (t, l->data);
  t->scroller = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (t->scroller), t->view);
  gtk_widget_set_vexpand (t->scroller, TRUE);
  obd_copyable_log (t->scroller, t->view);
  gtk_box_append (GTK_BOX (box), t->scroller);
  t->entry = entry_new (NULL, _("A command, as ATRV or 0100"));
  /* the terminal's command line is part of the raw adapter traffic (as its log, 13sp monospace): not libvibeos's
   * 18sp field, whose size cut the hint off on a phone beside Send */
  gtk_widget_remove_css_class (t->entry, "vibeos-entry");
  gtk_widget_set_hexpand (t->entry, TRUE);
  send = obd_filled_button_new (_("Send"));
  gtk_widget_add_css_class (row, "obd-terminal-row");
  gtk_box_append (GTK_BOX (row), t->entry);
  gtk_box_append (GTK_BOX (row), send);
  gtk_box_append (GTK_BOX (box), row);
  page = obd_page_new (_("Terminal"), box, FALSE, &bar);
  g_object_set_data_full (G_OBJECT (page), "obd-term", t, (GDestroyNotify) term_free);
  g_signal_connect (send, "clicked", G_CALLBACK (on_send), page);
  g_signal_connect (t->entry, "activate", G_CALLBACK (on_send), page);
  g_signal_connect_object (obd->session, "traffic", G_CALLBACK (on_term_traffic), page, 0);
  g_signal_connect_swapped (t->view, "map", G_CALLBACK (term_scroll_end), t);
  return page;
}
