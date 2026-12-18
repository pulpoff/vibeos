/* vibeos-car-app: Car's window on the phone (app id vibeos.Car, "Car" in the launcher). The connection itself is the
 * car service's (vibeos-car --service, vibeos.Car.Link on the session bus, car-bus.h); this window shows it and asks
 * it for things:
 *
 *   - what is happening: no car, connecting, the car connected (its make and model), and why the last connection
 *     ended when that is something to tell (the car refused the phone's certificate, the link was lost...);
 *   - "Connect to car by USB", on while the phone waits for a car's cable (off, and why, while the phone cannot);
 *   - "Save connection log": the log a report needs, with no serial numbers, places or phone numbers in it;
 *   - which cars are known to accept a phone without Google's certificate.
 *
 * Material 3 as the other VibeOS apps are: libvibeos's settings page, cards and rows. */
#include <gio/gio.h>
#include <glib/gi18n.h>
#include <gtk/gtk.h>
#include <locale.h>
#include <string.h>
#include <vibeos.h>

#define APP_ID "vibeos.Car"
#define LINK_NAME "vibeos.Car.Link"
#define LINK_PATH "/vibeos/Car"
#define LINK_IFACE "vibeos.Car"

typedef struct {
    GtkApplication *app;
    GtkWidget *win;
    GtkWidget *snackbar;
    GDBusProxy *link;              /* the car service, NULL while it is not there */
    GtkWidget *status_row, *message_row;
    GtkWidget *usb_row, *usb_switch;
    gboolean syncing;              /* the switch set from the service, not by a tap */
} CarApp;

/* the last connection's end on a card of libvibeos's list's shape (its corners 20 dp), its title libvibeos's heading
 * (title-medium: 16 sp, medium), its text the body's 14 sp */
static const char CSS[] =
    ".car-message { color: @vibeos_on_error_container; background-color: @vibeos_error_container; "
    "  border-radius: 20dp; padding: 16dp; margin: 8dp 16dp 0 16dp; }"
    ".car-message-title { font-size: 16sp; font-weight: 500; }";

/* ---- what the service says ---- */

static char *
link_string (CarApp *c, const char *name)
{
    if (!c->link)
        return NULL;
    g_autoptr (GVariant) v = g_dbus_proxy_get_cached_property (c->link, name);
    return v && g_variant_is_of_type (v, G_VARIANT_TYPE_STRING) ? g_variant_dup_string (v, NULL) : NULL;
}

static gboolean
link_bool (CarApp *c, const char *name)
{
    if (!c->link)
        return FALSE;
    g_autoptr (GVariant) v = g_dbus_proxy_get_cached_property (c->link, name);
    return v && g_variant_is_of_type (v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean (v);
}

static void
show_state (CarApp *c)
{
    g_autofree char *state = link_string (c, "State");
    g_autofree char *name = link_string (c, "CarName");
    g_autofree char *message = link_string (c, "Message");
    const char *title, *summary = NULL, *icon = "car-car-symbolic";
    g_autofree char *connected = NULL;

    if (!c->link || !state) {
        title = _("Car is not running");
        summary = _("It starts by itself when the phone is connected to a car.");
    } else if (!strcmp (state, "running")) {
        connected = name && *name ? g_strdup_printf (_("Connected to %s"), name) : g_strdup (_("Connected to the car"));
        title = connected;
        summary = _("The car's screen shows VibeOS.");
        icon = "car-circle-check-symbolic";
    } else if (!strcmp (state, "connecting")) {
        title = _("Connecting to the car…");
    } else if (!strcmp (state, "waiting")) {
        title = _("Waiting for a car");
        summary = _("Connect the phone to the car.");
    } else {
        title = _("Not connected");
        summary = _("No car is connected.");
    }
    vibeos_list_row_set_title (VIBEOS_LIST_ROW (c->status_row), title);
    vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->status_row), summary);
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (c->status_row), icon);

    /* why the last connection ended, while no other runs */
    gboolean show = message && *message && g_strcmp0 (state, "running") && g_strcmp0 (state, "connecting");
    gtk_widget_set_visible (c->message_row, show);
    if (show)
        gtk_label_set_text (GTK_LABEL (g_object_get_data (G_OBJECT (c->message_row), "text")), message);

    gboolean available = link_bool (c, "UsbAvailable");
    c->syncing = TRUE;
    vibeos_switch_set_active (VIBEOS_SWITCH (c->usb_switch), available && link_bool (c, "Usb"));
    c->syncing = FALSE;
    gtk_widget_set_sensitive (c->usb_row, available);
    vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->usb_row),
                                 available ? _("Turn this on, then plug the phone into the car's USB port. The phone "
                                               "stops being a USB device for a computer until the cable comes out.")
                                           : _("This device's USB port cannot connect to a car."));
}

static void
on_properties (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, CarApp *c)
{
    show_state (c);
}

static void
on_owner (GObject *proxy, GParamSpec *pspec, CarApp *c)
{
    show_state (c);
}

