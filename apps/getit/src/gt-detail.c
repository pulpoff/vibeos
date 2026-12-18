/* gt-detail: a torrent's page (gt-pages.h), with Flud's six tabs: Details, Status, Files, Trackers, Peers, Pieces.
 *
 * While it shows, it asks the daemon each second for the torrent's details and for what the open tab lists, and
 * updates its rows in place. The top bar pauses or resumes the torrent; its menu shares or copies the magnet link,
 * opens the folder, checks the data again, announces to the trackers now, moves the data and removes the torrent. */
#include "gt-pages.h"

#include "gt-client.h"
#include "gt-format.h"
#include "gt-tabs.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

enum { TAB_DETAILS, TAB_STATUS, TAB_FILES, TAB_TRACKERS, TAB_PEERS, TAB_PIECES, N_TABS };

/* the priorities, as libtorrent has them */
enum { PRIO_SKIP = 0, PRIO_LOW = 1, PRIO_NORMAL = 4, PRIO_HIGH = 7 };

typedef struct {
  char        *id;
  GtkWidget   *page, *bar, *tabs, *stack, *pause, *columns[N_TABS];
  GSettings   *settings;
  guint        poll_id;
  GVariant    *details;
  gboolean     asking;
  /* Details */
  GtkWidget   *d_name, *d_size, *d_pieces, *d_folder, *d_added, *d_completed, *d_v1, *d_v2, *d_comment, *d_creator,
              *d_created, *d_private, *d_magnet, *d_sequential, *d_first_last, *d_down_limit, *d_up_limit;
  gboolean     updating;
  /* Status */
  GtkWidget   *s_state, *s_progress, *s_downloaded, *s_uploaded, *s_ratio, *s_down, *s_up, *s_eta, *s_seeds,
              *s_peers, *s_availability, *s_active, *s_seeding, *s_wasted, *s_last_complete, *s_connections,
              *s_tracker, *s_error;
  /* Files: the folder shown ("" the top), its rows, the priorities as last read */
  char        *folder, *top;
  GtkWidget   *f_group, *f_up;
  GPtrArray   *f_rows;
  GArray      *prios;
  GVariant    *files;
  char        *f_shape;
  /* Trackers, Peers */
  GtkWidget   *t_group, *t_dht, *t_pex, *t_lsd, *p_group, *p_empty;
  GHashTable  *t_rows, *p_rows;
  /* Pieces */
  GtkWidget   *pieces, *pieces_row;
} Detail;

static Detail *
detail_of (GtkWidget *page)
{
  return g_object_get_data (G_OBJECT (page), "gt-detail");
}

static void
detail_free (Detail *d)
{
  g_clear_handle_id (&d->poll_id, g_source_remove);
  g_clear_pointer (&d->details, g_variant_unref);
  g_clear_pointer (&d->files, g_variant_unref);
  g_clear_pointer (&d->prios, g_array_unref);
  g_clear_pointer (&d->f_rows, g_ptr_array_unref);
  g_clear_pointer (&d->t_rows, g_hash_table_unref);
  g_clear_pointer (&d->p_rows, g_hash_table_unref);
  g_clear_object (&d->settings);
  g_free (d->id);
  g_free (d->folder);
  g_free (d->top);
  g_free (d->f_shape);
  g_free (d);
}

const char *
gt_detail_get_id (GtkWidget *page)
{
  Detail *d = detail_of (page);
  return d ? d->id : NULL;
}

static void refresh (Detail *d);

static void
on_done (GVariant *result, const GError *error, gpointer data)
{
  GtkWidget *page = data;
  Detail *d = detail_of (page);

  if (error)
    {
      g_autofree char *text = gt_client_error_text (error);
      gt_ui_toast (page, text);
    }
  if (d)
    refresh (d);
}

static void
call (Detail *d, const char *method, GVariant *params)
{
  gt_client_call_for (G_OBJECT (d->page), method, params, on_done);
}

static GtkWidget *
add_row (GtkWidget *group, const char *title)
{
  GtkWidget *row = gt_ui_value_row (title, "");

  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

static GtkWidget *
tab_column (Detail *d, int tab)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  d->columns[tab] = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (d->columns[tab], "gt-column");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), vibeos_clamp_new (d->columns[tab], 720));
  gtk_stack_add_child (GTK_STACK (d->stack), scroll);
  return d->columns[tab];
}

/* ---- Details and Status --------------------------------------------------------------------------------------- */

static const char *
lookup_s (GVariant *v, const char *key)
{
  const char *s = "";
  g_variant_lookup (v, key, "&s", &s);
  return s;
}

static gint64
lookup_x (GVariant *v, const char *key)
{
  gint64 x = 0;
  g_variant_lookup (v, key, "x", &x);
  return x;
}

static guint64
lookup_t (GVariant *v, const char *key)
{
  guint64 t = 0;
  g_variant_lookup (v, key, "t", &t);
  return t;
}

static int
lookup_i (GVariant *v, const char *key)
{
  int i = 0;
  g_variant_lookup (v, key, "i", &i);
  return i;
}

static void
set_row (GtkWidget *row, char *text)
{
  gt_ui_value_row_set (row, text);
  g_free (text);
}

