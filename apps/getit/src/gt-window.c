/* gt-window: Getit's window and its torrent list (gt-window.h).
 *
 * The list asks the daemon for every torrent each second while the window shows (and at once when the daemon says
 * something changed), and updates its rows in place. A tap on a row opens the torrent's page; a long press starts
 * selection mode, where Resume, Pause, Remove and Select all act on the rows chosen. */
#include "gt-window.h"

#include "gt-client.h"
#include "gt-format.h"
#include "gt-pages.h"
#include "gt-row.h"
#include "gt-tabs.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

enum { TAB_ALL, TAB_QUEUED, TAB_FINISHED };

typedef struct {
  GtkWidget    *window, *root_stack, *list_detail, *snackbar;
  VibeosLayout *layout;
  /* the list page */
  GtkWidget    *list_page, *bar, *tabs, *banner, *banner_text, *scroll, *rows, *empty, *fab;
  GHashTable   *by_id;        /* id -> row */
  GHashTable   *selected;     /* id -> TRUE */
  gboolean      selecting;
  int           tab;
  GSettings    *settings;
  guint         poll_id;
  gboolean      asking;
  gboolean      gone;         /* the window was destroyed: its widgets are going */
  gboolean      started;      /* GETIT_START was shown */
  GtkWidget    *sort_button, *more_button;
  char         *current;      /* the torrent whose page shows beside the list */
  char         *pending_show; /* a torrent to show once the list has it */
} Win;

static void refresh (Win *win);
static void apply_start (Win *win);
static gboolean start_later (gpointer window);

/* a reply's window (gt_client_call_for keeps it alive till then): its Win, or NULL once it was destroyed */
static Win *
win_alive (gpointer window)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gt-win");
  return win && !win->gone ? win : NULL;
}

/* ---- sorting and the tabs ------------------------------------------------------------------------------------- */

static int
compare_rows (gconstpointer a, gconstpointer b, gpointer data)
{
  Win *win = data;
  GVariant *ta = gt_row_get_torrent (*(GtkWidget **) a), *tb = gt_row_get_torrent (*(GtkWidget **) b);
  g_autofree char *key = g_settings_get_string (win->settings, "sort");
  gboolean descending = g_settings_get_boolean (win->settings, "sort-descending");
  int c = 0;

  if (!ta || !tb)
    return 0;
  if (g_str_equal (key, "name"))
    {
      const char *na = "", *nb = "";
      g_variant_lookup (ta, "name", "&s", &na);
      g_variant_lookup (tb, "name", "&s", &nb);
      g_autofree char *ka = g_utf8_collate_key_for_filename (na, -1);
      g_autofree char *kb = g_utf8_collate_key_for_filename (nb, -1);
      c = strcmp (ka, kb);
    }
  else if (g_str_equal (key, "size") || g_str_equal (key, "progress") || g_str_equal (key, "down")
           || g_str_equal (key, "up") || g_str_equal (key, "eta") || g_str_equal (key, "queue")
           || g_str_equal (key, "added"))
    {
      double va = 0, vb = 0;
      if (g_str_equal (key, "size"))
        {
          guint64 x = 0, y = 0;
          g_variant_lookup (ta, "size", "t", &x);
          g_variant_lookup (tb, "size", "t", &y);
          va = x, vb = y;
        }
      else if (g_str_equal (key, "progress"))
        {
          g_variant_lookup (ta, "progress", "d", &va);
          g_variant_lookup (tb, "progress", "d", &vb);
        }
      else if (g_str_equal (key, "down") || g_str_equal (key, "up"))
        {
          guint32 x = 0, y = 0;
          g_variant_lookup (ta, key, "u", &x);
          g_variant_lookup (tb, key, "u", &y);
          va = x, vb = y;
        }
      else if (g_str_equal (key, "eta") || g_str_equal (key, "added"))
        {
          gint64 x = -1, y = -1;
          g_variant_lookup (ta, key, "x", &x);
          g_variant_lookup (tb, key, "x", &y);
          /* unknown times left last */
          va = x < 0 ? G_MAXDOUBLE : x, vb = y < 0 ? G_MAXDOUBLE : y;
        }
      else
        {
          int x = -1, y = -1;
          g_variant_lookup (ta, "queue", "i", &x);
          g_variant_lookup (tb, "queue", "i", &y);
          va = x < 0 ? G_MAXDOUBLE : x, vb = y < 0 ? G_MAXDOUBLE : y;
        }
      c = va < vb ? -1 : va > vb ? 1 : 0;
    }
  if (c == 0)
    {
      gint64 x = 0, y = 0;
      g_variant_lookup (ta, "added", "x", &x);
      g_variant_lookup (tb, "added", "x", &y);
      c = x < y ? -1 : x > y ? 1 : 0;
    }
  return descending ? -c : c;
}

