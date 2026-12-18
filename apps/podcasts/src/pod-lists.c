/* pod-lists: see pod-lists.h */
#include "pod-lists.h"
#include "pod-actions.h"
#include "pod-download.h"
#include "pod-player.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-widgets.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <stdlib.h>
#include <string.h>
#include <vibeos.h>

/* the lists More opens keep PodListKind's numbers; the tabs' and the search's follow */
typedef enum {
  KIND_EPISODES = POD_LIST_EPISODES,
  KIND_DOWNLOADS = POD_LIST_DOWNLOADS,
  KIND_HISTORY = POD_LIST_HISTORY,
  KIND_FAVORITES = POD_LIST_FAVORITES,
  KIND_QUEUE,
  KIND_INBOX,
  KIND_SEARCH,
} Kind;

/* the selection's actions besides PodBatch's */
enum { ACT_TOP = 100, ACT_BOTTOM };

#define SEARCH_DELAY_MS 250
#define SEARCH_LIMIT    300
/* how close to the list's top or bottom a dragged row scrolls it, and how fast at most (dp, dp a frame) */
#define DRAG_EDGE       64
#define DRAG_SPEED      16

typedef struct _List List;

/* a list item: the episode's row (and, in Downloads, the delete button beside it and the failure under it), or the
 * search's podcasts over the episodes */
typedef struct {
  List       *list;
  GtkWidget  *outer, *box, *line, *row, *del, *error, *header;
  PodEpisode *episode;
  gulong      changed;
} Cell;

typedef struct {
  List *list;
  int   act;
} Act;

struct _List {
  Kind        kind;
  GtkWidget  *page, *bar, *info, *filter_line, *filter_label, *stack, *scroll, *view, *empty, *layer;
  GListStore *store;
  GPtrArray  *cells;
  GHashTable *selected;         /* the episodes checked, each its own key, referenced */
  gboolean    selecting, dirty, own_filter;
  guint       reload_idle;
  guint       filter;           /* Episodes' */
  int         sort;             /* Episodes', Favorites' and Downloads' (the store's meta), PodSort */
  GtkWidget  *dialog;           /* weak: the dialog this page has open */
  Act         acts[16];
  guint       n_acts;
  /* the search */
  GtkWidget  *entry, *clear, *header;
  GObject    *marker;           /* the list item that shows the podcasts found */
  char       *text;
  guint       search_timeout;
  /* a queue row dragged by its handle */
  PodEpisode *dragging;
  GtkWidget  *ghost, *indicator;
  double      drag_row_x, drag_row_y, drag_start_y, drag_y;
  int         drop;
  guint       drag_tick, move_idle;
};

static void reload (List *list);
static void schedule_reload (List *list);
static void leave_selection (List *list);
static void drag_finish (List *list, gboolean drop);
static void update_cells (List *list);

static PodStore *
store (void)
{
  return pod_store_get_default ();
}

/* ---- sorts and filters ------------------------------------------------------------------------------------------- */

typedef struct {
  const char *label;
  PodSort     sort;
} Sort;

/* the lists': none of them random, which would reshuffle at every change of the store */
static const Sort list_sorts[] = {
  { N_("Newest first"), POD_SORT_DATE_NEW },
  { N_("Oldest first"), POD_SORT_DATE_OLD },
  { N_("Title, A to Z"), POD_SORT_TITLE_AZ },
  { N_("Title, Z to A"), POD_SORT_TITLE_ZA },
  { N_("Shortest first"), POD_SORT_DURATION_SHORT },
  { N_("Longest first"), POD_SORT_DURATION_LONG },
  { N_("By podcast"), POD_SORT_PODCAST },
};

/* the queue's, sorted once (or kept so) */
static const Sort queue_sorts[] = {
  { N_("Newest first"), POD_SORT_DATE_NEW },
  { N_("Oldest first"), POD_SORT_DATE_OLD },
  { N_("Title, A to Z"), POD_SORT_TITLE_AZ },
  { N_("Title, Z to A"), POD_SORT_TITLE_ZA },
  { N_("Shortest first"), POD_SORT_DURATION_SHORT },
  { N_("Longest first"), POD_SORT_DURATION_LONG },
  { N_("By podcast"), POD_SORT_PODCAST },
  { N_("Random"), POD_SORT_RANDOM },
  { N_("Smart shuffle"), POD_SORT_SMART_SHUFFLE },
};

/* the downloads': the running and failed ones stay on top */
static const Sort download_sorts[] = {
  { N_("Newest first"), POD_SORT_DATE_NEW },
  { N_("Oldest first"), POD_SORT_DATE_OLD },
  { N_("Title, A to Z"), POD_SORT_TITLE_AZ },
  { N_("Largest first"), POD_SORT_SIZE_LARGE },
  { N_("Shortest first"), POD_SORT_DURATION_SHORT },
  { N_("Longest first"), POD_SORT_DURATION_LONG },
};

/* Episodes' filter, in pairs of opposites: one of a pair checked unchecks the other */
static const struct {
  const char *label;
  guint       bit, opposite;
} filters[] = {
  { N_("Unplayed"), POD_FILTER_UNPLAYED, POD_FILTER_PLAYED },
  { N_("Played"), POD_FILTER_PLAYED, POD_FILTER_UNPLAYED },
  { N_("In progress"), POD_FILTER_PAUSED, 0 },
  { N_("New"), POD_FILTER_NEW, 0 },
  { N_("Downloaded"), POD_FILTER_DOWNLOADED, POD_FILTER_NOT_DOWNLOADED },
  { N_("Not downloaded"), POD_FILTER_NOT_DOWNLOADED, POD_FILTER_DOWNLOADED },
  { N_("In the queue"), POD_FILTER_QUEUED, POD_FILTER_NOT_QUEUED },
  { N_("Not in the queue"), POD_FILTER_NOT_QUEUED, POD_FILTER_QUEUED },
  { N_("Favorites"), POD_FILTER_FAVORITE, 0 },
};

/* the sort a list keeps in the store's meta (the schema has keys for the queue's and the inbox's only) */
static const char *
sort_key (Kind kind)
{
  switch (kind)
    {
    case KIND_EPISODES:
      return "episodes-sort";
    case KIND_FAVORITES:
      return "favorites-sort";
    case KIND_DOWNLOADS:
      return "downloads-sort";
    default:
      return NULL;
    }
}

static PodSort
read_sort (Kind kind)
{
  g_autofree char *value = sort_key (kind) ? pod_store_get_meta (store (), sort_key (kind)) : NULL;

  return value && *value ? (PodSort) atoi (value) : POD_SORT_DATE_NEW;
}

static void
write_sort (Kind kind, PodSort sort)
{
  g_autofree char *value = g_strdup_printf ("%d", sort);

  if (sort_key (kind))
    pod_store_set_meta (store (), sort_key (kind), value);
}

static int
compare_downloads (gconstpointer a, gconstpointer b, gpointer data)
{
  PodEpisode *x = *(PodEpisode **) a, *y = *(PodEpisode **) b;
  PodSort sort = GPOINTER_TO_INT (data);
  gint64 d = 0;

  switch (sort)
    {
    case POD_SORT_DATE_OLD:
      d = x->pub_date - y->pub_date;
      break;
    case POD_SORT_TITLE_AZ:
      return g_utf8_collate (x->title ? x->title : "", y->title ? y->title : "");
    case POD_SORT_SIZE_LARGE:
      d = MAX (y->downloaded, y->size) - MAX (x->downloaded, x->size);
      break;
    case POD_SORT_DURATION_SHORT:
      d = x->duration_ms - y->duration_ms;
      break;
    case POD_SORT_DURATION_LONG:
      d = y->duration_ms - x->duration_ms;
      break;
    default:
      d = y->pub_date - x->pub_date;
      break;
    }
  return d < 0 ? -1 : d > 0 ? 1 : 0;
}

/* ---- the items --------------------------------------------------------------------------------------------------- */

static GPtrArray *
query (List *list)
{
  PodQuery q = { 0 };
  GPtrArray *episodes;

  switch (list->kind)
    {
    case KIND_QUEUE:
      return pod_store_queue (store ());
    case KIND_INBOX:
      q.filter = POD_FILTER_NEW;
      q.sort = g_settings_get_int (pod_settings (), "inbox-sort");
      break;
    case KIND_EPISODES:
      q.filter = list->filter;
      q.sort = list->sort;
      break;
    case KIND_FAVORITES:
      q.filter = POD_FILTER_FAVORITE;
      q.sort = list->sort;
      break;
    case KIND_HISTORY:
      q.history = TRUE;
      break;
    case KIND_DOWNLOADS:
      q.downloads = TRUE;
      break;
    case KIND_SEARCH:
      if (!list->text || !*list->text)
        return g_ptr_array_new_with_free_func (g_object_unref);
      q.search = list->text;
      q.sort = POD_SORT_DATE_NEW;
      q.limit = SEARCH_LIMIT;
      break;
    }
  episodes = pod_store_episodes (store (), &q);
  if (list->kind == KIND_DOWNLOADS)
    {
      guint done = 0;

      /* the store gives the running and failed ones first: the downloaded ones after them take the sort */
      while (done < episodes->len && ((PodEpisode *) episodes->pdata[done])->download != POD_DOWNLOAD_DONE)
        done++;
      if (episodes->len - done > 1)
        {
          g_autoptr (GPtrArray) downloaded = g_ptr_array_new ();

          for (guint i = done; i < episodes->len; i++)
            g_ptr_array_add (downloaded, episodes->pdata[i]);
          g_ptr_array_sort_with_data (downloaded, compare_downloads, GINT_TO_POINTER (list->sort));
          for (guint i = 0; i < downloaded->len; i++)
            episodes->pdata[done + i] = downloaded->pdata[i];
        }
    }
  return episodes;
}