static void
show_details (Detail *d)
{
  GVariant *v = d->details;
  const char *state = lookup_s (v, "state"), *name = lookup_s (v, "name");
  double progress = 0, ratio = 0, availability = 0;
  guint32 down = 0, up = 0;
  gboolean b;

  g_variant_lookup (v, "progress", "d", &progress);
  g_variant_lookup (v, "ratio", "d", &ratio);
  g_variant_lookup (v, "availability", "d", &availability);
  g_variant_lookup (v, "down", "u", &down);
  g_variant_lookup (v, "up", "u", &up);
  vibeos_top_bar_set_title (VIBEOS_TOP_BAR (d->bar), name);

  gboolean running = !g_str_equal (state, "paused") && !g_str_equal (state, "finished")
                     && !g_str_equal (state, "error");
  GtkWidget *glyph = vibeos_pressable_get_child (VIBEOS_PRESSABLE (d->pause));
  if (GTK_IS_IMAGE (glyph))
    gtk_image_set_from_icon_name (GTK_IMAGE (glyph), running ? "gt-pause-symbolic" : "gt-play-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->pause), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  running ? _("Pause") : _("Resume"), -1);
  gtk_widget_set_tooltip_text (d->pause, running ? _("Pause") : _("Resume"));

  /* Details */
  gt_ui_value_row_set (d->d_name, name);
  g_autofree char *total = gt_format_size (lookup_t (v, "total"));
  g_autofree char *wanted = gt_format_size (lookup_t (v, "size"));
  int nfiles = lookup_i (v, "files");
  if (lookup_t (v, "total") != lookup_t (v, "size") && lookup_t (v, "size") > 0)
    /* TRANSLATORS: "27.0 MB (12.0 MB chosen) · 5 files" */
    set_row (d->d_size, g_strdup_printf (ngettext ("%s (%s chosen) · %d file", "%s (%s chosen) · %d files", nfiles),
                                         total, wanted, nfiles));
  else
    set_row (d->d_size, g_strdup_printf (ngettext ("%s · %d file", "%s · %d files", nfiles), total, nfiles));
  g_autofree char *piece = gt_format_size (lookup_i (v, "piece-length"));
  /* TRANSLATORS: "1,234 × 256 kB (have 1,000)" */
  set_row (d->d_pieces, lookup_i (v, "pieces") ? g_strdup_printf (_("%d × %s (have %d)"), lookup_i (v, "pieces"),
                                                                  piece, lookup_i (v, "have-pieces"))
                                               : NULL);
  gt_ui_value_row_set (d->d_folder, lookup_s (v, "save-path"));
  set_row (d->d_added, gt_format_date (lookup_x (v, "added")));
  set_row (d->d_completed, gt_format_date (lookup_x (v, "completed")));
  gt_ui_value_row_set (d->d_v1, lookup_s (v, "v1"));
  gtk_widget_set_visible (d->d_v1, *lookup_s (v, "v1"));
  gt_ui_value_row_set (d->d_v2, lookup_s (v, "v2"));
  gtk_widget_set_visible (d->d_v2, *lookup_s (v, "v2"));
  gt_ui_value_row_set (d->d_comment, lookup_s (v, "comment"));
  gt_ui_value_row_set (d->d_creator, lookup_s (v, "creator"));
  set_row (d->d_created, gt_format_date (lookup_x (v, "created")));
  b = FALSE;
  g_variant_lookup (v, "private", "b", &b);
  gt_ui_value_row_set (d->d_private, b ? _("Yes: no DHT, peer exchange or local discovery") : _("No"));
  gt_ui_value_row_set (d->d_magnet, lookup_s (v, "magnet"));
  d->updating = TRUE;
  b = FALSE;
  g_variant_lookup (v, "sequential", "b", &b);
  vibeos_switch_set_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (d->d_sequential)), b);
  b = FALSE;
  g_variant_lookup (v, "first-last", "b", &b);
  vibeos_switch_set_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (d->d_first_last)), b);
  d->updating = FALSE;
  int dl = lookup_i (v, "down-limit"), ul = lookup_i (v, "up-limit");
  set_row (d->d_down_limit, gt_format_limit (dl > 0 ? dl / 1024 : 0));
  set_row (d->d_up_limit, gt_format_limit (ul > 0 ? ul / 1024 : 0));

  /* Status */
  gt_ui_value_row_set (d->s_state, gt_ui_state_text (state));
  g_autofree char *percent = gt_format_percent (progress);
  g_autofree char *amount = gt_format_progress (lookup_t (v, "done"), lookup_t (v, "size"));
  set_row (d->s_progress, g_strdup_printf ("%s · %s", percent, amount));
  set_row (d->s_downloaded, gt_format_size (lookup_t (v, "downloaded")));
  set_row (d->s_uploaded, gt_format_size (lookup_t (v, "uploaded")));
  set_row (d->s_ratio, gt_format_ratio (ratio));
  set_row (d->s_down, gt_format_speed (down));
  set_row (d->s_up, gt_format_speed (up));
  set_row (d->s_eta, g_str_equal (state, "downloading") ? gt_format_eta (lookup_x (v, "eta")) : NULL);
  /* TRANSLATORS: connected, and how many the trackers know of: "3 (10)" */
  set_row (d->s_seeds, g_strdup_printf (_("%d (%d)"), lookup_i (v, "seeds"),
                                        MAX (lookup_i (v, "seeds"), lookup_i (v, "seeds-total"))));
  set_row (d->s_peers, g_strdup_printf (_("%d (%d)"), lookup_i (v, "peers"),
                                        MAX (lookup_i (v, "peers"), lookup_i (v, "peers-total"))));
  set_row (d->s_availability, availability >= 0 ? g_strdup_printf ("%.2f", availability) : NULL);
  set_row (d->s_active, gt_format_duration (lookup_x (v, "active")));
  set_row (d->s_seeding, gt_format_duration (lookup_x (v, "seeding")));
  set_row (d->s_wasted, gt_format_size (lookup_t (v, "wasted")));
  set_row (d->s_last_complete, lookup_x (v, "last-complete") > 0 ? gt_format_date (lookup_x (v, "last-complete"))
                                                                  : g_strdup (_("Never seen")));
  set_row (d->s_connections, g_strdup_printf ("%d", lookup_i (v, "connections")));
  gt_ui_value_row_set (d->s_tracker, lookup_s (v, "current-tracker"));
  gt_ui_value_row_set (d->s_error, lookup_s (v, "error"));
  gtk_widget_set_visible (d->s_error, *lookup_s (v, "error"));
}

static void
on_details (GVariant *details, const GError *error, gpointer data)
{
  GtkWidget *page = data;
  Detail *d = detail_of (page);

  if (!d)
    return;
  d->asking = FALSE;
  if (!details)
    return;
  g_clear_pointer (&d->details, g_variant_unref);
  d->details = g_variant_ref (details);
  show_details (d);
}

static void
on_sequential (GObject *sw, GParamSpec *pspec, Detail *d)
{
  if (!d->updating)
    call (d, "SetSequential", g_variant_new ("(sb)", d->id, vibeos_switch_get_active (VIBEOS_SWITCH (sw))));
}

static void
on_first_last (GObject *sw, GParamSpec *pspec, Detail *d)
{
  if (!d->updating)
    call (d, "SetFirstLast", g_variant_new ("(sb)", d->id, vibeos_switch_get_active (VIBEOS_SWITCH (sw))));
}

