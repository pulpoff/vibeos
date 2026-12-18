/* pod-subscriptions: see pod-subscriptions.h */
#include "pod-subscriptions.h"
#include "pod-actions.h"
#include "pod-download.h"
#include "pod-feed-page.h"
#include "pod-lists.h"
#include "pod-player.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

/* the grid's columns are counted for a phone 360 dp wide: the grid's padding at its sides, the space round each tile
 * (half of the gap between two), so that a wider window gets more columns of tiles about as wide */
#define PHONE_WIDTH 360
#define GRID_SIDE   12
#define TILE_GAP    4

/* vibeos.Podcasts subscriptions-sort: the store's orders, and Z to A, which is the store's A to Z turned round */
enum { SORT_TITLE, SORT_NEWEST, SORT_UNPLAYED, SORT_PLAYED, SORT_TITLE_DESC };
/* subscriptions-counter */
enum { COUNTER_INBOX, COUNTER_UNPLAYED, COUNTER_DOWNLOADED, COUNTER_NONE };
/* subscriptions-view */
enum { VIEW_GRID, VIEW_LIST };

struct _PodSubscriptions {
  GtkWidget   parent_instance;
  GtkWidget  *overlay, *bar, *scroll, *grid, *list, *empty, *empty_scroll, *fab;
  GListStore *feeds;
  GHashTable *cells;            /* the tiles and rows bound to a podcast now */
  GHashTable *selected;         /* the ids of the podcasts selected */
  gboolean    selecting;
  gboolean    restore_view;     /* the list shown by a step: the grid again once the tab is left */
  gint64      menu_feed;        /* the podcast a long press's menu is for */
  guint       columns;          /* what the grid's tiles are sized for */
};

#define POD_TYPE_SUBSCRIPTIONS (pod_subscriptions_get_type ())
G_DECLARE_FINAL_TYPE (PodSubscriptions, pod_subscriptions, POD, SUBSCRIPTIONS, GtkWidget)
G_DEFINE_FINAL_TYPE (PodSubscriptions, pod_subscriptions, GTK_TYPE_WIDGET)

static void reload (PodSubscriptions *self);
static void update_selection (PodSubscriptions *self);

/* ---- choices in a dialog -------------------------------------------------------------------------------------- */

typedef struct {
  PodChosen  chosen;
  gpointer   data;
  GtkWidget *from;              /* weak */
} Choice;

static void
choice_free (gpointer data)
{
  Choice *c = data;

  g_clear_weak_pointer (&c->from);
  g_free (c);
}

static void
on_choice_clicked (GtkWidget *row, VibeosDialog *dialog)
{
  Choice *c = g_object_get_data (G_OBJECT (dialog), "pod-choice");
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "pod-index"));

  if (c->chosen && c->from)
    c->chosen (c->from, index, c->data);
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

void
pod_choose (GtkWidget *from, const char *title, const char *const *labels, guint selected, PodChosen chosen,
            gpointer data)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  Choice *c = g_new0 (Choice, 1);

  c->chosen = chosen;
  c->data = data;
  g_set_weak_pointer (&c->from, from);
  g_object_set_data_full (G_OBJECT (dialog), "pod-choice", c, choice_free);
  gtk_widget_add_css_class (box, "pod-feed-choices");
  for (guint i = 0; labels[i]; i++)
    {
      GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
      GtkWidget *radio = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      GtkWidget *label = gtk_label_new (labels[i]), *row;

      gtk_widget_add_css_class (radio, "pod-radio");
      gtk_widget_add_css_class (dot, "pod-radio-dot");
      gtk_widget_set_halign (dot, GTK_ALIGN_CENTER);
      gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
      gtk_widget_set_hexpand (dot, TRUE);
      gtk_box_append (GTK_BOX (radio), dot);
      gtk_widget_set_valign (radio, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (line), radio);
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_widget_set_hexpand (label, TRUE);
      gtk_box_append (GTK_BOX (line), label);
      gtk_widget_add_css_class (line, "pod-feed-choice");
      row = vibeos_pressable_new (line);
      if (i == selected)
        gtk_widget_add_css_class (row, "pod-chosen");
      g_object_set_data (G_OBJECT (row), "pod-index", GUINT_TO_POINTER (i));
      gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, labels[i], -1);
      gtk_accessible_update_state (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_STATE_CHECKED,
                                   i == selected ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
      g_signal_connect (row, "clicked", G_CALLBACK (on_choice_clicked), dialog);
      gtk_box_append (GTK_BOX (box), row);
    }
  vibeos_dialog_set_content (dialog, box);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_present (dialog, from);
}

/* ---- a podcast's count, as chosen ------------------------------------------------------------------------------ */

