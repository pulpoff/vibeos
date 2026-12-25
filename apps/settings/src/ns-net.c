/* Wi-Fi, SIMs, Network and VPN: NetworkManager through libnm. The client is made once, at start, in the
 * background (ns_net_init); a page opened before it is ready fills itself when it is. The lists are rebuilt a
 * moment after NetworkManager says something changed, so a burst of signals is one rebuild.
 *
 * Without NetworkManager (not running, no system bus to reach it on, or not answering for 3 s) each page opens all
 * the same and says so at its top, and fills itself once NetworkManager is there: the client is tried again every
 * 5 s while there is none, and one that is follows NetworkManager starting. */
#include "ns-apn.h"
#include "ns-caps.h"
#include "ns-datausage.h"
#include "ns-ip.h"
#include "ns-mobile-modes.h"
#include "ns-net.h"
#include "ns-pages.h"
#include "ns-ui.h"
#include "ns-wired.h"

#include <NetworkManager.h>

static NMClient *client;
static GPtrArray *waiting;       /* pages to fill once the client is there, and how */
static gboolean slow;            /* no client yet, 3 s after asking, or the last try failed */
static guint slow_id;
static GSList *notes;            /* the open pages' notices that NetworkManager is not there */

static void client_ask (void);

/* whether the pages say NetworkManager is not there */
static gboolean
net_down (void)
{
  return client ? !nm_client_get_nm_running (client) : slow;
}

static void
notes_update (void)
{
  for (GSList *l = notes; l; l = l->next)
    gtk_widget_set_visible (l->data, net_down ());
}

/* NetworkManager started or stopped: the notices, and the open pages filled again */
static void
on_nm_running (void)
{
  notes_update ();
  for (GSList *l = notes; l; l = l->next)
    ns_later (ns_page_of (l->data));
}

static void
note_gone (gpointer data, GObject *where)
{
  notes = g_slist_remove (notes, where);
}

/* a page's notice that NetworkManager is not there, at the top of its `content` (before anything else is added) */
static void
net_note (GtkWidget *content)
{
  GtkWidget *note = ns_note (content, _("The network service is not running. Networks show here once it starts."));

  gtk_widget_set_visible (note, net_down ());
  notes = g_slist_prepend (notes, note);
  g_object_weak_ref (G_OBJECT (note), note_gone, NULL);
}

static gboolean
on_slow (gpointer data)
{
  slow_id = 0;
  slow = TRUE;
  notes_update ();
  return G_SOURCE_REMOVE;
}

static gboolean
on_retry (gpointer data)
{
  client_ask ();
  return G_SOURCE_REMOVE;
}

static void
client_ready (GObject *src, GAsyncResult *res, gpointer data)
{
  static gboolean warned;
  g_autoptr (GError) err = NULL;

  g_clear_handle_id (&slow_id, g_source_remove);
  client = nm_client_new_finish (res, &err);
  if (!client) {
    /* the pages waiting stay so, and say why */
    if (!warned)
      g_warning ("NetworkManager: %s; trying again every 5 s", err->message);
    warned = TRUE;
    slow = TRUE;
    notes_update ();
    g_timeout_add_seconds (5, on_retry, NULL);
    return;
  }
  g_signal_connect (client, "notify::nm-running", G_CALLBACK (on_nm_running), NULL);
  notes_update ();
  for (guint i = 0; waiting && i + 1 < waiting->len; i += 2) {
    NsPage *page = waiting->pdata[i];
    NsFill fill = (NsFill) waiting->pdata[i + 1];
    fill (page);
    g_object_unref (page);
  }
  g_clear_pointer (&waiting, g_ptr_array_unref);
}

static void
client_ask (void)
{
  if (!slow)
    slow_id = g_timeout_add_seconds (3, on_slow, NULL);
  nm_client_new_async (NULL, client_ready, NULL);
}

void
ns_net_init (void)
{
  client_ask ();
}

static void
with_client (NsPage *page, NsFill fill)
{
  if (client) {
    fill (page);
    return;
  }
  if (!waiting)
    waiting = g_ptr_array_new ();
  g_ptr_array_add (waiting, g_object_ref (page));
  g_ptr_array_add (waiting, (gpointer) fill);
}

static void
set_nm_property (const char *name, gboolean on)
{
  nm_client_dbus_set_property (client, NM_DBUS_PATH, NM_DBUS_INTERFACE, name, g_variant_new_boolean (on), -1, NULL,
                               NULL, NULL);
}

/* the error of an async call, on the row that started it */
static void
row_error (GtkWidget *row, const char *what, GError *err)
{
  g_autofree char *t = g_strdup_printf ("%s: %s", what, err->message);
  ns_row_set_subtitle (row, t);
}

/* ---- Wi-Fi ---- */

typedef struct {
  NMDeviceWifi *dev;
  GtkWidget    *power, *cur, *avail, *saved, *none;
  guint         scan;
} Wifi;

static const char *
signal_icon (guint8 s)
{
  return s > 75 ? "network-wireless-signal-excellent-symbolic" : s > 50 ? "network-wireless-signal-good-symbolic"
       : s > 25 ? "network-wireless-signal-ok-symbolic" : "network-wireless-signal-weak-symbolic";
}

static char *
ap_ssid (NMAccessPoint *ap)
{
  GBytes *b = nm_access_point_get_ssid (ap);
  return b ? nm_utils_ssid_to_utf8 (g_bytes_get_data (b, NULL), g_bytes_get_size (b)) : NULL;
}

static gboolean
ap_secured (NMAccessPoint *ap)
{
  return (nm_access_point_get_flags (ap) & NM_802_11_AP_FLAGS_PRIVACY) || nm_access_point_get_wpa_flags (ap)
         || nm_access_point_get_rsn_flags (ap);
}

static gboolean
ap_enterprise (NMAccessPoint *ap)
{
  return (nm_access_point_get_wpa_flags (ap) | nm_access_point_get_rsn_flags (ap)) & NM_802_11_AP_SEC_KEY_MGMT_802_1X;
}

static NMRemoteConnection *
ap_saved (NMDeviceWifi *dev, NMAccessPoint *ap)
{
  const GPtrArray *all = nm_client_get_connections (client);
  g_autoptr (GPtrArray) fit = nm_device_filter_connections (NM_DEVICE (dev), all);
  g_autoptr (GPtrArray) mine = nm_access_point_filter_connections (ap, fit);
  return mine->len ? mine->pdata[0] : NULL;
}

static const char *
security_name (NMAccessPoint *ap)
{
  NM80211ApSecurityFlags f = nm_access_point_get_wpa_flags (ap) | nm_access_point_get_rsn_flags (ap);
  if (f & NM_802_11_AP_SEC_KEY_MGMT_802_1X)
    return _("WPA Enterprise");
  if (f & NM_802_11_AP_SEC_KEY_MGMT_SAE)
    return "WPA3";
  if (nm_access_point_get_rsn_flags (ap))
    return "WPA2";
  if (nm_access_point_get_wpa_flags (ap))
    return "WPA";
  return nm_access_point_get_flags (ap) & NM_802_11_AP_FLAGS_PRIVACY ? "WEP" : C_("Wi-Fi security", "Open");
}

static void
activated (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (NMActiveConnection) ac = nm_client_activate_connection_finish (NM_CLIENT (src), res, &err);
  if (!ac)
    row_error (row, _("Could not connect"), err);
  g_object_unref (row);
}

static void
added_activated (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (NMActiveConnection) ac = nm_client_add_and_activate_connection_finish (NM_CLIENT (src), res, &err);
  if (!ac)
    row_error (row, _("Could not connect"), err);
  g_object_unref (row);
}

typedef struct {
  GtkWidget *row;
  char      *ap_path, *ssid;
  gboolean   sae;
  NMDevice  *dev;
} Join;

static void
join_free (Join *j)
{
  g_object_unref (j->row);
  g_object_unref (j->dev);
  g_free (j->ap_path);
  g_free (j->ssid);
  g_free (j);
}

static void
password_entered (const char *text, gpointer data)
{
  Join *j = data;
  if (text && *text) {
    NMConnection *conn = nm_simple_connection_new ();
    NMSetting *sec = nm_setting_wireless_security_new ();
    g_object_set (sec, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, j->sae ? "sae" : "wpa-psk",
                  NM_SETTING_WIRELESS_SECURITY_PSK, text, NULL);
    nm_connection_add_setting (conn, sec);
    ns_row_set_subtitle (j->row, _("Connecting…"));
    nm_client_add_and_activate_connection_async (client, conn, j->dev, j->ap_path, NULL, added_activated,
                                                 g_object_ref (j->row));
    g_object_unref (conn);
  }
  join_free (j);
}

static void wifi_details (GtkWidget *row, gpointer data);
static void join_form (NMDevice *dev, const char *ap_path, const char *ssid);
static void hidden_tapped (GtkWidget *row, gpointer data);

static void
ap_tapped (GtkWidget *row, gpointer data)
{
  NsPage *page = g_object_get_data (G_OBJECT (row), "ns-page");
  Wifi *w = g_object_get_data (G_OBJECT (page), "wifi");
  const char *path = g_object_get_data (G_OBJECT (row), "ns-ap");
  NMAccessPoint *ap = NULL;
  const GPtrArray *aps = nm_device_wifi_get_access_points (w->dev);
  for (guint i = 0; i < aps->len && !ap; i++)
    if (!g_strcmp0 (nm_object_get_path (aps->pdata[i]), path))
      ap = aps->pdata[i];
  if (!ap)
    return;
  NMRemoteConnection *saved = ap_saved (w->dev, ap);
  if (saved) {
    ns_row_set_subtitle (row, _("Connecting…"));
    nm_client_activate_connection_async (client, NM_CONNECTION (saved), NM_DEVICE (w->dev), path, NULL, activated,
                                         g_object_ref (row));
    return;
  }
  if (ap_enterprise (ap)) {
    g_autofree char *ssid = ap_ssid (ap);
    join_form (NM_DEVICE (w->dev), path, ssid);
    return;
  }
  if (!ap_secured (ap)) {
    ns_row_set_subtitle (row, _("Connecting…"));
    nm_client_add_and_activate_connection_async (client, NULL, NM_DEVICE (w->dev), path, NULL, added_activated,
                                                 g_object_ref (row));
    return;
  }
  Join *j = g_new0 (Join, 1);
  j->row = g_object_ref (row);
  j->dev = g_object_ref (NM_DEVICE (w->dev));
  j->ap_path = g_strdup (path);
  j->ssid = ap_ssid (ap);
  j->sae = (nm_access_point_get_rsn_flags (ap) & NM_802_11_AP_SEC_KEY_MGMT_SAE)
           && !(nm_access_point_get_rsn_flags (ap) & NM_802_11_AP_SEC_KEY_MGMT_PSK);
  /* TRANSLATORS: %s is the Wi-Fi network's name */
  g_autofree char *head = j->ssid ? g_strdup_printf (_("Connect to %s"),
                                                     j->ssid) : g_strdup (_("Connect to the network"));
  ns_ask (row, head, _("Enter the network's password."), NULL, TRUE, _("Connect"), password_entered, j);
}

