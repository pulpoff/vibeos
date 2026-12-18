/* Info's window (info-window.h) */
#include "info-window.h"
#include "info-env.h"
#include "info-pager.h"
#include "info-prefs.h"
#include "info-tab-strip.h"
#include "info-tabs.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gunixfdlist.h>
#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vibeos.h>

#define PORTAL_NAME   "org.freedesktop.portal.Desktop"
#define PORTAL_PATH   "/org/freedesktop/portal/desktop"
#define EMAIL_IFACE   "org.freedesktop.portal.Email"
#define COLUMN        720   /* dp: the rows' column on a wide window */
#define SUB_INSET     40    /* dp: a core's row under the clock's */
#define RAIL_MIN_W    600   /* dp: the rail at the side from this width, */
#define RAIL_MIN_H    560   /* and this height (its seven tabs fit) */

typedef struct _Win Win;

/* one tab's page: its rows, made from the table it shows */
typedef struct {
  Win       *win;
  InfoTab    tab;
  GtkWidget *scroll, *list;
  InfoTable *shown;
  GPtrArray *rows;      /* the row of each item, NULL for a group's header */
  GPtrArray *values;    /* the value label of each item that has one at its end, else NULL */
  gboolean   filled;
} Page;

struct _Win {
  GtkWidget    *window, *stack, *bar, *strip, *rail, *pager, *snackbar, *more, *share;
  GtkWidget    *settings;
  Page          pages[INFO_N_TABS];
  int           current;
  InfoState    *state;
  InfoPrefs     prefs;
  InfoEnv       env;
  InfoBus      *bus;
  VibeosLayout *layout;
  guint         timer, interval;
  gboolean      gl_read;
};

static const VibeosAboutSection about_credits[] = {
  /* TRANSLATORS: keep the links' markup as it is */
  { "Font Awesome", N_("The icons are <a href=\"https://fontawesome.com\">Font Awesome</a> Free's, under the Creative "
                       "Commons Attribution 4.0 License.") },
  { NULL }
};

static const VibeosAboutSection about_legal[] = {
  /* TRANSLATORS: keep the links' markup as it is */
  { "Font Awesome", N_("Font Awesome Free 7.0.0 by Fonticons, Inc., icons under "
                       "<a href=\"https://creativecommons.org/licenses/by/4.0/\">CC BY 4.0</a>.") },
  { NULL }
};

static const VibeosAboutInfo about = { .name = N_("Info"), .icon_name = "vibeos.Info", .credits = about_credits,
                                       .legal = about_legal };

static void toast (Win *win, const char *text);
static void refresh (Win *win);

/* ---- a page's rows -------------------------------------------------------------------------------------------- */

static GtkWidget *
value_label (const char *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_selectable (GTK_LABEL (label), FALSE);
  gtk_widget_add_css_class (label, "vibeos-list-row-value");
  gtk_widget_add_css_class (label, "info-value");
  return label;
}

static void
rebuild (Page *page, InfoTable *table)
{
  VibeosCardList *list = VIBEOS_CARD_LIST (page->list);
  GdkRGBA fill = vibeos_color (VIBEOS_PRIMARY_CONTAINER), glyph = vibeos_color (VIBEOS_ON_PRIMARY_CONTAINER);

  vibeos_card_list_remove_all (list);
  g_ptr_array_set_size (page->rows, 0);
  g_ptr_array_set_size (page->values, 0);
  for (guint i = 0; i < info_table_size (table); i++)
    {
      const InfoItem *item = info_table_item (table, i);
      GtkWidget *row = NULL, *value = NULL;

      switch (item->kind)
        {
        case INFO_ITEM_GROUP:
          vibeos_card_list_add_group (list, item->label);
          break;
        case INFO_ITEM_HERO:
          row = vibeos_list_row_new (item->label, item->value && *item->value ? item->value : NULL);
          vibeos_list_row_set_icon_circle (VIBEOS_LIST_ROW (row), info_tab_icon (page->tab), &fill, &glyph);
          gtk_widget_add_css_class (row, "info-hero");
          break;
        case INFO_ITEM_TWO_LINE:
          row = vibeos_list_row_new (item->label, item->value);
          break;
        case INFO_ITEM_NOTE:
          row = vibeos_list_row_new (item->label, NULL);
          break;
        case INFO_ITEM_ROW:
        case INFO_ITEM_SUB:
          row = vibeos_list_row_new (item->label, NULL);
          value = value_label (item->value);
          vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), value);
          vibeos_list_row_set_description (VIBEOS_LIST_ROW (row), item->value);
          if (item->kind == INFO_ITEM_SUB)
            vibeos_list_row_set_text_inset (VIBEOS_LIST_ROW (row), SUB_INSET);
          break;
        }
      if (row)
        {
          vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
          vibeos_card_list_append (list, row);
        }
      g_ptr_array_add (page->rows, row);
      g_ptr_array_add (page->values, value);
    }
}