static void
set_limit (Detail *d, const char *text, gboolean up)
{
  int kib = atoi (text);
  int down_limit = d->details ? lookup_i (d->details, "down-limit") : 0;
  int up_limit = d->details ? lookup_i (d->details, "up-limit") : 0;

  if (up)
    up_limit = MAX (0, kib) * 1024;
  else
    down_limit = MAX (0, kib) * 1024;
  call (d, "SetLimits", g_variant_new ("(sii)", d->id, MAX (0, down_limit), MAX (0, up_limit)));
}

static void
on_down_limit_set (const char *text, gpointer data)
{
  set_limit (data, text, FALSE);
}

static void
on_up_limit_set (const char *text, gpointer data)
{
  set_limit (data, text, TRUE);
}

static void
on_down_limit (GtkWidget *row, Detail *d)
{
  int now = d->details ? lookup_i (d->details, "down-limit") : 0;
  gt_ui_ask_number (row, _("Download limit"), _("In kB/s for this torrent; 0 for none."), MAX (0, now) / 1024,
                    on_down_limit_set, d);
}

static void
on_up_limit (GtkWidget *row, Detail *d)
{
  int now = d->details ? lookup_i (d->details, "up-limit") : 0;
  gt_ui_ask_number (row, _("Upload limit"), _("In kB/s for this torrent; 0 for none."), MAX (0, now) / 1024,
                    on_up_limit_set, d);
}

static void
on_copy_row (GtkWidget *row, Detail *d)
{
  const char *key = g_object_get_data (G_OBJECT (row), "gt-key");
  const char *value = d->details && key ? lookup_s (d->details, key) : "";

  if (*value)
    gt_ui_copy (row, value, NULL);
}

static void
copyable (GtkWidget *row, const char *key, Detail *d)
{
  g_object_set_data (G_OBJECT (row), "gt-key", (gpointer) key);
  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (row), "gt-copy-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_copy_row), d);
}

static void
on_open_folder (GtkWidget *row, Detail *d)
{
  if (d->details)
    gt_ui_open_path (row, lookup_s (d->details, "save-path"), FALSE);
}

static void
build_details (Detail *d)
{
  GtkWidget *col = tab_column (d, TAB_DETAILS), *g;

  g = gt_ui_section (col, NULL);
  d->d_name = add_row (g, _("Name"));
  d->d_size = add_row (g, _("Size"));
  d->d_pieces = add_row (g, _("Pieces"));
  d->d_folder = add_row (g, _("Saved in"));
  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (d->d_folder), "gt-folder-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (d->d_folder), TRUE);
  g_signal_connect (d->d_folder, "clicked", G_CALLBACK (on_open_folder), d);
  d->d_added = add_row (g, _("Added"));
  d->d_completed = add_row (g, _("Completed"));

  g = gt_ui_section (col, _("Downloading"));
  d->d_sequential = vibeos_settings_row_switch (g, NULL, _("Download in order"),
                                                _("Pieces in their order, so a video can play while it downloads"),
                                                NULL, NULL);
  g_signal_connect (vibeos_settings_row_get_switch (d->d_sequential), "notify::active", G_CALLBACK (on_sequential), d);
  d->d_first_last = vibeos_settings_row_switch (g, NULL, _("First and last pieces first"),
                                                _("A file's start and end come first, for previews"), NULL, NULL);
  g_signal_connect (vibeos_settings_row_get_switch (d->d_first_last), "notify::active", G_CALLBACK (on_first_last),
                    d);
  d->d_down_limit = add_row (g, _("Download limit"));
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (d->d_down_limit), TRUE);
  g_signal_connect (d->d_down_limit, "clicked", G_CALLBACK (on_down_limit), d);
  d->d_up_limit = add_row (g, _("Upload limit"));
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (d->d_up_limit), TRUE);
  g_signal_connect (d->d_up_limit, "clicked", G_CALLBACK (on_up_limit), d);

  g = gt_ui_section (col, _("Torrent"));
  d->d_v1 = add_row (g, _("Info-hash v1"));
  copyable (d->d_v1, "v1", d);
  d->d_v2 = add_row (g, _("Info-hash v2"));
  copyable (d->d_v2, "v2", d);
  d->d_magnet = add_row (g, _("Magnet link"));
  copyable (d->d_magnet, "magnet", d);
  d->d_comment = add_row (g, _("Comment"));
  d->d_creator = add_row (g, _("Created by"));
  d->d_created = add_row (g, _("Created on"));
  d->d_private = add_row (g, _("Private"));
}

static void
build_status (Detail *d)
{
  GtkWidget *col = tab_column (d, TAB_STATUS), *g;

  g = gt_ui_section (col, NULL);
  d->s_state = add_row (g, _("State"));
  d->s_error = add_row (g, _("Error"));
  d->s_progress = add_row (g, _("Progress"));
  d->s_eta = add_row (g, _("Time left"));
  g = gt_ui_section (col, _("Transfer"));
  d->s_down = add_row (g, _("Download speed"));
  d->s_up = add_row (g, _("Upload speed"));
  d->s_downloaded = add_row (g, _("Downloaded"));
  d->s_uploaded = add_row (g, _("Uploaded"));
  d->s_ratio = add_row (g, _("Share ratio"));
  d->s_wasted = add_row (g, _("Wasted"));
  g = gt_ui_section (col, _("Swarm"));
  d->s_seeds = add_row (g, _("Seeds"));
  d->s_peers = add_row (g, _("Peers"));
  d->s_connections = add_row (g, _("Connections"));
  d->s_availability = add_row (g, _("Availability"));
  d->s_last_complete = add_row (g, _("Last seen complete"));
  d->s_tracker = add_row (g, _("Current tracker"));
  g = gt_ui_section (col, _("Time"));
  d->s_active = add_row (g, _("Active for"));
  d->s_seeding = add_row (g, _("Seeding for"));
}

/* ---- Files ---------------------------------------------------------------------------------------------------- */

typedef struct {
  Detail    *d;
  char      *key;        /* a folder's path with its slash, or a file's path */
  int        index;      /* a file's, or -1 for a folder */
  GtkWidget *row, *check;
} FileRow;