static guint
count_of (PodFeed *feed)
{
  switch (g_settings_get_enum (pod_settings (), "subscriptions-counter"))
    {
    case COUNTER_INBOX:
      return feed->n_new;
    case COUNTER_UNPLAYED:
      return feed->n_unplayed;
    case COUNTER_DOWNLOADED:
      return feed->n_downloaded;
    default:
      return 0;
    }
}

static gboolean
is_selected (PodSubscriptions *self, PodFeed *feed)
{
  return feed && g_hash_table_contains (self->selected, &feed->id);
}

/* ---- the cells: a tile in the grid, a row in the list ----------------------------------------------------------- */

static PodFeed *
cell_feed (GtkWidget *cell)
{
  return g_object_get_data (G_OBJECT (cell), "pod-feed");
}

static void
update_cell (PodSubscriptions *self, GtkWidget *cell)
{
  PodFeed *feed = cell_feed (cell);
  gboolean selected = is_selected (self, feed);
  GtkWidget *check = g_object_get_data (G_OBJECT (cell), "pod-check");
  guint count;

  if (!feed)
    return;
  count = count_of (feed);
  if (g_object_get_data (G_OBJECT (cell), "pod-tile"))
    pod_tile_set_feed (g_object_get_data (G_OBJECT (cell), "pod-tile"), feed, count,
                       g_settings_get_boolean (pod_settings (), "subscriptions-titles"));
  else
    {
      GtkWidget *badge = g_object_get_data (G_OBJECT (cell), "pod-badge");
      g_autofree char *text = g_strdup_printf ("%u", count);

      pod_cover_set (g_object_get_data (G_OBJECT (cell), "pod-cover"), feed->image, pod_feed_get_title (feed));
      gtk_label_set_text (g_object_get_data (G_OBJECT (cell), "pod-title"), pod_feed_get_title (feed));
      gtk_label_set_text (g_object_get_data (G_OBJECT (cell), "pod-author"), feed->author ? feed->author : "");
      gtk_widget_set_visible (g_object_get_data (G_OBJECT (cell), "pod-author"), feed->author && *feed->author);
      gtk_label_set_text (GTK_LABEL (badge), text);
      gtk_widget_set_visible (badge, count > 0 && !self->selecting);
      gtk_accessible_update_property (GTK_ACCESSIBLE (g_object_get_data (G_OBJECT (cell), "pod-press")),
                                      GTK_ACCESSIBLE_PROPERTY_LABEL, pod_feed_get_title (feed), -1);
    }
  gtk_widget_set_visible (check, self->selecting);
  gtk_image_set_from_icon_name (GTK_IMAGE (check), selected ? "pod-check-symbolic" : NULL);
  if (selected)
    gtk_widget_add_css_class (cell, "pod-selected");
  else
    gtk_widget_remove_css_class (cell, "pod-selected");
}

static void
update_cells (PodSubscriptions *self)
{
  GHashTableIter iter;
  gpointer cell;

  g_hash_table_iter_init (&iter, self->cells);
  while (g_hash_table_iter_next (&iter, &cell, NULL))
    update_cell (self, cell);
}

/* ---- what a tap and a long press do ------------------------------------------------------------------------------- */

static void
toggle_selected (PodSubscriptions *self, PodFeed *feed)
{
  if (g_hash_table_contains (self->selected, &feed->id))
    g_hash_table_remove (self->selected, &feed->id);
  else
    g_hash_table_add (self->selected, g_memdup2 (&feed->id, sizeof feed->id));
  update_selection (self);
}

static void
cell_tapped (PodSubscriptions *self, GtkWidget *cell)
{
  PodFeed *feed = cell_feed (cell);

  if (!feed)
    return;
  if (self->selecting)
    toggle_selected (self, feed);
  else
    pod_window_open_feed (GTK_WIDGET (self), feed->id);
}

static void
set_selecting (PodSubscriptions *self, gboolean selecting)
{
  self->selecting = selecting;
  if (!selecting)
    g_hash_table_remove_all (self->selected);
  update_selection (self);
}

static void
menu_select (gpointer data)
{
  PodSubscriptions *self = data;

  g_hash_table_add (self->selected, g_memdup2 (&self->menu_feed, sizeof self->menu_feed));
  set_selecting (self, TRUE);
}

static void
menu_mark_played (gpointer data)
{
  PodSubscriptions *self = data;

  pod_store_mark_all_played (pod_store_get_default (), self->menu_feed);
  pod_window_toast (GTK_WIDGET (self), _("All its episodes are marked as played"));
}

static void
menu_inbox (gpointer data)
{
  PodSubscriptions *self = data;

  pod_store_clear_inbox (pod_store_get_default (), self->menu_feed);
  pod_window_toast (GTK_WIDGET (self), _("Its episodes are out of the inbox"));
}

