/* Data usage: see ns-datausage.h.
 *
 * As One UI's Mobile data usage and Android's App data usage: a tab for mobile data and one for Wi-Fi (mobile data's
 * only with a modem); the billing cycle in a card, picked from a menu of the cycles back to the first day counted, and
 * a gear to its cycle's start and the data warning; the cycle's data, large; the chart of it adding up day by day, the
 * warning a line over it; that the phone measured it; and the apps, the biggest first, each with a bar to the
 * biggest's. An app's page has its days as bars, its data in front and behind, received and sent.
 *
 * Everything comes from vibeos-datausage (vibeos.DataUsage, system bus): figures are counted and kept there, on the
 * phone only, never here. The page asks it to read the counters as it opens, and fills again when it says the figures
 * changed. Without it (not installed, not running): a note that this device does not count data. */
#include "ns-datausage.h"
#include "ns-caps.h"
#include "ns-datachart.h"
#include "ns-datausage-model.h"
#include "ns-pages.h"

#include <gio/gdesktopappinfo.h>
#include <stdio.h>
#include <string.h>

#define DU_NAME  "vibeos.DataUsage"
#define DU_PATH  "/vibeos/DataUsage"
#define DU_IFACE "vibeos.DataUsage"
#define CYCLES   13                     /* a year back, and the cycle a year ago */
#define TIMEOUT  10000

typedef struct _View View;

typedef struct {
  View *view;
  guint index;
} Pick;

struct _View {
  NsPage          *page;
  GDBusConnection *bus;
  GCancellable    *cancel;
  guint            changed;           /* the Changed signal's subscription */
  NsDuNet          net;
  char            *app;               /* an app's page: its id; NULL for the list */
  GArray          *cycles;            /* NsDuCycle, the current one first */
  guint            cycle;             /* the one shown */
  guint            cycle_day;
  guint64          warning;
  GHashTable      *apps;              /* id -> GDesktopAppInfo (or a NULL one: not installed) */
  GPtrArray       *picks;             /* the period menu's rows */
  /* the widgets */
  GtkWidget       *tab[NS_DU_N_NETS];
  GtkWidget       *body, *missing;
  GtkWidget       *period, *total, *chart, *note, *list, *empty;
  GtkWidget       *front, *behind, *received, *sent;
};

static void load (View *v);
static void load_usage (View *v);
static void open_app (View *v, const char *id);

static void
row_clicked (GtkWidget *row, View *v)
{
  open_app (v, g_object_get_data (G_OBJECT (row), "ns-app"));
}

static void
view_free (View *v)
{
  g_cancellable_cancel (v->cancel);
  g_clear_object (&v->cancel);
  if (v->changed)
    g_dbus_connection_signal_unsubscribe (v->bus, v->changed);
  g_clear_object (&v->bus);
  ns_du_cycles_free (v->cycles);
  g_clear_pointer (&v->apps, g_hash_table_unref);
  g_clear_pointer (&v->picks, g_ptr_array_unref);
  g_free (v->app);
  g_free (v);
}

/* ---- words ---- */

static GDateTime *
day_time (const char *day)
{
  unsigned y, m, d;
  if (!day || sscanf (day, "%4u-%2u-%2u", &y, &m, &d) != 3)
    return g_date_time_new_now_local ();
  g_autoptr (GTimeZone) tz = g_time_zone_new_local ();
  return g_date_time_new (tz, (int) y, (int) m, (int) d, 12, 0, 0);
}

/* "Dec 1 – 31", "Dec 15 – Jan 14", in the user's language */
static char *
cycle_text (const NsDuCycle *c)
{
  g_autoptr (GDateTime) a = day_time (c->first), z = day_time (c->last);
  return vibeos_format_interval (a, z, "MMMd");
}

static char *
day_text (const char *day)
{
  g_autoptr (GDateTime) t = day_time (day);
  return vibeos_format_date (t, "MMMd");
}

static GDesktopAppInfo *
app_info (View *v, const char *id)
{
  if (!v->apps)
    v->apps = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_clear_object);
  gpointer found;
  if (g_hash_table_lookup_extended (v->apps, id, NULL, &found))
    return found;
  g_autofree char *desktop = g_strconcat (id, ".desktop", NULL);
  GDesktopAppInfo *info = g_desktop_app_info_new (desktop);
  g_hash_table_insert (v->apps, g_strdup (id), info);
  return info;
}

static gboolean
installed (const char *id, gpointer data)
{
  return app_info (data, id) != NULL;
}

