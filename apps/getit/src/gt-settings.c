/* gt-settings: Getit's settings (gt-pages.h), on VibeOS's settings pages: Storage, Bandwidth, Torrents, Network,
 * Power and Interface, as Flud groups its own. They are the vibeos.Getit keys; the daemon follows them as they
 * change. */
#include "gt-pages.h"

#include "gt-format.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <vibeos.h>

typedef struct {
  GSettings *settings;
  GtkWidget *page;
} Page;

static GSettings *
settings (void)
{
  static GSettings *s;

  if (!s)
    s = g_settings_new ("vibeos.Getit");
  return s;
}

static void
on_pop (GtkWidget *bar, gpointer data)
{
  gt_ui_pop (bar);
}

static GtkWidget *
page_new (const char *title, GtkWidget **content)
{
  GtkWidget *page = vibeos_settings_page_new (title, content);

  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (on_pop), NULL);
  return page;
}

/* ---- rows that show a key's value and change it --------------------------------------------------------------- */

typedef char *(*Describe) (GSettings *s, const char *key);

typedef struct {
  GtkWidget  *row;
  const char *key;
  Describe    describe;
} ValueRow;

static void
value_row_update (GSettings *s, const char *key, GtkWidget *row)
{
  ValueRow *v = g_object_get_data (G_OBJECT (row), "gt-value");
  g_autofree char *text = v->describe (s, v->key);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (v->row), text);
}

static GtkWidget *
value_row (GtkWidget *group, const char *title, const char *key, Describe describe, GCallback clicked)
{
  ValueRow *v = g_new0 (ValueRow, 1);
  g_autofree char *signal = g_strconcat ("changed::", key, NULL);

  v->row = vibeos_list_row_new (title, NULL);
  v->key = key;
  v->describe = describe;
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (v->row), TRUE);
  g_object_set_data_full (G_OBJECT (v->row), "gt-value", v, g_free);
  g_signal_connect (v->row, "clicked", clicked, (gpointer) key);
  /* the row is the handler's data, so the handler goes when the row does */
  g_signal_connect_object (settings (), signal, G_CALLBACK (value_row_update), v->row, 0);
  value_row_update (settings (), key, v->row);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), v->row);
  return v->row;
}

static GtkWidget *
switch_row (GtkWidget *group, const char *title, const char *summary, const char *key)
{
  return vibeos_settings_row_switch (group, NULL, title, summary, settings (), key);
}