/* the same rows, their words changed where they did */
static void
update (Page *page, InfoTable *table)
{
  for (guint i = 0; i < info_table_size (table); i++)
    {
      const InfoItem *now = info_table_item (table, i), *was = info_table_item (page->shown, i);
      GtkWidget *row = page->rows->pdata[i], *value = page->values->pdata[i];

      if (!row || !g_strcmp0 (now->value, was->value))
        continue;
      if (value)
        {
          gtk_label_set_text (GTK_LABEL (value), now->value);
          vibeos_list_row_set_description (VIBEOS_LIST_ROW (row), now->value);
        }
      else if (now->kind != INFO_ITEM_NOTE)
        vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), now->value && *now->value ? now->value : NULL);
    }
}

static void
page_fill (Page *page)
{
  Win *win = page->win;
  InfoTable *table;

  if (page->tab == INFO_TAB_ABOUT)
    return;
  table = info_tab_fill (page->tab, win->state, &win->prefs, &win->env);
  if (page->shown && info_table_same_shape (page->shown, table))
    update (page, table);
  else
    rebuild (page, table);
  g_clear_pointer (&page->shown, info_table_free);
  page->shown = table;
  page->filled = TRUE;
}

static GtkWidget *
page_scroller (GtkWidget *child)
{
  GtkWidget *scroll = spongy_scroll_view_new ();
  GtkWidget *clamp = vibeos_clamp_new (child, COLUMN);

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), clamp);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_widget_set_hexpand (scroll, TRUE);
  gtk_widget_add_css_class (scroll, "info-page");
  return scroll;
}

static void
page_init (Win *win, Page *page, InfoTab tab)
{
  page->win = win;
  page->tab = tab;
  page->rows = g_ptr_array_new ();
  page->values = g_ptr_array_new ();
  page->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (page->list), 8, 24);
  page->scroll = page_scroller (page->list);
  gtk_accessible_update_property (GTK_ACCESSIBLE (page->scroll), GTK_ACCESSIBLE_PROPERTY_LABEL, info_tab_title (tab),
                                  -1);
}

static void
page_clear (Page *page)
{
  g_clear_pointer (&page->shown, info_table_free);
  g_clear_pointer (&page->rows, g_ptr_array_unref);
  g_clear_pointer (&page->values, g_ptr_array_unref);
}

/* ---- the report ----------------------------------------------------------------------------------------------- */

static char *
report_text (Win *win)
{
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();

  info_bus_read (win->bus, &win->env);
  return info_report (win->state, &win->prefs, &win->env, now);
}

static char *
report_name (void)
{
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *date = g_date_time_format (now, "%Y-%m-%d");

  /* TRANSLATORS: the report's file name; %s is the date, 2026-12-17 */
  return g_strdup_printf (_("Info report %s.txt"), date);
}

static void
on_saved (GObject *source, GAsyncResult *result, gpointer data)
{
  Win *win = data;
  g_autoptr(GError) error = NULL;

  if (g_file_replace_contents_finish (G_FILE (source), result, NULL, &error))
    toast (win, _("Report saved"));
  else
    {
      g_warning ("Could not save the report: %s", error->message);
      toast (win, _("Could not save the report"));
    }
  g_object_unref (win->window);
}