/* an entry's name and icon: an app's own, or the system's, the hotspot's, Android's */
static char *
entry_look (View *v, const char *id, GIcon **icon, gboolean *special)
{
  static const struct {
    const char *id, *icon, *name;
  } SPECIAL[] = {
    { NS_DU_SYSTEM, "preferences-system-symbolic", N_("System") },
    { NS_DU_TETHERING, "network-wireless-hotspot-symbolic", N_("Hotspot and tethering") },
    { NS_DU_ANDROID, "phone-symbolic", N_("Android apps") },
    { NS_DU_OTHER, "application-x-executable-symbolic", N_("Other apps") },
    { NS_DU_REMOVED, "user-trash-symbolic", N_("Removed apps") },
  };
  *special = TRUE;
  for (guint i = 0; i < G_N_ELEMENTS (SPECIAL); i++)
    if (!strcmp (id, SPECIAL[i].id)) {
      /* Android's apps: Waydroid's own icon, where it is installed */
      GDesktopAppInfo *waydroid = !strcmp (id, NS_DU_ANDROID) ? app_info (v, "Waydroid") : NULL;
      if (waydroid && g_app_info_get_icon (G_APP_INFO (waydroid))) {
        *icon = vibeos_app_icon (G_APP_INFO (waydroid));
        *special = FALSE;
      } else {
        *icon = g_themed_icon_new (SPECIAL[i].icon);
      }
      return g_strdup (_(SPECIAL[i].name));
    }
  *special = FALSE;
  GDesktopAppInfo *info = app_info (v, id);
  /* the app's icon as the home screen's icon pack draws it, as the other app lists here have it */
  *icon = info ? vibeos_app_icon (G_APP_INFO (info)) : g_themed_icon_new ("application-x-executable");
  return g_strdup (info ? g_app_info_get_display_name (G_APP_INFO (info)) : id);
}

/* "4.96 GB used", the size large */
static void
set_total (GtkWidget *label, guint64 bytes)
{
  g_autofree char *size = ns_du_size (bytes);
  /* Space: the figure bold and white, the label's own colour (its stylesheet's blue) for the words round it */
  gboolean space = vibeos_theme_get_ui (vibeos_theme_get_default ()) == VIBEOS_UI_SPACE;
  g_autofree char *big = space ? g_markup_printf_escaped ("<span size='250%%' weight='700' foreground='#f3f6f9'>%s"
                                                          "</span>", size)
                               : g_markup_printf_escaped ("<span size='250%%' weight='500'>%s</span>", size);
  /* TRANSLATORS: the data a cycle used, as One UI's head: %s is the size ("4.96 GB"), drawn large */
  g_autofree char *text = g_strdup_printf (C_ ("data usage", "%s used"), big);
  gtk_label_set_markup (GTK_LABEL (label), text);
}

/* ---- the daemon ---- */

static void
show_missing (View *v, GError *error)
{
  if (error)
    g_debug ("data usage: %s", error->message);
  gtk_widget_set_visible (v->body, FALSE);
  gtk_widget_set_visible (v->missing, TRUE);
}

static gboolean
reply_ok (GObject *src, GAsyncResult *res, GVariant **reply, View **v, gpointer data)
{
  g_autoptr (GError) error = NULL;
  *reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return FALSE;     /* the page is gone, or loads again: `data` is not to be touched */
  *v = data;
  if (!*reply) {
    show_missing (*v, error);
    return FALSE;
  }
  gtk_widget_set_visible ((*v)->missing, FALSE);
  gtk_widget_set_visible ((*v)->body, TRUE);
  return TRUE;
}

static void
call (View *v, const char *method, GVariant *params, const char *type, GAsyncReadyCallback done)
{
  g_dbus_connection_call (v->bus, DU_NAME, DU_PATH, DU_IFACE, method, params, G_VARIANT_TYPE (type),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, v->cancel, done, v);
}