static GtkWidget *
ap_row (GtkWidget *g, NsPage *page, NMAccessPoint *ap, const char *sub)
{
  g_autofree char *ssid = ap_ssid (ap);
  GtkWidget *r = ns_row (g, signal_icon (nm_access_point_get_strength (ap)), ssid, sub);
  if (ap_secured (ap)) {
    GtkWidget *lock = gtk_image_new_from_icon_name ("system-lock-screen-symbolic");
    gtk_image_set_pixel_size (GTK_IMAGE (lock), 24);
    gtk_widget_add_css_class (lock, "vibeos-list-row-icon");
    gtk_accessible_update_property (GTK_ACCESSIBLE (lock), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Secured"), -1);
    ns_row_suffix (r, lock);
  }
  g_object_set_data (G_OBJECT (r), "ns-page", page);
  g_object_set_data_full (G_OBJECT (r), "ns-ap", g_strdup (nm_object_get_path (NM_OBJECT (ap))), g_free);
  return r;
}

static gint
by_strength (gconstpointer a, gconstpointer b)
{
  return nm_access_point_get_strength (*(NMAccessPoint **) b) - nm_access_point_get_strength (*(NMAccessPoint **) a);
}

static void
wifi_fill (NsPage *page)
{
  Wifi *w = g_object_get_data (G_OBJECT (page), "wifi");
  if (!w->dev) {
    const GPtrArray *devs = nm_client_get_devices (client);
    for (guint i = 0; i < devs->len && !w->dev; i++)
      if (NM_IS_DEVICE_WIFI (devs->pdata[i]))
        w->dev = g_object_ref (devs->pdata[i]);
    /* without NetworkManager there is no adapter to know of: the page's notice says why */
    gtk_widget_set_visible (w->none, !w->dev && !net_down ());
    gtk_widget_set_sensitive (w->power, w->dev != NULL);
    if (!w->dev)
      return;
    g_signal_connect_object (client, "notify::wireless-enabled", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (client, "connection-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (w->dev, "access-point-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (w->dev, "access-point-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (w->dev, "notify::active-access-point", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (w->dev, "state-changed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    nm_device_wifi_request_scan_async (w->dev, NULL, NULL, NULL);
  }
  gboolean on = nm_client_wireless_get_enabled (client);
  ns_switch_quiet (ns_row_get_switch (w->power), on);
  ns_row_set_subtitle (w->power, on ? _("On") : _("Off"));

  ns_group_clear (w->cur);
  ns_group_clear (w->avail);
  NMAccessPoint *active = nm_device_wifi_get_active_access_point (w->dev);
  NMDeviceState st = nm_device_get_state (NM_DEVICE (w->dev));
  if (active && on) {
    const char *say = st == NM_DEVICE_STATE_ACTIVATED ? _("Connected")
                    : st == NM_DEVICE_STATE_NEED_AUTH ? _("Needs a password") : _("Connecting…");
    GtkWidget *r = ap_row (w->cur, page, active, say);
    ns_row_on_activate (r, wifi_details, NULL);
  }
  ns_group_set_visible (w->cur, active && on);

  g_autoptr (GPtrArray) aps = g_ptr_array_new ();
  const GPtrArray *all = nm_device_wifi_get_access_points (w->dev);
  for (guint i = 0; on && i < all->len; i++)
    g_ptr_array_add (aps, all->pdata[i]);
  g_ptr_array_sort (aps, by_strength);
  g_autoptr (GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  if (active) {
    char *s = ap_ssid (active);
    if (s)
      g_hash_table_add (seen, s);
  }
  for (guint i = 0; i < aps->len; i++) {
    NMAccessPoint *ap = aps->pdata[i];
    char *ssid = ap_ssid (ap);
    if (!ssid || !*ssid || g_hash_table_contains (seen, ssid)) {
      g_free (ssid);
      continue;
    }
    g_hash_table_add (seen, ssid);
    const char *sub = ap_saved (w->dev, ap) ? _("Saved") : ap_secured (ap) ? NULL : C_("Wi-Fi security", "Open");
    GtkWidget *r = ap_row (w->avail, page, ap, sub);
    ns_row_on_activate (r, ap_tapped, NULL);
  }
  ns_group_set_visible (w->avail, g_hash_table_size (seen) > (active ? 1u : 0u));
}

static void
wifi_power (GtkWidget *sw, GParamSpec *ps, gpointer data)
{
  if (!ns_switch_syncing (GTK_WIDGET (sw)) && client)
    set_nm_property ("WirelessEnabled", ns_switch_get_active (sw));
}

static gboolean
wifi_scan (gpointer page)
{
  Wifi *w = g_object_get_data (page, "wifi");
  if (w->dev && client && nm_client_wireless_get_enabled (client))
    nm_device_wifi_request_scan_async (w->dev, NULL, NULL, NULL);
  return G_SOURCE_CONTINUE;
}

static void
wifi_free (Wifi *w)
{
  g_source_remove (w->scan);
  g_clear_object (&w->dev);
  g_free (w);
}

/* the network now in use, or a saved one */
typedef struct {
  NMRemoteConnection *conn;
  NMDevice           *dev;
} Net;

static void
net_free (Net *n)
{
  g_clear_object (&n->conn);
  g_clear_object (&n->dev);
  g_free (n);
}

static void
forgotten (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GError) err = NULL;
  if (!nm_remote_connection_delete_finish (NM_REMOTE_CONNECTION (src), res, &err))
    row_error (row, _("Could not forget it"), err);
  g_object_unref (row);
}

static void
forget_answered (gboolean yes, gpointer row)
{
  Net *n = g_object_get_data (G_OBJECT (row), "ns-net");
  if (yes && n->conn) {
    nm_remote_connection_delete_async (n->conn, NULL, forgotten, g_object_ref (row));
    ns_pop (row);
  }
}

static void
forget (GtkWidget *row, gpointer data)
{
  const char *body = ns_device_text (_("Its password is deleted and the phone no longer joins it by itself."),
                                     _("Its password is deleted and the tablet no longer joins it by itself."));
  ns_confirm (row, _("Forget this network?"), body, _("Forget"), TRUE, forget_answered, row);
}

static void
disconnected (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GError) err = NULL;
  if (!nm_device_disconnect_finish (NM_DEVICE (src), res, &err))
    row_error (row, _("Could not disconnect"), err);
  g_object_unref (row);
}

static void
disconnect (GtkWidget *row, gpointer data)
{
  Net *n = g_object_get_data (G_OBJECT (row), "ns-net");
  if (n->dev) {
    nm_device_disconnect_async (n->dev, NULL, disconnected, g_object_ref (row));
    ns_pop (row);
  }
}

static void
autoconnect_set (GtkWidget *sw, GParamSpec *ps, NMRemoteConnection *conn)
{
  NMSettingConnection *s = nm_connection_get_setting_connection (NM_CONNECTION (conn));
  if (!s || nm_setting_connection_get_autoconnect (s) == ns_switch_get_active (sw))
    return;
  g_object_set (s, NM_SETTING_CONNECTION_AUTOCONNECT, ns_switch_get_active (sw), NULL);
  nm_remote_connection_commit_changes_async (conn, TRUE, NULL, NULL, NULL);
}

/* what a device has now: its IPv4 address and router, and its IPv6 address */
static void
ip_rows (GtkWidget *g, NMDevice *dev)
{
  NMIPConfig *ip4 = dev ? nm_device_get_ip4_config (dev) : NULL;
  GPtrArray *addrs = ip4 ? nm_ip_config_get_addresses (ip4) : NULL;
  if (addrs && addrs->len)
    ns_row_info (g, _("IP address"), nm_ip_address_get_address (addrs->pdata[0]));
  if (ip4 && nm_ip_config_get_gateway (ip4))
    ns_row_info (g, _("Router"), nm_ip_config_get_gateway (ip4));
  /* a network may hand out IPv6 only, or its DHCP may fail while IPv6 works: without this row the page showed
   * no address at all */
  NMIPConfig *ip6 = dev ? nm_device_get_ip6_config (dev) : NULL;
  GPtrArray *addrs6 = ip6 ? nm_ip_config_get_addresses (ip6) : NULL;
  if (addrs6 && addrs6->len) {
    g_autofree const char **text = g_new0 (const char *, addrs6->len + 1);
    for (guint i = 0; i < addrs6->len; i++)
      text[i] = nm_ip_address_get_address (addrs6->pdata[i]);
    const char *v6 = ns_ip_pick_v6 (text);
    if (v6)
      ns_row_info (g, _("IPv6 address"), v6);
  }
}

static void
net_page (const char *title, NMRemoteConnection *conn, NMDevice *dev, NMAccessPoint *ap)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (title, &c);
  Net *n = g_new0 (Net, 1);
  n->conn = conn ? g_object_ref (conn) : NULL;
  n->dev = dev ? g_object_ref (dev) : NULL;
  g_object_set_data_full (G_OBJECT (page), "ns-net", n, (GDestroyNotify) net_free);

  GtkWidget *g;
  if (ap || dev) {
    g = ns_group (c, NULL);
    if (ap) {
      g_autofree char *sig = g_strdup_printf ("%u%%", nm_access_point_get_strength (ap));
      ns_row_info (g, _("Signal strength"), sig);
      /* TRANSLATORS: a Wi-Fi frequency in gigahertz */
      g_autofree char *fr = g_strdup_printf (_("%.1f GHz"), nm_access_point_get_frequency (ap) / 1000.0);
      ns_row_info (g, _("Frequency"), fr);
      ns_row_info (g, _("Security"), security_name (ap));
    }
    ip_rows (g, dev);
    if (dev && nm_device_get_hw_address (dev))
      ns_row_info (g, _("MAC address"), nm_device_get_hw_address (dev));
  }
  g = ns_group (c, NULL);
  NMSettingConnection *s = conn ? nm_connection_get_setting_connection (NM_CONNECTION (conn)) : NULL;
  if (s) {
    GtkWidget *r = ns_row_switch (g, _("Auto reconnect"), _("Join this network when it is in reach"), NULL, NULL);
    GtkWidget *sw = ns_row_get_switch (r);
    ns_switch_set_active (sw, nm_setting_connection_get_autoconnect (s));
    g_signal_connect_object (sw, "notify::active", G_CALLBACK (autoconnect_set), conn, 0);
  }
  if (dev) {
    GtkWidget *r = ns_row_button (g, _("Disconnect"), FALSE, disconnect, NULL);
    g_object_set_data (G_OBJECT (r), "ns-net", n);
  }
  if (conn) {
    GtkWidget *r = ns_row_button (g, _("Forget"), TRUE, forget, NULL);
    g_object_set_data (G_OBJECT (r), "ns-net", n);
  }
  ns_push (page);
}

static void
wifi_details (GtkWidget *row, gpointer data)
{
  NsPage *page = g_object_get_data (G_OBJECT (row), "ns-page");
  Wifi *w = g_object_get_data (G_OBJECT (page), "wifi");
  NMAccessPoint *ap = nm_device_wifi_get_active_access_point (w->dev);
  NMActiveConnection *ac = nm_device_get_active_connection (NM_DEVICE (w->dev));
  if (!ap)
    return;
  g_autofree char *ssid = ap_ssid (ap);
  net_page (ssid, ac ? nm_active_connection_get_connection (ac) : NULL, NM_DEVICE (w->dev), ap);
}

static void
saved_tapped (GtkWidget *row, gpointer conn)
{
  net_page (nm_connection_get_id (conn), conn, NULL, NULL);
}

static void
saved_fill (NsPage *page)
{
  GtkWidget *g = g_object_get_data (G_OBJECT (page), "ns-list");
  ns_group_clear (g);
  const GPtrArray *all = nm_client_get_connections (client);
  guint n = 0;
  for (guint i = 0; i < all->len; i++) {
    NMConnection *conn = all->pdata[i];
    if (g_strcmp0 (nm_connection_get_connection_type (conn), NM_SETTING_WIRELESS_SETTING_NAME))
      continue;
    GtkWidget *r = ns_row (g, "network-wireless-symbolic", nm_connection_get_id (conn), NULL);
    g_object_set_data_full (G_OBJECT (r), "ns-conn", g_object_ref (conn), g_object_unref);
    ns_row_on_activate (r, saved_tapped, conn);
    n++;
  }
  ns_group_set_visible (g, n > 0);
  gtk_widget_set_visible (g_object_get_data (G_OBJECT (page), "ns-empty"), n == 0);
}

static void
saved_page (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Saved networks"), &c);
  GtkWidget *g = ns_group (c, NULL);
  g_object_set_data (G_OBJECT (page), "ns-list", g);
  GtkWidget *empty = ns_note (c, _("No saved networks."));
  gtk_widget_set_visible (empty, FALSE);
  g_object_set_data (G_OBJECT (page), "ns-empty", empty);
  ns_later_init (page, saved_fill);
  g_signal_connect_object (client, "connection-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  saved_fill (page);
  ns_push (page);
}

void
ns_page_wifi (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Wi-Fi"), &c);
  net_note (c);
  Wifi *w = g_new0 (Wifi, 1);
  g_object_set_data_full (G_OBJECT (page), "wifi", w, (GDestroyNotify) wifi_free);
  ns_later_init (page, wifi_fill);

  GtkWidget *g = ns_group (c, NULL);
  w->power = ns_row_toggle (g, NULL, _("Wi-Fi"), NULL);
  g_signal_connect (ns_row_get_switch (w->power), "notify::active", G_CALLBACK (wifi_power), NULL);
  w->none = ns_note (c, ns_device_text (_("This phone has no Wi-Fi adapter."), _("This tablet has no Wi-Fi adapter.")));
  gtk_widget_set_visible (w->none, FALSE);
  w->cur = ns_group (c, _("Current network"));
  ns_group_set_visible (w->cur, FALSE);
  w->avail = ns_group (c, _("Available networks"));
  ns_group_set_visible (w->avail, FALSE);
  g = ns_group (c, NULL);
  w->saved = ns_row (g, NULL, _("Saved networks"), _("Forget, auto reconnect"));
  ns_row_on_activate (w->saved, saved_page, NULL);
  GtkWidget *add = ns_row (g, NULL, _("Add network"), _("A hidden network, or one not in reach"));
  g_object_set_data (G_OBJECT (add), "ns-page", page);
  ns_row_on_activate (add, hidden_tapped, NULL);
  GtkWidget *hot = ns_row (g, NULL, _("Wi-Fi hotspot"), _("Share the mobile data over Wi-Fi"));
  ns_row_on_activate (hot, ns_page_hotspot, NULL);
  ns_caps_bind_visible (hot, NS_CAP_MODEM);
  /* Android's Non-carrier data usage */
  GtkWidget *usage = ns_row (g, NULL, _("Wi-Fi data usage"), _("Data used by apps over Wi-Fi"));
  ns_row_on_activate (usage, ns_page_data_usage_wifi, NULL);
  w->scan = g_timeout_add_seconds (20, wifi_scan, page);
  with_client (page, wifi_fill);
  ns_push (page);
}

/* ---- Joining by hand: a hidden network, or WPA Enterprise (802.1X) ---- */

static const char *const sec_labels[] = { NC_("Wi-Fi security", "None"), NC_("Wi-Fi security", "WPA/WPA2 Personal"),
                                          NC_("Wi-Fi security", "WPA3 Personal"),
                                          NC_("Wi-Fi security", "WPA/WPA2 Enterprise"), NULL };
enum { SEC_NONE, SEC_PSK, SEC_SAE, SEC_EAP };
static const char *const eap_labels[] = { "PEAP", "TTLS", "TLS", "PWD", NULL };
static const char *const eap_values[] = { "peap", "ttls", "tls", "pwd" };
enum { EAP_PEAP, EAP_TTLS, EAP_TLS, EAP_PWD };
static const char *const phase2_labels[] = { "MSCHAPv2", "PAP", "MSCHAP", "GTC", NULL };
static const char *const phase2_values[] = { "mschapv2", "pap", "mschap", "gtc" };
static const char *const ca_labels[] = { N_("System certificates"), N_("Choose a file…"), N_("Do not validate"), NULL };
enum { CA_SYSTEM, CA_FILE, CA_NONE };

typedef struct {
  NMDevice  *dev;
  char      *ap_path;
  GtkWidget *name, *sec, *pass, *eap, *phase2, *ident, *anon, *ca, *domain, *cert, *key, *keypass, *status, *certs;
  guint      sec_i, eap_i, phase2_i, ca_i;
  char      *ca_path, *cert_path, *key_path;
} Form;

static void
form_free (Form *f)
{
  g_clear_object (&f->dev);
  g_free (f->ap_path);
  g_free (f->ca_path);
  g_free (f->cert_path);
  g_free (f->key_path);
  g_free (f);
}

static void
form_update (Form *f)
{
  gboolean eap = f->sec_i == SEC_EAP, inner = eap && (f->eap_i == EAP_PEAP || f->eap_i == EAP_TTLS);
  gboolean tls = eap && f->eap_i == EAP_TLS;
  gtk_widget_set_visible (f->pass, (f->sec_i == SEC_PSK || f->sec_i == SEC_SAE) || (eap && !tls));
  gtk_widget_set_visible (f->eap, eap);
  gtk_widget_set_visible (f->phase2, inner);
  gtk_widget_set_visible (f->ident, eap);
  gtk_widget_set_visible (f->anon, inner);
  gtk_widget_set_visible (f->ca, eap && f->eap_i != EAP_PWD);
  gtk_widget_set_visible (f->domain, eap && f->eap_i != EAP_PWD && f->ca_i != CA_NONE);
  gtk_widget_set_visible (f->cert, tls);
  gtk_widget_set_visible (f->key, tls);
  gtk_widget_set_visible (f->keypass, tls);
  ns_group_set_visible (f->certs, eap && f->eap_i != EAP_PWD);
}

static void
sec_picked (GtkWidget *row, guint i, gpointer f)
{
  ((Form *) f)->sec_i = i;
  form_update (f);
}

static void
eap_picked (GtkWidget *row, guint i, gpointer f)
{
  ((Form *) f)->eap_i = i;
  form_update (f);
}

static void
phase2_picked (GtkWidget *row, guint i, gpointer f)
{
  ((Form *) f)->phase2_i = i;
}

/* a file for a certificate or key row: its name in the subtitle, its path kept in `slot` */
typedef struct {
  GtkWidget *row;
  char     **slot;
  Form      *f;
} FilePick;

static void
file_chosen (GObject *src, GAsyncResult *res, gpointer data)
{
  FilePick *p = data;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (src), res, NULL);
  if (file) {
    g_free (*p->slot);
    *p->slot = g_file_get_path (file);
    g_autofree char *base = g_file_get_basename (file);
    ns_row_set_subtitle (p->row, base);
  } else if (p->f && p->slot == &p->f->ca_path && !p->f->ca_path) {
    /* no file after all: back to the system's certificates */
    p->f->ca_i = CA_SYSTEM;
    ns_row_pick_select (p->f->ca, CA_SYSTEM);
    form_update (p->f);
  }
  g_object_unref (p->row);
  g_free (p);
}

static void
choose_file (GtkWidget *row, char **slot, Form *f, const char *title)
{
  FilePick *p = g_new0 (FilePick, 1);
  p->row = g_object_ref (row);
  p->slot = slot;
  p->f = f;
  g_autoptr (GtkFileDialog) d = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (d, title);
  gtk_file_dialog_open (d, GTK_WINDOW (gtk_widget_get_root (row)), NULL, file_chosen, p);
}

static void
ca_picked (GtkWidget *row, guint i, gpointer data)
{
  Form *f = data;
  f->ca_i = i;
  if (i == CA_FILE)
    choose_file (row, &f->ca_path, f, _("CA certificate"));
  form_update (f);
}

static void
cert_tapped (GtkWidget *row, gpointer f)
{
  choose_file (row, &((Form *) f)->cert_path, NULL, _("Your certificate"));
}

static void
key_tapped (GtkWidget *row, gpointer f)
{
  choose_file (row, &((Form *) f)->key_path, NULL, _("Private key"));
}

static void
form_added (GObject *src, GAsyncResult *res, gpointer status)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (NMActiveConnection) ac = nm_client_add_and_activate_connection_finish (NM_CLIENT (src), res, &err);
  if (ac) {
    ns_pop (status);
  } else {
    row_error (status, _("Could not connect"), err);
  }
  g_object_unref (status);
}

static const char *
value_or_null (GtkWidget *row)
{
  const char *v = ns_row_value_get (row);
  return *v ? v : NULL;
}

static void
form_connect (GtkWidget *row, gpointer data)
{
  Form *f = data;
  g_autoptr (GError) err = NULL;
  const char *ssid = f->name ? value_or_null (f->name) : NULL;
  if (f->name && !ssid) {
    ns_row_set_subtitle (f->status, _("The network's name is missing"));
    return;
  }
  const char *pass = value_or_null (f->pass);
  if ((f->sec_i == SEC_PSK || f->sec_i == SEC_SAE) && (!pass || strlen (pass) < 8)) {
    ns_row_set_subtitle (f->status, _("The password has at least 8 characters"));
    return;
  }

  NMConnection *conn = nm_simple_connection_new ();
  NMSetting *wifi = nm_setting_wireless_new ();
  if (ssid) {
    g_autoptr (GBytes) b = g_bytes_new (ssid, strlen (ssid));
    g_object_set (wifi, NM_SETTING_WIRELESS_SSID, b, NM_SETTING_WIRELESS_HIDDEN, TRUE, NULL);
    NMSetting *s = nm_setting_connection_new ();
    g_object_set (s, NM_SETTING_CONNECTION_ID, ssid, NULL);
    nm_connection_add_setting (conn, s);
  }
  nm_connection_add_setting (conn, wifi);
  if (f->sec_i != SEC_NONE) {
    NMSetting *sec = nm_setting_wireless_security_new ();
    const char *mgmt = f->sec_i == SEC_EAP ? "wpa-eap" : f->sec_i == SEC_SAE ? "sae" : "wpa-psk";
    g_object_set (sec, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, mgmt, NULL);
    if (f->sec_i != SEC_EAP)
      g_object_set (sec, NM_SETTING_WIRELESS_SECURITY_PSK, pass, NULL);
    nm_connection_add_setting (conn, sec);
  }
  if (f->sec_i == SEC_EAP) {
    NMSetting8021x *x = NM_SETTING_802_1X (nm_setting_802_1x_new ());
    nm_setting_802_1x_add_eap_method (x, eap_values[f->eap_i]);
    g_object_set (x, NM_SETTING_802_1X_IDENTITY, value_or_null (f->ident), NULL);
    if (f->eap_i != EAP_TLS)
      g_object_set (x, NM_SETTING_802_1X_PASSWORD, pass, NULL);
    if (f->eap_i == EAP_PEAP || f->eap_i == EAP_TTLS)
      g_object_set (x, NM_SETTING_802_1X_PHASE2_AUTH, phase2_values[f->phase2_i],
                    NM_SETTING_802_1X_ANONYMOUS_IDENTITY, value_or_null (f->anon), NULL);
    if (f->eap_i != EAP_PWD) {
      if (f->ca_i == CA_SYSTEM)
        g_object_set (x, NM_SETTING_802_1X_SYSTEM_CA_CERTS, TRUE, NULL);
      else if (f->ca_i == CA_FILE && f->ca_path &&
               !nm_setting_802_1x_set_ca_cert (x, f->ca_path, NM_SETTING_802_1X_CK_SCHEME_PATH, NULL, &err)) {
        row_error (f->status, _("CA certificate"), err);
        g_object_unref (x);
        g_object_unref (conn);
        return;
      }
      if (f->ca_i != CA_NONE && value_or_null (f->domain))
        g_object_set (x, NM_SETTING_802_1X_DOMAIN_SUFFIX_MATCH, value_or_null (f->domain), NULL);
    }
    if (f->eap_i == EAP_TLS) {
      if (!f->cert_path || !f->key_path) {
        ns_row_set_subtitle (f->status, _("TLS needs your certificate and its private key"));
        g_object_unref (x);
        g_object_unref (conn);
        return;
      }
      if (!nm_setting_802_1x_set_client_cert (x, f->cert_path, NM_SETTING_802_1X_CK_SCHEME_PATH, NULL, &err) ||
          !nm_setting_802_1x_set_private_key (x, f->key_path, value_or_null (f->keypass),
                                              NM_SETTING_802_1X_CK_SCHEME_PATH, NULL, &err)) {
        row_error (f->status, _("Certificate"), err);
        g_object_unref (x);
        g_object_unref (conn);
        return;
      }
    }
    nm_connection_add_setting (conn, NM_SETTING (x));
  }
  ns_row_set_subtitle (f->status, _("Connecting…"));
  nm_client_add_and_activate_connection_async (client, conn, f->dev, f->ap_path, NULL, form_added,
                                               g_object_ref (f->status));
  g_object_unref (conn);
}

/* `ap_path` NULL: a hidden network, its name and security typed in; else that access point (an enterprise one) */
static void
join_form (NMDevice *dev, const char *ap_path, const char *ssid)
{
  GtkWidget *c;
  g_autofree char *title = ssid ? g_strdup (ssid) : g_strdup (_("Add network"));
  NsPage *page = ns_page_new (title, &c);
  Form *f = g_new0 (Form, 1);
  f->dev = g_object_ref (dev);
  f->ap_path = g_strdup (ap_path);
  g_object_set_data_full (G_OBJECT (page), "ns-form", f, (GDestroyNotify) form_free);

  GtkWidget *g = ns_group (c, NULL);
  if (!ap_path) {
    f->name = ns_row_value (g, _("Network name"), NULL, FALSE, NULL, NULL);
    f->sec_i = SEC_PSK;
    f->sec = ns_row_pick_in (g, _("Security"), "Wi-Fi security", sec_labels, f->sec_i, sec_picked, f);
  } else {
    f->sec_i = SEC_EAP;
  }
  f->eap = ns_row_pick_names (g, _("Method"), eap_labels, f->eap_i, eap_picked, f);
  f->phase2 = ns_row_pick_names (g, _("Inner authentication"), phase2_labels, f->phase2_i, phase2_picked, f);
  f->ident = ns_row_value (g, _("Identity"), NULL, FALSE, NULL, NULL);
  f->anon = ns_row_value (g, _("Anonymous identity"), NULL, FALSE, NULL, NULL);
  f->pass = ns_row_value (g, _("Password"), NULL, TRUE, NULL, NULL);

  g = f->certs = ns_group (c, NULL);
  f->ca = ns_row_pick (g, _("CA certificate"), ca_labels, f->ca_i, ca_picked, f);
  f->domain = ns_row_value (g, _("Domain"), NULL, FALSE, NULL, NULL);
  f->cert = ns_row (g, NULL, _("Your certificate"), _("Choose a file"));
  ns_row_on_activate (f->cert, cert_tapped, f);
  f->key = ns_row (g, NULL, _("Private key"), _("Choose a file"));
  ns_row_on_activate (f->key, key_tapped, f);
  f->keypass = ns_row_value (g, _("Private key password"), NULL, TRUE, NULL, NULL);

  g = ns_group (c, NULL);
  f->status = ns_row_button (g, _("Connect"), FALSE, form_connect, f);
  form_update (f);
  ns_push (page);
}

static void
hidden_tapped (GtkWidget *row, gpointer data)
{
  NsPage *page = g_object_get_data (G_OBJECT (row), "ns-page");
  Wifi *w = g_object_get_data (G_OBJECT (page), "wifi");
  if (w->dev)
    join_form (NM_DEVICE (w->dev), NULL, NULL);
}

/* ---- Wi-Fi hotspot ---- */

/* The hotspot is the first access-point Wi-Fi connection the device can take, whatever it is called: one set up
 * earlier, by this page or by another app (Phosh's hotspot tile named its "Phosh Hotspot"), stays the phone's
 * hotspot with its name and password. Only when there is none yet does this page make one ("Hotspot", WPA2,
 * shared IPv4) the first time it is turned on. */
typedef struct {
  NMDeviceWifi       *dev;
  NMRemoteConnection *conn;
  GtkWidget          *power, *name, *pass, *band, *clients, *none;
  guint               poll;
} Hot;

static const char *const band_labels[] = { N_("Automatic"), N_("2.4 GHz"), N_("5 GHz"), NULL };
static const char *const band_values[] = { NULL, "bg", "a" };

static void
hot_free (Hot *h)
{
  if (h->poll)
    g_source_remove (h->poll);
  g_clear_object (&h->dev);
  g_clear_object (&h->conn);
  g_free (h);
}

static NMRemoteConnection *
hot_conn (NMDeviceWifi *dev)
{
  const GPtrArray *all = nm_client_get_connections (client);
  for (guint i = 0; i < all->len; i++) {
    NMSettingWireless *s = nm_connection_get_setting_wireless (all->pdata[i]);
    if (s && !g_strcmp0 (nm_setting_wireless_get_mode (s), NM_SETTING_WIRELESS_MODE_AP) &&
        nm_device_connection_compatible (NM_DEVICE (dev), all->pdata[i], NULL))
      return all->pdata[i];
  }
  return NULL;
}

static NMActiveConnection *
hot_active (Hot *h)
{
  NMActiveConnection *ac = h->dev ? nm_device_get_active_connection (NM_DEVICE (h->dev)) : NULL;
  return ac && h->conn && nm_active_connection_get_connection (ac) == h->conn ? ac : NULL;
}

static char *
random_key (void)
{
  static const char chars[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  char k[11];
  for (guint i = 0; i < 10; i++)
    k[i] = chars[g_random_int_range (0, sizeof chars - 1)];
  k[10] = 0;
  return g_strdup (k);
}

static void
secrets_got (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GVariant) v = nm_remote_connection_get_secrets_finish (NM_REMOTE_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) sec = v ? g_variant_lookup_value (v, NM_SETTING_WIRELESS_SECURITY_SETTING_NAME,
                                                         G_VARIANT_TYPE_VARDICT) : NULL;
  const char *psk = NULL;
  if (sec && g_variant_lookup (sec, NM_SETTING_WIRELESS_SECURITY_PSK, "&s", &psk))
    ns_row_value_set (row, psk);
  g_object_unref (row);
}

/* who is on it: dnsmasq's leases, which NetworkManager keeps per interface */
static gboolean
hot_clients (gpointer page)
{
  Hot *h = g_object_get_data (page, "hot");
  ns_group_clear (h->clients);
  guint n = 0;
  if (hot_active (h)) {
    g_autofree char *path = g_strdup_printf ("/var/lib/NetworkManager/dnsmasq-%s.leases",
                                             nm_device_get_iface (NM_DEVICE (h->dev)));
    g_autofree char *t = NULL;
    g_file_get_contents (path, &t, NULL, NULL);
    g_auto (GStrv) lines = g_strsplit (t ? t : "", "\n", -1);
    for (guint i = 0; lines[i]; i++) {
      g_auto (GStrv) f = g_strsplit (lines[i], " ", 5);
      if (g_strv_length (f) < 4)
        continue;
      ns_row (h->clients, "computer-symbolic", g_strcmp0 (f[3], "*") ? f[3] : f[2], f[2]);
      n++;
    }
  }
  ns_group_set_visible (h->clients, n > 0);
  return G_SOURCE_CONTINUE;
}

static void
hot_fill (NsPage *page)
{
  Hot *h = g_object_get_data (G_OBJECT (page), "hot");
  if (!h->dev) {
    const GPtrArray *devs = nm_client_get_devices (client);
    for (guint i = 0; i < devs->len && !h->dev; i++)
      if (NM_IS_DEVICE_WIFI (devs->pdata[i]) &&
          nm_device_wifi_get_capabilities (devs->pdata[i]) & NM_WIFI_DEVICE_CAP_AP)
        h->dev = g_object_ref (devs->pdata[i]);
    gtk_widget_set_visible (h->none, !h->dev && !net_down ());
    gtk_widget_set_sensitive (h->power, h->dev != NULL);
    if (!h->dev)
      return;
    g_signal_connect_object (h->dev, "state-changed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (client, "notify::active-connections", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (client, "connection-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  }
  NMRemoteConnection *conn = hot_conn (h->dev);
  if (conn != h->conn) {
    g_set_object (&h->conn, conn);
    if (conn) {
      NMSettingWireless *s = nm_connection_get_setting_wireless (NM_CONNECTION (conn));
      GBytes *b = nm_setting_wireless_get_ssid (s);
      g_autofree char *ssid = b ? nm_utils_ssid_to_utf8 (g_bytes_get_data (b, NULL), g_bytes_get_size (b)) : NULL;
      ns_row_value_set (h->name, ssid);
      const char *band = nm_setting_wireless_get_band (s);
      guint bi = !g_strcmp0 (band, "bg") ? 1 : !g_strcmp0 (band, "a") ? 2 : 0;
      ns_row_pick_select (h->band, bi);
      g_object_set_data (G_OBJECT (h->band), "ns-band", GUINT_TO_POINTER (bi));
      nm_remote_connection_get_secrets_async (conn, NM_SETTING_WIRELESS_SECURITY_SETTING_NAME, NULL, secrets_got,
                                              g_object_ref (h->pass));
    }
  }
  NMActiveConnection *ac = hot_active (h);
  NMActiveConnectionState st = ac ? nm_active_connection_get_state (ac) : NM_ACTIVE_CONNECTION_STATE_UNKNOWN;
  ns_switch_quiet (ns_row_get_switch (h->power), ac != NULL);
  ns_row_set_subtitle (h->power, st == NM_ACTIVE_CONNECTION_STATE_ACTIVATED ? _("On")
                                 : st == NM_ACTIVE_CONNECTION_STATE_ACTIVATING ? _("Starting…") : _("Off"));
  hot_clients (page);
}

static NMConnection *
hot_new (Hot *h)
{
  NMConnection *conn = nm_simple_connection_new ();
  NMSetting *s = nm_setting_connection_new ();
  g_object_set (s, NM_SETTING_CONNECTION_ID, "Hotspot", NM_SETTING_CONNECTION_AUTOCONNECT, FALSE, NULL);
  nm_connection_add_setting (conn, s);
  const char *name = ns_row_value_get (h->name);
  g_autoptr (GBytes) ssid = g_bytes_new (name, strlen (name));
  s = nm_setting_wireless_new ();
  guint bi = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (h->band), "ns-band"));
  g_object_set (s, NM_SETTING_WIRELESS_MODE, NM_SETTING_WIRELESS_MODE_AP, NM_SETTING_WIRELESS_SSID, ssid,
                NM_SETTING_WIRELESS_BAND, band_values[bi], NULL);
  nm_connection_add_setting (conn, s);
  NMSettingWirelessSecurity *sec = NM_SETTING_WIRELESS_SECURITY (nm_setting_wireless_security_new ());
  nm_setting_wireless_security_add_proto (sec, "rsn");
  nm_setting_wireless_security_add_pairwise (sec, "ccmp");
  nm_setting_wireless_security_add_group (sec, "ccmp");
  g_object_set (sec, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, "wpa-psk", NM_SETTING_WIRELESS_SECURITY_PSK,
                ns_row_value_get (h->pass), NULL);
  nm_connection_add_setting (conn, NM_SETTING (sec));
  s = nm_setting_ip4_config_new ();
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, NM_SETTING_IP4_CONFIG_METHOD_SHARED, NULL);
  nm_connection_add_setting (conn, s);
  s = nm_setting_ip6_config_new ();
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, NM_SETTING_IP6_CONFIG_METHOD_IGNORE, NULL);
  nm_connection_add_setting (conn, s);
  return conn;
}