static void
file_row_free (FileRow *f)
{
  g_free (f->key);
  g_free (f);
}

static void
send_priorities (Detail *d)
{
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("ai"));
  for (guint i = 0; i < d->prios->len; i++)
    g_variant_builder_add (&b, "i", g_array_index (d->prios, int, i));
  call (d, "SetPriorities", g_variant_new ("(sai)", d->id, &b));
}

static void
set_priority (Detail *d, const char *prefix, int index, int prio)
{
  GVariantIter iter;
  const char *path;
  guint64 size, done;
  int p;
  gboolean complete;
  int i = 0;

  if (!d->files || !d->prios)
    return;
  g_variant_iter_init (&iter, d->files);
  while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &p, &complete))
    {
      if ((index >= 0 && i == index) || (index < 0 && g_str_has_prefix (path, prefix)))
        g_array_index (d->prios, int, i) = prio;
      i++;
    }
  send_priorities (d);
}

static void
on_check_toggled (GtkCheckButton *check, FileRow *f)
{
  if (f->d->updating)
    return;
  set_priority (f->d, f->key, f->index, gtk_check_button_get_active (check) ? PRIO_NORMAL : PRIO_SKIP);
}

typedef struct {
  FileRow *f;
  int      prio;
} PrioChoice;

static void
pick_priority (gpointer data)
{
  PrioChoice *c = data;
  set_priority (c->f->d, c->f->key, c->f->index, c->prio);
}

static void
open_file (gpointer data)
{
  FileRow *f = data;
  Detail *d = f->d;
  g_autofree char *path = g_build_filename (lookup_s (d->details, "save-path"), f->key, NULL);
  gt_ui_open_path (d->page, path, FALSE);
}

static void
on_file_row (GtkWidget *row, FileRow *f)
{
  Detail *d = f->d;
  static PrioChoice choices[4];
  static const int prios[] = { PRIO_HIGH, PRIO_NORMAL, PRIO_LOW, PRIO_SKIP };
  static const char *labels[] = { N_("High priority"), N_("Normal priority"), N_("Low priority"),
                                  N_("Don't download") };

  if (f->index < 0)
    {
      /* into the folder */
      g_free (d->folder);
      d->folder = g_strdup (f->key);
      g_clear_pointer (&d->f_shape, g_free);
      refresh (d);
      return;
    }
  VibeosMenu *menu = vibeos_menu_new ();
  gboolean complete = FALSE;
  GVariantIter iter;
  const char *path;
  guint64 size, done;
  int p, i = 0;
  g_variant_iter_init (&iter, d->files);
  while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &p, &complete) && i++ < f->index)
    ;
  if (complete)
    vibeos_menu_append (menu, _("Open"), open_file, f);
  for (int k = 0; k < 4; k++)
    {
      choices[k].f = f;
      choices[k].prio = prios[k];
      vibeos_menu_append (menu, _(labels[k]), pick_priority, &choices[k]);
    }
  vibeos_menu_present (menu, row);
}

static void
on_folder_up (GtkWidget *row, Detail *d)
{
  /* "a/b/c/" up to "a/b/" */
  char *folder = d->folder;
  size_t n = strlen (folder);
  if (n == 0 || g_strcmp0 (folder, d->top) == 0)
    return;
  folder[n - 1] = '\0';
  char *slash = strrchr (folder, '/');
  if (slash)
    slash[1] = '\0';
  else
    folder[0] = '\0';
  g_clear_pointer (&d->f_shape, g_free);
  refresh (d);
}

static const char *
priority_text (int prio)
{
  return prio == PRIO_SKIP ? _("Not downloaded") : prio <= 3 ? _("Low priority") : prio >= 6 ? _("High priority")
                                                                                             : _("Normal priority");
}

typedef struct {
  guint64 size, done;
  int     files, wanted;
} Sum;