static void
fill_list (View *v, NsDuUsage *u)
{
  ns_group_clear (v->list);
  guint64 most = u->apps->len ? ns_du_app_total (&g_array_index (u->apps, NsDuApp, 0)) : 0;
  g_autoptr (GPtrArray) icons = g_ptr_array_new ();
  for (guint i = 0; i < u->apps->len; i++) {
    NsDuApp *a = &g_array_index (u->apps, NsDuApp, i);
    g_autoptr (GIcon) gicon = NULL;
    gboolean special;
    g_autofree char *name = entry_look (v, a->id, &gicon, &special);
    g_autofree char *size = ns_du_size (ns_du_app_total (a));

    GtkWidget *grid = gtk_grid_new ();
    gtk_widget_add_css_class (grid, "ns-data-app");
    gtk_grid_set_column_spacing (GTK_GRID (grid), 16);
    gtk_grid_set_row_spacing (GTK_GRID (grid), 2);
    GtkWidget *img = gtk_image_new_from_gicon (gicon);
    gtk_image_set_pixel_size (GTK_IMAGE (img), special ? 24 : 40);
    GtkWidget *icon = img;
    if (special) {
      /* a symbolic icon in a circle, as a list row's coloured ones */
      icon = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (icon, "ns-data-special");
      gtk_widget_add_css_class (icon, "vibeos-coin");   /* a coin while Business is the UI */
      gtk_widget_set_halign (img, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand (img, TRUE);
      gtk_widget_set_hexpand (icon, FALSE);   /* the circle stays a circle: the icon's expand stays in it */
      gtk_box_append (GTK_BOX (icon), img);
    } else {
      g_ptr_array_add (icons, img);
    }
    gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (icon, "ns-data-icon");
    gtk_grid_attach (GTK_GRID (grid), icon, 0, 0, 1, 3);
    GtkWidget *title = gtk_label_new (name);
    gtk_label_set_xalign (GTK_LABEL (title), 0);
    gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand (title, TRUE);
    gtk_widget_add_css_class (title, "vibeos-list-row-title");
    gtk_grid_attach (GTK_GRID (grid), title, 1, 0, 1, 1);
    GtkWidget *amount = gtk_label_new (size);
    gtk_label_set_xalign (GTK_LABEL (amount), 0);
    gtk_widget_add_css_class (amount, "vibeos-list-row-summary");
    gtk_grid_attach (GTK_GRID (grid), amount, 1, 1, 1, 1);
    GtkWidget *bar = gtk_progress_bar_new ();
    gtk_widget_add_css_class (bar, "ns-data-bar");
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (bar),
                                   most ? MAX ((double) ns_du_app_total (a) / (double) most, 0.01) : 0);
    gtk_grid_attach (GTK_GRID (grid), bar, 1, 2, 1, 1);

    GtkWidget *row = vibeos_pressable_new (grid);
    gtk_widget_add_css_class (row, "ns-card-item");
    gtk_widget_add_css_class (row, "ns-data-row");
    g_object_set_data_full (G_OBJECT (row), "ns-app", g_strdup (a->id), g_free);
    g_signal_connect (row, "clicked", G_CALLBACK (row_clicked), v);
    gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, name,
                                    GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, size, -1);
    vibeos_card_list_append (VIBEOS_CARD_LIST (v->list), row);
  }
  ns_group_set_visible (v->list, u->apps->len > 0);
  ns_apps_bake_icons (icons);
}

/* the cycle's index of today, or its last day's when the cycle is over */
static guint
days_so_far (const NsDuCycle *c, guint n_days)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *today = g_date_time_format (now, "%Y-%m-%d");
  if (strcmp (today, c->last) > 0)
    return n_days - 1;
  g_autoptr (GDateTime) a = day_time (c->first), t = day_time (today);
  GTimeSpan span = g_date_time_difference (t, a);
  return (guint) CLAMP ((span + G_TIME_SPAN_HOUR * 12) / G_TIME_SPAN_DAY, 0, (gint64) n_days - 1);
}

static void
usage_got (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) reply = NULL;
  View *v;
  if (!reply_ok (src, res, &reply, &v, data))
    return;
  g_autoptr (NsDuUsage) u = ns_du_usage_from_variant (reply, installed, v);
  if (!u || !v->cycles || !v->cycles->len)
    return;
  const NsDuCycle *c = &g_array_index (v->cycles, NsDuCycle, v->cycle);
  set_total (v->total, u->rx + u->tx);
  g_autoptr (GArray) running = ns_du_cumulative (u->days, days_so_far (c, u->days->len));
  g_autofree char *warning = v->warning ? ns_du_size (v->warning) : NULL;
  /* TRANSLATORS: the data warning's line on the chart: %s is its size ("2.00 GB") */
  g_autofree char *warning_text = warning ? g_strdup_printf (_("%s warning"), warning) : NULL;
  g_autofree char *a = day_text (c->first), *z = day_text (c->last);
  ns_data_chart_set_total (v->chart, running, u->days->len, v->warning, warning_text, a, z);
  fill_list (v, u);
  gtk_widget_set_visible (v->empty, u->apps->len == 0);
}

static void
set_row_size (GtkWidget *row, guint64 bytes)
{
  g_autofree char *s = ns_du_size (bytes);
  ns_row_set_subtitle (row, s);
}

static void
app_usage_got (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) reply = NULL;
  View *v;
  if (!reply_ok (src, res, &reply, &v, data))
    return;
  g_autoptr (GArray) days = g_array_new (FALSE, TRUE, sizeof (guint64));
  g_autoptr (GVariantIter) it = NULL;
  const char *day;
  guint64 rxf, txf, rxb, txb, front = 0, behind = 0, rx = 0, tx = 0;
  g_variant_get (reply, "(a(stttt))", &it);
  while (g_variant_iter_next (it, "(&stttt)", &day, &rxf, &txf, &rxb, &txb)) {
    guint64 all = rxf + txf + rxb + txb;
    g_array_append_val (days, all);
    front += rxf + txf;
    behind += rxb + txb;
    rx += rxf + rxb;
    tx += txf + txb;
  }
  if (!v->cycles || !v->cycles->len)
    return;
  const NsDuCycle *c = &g_array_index (v->cycles, NsDuCycle, v->cycle);
  set_total (v->total, front + behind);
  g_autofree char *a = day_text (c->first), *z = day_text (c->last);
  ns_data_chart_set_bars (v->chart, days, a, z);
  set_row_size (v->front, front);
  set_row_size (v->behind, behind);
  set_row_size (v->received, rx);
  set_row_size (v->sent, tx);
}