static GtkWidget *
link_row (GtkWidget *group, const char *icon, VibeosColor fill, VibeosColor glyph, const char *title,
          const char *summary, GCallback clicked)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);
  GdkRGBA f = vibeos_color (fill), g = vibeos_color (glyph);

  if (icon)
    vibeos_list_row_set_icon_circle (VIBEOS_LIST_ROW (row), icon, &f, &g);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_signal_connect (row, "clicked", clicked, NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

/* ---- describing values ---------------------------------------------------------------------------------------- */

static char *
describe_folder (GSettings *s, const char *key)
{
  g_autofree char *path = g_settings_get_string (s, key);

  if (*path)
    return g_steal_pointer (&path);
  return g_strdup (g_str_equal (key, "download-folder") ? _("Downloads") : _("Not chosen"));
}

static char *
describe_limit (GSettings *s, const char *key)
{
  return gt_format_limit (g_settings_get_int (s, key));
}

static char *
describe_count (GSettings *s, const char *key)
{
  int n = g_settings_get_int (s, key);
  return n < 0 ? g_strdup (_("No limit")) : g_strdup_printf ("%d", n);
}

static char *
describe_port (GSettings *s, const char *key)
{
  int n = g_settings_get_int (s, key);
  return n <= 0 ? g_strdup (_("Any free port, chosen at each start")) : g_strdup_printf ("%d", n);
}

static char *
describe_ratio (GSettings *s, const char *key)
{
  double r = g_settings_get_double (s, key);
  return r <= 0 ? g_strdup (_("Never")) : g_strdup_printf (_("At a ratio of %.2f"), r);
}

static char *
describe_minutes (GSettings *s, const char *key)
{
  int m = g_settings_get_int (s, key);
  if (m <= 0)
    return g_strdup (_("Never"));
  g_autofree char *d = gt_format_duration ((gint64) m * 60);
  return g_strdup_printf (_("After %s"), d);
}

static char *
describe_trackers (GSettings *s, const char *key)
{
  g_auto (GStrv) list = g_settings_get_strv (s, key);
  guint n = g_strv_length (list);
  return n == 0 ? g_strdup (_("None")) : g_strdup_printf (ngettext ("%u tracker", "%u trackers", n), n);
}

static const char *const encryption_ids[] = { "prefer", "require", "off", NULL };
static const char *const encryption_names[] = { N_("Preferred"), N_("Required"), N_("Off"), NULL };
static const char *const theme_ids[] = { "system", "light", "dark", NULL };
static const char *const theme_names[] = { N_("As the system"), N_("Light"), N_("Dark"), NULL };
static const int battery_levels[] = { 0, 15, 25, 50 };
static const char *const battery_names[] = { N_("Never"), N_("Below 15%"), N_("Below 25%"), N_("Below 50%"), NULL };

static int
index_of (const char *const *ids, const char *id)
{
  for (int i = 0; ids[i]; i++)
    if (g_str_equal (ids[i], id))
      return i;
  return 0;
}

static char *
describe_choice (GSettings *s, const char *key)
{
  g_autofree char *id = g_settings_get_string (s, key);
  if (g_str_equal (key, "encryption"))
    return g_strdup (_(encryption_names[index_of (encryption_ids, id)]));
  return g_strdup (_(theme_names[index_of (theme_ids, id)]));
}

static char *
describe_battery (GSettings *s, const char *key)
{
  int level = g_settings_get_int (s, key);
  for (guint i = 0; i < G_N_ELEMENTS (battery_levels); i++)
    if (battery_levels[i] == level)
      return g_strdup (_(battery_names[i]));
  return g_strdup_printf (_("Below %d%%"), level);
}

/* ---- changing values ------------------------------------------------------------------------------------------ */

static void
on_folder_chosen (GObject *source, GAsyncResult *res, gpointer data)
{
  const char *key = data;
  g_autoptr (GFile) folder = gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), res, NULL);
  g_autofree char *path = folder ? g_file_get_path (folder) : NULL;

  if (path)
    g_settings_set_string (settings (), key, path);
}

static void
on_folder (GtkWidget *row, const char *key)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autofree char *now = g_settings_get_string (settings (), key);

  gtk_file_dialog_set_title (dialog, g_str_equal (key, "watch-folder-path") ? _("Folder to watch") : _("Save to"));
  if (*now)
    {
      g_autoptr (GFile) initial = g_file_new_for_path (now);
      gtk_file_dialog_set_initial_folder (dialog, initial);
    }
  gtk_file_dialog_select_folder (dialog, GTK_WINDOW (gtk_widget_get_root (row)), NULL, on_folder_chosen, (gpointer) key);
}

static void
on_number_set (const char *text, gpointer data)
{
  const char *key = data;
  char *end = NULL;
  gint64 n = g_ascii_strtoll (text, &end, 10);

  if (!*text || (end && *end) || n < 0 || n > G_MAXINT / 1024)
    return;
  if (g_str_equal (key, "port") && n > 65535)
    return;
  g_settings_set_int (settings (), key, (int) n);
}

static const char *
number_hint (const char *key)
{
  if (g_str_equal (key, "download-limit") || g_str_equal (key, "upload-limit"))
    return _("In kB/s; 0 for no limit.");
  if (g_str_equal (key, "port"))
    return _("From 1024 to 65535; 0 for any free one. Your router may need it forwarded for peers to reach you.");
  if (g_str_equal (key, "seed-time-limit"))
    return _("In minutes; 0 for never.");
  return NULL;
}

