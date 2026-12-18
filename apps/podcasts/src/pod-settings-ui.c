/* pod-settings-ui: see pod-settings-ui.h.
 *
 * Left out of the original's settings, because the app has nothing behind them: synchronisation with a sync service
 * (it needs an account somewhere), notifications' own settings, and the choices of the original's look that VibeOS
 * makes for every app (its theme, its language). */
#include "pod-settings-ui.h"
#include "pod-add.h"
#include "pod-parse.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <string.h>
#include <vibeos.h>

static GtkWidget *
settings_page (const char *title, GtkWidget **content)
{
  GtkWidget *page = vibeos_settings_page_new (title, content);

  g_signal_connect_swapped (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (pod_window_pop), page);
  return page;
}

static GtkWidget *
switch_row (GtkWidget *group, const char *title, const char *summary, const char *key)
{
  return vibeos_settings_row_switch (group, NULL, title, summary, pod_settings (), key);
}

/* ---- a choice among a few values, on a picker page of its own ---------------------------------------------------- */

typedef enum {
  KEY_UINT,
  KEY_INT,
  KEY_ENUM,
} KeyType;

typedef struct {
  char      *key, *title;
  KeyType    type;
  GArray    *values;            /* int */
  GPtrArray *labels;            /* char *, NULL-terminated */
} Choice;

static void
choice_free (gpointer data)
{
  Choice *c = data;

  g_free (c->key);
  g_free (c->title);
  g_array_unref (c->values);
  g_ptr_array_unref (c->labels);
}

static void
choice_unref (gpointer data)
{
  g_rc_box_release_full (data, choice_free);
}

static int
choice_get (Choice *c)
{
  switch (c->type)
    {
    case KEY_UINT:
      return (int) g_settings_get_uint (pod_settings (), c->key);
    case KEY_INT:
      return g_settings_get_int (pod_settings (), c->key);
    default:
      return g_settings_get_enum (pod_settings (), c->key);
    }
}

static void
choice_set (Choice *c, int value)
{
  switch (c->type)
    {
    case KEY_UINT:
      g_settings_set_uint (pod_settings (), c->key, (guint) value);
      break;
    case KEY_INT:
      g_settings_set_int (pod_settings (), c->key, value);
      break;
    default:
      g_settings_set_enum (pod_settings (), c->key, value);
      break;
    }
}

static guint
choice_index (Choice *c)
{
  int value = choice_get (c);

  for (guint i = 0; i < c->values->len; i++)
    if (g_array_index (c->values, int, i) == value)
      return i;
  return G_MAXUINT;
}

/* the row's summary: the value chosen (set elsewhere to one not offered: the number itself) */
static void
choice_show (GtkWidget *row)
{
  Choice *c = g_object_get_data (G_OBJECT (row), "pod-choice");
  guint index = choice_index (c);
  g_autofree char *other = NULL;

  if (index == G_MAXUINT)
    other = g_strdup_printf ("%d", choice_get (c));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), other ? other : c->labels->pdata[index]);
}

static void
on_choice_changed (GSettings *settings, const char *key, GtkWidget *row)
{
  choice_show (row);
}

static void
on_choice_picked (GtkWidget *picker, guint index, gpointer data)
{
  Choice *c = data;

  choice_set (c, g_array_index (c->values, int, index));
}

static void
on_choice_clicked (GtkWidget *row, gpointer data)
{
  Choice *c = g_object_get_data (G_OBJECT (row), "pod-choice");
  GtkWidget *picker = vibeos_settings_picker_new (c->title, (const char *const *) c->labels->pdata, choice_index (c),
                                                  on_choice_picked, c);

  /* the choice's for as long as its picker is open, whatever becomes of the row */
  g_object_set_data_full (G_OBJECT (picker), "pod-choice", g_rc_box_acquire (c),
                          choice_unref);
  g_signal_connect_swapped (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (pod_window_pop), picker);
  pod_window_push_from (row, picker, row);
}