static void
menu_refresh (gpointer data)
{
  PodSubscriptions *self = data;

  pod_refresher_refresh_feed (pod_refresher_get_default (), self->menu_feed);
  pod_window_toast (GTK_WIDGET (self), _("Looking for new episodes…"));
}

static void
menu_settings (gpointer data)
{
  PodSubscriptions *self = data;

  pod_window_push (GTK_WIDGET (self), pod_feed_settings_page_new (self->menu_feed));
}

static void
menu_remove (gpointer data)
{
  PodSubscriptions *self = data;

  pod_action_remove_feed (GTK_WIDGET (self), self->menu_feed);
}

static void
cell_held (PodSubscriptions *self, GtkWidget *cell)
{
  PodFeed *feed = cell_feed (cell);
  VibeosMenu *menu;

  if (!feed)
    return;
  if (self->selecting)
    {
      toggle_selected (self, feed);
      return;
    }
  self->menu_feed = feed->id;
  menu = vibeos_menu_new ();
  vibeos_menu_append (menu, _("Select"), menu_select, self);
  vibeos_menu_append (menu, _("Mark all as played"), menu_mark_played, self);
  if (feed->n_new)
    vibeos_menu_append (menu, _("Remove all from inbox"), menu_inbox, self);
  vibeos_menu_append (menu, _("Refresh"), menu_refresh, self);
  vibeos_menu_append (menu, _("Podcast settings"), menu_settings, self);
  vibeos_menu_append (menu, _("Remove podcast"), menu_remove, self);
  vibeos_menu_present (menu, cell);
}

static void
on_tile_activate (PodTile *tile, PodSubscriptions *self)
{
  cell_tapped (self, gtk_widget_get_parent (GTK_WIDGET (tile)));
}

static void
on_tile_menu (PodTile *tile, PodSubscriptions *self)
{
  cell_held (self, gtk_widget_get_parent (GTK_WIDGET (tile)));
}

static void
on_row_clicked (GtkWidget *press, PodSubscriptions *self)
{
  cell_tapped (self, gtk_widget_get_parent (press));
}

static void
on_row_held (GtkWidget *press, PodSubscriptions *self)
{
  cell_held (self, gtk_widget_get_parent (press));
}

/* ---- the factories --------------------------------------------------------------------------------------------- */

/* a check mark's circle on a cell in selection mode: empty, or filled with the mark when the cell is selected */
static GtkWidget *
check_new (void)
{
  GtkWidget *check = gtk_image_new ();

  gtk_widget_add_css_class (check, "pod-sub-check");
  gtk_widget_set_can_target (check, FALSE);
  gtk_widget_set_visible (check, FALSE);
  return check;
}

/* a tile's least width: three to a phone's width (or as many as Settings says), as many more as fit a wider one */
static int
tile_width (guint columns)
{
  return (PHONE_WIDTH - 2 * GRID_SIDE) / MAX (columns, 1) - 2 * TILE_GAP;
}

static void
grid_setup (GtkSignalListItemFactory *factory, GtkListItem *item, PodSubscriptions *self)
{
  GtkWidget *cell = gtk_overlay_new (), *tile = pod_tile_new (), *check = check_new ();

  gtk_widget_add_css_class (cell, "pod-sub-cell");
  gtk_overlay_set_child (GTK_OVERLAY (cell), tile);
  gtk_widget_set_halign (check, GTK_ALIGN_START);
  gtk_widget_set_valign (check, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (cell), check);
  gtk_widget_set_size_request (cell, tile_width (self->columns), -1);
  g_object_set_data (G_OBJECT (cell), "pod-tile", tile);
  g_object_set_data (G_OBJECT (cell), "pod-check", check);
  g_signal_connect (tile, "activate", G_CALLBACK (on_tile_activate), self);
  g_signal_connect (tile, "menu", G_CALLBACK (on_tile_menu), self);
  gtk_list_item_set_child (item, cell);
  gtk_list_item_set_activatable (item, FALSE);
  gtk_list_item_set_selectable (item, FALSE);
  gtk_list_item_set_focusable (item, FALSE);
}