static void
load_usage (View *v)
{
  if (!v->cycles || !v->cycles->len)
    return;
  g_cancellable_cancel (v->cancel);
  g_clear_object (&v->cancel);
  v->cancel = g_cancellable_new ();
  const NsDuCycle *c = &g_array_index (v->cycles, NsDuCycle, v->cycle);
  g_autofree char *label = cycle_text (c);
  gtk_label_set_text (GTK_LABEL (v->period), label);
  if (v->app)
    call (v, "GetAppUsage", g_variant_new ("(ssss)", ns_du_net_name (v->net), v->app, c->first, c->last),
          "(a(stttt))", app_usage_got);
  else
    call (v, "GetUsage", g_variant_new ("(sss)", ns_du_net_name (v->net), c->first, c->last),
          "(tta(stttt)a(stt))", usage_got);
}

static void
cycles_got (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) reply = NULL;
  View *v;
  if (!reply_ok (src, res, &reply, &v, data))
    return;
  GArray *cycles = ns_du_cycles_from_variant (reply);
  if (!cycles || !cycles->len) {
    ns_du_cycles_free (cycles);
    return;
  }
  /* the cycle shown stays shown, if it is still one */
  guint keep = 0;
  if (v->cycles && v->cycle < v->cycles->len) {
    const char *first = g_array_index (v->cycles, NsDuCycle, v->cycle).first;
    for (guint i = 0; i < cycles->len; i++)
      if (!strcmp (g_array_index (cycles, NsDuCycle, i).first, first))
        keep = i;
  }
  ns_du_cycles_free (v->cycles);
  v->cycles = cycles;
  v->cycle = keep;
  load_usage (v);
}

static void
policy_got (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) reply = NULL;
  View *v;
  if (!reply_ok (src, res, &reply, &v, data))
    return;
  g_autoptr (GVariant) policy = g_variant_get_child_value (reply, 0);
  if (!g_variant_lookup (policy, "cycle-day", "u", &v->cycle_day))
    v->cycle_day = 1;
  if (!g_variant_lookup (policy, "warning", "t", &v->warning))
    v->warning = 0;
  call (v, "GetCycles", g_variant_new ("(su)", ns_du_net_name (v->net), CYCLES), "(a(ss))", cycles_got);
}

static void
load (View *v)
{
  g_cancellable_cancel (v->cancel);
  g_clear_object (&v->cancel);
  v->cancel = g_cancellable_new ();
  if (!v->bus) {
    show_missing (v, NULL);
    return;
  }
  call (v, "GetPolicy", g_variant_new ("(s)", ns_du_net_name (v->net)), "(a{sv})", policy_got);
}

static void
refreshed (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
}

static void
on_changed (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal,
            GVariant *params, gpointer page)
{
  ns_later (page);
}

static void
page_fill (NsPage *page)
{
  View *v = g_object_get_data (G_OBJECT (page), "ns-du");
  if (v->cycles)
    load_usage (v);
  else
    load (v);
}

static void
page_back (NsPage *page)
{
  /* back from the warning's page (or an app's): the cycle and the warning may have changed */
  View *v = g_object_get_data (G_OBJECT (page), "ns-du");
  load (v);
}

/* ---- the period card ---- */

static void
picked (gpointer data)
{
  Pick *p = data;
  View *v = p->view;
  if (!v->cycles || p->index >= v->cycles->len || p->index == v->cycle)
    return;
  v->cycle = p->index;
  load_usage (v);
}

static void
period_clicked (GtkWidget *button, View *v)
{
  if (!v->cycles || !v->cycles->len)
    return;
  VibeosMenu *menu = vibeos_menu_new ();
  g_clear_pointer (&v->picks, g_ptr_array_unref);
  v->picks = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < v->cycles->len; i++) {
    Pick *p = g_new0 (Pick, 1);
    p->view = v;
    p->index = i;
    g_ptr_array_add (v->picks, p);
    g_autofree char *label = cycle_text (&g_array_index (v->cycles, NsDuCycle, i));
    vibeos_menu_append (menu, label, picked, p);
  }
  vibeos_menu_present (menu, button);
}

static void
gear_clicked (GtkWidget *button, View *v)
{
  ns_page_data_warning (NULL, GINT_TO_POINTER (v->net + 1));
}