static void
hot_power (GtkWidget *sw, GParamSpec *ps, gpointer page)
{
  Hot *h = g_object_get_data (page, "hot");
  if (ns_switch_syncing (GTK_WIDGET (sw)) || !h->dev)
    return;
  NMActiveConnection *ac = hot_active (h);
  if (!ns_switch_get_active (sw)) {
    if (ac)
      nm_client_deactivate_connection_async (client, ac, NULL, NULL, NULL);
    return;
  }
  ns_row_set_subtitle (h->power, _("Starting…"));
  if (h->conn) {
    nm_client_activate_connection_async (client, NM_CONNECTION (h->conn), NM_DEVICE (h->dev), NULL, NULL,
                                         activated, g_object_ref (h->power));
  } else {
    g_autoptr (NMConnection) conn = hot_new (h);
    nm_client_add_and_activate_connection_async (client, conn, NM_DEVICE (h->dev), NULL, NULL, added_activated,
                                                 g_object_ref (h->power));
  }
}

/* a change to the saved hotspot; if it is on, it starts again with it */
static void
hot_committed (GObject *src, GAsyncResult *res, gpointer page)
{
  Hot *h = g_object_get_data (page, "hot");
  g_autoptr (GError) err = NULL;
  if (!nm_remote_connection_commit_changes_finish (NM_REMOTE_CONNECTION (src), res, &err))
    row_error (h->power, _("Could not save it"), err);
  else if (hot_active (h))
    nm_client_activate_connection_async (client, NM_CONNECTION (h->conn), NM_DEVICE (h->dev), NULL, NULL,
                                         activated, g_object_ref (h->power));
  g_object_unref (page);
}