static void
list_setup (GtkSignalListItemFactory *factory, GtkListItem *item, PodSubscriptions *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *cover = pod_cover_new (56), *title = gtk_label_new (NULL), *author = gtk_label_new (NULL);
  GtkWidget *badge = gtk_label_new (NULL), *check = check_new (), *press, *cell;

  gtk_widget_add_css_class (box, "pod-sub-row");
  gtk_widget_set_valign (cover, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), cover);
  gtk_widget_add_css_class (title, "pod-sub-row-title");
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (title), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), title);
  gtk_widget_add_css_class (author, "pod-sub-row-author");
  gtk_label_set_xalign (GTK_LABEL (author), 0);
  gtk_label_set_ellipsize (GTK_LABEL (author), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), author);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), text);
  gtk_widget_add_css_class (badge, "pod-badge");
  gtk_widget_set_valign (badge, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), badge);
  gtk_widget_set_valign (check, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), check);
  press = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (press), VIBEOS_RIPPLE_BOUNDED, 0);
  g_signal_connect (press, "clicked", G_CALLBACK (on_row_clicked), self);
  g_signal_connect (press, "long-pressed", G_CALLBACK (on_row_held), self);
  /* the rows in a column on a tablet, as the episode lists' */
  cell = pod_clamp (press);
  g_object_set_data (G_OBJECT (press), "pod-cell", cell);
  g_object_set_data (G_OBJECT (cell), "pod-cover", cover);
  g_object_set_data (G_OBJECT (cell), "pod-title", title);
  g_object_set_data (G_OBJECT (cell), "pod-author", author);
  g_object_set_data (G_OBJECT (cell), "pod-badge", badge);
  g_object_set_data (G_OBJECT (cell), "pod-check", check);
  g_object_set_data (G_OBJECT (cell), "pod-press", press);
  gtk_list_item_set_child (item, cell);
  gtk_list_item_set_activatable (item, FALSE);
  gtk_list_item_set_selectable (item, FALSE);
  gtk_list_item_set_focusable (item, FALSE);
}

static void
cell_bind (GtkSignalListItemFactory *factory, GtkListItem *item, PodSubscriptions *self)
{
  GtkWidget *cell = gtk_list_item_get_child (item);

  g_object_set_data_full (G_OBJECT (cell), "pod-feed", g_object_ref (gtk_list_item_get_item (item)),
                          g_object_unref);
  g_hash_table_add (self->cells, cell);
  update_cell (self, cell);
}

static void
cell_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, PodSubscriptions *self)
{
  GtkWidget *cell = gtk_list_item_get_child (item);

  g_hash_table_remove (self->cells, cell);
  g_object_set_data (G_OBJECT (cell), "pod-feed", NULL);
}

static GtkListItemFactory *
factory_new (PodSubscriptions *self, gboolean grid)
{
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();

  g_signal_connect (factory, "setup", grid ? G_CALLBACK (grid_setup) : G_CALLBACK (list_setup), self);
  g_signal_connect (factory, "bind", G_CALLBACK (cell_bind), self);
  g_signal_connect (factory, "unbind", G_CALLBACK (cell_unbind), self);
  return factory;
}

/* ---- the lists ------------------------------------------------------------------------------------------------- */

/* `feeds` in place of what `store` has, changing only what differs between them, so that the cells of the podcasts
 * that stay where they were are not made again and the scroll stays where it is */
static void
splice_feeds (GListStore *store, GPtrArray *feeds)
{
  guint old = g_list_model_get_n_items (G_LIST_MODEL (store)), n = feeds->len, head = 0, tail = 0;

  while (head < old && head < n)
    {
      g_autoptr (GObject) item = g_list_model_get_item (G_LIST_MODEL (store), head);

      if (item != feeds->pdata[head])
        break;
      head++;
    }
  while (tail < old - head && tail < n - head)
    {
      g_autoptr (GObject) item = g_list_model_get_item (G_LIST_MODEL (store), old - 1 - tail);

      if (item != feeds->pdata[n - 1 - tail])
        break;
      tail++;
    }
  if (old - head - tail || n - head - tail)
    g_list_store_splice (store, head, old - head - tail, feeds->pdata + head, n - head - tail);
}

static void
reload (PodSubscriptions *self)
{
  int sort = g_settings_get_enum (pod_settings (), "subscriptions-sort");
  g_autoptr (GPtrArray) feeds = pod_store_feeds (pod_store_get_default (), sort);
  gboolean grid = g_settings_get_enum (pod_settings (), "subscriptions-view") == VIEW_GRID;
  GtkWidget *view = grid ? self->grid : self->list;
  GHashTableIter iter;
  gpointer key;

  /* the selection keeps to the podcasts still there */
  g_hash_table_iter_init (&iter, self->selected);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      gboolean found = FALSE;

      for (guint i = 0; i < feeds->len && !found; i++)
        found = ((PodFeed *) feeds->pdata[i])->id == *(gint64 *) key;
      if (!found)
        g_hash_table_iter_remove (&iter);
    }
  splice_feeds (self->feeds, feeds);
  if (spongy_scroll_view_get_child (SPONGY_SCROLL_VIEW (self->scroll)) != view)
    spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroll), view);
  gtk_widget_set_visible (self->scroll, feeds->len > 0);
  gtk_widget_set_visible (self->empty_scroll, feeds->len == 0);
  update_cells (self);
  if (self->selecting && !feeds->len)
    set_selecting (self, FALSE);
  else if (self->selecting)
    update_selection (self);
}