/* the store's items made `items`, changing only the run between what stayed at both ends, so that the rows there
 * stay as they are, and so does the scroll */
static void
set_items (List *list, GPtrArray *items)
{
  GListModel *model = G_LIST_MODEL (list->store);
  guint old_n = g_list_model_get_n_items (model), new_n = items->len, start = 0, end = 0;

  while (start < old_n && start < new_n)
    {
      g_autoptr (GObject) item = g_list_model_get_item (model, start);

      if (item != items->pdata[start])
        break;
      start++;
    }
  while (end < old_n - start && end < new_n - start)
    {
      g_autoptr (GObject) item = g_list_model_get_item (model, old_n - 1 - end);

      if (item != items->pdata[new_n - 1 - end])
        break;
      end++;
    }
  if (start == old_n && start == new_n)
    return;
  g_list_store_splice (list->store, start, old_n - start - end, items->pdata + start, new_n - start - end);
}

/* the episodes listed, in order (the search's podcasts left out) */
static GPtrArray *
episodes_of (List *list, gboolean selected_only)
{
  GListModel *model = G_LIST_MODEL (list->store);
  GPtrArray *out = g_ptr_array_new_with_free_func (g_object_unref);
  guint n = g_list_model_get_n_items (model);

  for (guint i = 0; i < n; i++)
    {
      GObject *item = g_list_model_get_item (model, i);

      if (POD_IS_EPISODE (item) && (!selected_only || g_hash_table_contains (list->selected, item)))
        g_ptr_array_add (out, item);
      else
        g_object_unref (item);
    }
  return out;
}

/* ---- the line over the list -------------------------------------------------------------------------------------- */

static void
update_info (List *list)
{
  g_autofree char *text = NULL;

  if (!list->info)
    return;
  if (list->kind == KIND_QUEUE)
    {
      g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);
      double speed = pod_player_get_speed (pod_player_get_default ());
      gint64 left = 0;
      g_autofree char *time = NULL;

      for (guint i = 0; i < episodes->len; i++)
        {
          PodEpisode *e = episodes->pdata[i];

          left += MAX (e->duration_ms - e->position_ms, 0);
        }
      /* at the speed it plays at */
      left = (gint64) (left / (speed > 0 ? speed : 1.0));
      time = left >= 60000 ? pod_format_duration (left) : g_strdup (_("0 min"));
      /* TRANSLATORS: the queue's line: "4 episodes • 2 hr 5 min left" */
      text = g_strdup_printf (g_dngettext (NULL, "%u episode • %s left", "%u episodes • %s left", episodes->len),
                              episodes->len, time);
    }
  else if (list->kind == KIND_DOWNLOADS)
    {
      g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);
      gint64 bytes = 0;
      guint done = 0;

      for (guint i = 0; i < episodes->len; i++)
        {
          PodEpisode *e = episodes->pdata[i];

          if (pod_episode_is_downloaded (e))
            {
              bytes += e->downloaded > 0 ? e->downloaded : e->size;
              done++;
            }
        }
      if (bytes > 0)
        {
          g_autofree char *size = pod_format_size (bytes);

          /* TRANSLATORS: the downloads' line: "12 episodes • 1.2 GB" */
          text = g_strdup_printf (g_dngettext (NULL, "%u episode • %s", "%u episodes • %s", done), done, size);
        }
      else
        text = g_strdup_printf (g_dngettext (NULL, "%u episode", "%u episodes", done), done);
    }
  gtk_label_set_text (GTK_LABEL (list->info), text ? text : "");
}

static void
update_filter_line (List *list)
{
  g_autoptr (GString) names = g_string_new (NULL);

  if (!list->filter_line)
    return;
  for (guint i = 0; i < G_N_ELEMENTS (filters); i++)
    if (list->filter & filters[i].bit)
      g_string_append_printf (names, "%s%s", names->len ? ", " : "", _(filters[i].label));
  if (names->len)
    {
      /* TRANSLATORS: over Episodes when a filter is set: "Filtered: Unplayed, Downloaded" */
      g_autofree char *text = g_strdup_printf (_("Filtered: %s"), names->str);

      gtk_label_set_text (GTK_LABEL (list->filter_label), text);
    }
  gtk_widget_set_visible (list->filter_line, names->len > 0);
}

/* the empty list's message, as the original has one per list */
static void
update_empty (List *list)
{
  const char *icon = "pod-episodes-symbolic", *title = "", *text = "";
  gboolean empty = g_list_model_get_n_items (G_LIST_MODEL (list->store)) == 0;
  GtkWidget *message;

  if (!empty)
    {
      gtk_stack_set_visible_child (GTK_STACK (list->stack), list->scroll);
      return;
    }
  switch (list->kind)
    {
    case KIND_QUEUE:
      icon = "pod-queue-symbolic";
      title = _("No episodes in the queue");
      text = _("Episodes you add to the queue wait here, in the order you want to hear them. Downloaded episodes "
               "join it by themselves.");
      break;
    case KIND_INBOX:
      icon = "pod-inbox-symbolic";
      title = _("The inbox is empty");
      text = _("New episodes of your podcasts arrive here, for you to keep for later or set aside.");
      break;
    case KIND_EPISODES:
      title = list->filter ? _("No episodes match the filter") : _("No episodes");
      text = list->filter ? _("Clear the filter to see every episode.")
                          : _("The episodes of the podcasts you add are listed here, the newest first.");
      break;
    case KIND_DOWNLOADS:
      icon = "pod-download-symbolic";
      title = _("No downloads");
      text = _("Episodes you download are kept here, to play without a connection.");
      break;
    case KIND_HISTORY:
      icon = "pod-history-symbolic";
      title = _("Nothing played yet");
      text = _("The episodes you listen to are listed here, the latest first.");
      break;
    case KIND_FAVORITES:
      icon = "pod-star-symbolic";
      title = _("No favorites");
      text = _("Star an episode from its page or its menu to keep it here.");
      break;
    case KIND_SEARCH:
      icon = "pod-search-symbolic";
      if (list->text && *list->text)
        {
          title = _("Nothing found");
          text = _("No podcast or episode has these words. Try fewer or other ones.");
        }
      else
        {
          title = _("Search your podcasts");
          text = _("Find podcasts and episodes by the words in their titles and show notes.");
        }
      break;
    }
  /* scrolled, so that it never makes the window taller than a phone on its side with the mini player shown */
  message = pod_scroll_new (pod_empty_new (icon, title, text));
  if (list->empty)
    gtk_stack_remove (GTK_STACK (list->stack), list->empty);
  list->empty = message;
  gtk_stack_add_child (GTK_STACK (list->stack), message);
  gtk_stack_set_visible_child (GTK_STACK (list->stack), message);
}

/* ---- the search's podcasts --------------------------------------------------------------------------------------- */

static void
on_feed_card_clicked (GtkWidget *card, gpointer data)
{
  PodFeed *feed = g_object_get_data (G_OBJECT (card), "pod-feed");

  pod_window_open_feed (card, feed->id);
}

GtkWidget *
pod_feed_card_new (PodFeed *feed, int size)
{
  const char *name = pod_feed_get_title (feed);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6), *cover = pod_cover_new (size), *title, *card;

  pod_cover_set (POD_COVER (cover), feed->image, name);
  gtk_box_append (GTK_BOX (box), cover);
  title = gtk_label_new (name);
  gtk_widget_add_css_class (title, "pod-tile-title");
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (title), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  /* as wide as the cover, however long the name: a card never grows with the room the row has */
  gtk_label_set_max_width_chars (GTK_LABEL (title), 1);
  gtk_box_append (GTK_BOX (box), title);
  gtk_widget_set_size_request (box, size, -1);
  card = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (card), VIBEOS_RIPPLE_BOUNDED, 12);
  gtk_widget_add_css_class (card, "pod-feed-card");
  gtk_widget_set_valign (card, GTK_ALIGN_START);
  gtk_accessible_update_property (GTK_ACCESSIBLE (card), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  g_object_set_data_full (G_OBJECT (card), "pod-feed", g_object_ref (feed), g_object_unref);
  g_signal_connect (card, "clicked", G_CALLBACK (on_feed_card_clicked), NULL);
  return card;
}

static gboolean
matches (const char *haystack, const char *needle)
{
  g_autofree char *h = NULL;

  if (!haystack)
    return FALSE;
  h = g_utf8_casefold (haystack, -1);
  return strstr (h, needle) != NULL;
}

/* the podcasts whose title or author has the text: a row of covers over the episodes; FALSE for none */
static gboolean
fill_header (List *list, gboolean any_episodes)
{
  g_autoptr (GPtrArray) feeds = pod_store_feeds (store (), 0);
  g_autofree char *needle = g_utf8_casefold (list->text ? list->text : "", -1);
  GtkWidget *strip, *row, *label, *child;
  guint found = 0;

  while ((child = gtk_widget_get_first_child (list->header)))
    gtk_box_remove (GTK_BOX (list->header), child);
  if (!*needle)
    return FALSE;
  row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (row, "pod-search-podcasts");
  for (guint i = 0; i < feeds->len; i++)
    {
      PodFeed *feed = feeds->pdata[i];
      if (!matches (pod_feed_get_title (feed), needle) && !matches (feed->author, needle))
        continue;
      gtk_box_append (GTK_BOX (row), pod_feed_card_new (feed, 96));
      found++;
    }
  if (!found)
    {
      g_object_ref_sink (row);
      g_object_unref (row);
      return FALSE;
    }
  label = gtk_label_new (_("Podcasts"));
  gtk_widget_add_css_class (label, "pod-section-header");
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_box_append (GTK_BOX (list->header), label);
  strip = spongy_scroll_view_new ();
  gtk_orientable_set_orientation (GTK_ORIENTABLE (strip), GTK_ORIENTATION_HORIZONTAL);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (strip), row);
  gtk_box_append (GTK_BOX (list->header), strip);
  if (any_episodes)
    {
      label = gtk_label_new (_("Episodes"));
      gtk_widget_add_css_class (label, "pod-section-header");
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_box_append (GTK_BOX (list->header), label);
    }
  return TRUE;
}