static void
hot_save (NsPage *page)
{
  Hot *h = g_object_get_data (G_OBJECT (page), "hot");
  if (!h->conn)
    return;
  NMConnection *c = NM_CONNECTION (h->conn);
  const char *name = ns_row_value_get (h->name);
  g_autoptr (GBytes) ssid = g_bytes_new (name, strlen (name));
  guint bi = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (h->band), "ns-band"));
  g_object_set (nm_connection_get_setting_wireless (c), NM_SETTING_WIRELESS_SSID, ssid, NM_SETTING_WIRELESS_BAND,
                band_values[bi], NULL);
  NMSettingWirelessSecurity *sec = nm_connection_get_setting_wireless_security (c);
  if (sec)
    g_object_set (sec, NM_SETTING_WIRELESS_SECURITY_KEY_MGMT, "wpa-psk", NM_SETTING_WIRELESS_SECURITY_PSK,
                  ns_row_value_get (h->pass), NULL);
  nm_remote_connection_commit_changes_async (h->conn, TRUE, NULL, hot_committed, g_object_ref (page));
}

static void
hot_name_changed (const char *text, gpointer page)
{
  Hot *h = g_object_get_data (page, "hot");
  if (!*text) {
    g_autofree char *host = g_hostname_to_ascii (g_get_host_name ());
    ns_row_value_set (h->name, host);
  }
  hot_save (page);
}

static void
hot_pass_changed (const char *text, gpointer page)
{
  Hot *h = g_object_get_data (page, "hot");
  if (strlen (text) < 8 || strlen (text) > 63) {
    ns_row_set_subtitle (h->pass, _("8 to 63 characters: not changed"));
    if (h->conn)
      nm_remote_connection_get_secrets_async (h->conn, NM_SETTING_WIRELESS_SECURITY_SETTING_NAME, NULL,
                                              secrets_got, g_object_ref (h->pass));
    return;
  }
  hot_save (page);
}

static void
hot_band_picked (GtkWidget *row, guint i, gpointer page)
{
  g_object_set_data (G_OBJECT (row), "ns-band", GUINT_TO_POINTER (i));
  hot_save (page);
}

void
ns_page_hotspot (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Wi-Fi hotspot"), &c);
  net_note (c);
  Hot *h = g_new0 (Hot, 1);
  g_object_set_data_full (G_OBJECT (page), "hot", h, (GDestroyNotify) hot_free);
  ns_later_init (page, hot_fill);

  GtkWidget *g = ns_group (c, NULL);
  h->power = ns_row_toggle (g, NULL, _("Use Wi-Fi hotspot"), _("Off"));
  g_signal_connect (ns_row_get_switch (h->power), "notify::active", G_CALLBACK (hot_power), page);
  h->none = ns_note (c, ns_device_text (_("This phone's Wi-Fi cannot be an access point."),
                                        _("This tablet's Wi-Fi cannot be an access point.")));
  gtk_widget_set_visible (h->none, FALSE);

  g = ns_group (c, NULL);
  g_autofree char *host = g_hostname_to_ascii (g_get_host_name ());
  h->name = ns_row_value (g, _("Network name"), host, FALSE, hot_name_changed, page);
  g_autofree char *key = random_key ();
  h->pass = ns_row_value (g, _("Password"), key, FALSE, hot_pass_changed, page);
  h->band = ns_row_pick (g, _("Band"), band_labels, 0, hot_band_picked, page);

  h->clients = ns_group (c, _("Connected devices"));
  ns_group_set_visible (h->clients, FALSE);
  ns_note (c, ns_device_text (_("Other devices use the phone's mobile data. Wi-Fi is off while the hotspot is on."),
                              _("Other devices use the tablet's mobile data. Wi-Fi is off while the hotspot is on.")));
  h->poll = g_timeout_add_seconds (5, hot_clients, page);
  with_client (page, hot_fill);
  ns_push (page);
}

/* ---- SIMs: the mobile network ---- */

typedef struct {
  GtkWidget        *data, *apns, *info, *modes, *mode_note;
  GDBusConnection  *bus;
  char             *modem_path;
  NsMobileModes    *mode_list;
  char             *sim_id, *sim_operator;   /* the SIM's ICCID and operator code, for a new APN: NULL not known */
} Mobile;

static void
mobile_free (Mobile *m)
{
  g_clear_pointer (&m->mode_list, ns_mobile_modes_free);
  g_clear_object (&m->bus);
  g_free (m->modem_path);
  g_free (m->sim_id);
  g_free (m->sim_operator);
  g_free (m);
}

static NMDevice *
modem (void)
{
  const GPtrArray *devs = nm_client_get_devices (client);
  for (guint i = 0; i < devs->len; i++)
    if (NM_IS_DEVICE_MODEM (devs->pdata[i]))
      return devs->pdata[i];
  return NULL;
}

static void
apn_tapped (GtkWidget *row, gpointer conn)
{
  NMDevice *dev = modem ();
  ns_row_set_subtitle (row, _("Connecting…"));
  nm_client_activate_connection_async (client, conn, dev, NULL, NULL, activated, g_object_ref (row));
}

/* ---- an access point name: Android's APN editor ----
 *
 * Opened from an APN's gear, or from New APN, under Access point names: the name, the APN, the username, the password,
 * the authentication type and the APN protocol (ns-apn.h says where each goes in the NetworkManager profile, and what
 * NetworkManager makes of it for the modem's bearer). Save writes them all at once, only when the name and the APN
 * are right (ns_apn_check; Save says what is wrong), then the editor closes; a profile in use is activated again, so
 * that the change applies. Cancel and Back leave the profile as it was; Delete APN deletes it, after asking. A new
 * one is pinned to the SIM in the phone, as session/sim-apn's are, and is not activated: a tap on its row does that,
 * as on Android. The password is a secret: it is never read back or shown (an edit says Unchanged until a new one is
 * typed), never logged, and stored system-owned, as the Wi-Fi passwords are. */

typedef struct {
  NMRemoteConnection *conn;           /* NULL: a new one, which Save adds */
  NsApn              *apn;
  NsApnAuth           auth_own;       /* the profile's own type and protocol: the pickers' last choice where they */
  NsApnIp             ip_own;         /* are none of Android's (Not set, MSCHAPv2; neither family) */
  char               *sim_id, *sim_operator;
  GtkWidget          *save, *remove;
} ApnEdit;

static void
apn_edit_free (ApnEdit *e)
{
  g_clear_object (&e->conn);
  ns_apn_free (e->apn);
  g_free (e->sim_id);
  g_free (e->sim_operator);
  g_free (e);
}

/* something was changed: Save can save it */
static void
apn_changed (ApnEdit *e)
{
  gtk_widget_set_sensitive (e->save, TRUE);
  ns_row_set_subtitle (e->save, NULL);
}

/* a text field: which one of the form the row's text goes to */
typedef struct {
  ApnEdit  *e;
  char    **slot;
} ApnField;

static void
apn_field_changed (const char *text, gpointer data)
{
  ApnField *f = data;
  g_free (*f->slot);
  *f->slot = g_strdup (text);
  apn_changed (f->e);
}

