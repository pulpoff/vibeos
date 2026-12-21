/* vibeos-car-home: the car's screen (home.h). This file is the window, the rail, vibeos.Car (the car's state) and
 * vibeos.CarShell (the shell's side: apps on the car's monitor). */
#include "home.h"
#include "home-software.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <locale.h>

#define CAR_NAME "vibeos.Car.Link"
#define CAR_PATH "/vibeos/Car"
#define CAR_IFACE "vibeos.Car"
#define SHELL_NAME "vibeos.CarShell"
#define SHELL_PATH "/vibeos/CarShell"
#define SHELL_IFACE "vibeos.CarShell"

/* the rail's width at scale 1: a 76 px target and its margins */
#define RAIL_WIDTH 92
#define NAVI_ID "vibeos.Navi.desktop"

static char *opt_monitor;

/* ---- icons and tiles ---- */

GtkWidget *
home_icon (const char *name, int size)
{
    g_autofree char *icon = g_strdup_printf ("car-%s-symbolic", name);
    GtkWidget *image = gtk_image_new_from_icon_name (icon);
    gtk_image_set_pixel_size (GTK_IMAGE (image), size);
    return image;
}

GtkWidget *
home_tile (const char *icon, const char *label)
{
    GtkWidget *button = gtk_button_new ();
    gtk_widget_add_css_class (button, "car-tile");
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *disc = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class (disc, "car-tile-disc");
    gtk_widget_set_halign (disc, GTK_ALIGN_CENTER);
    GtkWidget *image = home_icon (icon, 36);
    gtk_widget_set_vexpand (image, TRUE);
    gtk_box_append (GTK_BOX (disc), image);
    gtk_box_append (GTK_BOX (box), disc);
    GtkWidget *text = gtk_label_new (label);
    gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars (GTK_LABEL (text), 12);
    gtk_box_append (GTK_BOX (box), text);
    gtk_button_set_child (GTK_BUTTON (button), box);
    gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

/* ---- the shell: apps on the car's monitor ---- */

static void
shell_call (Home *home, const char *method, GVariant *args, GAsyncReadyCallback done, gpointer data)
{
    g_dbus_connection_call (home->bus, SHELL_NAME, SHELL_PATH, SHELL_IFACE, method, args, NULL,
                            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, done, data);
}

typedef struct {
    Home *home;
    char *desktop_id;
} OpenCall;

/* no shell to place it (a desk test): launched as any app is, and it opens where the shell puts it */
static void
launch_here (Home *home, const char *desktop_id)
{
    g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new (desktop_id);
    if (!info) {
        g_warning ("car home: no app %s", desktop_id);
        return;
    }
    g_autoptr (GdkAppLaunchContext) context = gdk_display_get_app_launch_context (gtk_widget_get_display (home->win));
    g_autoptr (GError) error = NULL;
    if (!g_app_info_launch (G_APP_INFO (info), NULL, G_APP_LAUNCH_CONTEXT (context), &error))
        g_warning ("car home: %s did not start: %s", desktop_id, error->message);
}

static void
opened (GObject *source, GAsyncResult *result, gpointer data)
{
    OpenCall *call = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
    if (!reply)
        launch_here (call->home, call->desktop_id);
    g_free (call->desktop_id);
    g_free (call);
}

static void
select_rail (Home *home, const char *key)
{
    GHashTableIter it;
    gpointer k, button;
    g_hash_table_iter_init (&it, home->rail_buttons);
    while (g_hash_table_iter_next (&it, &k, &button)) {
        if (g_strcmp0 (k, key) == 0)
            gtk_widget_add_css_class (button, "selected");
        else
            gtk_widget_remove_css_class (button, "selected");
    }
}

void
home_open_app (Home *home, const char *desktop_id)
{
    /* an app from Software the phone does not have (Navi, from 0.2.6): its page in Software, on the phone; the
     * page in front stays */
    if (!home_app_installed (desktop_id)) {
        home_software_show (home->bus, desktop_id, NULL, NULL);
        return;
    }
    select_rail (home, desktop_id);
    OpenCall *call = g_new0 (OpenCall, 1);
    call->home = home;
    call->desktop_id = g_strdup (desktop_id);
    shell_call (home, "Open", g_variant_new ("(s)", desktop_id), opened, call);
}

void
home_show_page (Home *home, const char *page)
{
    select_rail (home, page);
    gtk_stack_set_visible_child_name (GTK_STACK (home->stack), page);
    /* the apps' windows on the car's monitor out of the way */
    shell_call (home, "Home", NULL, NULL, NULL);
}

void
home_exit (Home *home)
{
    g_dbus_connection_call (home->bus, CAR_NAME, CAR_PATH, CAR_IFACE, "ShowNative", NULL, NULL,
                            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, NULL, NULL);
}

void
home_assistant (Home *home)
{
    g_dbus_connection_call (home->bus, CAR_NAME, CAR_PATH, CAR_IFACE, "Assistant", NULL, NULL,
                            G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, NULL, NULL);
}

/* ---- the window on the car's monitor ---- */

static GdkMonitor *
car_monitor (Home *home)
{
    const char *want = opt_monitor ? opt_monitor : home->monitor;
    if (!want || !*want)
        want = g_getenv ("VIBEOS_CAR_MONITOR");
    GListModel *monitors = gdk_display_get_monitors (gtk_widget_get_display (home->win));
    for (guint i = 0; want && *want && i < g_list_model_get_n_items (monitors); i++) {
        g_autoptr (GdkMonitor) m = g_list_model_get_item (monitors, i);
        if (g_strcmp0 (gdk_monitor_get_connector (m), want) == 0)
            return m;   /* the display's list keeps it */
    }
    return NULL;
}

static void
place (Home *home)
{
    GdkMonitor *m = car_monitor (home);
    if (m)
        gtk_window_fullscreen_on_monitor (GTK_WINDOW (home->win), m);
    else
        gtk_window_fullscreen (GTK_WINDOW (home->win));
}

/* ---- the car's state ---- */

static void
apply_state (Home *home)
{
    if (home->night)
        gtk_widget_add_css_class (home->win, "night");
    else
        gtk_widget_remove_css_class (home->win, "night");
    if (home->driving)
        gtk_widget_add_css_class (home->win, "driving");
    else
        gtk_widget_remove_css_class (home->win, "driving");
    if (home->phone)
        home_phone_driving_changed (home->phone);
    if (home->messages)
        home_messages_driving_changed (home->messages);
}

static void
take_property (Home *home, const char *name, GVariant *value)
{
    if (g_str_equal (name, "Driving") && g_variant_is_of_type (value, G_VARIANT_TYPE_BOOLEAN)) {
        home->driving = g_variant_get_boolean (value);
    } else if (g_str_equal (name, "Night") && g_variant_is_of_type (value, G_VARIANT_TYPE_BOOLEAN)) {
        home->night = g_variant_get_boolean (value);
    } else if (g_str_equal (name, "Monitor") && g_variant_is_of_type (value, G_VARIANT_TYPE_STRING)) {
        g_free (home->monitor);
        home->monitor = g_variant_dup_string (value, NULL);
        place (home);
    }
}

static void
got_properties (GObject *source, GAsyncResult *result, gpointer data)
{
    Home *home = data;
    g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
    if (!reply)
        return;
    g_autoptr (GVariant) props = g_variant_get_child_value (reply, 0);
    GVariantIter it;
    const char *name;
    GVariant *value;
    g_variant_iter_init (&it, props);
    while (g_variant_iter_loop (&it, "{&sv}", &name, &value))
        take_property (home, name, value);
    apply_state (home);
}

static void
car_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
    Home *home = data;
    const char *in;
    g_autoptr (GVariant) props = NULL;
    g_autoptr (GVariant) gone = NULL;
    g_variant_get (params, "(&s@a{sv}@as)", &in, &props, &gone);
    if (!g_str_equal (in, CAR_IFACE))
        return;
    GVariantIter it;
    const char *name;
    GVariant *value;
    g_variant_iter_init (&it, props);
    while (g_variant_iter_loop (&it, "{&sv}", &name, &value))
        take_property (home, name, value);
    apply_state (home);
}