static gboolean
in_tab (Win *win, GVariant *t)
{
  double progress = 0;
  const char *state = "";

  if (win->tab == TAB_ALL)
    return TRUE;
  g_variant_lookup (t, "progress", "d", &progress);
  g_variant_lookup (t, "state", "&s", &state);
  gboolean finished = progress >= 1.0 || g_str_equal (state, "seeding") || g_str_equal (state, "finished");
  return win->tab == TAB_FINISHED ? finished : !finished;
}

static void
arrange (Win *win)
{
  g_autoptr (GPtrArray) rows = g_ptr_array_new ();
  GHashTableIter iter;
  gpointer key, value;
  int shown = 0;

  g_hash_table_iter_init (&iter, win->by_id);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_ptr_array_add (rows, value);
  g_ptr_array_sort_with_data (rows, compare_rows, win);
  GtkWidget *prev = NULL;
  for (guint i = 0; i < rows->len; i++)
    {
      GtkWidget *row = rows->pdata[i];
      gboolean show = in_tab (win, gt_row_get_torrent (row));
      gtk_widget_set_visible (row, show);
      shown += show;
      if (gtk_widget_get_prev_sibling (row) != prev)
        gtk_box_reorder_child_after (GTK_BOX (win->rows), row, prev);
      prev = row;
    }
  gtk_widget_set_visible (win->empty, shown == 0);
  gtk_widget_set_visible (win->scroll, shown > 0);
}

/* ---- selection ------------------------------------------------------------------------------------------------ */

static void
show_selection (Win *win)
{
  GHashTableIter iter;
  gpointer key, value;

  if (win->selecting && g_hash_table_size (win->selected) == 0)
    win->selecting = FALSE;
  g_hash_table_iter_init (&iter, win->by_id);
  while (g_hash_table_iter_next (&iter, &key, &value))
    gt_row_set_selecting (value, win->selecting, g_hash_table_contains (win->selected, key));
  if (win->selecting)
    {
      guint n = g_hash_table_size (win->selected);
      /* the count alone, as in Contacts: four actions leave no room for more on a phone */
      g_autofree char *title = g_strdup_printf ("%u", n);
      vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (win->bar), title);
    }
  else
    vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (win->bar), NULL);
  gtk_widget_set_visible (win->fab, !win->selecting);
}

static void
stop_selecting (Win *win)
{
  win->selecting = FALSE;
  g_hash_table_remove_all (win->selected);
  show_selection (win);
}

static GVariant *
selected_ids (Win *win)
{
  GVariantBuilder b;
  GHashTableIter iter;
  gpointer key, value;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("as"));
  g_hash_table_iter_init (&iter, win->selected);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_variant_builder_add (&b, "s", key);
  return g_variant_builder_end (&b);
}

static void
on_acted (GVariant *result, const GError *error, gpointer data)
{
  Win *win = win_alive (data);

  if (!win)
    return;
  if (error)
    {
      g_autofree char *text = gt_client_error_text (error);
      gt_ui_toast (win->window, text);
    }
  refresh (win);
}

static void
on_selection_resume (GtkWidget *button, Win *win)
{
  gt_client_call_for (G_OBJECT (win->window), "Resume", g_variant_new_tuple ((GVariant *[]) { selected_ids (win) }, 1),
                      on_acted);
  stop_selecting (win);
}

static void
on_selection_pause (GtkWidget *button, Win *win)
{
  gt_client_call_for (G_OBJECT (win->window), "Pause", g_variant_new_tuple ((GVariant *[]) { selected_ids (win) }, 1),
                      on_acted);
  stop_selecting (win);
}

static void
on_selection_all (GtkWidget *button, Win *win)
{
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, win->by_id);
  while (g_hash_table_iter_next (&iter, &key, &value))
    if (gtk_widget_get_visible (value))
      g_hash_table_add (win->selected, g_strdup (key));
  show_selection (win);
}

typedef struct {
  Win       *win;
  GVariant  *ids;
  GtkWidget *with_data;
} Removal;