static GtkWidget *
apn_field (GtkWidget *g, ApnEdit *e, const char *title, char **slot)
{
  ApnField *f = g_new0 (ApnField, 1);
  f->e = e;
  f->slot = slot;
  GtkWidget *r = ns_row_value (g, title, *slot, FALSE, apn_field_changed, f);
  g_object_set_data_full (G_OBJECT (r), "ns-field", f, g_free);
  return r;
}

static void
apn_password_changed (const char *text, gpointer data)
{
  ApnEdit *e = data;
  ns_apn_set_password (e->apn, text);
  apn_changed (e);
}

static void
apn_auth_picked (GtkWidget *row, guint i, gpointer data)
{
  ApnEdit *e = data;
  e->apn->auth = i < NS_APN_AUTH_CHOICES ? (NsApnAuth) i : e->auth_own;
  apn_changed (e);
}

static void
apn_ip_picked (GtkWidget *row, guint i, gpointer data)
{
  ApnEdit *e = data;
  e->apn->ip = i < NS_APN_IP_CHOICES ? (NsApnIp) i : e->ip_own;
  apn_changed (e);
}

static const char *
apn_problem_text (NsApnProblem problem)
{
  switch (problem) {
  case NS_APN_NO_NAME:
    /* TRANSLATORS: Android's error_name_empty; "Name" is the field's title */
    return _("The Name field can't be empty.");
  case NS_APN_NO_APN:
    /* TRANSLATORS: Android's error_apn_empty */
    return _("The APN can't be empty.");
  case NS_APN_APN_TOO_LONG:
    return _("The APN can have at most 64 characters.");
  case NS_APN_APN_BAD_CHARS:
    /* TRANSLATORS: NetworkManager's rule for an APN: the Latin letters, the digits and these three marks */
    return _("The APN can only have the letters A to Z, digits, dots (.), hyphens (-) and underscores (_).");
  case NS_APN_OK:
  default:
    return NULL;
  }
}

static void
apn_saved (GObject *src, GAsyncResult *res, gpointer page)
{
  ApnEdit *e = g_object_get_data (page, "apn-edit");
  g_autoptr (GError) err = NULL;
  if (ns_apn_save_finish (res, &err)) {
    ns_pop (page);
  } else {
    row_error (e->save, _("Could not save it"), err);
    gtk_widget_set_sensitive (e->save, TRUE);
  }
  g_object_unref (page);
}

static void
apn_save (GtkWidget *row, gpointer page)
{
  ApnEdit *e = g_object_get_data (page, "apn-edit");
  NsApnProblem problem = ns_apn_check (e->apn);
  g_autoptr (GError) err = NULL;
  g_autoptr (NMConnection) made = NULL;
  if (problem == NS_APN_OK && !e->conn)
    made = ns_apn_new_profile (e->apn, e->sim_id, e->sim_operator, &problem, &err);
  if (problem != NS_APN_OK) {
    ns_row_set_subtitle (e->save, apn_problem_text (problem));
    return;
  }
  if (err) {
    row_error (e->save, _("Could not save it"), err);
    return;
  }
  gtk_widget_set_sensitive (e->save, FALSE);
  ns_row_set_subtitle (e->save, _("Saving…"));
  if (made)
    ns_apn_add_async (client, made, NULL, apn_saved, g_object_ref (page));
  else
    ns_apn_save_async (client, e->conn, e->apn, modem (), NULL, apn_saved, g_object_ref (page));
}

static void
apn_cancel (GtkWidget *row, gpointer data)
{
  ns_pop (row);
}

static void
apn_deleted (GObject *src, GAsyncResult *res, gpointer page)
{
  ApnEdit *e = g_object_get_data (page, "apn-edit");
  g_autoptr (GError) err = NULL;
  if (nm_remote_connection_delete_finish (NM_REMOTE_CONNECTION (src), res, &err)) {
    ns_pop (page);
  } else {
    row_error (e->remove, _("Could not delete it"), err);
    gtk_widget_set_sensitive (e->remove, TRUE);
  }
  g_object_unref (page);
}

static void
apn_delete_answered (gboolean yes, gpointer page)
{
  ApnEdit *e = g_object_get_data (page, "apn-edit");
  if (!yes || !e->conn)
    return;
  gtk_widget_set_sensitive (e->remove, FALSE);
  nm_remote_connection_delete_async (e->conn, NULL, apn_deleted, g_object_ref (page));
}

static void
apn_delete (GtkWidget *row, gpointer page)
{
  ns_confirm (row, _("Delete this APN?"), NULL, _("Delete"), TRUE, apn_delete_answered, page);
}

/* its profile deleted elsewhere (nmcli): nothing left to edit */
static void
apn_edit_fill (NsPage *page)
{
  ApnEdit *e = g_object_get_data (G_OBJECT (page), "apn-edit");
  if (e->conn && !nm_client_get_connection_by_uuid (client, nm_connection_get_uuid (NM_CONNECTION (e->conn))))
    ns_pop (GTK_WIDGET (page));
}

/* `conn` NULL: a new APN, for the SIM `sim_id` of the operator `sim_operator` where they are known */
static void
apn_edit (NMRemoteConnection *conn, const char *sim_id, const char *sim_operator)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Edit access point"), &c);
  net_note (c);
  ApnEdit *e = g_new0 (ApnEdit, 1);
  e->conn = conn ? g_object_ref (conn) : NULL;
  e->apn = ns_apn_read (NM_CONNECTION (conn));
  e->auth_own = e->apn->auth;
  e->ip_own = e->apn->ip;
  e->sim_id = g_strdup (sim_id);
  e->sim_operator = g_strdup (sim_operator);
  g_object_set_data_full (G_OBJECT (page), "apn-edit", e, (GDestroyNotify) apn_edit_free);
  ns_later_init (page, apn_edit_fill);

  GtkWidget *g = ns_group (c, NULL);
  /* TRANSLATORS: an access point name's own name (Android's apn_name), not a person's */
  apn_field (g, e, C_("APN", "Name"), &e->apn->name);
  apn_field (g, e, "APN", &e->apn->apn);
  apn_field (g, e, _("Username"), &e->apn->username);
  GtkWidget *pass = ns_row_value (g, _("Password"), NULL, TRUE, apn_password_changed, e);
  /* the stored one is never read back: kept, as the row says, until a new one is typed */
  if (conn)
    /* TRANSLATORS: a password row's state while editing: the stored password stays */
    ns_row_set_subtitle (pass, _("Unchanged"));

  /* Android's four authentication types and three protocols, then the profile's own where it has another */
  g_autofree char *names = e->apn->auth == NS_APN_AUTH_OTHER ? ns_apn_auth_names (NM_CONNECTION (conn)) : NULL;
  const char *auth_labels[] = { C_("APN authentication", "None"), "PAP", "CHAP", _("PAP or CHAP"),
                                e->apn->auth == NS_APN_AUTH_NOT_SET ? _("Not set") : names, NULL };
  ns_row_pick_names (g, _("Authentication type"), auth_labels, MIN ((guint) e->apn->auth, NS_APN_AUTH_CHOICES),
                     apn_auth_picked, e);
  const char *ip_labels[] = { "IPv4", "IPv6", "IPv4/IPv6", e->apn->ip == NS_APN_IP_NONE ? _("Off") : NULL, NULL };
  ns_row_pick_names (g, _("APN protocol"), ip_labels, e->apn->ip, apn_ip_picked, e);

  g = ns_group (c, NULL);
  e->save = ns_row_button (g, _("Save"), FALSE, apn_save, page);
  /* an edit once something changed; a new one at once (Save says what is missing) */
  gtk_widget_set_sensitive (e->save, conn == NULL);
  ns_row_button (g, _("Cancel"), FALSE, apn_cancel, NULL);
  if (conn) {
    e->remove = ns_row_button (g, _("Delete APN"), TRUE, apn_delete, page);
    g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  }
  ns_push (page);
}

static void
apn_gear (GtkButton *button, gpointer conn)
{
  if (client)
    apn_edit (conn, NULL, NULL);
}

static void
apn_new (GtkWidget *row, gpointer page)
{
  Mobile *m = g_object_get_data (G_OBJECT (page), "mobile");
  if (client)
    apn_edit (NULL, m->sim_id, m->sim_operator);
}

static void
mobile_fill (NsPage *page)
{
  Mobile *m = g_object_get_data (G_OBJECT (page), "mobile");
  gboolean on = nm_client_wwan_get_enabled (client);
  ns_switch_quiet (ns_row_get_switch (m->data), on);
  NMDevice *dev = modem ();
  NMActiveConnection *ac = dev ? nm_device_get_active_connection (dev) : NULL;
  NMRemoteConnection *cur = ac ? nm_active_connection_get_connection (ac) : NULL;
  ns_row_set_subtitle (m->data, !dev ? _("No modem") : cur ? _("Connected") : on ? _("On") : _("Off"));

  ns_group_clear (m->apns);
  const GPtrArray *all = nm_client_get_connections (client);
  for (guint i = 0; i < all->len; i++) {
    NMConnection *conn = all->pdata[i];
    NMSettingGsm *gsm = nm_connection_get_setting_gsm (conn);
    if (!gsm)
      continue;
    const char *apn = nm_setting_gsm_get_apn (gsm);
    GtkWidget *r = ns_row (m->apns, NULL, nm_connection_get_id (conn),
                           cur == all->pdata[i] ? _("In use") : apn && *apn ? apn : _("Automatic APN"));
    /* a tap uses it, its gear edits it: Bluetooth's paired devices' way */
    GtkWidget *gear = vibeos_icon_button_new ("emblem-system-symbolic");
    gtk_accessible_update_property (GTK_ACCESSIBLE (gear), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Edit access point"), -1);
    g_signal_connect_data (gear, "clicked", G_CALLBACK (apn_gear), g_object_ref (conn),
                           (GClosureNotify) (void (*) (void)) g_object_unref, 0);
    ns_row_suffix (r, gear);
    g_object_set_data_full (G_OBJECT (r), "ns-conn", g_object_ref (conn), g_object_unref);
    if (dev)
      ns_row_on_activate (r, apn_tapped, conn);
    /* its name or APN changed (the editor's Save, nmcli): the row says so once libnm has it */
    g_signal_handlers_disconnect_by_func (conn, ns_later, page);
    g_signal_connect_object (conn, "changed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  }
  /* Android's New APN */
  ns_row_on_activate (ns_row (m->apns, NULL, _("New APN"), NULL), apn_new, page);
  ns_group_set_visible (m->apns, TRUE);
}

static void
mobile_data (GtkWidget *sw, GParamSpec *ps, gpointer data)
{
  if (!ns_switch_syncing (GTK_WIDGET (sw)) && client)
    set_nm_property ("WwanEnabled", ns_switch_get_active (sw));
}

static const char *
generation (guint32 tech)
{
  return tech & (1u << 15) ? "5G" : tech & (1u << 14) ? "4G" : tech & 0x3e0 ? "3G" : tech & 0x1e ? "2G" : NULL;
}

typedef struct {
  GDBusConnection *bus;
  char            *path;
  GtkWidget       *row;
  guint            index, previous;
} ModeSet;

static void
mode_set_free (ModeSet *set)
{
  g_clear_object (&set->bus);
  g_free (set->path);
  g_clear_object (&set->row);
  g_free (set);
}

static void
mode_set (GObject *src, GAsyncResult *res, gpointer data)
{
  ModeSet *set = data;
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &err);
  if (reply) {
    g_object_set_data (G_OBJECT (set->row), "ns-mode-index", GUINT_TO_POINTER (set->index));
    ns_row_pick_select (set->row, set->index);
  } else {
    ns_row_pick_select (set->row, set->previous);
    row_error (set->row, _("Could not set network mode"), err);
  }
  gtk_widget_set_sensitive (set->row, TRUE);
  mode_set_free (set);
}

static void
mode_picked (GtkWidget *row, guint index, gpointer data)
{
  Mobile *m = data;
  if (!m->bus || !m->modem_path || !m->mode_list || index >= m->mode_list->len)
    return;
  NsMobileMode *mode = g_ptr_array_index (m->mode_list, index);
  g_autoptr (GVariant) value = ns_mobile_mode_value (mode);
  ModeSet *set = g_new0 (ModeSet, 1);
  set->bus = g_object_ref (m->bus);
  set->path = g_strdup (m->modem_path);
  set->row = g_object_ref (row);
  set->index = index;
  set->previous = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "ns-mode-index"));
  ns_row_set_subtitle (row, _("Applying…"));
  gtk_widget_set_sensitive (row, FALSE);
  g_dbus_connection_call (set->bus, "org.freedesktop.ModemManager1", set->path,
                          "org.freedesktop.ModemManager1.Modem", "SetCurrentModes", value,
                          G_VARIANT_TYPE ("()"), G_DBUS_CALL_FLAGS_NONE, 20000, NULL, mode_set, set);
}

/* the SIM's ICCID and operator code (MCC and MNC), which a new APN is pinned to, as session/sim-apn pins its own */
static void
sim_got (GObject *src, GAsyncResult *res, gpointer page)
{
  Mobile *m = g_object_get_data (page, "mobile");
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) props = v ? g_variant_get_child_value (v, 0) : NULL;
  const char *id = NULL, *op = NULL;
  if (props) {
    g_variant_lookup (props, "SimIdentifier", "&s", &id);
    g_variant_lookup (props, "OperatorIdentifier", "&s", &op);
  }
  g_free (m->sim_id);
  m->sim_id = id && *id ? g_strdup (id) : NULL;
  g_free (m->sim_operator);
  m->sim_operator = op && *op ? g_strdup (op) : NULL;
  g_object_unref (page);
}