static void
on_number_titled (GtkWidget *row, const char *key)
{
  const char *title = g_object_get_data (G_OBJECT (row), "gt-title");
  gt_ui_ask_number (row, title, number_hint (key), g_settings_get_int (settings (), key), on_number_set,
                    (gpointer) key);
}

static void
on_ratio_set (const char *text, gpointer data)
{
  g_autofree char *dotted = g_strdelimit (g_strdup (text), ",", '.');
  char *end = NULL;
  double r = g_ascii_strtod (dotted, &end);

  if (*text && end && !*end && r >= 0 && r < 1000)
    g_settings_set_double (settings (), "ratio-limit", r);
}

static void
on_ratio (GtkWidget *row, const char *key)
{
  g_autofree char *now = g_strdup_printf ("%.2f", g_settings_get_double (settings (), key));
  gt_ui_ask_text (row, _("Stop at share ratio"), _("Uploaded divided by downloaded: 1.0 gives back as much as was "
                                                   "taken. 0 for never."),
                  now, "1.0", FALSE, on_ratio_set, NULL);
}

static void
on_trackers_set (const char *text, gpointer data)
{
  g_auto (GStrv) lines = g_strsplit_set (text, "\n ", -1);
  g_autoptr (GStrvBuilder) b = g_strv_builder_new ();

  for (char **l = lines; *l; l++)
    if (g_str_has_prefix (*l, "http://") || g_str_has_prefix (*l, "https://") || g_str_has_prefix (*l, "udp://"))
      g_strv_builder_add (b, *l);
  g_auto (GStrv) list = g_strv_builder_end (b);
  g_settings_set_strv (settings (), "default-trackers", (const char *const *) list);
}

static void
on_trackers (GtkWidget *row, const char *key)
{
  g_auto (GStrv) list = g_settings_get_strv (settings (), key);
  g_autofree char *text = g_strjoinv ("\n", list);
  gt_ui_ask_text (row, _("Default trackers"), _("Added to every new torrent that is not private: one address a "
                                                "line."),
                  text, NULL, TRUE, on_trackers_set, NULL);
}

static void
on_choice_picked (GtkWidget *picker, guint index, gpointer data)
{
  const char *key = data;

  if (g_str_equal (key, "encryption"))
    g_settings_set_string (settings (), key, encryption_ids[index]);
  else if (g_str_equal (key, "theme"))
    g_settings_set_string (settings (), key, theme_ids[index]);
  else if (g_str_equal (key, "battery-limit") && index < G_N_ELEMENTS (battery_levels))
    g_settings_set_int (settings (), key, battery_levels[index]);
}

static void
open_picker (GtkWidget *row, const char *key, const char *title, const char *const *names, int selected)
{
  g_autoptr (GStrvBuilder) b = g_strv_builder_new ();
  for (int i = 0; names[i]; i++)
    g_strv_builder_add (b, _(names[i]));
  g_auto (GStrv) labels = g_strv_builder_end (b);
  GtkWidget *picker = vibeos_settings_picker_new (title, (const char *const *) labels, selected, on_choice_picked,
                                                  (gpointer) key);
  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_pop), NULL);
  gt_ui_push (row, picker);
}

static void
on_choice (GtkWidget *row, const char *key)
{
  g_autofree char *now = g_settings_get_string (settings (), key);

  if (g_str_equal (key, "encryption"))
    open_picker (row, key, _("Encryption"), encryption_names, index_of (encryption_ids, now));
  else
    open_picker (row, key, _("Theme"), theme_names, index_of (theme_ids, now));
}

static void
on_battery (GtkWidget *row, const char *key)
{
  int level = g_settings_get_int (settings (), key), selected = 0;
  for (guint i = 0; i < G_N_ELEMENTS (battery_levels); i++)
    if (battery_levels[i] == level)
      selected = i;
  open_picker (row, key, _("Pause at low battery"), battery_names, selected);
}

static GtkWidget *
number_row (GtkWidget *group, const char *title, const char *key, Describe describe)
{
  GtkWidget *row = value_row (group, title, key, describe, G_CALLBACK (on_number_titled));
  g_object_set_data_full (G_OBJECT (row), "gt-title", g_strdup (title), g_free);
  return row;
}