static void
on_save_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  Win *win = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GFile) file = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, &error);
  g_autoptr(GBytes) bytes = NULL;
  char *text;

  if (!file)
    {
      g_object_unref (win->window);
      return;
    }
  text = report_text (win);
  bytes = g_bytes_new_take (text, strlen (text));
  g_file_replace_contents_bytes_async (file, bytes, NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION, NULL, on_saved,
                                       win);
}

static void
save_report (gpointer data)
{
  Win *win = data;
  g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autofree char *name = report_name ();

  gtk_file_dialog_set_title (dialog, _("Save report"));
  gtk_file_dialog_set_initial_name (dialog, name);
  g_object_ref (win->window);
  gtk_file_dialog_save (dialog, GTK_WINDOW (win->window), NULL, on_save_chosen, win);
}

static void
on_composed (GObject *source, GAsyncResult *result, gpointer data)
{
  Win *win = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), NULL,
                                                                                 result, &error);

  /* (the portal is started by the call; without a backend for the Email interface it has no such method) */
  if (!reply && (g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD)
                 || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE)
                 || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)))
    toast (win, _("Sharing is not available"));
  else if (!reply)
    {
      g_warning ("The Email portal did not take the report: %s", error->message);
      toast (win, _("Could not share"));
    }
  g_object_unref (win->window);
}

/* the report as a file in the cache, handed to the share sheet (the Email portal) */
static void
share_report (gpointer data)
{
  Win *win = data;
  g_autoptr(GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_autoptr(GUnixFDList) fds = g_unix_fd_list_new ();
  g_autoptr(GError) error = NULL;
  g_autofree char *text = report_text (win), *name = report_name ();
  g_autofree char *dir = g_build_filename (g_get_user_cache_dir (), "vibeos-info", NULL);
  g_autofree char *path = g_build_filename (dir, name, NULL);
  GVariantBuilder handles, options;
  int fd, handle;

  if (!bus)
    {
      toast (win, _("Sharing is not available"));
      return;
    }
  if (g_mkdir_with_parents (dir, 0700) != 0 || !g_file_set_contents (path, text, -1, &error)
      || (fd = open (path, O_RDONLY | O_CLOEXEC)) < 0)
    {
      g_warning ("Could not write the report to share: %s", error ? error->message : g_strerror (errno));
      toast (win, _("Could not share"));
      return;
    }
  handle = g_unix_fd_list_append (fds, fd, &error);
  close (fd);
  if (handle < 0)
    {
      g_warning ("Could not pass the report to the portal: %s", error->message);
      toast (win, _("Could not share"));
      return;
    }
  g_variant_builder_init (&handles, G_VARIANT_TYPE ("ah"));
  g_variant_builder_add (&handles, "h", handle);
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&options, "{sv}", "subject", g_variant_new_string (_("Info report")));
  g_variant_builder_add (&options, "{sv}", "attachment_fds", g_variant_builder_end (&handles));
  g_object_ref (win->window);
  g_dbus_connection_call_with_unix_fd_list (bus, PORTAL_NAME, PORTAL_PATH, EMAIL_IFACE, "ComposeEmail",
                                            g_variant_new ("(sa{sv})", "", &options), G_VARIANT_TYPE ("(o)"),
                                            G_DBUS_CALL_FLAGS_NONE, -1, fds, NULL, on_composed, win);
}

/* the GPU's names from OpenGL: asked for once, when they are first to be shown, as making a GL context can take a
 * moment (on a computer without a GPU of its own, seconds) */
static void
read_gl (Win *win)
{
  if (!win->prefs.gpu || win->gl_read)
    return;
  info_env_read_gl (&win->env, gtk_widget_get_display (win->window));
  win->gl_read = TRUE;
  win->pages[INFO_TAB_SOC].filled = win->pages[INFO_TAB_SYSTEM].filled = FALSE;
}

static gboolean
on_gl_idle (gpointer data)
{
  Win *win = g_object_get_data (G_OBJECT (data), "info-win");

  if (win && !win->gl_read && win->prefs.gpu)
    {
      read_gl (win);
      if (win->current == INFO_TAB_SOC || win->current == INFO_TAB_SYSTEM)
        refresh (win);
    }
  return G_SOURCE_REMOVE;
}