static void
show_files (Detail *d)
{
  GVariantIter iter;
  const char *path;
  guint64 size, done;
  int prio;
  gboolean complete;
  int i = 0;
  g_autoptr (GPtrArray) names = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GHashTable) folders = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  GString *shape = g_string_new (d->folder);

  if (!d->files)
    return;
  /* a torrent of one folder opens in it, as Flud does */
  if (!d->top)
    {
      d->top = g_strdup ("");
      g_variant_iter_init (&iter, d->files);
      g_autofree char *first = NULL;
      gboolean one = TRUE;
      while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &prio, &complete))
        {
          const char *slash = strchr (path, '/');
          g_autofree char *head = slash ? g_strndup (path, slash - path + 1) : NULL;
          if (!head || (first && !g_str_equal (first, head)))
            one = FALSE;
          if (!first && head)
            first = g_strdup (head);
        }
      if (one && first)
        {
          g_free (d->top);
          d->top = g_strdup (first);
          g_free (d->folder);
          d->folder = g_strdup (first);
          g_string_assign (shape, first);
        }
    }

  /* what the folder holds: its subfolders, summed, and its files */
  size_t prefix = strlen (d->folder);
  g_array_set_size (d->prios, 0);
  g_variant_iter_init (&iter, d->files);
  while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &prio, &complete))
    {
      g_array_append_val (d->prios, prio);
      if (g_str_has_prefix (path, d->folder))
        {
          const char *rest = path + prefix;
          const char *slash = strchr (rest, '/');
          if (slash)
            {
              g_autofree char *key = g_strndup (path, slash - path + 1);
              Sum *s = g_hash_table_lookup (folders, key);
              if (!s)
                {
                  s = g_new0 (Sum, 1);
                  g_hash_table_insert (folders, g_strdup (key), s);
                  g_ptr_array_add (names, g_strdup (key));
                  g_string_append_printf (shape, "|%s", key);
                }
              s->size += size;
              s->done += done;
              s->files++;
              s->wanted += prio > 0;
            }
          else
            g_string_append_printf (shape, "|%d", i);
        }
      i++;
    }

  /* the rows made again only when what the folder holds changed */
  if (g_strcmp0 (shape->str, d->f_shape) != 0)
    {
      g_free (d->f_shape);
      d->f_shape = g_string_free (g_steal_pointer (&shape), FALSE);
      for (guint k = 0; k < d->f_rows->len; k++)
        vibeos_card_list_remove (VIBEOS_CARD_LIST (d->f_group), ((FileRow *) d->f_rows->pdata[k])->row);
      g_ptr_array_set_size (d->f_rows, 0);
      gtk_widget_set_visible (d->f_up, strlen (d->folder) > strlen (d->top));
      if (gtk_widget_get_visible (d->f_up))
        vibeos_list_row_set_summary (VIBEOS_LIST_ROW (d->f_up), d->folder);
      g_ptr_array_sort_values (names, (GCompareFunc) g_strcmp0);
      for (guint k = 0; k < names->len; k++)
        {
          FileRow *f = g_new0 (FileRow, 1);
          const char *key = names->pdata[k];
          g_autofree char *trimmed = g_strndup (key + prefix, strlen (key + prefix) - 1);
          f->d = d;
          f->key = g_strdup (key);
          f->index = -1;
          f->row = vibeos_list_row_new (trimmed, NULL);
          vibeos_list_row_set_icon (VIBEOS_LIST_ROW (f->row), "gt-folder-symbolic");
          f->check = gtk_check_button_new ();
          gtk_widget_add_css_class (f->check, "gt-check");
          gtk_widget_set_valign (f->check, GTK_ALIGN_CENTER);
          g_object_set_data (G_OBJECT (f->check), "vibeos-tappable", GINT_TO_POINTER (1));
          gtk_accessible_update_property (GTK_ACCESSIBLE (f->check), GTK_ACCESSIBLE_PROPERTY_LABEL, trimmed, -1);
          g_signal_connect (f->check, "toggled", G_CALLBACK (on_check_toggled), f);
          vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (f->row), f->check);
          vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (f->row), TRUE);
          g_signal_connect (f->row, "clicked", G_CALLBACK (on_file_row), f);
          vibeos_card_list_append (VIBEOS_CARD_LIST (d->f_group), f->row);
          g_ptr_array_add (d->f_rows, f);
        }
      i = 0;
      g_variant_iter_init (&iter, d->files);
      while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &prio, &complete))
        {
          if (g_str_has_prefix (path, d->folder) && !strchr (path + prefix, '/'))
            {
              FileRow *f = g_new0 (FileRow, 1);
              f->d = d;
              f->key = g_strdup (path);
              f->index = i;
              f->row = vibeos_list_row_new (path + prefix, NULL);
              vibeos_list_row_set_icon (VIBEOS_LIST_ROW (f->row), "gt-file-symbolic");
              f->check = gtk_check_button_new ();
              gtk_widget_add_css_class (f->check, "gt-check");
              gtk_widget_set_valign (f->check, GTK_ALIGN_CENTER);
              g_object_set_data (G_OBJECT (f->check), "vibeos-tappable", GINT_TO_POINTER (1));
              gtk_accessible_update_property (GTK_ACCESSIBLE (f->check), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                              path + prefix, -1);
              g_signal_connect (f->check, "toggled", G_CALLBACK (on_check_toggled), f);
              vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (f->row), f->check);
              vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (f->row), TRUE);
              g_signal_connect (f->row, "clicked", G_CALLBACK (on_file_row), f);
              vibeos_card_list_append (VIBEOS_CARD_LIST (d->f_group), f->row);
              g_ptr_array_add (d->f_rows, f);
            }
          i++;
        }
    }
  else
    g_string_free (shape, TRUE);

  /* the numbers, every time */
  d->updating = TRUE;
  for (guint k = 0; k < d->f_rows->len; k++)
    {
      FileRow *f = d->f_rows->pdata[k];
      g_autofree char *summary = NULL;
      if (f->index < 0)
        {
          Sum *s = g_hash_table_lookup (folders, f->key);
          if (!s)
            continue;
          g_autofree char *amount = gt_format_progress (s->done, s->size);
          summary = g_strdup_printf (ngettext ("%d file · %s", "%d files · %s", s->files), s->files, amount);
          gtk_check_button_set_inconsistent (GTK_CHECK_BUTTON (f->check), s->wanted > 0 && s->wanted < s->files);
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f->check), s->wanted > 0);
        }
      else
        {
          int j = 0;
          g_variant_iter_init (&iter, d->files);
          while (g_variant_iter_next (&iter, "(&sttib)", &path, &size, &done, &prio, &complete) && j++ < f->index)
            ;
          g_autofree char *amount = complete ? gt_format_size (size) : gt_format_progress (done, size);
          g_autofree char *percent = gt_format_percent (size ? (double) done / (double) size : 1.0);
          summary = complete ? g_strdup_printf (_("%s · Done · Tap to open"), amount)
                             : g_strdup_printf ("%s · %s · %s", amount, percent, priority_text (prio));
          gtk_check_button_set_active (GTK_CHECK_BUTTON (f->check), prio > 0);
        }
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (f->row), summary);
    }
  d->updating = FALSE;
}

static void
on_files (GVariant *files, const GError *error, gpointer data)
{
  Detail *d = detail_of (data);

  if (!d || !files)
    return;
  g_clear_pointer (&d->files, g_variant_unref);
  d->files = g_variant_ref (files);
  show_files (d);
}