static void
on_remove_response (VibeosDialog *dialog, int response, gpointer data)
{
  Removal *r = data;

  if (response == VIBEOS_RESPONSE_OK)
    {
      gboolean with_data = gtk_check_button_get_active (GTK_CHECK_BUTTON (r->with_data));
      gt_client_call_for (G_OBJECT (r->win->window), "Remove", g_variant_new ("(@asb)", r->ids, with_data), on_acted);
      stop_selecting (r->win);
    }
  else
    g_variant_unref (r->ids);
  g_object_unref (r->with_data);
  g_free (r);
}

/* "Remove N torrents?", with the files or without them, as Flud asks */
static void
ask_remove (Win *win, GVariant *ids, GtkWidget *parent)
{
  Removal *r = g_new0 (Removal, 1);
  gsize n = g_variant_n_children (ids);
  g_autofree char *title = g_strdup_printf (ngettext ("Remove %zu torrent?", "Remove %zu torrents?", n), n);
  VibeosDialog *dialog = vibeos_dialog_new (title);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *text = gtk_label_new (_("It leaves the list. The files downloaded stay unless you delete them too."));

  r->win = win;
  r->ids = g_variant_ref_sink (ids);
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
  vibeos_dialog_present (dialog, parent);
}

static void
on_selection_remove (GtkWidget *button, Win *win)
{
  ask_remove (win, selected_ids (win), win->window);
}

static void
on_selection_closed (GtkWidget *bar, Win *win)
{
  stop_selecting (win);
}

/* ---- the rows ------------------------------------------------------------------------------------------------- */

static void
show_torrent (Win *win, const char *id, GtkWidget *row)
{
  GtkWidget *page = gt_detail_new (id);

  g_free (win->current);
  win->current = g_strdup (id);
  if (row && !vibeos_list_detail_is_split (VIBEOS_LIST_DETAIL (win->list_detail)))
    vibeos_list_detail_show_from (VIBEOS_LIST_DETAIL (win->list_detail), page, row);
  else
    vibeos_list_detail_show (VIBEOS_LIST_DETAIL (win->list_detail), page);
  GHashTableIter iter;
  gpointer key, value;
  g_hash_table_iter_init (&iter, win->by_id);
  while (g_hash_table_iter_next (&iter, &key, &value))
    gt_row_set_current (value, vibeos_list_detail_is_split (VIBEOS_LIST_DETAIL (win->list_detail))
                                 && g_str_equal (key, id));
}

static void
row_activate (GtkWidget *row, const char *id, gpointer data)
{
  Win *win = data;

  if (win->selecting)
    {
      if (!g_hash_table_remove (win->selected, id))
        g_hash_table_add (win->selected, g_strdup (id));
      show_selection (win);
      return;
    }
  show_torrent (win, id, row);
}

static void
row_long_press (GtkWidget *row, const char *id, gpointer data)
{
  Win *win = data;

  win->selecting = TRUE;
  g_hash_table_add (win->selected, g_strdup (id));
  show_selection (win);
}

static void
row_toggle (GtkWidget *row, const char *id, gboolean resume, gpointer data)
{
  Win *win = data;
  const char *ids[] = { id, NULL };

  gt_client_call_for (G_OBJECT (win->window), resume ? "Resume" : "Pause", g_variant_new ("(^as)", ids), on_acted);
}

static const GtRowFuncs row_funcs = { row_activate, row_long_press, row_toggle };