/* ---- Settings ------------------------------------------------------------------------------------------------- */

static void
prefs_changed (Win *win)
{
  g_autofree char *path = info_prefs_path ();
  g_autoptr(GError) error = NULL;

  if (!info_prefs_save (&win->prefs, path, &error))
    g_warning ("Could not keep the settings: %s", error->message);
  read_gl (win);
  for (int i = 0; i < INFO_N_TABS; i++)
    win->pages[i].filled = FALSE;
  refresh (win);
}

static void
on_unit_clicked (GtkWidget *row, Win *win)
{
  gboolean fahrenheit = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "info-fahrenheit"));

  vibeos_settings_mark_only (row);
  if (fahrenheit == win->prefs.fahrenheit)
    return;
  win->prefs.fahrenheit = fahrenheit;
  prefs_changed (win);
}

static void
on_switch (GObject *sw, GParamSpec *pspec, Win *win)
{
  gboolean *field = g_object_get_data (sw, "info-field");
  gboolean on = vibeos_switch_get_active (VIBEOS_SWITCH (sw));

  if (*field == on)
    return;
  *field = on;
  prefs_changed (win);
}

static void
switch_row (Win *win, GtkWidget *group, const char *title, const char *summary, gboolean *field)
{
  GtkWidget *row = vibeos_settings_row_switch (group, NULL, title, summary, NULL, NULL);
  GtkWidget *sw = vibeos_settings_row_get_switch (row);

  vibeos_switch_set_active (VIBEOS_SWITCH (sw), *field);
  g_object_set_data (G_OBJECT (sw), "info-field", field);
  g_signal_connect (sw, "notify::active", G_CALLBACK (on_switch), win);
}

static void
on_settings_back (VibeosTopBar *bar, Win *win)
{
  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->stack));
}

static GtkWidget *
settings_page (Win *win)
{
  GtkWidget *content, *page = vibeos_settings_page_new (_("Settings"), &content), *group;
  const char *units[] = { N_("Celsius"), N_("Fahrenheit") };

  /* TRANSLATORS: the unit the temperatures are shown in */
  group = vibeos_settings_group (content, _("Temperature unit"));
  for (int i = 0; i < 2; i++)
    {
      GtkWidget *row = vibeos_list_row_new (_(units[i]), NULL);

      vibeos_settings_row_set_mark (row, vibeos_settings_mark_new ((i == 1) == win->prefs.fahrenheit));
      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
      g_object_set_data (G_OBJECT (row), "info-fahrenheit", GINT_TO_POINTER (i == 1));
      g_signal_connect (row, "clicked", G_CALLBACK (on_unit_clicked), win);
      vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
    }
  /* TRANSLATORS: what the tabs show; each can be turned off */
  group = vibeos_settings_group (content, _("Show"));
  switch_row (win, group, _("GPU"), _("The graphics processor on the SoC tab: its name, clock and load"),
              &win->prefs.gpu);
  switch_row (win, group, _("CPU load"), _("How busy each core is, beside its clock"), &win->prefs.cpu_load);
  switch_row (win, group, _("Sensors"), _("Read the sensors on the Sensors tab"), &win->prefs.sensors);
  vibeos_settings_footnote (content, _("Info reads what it shows from the system itself; nothing leaves the device "
                                       "unless you share a report."));
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (on_settings_back), win);
  return page;
}

static void
open_settings (gpointer data)
{
  Win *win = data;

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1)
    return;
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (win->stack), settings_page (win));
}

/* ---- the menu and the About tab ------------------------------------------------------------------------------- */

static void
close_window (gpointer data)
{
  Win *win = data;

  gtk_window_close (GTK_WINDOW (win->window));
}

static void
on_more (GtkWidget *button, Win *win)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Save report"), save_report, win);
  vibeos_menu_append (menu, _("Share report"), share_report, win);
  vibeos_menu_append (menu, _("Settings"), open_settings, win);
  vibeos_menu_append_about (menu, &about);
  /* TRANSLATORS: the menu's last row, after About: quits the app */
  vibeos_menu_append (menu, _("Close"), close_window, win);
  vibeos_menu_present (menu, button);
}