/* ModemManager's own answer: operator, signal, number */
static void
modems_got (GObject *src, GAsyncResult *res, gpointer page)
{
  Mobile *m = g_object_get_data (page, "mobile");
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  g_autoptr (GVariant) objs = NULL;
  if (v)
    objs = g_variant_get_child_value (v, 0);
  GVariantIter it;
  const char *path;
  GVariant *ifaces;
  gboolean any = FALSE;
  if (objs) {
    g_variant_iter_init (&it, objs);
    while (!any && g_variant_iter_next (&it, "{&o@a{sa{sv}}}", &path, &ifaces)) {
      g_autoptr (GVariant) mm = g_variant_lookup_value (ifaces, "org.freedesktop.ModemManager1.Modem",
                                                        G_VARIANT_TYPE_VARDICT);
      g_autoptr (GVariant) gpp = g_variant_lookup_value (ifaces, "org.freedesktop.ModemManager1.Modem.Modem3gpp",
                                                         G_VARIANT_TYPE_VARDICT);
      g_variant_unref (ifaces);
      if (!mm)
        continue;
      any = TRUE;

      g_clear_object (&m->bus);
      m->bus = g_object_ref (G_DBUS_CONNECTION (src));
      g_free (m->modem_path);
      m->modem_path = g_strdup (path);
      ns_group_clear (m->modes);
      g_clear_pointer (&m->mode_list, ns_mobile_modes_free);
      g_autoptr (GVariant) supported = g_variant_lookup_value (mm, "SupportedModes",
                                                               G_VARIANT_TYPE (NS_MOBILE_MODES_TYPE));
      g_autoptr (GVariant) current = g_variant_lookup_value (mm, "CurrentModes", G_VARIANT_TYPE ("(uu)"));
      if (supported && current) {
        g_autoptr (GError) err = NULL;
        m->mode_list = ns_mobile_modes_new (supported, current, &err);
        if (err)
          g_warning ("ModemManager network modes: %s", err->message);
      }
      if (m->mode_list && m->mode_list->len > 1) {
        g_auto (GStrv) labels = ns_mobile_modes_labels (m->mode_list);
        guint selected = ns_mobile_modes_current (m->mode_list, current);
        g_auto (GStrv) summaries = ns_mobile_modes_summaries (m->mode_list);
        GtkWidget *row = ns_row_pick_names (m->modes, _("Network mode"), (const char * const *) labels, selected,
                                            mode_picked, m);
        /* the row says the mode, and for 4G only (or 5G) that calls may not get through */
        ns_row_pick_set_summaries (row, (const char * const *) summaries);
        g_object_set_data (G_OBJECT (row), "ns-mode-index", GUINT_TO_POINTER (selected));
        ns_group_set_visible (m->modes, TRUE);
        gtk_widget_set_visible (m->mode_note, TRUE);
      } else {
        ns_group_set_visible (m->modes, FALSE);
        gtk_widget_set_visible (m->mode_note, FALSE);
      }

      const char *op = NULL, *sim = NULL, *imei = NULL, *model = NULL;
      guint32 tech = 0, q = 0;
      gboolean recent;
      g_autofree const char **nums = NULL;
      if (gpp) {
        g_variant_lookup (gpp, "OperatorName", "&s", &op);
        g_variant_lookup (gpp, "Imei", "&s", &imei);
      }
      g_variant_lookup (mm, "Sim", "&o", &sim);
      g_variant_lookup (mm, "Model", "&s", &model);
      g_variant_lookup (mm, "AccessTechnologies", "u", &tech);
      g_variant_lookup (mm, "SignalQuality", "(ub)", &q, &recent);
      g_variant_lookup (mm, "OwnNumbers", "^a&s", &nums);
      gboolean has_sim = sim && g_strcmp0 (sim, "/");
      if (has_sim)
        g_dbus_connection_call (G_DBUS_CONNECTION (src), "org.freedesktop.ModemManager1", sim,
                                "org.freedesktop.DBus.Properties", "GetAll",
                                g_variant_new ("(s)", "org.freedesktop.ModemManager1.Sim"), G_VARIANT_TYPE ("(a{sv})"),
                                G_DBUS_CALL_FLAGS_NONE, 5000, NULL, sim_got, g_object_ref (page));
      ns_row_info (m->info, _("SIM"), has_sim ? _("Inserted") : _("No SIM card"));
      if (op && *op)
        ns_row_info (m->info, _("Network operator"), op);
      if (generation (tech)) {
        /* TRANSLATORS: the mobile network's generation ("4G") and its signal strength in per cent */
        g_autofree char *t = g_strdup_printf (_("%s • %u%% signal"), generation (tech), q);
        ns_row_info (m->info, _("Network"), t);
      }
      if (nums && nums[0])
        ns_row_info (m->info, _("Phone number"), nums[0]);
      if (model)
        ns_row_info (m->info, _("Modem"), model);
      if (imei && *imei)
        ns_row_info (m->info, "IMEI", imei);
    }
  }
  if (!any)
    ns_row_info (m->info, _("Modem"), _("None found"));
  ns_group_set_visible (m->info, TRUE);
  g_object_unref (page);
}

static void
mobile_connect (NsPage *page)
{
  g_signal_connect_object (client, "notify::wwan-enabled", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "notify::active-connections", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
}

/* mobile_fill runs once the client is there; its signals are hooked up the first time */
static void
mobile_first (NsPage *page)
{
  mobile_connect (page);
  mobile_fill (page);
}

void
ns_page_mobile (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("SIMs"), &c);
  net_note (c);
  Mobile *m = g_new0 (Mobile, 1);
  g_object_set_data_full (G_OBJECT (page), "mobile", m, (GDestroyNotify) mobile_free);
  ns_later_init (page, mobile_fill);

  GtkWidget *g = ns_group (c, NULL);
  m->data = ns_row_toggle (g, NULL, _("Mobile data"), NULL);
  g_signal_connect (ns_row_get_switch (m->data), "notify::active", G_CALLBACK (mobile_data), NULL);
  /* Android's App data usage and Data warning & limit (vibeos-datausage) */
  GtkWidget *usage = ns_row (g, NULL, _("App data usage"), NULL);
  ns_row_on_activate (usage, ns_page_data_usage_mobile, NULL);
  ns_data_usage_summary (usage);
  ns_row_on_activate (ns_row (g, NULL, _("Data warning"), _("Usage cycle, warning")), ns_page_data_warning, NULL);
  GSettings *wwan = ns_page_settings (page, "org.gnome.settings-daemon.plugins.wwan");
  if (ns_has_key (wwan, "unlock-sim")) {
    ns_row_switch (g, _("Ask for the SIM PIN"), ns_device_text (_("When the phone starts"),
                                                                _("When the tablet starts")),
                   wwan, "unlock-sim");
  }
  m->apns = ns_group (c, _("Access point names"));
  ns_group_set_visible (m->apns, FALSE);
  m->modes = ns_group (c, NULL);
  ns_group_set_visible (m->modes, FALSE);
  m->mode_note = ns_note (c, _("The modem keeps this choice after a restart. If it finds no network, choose Automatic."));
  gtk_widget_set_visible (m->mode_note, FALSE);
  m->info = ns_group (c, _("SIM and network"));
  ns_group_set_visible (m->info, FALSE);

  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (bus)
    g_dbus_connection_call (bus, "org.freedesktop.ModemManager1", "/org/freedesktop/ModemManager1",
                            "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
                            G_VARIANT_TYPE ("(a{oa{sa{sv}}})"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, modems_got,
                            g_object_ref (page));
  with_client (page, mobile_first);
  ns_push (page);
}

/* ---- Network and VPN ---- */

typedef struct {
  GtkWidget *vpn, *other, *novpn;
} Network;

static void wired_tapped (GtkWidget *row, gpointer conn);

static NMActiveConnection *
active_for (NMConnection *conn)
{
  const GPtrArray *acs = nm_client_get_active_connections (client);
  for (guint i = 0; i < acs->len; i++)
    if ((NMConnection *) nm_active_connection_get_connection (acs->pdata[i]) == conn)
      return acs->pdata[i];
  return NULL;
}

static void
conn_switched (GtkWidget *sw, GParamSpec *ps, NMConnection *conn)
{
  if (ns_switch_syncing (GTK_WIDGET (sw)))
    return;
  NMActiveConnection *ac = active_for (conn);
  if (ns_switch_get_active (sw) && !ac)
    nm_client_activate_connection_async (client, conn, NULL, NULL, NULL, activated,
                                         g_object_ref (gtk_widget_get_ancestor (GTK_WIDGET (sw),
                                                                                GTK_TYPE_LIST_BOX_ROW)));
  else if (!ns_switch_get_active (sw) && ac)
    nm_client_deactivate_connection_async (client, ac, NULL, NULL, NULL);
}

static void
network_fill (NsPage *page)
{
  Network *n = g_object_get_data (G_OBJECT (page), "network");
  ns_group_clear (n->vpn);
  ns_group_clear (n->other);
  const GPtrArray *all = nm_client_get_connections (client);
  guint vpns = 0, others = 0;
  for (guint i = 0; i < all->len; i++) {
    NMConnection *conn = all->pdata[i];
    const char *type = nm_connection_get_connection_type (conn);
    gboolean vpn = !g_strcmp0 (type, NM_SETTING_VPN_SETTING_NAME) || !g_strcmp0 (type, NM_SETTING_WIREGUARD_SETTING_NAME);
    gboolean wired = !g_strcmp0 (type, NM_SETTING_WIRED_SETTING_NAME);
    if (!vpn && !wired)
      continue;
    NMActiveConnection *ac = active_for (conn);
    NMActiveConnectionState st = ac ? nm_active_connection_get_state (ac) : NM_ACTIVE_CONNECTION_STATE_UNKNOWN;
    const char *say = st == NM_ACTIVE_CONNECTION_STATE_ACTIVATED ? _("Connected")
                    : st == NM_ACTIVE_CONNECTION_STATE_ACTIVATING ? _("Connecting…") : vpn ? _("VPN") : _("Wired");
    GtkWidget *r;
    if (vpn) {
      r = ns_row_toggle (n->vpn, "network-vpn-symbolic", nm_connection_get_id (conn), say);
    } else {
      /* a tap opens its details (its addresses, IPv4 and IPv6); the switch connects and disconnects on its own */
      r = ns_row (n->other, "network-wired-symbolic", nm_connection_get_id (conn), say);
      ns_row_add_switch (r, TRUE);
      ns_row_on_activate (r, wired_tapped, conn);
    }
    GtkWidget *sw = ns_row_get_switch (r);
    ns_switch_quiet (sw, ac != NULL);
    g_object_set_data_full (G_OBJECT (r), "ns-conn", g_object_ref (conn), g_object_unref);
    g_signal_connect (sw, "notify::active", G_CALLBACK (conn_switched), conn);
    vpn ? vpns++ : others++;
  }
  gtk_widget_set_visible (n->novpn, vpns == 0);
  ns_group_set_visible (n->vpn, vpns > 0);
  ns_group_set_visible (n->other, others > 0);
}

static const char *const proxy_modes[] = { "none", "auto", "manual", NULL };
static const char *const proxy_labels[] = { N_("Off"), N_("Automatic (configuration URL)"), N_("Manual"), NULL };

static void
proxy_mode (GSettings *s, const char *key, GtkWidget *group)
{
  g_autofree char *m = g_settings_get_string (s, "mode");
  for (GtkWidget *r = gtk_widget_get_first_child (group); r; r = gtk_widget_get_next_sibling (r)) {
    const char *only = g_object_get_data (G_OBJECT (r), "ns-mode");
    if (only)
      gtk_widget_set_visible (r, !g_strcmp0 (only, m));
  }
}

static void
proxy_rows (NsPage *page, GtkWidget *c)
{
  GSettings *proxy = ns_page_settings (page, "org.gnome.system.proxy");
  GSettings *http = ns_page_settings (page, "org.gnome.system.proxy.http");
  GSettings *https = ns_page_settings (page, "org.gnome.system.proxy.https");
  if (!proxy)
    return;
  GtkWidget *g = ns_group (c, _("Proxy"));
  ns_row_choice (g, _("Proxy"), proxy, "mode", proxy_modes, proxy_labels);
  GtkWidget *r = ns_row_entry (g, _("Configuration URL"), proxy, "autoconfig-url");
  g_object_set_data (G_OBJECT (r), "ns-mode", "auto");
  if (http) {
    r = ns_row_entry (g, _("HTTP proxy"), http, "host");
    g_object_set_data (G_OBJECT (r), "ns-mode", "manual");
    r = ns_row_entry (g, _("HTTP port"), http, "port");
    g_object_set_data (G_OBJECT (r), "ns-mode", "manual");
  }
  if (https) {
    r = ns_row_entry (g, _("HTTPS proxy"), https, "host");
    g_object_set_data (G_OBJECT (r), "ns-mode", "manual");
    r = ns_row_entry (g, _("HTTPS port"), https, "port");
    g_object_set_data (G_OBJECT (r), "ns-mode", "manual");
  }
  proxy_mode (proxy, NULL, g);
  g_signal_connect_object (proxy, "changed::mode", G_CALLBACK (proxy_mode), g, 0);
}

/* a WireGuard .conf (NetworkManager's own), or an OpenVPN .ovpn when its plugin is installed: nmcli imports them */
static gboolean
has_openvpn (void)
{
  return g_file_test ("/usr/lib/NetworkManager/VPN/nm-openvpn-service.name", G_FILE_TEST_EXISTS);
}

static void
imported (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autofree char *out = NULL, *err_text = NULL;
  g_autoptr (GError) err = NULL;
  if (!g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, &err_text, &err))
    row_error (row, _("Could not import it"), err);
  else if (!g_subprocess_get_successful (G_SUBPROCESS (src)))
    ns_row_set_subtitle (row, err_text && *err_text ? g_strstrip (err_text) : _("Could not import it"));
  else
    ns_row_set_subtitle (row, _("Imported"));
  g_object_unref (row);
}