/* ---- loading ----------------------------------------------------------------------------------------------------- */

static void
prune_selection (List *list)
{
  GHashTableIter iter;
  gpointer key;
  g_autoptr (GHashTable) present = g_hash_table_new (g_direct_hash, g_direct_equal);
  g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);

  if (!list->selecting)
    return;
  for (guint i = 0; i < episodes->len; i++)
    g_hash_table_add (present, episodes->pdata[i]);
  g_hash_table_iter_init (&iter, list->selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    if (!g_hash_table_contains (present, key))
      g_hash_table_iter_remove (&iter);
}

static void update_selection_title (List *list);

static void
reload (List *list)
{
  g_autoptr (GPtrArray) items = query (list);

  list->dirty = FALSE;
  g_clear_handle_id (&list->reload_idle, g_source_remove);
  if (list->kind == KIND_SEARCH && fill_header (list, items->len > 0))
    g_ptr_array_insert (items, 0, g_object_ref (list->marker));
  set_items (list, items);
  prune_selection (list);
  if (list->selecting)
    update_selection_title (list);
  update_info (list);
  update_filter_line (list);
  update_empty (list);
}

static gboolean
reload_now (gpointer data)
{
  List *list = data;

  list->reload_idle = 0;
  reload (list);
  return G_SOURCE_REMOVE;
}

/* after the store's change, once; for a page not showing, once it shows again */
static void
schedule_reload (List *list)
{
  if (!gtk_widget_get_mapped (list->page))
    {
      list->dirty = TRUE;
      return;
    }
  if (!list->reload_idle)
    list->reload_idle = g_idle_add (reload_now, list);
}

static void
on_store_changed (PodStore *s, List *list)
{
  schedule_reload (list);
}

static void
on_mapped (GtkWidget *page, List *list)
{
  if (list->dirty)
    reload (list);
}

static void
on_position (PodPlayer *player, gint64 ms, List *list)
{
  if (gtk_widget_get_mapped (list->page))
    update_info (list);
}

/* ---- selection mode ---------------------------------------------------------------------------------------------- */

static void
update_selection_title (List *list)
{
  guint n = g_hash_table_size (list->selected);
  /* TRANSLATORS: selection mode's title: "3 selected" */
  g_autofree char *title = g_strdup_printf (g_dngettext (NULL, "%u selected", "%u selected", n), n);

  vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (list->bar), title);
}

static void
enter_selection (List *list, PodEpisode *first)
{
  if (list->kind == KIND_SEARCH)
    return;
  list->selecting = TRUE;
  if (first)
    g_hash_table_add (list->selected, g_object_ref (first));
  update_selection_title (list);
  update_cells (list);
}

static void
leave_selection (List *list)
{
  if (!list->selecting)
    return;
  list->selecting = FALSE;
  g_hash_table_remove_all (list->selected);
  vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (list->bar), NULL);
  update_cells (list);
}

static void
toggle_selected (List *list, PodEpisode *episode)
{
  if (!g_hash_table_remove (list->selected, episode))
    g_hash_table_add (list->selected, g_object_ref (episode));
  update_selection_title (list);
  update_cells (list);
}

static void
on_selection_closed (VibeosTopBar *bar, List *list)
{
  leave_selection (list);
}

static void
on_select_all (GtkWidget *button, List *list)
{
  g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);
  gboolean all = g_hash_table_size (list->selected) == episodes->len;

  /* all checked already: none */
  g_hash_table_remove_all (list->selected);
  if (!all)
    for (guint i = 0; i < episodes->len; i++)
      g_hash_table_add (list->selected, g_object_ref (episodes->pdata[i]));
  update_selection_title (list);
  update_cells (list);
}

/* Back (Escape, Alt+Left, the Back key) leaves selection mode first, before the window goes back */
static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  List *list = data;

  if (!list->selecting || !gtk_widget_get_mapped (list->page))
    return FALSE;
  leave_selection (list);
  return TRUE;
}

/* ---- dialogs ----------------------------------------------------------------------------------------------------- */

static void
present (List *list, VibeosDialog *dialog)
{
  g_set_weak_pointer (&list->dialog, GTK_WIDGET (dialog));
  vibeos_dialog_present (dialog, list->page);
}

/* the page gone from sight (another tab, a page over it): its dialog goes too */
static void
on_unmapped (GtkWidget *page, List *list)
{
  if (list->dialog)
    vibeos_dialog_respond (VIBEOS_DIALOG (list->dialog), VIBEOS_RESPONSE_CANCEL);
  /* a row being dragged goes back where it was; selection mode ends with the page out of sight, as the original's
   * does when another screen comes */
  if (list->dragging)
    drag_finish (list, FALSE);
  if (list->selecting)
    leave_selection (list);
}

typedef void (*AskFunc) (List *list);

typedef struct {
  List   *list;
  AskFunc func;
} Ask;

static void
on_asked (VibeosDialog *dialog, int response, Ask *ask)
{
  if (response == VIBEOS_RESPONSE_OK)
    ask->func (ask->list);
  g_free (ask);
}

/* asked first: `yes` runs `func` */
static void
ask (List *list, const char *title, const char *message, const char *yes, AskFunc func)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  Ask *a = g_new0 (Ask, 1);

  a->list = list;
  a->func = func;
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, yes, VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_asked), a);
  present (list, dialog);
}

/* a choice of sorts: the chosen one checked, a tap on another chooses it and closes the dialog; the queue's has
 * "Keep sorted" under them */
typedef struct {
  List         *list;
  const Sort   *sorts;
  guint         n;
  GtkWidget    *keep;
} Choose;

static void
on_sort_chosen (VibeosPressable *row, Choose *c)
{
  List *list = c->list;
  PodSort sort = c->sorts[GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "pod-index"))].sort;
  GtkWidget *dialog = gtk_widget_get_ancestor (GTK_WIDGET (row), VIBEOS_TYPE_DIALOG);

  switch (list->kind)
    {
    case KIND_QUEUE:
      pod_store_queue_sort (store (), sort);
      g_settings_set_int (pod_settings (), "queue-keep-sorted",
                          vibeos_switch_get_active (VIBEOS_SWITCH (c->keep)) ? (int) sort : -1);
      break;
    case KIND_INBOX:
      g_settings_set_int (pod_settings (), "inbox-sort", sort);
      break;
    default:
      list->sort = sort;
      write_sort (list->kind, sort);
      reload (list);
      break;
    }
  if (dialog)
    vibeos_dialog_respond (VIBEOS_DIALOG (dialog), VIBEOS_RESPONSE_OK);
}

static void
on_sort_closed (VibeosDialog *dialog, int response, Choose *c)
{
  /* "Keep sorted" turned off without a new sort chosen */
  if (c->keep && !vibeos_switch_get_active (VIBEOS_SWITCH (c->keep)))
    g_settings_set_int (pod_settings (), "queue-keep-sorted", -1);
  g_free (c);
}

static GtkWidget *
choice_row (const char *label, gboolean chosen)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *text = gtk_label_new (label), *mark = gtk_image_new_from_icon_name ("pod-check-symbolic"), *row;

  gtk_label_set_xalign (GTK_LABEL (text), 0);
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (box), text);
  gtk_widget_set_opacity (mark, chosen ? 1 : 0);
  gtk_box_append (GTK_BOX (box), mark);
  row = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_widget_add_css_class (row, "pod-choice");
  if (chosen)
    {
      gtk_widget_add_css_class (row, "pod-chosen");
      gtk_accessible_update_state (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_STATE_SELECTED, TRUE, -1);
    }
  return row;
}

static void
sort_dialog (List *list)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Sort"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  Choose *c = g_new0 (Choose, 1);
  int current;

  c->list = list;
  switch (list->kind)
    {
    case KIND_QUEUE:
      c->sorts = queue_sorts, c->n = G_N_ELEMENTS (queue_sorts);
      current = g_settings_get_int (pod_settings (), "queue-keep-sorted");
      break;
    case KIND_INBOX:
      c->sorts = list_sorts, c->n = 2;
      current = g_settings_get_int (pod_settings (), "inbox-sort");
      break;
    case KIND_DOWNLOADS:
      c->sorts = download_sorts, c->n = G_N_ELEMENTS (download_sorts);
      current = list->sort;
      break;
    default:
      c->sorts = list_sorts, c->n = G_N_ELEMENTS (list_sorts);
      current = list->sort;
      break;
    }
  for (guint i = 0; i < c->n; i++)
    {
      GtkWidget *row = choice_row (_(c->sorts[i].label), (int) c->sorts[i].sort == current);

      g_object_set_data (G_OBJECT (row), "pod-index", GINT_TO_POINTER (i));
      g_signal_connect (row, "clicked", G_CALLBACK (on_sort_chosen), c);
      gtk_box_append (GTK_BOX (box), row);
    }
  if (list->kind == KIND_QUEUE)
    {
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12), *label = gtk_label_new (_("Keep sorted"));
      GtkWidget *hint = gtk_label_new (_("Episodes added later take their place in the order"));
      GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);

      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_label_set_xalign (GTK_LABEL (hint), 0);
      gtk_label_set_wrap (GTK_LABEL (hint), TRUE);
      gtk_widget_add_css_class (hint, "pod-caption");
      gtk_box_append (GTK_BOX (text), label);
      gtk_box_append (GTK_BOX (text), hint);
      gtk_widget_set_hexpand (text, TRUE);
      gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (row), text);
      c->keep = vibeos_switch_new ();
      vibeos_switch_set_active (VIBEOS_SWITCH (c->keep), current >= 0);
      gtk_accessible_update_property (GTK_ACCESSIBLE (c->keep), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Keep sorted"), -1);
      gtk_widget_set_valign (c->keep, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (row), c->keep);
      gtk_widget_add_css_class (row, "pod-choice-switch");
      gtk_box_append (GTK_BOX (box), row);
    }
  gtk_widget_add_css_class (box, "pod-choices");
  vibeos_dialog_set_content (dialog, box);
  vibeos_dialog_add_button (dialog, _("Close"), VIBEOS_RESPONSE_CANCEL);
  g_signal_connect (dialog, "response", G_CALLBACK (on_sort_closed), c);
  present (list, dialog);
}