/* a row choosing `key`'s value among `values` (`n`), shown as `labels` (taken) */
static GtkWidget *
choice_row (GtkWidget *group, const char *title, const char *key, KeyType type, const int *values, char **labels,
            guint n)
{
  Choice *c = g_rc_box_new0 (Choice);
  GtkWidget *row = vibeos_list_row_new (title, NULL);
  g_autofree char *signal = g_strdup_printf ("changed::%s", key);

  c->key = g_strdup (key);
  c->title = g_strdup (title);
  c->type = type;
  c->values = g_array_new (FALSE, FALSE, sizeof (int));
  g_array_append_vals (c->values, values, n);
  c->labels = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < n; i++)
    g_ptr_array_add (c->labels, labels[i]);
  g_ptr_array_add (c->labels, NULL);
  g_free (labels);
  g_object_set_data_full (G_OBJECT (row), "pod-choice", c, choice_unref);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_choice_clicked), NULL);
  g_signal_connect_object (pod_settings (), signal, G_CALLBACK (on_choice_changed), row, 0);
  choice_show (row);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

/* labels, translated now, from N_() strings */
static char **
labels_of (const char *const *names, guint n)
{
  char **labels = g_new0 (char *, n + 1);

  for (guint i = 0; i < n; i++)
    labels[i] = g_strdup (_(names[i]));
  return labels;
}

static char **
seconds_labels (const int *values, guint n, const char *zero)
{
  char **labels = g_new0 (char *, n + 1);

  for (guint i = 0; i < n; i++)
    labels[i] = values[i] == 0 && zero ? g_strdup (zero)
                                       : g_strdup_printf (ngettext ("%d second", "%d seconds", values[i]), values[i]);
  return labels;
}

/* ---- a set of values, a switch each (the speed dialog's buttons, Home's sections) ------------------------------- */

static void
on_speed_switched (GtkWidget *sw, GParamSpec *pspec, GtkWidget *page)
{
  GPtrArray *rows = g_object_get_data (G_OBJECT (page), "pod-rows");
  g_autoptr (GVariantBuilder) builder = g_variant_builder_new (G_VARIANT_TYPE ("ad"));
  guint n = 0;

  for (guint i = 0; i < rows->len; i++)
    if (vibeos_switch_get_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (rows->pdata[i]))))
      {
        g_variant_builder_add (builder, "d", *(double *) g_object_get_data (G_OBJECT (rows->pdata[i]), "pod-speed"));
        n++;
      }
  /* one speed at least: the dialog needs something to offer */
  if (!n)
    {
      vibeos_switch_set_active (VIBEOS_SWITCH (sw), TRUE);
      pod_window_toast (page, _("Keep one speed at least"));
      return;
    }
  g_settings_set_value (pod_settings (), "speeds", g_variant_builder_end (builder));
}

static GtkWidget *
speeds_page_new (void)
{
  static const double speeds[] = { 0.5, 0.75, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.25, 2.5, 3.0, 3.5 };
  GtkWidget *content, *page = settings_page (_("Speeds"), &content), *group;
  g_autoptr (GVariant) chosen = g_settings_get_value (pod_settings (), "speeds");
  gsize n_chosen;
  const double *have = g_variant_get_fixed_array (chosen, &n_chosen, sizeof (double));
  GPtrArray *rows = g_ptr_array_new ();

  vibeos_settings_note (content, _("The speeds the player's speed dialog offers as buttons."));
  group = vibeos_settings_group (content, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (speeds); i++)
    {
      g_autofree char *number = g_strdup_printf ("%.2f", speeds[i]), *title = NULL;
      gsize end = strlen (number);

      /* "1.25", "1.5", "2": no zeros at the end */
      while (end > 1 && number[end - 1] == '0')
        number[--end] = '\0';
      if (end > 1 && !g_ascii_isdigit (number[end - 1]))
        number[--end] = '\0';
      /* TRANSLATORS: a playback speed: "1.25×" */
      title = g_strdup_printf (_("%s×"), number);
      GtkWidget *row = switch_row (group, title, NULL, NULL), *sw = vibeos_settings_row_get_switch (row);
      gboolean on = FALSE;

      for (gsize j = 0; j < n_chosen; j++)
        on |= ABS (have[j] - speeds[i]) < 0.001;
      vibeos_switch_set_active (VIBEOS_SWITCH (sw), on);
      g_object_set_data (G_OBJECT (row), "pod-speed", (gpointer) &speeds[i]);
      g_signal_connect (sw, "notify::active", G_CALLBACK (on_speed_switched), page);
      g_ptr_array_add (rows, row);
    }
  g_object_set_data_full (G_OBJECT (page), "pod-rows", rows, (GDestroyNotify) g_ptr_array_unref);
  return page;
}