/* the card with the cycle's dates (a tap opens the menu of cycles) and, on the list's page, the gear */
static void
period_card (View *v, GtkWidget *content)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (box, "ns-data-period");
  GtkWidget *inner = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  v->period = gtk_label_new ("–");
  gtk_widget_add_css_class (v->period, "ns-data-period-text");
  gtk_box_append (GTK_BOX (inner), v->period);
  gtk_box_append (GTK_BOX (inner), gtk_image_new_from_icon_name ("pan-down-symbolic"));
  GtkWidget *button = vibeos_pressable_new (inner);
  gtk_widget_add_css_class (button, "ns-data-period-button");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 20);
  g_signal_connect (button, "clicked", G_CALLBACK (period_clicked), v);
  gtk_widget_set_hexpand (button, FALSE);
  gtk_box_append (GTK_BOX (box), button);
  GtkWidget *space = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (space, TRUE);
  gtk_box_append (GTK_BOX (box), space);
  if (!v->app) {
    GtkWidget *gear = vibeos_icon_button_new ("emblem-system-symbolic");
    gtk_widget_add_css_class (gear, "vibeos-bezel");   /* a bezel while Space is the UI */
    gtk_widget_set_tooltip_text (gear, _("Data warning and cycle"));
    gtk_accessible_update_property (GTK_ACCESSIBLE (gear), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                    _("Data warning and cycle"), -1);
    g_signal_connect (gear, "clicked", G_CALLBACK (gear_clicked), v);
    gtk_box_append (GTK_BOX (box), gear);
  }
  GtkWidget *g = ns_group (content, NULL);
  GtkWidget *item = ns_row_widget (g, NULL, box);
  gtk_widget_add_css_class (item, "ns-data-period-card");
  gtk_widget_add_css_class (item, "vibeos-space-lit");   /* a plate of controls, its lights lit, while Space is */
}

/* ---- the pages ---- */

static void
tab_toggled (GtkToggleButton *button, View *v)
{
  if (!gtk_toggle_button_get_active (button))
    return;
  for (NsDuNet n = 0; n < NS_DU_N_NETS; n++)
    if (v->tab[n] == GTK_WIDGET (button) && v->net != n) {
      v->net = n;
      gtk_widget_set_visible (v->note, n == NS_DU_MOBILE);
      ns_du_cycles_free (v->cycles);
      v->cycles = NULL;
      load (v);
    }
}

static View *
view_new (NsPage *page, NsDuNet net, const char *app)
{
  View *v = g_new0 (View, 1);
  v->page = page;
  v->net = net;
  v->app = g_strdup (app);
  v->cancel = g_cancellable_new ();
  v->bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  g_object_set_data_full (G_OBJECT (page), "ns-du", v, (GDestroyNotify) view_free);
  ns_later_init (page, page_fill);
  ns_page_on_back (page, page_back);
  if (v->bus) {
    v->changed = g_dbus_connection_signal_subscribe (v->bus, DU_NAME, DU_IFACE, "Changed", DU_PATH, NULL,
                                                     G_DBUS_SIGNAL_FLAGS_NONE, on_changed, page, NULL);
    /* the counters read now, so the figures are this minute's; the figures shown meanwhile are the last reading's,
     * and Changed fills them again */
    g_dbus_connection_call (v->bus, DU_NAME, DU_PATH, DU_IFACE, "Refresh", NULL, NULL,
                            G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, NULL, refreshed, NULL);
  }
  return v;
}

static GtkWidget *
missing_note (GtkWidget *content)
{
  /* the note's box, with its mark */
  GtkWidget *label = ns_footnote (content, ns_device_text (_("This phone does not count the data its apps use."),
                                                           _("This tablet does not count the data its apps use.")));
  return gtk_widget_get_parent (label);
}

static void
data_usage_page (NsDuNet net)
{
  GtkWidget *c;
  NsPage *page = ns_page_new (_("Data usage"), &c);
  gboolean modem = ns_caps_has (NS_CAP_MODEM);
  if (!modem && net == NS_DU_MOBILE)
    net = NS_DU_WIFI;
  View *v = view_new (page, net, NULL);
  v->missing = missing_note (c);
  gtk_widget_set_visible (v->missing, FALSE);
  v->body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (c), v->body);
  GtkWidget *b = v->body;

  /* mobile data's tab and Wi-Fi's, with a modem; Wi-Fi alone without */
  if (modem) {
    GtkWidget *tabs = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (tabs, "ns-data-tabs");
    gtk_box_set_homogeneous (GTK_BOX (tabs), TRUE);
    static const char *const names[] = { N_("Mobile data"), N_("Wi-Fi") };
    for (NsDuNet n = 0; n < G_N_ELEMENTS (names); n++) {
      v->tab[n] = gtk_toggle_button_new_with_label (_(names[n]));
      if (n)
        gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (v->tab[n]), GTK_TOGGLE_BUTTON (v->tab[0]));
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (v->tab[n]), n == net);
      g_signal_connect (v->tab[n], "toggled", G_CALLBACK (tab_toggled), v);
      gtk_box_append (GTK_BOX (tabs), v->tab[n]);
    }
    gtk_box_append (GTK_BOX (b), tabs);
  }
  period_card (v, b);
  v->total = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (v->total), 0);
  gtk_widget_add_css_class (v->total, "ns-data-total");
  set_total (v->total, 0);
  gtk_box_append (GTK_BOX (b), v->total);
  v->chart = ns_data_chart_new ();
  gtk_box_append (GTK_BOX (b), v->chart);
  v->note = gtk_label_new (ns_device_text (_("Data usage is measured by your phone. It may be different from your "
                                             "carrier's measurements."),
                                           _("Data usage is measured by your tablet. It may be different from your "
                                             "carrier's measurements.")));
  gtk_label_set_wrap (GTK_LABEL (v->note), TRUE);
  gtk_label_set_xalign (GTK_LABEL (v->note), 0);
  gtk_widget_add_css_class (v->note, "ns-data-note");
  gtk_box_append (GTK_BOX (b), v->note);
  /* a carrier's count is mobile data's only */
  gtk_widget_set_visible (v->note, net == NS_DU_MOBILE);
  v->list = ns_group (b, NULL);
  ns_group_set_visible (v->list, FALSE);
  v->empty = ns_note (b, _("No data used in this period"));
  gtk_widget_set_visible (v->empty, FALSE);
  load (v);
  ns_push (page);
}