static void
vpn_chosen (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (src), res, NULL);
  g_autofree char *path = file ? g_file_get_path (file) : NULL;
  g_autofree char *t = NULL;
  if (!path || !g_file_get_contents (path, &t, NULL, NULL)) {
    g_object_unref (row);
    return;
  }
  const char *type = strstr (t, "[Interface]") ? "wireguard" : has_openvpn () ? "openvpn" : NULL;
  if (!type) {
    ns_row_set_subtitle (row, _("Not a WireGuard file (OpenVPN needs network-manager-openvpn)"));
    g_object_unref (row);
    return;
  }
  g_autoptr (GError) err = NULL;
  g_autoptr (GSubprocess) p = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
                                                &err, "nmcli", "connection", "import", "type", type, "file", path,
                                                NULL);
  if (!p) {
    row_error (row, _("Could not import it"), err);
    g_object_unref (row);
    return;
  }
  ns_row_set_subtitle (row, _("Importing…"));
  g_subprocess_communicate_utf8_async (p, NULL, NULL, imported, row);
}

static void
vpn_import (GtkWidget *row, gpointer data)
{
  g_autoptr (GtkFileDialog) d = gtk_file_dialog_new ();
  gtk_file_dialog_set_title (d, _("VPN file"));
  gtk_file_dialog_open (d, GTK_WINDOW (gtk_widget_get_root (row)), NULL, vpn_chosen, g_object_ref (row));
}

static void
network_connect (NsPage *page)
{
  g_signal_connect_object (client, "notify::active-connections", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  network_fill (page);
}

void
ns_page_network (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Network and VPN"), &c);
  net_note (c);
  Network *n = g_new0 (Network, 1);
  g_object_set_data_full (G_OBJECT (page), "network", n, g_free);
  ns_later_init (page, network_fill);
  n->vpn = ns_group (c, _("VPN"));
  ns_group_set_visible (n->vpn, FALSE);
  n->novpn = ns_note (c, _("No VPN is set up yet."));
  GtkWidget *imp = ns_group (c, NULL);
  ns_row_on_activate (ns_row (imp, "document-open-symbolic", _("Import VPN file"),
                              has_openvpn () ? _("WireGuard (.conf) • OpenVPN (.ovpn)") : _("WireGuard (.conf)")),
                      vpn_import, NULL);
  n->other = ns_group (c, _("Wired and USB"));
  ns_group_set_visible (n->other, FALSE);
  proxy_rows (page, c);
  with_client (page, network_connect);
  ns_push (page);
}

/* ---- a wired network's details: an Ethernet adapter's profile (a USB-C hub's), or the USB port's ----
 *
 * Its state, link speed and addresses now; IPv4 by DHCP or static and IPv6 automatic, manual or off, written to the
 * profile only by Save, all at once and only when every field is right (ns_wired_apply), then the profile is
 * activated again where it was in use so that the change applies; the proxy (the system's, the same on every
 * network); the adapter's MAC address under Advanced. The profile is bound to its adapter on the first Save
 * (ns-wired.h says why by its MAC address). Addresses are shown, never logged. */

/* the methods the pickers offer, by position: NetworkManager's names. A profile's own other method (the USB port's
 * "shared", say) is one more choice after them, kept unless another one is picked. */
static const char *const v4_methods[] = { "auto", "manual" };
static const char *const v6_methods[] = { "auto", "manual", "disabled" };
enum { FIELD_ADDRESS, FIELD_PREFIX, FIELD_GATEWAY, FIELD_DNS, FIELDS };

typedef struct {
  NMRemoteConnection *conn;          /* NULL: none yet, Save makes one for dev */
  NMDevice           *dev;           /* NULL: its adapter is not there */
  NsWired            *w;
  char               *other4, *other6;
  char               *added;         /* the UUID of the profile Save added, until NetworkManager lists it */
  GtkWidget          *info, *advanced, *v4[FIELDS], *v6[FIELDS], *save;
} Wired;

/* a static field: which one of `w` the row's text goes to */
typedef struct {
  Wired  *wd;
  char  **slot;
} Field;

static void
wired_free (Wired *wd)
{
  g_clear_object (&wd->conn);
  g_clear_object (&wd->dev);
  ns_wired_free (wd->w);
  g_free (wd->other4);
  g_free (wd->other6);
  g_free (wd->added);
  g_free (wd);
}

static const char *
method_label (const char *method)
{
  if (!g_strcmp0 (method, "shared"))
    return _("Shared to other devices");
  if (!g_strcmp0 (method, "link-local"))
    return _("Link-local only");
  if (!g_strcmp0 (method, "disabled"))
    return _("Off");
  /* NetworkManager's own names for the rest: "dhcp" (DHCPv6 only), "ignore" (left to the kernel) */
  return method;
}

/* the static rows of a family show while it is set to static (manual) */
static void
wired_rows (Wired *wd)
{
  gboolean s4 = !g_strcmp0 (wd->w->method4, "manual"), s6 = !g_strcmp0 (wd->w->method6, "manual");
  for (guint i = 0; i < FIELDS; i++) {
    gtk_widget_set_visible (wd->v4[i], s4);
    gtk_widget_set_visible (wd->v6[i], s6);
  }
}

/* something was changed: Save can save it */
static void
wired_changed (Wired *wd)
{
  gtk_widget_set_sensitive (wd->save, TRUE);
  ns_row_set_subtitle (wd->save, NULL);
}

static void
v4_picked (GtkWidget *row, guint i, gpointer data)
{
  Wired *wd = data;
  g_free (wd->w->method4);
  wd->w->method4 = g_strdup (i < G_N_ELEMENTS (v4_methods) ? v4_methods[i] : wd->other4);
  wired_rows (wd);
  wired_changed (wd);
}

static void
v6_picked (GtkWidget *row, guint i, gpointer data)
{
  Wired *wd = data;
  g_free (wd->w->method6);
  wd->w->method6 = g_strdup (i < G_N_ELEMENTS (v6_methods) ? v6_methods[i] : wd->other6);
  wired_rows (wd);
  wired_changed (wd);
}

static void
field_changed (const char *text, gpointer data)
{
  Field *f = data;
  g_free (*f->slot);
  *f->slot = g_strdup (text);
  wired_changed (f->wd);
}

static GtkWidget *
field_row (GtkWidget *g, Wired *wd, const char *title, char **slot)
{
  Field *f = g_new0 (Field, 1);
  f->wd = wd;
  f->slot = slot;
  GtkWidget *r = ns_row_value (g, title, *slot, FALSE, field_changed, f);
  g_object_set_data_full (G_OBJECT (r), "ns-field", f, g_free);
  return r;
}

/* a family's card: its picker, then its static rows */
static void
family_card (GtkWidget *c, Wired *wd, gboolean v6)
{
  NsWired *w = wd->w;
  const char *method = v6 ? w->method6 : w->method4;
  const char *const *methods = v6 ? v6_methods : v4_methods;
  guint n = v6 ? G_N_ELEMENTS (v6_methods) : G_N_ELEMENTS (v4_methods), selected = n;
  for (guint i = 0; i < n; i++)
    if (!g_strcmp0 (method, methods[i]))
      selected = i;
  if (selected == n) {
    if (v6)
      wd->other6 = g_strdup (method);
    else
      wd->other4 = g_strdup (method);
  }
  /* TRANSLATORS: how a network gives its IPv4 address: by DHCP (the network's server) or as typed in (Static) */
  const char *labels4[] = { _("DHCP"), _("Static"), wd->other4 ? method_label (wd->other4) : NULL, NULL };
  const char *labels6[] = { _("Automatic"), _("Manual"), _("Off"), wd->other6 ? method_label (wd->other6) : NULL,
                            NULL };
  GtkWidget *g = ns_group (c, v6 ? "IPv6" : "IPv4");
  ns_row_pick_names (g, _("IP settings"), v6 ? labels6 : labels4, selected, v6 ? v6_picked : v4_picked, wd);
  GtkWidget **rows = v6 ? wd->v6 : wd->v4;
  rows[FIELD_ADDRESS] = field_row (g, wd, _("IP address"), v6 ? &w->address6 : &w->address4);
  rows[FIELD_PREFIX] = field_row (g, wd, _("Network prefix length"), v6 ? &w->prefix6 : &w->prefix4);
  rows[FIELD_GATEWAY] = field_row (g, wd, _("Gateway"), v6 ? &w->gateway6 : &w->gateway4);
  /* TRANSLATORS: the DNS servers of a static address, one or more, typed with commas between them */
  rows[FIELD_DNS] = field_row (g, wd, _("DNS"), v6 ? &w->dns6 : &w->dns4);
}

static const char *
problem_text (NsIpProblem problem, GSocketFamily family)
{
  switch (problem) {
  case NS_IP_BAD_ADDRESS:
    return _("Type a valid IP address.");
  case NS_IP_BAD_PREFIX:
    return family == G_SOCKET_FAMILY_IPV4 ? _("Type a network prefix length between 1 and 32.")
                                          : _("Type a network prefix length between 1 and 128.");
  case NS_IP_NETWORK_ADDRESS:
    return _("That is the network's own address or its broadcast address, not a device's.");
  case NS_IP_BAD_GATEWAY:
    return _("Type a valid gateway address.");
  case NS_IP_GATEWAY_OUTSIDE:
    return _("The gateway must be in the same network as the IP address.");
  case NS_IP_BAD_DNS:
    return _("Type a valid DNS address. Put commas between two or more.");
  case NS_IP_OK:
  default:
    return NULL;
  }
}

static void
wired_saved (GObject *src, GAsyncResult *res, gpointer page)
{
  Wired *wd = g_object_get_data (page, "wired");
  g_autoptr (GError) err = NULL;
  if (ns_wired_save_finish (res, &err)) {
    ns_row_set_subtitle (wd->save, _("Saved"));
  } else {
    row_error (wd->save, _("Could not save it"), err);
    gtk_widget_set_sensitive (wd->save, TRUE);
  }
  ns_later (page);
  g_object_unref (page);
}

static void
wired_save (GtkWidget *row, gpointer page)
{
  Wired *wd = g_object_get_data (page, "wired");
  NsIpProblem problem = NS_IP_OK;
  GSocketFamily family = G_SOCKET_FAMILY_IPV4;
  g_autoptr (GError) err = NULL;
  g_autoptr (NMConnection) made = NULL;
  gboolean ok = wd->conn ? ns_wired_apply (wd->w, NM_CONNECTION (wd->conn), wd->dev, &problem, &family, &err)
                         : (made = ns_wired_new_profile (wd->w, wd->dev, &problem, &family, &err)) != NULL;
  if (!ok) {
    if (problem != NS_IP_OK) {
      g_autofree char *t = g_strdup_printf ("%s: %s", family == G_SOCKET_FAMILY_IPV4 ? "IPv4" : "IPv6",
                                            problem_text (problem, family));
      ns_row_set_subtitle (wd->save, t);
    } else {
      row_error (wd->save, _("Could not save it"), err);
    }
    return;
  }
  gtk_widget_set_sensitive (wd->save, FALSE);
  ns_row_set_subtitle (wd->save, _("Saving…"));
  if (made) {
    g_free (wd->added);
    wd->added = g_strdup (nm_connection_get_uuid (made));
    ns_wired_add_async (client, made, wd->dev, NULL, wired_saved, g_object_ref (page));
  }
  else
    ns_wired_save_async (client, wd->conn, wd->dev, NULL, wired_saved, g_object_ref (page));
}

static gboolean
device_present (NMDevice *dev)
{
  const GPtrArray *devs = nm_client_get_devices (client);
  for (guint i = 0; dev && i < devs->len; i++)
    if (devs->pdata[i] == (gpointer) dev)
      return TRUE;
  return FALSE;
}

static const char *
wired_status (Wired *wd)
{
  NMActiveConnection *ac = ns_wired_active (NM_CONNECTION (wd->conn), wd->dev);
  if (ac)
    return nm_active_connection_get_state (ac) == NM_ACTIVE_CONNECTION_STATE_ACTIVATED ? _("Connected")
                                                                                       : _("Connecting…");
  if (!wd->dev)
    /* TRANSLATORS: a wired network's state: its adapter (a USB-C hub's) or USB cable is not there */
    return _("Not plugged in");
  if (nm_device_get_state (wd->dev) <= NM_DEVICE_STATE_UNAVAILABLE)
    /* TRANSLATORS: a wired network's state: the adapter is there, its network cable is not */
    return _("No cable");
  return _("Disconnected");
}

/* the state and what the adapter has now; follows the adapter's coming and going */
static void
wired_fill (NsPage *page)
{
  Wired *wd = g_object_get_data (G_OBJECT (page), "wired");
  /* its profile deleted elsewhere (nmcli): nothing left to show */
  if (wd->conn && !nm_client_get_connection_by_uuid (client, nm_connection_get_uuid (NM_CONNECTION (wd->conn)))) {
    ns_pop (GTK_WIDGET (page));
    return;
  }
  /* the profile Save added, once NetworkManager lists it */
  NMRemoteConnection *added = wd->added ? nm_client_get_connection_by_uuid (client, wd->added) : NULL;
  if (!wd->conn && added) {
    wd->conn = g_object_ref (added);
    g_clear_pointer (&wd->added, g_free);
  }
  NMDevice *dev = wd->conn ? ns_wired_device (client, NM_CONNECTION (wd->conn))
                : device_present (wd->dev) ? wd->dev : ns_wired_adapter (client);
  if (dev != wd->dev) {
    if (wd->dev)
      g_signal_handlers_disconnect_by_data (wd->dev, page);
    g_set_object (&wd->dev, dev);
    if (dev) {
      const char *const signals[] = { "state-changed", "notify::active-connection", "notify::ip4-config",
                                      "notify::ip6-config", "notify::speed" };
      for (guint i = 0; i < G_N_ELEMENTS (signals); i++)
        if (i < 4 || NM_IS_DEVICE_ETHERNET (dev))
          g_signal_connect_object (dev, signals[i], G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
    }
  }
  ns_group_clear (wd->info);
  ns_row_info (wd->info, _("Status"), wired_status (wd));
  gboolean in_use = ns_wired_active (NM_CONNECTION (wd->conn), wd->dev) != NULL;
  guint32 speed = in_use && NM_IS_DEVICE_ETHERNET (wd->dev) ? nm_device_ethernet_get_speed (NM_DEVICE_ETHERNET (wd->dev))
                                                            : 0;
  if (speed) {
    /* TRANSLATORS: a link speed in megabits per second */
    g_autofree char *t = g_strdup_printf (_("%d Mbps"), (int) speed);
    ns_row_info (wd->info, _("Link speed"), t);
  }
  if (in_use)
    ip_rows (wd->info, wd->dev);

  /* the adapter's own address; without the adapter, the one the profile is bound to */
  ns_group_clear (wd->advanced);
  const char *mac = NULL;
  if (wd->dev && NM_IS_DEVICE_ETHERNET (wd->dev))
    mac = nm_device_ethernet_get_permanent_hw_address (NM_DEVICE_ETHERNET (wd->dev));
  if ((!mac || !*mac) && wd->dev)
    mac = nm_device_get_hw_address (wd->dev);
  NMSettingWired *sw = wd->conn ? nm_connection_get_setting_wired (NM_CONNECTION (wd->conn)) : NULL;
  if ((!mac || !*mac) && sw)
    mac = nm_setting_wired_get_mac_address (sw);
  if (mac && *mac)
    ns_row_info (wd->advanced, _("MAC address"), mac);
  ns_group_set_visible (wd->advanced, mac && *mac);
}

static void
wired_page (NMRemoteConnection *conn, NMDevice *dev)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (conn ? nm_connection_get_id (NM_CONNECTION (conn)) : _("Ethernet"), &c);
  net_note (c);
  Wired *wd = g_new0 (Wired, 1);
  wd->conn = conn ? g_object_ref (conn) : NULL;
  /* a page without a profile is its adapter's; one with a profile finds the adapter it is for itself */
  wd->dev = !conn && dev ? g_object_ref (dev) : NULL;
  wd->w = ns_wired_read (NM_CONNECTION (conn), conn ? ns_wired_device (client, NM_CONNECTION (conn)) : dev);
  g_object_set_data_full (G_OBJECT (page), "wired", wd, (GDestroyNotify) wired_free);
  ns_later_init (page, wired_fill);

  wd->info = ns_group (c, NULL);
  family_card (c, wd, FALSE);
  family_card (c, wd, TRUE);
  GtkWidget *g = ns_group (c, NULL);
  wd->save = ns_row_button (g, _("Save"), FALSE, wired_save, page);
  gtk_widget_set_sensitive (wd->save, FALSE);
  proxy_rows (page, c);
  ns_note (c, _("The proxy is the same on every network."));
  wd->advanced = ns_group (c, _("Advanced"));
  wired_rows (wd);

  g_signal_connect_object (client, "notify::active-connections", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "device-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "device-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-added", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  g_signal_connect_object (client, "connection-removed", G_CALLBACK (ns_later), page, G_CONNECT_SWAPPED);
  wired_fill (page);
  ns_push (page);
}

static void
wired_tapped (GtkWidget *row, gpointer conn)
{
  if (client)
    wired_page (conn, NULL);
}

/* Network and VPN, then the details of the Ethernet adapter that is there, once NetworkManager has answered (if the
 * page is still on top then); none there: Network and VPN */
static void
ethernet_open (NsPage *network)
{
  if (ns_top_page () != network)
    return;
  NMDevice *dev = ns_wired_adapter (client);
  if (dev)
    wired_page (ns_wired_profile (client, dev), dev);
}

void
ns_page_ethernet (GtkWidget *row, gpointer data)
{
  ns_page_network (row, data);
  with_client (ns_top_page (), ethernet_open);
}

void
ns_net_with_client (NsPage *page, NsFill fill)
{
  with_client (page, fill);
}

NMClient *
ns_net_client (void)
{
  return client;
}

/* ---- Printers ---- */

/* CUPS: the printers from lpstat (the ones added, and the driverless ones it finds on the network), the
 * administrative steps through cups-pk-helper's D-Bus mechanism (polkit asks), the way GNOME Settings does them */

static void
pk_done (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) v = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &err);
  const char *msg = NULL;
  if (v)
    g_variant_get (v, "(&s)", &msg);
  if (!v)
    row_error (row, _("Did not work"), err);
  else if (msg && *msg)
    ns_row_set_subtitle (row, msg);
  else {
    ns_row_set_subtitle (row, _("Done"));
    NsPage *page = g_object_get_data (G_OBJECT (row), "ns-list-page");
    if (page)
      ns_later (page);
  }
  g_object_unref (row);
}