static void
build_files (Detail *d)
{
  GtkWidget *col = tab_column (d, TAB_FILES);

  d->folder = g_strdup ("");
  d->f_rows = g_ptr_array_new_with_free_func ((GDestroyNotify) file_row_free);
  d->prios = g_array_new (FALSE, TRUE, sizeof (int));
  d->f_group = gt_ui_section (col, NULL);
  d->f_up = vibeos_list_row_new (_("Up a folder"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (d->f_up), "gt-arrow-up-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (d->f_up), TRUE);
  g_signal_connect (d->f_up, "clicked", G_CALLBACK (on_folder_up), d);
  gtk_widget_set_visible (d->f_up, FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (d->f_group), d->f_up);
}

/* ---- Trackers ------------------------------------------------------------------------------------------------- */

static void
on_trackers_added (const char *text, gpointer data)
{
  Detail *d = data;
  g_auto (GStrv) lines = g_strsplit_set (text, "\n ", -1);
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("as"));
  for (char **l = lines; *l; l++)
    if (**l)
      g_variant_builder_add (&b, "s", *l);
  call (d, "AddTrackers", g_variant_new ("(sas)", d->id, &b));
}

static void
on_add_trackers (GtkWidget *row, Detail *d)
{
  gt_ui_ask_text (row, _("Add trackers"), _("One tracker address a line: http://, https:// or udp://"), NULL, NULL,
                  TRUE, on_trackers_added, d);
}

typedef struct {
  Detail *d;
  char   *url;
} TrackerRow;

static void
tracker_row_free (gpointer data)
{
  TrackerRow *t = data;
  g_free (t->url);
  g_free (t);
}

static void
remove_tracker (gpointer data)
{
  TrackerRow *t = data;
  const char *urls[] = { t->url, NULL };
  call (t->d, "RemoveTrackers", g_variant_new ("(s^as)", t->d->id, urls));
}

static void
copy_tracker (gpointer data)
{
  TrackerRow *t = data;
  gt_ui_copy (t->d->page, t->url, NULL);
}

static void
on_tracker_row (GtkWidget *row, gpointer data)
{
  TrackerRow *t = g_object_get_data (G_OBJECT (row), "gt-tracker");
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Copy address"), copy_tracker, t);
  vibeos_menu_append (menu, _("Remove tracker"), remove_tracker, t);
  vibeos_menu_present (menu, row);
}

static void
on_trackers (GVariant *list, const GError *error, gpointer data)
{
  Detail *d = detail_of (data);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  GVariantIter iter;
  GVariant *t;

  if (!d || !list)
    return;
  g_variant_iter_init (&iter, list);
  while ((t = g_variant_iter_next_value (&iter)))
    {
      const char *url = lookup_s (t, "url"), *status = lookup_s (t, "status"), *message = lookup_s (t, "message");
      int seeds = lookup_i (t, "seeds"), peers = lookup_i (t, "peers");
      gint64 next = lookup_x (t, "next");
      GtkWidget *row = g_hash_table_lookup (d->t_rows, url);
      if (!row)
        {
          TrackerRow *tr = g_new0 (TrackerRow, 1);
          tr->d = d;
          tr->url = g_strdup (url);
          row = vibeos_list_row_new (url, NULL);
          g_object_set_data_full (G_OBJECT (row), "gt-tracker", tr, tracker_row_free);
          vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
          g_signal_connect (row, "clicked", G_CALLBACK (on_tracker_row), NULL);
          vibeos_card_list_append (VIBEOS_CARD_LIST (d->t_group), row);
          g_hash_table_insert (d->t_rows, g_strdup (url), row);
        }
      g_hash_table_add (seen, (gpointer) url);
      GString *s = g_string_new (g_str_equal (status, "working") ? _("Working")
                                 : g_str_equal (status, "updating") ? _("Updating")
                                 : g_str_equal (status, "error") ? _("Not working")
                                 : _("Not contacted yet"));
      if (*message)
        g_string_append_printf (s, ": %s", message);
      if (seeds >= 0 || peers >= 0)
        /* TRANSLATORS: what a tracker knows of: "Seeds 3 · Peers 10" */
        g_string_append_printf (s, _(" · Seeds %d · Peers %d"), MAX (0, seeds), MAX (0, peers));
      if (next > 0)
        {
          g_autofree char *in = gt_format_duration (next);
          g_string_append_printf (s, _(" · Next in %s"), in);
        }
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), s->str);
      g_string_free (s, TRUE);
      g_variant_unref (t);
    }
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init (&it, d->t_rows);
  while (g_hash_table_iter_next (&it, &key, &value))
    if (!g_hash_table_contains (seen, key))
      {
        vibeos_card_list_remove (VIBEOS_CARD_LIST (d->t_group), value);
        g_hash_table_iter_remove (&it);
      }

  /* the DHT, peer exchange and local discovery, as Flud lists them with the trackers */
  gboolean priv = FALSE;
  if (d->details)
    g_variant_lookup (d->details, "private", "b", &priv);
  const char *keys[] = { "dht", "pex", "lsd" };
  GtkWidget *rows[] = { d->t_dht, d->t_pex, d->t_lsd };
  for (int k = 0; k < 3; k++)
    vibeos_list_row_set_summary (VIBEOS_LIST_ROW (rows[k]),
                                 priv ? _("Off for a private torrent")
                                 : g_settings_get_boolean (d->settings, keys[k]) ? _("On") : _("Off in Settings"));
}