static void
on_store_changed (PodStore *store, PodSubscriptions *self)
{
  reload (self);
}

static void
on_columns_changed (PodSubscriptions *self)
{
  g_autoptr (GtkListItemFactory) factory = NULL;

  self->columns = g_settings_get_uint (pod_settings (), "subscriptions-columns");
  /* the tiles made again at their new least width: the grid counts its columns from it */
  factory = factory_new (self, TRUE);
  gtk_grid_view_set_factory (GTK_GRID_VIEW (self->grid), factory);
}

static void
on_setting_changed (GSettings *settings, const char *key, PodSubscriptions *self)
{
  if (!g_strcmp0 (key, "subscriptions-columns"))
    on_columns_changed (self);
  else if (g_str_has_prefix (key, "subscriptions-"))
    reload (self);
}

/* ---- selection mode --------------------------------------------------------------------------------------------- */

static void
update_selection (PodSubscriptions *self)
{
  guint n = g_hash_table_size (self->selected);

  if (self->selecting)
    {
      g_autofree char *title = g_strdup_printf (g_dngettext (NULL, "%u selected", "%u selected", n), n);

      vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (self->bar), title);
    }
  else
    vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (self->bar), NULL);
  vibeos_pressable_set_scale (VIBEOS_PRESSABLE (self->fab), self->selecting ? 0 : 1);
  update_cells (self);
}

static GArray *
selected_ids (PodSubscriptions *self)
{
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->feeds));

  /* in the order shown */
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (PodFeed) feed = g_list_model_get_item (G_LIST_MODEL (self->feeds), i);

      if (is_selected (self, feed))
        g_array_append_val (ids, feed->id);
    }
  return ids;
}

static void
on_selection_closed (VibeosTopBar *bar, PodSubscriptions *self)
{
  set_selecting (self, FALSE);
}

static void
on_select_played (GtkWidget *button, PodSubscriptions *self)
{
  g_autoptr (GArray) ids = selected_ids (self);
  g_autofree char *text = NULL;

  if (!ids->len)
    return;
  for (guint i = 0; i < ids->len; i++)
    pod_store_mark_all_played (pod_store_get_default (), g_array_index (ids, gint64, i));
  text = g_strdup_printf (g_dngettext (NULL, "The episodes of %u podcast are marked as played",
                                       "The episodes of %u podcasts are marked as played", ids->len), ids->len);
  set_selecting (self, FALSE);
  pod_window_toast (GTK_WIDGET (self), text);
}

static void
select_inbox (gpointer data)
{
  PodSubscriptions *self = data;
  g_autoptr (GArray) ids = selected_ids (self);
  g_autofree char *text = NULL;

  if (!ids->len)
    return;
  for (guint i = 0; i < ids->len; i++)
    pod_store_clear_inbox (pod_store_get_default (), g_array_index (ids, gint64, i));
  text = g_strdup_printf (g_dngettext (NULL, "The new episodes of %u podcast are out of the inbox",
                                       "The new episodes of %u podcasts are out of the inbox", ids->len), ids->len);
  set_selecting (self, FALSE);
  pod_window_toast (GTK_WIDGET (self), text);
}

typedef struct {
  GtkWidget *from;              /* weak */
  GArray    *ids;
} Removal;

static void
on_remove_answered (VibeosDialog *dialog, int response, Removal *r)
{
  if (response == VIBEOS_RESPONSE_OK)
    {
      PodStore *store = pod_store_get_default ();
      PodPlayer *player = pod_player_get_default ();

      for (guint i = 0; i < r->ids->len; i++)
        {
          gint64 id = g_array_index (r->ids, gint64, i);
          PodQuery query = { .feed_id = id, .downloads = TRUE };
          g_autoptr (GPtrArray) downloads = pod_store_episodes (store, &query);
          PodEpisode *current = pod_player_get_episode (player);

          if (current && current->feed_id == id)
            pod_player_stop (player);
          for (guint j = 0; j < downloads->len; j++)
            pod_downloader_delete (pod_downloader_get_default (), downloads->pdata[j]);
          pod_store_remove_feed (store, id);
        }
      if (r->from)
        {
          g_autofree char *text = g_strdup_printf (g_dngettext (NULL, "%u podcast removed", "%u podcasts removed",
                                                                r->ids->len), r->ids->len);

          set_selecting (POD_SUBSCRIPTIONS (r->from), FALSE);
          pod_window_toast (r->from, text);
        }
    }
  g_clear_weak_pointer (&r->from);
  g_array_unref (r->ids);
  g_free (r);
}