/* Episodes' filter: chips in pairs, applied as they are tapped */
static void
set_filter (List *list, guint filter)
{
  list->filter = filter;
  if (!list->own_filter)
    g_settings_set_uint (pod_settings (), "episodes-filter", filter);
  reload (list);
}

static void
on_chip_toggled (GtkToggleButton *chip, List *list)
{
  guint i = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "pod-index"));
  guint filter = list->filter;
  GtkWidget *box = gtk_widget_get_ancestor (GTK_WIDGET (chip), GTK_TYPE_BOX);

  if (gtk_toggle_button_get_active (chip))
    filter = (filter | filters[i].bit) & ~filters[i].opposite;
  else
    filter &= ~filters[i].bit;
  /* the opposite chip, unchecked; every chip's look */
  for (GtkWidget *row = gtk_widget_get_first_child (gtk_widget_get_parent (box)); row;
       row = gtk_widget_get_next_sibling (row))
    for (GtkWidget *other = gtk_widget_get_first_child (row); other; other = gtk_widget_get_next_sibling (other))
      {
        guint j = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (other), "pod-index"));
        gboolean on = (filter & filters[j].bit) != 0;

        g_signal_handlers_block_by_func (other, on_chip_toggled, list);
        gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (other), on);
        g_signal_handlers_unblock_by_func (other, on_chip_toggled, list);
        if (on)
          gtk_widget_add_css_class (other, "pod-selected");
        else
          gtk_widget_remove_css_class (other, "pod-selected");
      }
  set_filter (list, filter);
}

static void
on_filter_answer (VibeosDialog *dialog, int response, List *list)
{
  if (response == 2)
    set_filter (list, 0);
}

static void
filter_dialog (List *list)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Filter episodes"));
  GtkWidget *rows = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8), *row = NULL;

  for (guint i = 0; i < G_N_ELEMENTS (filters); i++)
    {
      GtkWidget *chip = pod_chip_new (_(filters[i].label));
      gboolean on = (list->filter & filters[i].bit) != 0;

      /* a pair on a row, the ones without an opposite two to a row too */
      if (!row || (i % 2 == 0 && i != 3) || i == 4)
        {
          row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
          gtk_box_append (GTK_BOX (rows), row);
        }
      g_object_set_data (G_OBJECT (chip), "pod-index", GUINT_TO_POINTER (i));
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chip), on);
      if (on)
        gtk_widget_add_css_class (chip, "pod-selected");
      g_signal_connect (chip, "toggled", G_CALLBACK (on_chip_toggled), list);
      gtk_box_append (GTK_BOX (row), chip);
    }
  gtk_widget_add_css_class (rows, "pod-filter-chips");
  vibeos_dialog_set_content (dialog, rows);
  vibeos_dialog_add_button (dialog, _("Clear"), 2);
  vibeos_dialog_add_button (dialog, _("Done"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_filter_answer), list);
  present (list, dialog);
}

/* ---- the pages' actions ------------------------------------------------------------------------------------------ */

static void
do_clear_queue (List *list)
{
  pod_store_queue_clear (store ());
  pod_window_toast (list->page, _("Queue cleared"));
}

static void
do_clear_inbox (List *list)
{
  pod_store_clear_inbox (store (), 0);
  pod_window_toast (list->page, _("Inbox emptied"));
}

static void
do_clear_history (List *list)
{
  pod_store_clear_history (store ());
  pod_window_toast (list->page, _("History cleared"));
}

static void
do_mark_all_played (List *list)
{
  g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);
  g_autoptr (GPtrArray) unplayed = g_ptr_array_new ();

  for (guint i = 0; i < episodes->len; i++)
    if (((PodEpisode *) episodes->pdata[i])->state != POD_STATE_PLAYED)
      g_ptr_array_add (unplayed, episodes->pdata[i]);
  pod_action_batch (list->page, unplayed, POD_BATCH_PLAYED);
}

static void
do_delete_played (List *list)
{
  g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);
  g_autoptr (GPtrArray) played = g_ptr_array_new ();

  for (guint i = 0; i < episodes->len; i++)
    {
      PodEpisode *e = episodes->pdata[i];

      if (e->state == POD_STATE_PLAYED && pod_episode_is_downloaded (e))
        g_ptr_array_add (played, e);
    }
  if (played->len)
    pod_action_batch (list->page, played, POD_BATCH_DELETE);
  else
    pod_window_toast (list->page, _("No played episodes are downloaded"));
}

static void
menu_select (gpointer data)
{
  List *list = data;

  enter_selection (list, NULL);
}

static void
menu_sort (gpointer data)
{
  sort_dialog (data);
}

static void
menu_refresh (gpointer data)
{
  List *list = data;

  pod_action_refresh_all (list->page);
}

static void
menu_lock (gpointer data)
{
  List *list = data;
  gboolean locked = !g_settings_get_boolean (pod_settings (), "queue-locked");

  g_settings_set_boolean (pod_settings (), "queue-locked", locked);
  pod_window_toast (list->page, locked ? _("Queue locked") : _("Queue unlocked"));
}

static void
menu_clear_queue (gpointer data)
{
  ask (data, _("Clear the queue?"), _("Every episode leaves the queue. The episodes and their downloads stay."),
       _("Clear"), do_clear_queue);
}

static void
menu_clear_inbox (gpointer data)
{
  ask (data, _("Empty the inbox?"),
       _("All new episodes leave the inbox. They stay in their podcasts, unplayed."), _("Remove all"),
       do_clear_inbox);
}

static void
menu_clear_history (gpointer data)
{
  ask (data, _("Clear the playback history?"),
       _("The list of what was played is emptied. Where each episode was left, and the statistics, stay."),
       _("Clear"), do_clear_history);
}

static void
menu_mark_all_played (gpointer data)
{
  List *list = data;
  g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);
  g_autofree char *message = g_strdup_printf (g_dngettext (NULL, "The %u episode listed will be marked as played.",
                                                           "All %u episodes listed will be marked as played.",
                                                           episodes->len), episodes->len);

  ask (list, _("Mark all as played?"), message, _("Mark played"), do_mark_all_played);
}

static void
menu_delete_played (gpointer data)
{
  ask (data, _("Delete played downloads?"),
       _("The files of the episodes already played are deleted from this device."), _("Delete"),
       do_delete_played);
}

static void
on_menu (GtkWidget *button, List *list)
{
  VibeosMenu *menu = vibeos_menu_new ();

  switch (list->kind)
    {
    case KIND_QUEUE:
      vibeos_menu_append (menu, _("Select"), menu_select, list);
      vibeos_menu_append (menu, g_settings_get_boolean (pod_settings (), "queue-locked") ? _("Unlock queue")
                                                                                         : _("Lock queue"),
                          menu_lock, list);
      vibeos_menu_append (menu, _("Sort"), menu_sort, list);
      vibeos_menu_append (menu, _("Clear queue"), menu_clear_queue, list);
      break;
    case KIND_INBOX:
      vibeos_menu_append (menu, _("Select"), menu_select, list);
      vibeos_menu_append (menu, _("Sort"), menu_sort, list);
      vibeos_menu_append (menu, _("Remove all from inbox"), menu_clear_inbox, list);
      break;
    case KIND_EPISODES:
      vibeos_menu_append (menu, _("Select"), menu_select, list);
      vibeos_menu_append (menu, _("Sort"), menu_sort, list);
      vibeos_menu_append (menu, _("Refresh"), menu_refresh, list);
      vibeos_menu_append (menu, _("Mark all as played"), menu_mark_all_played, list);
      break;
    case KIND_DOWNLOADS:
      vibeos_menu_append (menu, _("Select"), menu_select, list);
      vibeos_menu_append (menu, _("Sort"), menu_sort, list);
      vibeos_menu_append (menu, _("Delete played downloads"), menu_delete_played, list);
      break;
    case KIND_HISTORY:
      vibeos_menu_append (menu, _("Select"), menu_select, list);
      vibeos_menu_append (menu, _("Clear history"), menu_clear_history, list);
      break;
    case KIND_FAVORITES:
      vibeos_menu_append (menu, _("Select"), menu_select, list);
      vibeos_menu_append (menu, _("Sort"), menu_sort, list);
      break;
    case KIND_SEARCH:
      break;
    }
  vibeos_menu_present (menu, button);
}

static void
on_search (GtkWidget *button, List *list)
{
  pod_window_push (list->page, pod_search_page_new (NULL));
}

static void
on_refresh (GtkWidget *button, List *list)
{
  pod_action_refresh_all (list->page);
}

static void
on_filter (GtkWidget *button, List *list)
{
  filter_dialog (list);
}

static void
on_clear_filter (GtkWidget *button, List *list)
{
  set_filter (list, 0);
}