static void
build_trackers (Detail *d)
{
  GtkWidget *col = tab_column (d, TAB_TRACKERS), *g, *add;

  d->t_rows = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g = gt_ui_section (col, NULL);
  add = vibeos_list_row_new (_("Add trackers"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (add), "gt-add-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (add), TRUE);
  g_signal_connect (add, "clicked", G_CALLBACK (on_add_trackers), d);
  vibeos_card_list_append (VIBEOS_CARD_LIST (g), add);
  g = gt_ui_section (col, _("Finding peers"));
  d->t_dht = add_row (g, _("DHT"));
  d->t_pex = add_row (g, _("Peer exchange"));
  d->t_lsd = add_row (g, _("Local discovery"));
  d->t_group = gt_ui_section (col, _("Trackers"));
}

/* ---- Peers ---------------------------------------------------------------------------------------------------- */

static void
on_peer_added (const char *text, gpointer data)
{
  Detail *d = data;
  if (*text)
    call (d, "AddPeer", g_variant_new ("(ss)", d->id, text));
}

static void
on_add_peer (GtkWidget *row, Detail *d)
{
  gt_ui_ask_text (row, _("Add a peer"), _("Its IP address and port: 192.168.1.20:6881 or [2001:db8::1]:6881"), NULL,
                  "192.168.1.20:6881", FALSE, on_peer_added, d);
}

static void
on_peers (GVariant *list, const GError *error, gpointer data)
{
  Detail *d = detail_of (data);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  GVariantIter iter;
  GVariant *p;

  if (!d || !list)
    return;
  g_variant_iter_init (&iter, list);
  while ((p = g_variant_iter_next_value (&iter)))
    {
      const char *address = lookup_s (p, "address"), *client = lookup_s (p, "client"), *source = lookup_s (p, "source");
      guint32 down = 0, up = 0;
      double progress = 0;
      gboolean seed = FALSE, encrypted = FALSE, utp = FALSE, incoming = FALSE;
      g_variant_lookup (p, "down", "u", &down);
      g_variant_lookup (p, "up", "u", &up);
      g_variant_lookup (p, "progress", "d", &progress);
      g_variant_lookup (p, "seed", "b", &seed);
      g_variant_lookup (p, "encrypted", "b", &encrypted);
      g_variant_lookup (p, "utp", "b", &utp);
      g_variant_lookup (p, "incoming", "b", &incoming);
      GtkWidget *row = g_hash_table_lookup (d->p_rows, address);
      if (!row)
        {
          row = vibeos_list_row_new (address, NULL);
          vibeos_card_list_append (VIBEOS_CARD_LIST (d->p_group), row);
          g_hash_table_insert (d->p_rows, g_strdup (address), row);
        }
      g_hash_table_add (seen, (gpointer) address);
      g_autofree char *ds = gt_format_speed (down), *us = gt_format_speed (up);
      g_autofree char *pc = gt_format_percent (progress);
      GString *s = g_string_new (*client ? client : _("Unknown client"));
      g_string_append_printf (s, " · ↓ %s · ↑ %s · %s", ds, us, seed ? _("Seed") : pc);
      if (encrypted)
        g_string_append_printf (s, " · %s", _("Encrypted"));
      if (utp)
        g_string_append (s, " · µTP");
      if (incoming)
        g_string_append_printf (s, " · %s", _("Incoming"));
      else if (g_str_equal (source, "dht"))
        g_string_append (s, " · DHT");
      else if (g_str_equal (source, "pex"))
        g_string_append_printf (s, " · %s", _("Peer exchange"));
      else if (g_str_equal (source, "lsd"))
        g_string_append_printf (s, " · %s", _("Local"));
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), s->str);
      g_string_free (s, TRUE);
      g_variant_unref (p);
    }
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init (&it, d->p_rows);
  while (g_hash_table_iter_next (&it, &key, &value))
    if (!g_hash_table_contains (seen, key))
      {
        vibeos_card_list_remove (VIBEOS_CARD_LIST (d->p_group), value);
        g_hash_table_iter_remove (&it);
      }
  gtk_widget_set_visible (d->p_empty, g_hash_table_size (d->p_rows) == 0);
}

static void
build_peers (Detail *d)
{
  GtkWidget *col = tab_column (d, TAB_PEERS), *g, *add;

  d->p_rows = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g = gt_ui_section (col, NULL);
  add = vibeos_list_row_new (_("Add a peer"), NULL);
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (add), "gt-add-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (add), TRUE);
  g_signal_connect (add, "clicked", G_CALLBACK (on_add_peer), d);
  vibeos_card_list_append (VIBEOS_CARD_LIST (g), add);
  d->p_empty = gt_ui_empty_state ("gt-users-symbolic", _("No peers connected"),
                                  _("Peers show here as they connect."));
  gtk_widget_set_margin_bottom (d->p_empty, 0);
  gtk_widget_set_margin_top (d->p_empty, 32);
  gtk_box_append (GTK_BOX (col), d->p_empty);
  d->p_group = gt_ui_section (col, _("Connected"));
}

/* ---- Pieces --------------------------------------------------------------------------------------------------- */

static void
on_pieces (GVariant *pieces, const GError *error, gpointer data)
{
  Detail *d = detail_of (data);

  if (!d || !pieces)
    return;
  g_autoptr (GBytes) bytes = g_variant_get_data_as_bytes (pieces);
  gt_pieces_set (d->pieces, bytes);
  gsize n = g_bytes_get_size (bytes), have = 0, getting = 0;
  const guint8 *p = g_bytes_get_data (bytes, NULL);
  for (gsize i = 0; i < n; i++)
    have += p[i] == 2, getting += p[i] == 1;
  g_autofree char *piece = gt_format_size (d->details ? lookup_i (d->details, "piece-length") : 0);
  g_autofree char *title = g_strdup_printf (ngettext ("%zu piece of %s", "%zu pieces of %s", n), n, piece);
  /* TRANSLATORS: pieces had, and being downloaded: "Have 120 · Downloading 4" */
  g_autofree char *summary = g_strdup_printf (_("Have %zu · Downloading %zu"), have, getting);
  vibeos_list_row_set_title (VIBEOS_LIST_ROW (d->pieces_row), title);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (d->pieces_row), summary);
}

static void
build_pieces (Detail *d)
{
  GtkWidget *col = tab_column (d, TAB_PIECES), *g;

  g = gt_ui_section (col, NULL);
  d->pieces_row = vibeos_list_row_new (_("Pieces"), NULL);
  vibeos_card_list_append (VIBEOS_CARD_LIST (g), d->pieces_row);
  d->pieces = gt_pieces_new ();
  gtk_widget_add_css_class (d->pieces, "gt-pieces");
  gtk_box_append (GTK_BOX (col), d->pieces);
}

/* ---- the page ------------------------------------------------------------------------------------------------- */

static void
refresh (Detail *d)
{
  int tab = gt_tabs_get_selected (d->tabs);

  if (d->asking)
    return;
  d->asking = TRUE;
  gt_client_call_for (G_OBJECT (d->page), "Details", g_variant_new ("(s)", d->id), on_details);
  if (tab == TAB_FILES)
    gt_client_call_for (G_OBJECT (d->page), "Files", g_variant_new ("(s)", d->id), on_files);
  else if (tab == TAB_TRACKERS)
    gt_client_call_for (G_OBJECT (d->page), "Trackers", g_variant_new ("(s)", d->id), on_trackers);
  else if (tab == TAB_PEERS)
    gt_client_call_for (G_OBJECT (d->page), "Peers", g_variant_new ("(s)", d->id), on_peers);
  else if (tab == TAB_PIECES)
    gt_client_call_for (G_OBJECT (d->page), "Pieces", g_variant_new ("(s)", d->id), on_pieces);
}

static gboolean
on_poll (gpointer data)
{
  Detail *d = data;

  if (gtk_widget_get_mapped (d->page))
    refresh (d);
  return G_SOURCE_CONTINUE;
}

static void
on_tab (GtkWidget *tabs, int index, gpointer data)
{
  Detail *d = data;

  gtk_stack_set_visible_child (GTK_STACK (d->stack), gtk_widget_get_ancestor (d->columns[index],
                                                                                SPONGY_TYPE_SCROLL_VIEW));
  d->asking = FALSE;
  refresh (d);
}