void
ns_page_data_usage (GtkWidget *row, gpointer data)
{
  data_usage_page (NS_DU_MOBILE);
}

void
ns_page_data_usage_mobile (GtkWidget *row, gpointer data)
{
  data_usage_page (NS_DU_MOBILE);
}

void
ns_page_data_usage_wifi (GtkWidget *row, gpointer data)
{
  data_usage_page (NS_DU_WIFI);
}

static void
app_info_clicked (GtkWidget *row, gpointer id)
{
  ns_page_app (id);
}

static void
open_app (View *list, const char *id)
{
  if (!id || !list->cycles)
    return;
  g_autoptr (GIcon) gicon = NULL;
  gboolean special;
  g_autofree char *name = entry_look (list, id, &gicon, &special);
  GtkWidget *c;
  /* Android's title, the app's icon and name under it */
  NsPage *page = ns_page_new (_("App data usage"), &c);
  View *v = view_new (page, list->net, id);
  /* the same cycles as the list, the one it shows */
  v->cycles = g_array_new (FALSE, TRUE, sizeof (NsDuCycle));
  for (guint i = 0; i < list->cycles->len; i++) {
    NsDuCycle *s = &g_array_index (list->cycles, NsDuCycle, i);
    NsDuCycle copy = { g_strdup (s->first), g_strdup (s->last) };
    g_array_append_val (v->cycles, copy);
  }
  v->cycle = list->cycle;
  v->missing = missing_note (c);
  gtk_widget_set_visible (v->missing, FALSE);
  v->body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (c), v->body);
  GtkWidget *b = v->body;

  /* the app's icon and name, as its App info has them */
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  gtk_widget_add_css_class (head, "ns-page-head");
  GtkWidget *img = gtk_image_new_from_gicon (gicon);
  gtk_image_set_pixel_size (GTK_IMAGE (img), special ? 32 : 56);
  if (special) {
    GtkWidget *circle = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (circle, "ns-data-special");
    gtk_widget_add_css_class (circle, "ns-data-special-big");
    gtk_widget_add_css_class (circle, "vibeos-coin");
    gtk_widget_set_hexpand (img, TRUE);
    gtk_widget_set_hexpand (circle, FALSE);
    gtk_box_append (GTK_BOX (circle), img);
    img = circle;
  }
  gtk_widget_set_valign (img, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), img);
  GtkWidget *title = gtk_label_new (name);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_widget_add_css_class (title, "ns-big");
  gtk_box_append (GTK_BOX (head), title);
  gtk_box_append (GTK_BOX (b), head);

  period_card (v, b);
  v->total = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (v->total), 0);
  gtk_widget_add_css_class (v->total, "ns-data-total");
  set_total (v->total, 0);
  gtk_box_append (GTK_BOX (b), v->total);
  v->chart = ns_data_chart_new ();
  gtk_widget_add_css_class (v->chart, "ns-data-bars");
  gtk_box_append (GTK_BOX (b), v->chart);
  GtkWidget *g = ns_group (b, NULL);
  v->front = ns_row (g, NULL, _("Foreground"), "–");
  v->behind = ns_row (g, NULL, _("Background"), "–");
  g = ns_group (b, NULL);
  v->received = ns_row (g, NULL, _("Received"), "–");
  v->sent = ns_row (g, NULL, _("Sent"), "–");
  if (!special && app_info (list, id)) {
    g = ns_group (b, NULL);
    GtkWidget *r = ns_row (g, NULL, _("App info"), NULL);
    g_object_set_data_full (G_OBJECT (r), "ns-id", g_strdup (id), g_free);
    ns_row_on_activate (r, app_info_clicked, g_object_get_data (G_OBJECT (r), "ns-id"));
  }
  load_usage (v);
  ns_push (page);
}

/* ---- the warning and the cycle ---- */

typedef struct {
  GDBusConnection *bus;
  NsDuNet          net;
  guint            day;
  guint64          warning;
  GtkWidget       *day_row, *warn_switch, *warn_row;
} Warning;

static void
warning_free (Warning *w)
{
  g_clear_object (&w->bus);
  g_free (w);
}