static void
on_back (VibeosTopBar *bar, List *list)
{
  pod_window_pop (list->page);
}

/* ---- the selection's actions ------------------------------------------------------------------------------------- */

static void
do_delete_selected (List *list)
{
  g_autoptr (GPtrArray) episodes = episodes_of (list, TRUE);

  pod_action_batch (list->page, episodes, POD_BATCH_DELETE);
  leave_selection (list);
}

static void
run_act (List *list, int act)
{
  g_autoptr (GPtrArray) episodes = episodes_of (list, TRUE);

  if (!episodes->len)
    {
      pod_window_toast (list->page, _("Nothing is selected"));
      return;
    }
  switch (act)
    {
    case ACT_TOP:
      /* the last first, each to the top: they keep their order */
      for (guint i = episodes->len; i-- > 0;)
        pod_store_queue_move (store (), episodes->pdata[i], 0);
      break;
    case ACT_BOTTOM:
      for (guint i = 0; i < episodes->len; i++)
        pod_store_queue_move (store (), episodes->pdata[i], G_MAXUINT);
      break;
    case POD_BATCH_DELETE:
      {
        g_autoptr (GPtrArray) downloaded = g_ptr_array_new ();
        g_autofree char *message = NULL;

        for (guint i = 0; i < episodes->len; i++)
          if (pod_episode_is_downloaded (episodes->pdata[i]))
            g_ptr_array_add (downloaded, episodes->pdata[i]);
        if (!downloaded->len)
          {
            pod_window_toast (list->page, _("None of them is downloaded"));
            return;
          }
        message = g_strdup_printf (g_dngettext (NULL, "The downloaded file of %u episode is deleted from this device.",
                                                "The downloaded files of %u episodes are deleted from this device.",
                                                downloaded->len), downloaded->len);
        ask (list, _("Delete downloads?"), message, _("Delete"), do_delete_selected);
        return;
      }
    default:
      pod_action_batch (list->page, episodes, act);
      break;
    }
  leave_selection (list);
}

static void
on_act (GtkWidget *button, Act *a)
{
  run_act (a->list, a->act);
}

static void
menu_act (gpointer data)
{
  Act *a = data;

  run_act (a->list, a->act);
}

static Act *
act_of (List *list, int act)
{
  Act *a = &list->acts[list->n_acts++];

  g_assert (list->n_acts <= G_N_ELEMENTS (list->acts));
  a->list = list;
  a->act = act;
  return a;
}

static void
add_selection_action (List *list, const char *icon, const char *label, int act)
{
  GtkWidget *button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (list->bar), icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (button, label);
  g_signal_connect (button, "clicked", G_CALLBACK (on_act), act_of (list, act));
}

/* the rest of the selection's actions, under its ⋮ */
static void
on_selection_menu (GtkWidget *button, List *list)
{
  VibeosMenu *menu = vibeos_menu_new ();
  static const struct {
    int kinds;                  /* bits of Kind */
    const char *label;
    int act;
  } items[] = {
    { 1 << KIND_QUEUE, N_("Move to top"), ACT_TOP },
    { 1 << KIND_QUEUE, N_("Move to bottom"), ACT_BOTTOM },
    { 1 << KIND_INBOX | 1 << KIND_DOWNLOADS, N_("Add to queue"), POD_BATCH_QUEUE },
    { 1 << KIND_EPISODES | 1 << KIND_HISTORY | 1 << KIND_FAVORITES, N_("Remove from queue"), POD_BATCH_UNQUEUE },
    { 1 << KIND_QUEUE | 1 << KIND_INBOX | 1 << KIND_DOWNLOADS | 1 << KIND_EPISODES | 1 << KIND_HISTORY
        | 1 << KIND_FAVORITES, N_("Mark as played"), POD_BATCH_PLAYED },
    { 1 << KIND_EPISODES | 1 << KIND_HISTORY | 1 << KIND_FAVORITES | 1 << KIND_DOWNLOADS, N_("Mark as unplayed"),
      POD_BATCH_UNPLAYED },
    { 1 << KIND_QUEUE | 1 << KIND_INBOX | 1 << KIND_EPISODES | 1 << KIND_HISTORY | 1 << KIND_FAVORITES,
      N_("Download"), POD_BATCH_DOWNLOAD },
    { 1 << KIND_QUEUE | 1 << KIND_EPISODES | 1 << KIND_HISTORY | 1 << KIND_FAVORITES, N_("Delete download"),
      POD_BATCH_DELETE },
    { 1 << KIND_EPISODES | 1 << KIND_HISTORY | 1 << KIND_DOWNLOADS | 1 << KIND_QUEUE, N_("Add to favorites"),
      POD_BATCH_FAVORITE },
    { 1 << KIND_FAVORITES, N_("Remove from favorites"), POD_BATCH_UNFAVORITE },
  };

  for (guint i = 0; i < G_N_ELEMENTS (items); i++)
    if (items[i].kinds & (1 << list->kind))
      {
        Act *a = NULL;

        /* the page's own, made once */
        for (guint j = 0; j < list->n_acts && !a; j++)
          if (list->acts[j].act == items[i].act)
            a = &list->acts[j];
        if (!a)
          a = act_of (list, items[i].act);
        vibeos_menu_append (menu, _(items[i].label), menu_act, a);
      }
  vibeos_menu_present (menu, button);
}

/* the bar's selection icons: select all, the list's main action, ⋮ for the rest; a phone's width keeps room for
 * "12 selected" */
static void
add_selection_actions (List *list)
{
  GtkWidget *button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (list->bar), "pod-select-all-symbolic");

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Select all"), -1);
  gtk_widget_set_tooltip_text (button, _("Select all"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_all), list);
  switch (list->kind)
    {
    case KIND_QUEUE:
      add_selection_action (list, "pod-remove-symbolic", _("Remove from queue"), POD_BATCH_UNQUEUE);
      break;
    case KIND_INBOX:
      add_selection_action (list, "pod-archive-symbolic", _("Remove from inbox"), POD_BATCH_INBOX_OUT);
      break;
    case KIND_DOWNLOADS:
      add_selection_action (list, "pod-delete-symbolic", _("Delete download"), POD_BATCH_DELETE);
      break;
    default:
      add_selection_action (list, "pod-queue-add-symbolic", _("Add to queue"), POD_BATCH_QUEUE);
      break;
    }
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (list->bar), "pod-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More actions"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_selection_menu), list);
}

/* ---- the rows ---------------------------------------------------------------------------------------------------- */

/* the queue's order is the user's to drag: not when it is locked or keeps a sort */
static gboolean
queue_fixed (void)
{
  return g_settings_get_boolean (pod_settings (), "queue-locked")
         || g_settings_get_int (pod_settings (), "queue-keep-sorted") >= 0;
}

static PodRowFlags
flags_for (List *list, PodEpisode *episode)
{
  PodRowFlags flags = POD_ROW_COVER;

  if (list->kind == KIND_QUEUE && !list->selecting && !queue_fixed ())
    flags |= POD_ROW_HANDLE;
  if (list->kind == KIND_DOWNLOADS && episode && pod_episode_is_downloaded (episode))
    flags |= POD_ROW_NO_ACTION;
  return flags;
}

static void
cell_update (Cell *cell)
{
  List *list = cell->list;
  PodEpisode *e = cell->episode;

  if (!e)
    return;
  pod_episode_row_set_flags (POD_EPISODE_ROW (cell->row), flags_for (list, e));
  pod_episode_row_set_selecting (POD_EPISODE_ROW (cell->row), list->selecting,
                                 g_hash_table_contains (list->selected, e));
  gtk_widget_set_opacity (cell->line, list->dragging == e ? 0.3 : 1);
  if (cell->del)
    gtk_widget_set_visible (cell->del, pod_episode_is_downloaded (e) && !list->selecting);
  if (cell->error)
    {
      gboolean failed = list->kind == KIND_DOWNLOADS && e->download == POD_DOWNLOAD_FAILED;

      gtk_widget_set_visible (cell->error, failed);
      if (failed)
        {
          /* TRANSLATORS: under a download that failed; the episode's button downloads it again */
          g_autofree char *text = e->download_error && *e->download_error
                                    ? g_strdup_printf (_("Download failed (%s). Tap ↓ to try again."),
                                                       e->download_error)
                                    : g_strdup (_("Download failed. Tap ↓ to try again."));

          gtk_label_set_text (GTK_LABEL (cell->error), text);
        }
    }
}

static void
update_cells (List *list)
{
  for (guint i = 0; i < list->cells->len; i++)
    cell_update (list->cells->pdata[i]);
}

static void
on_cell_episode_changed (PodEpisode *episode, Cell *cell)
{
  cell_update (cell);
}

static void
on_row_activate (PodEpisodeRow *row, Cell *cell)
{
  if (cell->episode)
    pod_window_open_episode (cell->list->page, cell->episode);
}

static void
on_row_menu (PodEpisodeRow *row, Cell *cell)
{
  List *list = cell->list;

  if (!cell->episode)
    return;
  if (list->kind == KIND_SEARCH)
    pod_action_episode_menu (list->page, row ? GTK_WIDGET (row) : NULL, cell->episode);
  else if (list->selecting)
    toggle_selected (list, cell->episode);
  else
    enter_selection (list, cell->episode);
}

static void
on_row_toggled (PodEpisodeRow *row, Cell *cell)
{
  if (cell->episode)
    toggle_selected (cell->list, cell->episode);
}

static void
on_delete (GtkWidget *button, Cell *cell)
{
  if (cell->episode)
    pod_action_delete (cell->list->page, cell->episode);
}

/* ---- dragging a queue row by its handle -------------------------------------------------------------------------- */