static void
car_appeared (GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
    Home *home = data;
    home->car_here = true;
    g_dbus_connection_call (bus, CAR_NAME, CAR_PATH, "org.freedesktop.DBus.Properties", "GetAll",
                            g_variant_new ("(s)", CAR_IFACE), G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE,
                            3000, NULL, got_properties, home);
    /* the shell keeps the rail's strip free on the car's monitor */
    g_dbus_connection_call (bus, CAR_NAME, CAR_PATH, CAR_IFACE, "SetRail", g_variant_new ("(i)", RAIL_WIDTH), NULL,
                            G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL, NULL);
}

static void
car_vanished (GDBusConnection *bus, const char *name, gpointer data)
{
    Home *home = data;
    home->car_here = false;
}

/* ---- the rail ---- */

static gboolean
tick_clock (gpointer data)
{
    Home *home = data;
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    g_autofree char *text = g_date_time_format (now, "%H:%M");
    gtk_label_set_text (GTK_LABEL (home->clock), text);
    return G_SOURCE_CONTINUE;
}

static void
rail_page (GtkButton *button, Home *home)
{
    home_show_page (home, g_object_get_data (G_OBJECT (button), "page"));
}

static void
rail_app (GtkButton *button, Home *home)
{
    home_open_app (home, g_object_get_data (G_OBJECT (button), "app"));
}