static void
on_select_remove (GtkWidget *button, PodSubscriptions *self)
{
  g_autoptr (GArray) ids = selected_ids (self);
  VibeosDialog *dialog;
  Removal *r;
  g_autofree char *title = NULL;

  if (!ids->len)
    return;
  if (ids->len == 1)
    {
      pod_action_remove_feed (GTK_WIDGET (self), g_array_index (ids, gint64, 0));
      return;
    }
  title = g_strdup_printf (g_dngettext (NULL, "Remove %u podcast?", "Remove %u podcasts?", ids->len), ids->len);
  dialog = vibeos_dialog_new (title);
  vibeos_dialog_set_message (dialog, _("Their episodes and downloads will be removed from this device."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Remove"), VIBEOS_RESPONSE_OK);
  r = g_new0 (Removal, 1);
  g_set_weak_pointer (&r->from, GTK_WIDGET (self));
  r->ids = g_array_ref (ids);
  g_signal_connect (dialog, "response", G_CALLBACK (on_remove_answered), r);
  vibeos_dialog_present (dialog, GTK_WIDGET (self));
}

static void
select_all (gpointer data)
{
  PodSubscriptions *self = data;
  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->feeds));

  for (guint i = 0; i < n; i++)
    {
      g_autoptr (PodFeed) feed = g_list_model_get_item (G_LIST_MODEL (self->feeds), i);

      if (!is_selected (self, feed))
        g_hash_table_add (self->selected, g_memdup2 (&feed->id, sizeof feed->id));
    }
  update_selection (self);
}

static void
select_none (gpointer data)
{
  PodSubscriptions *self = data;

  g_hash_table_remove_all (self->selected);
  update_selection (self);
}

static void
on_select_more (GtkWidget *button, PodSubscriptions *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Remove all from inbox"), select_inbox, self);
  vibeos_menu_append (menu, _("Select all"), select_all, self);
  vibeos_menu_append (menu, _("Select none"), select_none, self);
  vibeos_menu_present (menu, button);
}

/* ---- the top bar ------------------------------------------------------------------------------------------------ */

static void
on_search (GtkWidget *button, PodSubscriptions *self)
{
  pod_window_push (GTK_WIDGET (self), pod_search_page_new (""));
}

static void
on_refresh (GtkWidget *button, PodSubscriptions *self)
{
  if (pod_refresher_busy (pod_refresher_get_default ()))
    return;
  pod_window_toast (GTK_WIDGET (self), _("Looking for new episodes…"));
  pod_action_refresh_all (GTK_WIDGET (self));
}

static void
on_sort_chosen (GtkWidget *from, guint index, gpointer data)
{
  g_settings_set_enum (pod_settings (), "subscriptions-sort", index);
}

static void
on_order_chosen (GtkWidget *from, guint index, gpointer data)
{
  static const guint order[] = { SORT_TITLE, SORT_TITLE_DESC, SORT_NEWEST, SORT_UNPLAYED, SORT_PLAYED };

  on_sort_chosen (from, order[index], data);
}

static void
more_sort_menu (gpointer data)
{
  /* the choice's index is the menu's, not the setting's */
  static const char *const names[] = { N_("Title, A to Z"), N_("Title, Z to A"), N_("Newest episode first"),
                                       N_("Most unplayed episodes first"), N_("Most played first") };
  static const guint order[] = { SORT_TITLE, SORT_TITLE_DESC, SORT_NEWEST, SORT_UNPLAYED, SORT_PLAYED };
  const char *labels[G_N_ELEMENTS (names) + 1] = { NULL };
  int sort = g_settings_get_enum (pod_settings (), "subscriptions-sort");
  guint selected = G_MAXUINT;

  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      labels[i] = _(names[i]);
      if ((int) order[i] == sort)
        selected = i;
    }
  pod_choose (data, _("Sort podcasts"), labels, selected, on_order_chosen, NULL);
}

static void
more_view (gpointer data)
{
  gboolean grid = g_settings_get_enum (pod_settings (), "subscriptions-view") == VIEW_GRID;

  POD_SUBSCRIPTIONS (data)->restore_view = FALSE;
  g_settings_set_enum (pod_settings (), "subscriptions-view", grid ? VIEW_LIST : VIEW_GRID);
}

static void
on_columns_chosen (GtkWidget *from, guint index, gpointer data)
{
  g_settings_set_uint (pod_settings (), "subscriptions-columns", index + 2);
}

static void
more_columns (gpointer data)
{
  const char *labels[] = { "2", "3", "4", "5", NULL };

  pod_choose (data, _("Columns on a phone"), labels, g_settings_get_uint (pod_settings (), "subscriptions-columns") - 2,
              on_columns_chosen, NULL);
}

static void
more_titles (gpointer data)
{
  g_settings_set_boolean (pod_settings (), "subscriptions-titles",
                          !g_settings_get_boolean (pod_settings (), "subscriptions-titles"));
}

static void
on_counter_chosen (GtkWidget *from, guint index, gpointer data)
{
  g_settings_set_enum (pod_settings (), "subscriptions-counter", index);
}