static void
on_list (GVariant *list, const GError *error, gpointer data)
{
  Win *win = win_alive (data);
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);
  GVariantIter iter;
  GVariant *t;

  if (!win)
    return;
  win->asking = FALSE;
  if (!list)
    {
      g_debug ("List: %s", error ? error->message : "");
      return;
    }
  g_variant_iter_init (&iter, list);
  while ((t = g_variant_iter_next_value (&iter)))
    {
      const char *id = "";
      g_variant_lookup (t, "id", "&s", &id);
      GtkWidget *row = g_hash_table_lookup (win->by_id, id);
      if (!row)
        {
          row = gt_row_new (id, &row_funcs, win);
          g_hash_table_insert (win->by_id, g_strdup (id), row);
          gtk_box_append (GTK_BOX (win->rows), row);
        }
      gt_row_update (row, t);
      g_hash_table_add (seen, (gpointer) gt_row_get_id (row));
      g_variant_unref (t);
    }
  /* the torrents gone */
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init (&it, win->by_id);
  while (g_hash_table_iter_next (&it, &key, &value))
    if (!g_hash_table_contains (seen, key))
      {
        g_hash_table_remove (win->selected, key);
        if (win->current && g_str_equal (win->current, key)
            && vibeos_list_detail_has_detail (VIBEOS_LIST_DETAIL (win->list_detail)))
          {
            GtkWidget *top = vibeos_page_stack_get_top (
              vibeos_list_detail_get_detail_stack (VIBEOS_LIST_DETAIL (win->list_detail)));
            if (top && gt_detail_get_id (top) && g_str_equal (gt_detail_get_id (top), key))
              vibeos_list_detail_close_detail (VIBEOS_LIST_DETAIL (win->list_detail));
          }
        gtk_box_remove (GTK_BOX (win->rows), value);
        g_hash_table_iter_remove (&it);
      }
  arrange (win);
  show_selection (win);
  if (win->pending_show && g_hash_table_contains (win->by_id, win->pending_show))
    {
      g_autofree char *id = g_steal_pointer (&win->pending_show);
      show_torrent (win, id, NULL);
    }
  if (!win->started)
    {
      win->started = TRUE;
      /* once the window has been laid out, so a menu opens at its button */
      g_timeout_add_full (G_PRIORITY_DEFAULT, 500, start_later, g_object_ref (win->window), g_object_unref);
    }
}

static void
on_totals (GVariant *totals, const GError *error, gpointer data)
{
  Win *win = win_alive (data);
  const char *waiting = "";

  if (!win)
    return;
  if (totals)
    g_variant_lookup (totals, "waiting", "&s", &waiting);
  gtk_widget_set_visible (win->banner, *waiting != '\0');
  gtk_label_set_text (GTK_LABEL (win->banner_text),
                      g_str_equal (waiting, "wifi") ? _("Waiting for Wi-Fi: Wi-Fi only is on in Settings")
                      : g_str_equal (waiting, "charger") ? _("Waiting for the charger: Only while charging is on")
                      : g_str_equal (waiting, "battery") ? _("Paused: the battery is low")
                      : "");
}

static void
refresh (Win *win)
{
  if (win->asking)
    return;
  win->asking = TRUE;
  gt_client_call_for (G_OBJECT (win->window), "List", NULL, on_list);
  gt_client_call_for (G_OBJECT (win->window), "Totals", NULL, on_totals);
}

static gboolean
on_poll (gpointer data)
{
  Win *win = data;

  if (gtk_widget_get_mapped (win->list_page))
    refresh (win);
  return G_SOURCE_CONTINUE;
}

static void
on_changed (GtClient *client, Win *win)
{
  refresh (win);
}

static void
on_error (GtClient *client, const char *id, const char *message, Win *win)
{
  GtkWidget *row = g_hash_table_lookup (win->by_id, id);
  const char *name = id;
  GVariant *t = row ? gt_row_get_torrent (row) : NULL;

  if (t)
    g_variant_lookup (t, "name", "&s", &name);
  g_autofree char *text = g_strdup_printf (_("%s: %s"), name, message);
  gt_ui_toast (win->window, text);
}

static void
on_tab_selected (GtkWidget *tabs, int index, gpointer data)
{
  Win *win = data;

  win->tab = index;
  arrange (win);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (win->scroll), 0);
}

/* ---- the top bar's buttons and menus -------------------------------------------------------------------------- */

static void
on_add_link (GtkWidget *button, Win *win)
{
  gt_add_ask_link (win->window);
}

static void
on_fab (GtkWidget *fab, Win *win)
{
  gt_add_choose_file (win->window);
}

typedef struct {
  Win        *win;
  const char *key;
} SortChoice;

static const struct {
  const char *key, *label;
} sorts[] = {
  { "added", N_("Date added") }, { "name", N_("Name") }, { "size", N_("Size") }, { "progress", N_("Progress") },
  { "down", N_("Download speed") }, { "up", N_("Upload speed") }, { "eta", N_("Time left") },
  { "queue", N_("Queue order") },
};