static void
rail_assistant (GtkButton *button, Home *home)
{
    home_assistant (home);
}

static GtkWidget *
rail_button (Home *home, const char *icon, const char *label, const char *page, const char *app)
{
    GtkWidget *button = gtk_button_new ();
    gtk_widget_add_css_class (button, "car-rail-button");
    gtk_button_set_child (GTK_BUTTON (button), home_icon (icon, 28));
    /* the buttons share the rail's height: a car's screen may be 400 pixels tall, or more */
    gtk_widget_set_vexpand (button, TRUE);
    gtk_widget_set_tooltip_text (button, label);
    gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    if (page) {
        g_object_set_data_full (G_OBJECT (button), "page", g_strdup (page), g_free);
        g_signal_connect (button, "clicked", G_CALLBACK (rail_page), home);
        g_hash_table_insert (home->rail_buttons, g_strdup (page), button);
    } else if (app) {
        g_object_set_data_full (G_OBJECT (button), "app", g_strdup (app), g_free);
        g_signal_connect (button, "clicked", G_CALLBACK (rail_app), home);
        g_hash_table_insert (home->rail_buttons, g_strdup (app), button);
    }
    return button;
}

static GtkWidget *
build_rail (Home *home)
{
    GtkWidget *rail = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_add_css_class (rail, "car-rail");
    gtk_widget_set_size_request (rail, RAIL_WIDTH, -1);
    home->clock = gtk_label_new ("");
    gtk_widget_add_css_class (home->clock, "car-clock");
    gtk_box_append (GTK_BOX (rail), home->clock);
    tick_clock (home);
    home->clock_id = g_timeout_add_seconds (5, tick_clock, home);

    gtk_box_append (GTK_BOX (rail), rail_button (home, "house", _("Home"), HOME_PAGE_DASH, NULL));
    gtk_box_append (GTK_BOX (rail), rail_button (home, "diamond-turn-right", _("Navi"), NULL, NAVI_ID));
    gtk_box_append (GTK_BOX (rail), rail_button (home, "music", _("Media"), HOME_PAGE_MEDIA, NULL));
    gtk_box_append (GTK_BOX (rail), rail_button (home, "phone", _("Phone"), HOME_PAGE_PHONE, NULL));
    gtk_box_append (GTK_BOX (rail), rail_button (home, "comment", _("Messages"), HOME_PAGE_MESSAGES, NULL));
    GtkWidget *apps = rail_button (home, "grip", _("Apps"), HOME_PAGE_APPS, NULL);
    gtk_widget_set_margin_top (apps, 10);
    gtk_box_append (GTK_BOX (rail), apps);
    GtkWidget *mic = rail_button (home, "microphone", _("Vibe"), NULL, NULL);
    gtk_widget_add_css_class (mic, "car-mic");
    g_signal_connect (mic, "clicked", G_CALLBACK (rail_assistant), home);
    gtk_box_append (GTK_BOX (rail), mic);
    return rail;
}

/* ---- the app ---- */

static void
load_css (void)
{
    g_autoptr (GtkCssProvider) css = gtk_css_provider_new ();
    gtk_css_provider_load_from_resource (css, "/vibeos/car/home/car-home.css");
    gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                                GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                      "/vibeos/car/home/icons");
    g_object_set (gtk_settings_get_default (), "gtk-application-prefer-dark-theme", TRUE, NULL);
}

/* a page that is taller than a short car screen scrolls, rather than making the window too tall for it */
static GtkWidget *
fit (GtkWidget *page)
{
    GtkWidget *scroll = gtk_scrolled_window_new ();
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), page);
    return scroll;
}