static void
got_link (GObject *source, GAsyncResult *res, gpointer data)
{
    CarApp *c = data;
    g_autoptr (GError) error = NULL;
    GDBusProxy *proxy = g_dbus_proxy_new_for_bus_finish (res, &error);
    if (!proxy) {
        g_warning ("car: the car service: %s", error->message);
        return;
    }
    c->link = proxy;
    g_signal_connect (proxy, "g-properties-changed", G_CALLBACK (on_properties), c);
    g_signal_connect (proxy, "notify::g-name-owner", G_CALLBACK (on_owner), c);
    show_state (c);
}

/* ---- "Connect to car by USB" ---- */

static void
usb_done (GObject *source, GAsyncResult *res, gpointer data)
{
    CarApp *c = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), res, &error);
    if (!ret) {
        g_dbus_error_strip_remote_error (error);
        vibeos_snackbar_show (VIBEOS_SNACKBAR (c->snackbar), error->message, NULL, NULL, NULL, 4000);
    }
    show_state (c);
}

static void
usb_toggled (VibeosSwitch *sw, GParamSpec *pspec, CarApp *c)
{
    if (c->syncing || !c->link)
        return;
    g_dbus_proxy_call (c->link, "SetUsb", g_variant_new ("(b)", vibeos_switch_get_active (sw)), G_DBUS_CALL_FLAGS_NONE,
                       -1, NULL, usb_done, c);
}

/* ---- "Save connection log" ---- */

typedef struct {
    CarApp *app;
    char *text;
} SaveLog;

static void
log_chosen (GObject *source, GAsyncResult *res, gpointer data)
{
    SaveLog *s = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GFile) file = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), res, NULL);
    if (file) {
        if (g_file_replace_contents (file, s->text, strlen (s->text), NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL,
                                     &error))
            vibeos_snackbar_show (VIBEOS_SNACKBAR (s->app->snackbar), _("Connection log saved"), NULL, NULL, NULL,
                                  4000);
        else
            vibeos_snackbar_show (VIBEOS_SNACKBAR (s->app->snackbar), error->message, NULL, NULL, NULL, 4000);
    }
    g_free (s->text);
    g_free (s);
}

static void
got_log (GObject *source, GAsyncResult *res, gpointer data)
{
    CarApp *c = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), res, &error);
    if (!ret) {
        vibeos_snackbar_show (VIBEOS_SNACKBAR (c->snackbar), _("Car has no connection log: it is not running"),
                              NULL, NULL, NULL, 4000);
        return;
    }
    SaveLog *s = g_new0 (SaveLog, 1);
    s->app = c;
    g_variant_get (ret, "(s)", &s->text);
    g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
    gtk_file_dialog_set_title (dialog, _("Save connection log"));
    gtk_file_dialog_set_initial_name (dialog, "car-connection-log.txt");
    gtk_file_dialog_save (dialog, GTK_WINDOW (c->win), NULL, log_chosen, s);
}

static void
save_log (GtkWidget *row, CarApp *c)
{
    if (!c->link || !g_dbus_proxy_get_name_owner (c->link)) {
        vibeos_snackbar_show (VIBEOS_SNACKBAR (c->snackbar), _("Car has no connection log: it is not running"),
                              NULL, NULL, NULL, 4000);
        return;
    }
    g_dbus_proxy_call (c->link, "GetLog", NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, got_log, c);
}

/* ---- About ---- */

/* Car's code is VibeOS's own; what it uses from others is credited here. The test head units it was tried against on
 * the desk are not part of it and are not credited (RESEARCH.md 10) */
static const VibeosAboutSection car_credits[] = {
  { "OpenH264",
    N_("Where the phone has no H.264 encoder of its own, the car's picture is encoded by "
       "<a href=\"https://www.openh264.org\">OpenH264</a> by Cisco (BSD 2-Clause License), Debian's own build of it, "
       "through GStreamer.") },
  { "Font Awesome",
    N_("The app's icon and the car screen's icons are Font Awesome Free's by Fonticons, Inc., under "
       "<a href=\"https://creativecommons.org/licenses/by/4.0/\">CC BY 4.0</a>.") },
  { NULL }
};
static const VibeosAboutInfo car_about = { .name = N_("Car"), .icon_name = "vibeos.Car", .credits = car_credits };

static void
on_more (VibeosPressable *button, CarApp *c)
{
    VibeosMenu *menu = vibeos_menu_new ();
    vibeos_menu_append_about (menu, &car_about);
    vibeos_menu_present (menu, GTK_WIDGET (button));
}

/* ---- the window ---- */

/* the cars reported to accept a phone without Google's certificate: RESEARCH.md 9, kept in step with it. Field
 * reports, each for some models, years and software versions only. The cars' names are not translated. */
static const struct {
    const char *car, *how;
} known_cars[] = {
    { "Toyota Land Cruiser 79, 2026", N_("By USB") },
    { "Mazda 3, 2019-2022", N_("By USB; the hatchback also wireless") },
    { "VW Polo GTS (VW Play)", N_("By USB and wireless") },
    { "Mercedes Sprinter, 2021", NULL },
    { "Nissan Micra K14", NULL },
    { "ZLink 3", N_("An aftermarket unit; wireless") },
    { "OpenAuto, Crankshaft, OpenDsh, Headunit Revived", N_("Open-source head units: they accept any phone") },
};