static void
pick_sort (gpointer data)
{
  SortChoice *c = data;
  g_autofree char *now = g_settings_get_string (c->win->settings, "sort");

  if (g_str_equal (now, c->key))
    g_settings_set_boolean (c->win->settings, "sort-descending",
                            !g_settings_get_boolean (c->win->settings, "sort-descending"));
  else
    {
      g_settings_set_string (c->win->settings, "sort", c->key);
      /* names A to Z, queues first to last; the rest largest, newest, fastest first */
      g_settings_set_boolean (c->win->settings, "sort-descending",
                              !(g_str_equal (c->key, "name") || g_str_equal (c->key, "queue")
                                || g_str_equal (c->key, "eta")));
    }
  arrange (c->win);
}

static void
on_sort (GtkWidget *button, Win *win)
{
  VibeosMenu *menu = vibeos_menu_new ();
  g_autofree char *now = g_settings_get_string (win->settings, "sort");
  gboolean descending = g_settings_get_boolean (win->settings, "sort-descending");
  static SortChoice choices[G_N_ELEMENTS (sorts)];

  for (guint i = 0; i < G_N_ELEMENTS (sorts); i++)
    {
      choices[i].win = win;
      choices[i].key = sorts[i].key;
      g_autofree char *label = g_str_equal (now, sorts[i].key)
                                 ? g_strdup_printf ("%s %s", _(sorts[i].label), descending ? "↓" : "↑")
                                 : g_strdup (_(sorts[i].label));
      vibeos_menu_append (menu, label, pick_sort, &choices[i]);
    }
  vibeos_menu_present (menu, button);
}

static const VibeosAboutSection about_credits[] = {
  { N_("libtorrent"), N_("BitTorrent by libtorrent-rasterbar, © Arvid Norberg and its contributors, under the "
                         "BSD 3-Clause licence: <a href=\"https://libtorrent.org\">libtorrent.org</a>") },
  { N_("Font Awesome"), N_("Icons from Font Awesome Free by Fonticons, Inc., under CC BY 4.0: "
                           "<a href=\"https://fontawesome.com\">fontawesome.com</a>") },
  { NULL, NULL },
};

static const VibeosAboutSection about_legal[] = {
  { N_("What you download"), N_("Getit finds no torrents for you and links to no site that lists them. Download only "
                                "what you have the right to: a torrent shares what you download with others as "
                                "you download it.") },
  { NULL, NULL },
};

static const VibeosAboutInfo about = {
  .name = N_("Getit"), .icon_name = "vibeos.Getit", .credits = about_credits, .legal = about_legal,
};

static void
menu_resume_all (gpointer data)
{
  gt_client_call_for (G_OBJECT (((Win *) data)->window), "ResumeAll", NULL, on_acted);
}

static void
menu_pause_all (gpointer data)
{
  gt_client_call_for (G_OBJECT (((Win *) data)->window), "PauseAll", NULL, on_acted);
}

static void
menu_status (gpointer data)
{
  Win *win = data;
  gt_ui_push (win->window, gt_status_new ());
}

static void
menu_create (gpointer data)
{
  Win *win = data;
  gt_ui_push (win->window, gt_create_new ());
}

static void
menu_settings (gpointer data)
{
  Win *win = data;
  gt_ui_push (win->window, gt_settings_new ());
}

static void
shut_down (gpointer data)
{
  Win *win = data;
  gt_client_call ("Quit", NULL, NULL, NULL);
  gtk_window_close (GTK_WINDOW (win->window));
}

static void
menu_shut_down (gpointer data)
{
  Win *win = data;
  gt_ui_confirm (win->window, _("Shut down Getit?"),
                 _("Every download and upload stops until you open Getit again."), _("Shut down"), shut_down, win);
}

static void
on_more (GtkWidget *button, Win *win)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Resume all"), menu_resume_all, win);
  vibeos_menu_append (menu, _("Pause all"), menu_pause_all, win);
  vibeos_menu_append (menu, _("Session status"), menu_status, win);
  vibeos_menu_append (menu, _("Create torrent"), menu_create, win);
  vibeos_menu_append (menu, _("Settings"), menu_settings, win);
  vibeos_menu_append (menu, _("Shut down"), menu_shut_down, win);
  vibeos_menu_append_about (menu, &about);
  vibeos_menu_present (menu, button);
}

/* ---- GETIT_START: a state to show at the start, for the tests' pictures -------------------------------------------
 * tab:N (the list's tab), torrent:N (the Nth torrent shown; GETIT_DETAIL_TAB picks its tab), select:N,M (choosing),
 * remove:N, sort, menu, magnet (the link dialog), status, create, settings[:PAGE] (gt_settings_open_page's names) */