static void
set_policy (Warning *w, const char *key, GVariant *value)
{
  GVariantBuilder b;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a{sv}"));
  g_variant_builder_add (&b, "{sv}", key, value);
  g_dbus_connection_call (w->bus, DU_NAME, DU_PATH, DU_IFACE, "SetPolicy",
                          g_variant_new ("(sa{sv})", ns_du_net_name (w->net), &b), NULL,
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, NULL, refreshed, NULL);
}

static void
warning_show (Warning *w)
{
  ns_switch_quiet (w->warn_switch, w->warning != 0);
  gtk_widget_set_sensitive (w->warn_row, w->warning != 0);
  g_autofree char *size = w->warning ? ns_du_size (w->warning) : NULL;
  ns_row_set_subtitle (w->warn_row, size ? size : _("Not set"));
  ns_row_pick_select (w->day_row, w->day ? w->day - 1 : 0);
}

static void
day_picked (GtkWidget *row, guint index, gpointer data)
{
  Warning *w = data;
  w->day = index + 1;
  set_policy (w, "cycle-day", g_variant_new_uint32 (w->day));
}

static void
warning_entered (const char *text, gpointer data)
{
  Warning *w = data;
  guint64 bytes;
  if (!text)
    return;
  if (!ns_du_parse_gb (text, &bytes)) {
    /* a number of gigabytes only; anything else leaves the warning as it was */
    warning_show (w);
    return;
  }
  w->warning = bytes;
  set_policy (w, "warning", g_variant_new_uint64 (bytes));
  warning_show (w);
}

static void
warning_tapped (GtkWidget *row, gpointer data)
{
  Warning *w = data;
  g_autofree char *now = ns_du_gb_text (w->warning ? w->warning : 2000000000);
  ns_ask (row, _("Data warning"), _("In gigabytes (GB)"), now, FALSE, _("Set"), warning_entered, w);
}

static void
warning_switched (GtkWidget *sw, GParamSpec *ps, gpointer data)
{
  Warning *w = data;
  if (ns_switch_syncing (sw))
    return;
  if (ns_switch_get_active (sw)) {
    /* on: Android's 2 GB until another is set */
    w->warning = w->warning ? w->warning : 2000000000;
  } else {
    w->warning = 0;
  }
  set_policy (w, "warning", g_variant_new_uint64 (w->warning));
  warning_show (w);
}

static void
warning_policy_got (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);
  NsPage *page = data;
  Warning *w = g_object_get_data (G_OBJECT (page), "ns-du-warning");
  if (w && reply) {
    g_autoptr (GVariant) policy = g_variant_get_child_value (reply, 0);
    g_variant_lookup (policy, "cycle-day", "u", &w->day);
    g_variant_lookup (policy, "warning", "t", &w->warning);
    warning_show (w);
  } else if (w) {
    g_message ("data usage: %s", error ? error->message : "no policy");
  }
  g_object_unref (page);
}

void
ns_page_data_warning (GtkWidget *row, gpointer data)
{
  /* data: the network + 1 (the list's gear), or NULL (SIMs' row): mobile data */
  NsDuNet net = data ? (NsDuNet) (GPOINTER_TO_INT (data) - 1) : NS_DU_MOBILE;
  GtkWidget *c;
  NsPage *page = ns_page_new (net == NS_DU_MOBILE ? _("Data warning") : _("Wi-Fi data warning"), &c);
  Warning *w = g_new0 (Warning, 1);
  w->net = net;
  w->day = 1;
  w->bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  g_object_set_data_full (G_OBJECT (page), "ns-du-warning", w, (GDestroyNotify) warning_free);

  GtkWidget *g = ns_group (c, NULL);
  /* the days of a month, as they are written */
  g_autoptr (GPtrArray) days = g_ptr_array_new_with_free_func (g_free);
  for (guint d = 1; d <= 31; d++)
    g_ptr_array_add (days, g_strdup_printf ("%u", d));
  g_ptr_array_add (days, NULL);
  w->day_row = ns_row_pick_names (g, _("Usage cycle reset date"), (const char *const *) days->pdata, 0, day_picked,
                                  w);
  g_autoptr (GPtrArray) summaries = g_ptr_array_new_with_free_func (g_free);
  for (guint d = 1; d <= 31; d++)
    /* TRANSLATORS: when the data's monthly cycle starts again */
    g_ptr_array_add (summaries, g_strdup_printf (_("Day %u of each month"), d));
  g_ptr_array_add (summaries, NULL);
  ns_row_pick_set_summaries (w->day_row, (const char *const *) summaries->pdata);

  g = ns_group (c, NULL);
  GtkWidget *on = ns_row_toggle (g, NULL, _("Set data warning"), NULL);
  w->warn_switch = ns_row_get_switch (on);
  g_signal_connect (w->warn_switch, "notify::active", G_CALLBACK (warning_switched), w);
  w->warn_row = ns_row (g, NULL, _("Data warning"), _("Not set"));
  ns_row_on_activate (w->warn_row, warning_tapped, w);
  ns_footnote (c, ns_device_text (_("A notification says when the data this phone measured reaches the warning. "
                                    "It may be different from your carrier's measurements."),
                                  _("A notification says when the data this tablet measured reaches the warning. "
                                    "It may be different from your carrier's measurements.")));
  warning_show (w);
  if (w->bus)
    g_dbus_connection_call (w->bus, DU_NAME, DU_PATH, DU_IFACE, "GetPolicy",
                            g_variant_new ("(s)", ns_du_net_name (net)), G_VARIANT_TYPE ("(a{sv})"),
                            G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, NULL, warning_policy_got,
                            g_object_ref (page));
  ns_push (page);
}