/* where in the queue a row let go at `y` (the layer's) goes, and the line that shows it */
static int
drop_index (List *list, double y, double *line_y)
{
  GListModel *model = G_LIST_MODEL (list->store);
  guint n = g_list_model_get_n_items (model);
  graphene_point_t p;
  graphene_rect_t bounds;
  GtkWidget *hit;
  Cell *cell = NULL;
  guint index;

  if (!gtk_widget_compute_point (list->layer, list->view,
                                 &GRAPHENE_POINT_INIT (gtk_widget_get_width (list->view) / 2.0, y), &p))
    return -1;
  hit = gtk_widget_pick (list->view, p.x, p.y, GTK_PICK_DEFAULT);
  for (; hit && hit != list->view && !cell; hit = gtk_widget_get_parent (hit))
    cell = g_object_get_data (G_OBJECT (hit), "pod-cell");
  if (!cell || !cell->episode || !g_list_store_find (list->store, cell->episode, &index))
    return -1;
  if (!gtk_widget_compute_bounds (cell->outer, list->layer, &bounds))
    return -1;
  *line_y = bounds.origin.y;
  if (y > bounds.origin.y + bounds.size.height / 2)
    {
      index++;
      *line_y += bounds.size.height;
    }
  return MIN (index, n);
}

static void
drag_place (List *list)
{
  double line_y = 0;
  int drop;

  if (!list->ghost)
    return;
  gtk_fixed_move (GTK_FIXED (list->layer), list->ghost, list->drag_row_x,
                  list->drag_row_y + list->drag_y - list->drag_start_y);
  drop = drop_index (list, list->drag_y, &line_y);
  if (drop < 0)
    return;
  list->drop = drop;
  gtk_fixed_move (GTK_FIXED (list->layer), list->indicator, list->drag_row_x, line_y - 1);
  gtk_widget_set_visible (list->indicator, TRUE);
}

/* near the list's top or bottom, it scrolls, faster the nearer */
static gboolean
drag_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  List *list = data;
  double h = gtk_widget_get_height (list->layer), speed = 0;
  SpongyScrollView *scroll = SPONGY_SCROLL_VIEW (list->scroll);

  if (list->drag_y < DRAG_EDGE)
    speed = -DRAG_SPEED * (DRAG_EDGE - list->drag_y) / DRAG_EDGE;
  else if (list->drag_y > h - DRAG_EDGE)
    speed = DRAG_SPEED * (list->drag_y - (h - DRAG_EDGE)) / DRAG_EDGE;
  if (speed != 0)
    {
      GtkAdjustment *adj = spongy_scroll_view_get_vadjustment (scroll);
      double to = CLAMP (gtk_adjustment_get_value (adj) + speed, 0,
                         MAX (gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj), 0));

      if (to != gtk_adjustment_get_value (adj))
        {
          spongy_scroll_view_scroll_to (scroll, to);
          drag_place (list);
        }
    }
  return G_SOURCE_CONTINUE;
}

typedef struct {
  List       *list;
  PodEpisode *episode;
  guint       to;
} Move;

/* after the gesture's end, outside its handler: the move can take the row (and the handle) away */
static gboolean
move_now (gpointer data)
{
  Move *move = data;
  List *list = move->list;
  guint from;

  list->move_idle = 0;
  if (g_list_store_find (list->store, move->episode, &from) && from != move->to)
    {
      /* moved here at once, then in the store, whose change then finds it where it is */
      g_list_store_remove (list->store, from);
      g_list_store_insert (list->store, move->to, move->episode);
      pod_store_queue_move (store (), move->episode, move->to);
    }
  return G_SOURCE_REMOVE;
}

static void
move_free (gpointer data)
{
  Move *move = data;

  g_object_unref (move->episode);
  g_free (move);
}

static void
drag_finish (List *list, gboolean drop)
{
  g_autoptr (PodEpisode) episode = g_steal_pointer (&list->dragging);
  guint from;

  if (list->drag_tick)
    gtk_widget_remove_tick_callback (list->view, list->drag_tick);
  list->drag_tick = 0;
  if (list->ghost)
    gtk_fixed_remove (GTK_FIXED (list->layer), list->ghost);
  list->ghost = NULL;
  gtk_widget_set_visible (list->indicator, FALSE);
  if (drop && episode && list->drop >= 0 && g_list_store_find (list->store, episode, &from))
    {
      guint to = (guint) list->drop > from ? (guint) list->drop - 1 : (guint) list->drop;

      if (to != from)
        {
          Move *move = g_new0 (Move, 1);

          move->list = list;
          move->episode = g_object_ref (episode);
          move->to = to;
          g_clear_handle_id (&list->move_idle, g_source_remove);
          list->move_idle = g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, move_now, move, move_free);
        }
    }
  update_cells (list);
}

/* `cell`'s row taken up by its handle, at `y` in the handle; FALSE when it cannot be */
static gboolean
drag_begin (Cell *cell, double y)
{
  List *list = cell->list;
  GtkWidget *handle = pod_episode_row_get_handle (POD_EPISODE_ROW (cell->row));
  graphene_point_t p;
  GtkWidget *row;

  if (!cell->episode || list->selecting || queue_fixed () || list->dragging
      || !gtk_widget_compute_point (cell->line, list->layer, &GRAPHENE_POINT_INIT (0, 0), &p))
    return FALSE;
  list->drag_row_x = p.x;
  list->drag_row_y = p.y;
  if (!gtk_widget_compute_point (handle, list->layer, &GRAPHENE_POINT_INIT (0, y), &p))
    p.y = list->drag_row_y;
  list->drag_start_y = list->drag_y = p.y;
  list->drop = -1;
  g_set_object (&list->dragging, cell->episode);
  /* a copy of the row, raised, follows the finger; the row itself stays dimmed where it was */
  row = pod_episode_row_new (POD_ROW_COVER | POD_ROW_HANDLE);
  pod_episode_row_set_episode (POD_EPISODE_ROW (row), cell->episode);
  gtk_widget_add_css_class (row, "pod-drag-ghost");
  /* as wide as the line the row is in (the row's own width leaves out the end its handle's margins pull in) */
  gtk_widget_set_size_request (row, gtk_widget_get_width (cell->line), gtk_widget_get_height (cell->row));
  gtk_widget_set_can_target (row, FALSE);
  list->ghost = row;
  gtk_fixed_put (GTK_FIXED (list->layer), row, list->drag_row_x, list->drag_row_y);
  gtk_widget_set_size_request (list->indicator, gtk_widget_get_width (cell->line), -1);
  list->drag_tick = gtk_widget_add_tick_callback (list->view, drag_tick, list, NULL);
  update_cells (list);
  return TRUE;
}

static void
on_handle_begin (GtkGestureDrag *gesture, double x, double y, Cell *cell)
{
  /* the handle's from the start: the list does not scroll, the row does not press */
  gtk_gesture_set_state (GTK_GESTURE (gesture),
                         drag_begin (cell, y) ? GTK_EVENT_SEQUENCE_CLAIMED : GTK_EVENT_SEQUENCE_DENIED);
}

static void
on_handle_update (GtkGestureDrag *gesture, double dx, double dy, Cell *cell)
{
  List *list = cell->list;
  GtkWidget *handle = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  double x, y;
  graphene_point_t p;

  if (!list->dragging)
    return;
  /* the finger where the layer has it: the handle moves with the list as it scrolls, so its offsets would not do */
  if (gtk_gesture_get_point (GTK_GESTURE (gesture),
                             gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (gesture)), &x, &y)
      && gtk_widget_compute_point (handle, list->layer, &GRAPHENE_POINT_INIT (x, y), &p))
    list->drag_y = p.y;
  else
    list->drag_y = list->drag_start_y + dy;
  drag_place (list);
}

static void
on_handle_end (GtkGestureDrag *gesture, double dx, double dy, Cell *cell)
{
  if (cell->list->dragging)
    drag_finish (cell->list, TRUE);
}

static void
on_handle_cancel (GtkGesture *gesture, GdkEventSequence *sequence, Cell *cell)
{
  if (cell->list->dragging)
    drag_finish (cell->list, FALSE);
}

/* ---- the list's factory ------------------------------------------------------------------------------------------ */

static void
cell_free (gpointer data)
{
  Cell *cell = data;

  if (cell->episode && cell->changed)
    g_signal_handler_disconnect (cell->episode, cell->changed);
  g_clear_object (&cell->episode);
  g_free (cell);
}

static Cell *
cell_of (GtkListItem *item)
{
  GtkWidget *child = gtk_list_item_get_child (item);

  return child ? g_object_get_data (G_OBJECT (child), "pod-cell") : NULL;
}