static const struct {
  const char *id, *title, *summary;
} home_sections[] = {
  { "continue", N_("Continue listening"), N_("Episodes started and not finished") },
  { "inbox", N_("New episodes"), N_("What the Inbox holds") },
  { "surprise", N_("Surprise"), N_("Episodes picked at random") },
  { "classics", N_("Classics"), N_("The podcasts played most") },
  { "downloads", N_("Downloads"), N_("Episodes downloaded") },
};

static void
on_section_switched (GtkWidget *sw, GParamSpec *pspec, GtkWidget *page)
{
  GPtrArray *rows = g_object_get_data (G_OBJECT (page), "pod-rows");
  g_auto (GStrv) old = g_settings_get_strv (pod_settings (), "home-sections");
  g_autoptr (GStrvBuilder) builder = g_strv_builder_new ();
  g_auto (GStrv) sections = NULL;

  /* the order kept: those on already where they were, one switched on at the end */
  for (guint i = 0; old[i]; i++)
    for (guint j = 0; j < rows->len; j++)
      if (!g_strcmp0 (old[i], home_sections[j].id)
          && vibeos_switch_get_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (rows->pdata[j]))))
        g_strv_builder_add (builder, old[i]);
  for (guint j = 0; j < rows->len; j++)
    if (vibeos_switch_get_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (rows->pdata[j])))
        && !g_strv_contains ((const char *const *) old, home_sections[j].id))
      g_strv_builder_add (builder, home_sections[j].id);
  sections = g_strv_builder_end (builder);
  g_settings_set_strv (pod_settings (), "home-sections", (const char *const *) sections);
}

static GtkWidget *
sections_page_new (void)
{
  GtkWidget *content, *page = settings_page (_("Home's sections"), &content), *group;
  g_auto (GStrv) on = g_settings_get_strv (pod_settings (), "home-sections");
  GPtrArray *rows = g_ptr_array_new ();

  vibeos_settings_note (content, _("What the Home tab shows, from the top."));
  group = vibeos_settings_group (content, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (home_sections); i++)
    {
      GtkWidget *row = switch_row (group, _(home_sections[i].title), _(home_sections[i].summary), NULL);
      GtkWidget *sw = vibeos_settings_row_get_switch (row);

      vibeos_switch_set_active (VIBEOS_SWITCH (sw), g_strv_contains ((const char *const *) on, home_sections[i].id));
      g_signal_connect (sw, "notify::active", G_CALLBACK (on_section_switched), page);
      g_ptr_array_add (rows, row);
    }
  g_object_set_data_full (G_OBJECT (page), "pod-rows", rows, (GDestroyNotify) g_ptr_array_unref);
  return page;
}

/* a row opening a page */
static GtkWidget *
page_row (GtkWidget *group, const char *icon, const char *title, const char *summary, GtkWidget *(*page_new) (void))
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  if (icon)
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), icon);
  g_object_set_data (G_OBJECT (row), "pod-page-new", (gpointer) page_new);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

static void
on_page_row (GtkWidget *row, gpointer data)
{
  GtkWidget *(*page_new) (void) = g_object_get_data (G_OBJECT (row), "pod-page-new");

  pod_window_push_from (row, page_new (), row);
}

static gboolean
grid_only (GValue *value, GVariant *variant, gpointer data)
{
  g_value_set_boolean (value, !g_strcmp0 (g_variant_get_string (variant, NULL), "grid"));
  return TRUE;
}

/* ---- User interface ---------------------------------------------------------------------------------------------- */