static void
more_counter (gpointer data)
{
  const char *labels[] = { _("Episodes in the inbox"), _("Unplayed episodes"), _("Downloaded episodes"),
                           _("No number"), NULL };

  pod_choose (data, _("Number on each podcast"), labels, g_settings_get_enum (pod_settings (), "subscriptions-counter"),
              on_counter_chosen, NULL);
}

static void
more_select (gpointer data)
{
  set_selecting (data, TRUE);
}

static void
on_more (GtkWidget *button, PodSubscriptions *self)
{
  VibeosMenu *menu = vibeos_menu_new ();
  gboolean grid = g_settings_get_enum (pod_settings (), "subscriptions-view") == VIEW_GRID;

  vibeos_menu_append (menu, _("Sort"), more_sort_menu, self);
  vibeos_menu_append (menu, grid ? _("Show as a list") : _("Show as a grid"), more_view, self);
  if (grid)
    {
      vibeos_menu_append (menu, _("Columns"), more_columns, self);
      vibeos_menu_append (menu, g_settings_get_boolean (pod_settings (), "subscriptions-titles")
                                    ? _("Hide titles") : _("Show titles"), more_titles, self);
    }
  vibeos_menu_append (menu, _("Number on covers"), more_counter, self);
  if (g_list_model_get_n_items (G_LIST_MODEL (self->feeds)))
    vibeos_menu_append (menu, _("Select"), more_select, self);
  vibeos_menu_present (menu, button);
}

static void
on_add (GtkWidget *fab, PodSubscriptions *self)
{
  pod_window_open_add (GTK_WIDGET (self));
}

/* ---- steps (pod-window.h) ------------------------------------------------------------------------------------- */

static gboolean
step (GtkWidget *page, const char *what, const char *arg)
{
  PodSubscriptions *self = POD_SUBSCRIPTIONS (page);

  if (!g_strcmp0 (what, "select"))
    {
      /* the first two selected */
      for (guint i = 0; i < 2 && i < g_list_model_get_n_items (G_LIST_MODEL (self->feeds)); i++)
        {
          g_autoptr (PodFeed) feed = g_list_model_get_item (G_LIST_MODEL (self->feeds), i);

          g_hash_table_add (self->selected, g_memdup2 (&feed->id, sizeof feed->id));
        }
      set_selecting (self, TRUE);
      return TRUE;
    }
  /* "view:list", "view:grid" (the window has "list:" for itself) */
  if (!g_strcmp0 (what, "view") && (!g_strcmp0 (arg, "list") || !g_strcmp0 (arg, "grid")))
    {
      gboolean list = !g_strcmp0 (arg, "list");

      /* for a picture: the grid comes back once the tab is left */
      self->restore_view = list && g_settings_get_enum (pod_settings (), "subscriptions-view") == VIEW_GRID;
      g_settings_set_enum (pod_settings (), "subscriptions-view", list ? VIEW_LIST : VIEW_GRID);
      return TRUE;
    }
  if (!g_strcmp0 (what, "menu"))
    {
      GtkWidget *view = spongy_scroll_view_get_child (SPONGY_SCROLL_VIEW (self->scroll));
      GHashTableIter iter;
      gpointer cell, first = NULL;

      /* the menu of the first podcast shown */
      g_hash_table_iter_init (&iter, self->cells);
      while (g_hash_table_iter_next (&iter, &cell, NULL))
        {
          graphene_point_t p;

          if (gtk_widget_get_ancestor (cell, G_OBJECT_TYPE (view))
              && gtk_widget_compute_point (cell, view, &GRAPHENE_POINT_INIT (0, 0), &p) && p.x < 20 && p.y < 20)
            first = cell;
        }
      if (first)
        cell_held (self, first);
      return first != NULL;
    }
  return FALSE;
}

/* ---- the page --------------------------------------------------------------------------------------------------- */

static void
pod_subscriptions_unmap (GtkWidget *widget)
{
  PodSubscriptions *self = POD_SUBSCRIPTIONS (widget);

  /* another tab: selection mode ends, and a list shown for a picture is the grid again */
  if (self->selecting)
    set_selecting (self, FALSE);
  if (self->restore_view)
    {
      self->restore_view = FALSE;
      g_settings_set_enum (pod_settings (), "subscriptions-view", VIEW_GRID);
    }
  GTK_WIDGET_CLASS (pod_subscriptions_parent_class)->unmap (widget);
}