static void
on_pause (GtkWidget *button, Detail *d)
{
  const char *state = d->details ? lookup_s (d->details, "state") : "";
  gboolean running = !g_str_equal (state, "paused") && !g_str_equal (state, "finished")
                     && !g_str_equal (state, "error");
  const char *ids[] = { d->id, NULL };

  call (d, running ? "Pause" : "Resume", g_variant_new ("(^as)", ids));
}

static void
menu_share (gpointer data)
{
  Detail *d = data;
  if (d->details)
    gt_ui_share_text (d->page, lookup_s (d->details, "name"), lookup_s (d->details, "magnet"));
}

static void
menu_copy (gpointer data)
{
  Detail *d = data;
  if (d->details)
    gt_ui_copy (d->page, lookup_s (d->details, "magnet"), _("Magnet link copied"));
}

static void
menu_folder (gpointer data)
{
  Detail *d = data;
  if (d->details)
    gt_ui_open_path (d->page, lookup_s (d->details, "save-path"), FALSE);
}

static void
menu_recheck (gpointer data)
{
  Detail *d = data;
  call (d, "Recheck", g_variant_new ("(s)", d->id));
}

static void
menu_reannounce (gpointer data)
{
  Detail *d = data;
  call (d, "Reannounce", g_variant_new ("(s)", d->id));
  gt_ui_toast (d->page, _("Asking the trackers for peers"));
}

static void
on_move_chosen (GObject *source, GAsyncResult *res, gpointer data)
{
  GtkWidget *page = data;
  Detail *d = detail_of (page);
  g_autoptr (GFile) folder = gtk_file_dialog_select_folder_finish (GTK_FILE_DIALOG (source), res, NULL);
  g_autofree char *path = folder ? g_file_get_path (folder) : NULL;

  if (d && path)
    call (d, "Move", g_variant_new ("(ss)", d->id, path));
  g_object_unref (page);
}

static void
menu_move (gpointer data)
{
  Detail *d = data;
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();

  gtk_file_dialog_set_title (dialog, _("Move to"));
  gtk_file_dialog_select_folder (dialog, GTK_WINDOW (gtk_widget_get_root (d->page)), NULL, on_move_chosen,
                                 g_object_ref (d->page));
}

typedef struct {
  Detail    *d;
  GtkWidget *with_data;
} Removal;

static void
on_remove_response (VibeosDialog *dialog, int response, gpointer data)
{
  Removal *r = data;

  if (response == VIBEOS_RESPONSE_OK)
    {
      const char *ids[] = { r->d->id, NULL };
      gboolean with_data = gtk_check_button_get_active (GTK_CHECK_BUTTON (r->with_data));
      gt_client_call ("Remove", g_variant_new ("(^asb)", ids, with_data), NULL, NULL);
    }
  g_object_unref (r->with_data);
  g_free (r);
}

static void
menu_remove (gpointer data)
{
  Detail *d = data;
  Removal *r = g_new0 (Removal, 1);
  VibeosDialog *dialog = vibeos_dialog_new (_("Remove torrent?"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *text = gtk_label_new (_("It leaves the list. The files downloaded stay unless you delete them too."));

  r->d = d;
  r->with_data = g_object_ref (gtk_check_button_new_with_label (_("Also delete the downloaded files")));
  gtk_widget_add_css_class (r->with_data, "gt-check");
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_xalign (GTK_LABEL (text), 0);
  gtk_widget_add_css_class (text, "vibeos-dialog-message");
  gtk_box_append (GTK_BOX (box), text);
  gtk_box_append (GTK_BOX (box), r->with_data);
  vibeos_dialog_set_content (dialog, box);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Remove"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_remove_response), r);
  vibeos_dialog_present (dialog, d->page);
}

static void
on_more (GtkWidget *button, Detail *d)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Share magnet link"), menu_share, d);
  vibeos_menu_append (menu, _("Copy magnet link"), menu_copy, d);
  vibeos_menu_append (menu, _("Open folder"), menu_folder, d);
  vibeos_menu_append (menu, _("Check the data again"), menu_recheck, d);
  vibeos_menu_append (menu, _("Ask the trackers now"), menu_reannounce, d);
  vibeos_menu_append (menu, _("Move to…"), menu_move, d);
  vibeos_menu_append (menu, _("Remove torrent"), menu_remove, d);
  vibeos_menu_present (menu, button);
}

GtkWidget *
gt_detail_new (const char *id)
{
  Detail *d = g_new0 (Detail, 1);
  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *more;
  static const char *const tab_names[] = { N_("Details"), N_("Status"), N_("Files"), N_("Trackers"), N_("Peers"),
                                           N_("Pieces") };

  d->id = g_strdup (id);
  d->settings = g_settings_new ("vibeos.Getit");
  d->tabs = gt_tabs_new (TRUE, on_tab, d);
  for (int i = 0; i < N_TABS; i++)
    gt_tabs_append (d->tabs, _(tab_names[i]));
  gtk_box_append (GTK_BOX (body), d->tabs);
  d->stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (d->stack), GTK_STACK_TRANSITION_TYPE_NONE);
  gtk_widget_set_vexpand (d->stack, TRUE);
  gtk_box_append (GTK_BOX (body), d->stack);
  build_details (d);
  build_status (d);
  build_files (d);
  build_trackers (d);
  build_peers (d);
  build_pieces (d);
  d->page = gt_ui_page_new ("", TRUE, body, &d->bar);
  g_object_set_data_full (G_OBJECT (d->page), "gt-detail", d, (GDestroyNotify) detail_free);
  d->pause = gt_ui_fa_glyph (vibeos_top_bar_add_action (VIBEOS_TOP_BAR (d->bar), "gt-pause-symbolic"));
  g_signal_connect (d->pause, "clicked", G_CALLBACK (on_pause), d);
  more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (d->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), d);
  d->poll_id = g_timeout_add_seconds (1, on_poll, d);
  const char *start = g_getenv ("GETIT_DETAIL_TAB");
  int tab = start ? CLAMP (atoi (start), 0, N_TABS - 1) : TAB_DETAILS;
  gt_tabs_set_selected (d->tabs, tab);
  on_tab (d->tabs, tab, d);
  return d->page;
}