/* ---- the pages ------------------------------------------------------------------------------------------------ */

static void
on_storage (GtkWidget *row, gpointer data)
{
  GtkWidget *content, *page = page_new (_("Storage"), &content), *g;

  g = vibeos_settings_group (content, NULL);
  value_row (g, _("Save to"), "download-folder", describe_folder, G_CALLBACK (on_folder));
  g = vibeos_settings_group (content, _("When a download finishes"));
  switch_row (g, _("Move it"), _("Its files go to another folder once complete"), "move-finished");
  value_row (g, _("Move to"), "move-finished-folder", describe_folder, G_CALLBACK (on_folder));
  g = vibeos_settings_group (content, _("Watched folder"));
  switch_row (g, _("Add the torrents put in a folder"),
              _("A .torrent file saved there is added, and renamed to .torrent.added"), "watch-folder");
  value_row (g, _("Folder to watch"), "watch-folder-path", describe_folder, G_CALLBACK (on_folder));
  gt_ui_push (row, page);
}

static void
on_bandwidth (GtkWidget *row, gpointer data)
{
  GtkWidget *content, *page = page_new (_("Bandwidth"), &content), *g;

  g = vibeos_settings_group (content, _("Speed limits"));
  number_row (g, _("Download limit"), "download-limit", describe_limit);
  number_row (g, _("Upload limit"), "upload-limit", describe_limit);
  g = vibeos_settings_group (content, _("Connections"));
  number_row (g, _("Connections at most"), "max-connections", describe_count);
  gt_ui_push (row, page);
}

static void
on_torrents (GtkWidget *row, gpointer data)
{
  GtkWidget *content, *page = page_new (_("Torrents"), &content), *g;

  g = vibeos_settings_group (content, _("Queue"));
  number_row (g, _("Downloading at once"), "max-downloads", describe_count);
  number_row (g, _("Seeding at once"), "max-seeds", describe_count);
  number_row (g, _("Active at once"), "max-active", describe_count);
  switch_row (g, _("New torrents first"), _("A torrent added goes to the front of the queue"), "add-to-top");
  g = vibeos_settings_group (content, _("Seeding"));
  switch_row (g, _("Seed when done"), _("Share what was downloaded with others afterwards"), "seed");
  value_row (g, _("Stop at share ratio"), "ratio-limit", describe_ratio, G_CALLBACK (on_ratio));
  number_row (g, _("Stop seeding after (minutes)"), "seed-time-limit", describe_minutes);
  g = vibeos_settings_group (content, _("New torrents"));
  switch_row (g, _("Download in order"), _("Pieces in their order, so a video can play while it downloads"),
              "sequential");
  switch_row (g, _("First and last pieces first"), _("A file's start and end come first, for previews"),
              "first-last");
  value_row (g, _("Default trackers"), "default-trackers", describe_trackers, G_CALLBACK (on_trackers));
  gt_ui_push (row, page);
}

static void
on_network (GtkWidget *row, gpointer data)
{
  GtkWidget *content, *page = page_new (_("Network"), &content), *g;

  g = vibeos_settings_group (content, NULL);
  switch_row (g, _("Wi-Fi only"), _("Never on mobile data: transfers wait for Wi-Fi or a cable"), "wifi-only");
  g = vibeos_settings_group (content, _("Connections"));
  number_row (g, _("Incoming port"), "port", describe_port);
  value_row (g, _("Encryption"), "encryption", describe_choice, G_CALLBACK (on_choice));
  switch_row (g, _("Port forwarding"), _("Ask the router to open the port (UPnP and NAT-PMP)"), "upnp");
  switch_row (g, _("µTP"), _("Connections that give way to the rest of your traffic"), "utp");
  g = vibeos_settings_group (content, _("Finding peers"));
  switch_row (g, _("DHT"), _("Peers found without a tracker"), "dht");
  switch_row (g, _("Peer exchange"), _("Peers learn of others from each other"), "pex");
  switch_row (g, _("Local discovery"), _("Peers on the same network"), "lsd");
  vibeos_settings_footnote (content, _("Private torrents use their trackers only, whatever is set here."));
  gt_ui_push (row, page);
}