static void
pod_subscriptions_dispose (GObject *object)
{
  PodSubscriptions *self = POD_SUBSCRIPTIONS (object);

  g_signal_handlers_disconnect_by_data (pod_store_get_default (), self);
  g_signal_handlers_disconnect_by_data (pod_settings (), self);
  g_clear_pointer (&self->overlay, gtk_widget_unparent);
  /* the view not shown is not in the scroll view: held here */
  g_clear_object (&self->grid);
  g_clear_object (&self->list);
  g_clear_object (&self->feeds);
  g_clear_pointer (&self->cells, g_hash_table_unref);
  g_clear_pointer (&self->selected, g_hash_table_unref);
  G_OBJECT_CLASS (pod_subscriptions_parent_class)->dispose (object);
}

static void
pod_subscriptions_class_init (PodSubscriptionsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_subscriptions_dispose;
  widget_class->unmap = pod_subscriptions_unmap;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
}

static void
pod_subscriptions_init (PodSubscriptions *self)
{
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *button;
  g_autoptr (GtkListItemFactory) grid_factory = NULL;
  g_autoptr (GtkListItemFactory) list_factory = NULL;

  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-page");
  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-subscriptions");
  self->cells = g_hash_table_new (NULL, NULL);
  self->selected = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->feeds = g_list_store_new (POD_TYPE_FEED);
  self->columns = g_settings_get_uint (pod_settings (), "subscriptions-columns");

  self->bar = vibeos_top_bar_new (_("Subscriptions"));
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "pod-search-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_search), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "vibeos-refresh-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Refresh"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_refresh), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_more), self);
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (self->bar), "pod-played-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Mark all as played"),
                                  -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_played), self);
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (self->bar), "pod-delete-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Remove podcasts"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_remove), self);
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (self->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_more), self);
  g_signal_connect (self->bar, "selection-closed", G_CALLBACK (on_selection_closed), self);
  gtk_box_append (GTK_BOX (column), self->bar);

  /* the grid and the list, both kept: the scroll view shows one */
  grid_factory = factory_new (self, TRUE);
  self->grid = g_object_ref_sink (gtk_grid_view_new (GTK_SELECTION_MODEL (gtk_no_selection_new (
                                                       g_object_ref (G_LIST_MODEL (self->feeds)))),
                                                     g_object_ref (grid_factory)));
  gtk_grid_view_set_max_columns (GTK_GRID_VIEW (self->grid), 24);
  gtk_grid_view_set_min_columns (GTK_GRID_VIEW (self->grid), 1);
  /* columns from the tiles' least width */
  gtk_scrollable_set_hscroll_policy (GTK_SCROLLABLE (self->grid), GTK_SCROLL_MINIMUM);
  gtk_widget_add_css_class (self->grid, "pod-subs-grid");
  list_factory = factory_new (self, FALSE);
  self->list = g_object_ref_sink (gtk_list_view_new (GTK_SELECTION_MODEL (gtk_no_selection_new (
                                                       g_object_ref (G_LIST_MODEL (self->feeds)))),
                                                     g_object_ref (list_factory)));
  gtk_widget_add_css_class (self->list, "pod-subs-list");
  self->scroll = pod_scroll_new (self->grid);
  gtk_box_append (GTK_BOX (column), self->scroll);
  self->empty = pod_empty_new ("pod-subscriptions-symbolic", _("No subscriptions"),
                               _("Podcasts you subscribe to show here. Tap + to find one."));
  /* in a scroller: a phone on its side leaves it less than its height */
  self->empty_scroll = pod_scroll_new (self->empty);
  gtk_widget_set_vexpand (self->empty_scroll, TRUE);
  gtk_box_append (GTK_BOX (column), self->empty_scroll);

  self->overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (self->overlay), column);
  /* Material's FAB: a rounded square in the primary container's colour */
  self->fab = vibeos_fab_new ("pod-add-symbolic", FALSE);
  gtk_widget_add_css_class (self->fab, "pod-fab");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->fab), VIBEOS_RIPPLE_BOUNDED, 16);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (self->fab), VIBEOS_PRIMARY_CONTAINER, TRUE);
  gtk_widget_set_halign (self->fab, GTK_ALIGN_END);
  gtk_widget_set_valign (self->fab, GTK_ALIGN_END);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->fab), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Add podcast"), -1);
  g_signal_connect (self->fab, "clicked", G_CALLBACK (on_add), self);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), self->fab);
  gtk_widget_set_parent (self->overlay, GTK_WIDGET (self));

  g_signal_connect (pod_store_get_default (), "feeds-changed", G_CALLBACK (on_store_changed), self);
  g_signal_connect (pod_store_get_default (), "episodes-changed", G_CALLBACK (on_store_changed), self);
  g_signal_connect (pod_settings (), "changed", G_CALLBACK (on_setting_changed), self);
  g_object_set_data (G_OBJECT (self), "pod-step", (gpointer) step);
  reload (self);
}

GtkWidget *
pod_subscriptions_new (void)
{
  return g_object_new (POD_TYPE_SUBSCRIPTIONS, NULL);
}