static GtkWidget *
message_card (CarApp *c)
{
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class (box, "car-message");
    GtkWidget *title = gtk_label_new (_("The last connection ended"));
    gtk_widget_add_css_class (title, "car-message-title");
    gtk_label_set_xalign (GTK_LABEL (title), 0);
    gtk_box_append (GTK_BOX (box), title);
    GtkWidget *text = gtk_label_new ("");
    gtk_label_set_wrap (GTK_LABEL (text), TRUE);
    gtk_label_set_xalign (GTK_LABEL (text), 0);
    gtk_box_append (GTK_BOX (box), text);
    g_object_set_data (G_OBJECT (box), "text", text);
    gtk_widget_set_visible (box, FALSE);
    return box;
}

static void
activate (GtkApplication *app, gpointer data)
{
    CarApp *c = data;
    if (c->win) {
        gtk_window_present (GTK_WINDOW (c->win));
        return;
    }
    c->win = vibeos_window_new (app);
    gtk_window_set_title (GTK_WINDOW (c->win), _("Car"));
    vibeos_layout_get_for_window (GTK_WINDOW (c->win));

    GtkWidget *content;
    GtkWidget *page = vibeos_settings_page_new (_("Car"), &content);
    vibeos_top_bar_set_back (vibeos_settings_page_get_bar (page), FALSE);
    GtkWidget *more = vibeos_top_bar_add_action (vibeos_settings_page_get_bar (page), "vibeos-more-symbolic");
    gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
    g_signal_connect (more, "clicked", G_CALLBACK (on_more), c);

    GtkWidget *group = vibeos_settings_group (content, NULL);
    c->status_row = vibeos_list_row_new (_("Not connected"), NULL);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), c->status_row);
    c->message_row = message_card (c);
    gtk_box_append (GTK_BOX (content), c->message_row);

    group = vibeos_settings_group (content, _("Connect"));
    c->usb_row = vibeos_settings_row_switch (group, "car-plug-symbolic", _("Connect to car by USB"), NULL, NULL,
                                             NULL);
    c->usb_switch = vibeos_settings_row_get_switch (c->usb_row);
    g_signal_connect (c->usb_switch, "notify::active", G_CALLBACK (usb_toggled), c);
    vibeos_settings_note (content, _("A car that connects wirelessly: pair the phone with it once in Settings, "
                                     "Bluetooth. Car then connects by itself over the car's Wi-Fi whenever the phone "
                                     "is in the car, and the phone's own Wi-Fi comes back when it ends."));

    group = vibeos_settings_group (content, _("Help"));
    GtkWidget *row = vibeos_list_row_new (_("Save connection log"),
                                          _("For a report when a car does not work with Car. It has no serial "
                                            "numbers, places or phone numbers in it."));
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "car-file-export-symbolic");
    g_signal_connect (row, "clicked", G_CALLBACK (save_log), c);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);

    group = vibeos_settings_group (content, _("Cars known to work"));
    for (gsize i = 0; i < G_N_ELEMENTS (known_cars); i++)
        vibeos_card_list_append (VIBEOS_CARD_LIST (group),
                                 vibeos_list_row_new (known_cars[i].car,
                                                      known_cars[i].how ? _(known_cars[i].how) : NULL));
    vibeos_settings_footnote (content, _("Many cars only accept phones that have Google's certificate, which VibeOS "
                                         "phones cannot have: their screens cannot show Car. The cars above were "
                                         "reported to accept other phones, for some models and years. Please report "
                                         "yours, with its connection log."));

    GtkWidget *over = gtk_overlay_new ();
    gtk_overlay_set_child (GTK_OVERLAY (over), page);
    c->snackbar = vibeos_snackbar_new ();
    gtk_overlay_add_overlay (GTK_OVERLAY (over), c->snackbar);
    vibeos_window_set_content (GTK_WINDOW (c->win), over);

    g_dbus_proxy_new_for_bus (G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START_AT_CONSTRUCTION, NULL,
                              LINK_NAME, LINK_PATH, LINK_IFACE, NULL, got_link, c);
    show_state (c);
    gtk_window_present (GTK_WINDOW (c->win));
}

static void
startup (GApplication *app, gpointer data)
{
    vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
    gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                      "/vibeos/car/app/icons");
    vibeos_css_load_string (CSS, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

int
main (int argc, char **argv)
{
    setlocale (LC_ALL, "");
    bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
    textdomain (GETTEXT_PACKAGE);

    CarApp c = { 0 };
    g_autoptr (GtkApplication) app = c.app = gtk_application_new (APP_ID, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect (app, "startup", G_CALLBACK (startup), &c);
    g_signal_connect (app, "activate", G_CALLBACK (activate), &c);
    int status = g_application_run (G_APPLICATION (app), argc, argv);
    g_clear_object (&c.link);
    return status;
}