static GtkWidget *
interface_page_new (void)
{
  static const char *const views[] = { N_("Grid"), N_("List") };
  static const int view_values[] = { 0, 1 };
  static const int columns[] = { 2, 3, 4, 5 };
  static const char *const sorts[] = { N_("By title"), N_("By newest episode"), N_("By unplayed episodes"),
                                       N_("By time played") };
  static const int sort_values[] = { 0, 1, 2, 3 };
  static const char *const counters[] = { N_("New episodes (Inbox)"), N_("Unplayed episodes"),
                                          N_("Downloaded episodes"), N_("None") };
  static const int counter_values[] = { 0, 1, 2, 3 };
  GtkWidget *content, *page = settings_page (_("User interface"), &content), *group, *row;
  char **column_labels = g_new0 (char *, G_N_ELEMENTS (columns) + 1);

  group = vibeos_settings_group (content, _("Subscriptions"));
  choice_row (group, _("Show as"), "subscriptions-view", KEY_ENUM, view_values, labels_of (views, 2), 2);
  for (guint i = 0; i < G_N_ELEMENTS (columns); i++)
    column_labels[i] = g_strdup_printf (ngettext ("%d column", "%d columns", columns[i]), columns[i]);
  row = choice_row (group, _("Columns on a phone"), "subscriptions-columns", KEY_UINT, columns, column_labels,
                    G_N_ELEMENTS (columns));
  g_settings_bind_with_mapping (pod_settings (), "subscriptions-view", row, "sensitive", G_SETTINGS_BIND_GET, grid_only,
                                NULL, NULL, NULL);
  row = switch_row (group, _("Titles under the covers"), NULL, "subscriptions-titles");
  g_settings_bind_with_mapping (pod_settings (), "subscriptions-view", row, "sensitive", G_SETTINGS_BIND_GET, grid_only,
                                NULL, NULL, NULL);
  choice_row (group, _("Order"), "subscriptions-sort", KEY_ENUM, sort_values, labels_of (sorts, 4), 4);
  choice_row (group, _("Number on each cover"), "subscriptions-counter", KEY_ENUM, counter_values,
              labels_of (counters, 4), 4);

  group = vibeos_settings_group (content, _("Home"));
  row = page_row (group, NULL, _("Sections"), _("Which sections Home shows"), sections_page_new);
  g_signal_connect (row, "clicked", G_CALLBACK (on_page_row), NULL);
  return page;
}

/* ---- Playback ------------------------------------------------------------------------------------------------- */

static GtkWidget *
playback_page_new (void)
{
  static const int skips[] = { 5, 10, 15, 20, 30, 45, 60 };
  static const char *const forwards[] = { N_("Skip forward"), N_("Next episode") };
  static const char *const previous[] = { N_("Skip back"), N_("Back to the episode's start") };
  static const int two[] = { 0, 1 };
  static const int smart[] = { 0, 15, 30, 45, 60, 90, 120, 300 };
  static const char *const positions[] = { N_("At the end"), N_("At the front"), N_("After the episode playing") };
  static const int three[] = { 0, 1, 2 };
  GtkWidget *content, *page = settings_page (_("Playback"), &content), *group, *row;

  group = vibeos_settings_group (content, _("Skipping"));
  choice_row (group, _("Skip forward by"), "skip-forward", KEY_UINT, skips,
              seconds_labels (skips, G_N_ELEMENTS (skips), NULL), G_N_ELEMENTS (skips));
  choice_row (group, _("Skip back by"), "skip-back", KEY_UINT, skips, seconds_labels (skips, G_N_ELEMENTS (skips), NULL),
              G_N_ELEMENTS (skips));
  choice_row (group, _("Headset's next button"), "hardware-forward", KEY_ENUM, two, labels_of (forwards, 2), 2);
  choice_row (group, _("Headset's previous button"), "hardware-previous", KEY_ENUM, two, labels_of (previous, 2), 2);

  group = vibeos_settings_group (content, _("Playing"));
  row = page_row (group, NULL, _("Speeds"), _("The buttons of the speed dialog"), speeds_page_new);
  g_signal_connect (row, "clicked", G_CALLBACK (on_page_row), NULL);
  switch_row (group, _("Continuous playback"), _("When an episode ends, the next in the queue plays"), "continuous");
  choice_row (group, _("Smart mark as played"), "smart-mark-played", KEY_UINT, smart,
              seconds_labels (smart, G_N_ELEMENTS (smart), _("Off")), G_N_ELEMENTS (smart));
  vibeos_settings_note (content, _("Smart mark as played: an episode stopped this close to its end counts as "
                                   "played."));
  switch_row (group, _("Prefer streaming"), _("An episode's button plays it at once instead of downloading it"),
              "prefer-streaming");
  switch_row (group, _("Fade out at the sleep timer's end"), NULL, "sleep-timer-fade");

  group = vibeos_settings_group (content, _("Queue"));
  choice_row (group, _("Add episodes to the queue"), "enqueue-position", KEY_ENUM, three, labels_of (positions, 3), 3);
  switch_row (group, _("Queue downloaded episodes"), _("An episode downloaded joins the queue"),
              "enqueue-downloaded");

  group = vibeos_settings_group (content, _("Interruptions"));
  switch_row (group, _("Pause for calls and alarms"), NULL, "pause-for-interruptions");
  row = switch_row (group, _("Resume afterwards"), _("Playing carries on when the call or the alarm is over"),
                    "resume-after-call");
  g_settings_bind (pod_settings (), "pause-for-interruptions", row, "sensitive", G_SETTINGS_BIND_GET);
  return page;
}