static GtkWidget *
nth_row (Win *win, int n)
{
  for (GtkWidget *row = gtk_widget_get_first_child (win->rows); row; row = gtk_widget_get_next_sibling (row))
    if (gtk_widget_get_visible (row) && n-- == 0)
      return row;
  return NULL;
}

static gboolean
start_later (gpointer window)
{
  Win *win = win_alive (window);

  if (win)
    apply_start (win);
  return G_SOURCE_REMOVE;
}

static void
apply_start (Win *win)
{
  const char *start = g_getenv ("GETIT_START");
  g_auto (GStrv) parts = start && *start ? g_strsplit (start, ":", 2) : NULL;
  const char *what = parts ? parts[0] : "", *arg = parts && parts[1] ? parts[1] : "";
  GtkWidget *row;

  if (!parts)
    return;
  if (g_str_equal (what, "tab"))
    {
      gt_tabs_set_selected (win->tabs, atoi (arg));
      on_tab_selected (win->tabs, atoi (arg), win);
    }
  else if (g_str_equal (what, "torrent") && (row = nth_row (win, atoi (arg))))
    show_torrent (win, gt_row_get_id (row), NULL);
  else if (g_str_equal (what, "select"))
    {
      g_auto (GStrv) ns = g_strsplit (arg, ",", -1);
      for (char **n = ns; *n; n++)
        if ((row = nth_row (win, atoi (*n))))
          {
            if (!win->selecting)
              row_long_press (row, gt_row_get_id (row), win);
            else
              row_activate (row, gt_row_get_id (row), win);
          }
    }
  else if (g_str_equal (what, "remove") && (row = nth_row (win, atoi (arg))))
    {
      const char *ids[] = { gt_row_get_id (row), NULL };
      ask_remove (win, g_variant_new_strv (ids, -1), win->window);
    }
  else if (g_str_equal (what, "sort"))
    on_sort (win->sort_button, win);
  else if (g_str_equal (what, "menu"))
    on_more (win->more_button, win);
  else if (g_str_equal (what, "magnet"))
    on_add_link (NULL, win);
  else if (g_str_equal (what, "status"))
    menu_status (win);
  else if (g_str_equal (what, "create"))
    menu_create (win);
  else if (g_str_equal (what, "settings"))
    {
      menu_settings (win);
      if (*arg)
        gt_settings_open_page (win->window, arg);
    }
}

/* ---- the list page -------------------------------------------------------------------------------------------- */

static GtkWidget *
list_page_new (Win *win)
{
  GtkWidget *body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *overlay = gtk_overlay_new (), *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *page = gt_ui_page_new (_("Getit"), FALSE, overlay, &win->bar);
  GtkWidget *button;

  button = gt_ui_fa_glyph (vibeos_top_bar_add_action (VIBEOS_TOP_BAR (win->bar), "gt-magnet-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  _("Add a magnet link or web address"), -1);
  gtk_widget_set_tooltip_text (button, _("Add a magnet link or web address"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_add_link), win);
  button = win->sort_button = gt_ui_fa_glyph (vibeos_top_bar_add_action (VIBEOS_TOP_BAR (win->bar),
                                                                              "gt-sort-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Sort"), -1);
  gtk_widget_set_tooltip_text (button, _("Sort"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_sort), win);
  button = win->more_button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (win->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_more), win);
  button = gt_ui_fa_glyph (vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (win->bar), "gt-play-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Resume"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_selection_resume), win);
  button = gt_ui_fa_glyph (vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (win->bar), "gt-pause-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Pause"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_selection_pause), win);
  button = gt_ui_fa_glyph (vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (win->bar), "gt-trash-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Remove"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_selection_remove), win);
  button = gt_ui_fa_glyph (vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (win->bar), "gt-select-all-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Select all"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_selection_all), win);
  g_signal_connect (win->bar, "selection-closed", G_CALLBACK (on_selection_closed), win);

  win->tabs = gt_tabs_new (FALSE, on_tab_selected, win);
  gt_tabs_append (win->tabs, _("All"));
  gt_tabs_append (win->tabs, _("Queued"));
  gt_tabs_append (win->tabs, _("Finished"));
  gtk_box_append (GTK_BOX (column), win->tabs);

  /* the whole session waiting: Wi-Fi only, the charger, the battery */
  win->banner = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (win->banner, "gt-banner");
  gtk_box_append (GTK_BOX (win->banner), gtk_image_new_from_icon_name ("gt-pause-symbolic"));
  win->banner_text = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (win->banner_text), TRUE);
  gtk_label_set_xalign (GTK_LABEL (win->banner_text), 0);
  gtk_box_append (GTK_BOX (win->banner), win->banner_text);
  gtk_widget_set_visible (win->banner, FALSE);
  gtk_box_append (GTK_BOX (column), win->banner);

  win->rows = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (win->rows, "gt-rows");
  win->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (win->scroll), win->rows);
  gtk_widget_set_vexpand (win->scroll, TRUE);
  gtk_box_append (GTK_BOX (column), win->scroll);
  win->empty = gt_ui_empty_state ("gt-empty-symbolic", _("No torrents yet"),
                                  _("Tap Add torrent to open a .torrent file, or the magnet at the top to add a "
                                    "magnet link or a web address."));
  gtk_box_append (GTK_BOX (column), win->empty);
  gtk_box_append (GTK_BOX (body), column);
  gtk_widget_set_vexpand (column, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), body);

  win->fab = gt_ui_fa_glyph (vibeos_extended_fab_new ("gt-add-symbolic", _("Add torrent")));
  gtk_widget_set_halign (win->fab, GTK_ALIGN_END);
  gtk_widget_set_valign (win->fab, GTK_ALIGN_END);
  gtk_widget_add_css_class (win->fab, "gt-fab");
  g_signal_connect (win->fab, "clicked", G_CALLBACK (on_fab), win);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), win->fab);
  return page;
}