static void
on_share (GtkWidget *button, Win *win)
{
  share_report (win);
}

static void
on_about_row (GtkWidget *row, Win *win)
{
  const char *what = g_object_get_data (G_OBJECT (row), "info-action");

  if (!g_strcmp0 (what, "settings"))
    open_settings (win);
  else if (!g_strcmp0 (what, "save"))
    save_report (win);
  else if (!g_strcmp0 (what, "share"))
    share_report (win);
  else
    vibeos_about_present (row, &about);
}

static GtkWidget *
about_row (Win *win, GtkWidget *list, const char *icon, const char *title, const char *action)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);

  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), icon);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_object_set_data (G_OBJECT (row), "info-action", (gpointer) action);
  g_signal_connect (row, "clicked", G_CALLBACK (on_about_row), win);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  return row;
}

static GtkWidget *
about_page (Win *win)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *icon = gtk_image_new_from_icon_name ("vibeos.Info");
  GtkWidget *name = gtk_label_new (_("Info")), *sub = gtk_label_new (_("for VibeOS"));
  g_autofree char *version_text = g_strdup_printf (_("Version %s"), INFO_VERSION);
  GtkWidget *version = gtk_label_new (version_text);
  GtkWidget *text = gtk_label_new (_("Info shows what your device is made of and how it is doing: its processor and "
                                     "graphics, memory and storage, system, battery, temperatures and sensors."));
  GtkWidget *list = vibeos_card_list_new ();

  gtk_widget_add_css_class (box, "info-about");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 96);
  gtk_widget_add_css_class (icon, "info-about-icon");
  gtk_accessible_update_property (GTK_ACCESSIBLE (icon), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Info"), -1);
  gtk_widget_add_css_class (name, "info-about-name");
  gtk_widget_add_css_class (sub, "info-about-sub");
  gtk_widget_add_css_class (version, "info-about-version");
  gtk_widget_add_css_class (text, "info-about-text");
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_justify (GTK_LABEL (text), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (text), 40);
  gtk_box_append (GTK_BOX (box), icon);
  gtk_box_append (GTK_BOX (box), name);
  gtk_box_append (GTK_BOX (box), sub);
  gtk_box_append (GTK_BOX (box), version);
  gtk_box_append (GTK_BOX (box), text);
  about_row (win, list, "info-gear-symbolic", _("Settings"), "settings");
  about_row (win, list, "info-floppy-disk-symbolic", _("Save report"), "save");
  about_row (win, list, "info-share-nodes-symbolic", _("Share report"), "share");
  /* TRANSLATORS: opens the About sheet: the licence, the credits, the website */
  about_row (win, list, "info-circle-info-symbolic", _("About Info"), "about");
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 24, 24);
  gtk_box_append (GTK_BOX (box), list);
  return page_scroller (box);
}

/* ---- the current tab, the refresh ----------------------------------------------------------------------------- */