/* ---- Downloads ------------------------------------------------------------------------------------------------ */

/* the folder episodes go to: chosen in the system's file chooser */
static void
on_folder_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GFile) folder = gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_autofree char *path = folder ? g_file_get_path (folder) : NULL;

  if (path)
    g_settings_set_string (pod_settings (), "download-folder", path);
}

static void
on_folder_clicked (GtkWidget *row, gpointer data)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autofree char *dir = pod_download_dir ();
  g_autoptr (GFile) current = g_file_new_for_path (dir);
  GtkRoot *root = gtk_widget_get_root (row);

  gtk_file_dialog_set_title (dialog, _("Folder for episodes"));
  if (g_file_query_exists (current, NULL))
    gtk_file_dialog_set_initial_folder (dialog, current);
  gtk_file_dialog_select_folder (dialog, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, on_folder_chosen,
                                 NULL);
}

static void
on_folder_reset (GtkWidget *row, gpointer data)
{
  g_settings_reset (pod_settings (), "download-folder");
}

/* the folder's row and the space: what the episodes take and what is left on the disk they are on */
static void
show_storage (GtkWidget *page)
{
  GtkWidget *folder = g_object_get_data (G_OBJECT (page), "pod-folder");
  GtkWidget *reset = g_object_get_data (G_OBJECT (page), "pod-reset");
  GtkWidget *space = g_object_get_data (G_OBJECT (page), "pod-space");
  g_autofree char *dir = pod_download_dir (), *chosen = g_settings_get_string (pod_settings (), "download-folder");
  g_autoptr (GArray) stats = pod_store_feed_stats (pod_store_get_default (), 0);
  g_autoptr (GFile) where = g_file_new_for_path (dir);
  g_autoptr (GFileInfo) info = NULL;
  g_autofree char *used = NULL, *text = NULL;
  gint64 bytes = 0;

  for (guint i = 0; i < stats->len; i++)
    bytes += g_array_index (stats, PodFeedStats, i).downloaded_bytes;
  /* the folder may not be there yet: the disk of the nearest folder that is */
  while (where && !g_file_query_exists (where, NULL))
    {
      GFile *parent = g_file_get_parent (where);

      g_object_unref (where);
      where = parent;
    }
  if (where)
    info = g_file_query_filesystem_info (where, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, NULL, NULL);
  used = bytes ? g_format_size (bytes) : g_strdup (_("nothing"));
  if (info && g_file_info_has_attribute (info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE))
    {
      g_autofree char *free_space = g_format_size (g_file_info_get_attribute_uint64 (info,
                                                                                    G_FILE_ATTRIBUTE_FILESYSTEM_FREE));

      /* TRANSLATORS: "21.5 MB used · 12.0 GB free" */
      text = g_strdup_printf (_("%s used · %s free"), used, free_space);
    }
  else
    /* TRANSLATORS: "21.5 MB used" */
    text = g_strdup_printf (_("%s used"), used);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (folder), dir);
  gtk_widget_set_visible (reset, chosen && *chosen);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (space), text);
}

static void
on_folder_changed (GSettings *settings, const char *key, GtkWidget *page)
{
  show_storage (page);
}

