/* An app the car screen offers that the phone may not have (home-software.h). */
#include "home-software.h"

#include <gio/gdesktopappinfo.h>
#include <string.h>

#define SOFTWARE_NAME "vibeos.Software"
#define SOFTWARE_PATH "/vibeos/Software"
#define SOFTWARE_IFACE "org.freedesktop.Application"
/* Software's start, when D-Bus starts it, is in the timeout */
#define SOFTWARE_TIMEOUT_MS 20000

gboolean
home_app_installed (const char *desktop_id)
{
    g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new (desktop_id);
    return info != NULL;
}

char *
home_store_id (const char *desktop_id)
{
    return g_str_has_suffix (desktop_id, ".desktop")
        ? g_strndup (desktop_id, strlen (desktop_id) - strlen (".desktop")) : g_strdup (desktop_id);
}

char *
home_store_search (const char *desktop_id)
{
    g_autofree char *id = home_store_id (desktop_id);
    const char *dot = strrchr (id, '.');
    return g_strdup (dot ? dot + 1 : id);
}

typedef struct {
    HomeSoftwareDone done;
    gpointer data;
} Show;

static void
show_finish (Show *show, gboolean shown)
{
    if (show->done)
        show->done (shown, show->data);
    g_free (show);
}

static void
activated (GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
    if (!reply)
        g_message ("car home: Software did not open: %s", error->message);
    show_finish (data, reply != NULL);
}

/* a Software from before its "show-app" action: it opens as it is */
static void
shown_app (GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
    if (reply) {
        show_finish (data, TRUE);
        return;
    }
    g_message ("car home: Software did not open on the app's page: %s", error->message);
    g_dbus_connection_call (G_DBUS_CONNECTION (source), SOFTWARE_NAME, SOFTWARE_PATH, SOFTWARE_IFACE, "Activate",
                            g_variant_new_parsed ("(@a{sv} {},)"), NULL, G_DBUS_CALL_FLAGS_NONE, SOFTWARE_TIMEOUT_MS,
                            NULL, activated, data);
}

void
home_software_show (GDBusConnection *bus, const char *desktop_id, HomeSoftwareDone done, gpointer data)
{
    g_autofree char *id = home_store_id (desktop_id);
    g_autofree char *search = home_store_search (desktop_id);
    Show *show = g_new0 (Show, 1);
    show->done = done;
    show->data = data;
    if (!bus) {
        show_finish (show, FALSE);
        return;
    }
    g_dbus_connection_call (bus, SOFTWARE_NAME, SOFTWARE_PATH, SOFTWARE_IFACE, "ActivateAction",
                            g_variant_new_parsed ("(%s, [<(%s, %s)>], @a{sv} {})", "show-app", id, search), NULL,
                            G_DBUS_CALL_FLAGS_NONE, SOFTWARE_TIMEOUT_MS, NULL, shown_app, show);
}