static void
on_setup (GtkSignalListItemFactory *factory, GtkListItem *item, List *list)
{
  Cell *cell = g_new0 (Cell, 1);

  cell->list = list;
  cell->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  cell->header = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_visible (cell->header, FALSE);
  gtk_box_append (GTK_BOX (cell->box), cell->header);
  cell->line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  cell->row = pod_episode_row_new (flags_for (list, NULL));
  gtk_widget_set_hexpand (cell->row, TRUE);
  gtk_box_append (GTK_BOX (cell->line), cell->row);
  g_signal_connect (cell->row, "activate", G_CALLBACK (on_row_activate), cell);
  g_signal_connect (cell->row, "menu", G_CALLBACK (on_row_menu), cell);
  g_signal_connect (cell->row, "toggled", G_CALLBACK (on_row_toggled), cell);
  if (list->kind == KIND_DOWNLOADS)
    {
      /* a downloaded one's button deletes it, as the original's Downloads have it */
      cell->del = vibeos_icon_button_new ("pod-delete-symbolic");
      gtk_widget_add_css_class (cell->del, "pod-row-action");
      gtk_widget_add_css_class (cell->del, "pod-row-delete");
      gtk_widget_set_valign (cell->del, GTK_ALIGN_CENTER);
      gtk_accessible_update_property (GTK_ACCESSIBLE (cell->del), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      _("Delete download"), -1);
      g_signal_connect (cell->del, "clicked", G_CALLBACK (on_delete), cell);
      gtk_box_append (GTK_BOX (cell->line), cell->del);
      cell->error = gtk_label_new (NULL);
      gtk_widget_add_css_class (cell->error, "pod-error-text");
      gtk_widget_add_css_class (cell->error, "pod-row-error");
      gtk_label_set_xalign (GTK_LABEL (cell->error), 0);
      gtk_label_set_wrap (GTK_LABEL (cell->error), TRUE);
      gtk_widget_set_visible (cell->error, FALSE);
    }
  gtk_box_append (GTK_BOX (cell->box), cell->line);
  if (cell->error)
    gtk_box_append (GTK_BOX (cell->box), cell->error);
  if (list->kind == KIND_QUEUE)
    {
      GtkGesture *drag = gtk_gesture_drag_new ();
      GtkWidget *handle = pod_episode_row_get_handle (POD_EPISODE_ROW (cell->row));

      /* the handle's press is its own, not the row's */
      g_object_set_data (G_OBJECT (handle), "vibeos-tappable", GINT_TO_POINTER (1));
      g_signal_connect (drag, "drag-begin", G_CALLBACK (on_handle_begin), cell);
      g_signal_connect (drag, "drag-update", G_CALLBACK (on_handle_update), cell);
      g_signal_connect (drag, "drag-end", G_CALLBACK (on_handle_end), cell);
      g_signal_connect (drag, "cancel", G_CALLBACK (on_handle_cancel), cell);
      gtk_widget_add_controller (handle, GTK_EVENT_CONTROLLER (drag));
    }
  cell->outer = pod_clamp (cell->box);
  g_object_set_data_full (G_OBJECT (cell->outer), "pod-cell", cell, cell_free);
  gtk_list_item_set_child (item, cell->outer);
  gtk_list_item_set_activatable (item, FALSE);
  gtk_list_item_set_selectable (item, FALSE);
  gtk_list_item_set_focusable (item, FALSE);
  g_ptr_array_add (list->cells, cell);
}

static void
on_teardown (GtkSignalListItemFactory *factory, GtkListItem *item, List *list)
{
  Cell *cell = cell_of (item);

  if (cell)
    g_ptr_array_remove (list->cells, cell);
}

static void
on_bind (GtkSignalListItemFactory *factory, GtkListItem *item, List *list)
{
  Cell *cell = cell_of (item);
  GObject *object = gtk_list_item_get_item (item);

  if (!cell)
    return;
  if (!POD_IS_EPISODE (object))
    {
      /* the search's podcasts */
      GtkWidget *parent = gtk_widget_get_parent (list->header);

      if (parent && parent != cell->header)
        gtk_box_remove (GTK_BOX (parent), list->header);
      if (!parent || parent != cell->header)
        gtk_box_append (GTK_BOX (cell->header), list->header);
      gtk_widget_set_visible (cell->header, TRUE);
      gtk_widget_set_visible (cell->line, FALSE);
      return;
    }
  gtk_widget_set_visible (cell->header, FALSE);
  gtk_widget_set_visible (cell->line, TRUE);
  g_set_object (&cell->episode, POD_EPISODE (object));
  if (cell->del || cell->error)
    cell->changed = g_signal_connect (cell->episode, "changed", G_CALLBACK (on_cell_episode_changed), cell);
  pod_episode_row_set_episode (POD_EPISODE_ROW (cell->row), cell->episode);
  cell_update (cell);
}

static void
on_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, List *list)
{
  Cell *cell = cell_of (item);

  if (!cell)
    return;
  if (list->header && gtk_widget_get_parent (list->header) == cell->header)
    gtk_box_remove (GTK_BOX (cell->header), list->header);
  if (cell->episode && cell->changed)
    g_signal_handler_disconnect (cell->episode, cell->changed);
  cell->changed = 0;
  g_clear_object (&cell->episode);
  pod_episode_row_set_episode (POD_EPISODE_ROW (cell->row), NULL);
}

/* ---- steps, for screenshots -------------------------------------------------------------------------------------- */

static gboolean
step (GtkWidget *page, const char *what, const char *arg)
{
  List *list = g_object_get_data (G_OBJECT (page), "pod-list");
  g_autoptr (GPtrArray) episodes = episodes_of (list, FALSE);

  if (!strcmp (what, "select"))
    {
      /* selection mode with the first two checked */
      enter_selection (list, NULL);
      for (guint i = 0; i < MIN (2u, episodes->len); i++)
        g_hash_table_add (list->selected, g_object_ref (episodes->pdata[i]));
      update_selection_title (list);
      update_cells (list);
      return TRUE;
    }
  if (!strcmp (what, "episode"))
    {
      guint n = (guint) g_ascii_strtoull (arg, NULL, 10);

      if (n < episodes->len)
        pod_window_open_episode (page, episodes->pdata[n]);
      return n < episodes->len;
    }
  if (!strcmp (what, "sort") && list->kind != KIND_SEARCH && list->kind != KIND_HISTORY)
    {
      sort_dialog (list);
      return TRUE;
    }
  if (!strcmp (what, "filter") && list->kind == KIND_EPISODES)
    {
      filter_dialog (list);
      return TRUE;
    }
  if (!strcmp (what, "menu"))
    {
      on_menu (list->bar, list);
      return TRUE;
    }
  if (!strcmp (what, "drag") && list->kind == KIND_QUEUE)
    {
      /* "drag:FROM,TO": the row FROM held by its handle over the row TO, not let go (leaving the page puts it back) */
      g_auto (GStrv) ends = g_strsplit (arg, ",", 2);
      guint from = (guint) g_ascii_strtoull (ends[0], NULL, 10);
      guint to = ends[1] ? (guint) g_ascii_strtoull (ends[1], NULL, 10) : from;
      Cell *dragged = NULL, *over = NULL;
      graphene_rect_t bounds;

      for (guint i = 0; i < list->cells->len; i++)
        {
          Cell *cell = list->cells->pdata[i];

          if (cell->episode && from < episodes->len && cell->episode == episodes->pdata[from])
            dragged = cell;
          if (cell->episode && to < episodes->len && cell->episode == episodes->pdata[to])
            over = cell;
        }
      if (!dragged || !over || !gtk_widget_compute_bounds (over->outer, list->layer, &bounds)
          || !drag_begin (dragged, gtk_widget_get_height (pod_episode_row_get_handle (POD_EPISODE_ROW (dragged->row)))
                                     / 2.0))
        return FALSE;
      list->drag_y = bounds.origin.y + bounds.size.height * (to > from ? 0.75 : 0.25);
      drag_place (list);
      return TRUE;
    }
  return FALSE;
}

/* ---- the page ---------------------------------------------------------------------------------------------------- */

static void
on_page_destroy (GtkWidget *page, List *list)
{
  g_signal_handlers_disconnect_by_data (store (), list);
  g_signal_handlers_disconnect_by_data (pod_player_get_default (), list);
  g_signal_handlers_disconnect_by_data (pod_settings (), list);
  g_clear_handle_id (&list->reload_idle, g_source_remove);
  g_clear_handle_id (&list->search_timeout, g_source_remove);
  g_clear_handle_id (&list->move_idle, g_source_remove);
  g_clear_weak_pointer (&list->dialog);
}

static void
list_free (gpointer data)
{
  List *list = data;

  g_clear_object (&list->store);
  g_clear_pointer (&list->cells, g_ptr_array_unref);
  g_clear_pointer (&list->selected, g_hash_table_unref);
  g_clear_object (&list->marker);
  g_clear_object (&list->header);
  g_clear_object (&list->dragging);
  g_free (list->text);
  g_free (list);
}

static void
on_setting (GSettings *settings, const char *key, List *list)
{
  if (!strcmp (key, "queue-locked") || !strcmp (key, "queue-keep-sorted"))
    {
      if (list->kind == KIND_QUEUE)
        update_cells (list);
    }
  else if (!strcmp (key, "inbox-sort"))
    {
      if (list->kind == KIND_INBOX)
        schedule_reload (list);
    }
}

static const char *
title_of (Kind kind)
{
  switch (kind)
    {
    case KIND_QUEUE:
      return _("Queue");
    case KIND_INBOX:
      return _("Inbox");
    case KIND_EPISODES:
      return _("Episodes");
    case KIND_DOWNLOADS:
      return _("Downloads");
    case KIND_HISTORY:
      return _("Playback history");
    case KIND_FAVORITES:
      return _("Favorites");
    case KIND_SEARCH:
    default:
      return "";
    }
}

static GtkWidget *
bar_action (List *list, const char *icon, const char *label, GCallback callback)
{
  GtkWidget *button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (list->bar), icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (button, label);
  g_signal_connect (button, "clicked", callback, list);
  return button;
}