static GtkWidget *
downloads_page_new (void)
{
  static const int intervals[] = { 0, 1, 2, 4, 8, 12, 24, 168 };
  static const int limits[] = { 5, 10, 25, 50, 100, 500, 0 };
  static const int cleanups[] = { -1, -2, 0, 12, 24, 72, 168 };
  static const char *const cleanup_names[] = { N_("Never"), N_("When it leaves the queue"), N_("Once played"),
                                               N_("12 hours after it was played"), N_("1 day after it was played"),
                                               N_("3 days after it was played"), N_("7 days after it was played") };
  GtkWidget *content, *page = settings_page (_("Downloads"), &content), *group, *row;
  char **labels = g_new0 (char *, G_N_ELEMENTS (intervals) + 1);

  group = vibeos_settings_group (content, _("Refresh"));
  for (guint i = 0; i < G_N_ELEMENTS (intervals); i++)
    labels[i] = intervals[i] == 0 ? g_strdup (_("Only when I refresh"))
                : intervals[i] == 24 ? g_strdup (_("Every day"))
                : intervals[i] == 168 ? g_strdup (_("Every week"))
                : g_strdup_printf (ngettext ("Every hour", "Every %d hours", intervals[i]), intervals[i]);
  choice_row (group, _("Look for new episodes"), "update-interval", KEY_UINT, intervals, labels,
              G_N_ELEMENTS (intervals));

  group = vibeos_settings_group (content, _("Mobile data"));
  switch_row (group, _("Refresh podcasts"), NULL, "mobile-refresh");
  switch_row (group, _("Download episodes"), _("Off: the app asks first"), "mobile-download");
  switch_row (group, _("Download new episodes by themselves"), NULL, "mobile-auto-download");
  switch_row (group, _("Stream episodes"), _("Off: the app asks first"), "mobile-streaming");
  switch_row (group, _("Load pictures"), NULL, "mobile-images");
  vibeos_settings_note (content, _("On a network that counts the data: mobile data, or a phone's hotspot."));

  group = vibeos_settings_group (content, _("Automatic download"));
  switch_row (group, _("Download new episodes"), _("After each refresh, of the podcasts that allow it"),
              "auto-download");
  labels = g_new0 (char *, G_N_ELEMENTS (limits) + 1);
  for (guint i = 0; i < G_N_ELEMENTS (limits); i++)
    labels[i] = limits[i] ? g_strdup_printf (ngettext ("%d episode", "%d episodes", limits[i]), limits[i])
                          : g_strdup (_("No limit"));
  row = choice_row (group, _("Episodes kept downloaded"), "auto-download-limit", KEY_UINT, limits, labels,
                    G_N_ELEMENTS (limits));
  g_settings_bind (pod_settings (), "auto-download", row, "sensitive", G_SETTINGS_BIND_GET);

  group = vibeos_settings_group (content, _("Automatic delete"));
  choice_row (group, _("Delete played episodes"), "episode-cleanup", KEY_INT, cleanups,
              labels_of (cleanup_names, G_N_ELEMENTS (cleanups)), G_N_ELEMENTS (cleanups));
  switch_row (group, _("Keep favorites"), _("Never deleted by themselves"), "keep-favorites");
  switch_row (group, _("Deleting takes it out of the queue"), NULL, "delete-removes-from-queue");

  group = vibeos_settings_group (content, _("Storage"));
  row = vibeos_list_row_new (_("Folder for episodes"), NULL);
  g_signal_connect (row, "clicked", G_CALLBACK (on_folder_clicked), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  g_object_set_data (G_OBJECT (page), "pod-folder", row);
  row = vibeos_list_row_new (_("Use the app's own folder"), NULL);
  g_signal_connect (row, "clicked", G_CALLBACK (on_folder_reset), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  g_object_set_data (G_OBJECT (page), "pod-reset", row);
  row = vibeos_list_row_new (_("Space"), NULL);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  g_object_set_data (G_OBJECT (page), "pod-space", row);
  g_signal_connect_object (pod_settings (), "changed::download-folder", G_CALLBACK (on_folder_changed), page, 0);
  show_storage (page);
  return page;
}

/* ---- Import and export ------------------------------------------------------------------------------------------ */

static void
on_exported (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) from = data;
  g_autoptr (GError) error = NULL;
  guint n = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (source), "pod-count"));

  if (!g_file_replace_contents_finish (G_FILE (source), result, NULL, &error))
    {
      /* TRANSLATORS: %s is the system's message */
      g_autofree char *text = g_strdup_printf (_("The list could not be saved: %s"), error->message);

      pod_window_toast (from, text);
      return;
    }
  {
    g_autofree char *text = g_strdup_printf (ngettext ("%u podcast saved to the list", "%u podcasts saved to the list",
                                                       n), n);

    pod_window_toast (from, text);
  }
}