static void
toast (Win *win, const char *text)
{
  vibeos_snackbar_show (VIBEOS_SNACKBAR (win->snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
}

static gboolean
on_tick (gpointer data)
{
  Win *win = data;

  refresh (win);
  return G_SOURCE_CONTINUE;
}

static gboolean
visible (Win *win)
{
  return gtk_widget_get_mapped (win->window) && !gtk_window_is_suspended (GTK_WINDOW (win->window));
}

/* the timer, the sensors' claim: only for the tab that shows, in a window that shows */
static void
update_activity (Win *win)
{
  gboolean shown = visible (win);
  guint interval = shown && win->current != INFO_TAB_ABOUT ? info_tab_interval (win->current) : 0;

  info_bus_set_claimed (win->bus, shown && win->current == INFO_TAB_SENSORS && win->prefs.sensors);
  if (interval == win->interval)
    return;
  g_clear_handle_id (&win->timer, g_source_remove);
  win->interval = interval;
  if (interval)
    win->timer = g_timeout_add (interval, on_tick, win);
}

static void
refresh (Win *win)
{
  Page *page = &win->pages[win->current];

  if (win->current == INFO_TAB_ABOUT)
    return;
  info_state_refresh (win->state, win->current);
  info_bus_read (win->bus, &win->env);
  /* (the screen turns, or the window moves to another) */
  if (win->current == INFO_TAB_DEVICE)
    info_env_read_monitor (&win->env, win->window);
  page_fill (page);
}

static void
on_bus_changed (gpointer data)
{
  Win *win = data;

  /* a sensor's new value, at once; the battery's waits for the next tick */
  if (win->current == INFO_TAB_SENSORS && visible (win))
    refresh (win);
}

static void
set_current (Win *win, int index)
{
  if (index == win->current && win->pages[index].filled)
    return;
  win->current = index;
  vibeos_nav_rail_set_selected (VIBEOS_NAV_RAIL (win->rail), index);
  refresh (win);
  update_activity (win);
}

static void
on_position (GObject *pager, GParamSpec *pspec, Win *win)
{
  double position = info_pager_get_position (INFO_PAGER (win->pager));
  int lo = (int) floor (position), hi = (int) ceil (position);

  info_tab_strip_set_position (INFO_TAB_STRIP (win->strip), position);
  /* a page coming into view shows its rows already */
  for (int i = MAX (lo, 0); i <= MIN (hi, INFO_N_TABS - 1); i++)
    if (!win->pages[i].filled && i != INFO_TAB_ABOUT)
      {
        if (i == INFO_TAB_DEVICE)
          info_env_read_monitor (&win->env, win->window);
        page_fill (&win->pages[i]);
      }
  set_current (win, (int) lround (position));
}

static void
on_tab_selected (GtkWidget *widget, int index, Win *win)
{
  info_pager_set_page (INFO_PAGER (win->pager), index, TRUE);
}

static void
on_shown (Win *win)
{
  if (!win->gl_read && gtk_widget_get_mapped (win->window))
    g_idle_add_full (G_PRIORITY_LOW, on_gl_idle, g_object_ref (win->window), g_object_unref);
  update_activity (win);
  if (visible (win))
    refresh (win);
}

/* ---- layout, back --------------------------------------------------------------------------------------------- */

static void
update_layout (Win *win)
{
  gboolean rail = vibeos_layout_get_width (win->layout) >= RAIL_MIN_W
                  && vibeos_layout_get_height (win->layout) >= RAIL_MIN_H;

  gtk_widget_set_visible (win->rail, rail);
  gtk_widget_set_visible (win->strip, !rail);
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  Win *win = data;

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->stack)) > 1)
    vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->stack));
  else if (win->current != INFO_TAB_SOC)
    info_pager_set_page (INFO_PAGER (win->pager), INFO_TAB_SOC, TRUE);
  else
    gtk_window_close (GTK_WINDOW (win->window));
  return TRUE;
}

static void
add_back_keys (Win *win)
{
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkShortcutAction *action = gtk_callback_action_new (on_back_key, win, NULL);

  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), action));
  gtk_widget_add_controller (win->window, shortcuts);
}

/* INFO_START (info-window.h) */
static gboolean
start_state (gpointer data)
{
  Win *win = g_object_get_data (G_OBJECT (data), "info-win");
  const char *start = g_getenv ("INFO_START");

  if (!win || !start || !*start)
    return G_SOURCE_REMOVE;
  if (!strcmp (start, "settings"))
    open_settings (win);
  else if (!strcmp (start, "menu"))
    on_more (win->more, win);
  else if (g_ascii_isdigit (*start))
    info_pager_set_page (INFO_PAGER (win->pager), atoi (start), FALSE);
  return G_SOURCE_REMOVE;
}

/* ---- the window ----------------------------------------------------------------------------------------------- */

static void
win_free (gpointer data)
{
  Win *win = data;

  g_clear_handle_id (&win->timer, g_source_remove);
  g_clear_pointer (&win->bus, info_bus_free);
  if (win->layout)
    {
      g_signal_handlers_disconnect_by_data (win->layout, win);
      g_object_unref (win->layout);
    }
  for (int i = 0; i < INFO_N_TABS; i++)
    page_clear (&win->pages[i]);
  info_state_free (win->state);
  info_env_clear (&win->env);
  g_free (win);
}