/* ---- the window ----------------------------------------------------------------------------------------------- */

static void
push_page (GtkWidget *window, GtkWidget *page)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gt-win");
  GtkWidget *pane = vibeos_list_detail_get_detail_pane (VIBEOS_LIST_DETAIL (win->list_detail));
  GtkWidget *focus = gtk_root_get_focus (GTK_ROOT (window));

  /* from a torrent's page (beside the list on a tablet): deeper in its pane */
  (void) focus;
  if (g_object_get_data (G_OBJECT (page), "gt-in-detail") && vibeos_list_detail_has_detail (VIBEOS_LIST_DETAIL (win->list_detail)))
    vibeos_list_detail_push (VIBEOS_LIST_DETAIL (win->list_detail), page);
  else
    vibeos_page_stack_push (VIBEOS_PAGE_STACK (win->root_stack), page);
  (void) pane;
}

static void
pop_page (GtkWidget *window, GtkWidget *from)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gt-win");
  GtkWidget *pane = vibeos_list_detail_get_detail_pane (VIBEOS_LIST_DETAIL (win->list_detail));

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->root_stack)) > 1
      && !gtk_widget_is_ancestor (from, win->list_detail))
    vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->root_stack));
  else if (gtk_widget_is_ancestor (from, pane) || from == pane
           || gtk_widget_is_ancestor (from, GTK_WIDGET (vibeos_list_detail_get_detail_stack (
                VIBEOS_LIST_DETAIL (win->list_detail)))))
    vibeos_list_detail_back (VIBEOS_LIST_DETAIL (win->list_detail));
}

static gboolean
back (Win *win)
{
  if (win->selecting)
    {
      stop_selecting (win);
      return TRUE;
    }
  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->root_stack)) > 1)
    {
      vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->root_stack));
      return TRUE;
    }
  if (vibeos_list_detail_back (VIBEOS_LIST_DETAIL (win->list_detail)))
    return TRUE;
  if (win->tab != TAB_ALL)
    {
      gt_tabs_set_selected (win->tabs, TAB_ALL);
      on_tab_selected (win->tabs, TAB_ALL, win);
      return TRUE;
    }
  gtk_window_close (GTK_WINDOW (win->window));
  return TRUE;
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  return back (data);
}

static void
on_detail_closed (GtkWidget *ld, Win *win)
{
  GHashTableIter iter;
  gpointer key, value;

  g_clear_pointer (&win->current, g_free);
  g_hash_table_iter_init (&iter, win->by_id);
  while (g_hash_table_iter_next (&iter, &key, &value))
    gt_row_set_current (value, FALSE);
}

static void
apply_theme (GSettings *settings, const char *key, gpointer data)
{
  g_autofree char *theme = g_settings_get_string (settings, "theme");

  vibeos_theme_set_scheme (vibeos_theme_get_default (), g_str_equal (theme, "light") ? VIBEOS_SCHEME_LIGHT
                                                        : g_str_equal (theme, "dark") ? VIBEOS_SCHEME_DARK
                                                        : VIBEOS_SCHEME_SYSTEM);
}