/* ---- a row's summary: this cycle's data ---- */

typedef struct {
  GtkWidget       *row;
  GDBusConnection *bus;
  NsDuNet          net;
  char            *cycle;
} Summary;

static void
summary_free (Summary *s)
{
  g_clear_object (&s->row);
  g_clear_object (&s->bus);
  g_free (s->cycle);
  g_free (s);
}

static void
summary_usage_got (GObject *src, GAsyncResult *res, gpointer data)
{
  Summary *s = data;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  guint64 rx, tx;
  if (reply && g_variant_is_of_type (reply, G_VARIANT_TYPE ("(tta(stttt)a(stt))"))) {
    g_variant_get (reply, "(tt@a(stttt)@a(stt))", &rx, &tx, NULL, NULL);
    g_autofree char *size = ns_du_size (rx + tx);
    /* TRANSLATORS: Data usage's summary: the data used (“1.20 GB”), on mobile data or on Wi-Fi, and the cycle's
     * dates (“Dec 1 – 31”) */
    g_autofree char *text = s->net == NS_DU_MOBILE ? g_strdup_printf (_("%s of mobile data used %s"), size, s->cycle)
                                                   : g_strdup_printf (_("%s of Wi-Fi data used %s"), size, s->cycle);
    ns_row_set_subtitle (s->row, text);
  }
  summary_free (s);
}

static void
summary_cycles_got (GObject *src, GAsyncResult *res, gpointer data)
{
  Summary *s = data;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, NULL);
  GArray *cycles = ns_du_cycles_from_variant (reply);
  if (!cycles || !cycles->len) {
    ns_du_cycles_free (cycles);
    summary_free (s);
    return;
  }
  NsDuCycle *c = &g_array_index (cycles, NsDuCycle, 0);
  s->cycle = cycle_text (c);
  g_dbus_connection_call (s->bus, DU_NAME, DU_PATH, DU_IFACE, "GetUsage",
                          g_variant_new ("(sss)", ns_du_net_name (s->net), c->first, c->last),
                          G_VARIANT_TYPE ("(tta(stttt)a(stt))"), G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, NULL,
                          summary_usage_got, s);
  ns_du_cycles_free (cycles);
}

void
ns_data_usage_summary (GtkWidget *row)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  if (!bus)
    return;
  Summary *s = g_new0 (Summary, 1);
  s->row = g_object_ref (row);
  s->bus = g_object_ref (bus);
  s->net = ns_caps_has (NS_CAP_MODEM) ? NS_DU_MOBILE : NS_DU_WIFI;
  g_dbus_connection_call (bus, DU_NAME, DU_PATH, DU_IFACE, "GetCycles",
                          g_variant_new ("(su)", ns_du_net_name (s->net), 1), G_VARIANT_TYPE ("(a(ss))"),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, TIMEOUT, NULL, summary_cycles_got, s);
}

/* ---- the warning's notification ---- */

void
ns_data_usage_alert (GApplication *app, GVariant *param)
{
  const char *net, *kind;
  guint64 used, threshold;
  if (!param || !g_variant_is_of_type (param, G_VARIANT_TYPE ("(sstt)")))
    return;
  g_variant_get (param, "(&s&stt)", &net, &kind, &used, &threshold);
  gboolean mobile = !strcmp (net, "mobile");
  g_autofree char *size = ns_du_size (used);
  g_autoptr (GNotification) n = g_notification_new (!strcmp (kind, "limit") ? _("Data limit reached")
                                                                              : _("Data warning reached"));
  /* TRANSLATORS: %s is the data used so far in this cycle (“2.01 GB”) */
  g_autofree char *body = mobile ? g_strdup_printf (_("%s of mobile data used in this cycle"), size)
                                 : g_strdup_printf (_("%s of Wi-Fi data used in this cycle"), size);
  g_notification_set_body (n, body);
  g_autoptr (GIcon) icon = g_themed_icon_new (mobile ? "network-cellular-symbolic" : "network-wireless-symbolic");
  g_notification_set_icon (n, icon);
  g_notification_set_default_action_and_target_value (
    n, "app.launch-panel",
    g_variant_new ("(s@av)", mobile ? "data-usage-mobile" : "data-usage-wifi",
                   g_variant_new_array (G_VARIANT_TYPE_VARIANT, NULL, 0)));
  g_autofree char *id = g_strdup_printf ("data-usage-%s", mobile ? "mobile" : "wifi");
  g_application_send_notification (app, id, n);
}