static GtkWidget *
bar_action (Win *win, const char *icon, const char *label, GCallback callback)
{
  GtkWidget *button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (win->bar), icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_signal_connect (button, "clicked", callback, win);
  return button;
}

GtkWidget *
info_window_new (GtkApplication *app)
{
  Win *win = g_new0 (Win, 1);
  GtkWidget *window = vibeos_window_new (app);
  GtkWidget *root = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *content = gtk_overlay_new ();
  g_autofree char *prefs = info_prefs_path ();

  win->window = window;
  g_object_set_data_full (G_OBJECT (window), "info-win", win, win_free);
  gtk_window_set_title (GTK_WINDOW (window), _("Info"));
  gtk_widget_add_css_class (window, "info-window");
  win->layout = g_object_ref (vibeos_layout_get_for_window (GTK_WINDOW (window)));
  info_prefs_load (&win->prefs, prefs);
  win->state = info_state_new ();
  info_env_read_versions (&win->env);
  win->bus = info_bus_new (G_CALLBACK (on_bus_changed), win);
  win->current = -1;

  win->bar = vibeos_top_bar_new (_("Info"));
  /* the report shared at once (where the original has its online validation), and the menu */
  win->share = bar_action (win, "info-share-nodes-symbolic", _("Share report"), G_CALLBACK (on_share));
  win->more = bar_action (win, "info-ellipsis-vertical-symbolic", _("More options"), G_CALLBACK (on_more));
  gtk_box_append (GTK_BOX (root), win->bar);

  /* the tabs: a strip under the bar, or a rail at the side */
  win->strip = info_tab_strip_new ();
  win->rail = vibeos_nav_rail_new ();
  win->pager = info_pager_new ();
  for (InfoTab tab = 0; tab < INFO_N_TABS; tab++)
    {
      info_tab_strip_append (INFO_TAB_STRIP (win->strip), info_tab_icon (tab), info_tab_title (tab));
      vibeos_nav_rail_append (VIBEOS_NAV_RAIL (win->rail), info_tab_icon (tab), info_tab_title (tab));
      page_init (win, &win->pages[tab], tab);
      info_pager_append (INFO_PAGER (win->pager), tab == INFO_TAB_ABOUT ? about_page (win) : win->pages[tab].scroll);
    }
  g_signal_connect (win->strip, "selected", G_CALLBACK (on_tab_selected), win);
  g_signal_connect (win->rail, "selected", G_CALLBACK (on_tab_selected), win);
  g_signal_connect (win->pager, "notify::position", G_CALLBACK (on_position), win);
  gtk_widget_set_vexpand (win->pager, TRUE);
  gtk_widget_set_hexpand (win->pager, TRUE);
  gtk_box_append (GTK_BOX (column), win->strip);
  gtk_box_append (GTK_BOX (column), win->pager);
  gtk_widget_set_hexpand (column, TRUE);
  gtk_box_append (GTK_BOX (row), win->rail);
  gtk_box_append (GTK_BOX (row), column);
  gtk_widget_set_vexpand (row, TRUE);
  gtk_box_append (GTK_BOX (root), row);
  gtk_widget_add_css_class (root, "info-main");

  /* Settings over it all */
  win->stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_backdrop (VIBEOS_PAGE_STACK (win->stack), VIBEOS_SURFACE_CONTAINER);
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (win->stack), root);
  gtk_overlay_set_child (GTK_OVERLAY (content), win->stack);
  win->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (content), win->snackbar);
  vibeos_window_set_content (GTK_WINDOW (window), content);
  add_back_keys (win);

  /* the first tab now, the GPU's names from OpenGL once the window shows */
  g_signal_connect_swapped (win->layout, "changed", G_CALLBACK (update_layout), win);
  g_signal_connect_swapped (window, "notify::suspended", G_CALLBACK (on_shown), win);
  g_signal_connect_swapped (window, "map", G_CALLBACK (on_shown), win);
  g_signal_connect_swapped (window, "unmap", G_CALLBACK (on_shown), win);
  update_layout (win);
  set_current (win, INFO_TAB_SOC);
  g_idle_add_full (G_PRIORITY_LOW, start_state, g_object_ref (window), g_object_unref);
  return window;
}