static void
on_sort_changed (GSettings *settings, const char *key, Win *win)
{
  arrange (win);
}

static void
on_destroy (GtkWidget *window, Win *win)
{
  win->gone = TRUE;
  g_clear_handle_id (&win->poll_id, g_source_remove);
  g_signal_handlers_disconnect_by_data (gt_client_get_default (), win);
}

static void
win_free (gpointer data)
{
  Win *win = data;

  g_clear_handle_id (&win->poll_id, g_source_remove);
  g_signal_handlers_disconnect_by_data (gt_client_get_default (), win);
  g_signal_handlers_disconnect_by_data (win->settings, win);
  g_clear_object (&win->settings);
  g_hash_table_unref (win->by_id);
  g_hash_table_unref (win->selected);
  g_free (win->current);
  g_free (win->pending_show);
  g_free (win);
}

GtkWidget *
gt_window_new (GtkApplication *app)
{
  Win *win = g_new0 (Win, 1);
  GtkWidget *window = vibeos_window_new (app), *content = gtk_overlay_new ();
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkShortcutAction *action;

  win->window = window;
  win->settings = g_settings_new ("vibeos.Getit");
  win->by_id = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  win->selected = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_object_set_data_full (G_OBJECT (window), "gt-win", win, win_free);
  g_object_set_data (G_OBJECT (window), "gt-push", push_page);
  g_object_set_data (G_OBJECT (window), "gt-pop", pop_page);
  gtk_window_set_title (GTK_WINDOW (window), _("Getit"));
  gtk_widget_add_css_class (window, "gt-window");
  win->layout = vibeos_layout_get_for_window (GTK_WINDOW (window));

  win->list_page = list_page_new (win);
  win->list_detail = vibeos_list_detail_new ();
  vibeos_list_detail_set_list (VIBEOS_LIST_DETAIL (win->list_detail), win->list_page);
  /* in a scrolled window, which can be as narrow as anything: VibeosListDetail lays the placeholder out at no width
   * when it shows one pane */
  GtkWidget *placeholder = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (placeholder), GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (placeholder),
                                 gt_ui_empty_state ("gt-magnet-symbolic", _("No torrent chosen"),
                                                    _("Tap a torrent to see its details, files, trackers and peers "
                                                      "here.")));
  vibeos_list_detail_set_placeholder (VIBEOS_LIST_DETAIL (win->list_detail), placeholder);
  g_signal_connect (win->list_detail, "detail-closed", G_CALLBACK (on_detail_closed), win);
  win->root_stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_backdrop (VIBEOS_PAGE_STACK (win->root_stack), VIBEOS_SURFACE);
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (win->root_stack), win->list_detail);
  gtk_overlay_set_child (GTK_OVERLAY (content), win->root_stack);
  win->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (content), win->snackbar);
  g_object_set_data (G_OBJECT (window), "gt-snackbar", win->snackbar);
  vibeos_window_set_content (GTK_WINDOW (window), content);

  action = gtk_callback_action_new (on_back_key, win, NULL);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), action));
  gtk_widget_add_controller (window, shortcuts);

  g_signal_connect (win->settings, "changed::theme", G_CALLBACK (apply_theme), NULL);
  g_signal_connect (win->settings, "changed::sort", G_CALLBACK (on_sort_changed), win);
  apply_theme (win->settings, "theme", NULL);
  g_signal_connect (gt_client_get_default (), "changed", G_CALLBACK (on_changed), win);
  g_signal_connect (gt_client_get_default (), "error", G_CALLBACK (on_error), win);
  g_signal_connect (window, "destroy", G_CALLBACK (on_destroy), win);
  win->poll_id = g_timeout_add_seconds (1, on_poll, win);
  show_selection (win);
  arrange (win);
  refresh (win);
  return window;
}

void
gt_window_show_torrent (GtkWidget *window, const char *id)
{
  Win *win = g_object_get_data (G_OBJECT (window), "gt-win");

  if (g_hash_table_contains (win->by_id, id))
    show_torrent (win, id, NULL);
  else
    {
      g_free (win->pending_show);
      win->pending_show = g_strdup (id);
      refresh (win);
    }
}

void
gt_window_open_uri (GtkWidget *window, const char *uri)
{
  gt_add_open_uri (window, uri);
}