static void
monitors_changed (GListModel *monitors, guint pos, guint removed, guint added, Home *home)
{
    place (home);
}

/* an app installed or removed: Navi's card says whether Navi is there */
static void
apps_changed (GAppInfoMonitor *monitor, Home *home)
{
    home_dash_navi_update (home);
}

static void
activate (GtkApplication *app, Home *home)
{
    if (home->win) {
        gtk_window_present (GTK_WINDOW (home->win));
        return;
    }
    load_css ();
    home->bus = g_application_get_dbus_connection (G_APPLICATION (app));
    home->win = gtk_application_window_new (app);
    gtk_window_set_title (GTK_WINDOW (home->win), "Car");
    gtk_widget_add_css_class (home->win, "car-home");

    home->media = home_media_new (home);
    home->phone = home_phone_new (home);
    home->messages = home_messages_new (home);

    GtkWidget *frame = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    home->rail = build_rail (home);
    gtk_box_append (GTK_BOX (frame), home->rail);
    home->stack = gtk_stack_new ();
    gtk_stack_set_transition_type (GTK_STACK (home->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration (GTK_STACK (home->stack), 120);
    gtk_widget_set_hexpand (home->stack, TRUE);
    gtk_stack_add_named (GTK_STACK (home->stack), fit (home_dash_page (home)), HOME_PAGE_DASH);
    gtk_stack_add_named (GTK_STACK (home->stack), fit (home_media_page (home->media)), HOME_PAGE_MEDIA);
    gtk_stack_add_named (GTK_STACK (home->stack), fit (home_phone_page (home->phone)), HOME_PAGE_PHONE);
    gtk_stack_add_named (GTK_STACK (home->stack), fit (home_messages_page (home->messages)), HOME_PAGE_MESSAGES);
    gtk_stack_add_named (GTK_STACK (home->stack), home_apps_page (home), HOME_PAGE_APPS);
    GtkWidget *overlay = gtk_overlay_new ();
    gtk_overlay_set_child (GTK_OVERLAY (overlay), home->stack);
    gtk_overlay_add_overlay (GTK_OVERLAY (overlay), home_phone_overlay (home->phone));
    gtk_widget_set_hexpand (overlay, TRUE);
    gtk_box_append (GTK_BOX (frame), overlay);
    gtk_window_set_child (GTK_WINDOW (home->win), frame);
    select_rail (home, HOME_PAGE_DASH);

    home->car_watch = g_bus_watch_name_on_connection (home->bus, CAR_NAME, G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                      car_appeared, car_vanished, home, NULL);
    g_dbus_connection_signal_subscribe (home->bus, CAR_NAME, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                        CAR_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE, car_changed, home, NULL);
    g_signal_connect (gdk_display_get_monitors (gtk_widget_get_display (home->win)), "items-changed",
                      G_CALLBACK (monitors_changed), home);
    home->apps_monitor = g_app_info_monitor_get ();
    g_signal_connect (home->apps_monitor, "changed", G_CALLBACK (apps_changed), home);
    place (home);
    gtk_window_present (GTK_WINDOW (home->win));
}

int
main (int argc, char **argv)
{
    setlocale (LC_ALL, "");
    bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
    textdomain (GETTEXT_PACKAGE);

    Home home = { 0 };
    home.rail_buttons = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    home.app = gtk_application_new ("vibeos.CarHome", G_APPLICATION_DEFAULT_FLAGS);
    GOptionEntry entries[] = {
        { "monitor", 0, 0, G_OPTION_ARG_STRING, &opt_monitor, "The car's monitor (its connector)", "CONNECTOR" },
        { NULL },
    };
    g_application_add_main_option_entries (G_APPLICATION (home.app), entries);
    g_signal_connect (home.app, "activate", G_CALLBACK (activate), &home);
    int status = g_application_run (G_APPLICATION (home.app), argc, argv);
    g_clear_handle_id (&home.clock_id, g_source_remove);
    if (home.car_watch)
        g_bus_unwatch_name (home.car_watch);
    g_clear_pointer (&home.media, home_media_free);
    g_clear_pointer (&home.phone, home_phone_free);
    g_clear_pointer (&home.messages, home_messages_free);
    g_hash_table_unref (home.rail_buttons);
    if (home.apps_monitor)
        g_signal_handlers_disconnect_by_data (home.apps_monitor, &home);
    g_clear_object (&home.apps_monitor);
    g_free (home.monitor);
    g_object_unref (home.app);
    return status;
}