static void
pk_call (GtkWidget *row, const char *method, GVariant *args)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (!bus)
    return;
  ns_row_set_subtitle (row, _("Working…"));
  g_dbus_connection_call (bus, "org.opensuse.CupsPkHelper.Mechanism", "/", "org.opensuse.CupsPkHelper.Mechanism",
                          method, args, G_VARIANT_TYPE ("(s)"), G_DBUS_CALL_FLAGS_ALLOW_INTERACTIVE_AUTHORIZATION,
                          120000, NULL, pk_done, g_object_ref (row));
}

static void
run_done (GObject *src, GAsyncResult *res, gpointer row)
{
  g_autofree char *out = NULL, *err_text = NULL;
  if (g_subprocess_communicate_utf8_finish (G_SUBPROCESS (src), res, &out, &err_text, NULL) &&
      g_subprocess_get_successful (G_SUBPROCESS (src)))
    ns_row_set_subtitle (row, g_object_get_data (G_OBJECT (row), "ns-ok"));
  else
    ns_row_set_subtitle (row, err_text && *err_text ? g_strstrip (err_text) : _("Did not work"));
  g_object_unref (row);
}

static void
run_on_row (GtkWidget *row, const char *ok, const char *const *argv)
{
  g_autoptr (GError) err = NULL;
  g_autoptr (GSubprocess) p = g_subprocess_newv (argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE,
                                                 &err);
  if (!p) {
    row_error (row, _("Did not work"), err);
    return;
  }
  g_object_set_data_full (G_OBJECT (row), "ns-ok", g_strdup (ok), g_free);
  g_subprocess_communicate_utf8_async (p, NULL, NULL, run_done, g_object_ref (row));
}

static void
printer_default (GtkWidget *row, gpointer name)
{
  const char *argv[] = { "lpoptions", "-d", name, NULL };
  run_on_row (row, _("This is now the default printer"), argv);
}

static void
printer_test (GtkWidget *row, gpointer name)
{
  const char *page = g_file_test ("/usr/share/cups/data/testprint", G_FILE_TEST_EXISTS)
                     ? "/usr/share/cups/data/testprint" : "/etc/os-release";
  const char *argv[] = { "lp", "-d", name, page, NULL };
  run_on_row (row, _("Sent to the printer"), argv);
}

static void
printer_removed (gboolean yes, gpointer row)
{
  if (yes)
    pk_call (row, "PrinterDelete", g_variant_new ("(s)", (char *) g_object_get_data (G_OBJECT (row), "ns-name")));
}

static void
printer_remove (GtkWidget *row, gpointer name)
{
  ns_confirm (row, _("Remove this printer?"), NULL, _("Remove"), TRUE, printer_removed, row);
}

static void
printer_page (GtkWidget *row, gpointer data)
{
  const char *name = g_object_get_data (G_OBJECT (row), "ns-name");
  gboolean added = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "ns-added"));
  NsPage *list = g_object_get_data (G_OBJECT (row), "ns-list-page");
  GtkWidget *c;
  NsPage *page = ns_page_new (name, &c);
  g_object_set_data_full (G_OBJECT (page), "ns-name", g_strdup (name), g_free);
  name = g_object_get_data (G_OBJECT (page), "ns-name");
  GtkWidget *g = ns_group (c, NULL);
  ns_row_info (g, _("Status"), g_object_get_data (G_OBJECT (row), "ns-state"));
  g = ns_group (c, NULL);
  GtkWidget *r = ns_row_button (g, _("Set as default"), FALSE, printer_default, (gpointer) name);
  r = ns_row_button (g, _("Print a test page"), FALSE, printer_test, (gpointer) name);
  if (added) {
    r = ns_row_button (g, _("Remove printer"), TRUE, printer_remove, (gpointer) name);
    g_object_set_data_full (G_OBJECT (r), "ns-name", g_strdup (name), g_free);
    g_object_set_data (G_OBJECT (r), "ns-list-page", list);
  }
  ns_push (page);
}

/* lpstat's lines into a table: `lpstat -e` the names, -v the added ones, -p their state, -d the default */
static GHashTable *
lpstat (const char *flag, guint field)
{
  GHashTable *t = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  const char *argv[] = { "lpstat", flag, NULL };
  g_autofree char *out = NULL;
  g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL,
                NULL, NULL);
  g_auto (GStrv) lines = g_strsplit (out ? out : "", "\n", -1);
  for (guint i = 0; lines[i]; i++) {
    g_auto (GStrv) w = g_strsplit_set (lines[i], " :", -1);
    if (g_strv_length (w) > field && *w[field])
      g_hash_table_insert (t, g_strdup (w[field]), g_strdup (lines[i]));
  }
  return t;
}

typedef struct {
  GPtrArray *names;
  GHashTable *added, *states;
  char *def;
} Printers;

static void
printers_free (Printers *p)
{
  g_ptr_array_unref (p->names);
  g_hash_table_unref (p->added);
  g_hash_table_unref (p->states);
  g_free (p->def);
  g_free (p);
}

static void
printers_thread (GTask *task, gpointer src, gpointer data, GCancellable *cancel)
{
  Printers *p = g_new0 (Printers, 1);
  p->names = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) all = lpstat ("-e", 0);
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init (&it, all);
  while (g_hash_table_iter_next (&it, &k, NULL))
    g_ptr_array_add (p->names, g_strdup (k));
  g_ptr_array_sort (p->names, (GCompareFunc) g_strcmp0);
  p->added = lpstat ("-v", 2);
  p->states = lpstat ("-p", 1);
  g_autoptr (GHashTable) d = lpstat ("-d", 4);
  g_hash_table_iter_init (&it, d);
  if (g_hash_table_iter_next (&it, &k, NULL))
    p->def = g_strdup (k);
  g_task_return_pointer (task, p, (GDestroyNotify) printers_free);
}

static void
printers_got (GObject *src, GAsyncResult *res, gpointer page)
{
  Printers *p = g_task_propagate_pointer (G_TASK (res), NULL);
  GtkWidget *g = g_object_get_data (G_OBJECT (page), "ns-list");
  ns_group_clear (g);
  for (guint i = 0; p && i < p->names->len; i++) {
    const char *name = p->names->pdata[i];
    const char *st = g_hash_table_lookup (p->states, name);
    const char *say = !st ? _("On the network") : strstr (st, "idle") ? _("Ready")
                    : strstr (st, "printing") ? _("Printing") : strstr (st, "disabled") ? _("Paused") : _("Ready");
    /* TRANSLATORS: %s is the printer's state ("Ready") */
    g_autofree char *sub = !g_strcmp0 (name, p->def) ? g_strdup_printf (_("Default • %s"), say) : g_strdup (say);
    GtkWidget *r = ns_row (g, "printer-symbolic", name, sub);
    g_object_set_data_full (G_OBJECT (r), "ns-name", g_strdup (name), g_free);
    g_object_set_data_full (G_OBJECT (r), "ns-state", g_strdup (say), g_free);
    g_object_set_data (G_OBJECT (r), "ns-added", GINT_TO_POINTER (g_hash_table_contains (p->added, name)));
    g_object_set_data (G_OBJECT (r), "ns-list-page", page);
    ns_row_on_activate (r, printer_page, NULL);
  }
  guint n = p ? p->names->len : 0;
  ns_group_set_visible (g, n > 0);
  gtk_widget_set_visible (g_object_get_data (G_OBJECT (page), "ns-empty"), n == 0);
  if (p)
    printers_free (p);
  g_object_unref (page);
}

static void
printers_fill (NsPage *page)
{
  g_autoptr (GTask) t = g_task_new (NULL, NULL, printers_got, g_object_ref (page));
  g_task_run_in_thread (t, printers_thread);
}

static void
address_entered (const char *text, gpointer row)
{
  if (!text || !*text)
    return;
  g_autofree char *uri = strstr (text, "://") ? g_strdup (text) : g_strdup_printf ("ipp://%s/ipp/print", text);
  g_autoptr (GUri) u = g_uri_parse (uri, G_URI_FLAGS_NONE, NULL);
  if (!u || !g_uri_get_host (u)) {
    ns_row_set_subtitle (row, _("Not a printer address"));
    return;
  }
  g_autofree char *name = g_strcanon (g_strdup (g_uri_get_host (u)),
                                      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_", '_');
  /* "everywhere": CUPS asks the printer itself (IPP Everywhere, driverless), no PPD needed */
  pk_call (row, "PrinterAdd", g_variant_new ("(sssss)", name, uri, "everywhere", name, ""));
}

static void
printer_add (GtkWidget *row, gpointer data)
{
  ns_ask (row, _("Add a printer"), _("Its address, like printer.local or ipp://192.0.2.20/ipp/print. Network "
                                      "printers CUPS finds by itself are listed already."),
          NULL, FALSE, _("Add"), address_entered, row);
}

void
ns_page_printers (GtkWidget *row, gpointer data)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Printers"), &c);
  GtkWidget *g = ns_group (c, NULL);
  g_object_set_data (G_OBJECT (page), "ns-list", g);
  ns_group_set_visible (g, FALSE);
  GtkWidget *empty = ns_note (c, _("No printers found."));
  gtk_widget_set_visible (empty, FALSE);
  g_object_set_data (G_OBJECT (page), "ns-empty", empty);
  g = ns_group (c, NULL);
  GtkWidget *add = ns_row_button (g, _("Add printer"), FALSE, printer_add, NULL);
  g_object_set_data (G_OBJECT (add), "ns-list-page", page);
  ns_later_init (page, printers_fill);
  printers_fill (page);
  ns_push (page);
}