static List *
list_new (Kind kind)
{
  List *list = g_new0 (List, 1);
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkWidget *overlay;
  gboolean tab = kind == KIND_QUEUE || kind == KIND_INBOX;

  list->kind = kind;
  list->cells = g_ptr_array_new ();
  list->selected = g_hash_table_new_full (g_direct_hash, g_direct_equal, g_object_unref, NULL);
  list->store = g_list_store_new (G_TYPE_OBJECT);
  list->sort = read_sort (kind);
  list->drop = -1;
  list->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (list->page, "pod-page");
  gtk_widget_add_css_class (list->page, "pod-list-page");
  g_object_set_data_full (G_OBJECT (list->page), "pod-list", list, list_free);
  g_object_set_data (G_OBJECT (list->page), "pod-step", (gpointer) step);

  /* the bar: the title (a back arrow over the tabs), the search, ⋮ */
  list->bar = vibeos_top_bar_new (title_of (kind));
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (list->bar), !tab);
  g_signal_connect (list->bar, "back", G_CALLBACK (on_back), list);
  g_signal_connect (list->bar, "selection-closed", G_CALLBACK (on_selection_closed), list);
  if (kind != KIND_SEARCH)
    {
      if (kind == KIND_EPISODES)
        bar_action (list, "pod-filter-symbolic", _("Filter"), G_CALLBACK (on_filter));
      bar_action (list, "pod-search-symbolic", _("Search"), G_CALLBACK (on_search));
      if (tab)
        bar_action (list, "pod-refresh-symbolic", _("Refresh"), G_CALLBACK (on_refresh));
      gtk_widget_add_css_class (bar_action (list, "pod-more-symbolic", _("More options"), G_CALLBACK (on_menu)),
                                "vibeos-top-bar-end");
      add_selection_actions (list);
    }
  gtk_box_append (GTK_BOX (list->page), list->bar);

  if (kind == KIND_QUEUE || kind == KIND_DOWNLOADS)
    {
      list->info = gtk_label_new (NULL);
      gtk_widget_add_css_class (list->info, "pod-info-bar");
      gtk_label_set_xalign (GTK_LABEL (list->info), 0);
      gtk_label_set_ellipsize (GTK_LABEL (list->info), PANGO_ELLIPSIZE_END);
      gtk_box_append (GTK_BOX (list->page), pod_clamp (list->info));
    }
  if (kind == KIND_EPISODES)
    {
      GtkWidget *clear = vibeos_text_button_new (_("Clear"));

      list->filter_line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      gtk_widget_add_css_class (list->filter_line, "pod-filter-line");
      list->filter_label = gtk_label_new (NULL);
      gtk_label_set_xalign (GTK_LABEL (list->filter_label), 0);
      gtk_label_set_ellipsize (GTK_LABEL (list->filter_label), PANGO_ELLIPSIZE_END);
      gtk_widget_set_hexpand (list->filter_label, TRUE);
      gtk_box_append (GTK_BOX (list->filter_line), list->filter_label);
      g_signal_connect (clear, "clicked", G_CALLBACK (on_clear_filter), list);
      gtk_box_append (GTK_BOX (list->filter_line), clear);
      gtk_widget_set_visible (list->filter_line, FALSE);
      gtk_box_append (GTK_BOX (list->page), pod_clamp (list->filter_line));
    }

  /* the list, its rows made as they scroll into sight */
  g_signal_connect (factory, "setup", G_CALLBACK (on_setup), list);
  g_signal_connect (factory, "teardown", G_CALLBACK (on_teardown), list);
  g_signal_connect (factory, "bind", G_CALLBACK (on_bind), list);
  g_signal_connect (factory, "unbind", G_CALLBACK (on_unbind), list);
  list->view = gtk_list_view_new (
    GTK_SELECTION_MODEL (gtk_no_selection_new (G_LIST_MODEL (g_object_ref (list->store)))), factory);
  gtk_widget_add_css_class (list->view, "pod-list-view");
  list->scroll = pod_scroll_new (list->view);
  list->stack = gtk_stack_new ();
  gtk_stack_add_child (GTK_STACK (list->stack), list->scroll);
  gtk_widget_set_vexpand (list->stack, TRUE);
  overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (overlay), list->stack);
  if (kind == KIND_QUEUE)
    {
      /* where a dragged row floats, over the list */
      list->layer = gtk_fixed_new ();
      gtk_widget_set_can_target (list->layer, FALSE);
      list->indicator = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (list->indicator, "pod-drop-line");
      gtk_widget_set_visible (list->indicator, FALSE);
      gtk_fixed_put (GTK_FIXED (list->layer), list->indicator, 0, 0);
      gtk_overlay_add_overlay (GTK_OVERLAY (overlay), list->layer);
    }
  gtk_widget_set_vexpand (overlay, TRUE);
  gtk_box_append (GTK_BOX (list->page), overlay);

  /* Back leaves selection mode first */
  {
    GtkEventController *keys = gtk_shortcut_controller_new ();
    GtkShortcutAction *action = gtk_callback_action_new (on_back_key, list, NULL);

    gtk_shortcut_controller_set_scope (GTK_SHORTCUT_CONTROLLER (keys), GTK_SHORTCUT_SCOPE_GLOBAL);
    gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
    gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (keys),
                                          gtk_shortcut_new (gtk_alternative_trigger_new (
                                                              gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                              gtk_alternative_trigger_new (
                                                                gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                                gtk_keyval_trigger_new (GDK_KEY_Back, 0))),
                                                            action));
    gtk_widget_add_controller (list->page, keys);
  }

  /* following the store */
  g_signal_connect (store (), "episodes-changed", G_CALLBACK (on_store_changed), list);
  g_signal_connect (store (), "feeds-changed", G_CALLBACK (on_store_changed), list);
  g_signal_connect (store (), "queue-changed", G_CALLBACK (on_store_changed), list);
  if (kind == KIND_QUEUE)
    g_signal_connect (pod_player_get_default (), "position", G_CALLBACK (on_position), list);
  g_signal_connect (pod_settings (), "changed", G_CALLBACK (on_setting), list);
  g_signal_connect (list->page, "map", G_CALLBACK (on_mapped), list);
  g_signal_connect (list->page, "unmap", G_CALLBACK (on_unmapped), list);
  g_signal_connect (list->page, "destroy", G_CALLBACK (on_page_destroy), list);
  return list;
}

GtkWidget *
pod_queue_new (void)
{
  List *list = list_new (KIND_QUEUE);

  reload (list);
  return list->page;
}

GtkWidget *
pod_inbox_new (void)
{
  List *list = list_new (KIND_INBOX);

  reload (list);
  return list->page;
}

GtkWidget *
pod_list_page_new (PodListKind kind)
{
  List *list = list_new ((Kind) kind);

  if (kind == POD_LIST_EPISODES)
    list->filter = g_settings_get_uint (pod_settings (), "episodes-filter");
  reload (list);
  return list->page;
}

GtkWidget *
pod_list_page_new_filtered (PodListKind kind, guint filter)
{
  List *list = list_new ((Kind) kind);

  list->filter = filter;
  list->own_filter = TRUE;
  reload (list);
  return list->page;
}

/* ---- the search -------------------------------------------------------------------------------------------------- */

static gboolean
search_now (gpointer data)
{
  List *list = data;

  list->search_timeout = 0;
  g_free (list->text);
  list->text = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (list->entry))));
  reload (list);
  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkEditable *entry, List *list)
{
  gtk_widget_set_visible (list->clear, *gtk_editable_get_text (entry) != '\0');
  g_clear_handle_id (&list->search_timeout, g_source_remove);
  list->search_timeout = g_timeout_add (SEARCH_DELAY_MS, search_now, list);
}

static void
on_search_clear (GtkWidget *button, List *list)
{
  gtk_editable_set_text (GTK_EDITABLE (list->entry), "");
  gtk_entry_grab_focus_without_selecting (GTK_ENTRY (list->entry));
}

/* the caret after what was typed, nothing selected: the words are added to more often than replaced */
static void
on_search_mapped (GtkWidget *page, List *list)
{
  gtk_entry_grab_focus_without_selecting (GTK_ENTRY (list->entry));
  gtk_editable_set_position (GTK_EDITABLE (list->entry), -1);
}

GtkWidget *
pod_search_page_new (const char *text)
{
  List *list = list_new (KIND_SEARCH);
  GtkWidget *bar = list->bar, *overlay = gtk_overlay_new ();

  list->marker = g_object_new (G_TYPE_OBJECT, NULL);
  list->header = g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_VERTICAL, 0));
  gtk_widget_add_css_class (list->header, "pod-search-header");

  /* the field in the bar, where its title would be; its clear button at the end */
  g_object_ref (bar);
  gtk_box_remove (GTK_BOX (list->page), bar);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), bar);
  g_object_unref (bar);
  list->entry = gtk_entry_new ();
  gtk_widget_add_css_class (list->entry, "pod-search-entry");
  gtk_entry_set_placeholder_text (GTK_ENTRY (list->entry), _("Search podcasts and episodes"));
  gtk_entry_set_input_hints (GTK_ENTRY (list->entry), GTK_INPUT_HINT_NO_EMOJI);
  gtk_accessible_update_property (GTK_ACCESSIBLE (list->entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search"), -1);
  gtk_widget_set_valign (list->entry, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (list->entry, 80);
  gtk_widget_set_margin_end (list->entry, 56);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), list->entry);
  list->clear = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "pod-cancel-symbolic");
  gtk_widget_add_css_class (list->clear, "vibeos-top-bar-end");
  gtk_accessible_update_property (GTK_ACCESSIBLE (list->clear), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Clear"), -1);
  g_signal_connect (list->clear, "clicked", G_CALLBACK (on_search_clear), list);
  gtk_widget_set_visible (list->clear, FALSE);
  gtk_box_prepend (GTK_BOX (list->page), overlay);

  if (text && *text)
    {
      gtk_editable_set_text (GTK_EDITABLE (list->entry), text);
      gtk_widget_set_visible (list->clear, TRUE);
      list->text = g_strstrip (g_strdup (text));
    }
  g_signal_connect (list->entry, "changed", G_CALLBACK (on_search_changed), list);
  g_signal_connect_after (list->page, "map", G_CALLBACK (on_search_mapped), list);
  reload (list);
  return list->page;
}