static void
on_export_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) from = data;
  g_autoptr (GFile) file = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_autoptr (GPtrArray) feeds = NULL;
  g_autoptr (GPtrArray) entries = NULL;
  g_autoptr (GBytes) bytes = NULL;
  char *opml;

  if (!file)
    return;
  feeds = pod_store_feeds (pod_store_get_default (), 0);
  entries = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_opml_entry_free);
  for (guint i = 0; i < feeds->len; i++)
    {
      PodFeed *feed = feeds->pdata[i];
      PodOpmlEntry *entry = g_new0 (PodOpmlEntry, 1);

      entry->title = g_strdup (pod_feed_get_title (feed));
      entry->url = g_strdup (feed->url);
      entry->html_url = g_strdup (feed->link);
      g_ptr_array_add (entries, entry);
    }
  opml = pod_opml_write (entries, g_get_real_time () / G_USEC_PER_SEC);
  bytes = g_bytes_new_take (opml, strlen (opml));
  g_object_set_data (G_OBJECT (file), "pod-count", GUINT_TO_POINTER (entries->len));
  g_file_replace_contents_bytes_async (file, bytes, NULL, FALSE, G_FILE_CREATE_REPLACE_DESTINATION, NULL, on_exported,
                                       g_steal_pointer (&from));
}

static void
on_export (GtkWidget *row, gpointer data)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  GtkRoot *root = gtk_widget_get_root (row);

  gtk_file_dialog_set_title (dialog, _("Export podcast list"));
  gtk_file_dialog_set_initial_name (dialog, "podcasts.opml");
  gtk_file_dialog_save (dialog, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, on_export_chosen,
                        g_object_ref (row));
}

static void
on_import (GtkWidget *row, gpointer data)
{
  pod_add_import_opml (row);
}

static GtkWidget *
import_page_new (void)
{
  GtkWidget *content, *page = settings_page (_("Import and export"), &content), *group, *row;

  group = vibeos_settings_group (content, _("Podcast list (OPML)"));
  row = vibeos_list_row_new (_("Export podcast list"), _("Save every podcast subscribed to in an OPML file"));
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "pod-export-symbolic");
  g_signal_connect (row, "clicked", G_CALLBACK (on_export), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  row = vibeos_list_row_new (_("Import podcast list"), _("Subscribe to the podcasts of an OPML file"));
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "pod-import-symbolic");
  g_signal_connect (row, "clicked", G_CALLBACK (on_import), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  vibeos_settings_footnote (content, _("OPML is the file podcast apps share their lists of podcasts in: export from "
                                       "one, import into another."));
  return page;
}

/* ---- Settings ---------------------------------------------------------------------------------------------------- */

static const struct {
  const char *name;
  GtkWidget *(*page_new) (void);
} pages[] = {
  { "interface", interface_page_new },
  { "playback", playback_page_new },
  { "downloads", downloads_page_new },
  { "import", import_page_new },
};

/* the steps: "page:NAME" opens one of the pages above */
static gboolean
settings_step (GtkWidget *page, const char *step, const char *arg)
{
  if (strcmp (step, "page"))
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS (pages); i++)
    if (!g_strcmp0 (arg, pages[i].name))
      {
        pod_window_push (page, pages[i].page_new ());
        return TRUE;
      }
  return FALSE;
}

static void
on_about (GtkWidget *row, gpointer data)
{
  pod_window_about (row);
}

GtkWidget *
pod_settings_page_new (void)
{
  GtkWidget *content, *page = settings_page (_("Settings"), &content), *group, *row;

  group = vibeos_settings_group (content, NULL);
  row = page_row (group, "pod-palette-symbolic", _("User interface"), _("Subscriptions' look and order, Home"),
                  interface_page_new);
  g_signal_connect (row, "clicked", G_CALLBACK (on_page_row), NULL);
  row = page_row (group, "pod-play-symbolic", _("Playback"), _("Skip times, headset buttons, speeds, the queue"),
                  playback_page_new);
  g_signal_connect (row, "clicked", G_CALLBACK (on_page_row), NULL);
  row = page_row (group, "pod-download-symbolic", _("Downloads"),
                  _("Refresh, mobile data, automatic download and delete"), downloads_page_new);
  g_signal_connect (row, "clicked", G_CALLBACK (on_page_row), NULL);
  row = page_row (group, "pod-transfer-symbolic", _("Import and export"), _("Podcast lists as OPML files"),
                  import_page_new);
  g_signal_connect (row, "clicked", G_CALLBACK (on_page_row), NULL);
  group = vibeos_settings_group (content, NULL);
  row = vibeos_list_row_new (_("About"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "pod-info-symbolic");
  g_signal_connect (row, "clicked", G_CALLBACK (on_about), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  g_object_set_data (G_OBJECT (page), "pod-step", (gpointer) settings_step);
  return page;
}