static void
on_power (GtkWidget *row, gpointer data)
{
  GtkWidget *content, *page = page_new (_("Power"), &content), *g;

  g = vibeos_settings_group (content, NULL);
  switch_row (g, _("Only while charging"), _("Transfers wait until the phone is on the charger"), "only-charging");
  value_row (g, _("Pause at low battery"), "battery-limit", describe_battery, G_CALLBACK (on_battery));
  switch_row (g, _("Keep awake while downloading"),
              _("The phone does not sleep while a torrent downloads. It uses more battery."), "keep-awake");
  g = vibeos_settings_group (content, _("In the background"));
  switch_row (g, _("Resume at start"), _("Torrents left going go on when the phone starts"), "start-at-login");
  switch_row (g, _("Quit when downloads finish"), _("Seeding stops then too"), "quit-when-done");
  vibeos_settings_footnote (content, _("Downloads go on with Getit closed, while its notification shows. Shut down "
                                       "in the menu stops them."));
  gt_ui_push (row, page);
}

static void
on_interface (GtkWidget *row, gpointer data)
{
  GtkWidget *content, *page = page_new (_("Interface"), &content), *g;

  g = vibeos_settings_group (content, NULL);
  value_row (g, _("Theme"), "theme", describe_choice, G_CALLBACK (on_choice));
  switch_row (g, _("Notify when a download finishes"), NULL, "notify-finished");
  gt_ui_push (row, page);
}

GtkWidget *
gt_settings_new (void)
{
  GtkWidget *content, *page = page_new (_("Settings"), &content), *g;

  g = vibeos_settings_group (content, NULL);
  link_row (g, "gt-hard-drive-symbolic", VIBEOS_CATEGORY_SYSTEM, VIBEOS_ON_CATEGORY_SYSTEM, _("Storage"),
            _("Where downloads go, the watched folder"), G_CALLBACK (on_storage));
  link_row (g, "gt-gauge-symbolic", VIBEOS_CATEGORY_NETWORK, VIBEOS_ON_CATEGORY_NETWORK, _("Bandwidth"),
            _("Speed limits, connections"), G_CALLBACK (on_bandwidth));
  link_row (g, "gt-queue-symbolic", VIBEOS_CATEGORY_APPS, VIBEOS_ON_CATEGORY_APPS, _("Torrents"),
            _("Queue, seeding, defaults for new torrents"), G_CALLBACK (on_torrents));
  link_row (g, "gt-network-symbolic", VIBEOS_CATEGORY_NETWORK, VIBEOS_ON_CATEGORY_NETWORK, _("Network"),
            _("Wi-Fi only, port, encryption, DHT"), G_CALLBACK (on_network));
  link_row (g, "gt-battery-symbolic", VIBEOS_CATEGORY_BATTERY, VIBEOS_ON_CATEGORY_BATTERY, _("Power"),
            _("Charging, battery, sleep, the background"), G_CALLBACK (on_power));
  link_row (g, "gt-palette-symbolic", VIBEOS_CATEGORY_DISPLAY, VIBEOS_ON_CATEGORY_DISPLAY, _("Interface"),
            _("Theme, notifications"), G_CALLBACK (on_interface));
  return page;
}

void
gt_settings_open_page (GtkWidget *anchor, const char *name)
{
  static const struct { const char *name; void (*open) (GtkWidget *, gpointer); } pages[] = {
    { "storage", on_storage }, { "bandwidth", on_bandwidth }, { "torrents", on_torrents },
    { "network", on_network }, { "power", on_power }, { "interface", on_interface },
  };

  for (gsize i = 0; i < G_N_ELEMENTS (pages); i++)
    if (g_str_equal (pages[i].name, name))
      pages[i].open (anchor, NULL);
}
