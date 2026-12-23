/* pod-feed-page: see pod-feed-page.h */
#include "pod-feed-page.h"
#include "pod-actions.h"
#include "pod-episode-page.h"
#include "pod-parse.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-subscriptions.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

#define BAND       56           /* the darker band at the header's foot, where its buttons are */
#define BLUR       28           /* the blur of the cover behind the header */
#define FADE       24           /* the scroll over which the bar takes its fill */
#define COVER_MARGIN 16         /* under the header's cover (feeds.css) */

/* ---- the cover blurred behind the header ---------------------------------------------------------------------- */

#define POD_TYPE_BACKDROP (pod_backdrop_get_type ())
G_DECLARE_FINAL_TYPE (PodBackdrop, pod_backdrop, POD, BACKDROP, GtkWidget)

struct _PodBackdrop {
  GtkWidget     parent_instance;
  char         *url, *title;
  GdkTexture   *texture;
  GCancellable *cancellable;
};

G_DEFINE_FINAL_TYPE (PodBackdrop, pod_backdrop, GTK_TYPE_WIDGET)

static void
pod_backdrop_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodBackdrop *self = POD_BACKDROP (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  graphene_rect_t bounds = GRAPHENE_RECT_INIT (0, 0, w, h);

  gtk_snapshot_push_clip (snapshot, &bounds);
  if (self->texture)
    {
      /* the picture larger than the header, so that the blur's soft edge is outside it */
      float side = MAX (w, h) + 4 * BLUR;

      gtk_snapshot_push_blur (snapshot, BLUR);
      gtk_snapshot_append_scaled_texture (snapshot, self->texture, GSK_SCALING_FILTER_LINEAR,
                                          &GRAPHENE_RECT_INIT ((w - side) / 2, (h - side) / 2, side, side));
      gtk_snapshot_pop (snapshot);
    }
  else
    {
      GdkRGBA tint = pod_tint_for (self->title);

      gtk_snapshot_append_color (snapshot, &tint, &bounds);
    }
  /* darkened, so that white text reads over any picture, and darker still in the band */
  gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 0, 0, 0, 0.42f }, &bounds);
  gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 0, 0, 0, 0.3f }, &GRAPHENE_RECT_INIT (0, h - BAND, w, BAND));
  gtk_snapshot_pop (snapshot);
  GTK_WIDGET_CLASS (pod_backdrop_parent_class)->snapshot (widget, snapshot);
}

static void
on_backdrop_texture (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) texture = pod_texture_load_finish (result, &error);
  PodBackdrop *self;

  self = POD_BACKDROP (data);
  if (texture && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    {
      g_set_object (&self->texture, texture);
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
  g_object_unref (self);
}

static void
pod_backdrop_set (PodBackdrop *self, const char *url, const char *title)
{
  if (g_strcmp0 (title, self->title))
    {
      g_free (self->title);
      self->title = g_strdup (title);
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
  if (!g_strcmp0 (url, self->url))
    return;
  g_free (self->url);
  self->url = g_strdup (url);
  g_clear_object (&self->texture);
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  if (url && *url)
    {
      self->cancellable = g_cancellable_new ();
      /* small: it is blurred */
      pod_texture_load (url, 96, self->cancellable, on_backdrop_texture, g_object_ref (self));
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
pod_backdrop_dispose (GObject *object)
{
  PodBackdrop *self = POD_BACKDROP (object);
  GtkWidget *child;

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->texture);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (pod_backdrop_parent_class)->dispose (object);
}

static void
pod_backdrop_finalize (GObject *object)
{
  PodBackdrop *self = POD_BACKDROP (object);

  g_free (self->url);
  g_free (self->title);
  G_OBJECT_CLASS (pod_backdrop_parent_class)->finalize (object);
}

static void
pod_backdrop_class_init (PodBackdropClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_backdrop_dispose;
  G_OBJECT_CLASS (klass)->finalize = pod_backdrop_finalize;
  widget_class->snapshot = pod_backdrop_snapshot;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podbackdrop");
}

static void
pod_backdrop_init (PodBackdrop *self)
{
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

/* ---- small parts ------------------------------------------------------------------------------------------------- */

static GtkWidget *
label_new (const char *text, const char *css, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
    }
  else
    gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  if (css)
    gtk_widget_add_css_class (label, css);
  return label;
}

static GtkWidget *
icon_button (const char *icon, const char *label)
{
  GtkWidget *button = vibeos_icon_button_new (icon);

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  return button;
}

static void
copy_text (GtkWidget *from, const char *text, const char *toast)
{
  gdk_clipboard_set_text (gtk_widget_get_clipboard (from), text);
  pod_window_toast (from, toast);
}

/* "en-US" as a language list names it: "English (United States)" */
static char *
language_name (const char *code)
{
  g_auto (GStrv) parts = NULL;
  g_autofree char *posix = NULL, *in = NULL;
  char *name;

  if (!code || !*code)
    return NULL;
  parts = g_strsplit_set (code, "-_", 2);
  {
    g_autofree char *language = g_ascii_strdown (parts[0], -1);
    g_autofree char *region = parts[1] ? g_ascii_strup (parts[1], -1) : NULL;

    posix = region ? g_strdup_printf ("%s_%s", language, region) : g_steal_pointer (&language);
  }
  in = vibeos_locale_id ();
  name = vibeos_locale_name (posix, in);
  return name ? name : g_strdup (code);
}

/* the feed's podcast:funding, as PodLink */
static GPtrArray *
funding_links (PodFeed *feed)
{
  GPtrArray *links = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_link_free);
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root;

  if (!feed->funding || !*feed->funding || !json_parser_load_from_data (parser, feed->funding, -1, NULL))
    return links;
  root = json_parser_get_root (parser);
  if (!JSON_NODE_HOLDS_ARRAY (root))
    return links;
  for (guint i = 0; i < json_array_get_length (json_node_get_array (root)); i++)
    {
      JsonNode *node = json_array_get_element (json_node_get_array (root), i);
      JsonObject *o = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
      const char *url = o ? json_object_get_string_member_with_default (o, "url", NULL) : NULL;

      if (url && *url)
        g_ptr_array_add (links, pod_link_new (url, json_object_get_string_member_with_default (o, "text", NULL)));
    }
  return links;
}

/* ---- the filters and sorts a podcast's episodes can have --------------------------------------------------------- */

static const struct {
  guint       bit, opposite;
  const char *label;
} filters[] = {
  { POD_FILTER_UNPLAYED, POD_FILTER_PLAYED, N_("Unplayed") },
  { POD_FILTER_PLAYED, POD_FILTER_UNPLAYED, N_("Played") },
  { POD_FILTER_PAUSED, 0, N_("Started") },
  { POD_FILTER_NEW, 0, N_("New") },
  { POD_FILTER_DOWNLOADED, POD_FILTER_NOT_DOWNLOADED, N_("Downloaded") },
  { POD_FILTER_NOT_DOWNLOADED, POD_FILTER_DOWNLOADED, N_("Not downloaded") },
  { POD_FILTER_QUEUED, POD_FILTER_NOT_QUEUED, N_("In the queue") },
  { POD_FILTER_NOT_QUEUED, POD_FILTER_QUEUED, N_("Not in the queue") },
  { POD_FILTER_FAVORITE, 0, N_("Favorites") },
};

static const struct {
  PodSort     sort;
  const char *label;
} sorts[] = {
  { POD_SORT_DATE_NEW, N_("Newest first") },
  { POD_SORT_DATE_OLD, N_("Oldest first") },
  { POD_SORT_TITLE_AZ, N_("Title, A to Z") },
  { POD_SORT_TITLE_ZA, N_("Title, Z to A") },
  { POD_SORT_DURATION_SHORT, N_("Shortest first") },
  { POD_SORT_DURATION_LONG, N_("Longest first") },
};

/* "Unplayed, Downloaded" */
static char *
filter_text (guint filter)
{
  GString *text = g_string_new (NULL);

  for (guint i = 0; i < G_N_ELEMENTS (filters); i++)
    if (filter & filters[i].bit)
      g_string_append_printf (text, "%s%s", text->len ? ", " : "", _(filters[i].label));
  return g_string_free (text, FALSE);
}

/* ==== the podcast's page ========================================================================================== */

struct _PodFeedPage {
  GtkWidget     parent_instance;
  gint64        feed_id;
  PodFeed      *feed;
  GtkWidget    *overlay, *scroll, *view, *bar;
  GtkWidget    *header, *backdrop, *cover, *title, *author, *error_row, *filter_row, *filter_label, *empty;
  GtkWidget    *search, *found_view;
  GListStore   *items;          /* the podcast (the header), then its episodes */
  GListStore   *found;          /* the search's episodes */
  GHashTable   *rows;           /* the episode rows bound now */
  GHashTable   *selected;       /* the ids of the episodes selected */
  gboolean      selecting, bar_titled;
  int           header_height;
  VibeosLayout *layout;
  guint         reload_idle;    /* the episodes asked for again, once for a turn's changes */
  gboolean      dirty;          /* changed while not showing: asked for again once it shows */
};

#define POD_TYPE_FEED_PAGE (pod_feed_page_get_type ())
G_DECLARE_FINAL_TYPE (PodFeedPage, pod_feed_page, POD, FEED_PAGE, GtkWidget)
G_DEFINE_FINAL_TYPE (PodFeedPage, pod_feed_page, GTK_TYPE_WIDGET)

static void update_bar (PodFeedPage *self);
static void update_selection (PodFeedPage *self);

/* ---- the header ---------------------------------------------------------------------------------------------- */

static void
update_header (PodFeedPage *self)
{
  PodFeed *feed = self->feed;
  guint episodes = g_list_model_get_n_items (G_LIST_MODEL (self->items)) - 1;

  if (!feed)
    return;
  pod_backdrop_set (POD_BACKDROP (self->backdrop), feed->image, pod_feed_get_title (feed));
  pod_cover_set (POD_COVER (self->cover), feed->image, pod_feed_get_title (feed));
  gtk_label_set_text (GTK_LABEL (self->title), pod_feed_get_title (feed));
  gtk_label_set_text (GTK_LABEL (self->author), feed->author ? feed->author : "");
  gtk_widget_set_visible (self->author, feed->author && *feed->author);
  gtk_widget_set_visible (self->error_row, feed->error != NULL);
  if (feed->episode_filter)
    {
      g_autofree char *list = filter_text (feed->episode_filter);
      /* TRANSLATORS: the line over a podcast's episodes when a filter is on; %s is "Unplayed, Downloaded" */
      g_autofree char *text = g_strdup_printf (_("Filtered: %s"), list);

      gtk_label_set_text (GTK_LABEL (self->filter_label), text);
    }
  gtk_widget_set_visible (self->filter_row, feed->episode_filter != 0);
  gtk_label_set_text (GTK_LABEL (self->empty), feed->episode_filter ? _("No episodes match the filter")
                                                                    : _("This podcast has no episodes yet"));
  gtk_widget_set_visible (self->empty, episodes == 0);
  /* a new name in the bar too */
  if (self->bar_titled && !self->selecting)
    vibeos_top_bar_set_title (VIBEOS_TOP_BAR (self->bar), pod_feed_get_title (feed));
  update_bar (self);
}

static void
on_info (GtkWidget *button, PodFeedPage *self)
{
  pod_window_push (GTK_WIDGET (self), pod_feed_info_page_new (self->feed_id));
}

static void
on_settings (GtkWidget *button, PodFeedPage *self)
{
  pod_window_push (GTK_WIDGET (self), pod_feed_settings_page_new (self->feed_id));
}

static void
on_retry (GtkWidget *button, PodFeedPage *self)
{
  pod_refresher_refresh_feed (pod_refresher_get_default (), self->feed_id);
  pod_window_toast (GTK_WIDGET (self), _("Looking for new episodes…"));
}

static void
on_clear_filter (GtkWidget *button, PodFeedPage *self)
{
  if (!self->feed)
    return;
  self->feed->episode_filter = 0;
  pod_store_save_feed_settings (pod_store_get_default (), self->feed);
}

/* a line under the header: an icon, a text, and a text button at its end */
static GtkWidget *
notice_new (const char *icon, const char *text, const char *button_label, GCallback clicked, PodFeedPage *self,
            GtkWidget **label_out)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *label = label_new (text, "pod-feed-notice-text", TRUE), *button = vibeos_text_button_new (button_label);

  gtk_widget_add_css_class (row, "pod-feed-notice");
  gtk_widget_set_valign (image, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), image);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_set_valign (label, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), label);
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  g_signal_connect (button, "clicked", clicked, self);
  gtk_box_append (GTK_BOX (row), button);
  if (label_out)
    *label_out = label;
  return pod_clamp (row);
}

static GtkWidget *
header_new (PodFeedPage *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2), *buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *button;

  gtk_widget_add_css_class (box, "pod-feed-header");
  self->backdrop = g_object_new (POD_TYPE_BACKDROP, NULL);
  gtk_widget_add_css_class (self->backdrop, "pod-feed-backdrop");

  /* under the top bar: the cover at the start, reaching into the band; beside it the title and the author above
   * the band, and in the band the buttons for its info and its settings */
  gtk_widget_add_css_class (content, "pod-feed-header-content");
  self->cover = pod_cover_new (0);
  gtk_widget_add_css_class (self->cover, "pod-feed-cover");
  pod_cover_set_radius (POD_COVER (self->cover), 12);
  gtk_widget_set_size_request (self->cover, 104, 104 + COVER_MARGIN);
  gtk_widget_set_valign (self->cover, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (row), self->cover);
  self->title = label_new (NULL, "pod-feed-title", TRUE);
  gtk_label_set_lines (GTK_LABEL (self->title), 3);
  gtk_label_set_ellipsize (GTK_LABEL (self->title), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), self->title);
  self->author = label_new (NULL, "pod-feed-author", FALSE);
  gtk_box_append (GTK_BOX (text), self->author);
  gtk_widget_set_valign (text, GTK_ALIGN_END);
  gtk_widget_set_vexpand (text, TRUE);
  gtk_widget_add_css_class (text, "pod-feed-header-text");
  gtk_box_append (GTK_BOX (side), text);
  gtk_widget_add_css_class (buttons, "pod-feed-header-buttons");
  gtk_widget_set_halign (buttons, GTK_ALIGN_END);
  button = icon_button ("pod-info-symbolic", _("Podcast info"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_info), self);
  gtk_box_append (GTK_BOX (buttons), button);
  button = icon_button ("pod-settings-symbolic", _("Podcast settings"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_settings), self);
  gtk_box_append (GTK_BOX (buttons), button);
  gtk_box_append (GTK_BOX (side), buttons);
  gtk_widget_set_hexpand (side, TRUE);
  gtk_box_append (GTK_BOX (row), side);
  gtk_box_append (GTK_BOX (content), pod_clamp (row));
  gtk_widget_set_parent (content, self->backdrop);
  gtk_box_append (GTK_BOX (box), self->backdrop);

  self->error_row = notice_new ("pod-error-symbolic", _("The last refresh failed"), _("Retry"), G_CALLBACK (on_retry),
                                self, NULL);
  gtk_widget_add_css_class (self->error_row, "pod-feed-error");
  gtk_box_append (GTK_BOX (box), self->error_row);
  self->filter_row = notice_new ("pod-filter-symbolic", NULL, _("Clear"), G_CALLBACK (on_clear_filter), self,
                                 &self->filter_label);
  gtk_box_append (GTK_BOX (box), self->filter_row);
  self->empty = label_new (NULL, "pod-feed-empty", TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->empty), 0.5);
  gtk_label_set_justify (GTK_LABEL (self->empty), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), self->empty);
  return box;
}

/* a tablet's larger cover (not a phone's on its side, whose height the header would take); its height takes in its
 * margin under it (feeds.css), as a size request does */
static void
on_layout_changed (VibeosLayout *layout, PodFeedPage *self)
{
  int side = vibeos_layout_is_tablet (layout) ? 136 : 104;

  gtk_widget_set_size_request (self->cover, side, side + COVER_MARGIN);
}

/* ---- the top bar over the header ---------------------------------------------------------------------------------- */

static void
update_bar (PodFeedPage *self)
{
  GtkAdjustment *adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroll));
  double value = adjustment ? gtk_adjustment_get_value (adjustment) : 0, t;
  int height = gtk_widget_get_height (self->backdrop);
  GdkRGBA fill = vibeos_color (VIBEOS_SURFACE);
  const char *title = self->feed ? pod_feed_get_title (self->feed) : "";

  /* the header's height, kept while it is scrolled out of the list */
  if (height > 0 && gtk_widget_get_parent (self->header))
    self->header_height = height;
  height = self->header_height ? self->header_height : 200;
  /* clear over the header; its fill and title as the header's foot goes under it */
  t = self->selecting ? 1 : CLAMP ((value - (height - VIBEOS_TOP_BAR_HEIGHT - FADE)) / FADE, 0, 1);
  fill.alpha *= t;
  vibeos_top_bar_set_fill (VIBEOS_TOP_BAR (self->bar), &fill);
  if (t >= 1)
    gtk_widget_remove_css_class (self->bar, "pod-over-header");
  else
    gtk_widget_add_css_class (self->bar, "pod-over-header");
  if (!self->selecting && self->bar_titled != (t >= 1))
    {
      self->bar_titled = t >= 1;
      vibeos_top_bar_set_title (VIBEOS_TOP_BAR (self->bar), t >= 1 ? title : "");
    }
}

static void
on_scrolled (GtkAdjustment *adjustment, PodFeedPage *self)
{
  update_bar (self);
}

/* ---- the episodes ---------------------------------------------------------------------------------------------- */

static gboolean
episode_selected (PodFeedPage *self, PodEpisode *episode)
{
  return episode && g_hash_table_contains (self->selected, &episode->id);
}

static void
update_rows (PodFeedPage *self)
{
  GHashTableIter iter;
  gpointer row;

  g_hash_table_iter_init (&iter, self->rows);
  while (g_hash_table_iter_next (&iter, &row, NULL))
    {
      PodEpisode *e = pod_episode_row_get_episode (row);

      pod_episode_row_set_selecting (row, self->selecting, episode_selected (self, e));
    }
}

static void
toggle_selected (PodFeedPage *self, PodEpisode *episode)
{
  if (g_hash_table_contains (self->selected, &episode->id))
    g_hash_table_remove (self->selected, &episode->id);
  else
    g_hash_table_add (self->selected, g_memdup2 (&episode->id, sizeof episode->id));
  update_selection (self);
}

static void
set_selecting (PodFeedPage *self, gboolean selecting)
{
  self->selecting = selecting;
  if (!selecting)
    g_hash_table_remove_all (self->selected);
  update_selection (self);
}

static void
on_row_activate (PodEpisodeRow *row, PodFeedPage *self)
{
  PodEpisode *episode = pod_episode_row_get_episode (row);

  if (!episode)
    return;
  if (self->selecting)
    toggle_selected (self, episode);
  else
    pod_window_push_from (GTK_WIDGET (self), pod_episode_page_new (episode), GTK_WIDGET (row));
}

/* held: selection mode, from this one (as the original's lists start it) */
static void
on_row_menu (PodEpisodeRow *row, PodFeedPage *self)
{
  PodEpisode *episode = pod_episode_row_get_episode (row);

  if (!episode)
    return;
  if (self->selecting)
    {
      toggle_selected (self, episode);
      return;
    }
  /* not from the search: its results have no selection mode */
  if (self->search && gtk_widget_is_ancestor (GTK_WIDGET (row), self->search))
    {
      pod_action_episode_menu (GTK_WIDGET (self), GTK_WIDGET (row), episode);
      return;
    }
  g_hash_table_add (self->selected, g_memdup2 (&episode->id, sizeof episode->id));
  set_selecting (self, TRUE);
}

static void
on_row_toggled (PodEpisodeRow *row, PodFeedPage *self)
{
  PodEpisode *episode = pod_episode_row_get_episode (row);

  if (episode)
    toggle_selected (self, episode);
}

static void
item_setup (GtkSignalListItemFactory *factory, GtkListItem *item, PodFeedPage *self)
{
  GtkWidget *row = pod_episode_row_new (POD_ROW_COVER), *cell = pod_clamp (row);

  g_object_set_data (G_OBJECT (cell), "pod-row", row);
  g_signal_connect (row, "activate", G_CALLBACK (on_row_activate), self);
  g_signal_connect (row, "menu", G_CALLBACK (on_row_menu), self);
  g_signal_connect (row, "toggled", G_CALLBACK (on_row_toggled), self);
  /* held while the header takes the item's place */
  g_object_set_data_full (G_OBJECT (item), "pod-cell", g_object_ref_sink (cell), g_object_unref);
  gtk_list_item_set_child (item, cell);
  gtk_list_item_set_activatable (item, FALSE);
  gtk_list_item_set_selectable (item, FALSE);
  gtk_list_item_set_focusable (item, FALSE);
}

static void
item_bind (GtkSignalListItemFactory *factory, GtkListItem *item, PodFeedPage *self)
{
  GObject *object = gtk_list_item_get_item (item);
  GtkWidget *cell = g_object_get_data (G_OBJECT (item), "pod-cell"), *row;

  if (POD_IS_FEED (object))
    {
      gtk_list_item_set_child (item, self->header);
      return;
    }
  if (gtk_list_item_get_child (item) != cell)
    gtk_list_item_set_child (item, cell);
  row = g_object_get_data (G_OBJECT (cell), "pod-row");
  pod_episode_row_set_episode (POD_EPISODE_ROW (row), POD_EPISODE (object));
  pod_episode_row_set_selecting (POD_EPISODE_ROW (row), self->selecting,
                                 episode_selected (self, POD_EPISODE (object)));
  if (self->rows)
    g_hash_table_add (self->rows, row);
}

static void
item_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, PodFeedPage *self)
{
  GtkWidget *cell = g_object_get_data (G_OBJECT (item), "pod-cell"), *row;

  if (gtk_list_item_get_child (item) != cell)
    {
      gtk_list_item_set_child (item, cell);
      return;
    }
  row = g_object_get_data (G_OBJECT (cell), "pod-row");
  if (self->rows)
    g_hash_table_remove (self->rows, row);
  pod_episode_row_set_episode (POD_EPISODE_ROW (row), NULL);
}

static GtkWidget *
list_view_new (PodFeedPage *self, GListModel *model)
{
  g_autoptr (GtkListItemFactory) factory = gtk_signal_list_item_factory_new ();
  GtkWidget *view;

  g_signal_connect (factory, "setup", G_CALLBACK (item_setup), self);
  g_signal_connect (factory, "bind", G_CALLBACK (item_bind), self);
  g_signal_connect (factory, "unbind", G_CALLBACK (item_unbind), self);
  view = gtk_list_view_new (GTK_SELECTION_MODEL (gtk_no_selection_new (g_object_ref (model))),
                            g_object_ref (factory));
  gtk_widget_add_css_class (view, "pod-feed-list");
  return view;
}

/* `episodes` in place of what `store` has from `offset` on, changing only what differs, so that the rows of the
 * episodes that stay where they were are not bound again and the list keeps its place */
static void
splice_from (GListStore *store, guint offset, GPtrArray *episodes)
{
  guint old = g_list_model_get_n_items (G_LIST_MODEL (store)) - offset, n = episodes->len, head = 0, tail = 0;

  while (head < old && head < n)
    {
      g_autoptr (GObject) item = g_list_model_get_item (G_LIST_MODEL (store), offset + head);

      if (item != episodes->pdata[head])
        break;
      head++;
    }
  while (tail < old - head && tail < n - head)
    {
      g_autoptr (GObject) item = g_list_model_get_item (G_LIST_MODEL (store), offset + old - 1 - tail);

      if (item != episodes->pdata[n - 1 - tail])
        break;
      tail++;
    }
  if (old - head - tail || n - head - tail)
    g_list_store_splice (store, offset + head, old - head - tail, episodes->pdata + head, n - head - tail);
}

static void
reload (PodFeedPage *self)
{
  PodQuery query = { .feed_id = self->feed_id };
  g_autoptr (GPtrArray) episodes = NULL;

  if (!self->feed)
    return;
  query.filter = self->feed->episode_filter;
  query.sort = self->feed->episode_sort;
  episodes = pod_store_episodes (pod_store_get_default (), &query);
  splice_from (self->items, 1, episodes);
  update_header (self);
  if (self->selecting)
    update_selection (self);
}

static void
reload_found (PodFeedPage *self)
{
  const char *text = self->search ? vibeos_search_view_get_text (VIBEOS_SEARCH_VIEW (self->search)) : NULL;
  PodQuery query = { .feed_id = self->feed_id, .sort = POD_SORT_DATE_NEW, .search = text };
  g_autoptr (GPtrArray) episodes = NULL;

  if (!self->found)
    return;
  if (!text || !*text)
    episodes = g_ptr_array_new ();
  else
    episodes = pod_store_episodes (pod_store_get_default (), &query);
  splice_from (self->found, 0, episodes);
}

static void
on_feed_changed (PodFeed *feed, PodFeedPage *self)
{
  reload (self);
}

static gboolean
reload_now (gpointer data)
{
  PodFeedPage *self = data;

  self->reload_idle = 0;
  self->dirty = FALSE;
  reload (self);
  reload_found (self);
  return G_SOURCE_REMOVE;
}

/* The store's changes, coalesced: a download starting or ending tells "episodes-changed" and "queue-changed" in one
 * turn, and every list of 1000 episodes asks for them all again; this one does it once, after, and only while it
 * shows (a page under another waits until it shows again). Only the episodes that differ change in the list
 * (splice_from), so the rows in view stay where they are. */
static void
on_episodes_changed (PodStore *store, PodFeedPage *self)
{
  if (!gtk_widget_get_mapped (GTK_WIDGET (self)))
    {
      self->dirty = TRUE;
      return;
    }
  if (!self->reload_idle)
    self->reload_idle = g_idle_add (reload_now, self);
}

static void
on_feeds_changed (PodStore *store, PodFeedPage *self)
{
  /* re-read: the counts and the refresh's error; NULL once it is removed */
  g_autoptr (PodFeed) feed = pod_store_feed (store, self->feed_id);

  if (feed)
    update_header (self);
}

/* ---- selection mode --------------------------------------------------------------------------------------------- */

static void
update_selection (PodFeedPage *self)
{
  guint n = g_hash_table_size (self->selected);

  if (self->selecting)
    {
      g_autofree char *title = g_strdup_printf (g_dngettext (NULL, "%u selected", "%u selected", n), n);

      vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (self->bar), title);
    }
  else
    vibeos_top_bar_set_selection (VIBEOS_TOP_BAR (self->bar), NULL);
  update_rows (self);
  update_bar (self);
}

static GPtrArray *
selected_episodes (PodFeedPage *self)
{
  GPtrArray *episodes = g_ptr_array_new_with_free_func (g_object_unref);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->items));

  for (guint i = 1; i < n; i++)
    {
      PodEpisode *e = g_list_model_get_item (G_LIST_MODEL (self->items), i);

      if (episode_selected (self, e))
        g_ptr_array_add (episodes, e);
      else
        g_object_unref (e);
    }
  return episodes;
}

static void
batch (PodFeedPage *self, PodBatch what)
{
  g_autoptr (GPtrArray) episodes = selected_episodes (self);

  if (!episodes->len)
    return;
  pod_action_batch (GTK_WIDGET (self), episodes, what);
  set_selecting (self, FALSE);
}

static void
on_selection_closed (VibeosTopBar *bar, PodFeedPage *self)
{
  set_selecting (self, FALSE);
}

static void
on_select_queue (GtkWidget *button, PodFeedPage *self)
{
  batch (self, POD_BATCH_QUEUE);
}

static void
on_select_download (GtkWidget *button, PodFeedPage *self)
{
  batch (self, POD_BATCH_DOWNLOAD);
}

static void
sel_played (gpointer data)
{
  batch (data, POD_BATCH_PLAYED);
}

static void
sel_unplayed (gpointer data)
{
  batch (data, POD_BATCH_UNPLAYED);
}

static void
sel_inbox (gpointer data)
{
  batch (data, POD_BATCH_INBOX_OUT);
}

static void
sel_unqueue (gpointer data)
{
  batch (data, POD_BATCH_UNQUEUE);
}

static void
sel_delete (gpointer data)
{
  batch (data, POD_BATCH_DELETE);
}

static void
sel_all (gpointer data)
{
  PodFeedPage *self = data;
  guint n = g_list_model_get_n_items (G_LIST_MODEL (self->items));

  for (guint i = 1; i < n; i++)
    {
      g_autoptr (PodEpisode) e = g_list_model_get_item (G_LIST_MODEL (self->items), i);

      if (!episode_selected (self, e))
        g_hash_table_add (self->selected, g_memdup2 (&e->id, sizeof e->id));
    }
  update_selection (self);
}

static void
sel_none (gpointer data)
{
  PodFeedPage *self = data;

  g_hash_table_remove_all (self->selected);
  update_selection (self);
}

static void
on_select_more (GtkWidget *button, PodFeedPage *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Mark as played"), sel_played, self);
  vibeos_menu_append (menu, _("Mark as unplayed"), sel_unplayed, self);
  vibeos_menu_append (menu, _("Remove from inbox"), sel_inbox, self);
  vibeos_menu_append (menu, _("Remove from queue"), sel_unqueue, self);
  vibeos_menu_append (menu, _("Delete downloads"), sel_delete, self);
  vibeos_menu_append (menu, _("Select all"), sel_all, self);
  vibeos_menu_append (menu, _("Select none"), sel_none, self);
  vibeos_menu_present (menu, button);
}

/* ---- search within the podcast ---------------------------------------------------------------------------------- */

static void
on_search_changed (VibeosSearchView *view, const char *text, PodFeedPage *self)
{
  reload_found (self);
}

static void
open_search (PodFeedPage *self, const char *text)
{
  if (!self->search)
    {
      GtkWidget *scroll;

      self->search = g_object_ref_sink (vibeos_search_view_new (_("Search this podcast")));
      self->found = g_list_store_new (POD_TYPE_EPISODE);
      self->found_view = list_view_new (self, G_LIST_MODEL (self->found));
      scroll = pod_scroll_new (self->found_view);
      vibeos_search_view_set_content (VIBEOS_SEARCH_VIEW (self->search), scroll);
      g_signal_connect (self->search, "search-changed", G_CALLBACK (on_search_changed), self);
    }
  if (self->selecting)
    set_selecting (self, FALSE);
  vibeos_search_view_open_in (VIBEOS_SEARCH_VIEW (self->search), GTK_OVERLAY (self->overlay));
  vibeos_search_view_set_text (VIBEOS_SEARCH_VIEW (self->search), text ? text : "");
  reload_found (self);
}

static void
on_search (GtkWidget *button, PodFeedPage *self)
{
  open_search (self, NULL);
}

/* ---- the filter ------------------------------------------------------------------------------------------------- */

static void
sync_chips (GtkWidget *box, guint filter)
{
  for (GtkWidget *child = gtk_widget_get_first_child (box); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *chip = GTK_IS_FLOW_BOX_CHILD (child) ? gtk_flow_box_child_get_child (GTK_FLOW_BOX_CHILD (child))
                                                      : child;
      guint bit = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "pod-bit"));
      gboolean on = (filter & bit) != 0;

      /* (its look is its :checked, libvibeos's vibeos-chip) */
      g_signal_handlers_block_matched (chip, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, box);
      gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (chip), on);
      g_signal_handlers_unblock_matched (chip, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, box);
    }
}

static void
on_chip_toggled (GtkToggleButton *chip, GtkWidget *box)
{
  PodFeedPage *self = g_object_get_data (G_OBJECT (box), "pod-page");
  guint bit = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "pod-bit"));
  guint opposite = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (chip), "pod-opposite"));

  if (!self || !self->feed)
    return;
  if (gtk_toggle_button_get_active (chip))
    self->feed->episode_filter = (self->feed->episode_filter | bit) & ~opposite;
  else
    self->feed->episode_filter &= ~bit;
  sync_chips (box, self->feed->episode_filter);
  pod_store_save_feed_settings (pod_store_get_default (), self->feed);
}

static void
on_filter_clear (GtkWidget *button, GtkWidget *box)
{
  PodFeedPage *self = g_object_get_data (G_OBJECT (box), "pod-page");

  if (!self || !self->feed)
    return;
  self->feed->episode_filter = 0;
  sync_chips (box, 0);
  pod_store_save_feed_settings (pod_store_get_default (), self->feed);
}

static void
open_filter (PodFeedPage *self)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Show episodes"));
  GtkWidget *box = gtk_flow_box_new (), *clear;

  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (box), GTK_SELECTION_NONE);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (box), 8);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (box), 8);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (box), 2);
  gtk_widget_add_css_class (box, "pod-feed-filter-chips");
  /* the page held while the dialog is open */
  g_object_set_data_full (G_OBJECT (box), "pod-page", g_object_ref (self), g_object_unref);
  for (guint i = 0; i < G_N_ELEMENTS (filters); i++)
    {
      GtkWidget *chip = pod_chip_new (_(filters[i].label));

      g_object_set_data (G_OBJECT (chip), "pod-bit", GUINT_TO_POINTER (filters[i].bit));
      g_object_set_data (G_OBJECT (chip), "pod-opposite", GUINT_TO_POINTER (filters[i].opposite));
      gtk_widget_set_halign (chip, GTK_ALIGN_START);
      g_signal_connect (chip, "toggled", G_CALLBACK (on_chip_toggled), box);
      gtk_flow_box_append (GTK_FLOW_BOX (box), chip);
    }
  sync_chips (box, self->feed ? self->feed->episode_filter : 0);
  vibeos_dialog_set_message (dialog, _("Only episodes that match every choice are listed."));
  vibeos_dialog_set_content (dialog, box);
  clear = vibeos_dialog_add_neutral_button (dialog, _("Clear"));
  g_signal_connect (clear, "clicked", G_CALLBACK (on_filter_clear), box);
  vibeos_dialog_add_button (dialog, _("Done"), VIBEOS_RESPONSE_OK);
  vibeos_dialog_present (dialog, GTK_WIDGET (self));
}

static void
on_filter (GtkWidget *button, PodFeedPage *self)
{
  open_filter (self);
}

/* ---- refresh and ⋮ --------------------------------------------------------------------------------------------- */

static void
on_refresh (GtkWidget *button, PodFeedPage *self)
{
  on_retry (button, self);
}

static void
on_sort_chosen (GtkWidget *from, guint index, gpointer data)
{
  PodFeedPage *self = POD_FEED_PAGE (from);

  if (!self->feed || index >= G_N_ELEMENTS (sorts))
    return;
  self->feed->episode_sort = sorts[index].sort;
  pod_store_save_feed_settings (pod_store_get_default (), self->feed);
}

static void
more_sort (gpointer data)
{
  PodFeedPage *self = data;
  const char *labels[G_N_ELEMENTS (sorts) + 1] = { NULL };
  guint selected = G_MAXUINT;

  for (guint i = 0; i < G_N_ELEMENTS (sorts); i++)
    {
      labels[i] = _(sorts[i].label);
      if (self->feed && (int) sorts[i].sort == self->feed->episode_sort)
        selected = i;
    }
  pod_choose (GTK_WIDGET (self), _("Sort episodes"), labels, selected, on_sort_chosen, NULL);
}

static void
more_played (gpointer data)
{
  PodFeedPage *self = data;

  pod_store_mark_all_played (pod_store_get_default (), self->feed_id);
  pod_window_toast (GTK_WIDGET (self), _("All its episodes are marked as played"));
}

static void
more_inbox (gpointer data)
{
  PodFeedPage *self = data;

  pod_store_clear_inbox (pod_store_get_default (), self->feed_id);
  pod_window_toast (GTK_WIDGET (self), _("Its episodes are out of the inbox"));
}

static void
more_select (gpointer data)
{
  set_selecting (data, TRUE);
}

static void
more_copy (gpointer data)
{
  PodFeedPage *self = data;

  if (self->feed && self->feed->url)
    copy_text (GTK_WIDGET (self), self->feed->url, _("Feed address copied"));
}

static void
more_website (gpointer data)
{
  PodFeedPage *self = data;

  if (self->feed)
    pod_action_open_url (GTK_WIDGET (self), self->feed->link);
}

static void
more_info (gpointer data)
{
  on_info (NULL, data);
}

static void
more_settings (gpointer data)
{
  on_settings (NULL, data);
}

static void rename_feed (GtkWidget *from, gint64 feed_id);

static void
more_rename (gpointer data)
{
  PodFeedPage *self = data;

  rename_feed (GTK_WIDGET (self), self->feed_id);
}

static void
more_remove (gpointer data)
{
  PodFeedPage *self = data;

  pod_action_remove_feed (GTK_WIDGET (self), self->feed_id);
}

static void
on_more (GtkWidget *button, PodFeedPage *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("Sort"), more_sort, self);
  vibeos_menu_append (menu, _("Select"), more_select, self);
  vibeos_menu_append (menu, _("Mark all as played"), more_played, self);
  if (self->feed && self->feed->n_new)
    vibeos_menu_append (menu, _("Remove all from inbox"), more_inbox, self);
  vibeos_menu_append (menu, _("Copy feed address"), more_copy, self);
  if (self->feed && self->feed->link && *self->feed->link)
    vibeos_menu_append (menu, _("Visit website"), more_website, self);
  vibeos_menu_append (menu, _("Podcast info"), more_info, self);
  vibeos_menu_append (menu, _("Podcast settings"), more_settings, self);
  vibeos_menu_append (menu, _("Rename"), more_rename, self);
  vibeos_menu_append (menu, _("Remove podcast"), more_remove, self);
  vibeos_menu_present (menu, button);
}

/* ---- steps (pod-window.h) --------------------------------------------------------------------------------------- */

static gboolean
step (GtkWidget *page, const char *what, const char *arg)
{
  PodFeedPage *self = POD_FEED_PAGE (page);

  if (!g_strcmp0 (what, "info"))
    on_info (NULL, self);
  else if (!g_strcmp0 (what, "podcast-settings"))
    on_settings (NULL, self);
  else if (!g_strcmp0 (what, "episode"))
    {
      guint n = (guint) g_ascii_strtoull (arg, NULL, 10) + 1;
      g_autoptr (PodEpisode) episode = NULL;

      if (n >= g_list_model_get_n_items (G_LIST_MODEL (self->items)))
        return FALSE;
      episode = g_list_model_get_item (G_LIST_MODEL (self->items), n);
      pod_window_open_episode (page, episode);
    }
  else if (!g_strcmp0 (what, "select"))
    {
      /* the second and third episodes */
      for (guint i = 2; i < 4 && i < g_list_model_get_n_items (G_LIST_MODEL (self->items)); i++)
        {
          g_autoptr (PodEpisode) e = g_list_model_get_item (G_LIST_MODEL (self->items), i);

          g_hash_table_add (self->selected, g_memdup2 (&e->id, sizeof e->id));
        }
      set_selecting (self, TRUE);
    }
  else if (!g_strcmp0 (what, "search"))
    open_search (self, arg);
  else if (!g_strcmp0 (what, "filter"))
    open_filter (self);
  else if (!g_strcmp0 (what, "scroll"))
    {
      GtkAdjustment *adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroll));

      /* the header under the bar */
      gtk_adjustment_set_value (adjustment, self->header_height ? self->header_height : 240);
    }
  else
    return FALSE;
  return TRUE;
}

/* ---- the page ---------------------------------------------------------------------------------------------------- */

static void
on_back (VibeosTopBar *bar, PodFeedPage *self)
{
  pod_window_pop (GTK_WIDGET (self));
}

static void
pod_feed_page_root (GtkWidget *widget)
{
  PodFeedPage *self = POD_FEED_PAGE (widget);

  GTK_WIDGET_CLASS (pod_feed_page_parent_class)->root (widget);
  self->layout = vibeos_layout_get (widget);
  if (self->layout)
    {
      g_object_ref (self->layout);
      g_signal_connect (self->layout, "changed", G_CALLBACK (on_layout_changed), self);
      on_layout_changed (self->layout, self);
    }
}

static void
pod_feed_page_unroot (GtkWidget *widget)
{
  PodFeedPage *self = POD_FEED_PAGE (widget);

  if (self->layout)
    {
      g_signal_handlers_disconnect_by_data (self->layout, self);
      g_clear_object (&self->layout);
    }
  GTK_WIDGET_CLASS (pod_feed_page_parent_class)->unroot (widget);
}

static void
pod_feed_page_map (GtkWidget *widget)
{
  PodFeedPage *self = POD_FEED_PAGE (widget);

  GTK_WIDGET_CLASS (pod_feed_page_parent_class)->map (widget);
  if (self->dirty && !self->reload_idle)
    reload_now (self);
}

static void
pod_feed_page_dispose (GObject *object)
{
  PodFeedPage *self = POD_FEED_PAGE (object);

  g_clear_handle_id (&self->reload_idle, g_source_remove);
  g_signal_handlers_disconnect_by_data (pod_store_get_default (), self);
  if (self->feed)
    g_signal_handlers_disconnect_by_data (self->feed, self);
  if (self->search)
    {
      g_signal_handlers_disconnect_by_data (self->search, self);
      if (gtk_widget_get_parent (self->search))
        gtk_overlay_remove_overlay (GTK_OVERLAY (gtk_widget_get_parent (self->search)), self->search);
      g_clear_object (&self->search);
    }
  g_clear_pointer (&self->overlay, gtk_widget_unparent);
  g_clear_pointer (&self->rows, g_hash_table_unref);
  g_clear_pointer (&self->selected, g_hash_table_unref);
  g_clear_object (&self->header);
  g_clear_object (&self->items);
  g_clear_object (&self->found);
  g_clear_object (&self->feed);
  G_OBJECT_CLASS (pod_feed_page_parent_class)->dispose (object);
}

static void
pod_feed_page_class_init (PodFeedPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_feed_page_dispose;
  widget_class->root = pod_feed_page_root;
  widget_class->unroot = pod_feed_page_unroot;
  widget_class->map = pod_feed_page_map;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
}

static void
pod_feed_page_init (PodFeedPage *self)
{
  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-page");
  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-feed-page");
  self->rows = g_hash_table_new (NULL, NULL);
  self->selected = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->items = g_list_store_new (G_TYPE_OBJECT);
}

GtkWidget *
pod_feed_page_new (gint64 feed_id)
{
  PodFeedPage *self = g_object_new (POD_TYPE_FEED_PAGE, NULL);
  PodStore *store = pod_store_get_default ();
  GtkWidget *button;

  self->feed_id = feed_id;
  self->feed = pod_store_feed (store, feed_id);
  self->header = g_object_ref_sink (header_new (self));
  if (self->feed)
    g_list_store_append (self->items, self->feed);

  self->view = list_view_new (self, G_LIST_MODEL (self->items));
  self->scroll = pod_scroll_new (self->view);
  self->overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (self->overlay), self->scroll);

  /* the bar clear over the header (pod-over-header: its glyphs white), its fill and title once scrolled */
  self->bar = vibeos_top_bar_new (NULL);
  gtk_widget_add_css_class (self->bar, "pod-feed-bar");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (self->bar), TRUE);
  g_signal_connect (self->bar, "back", G_CALLBACK (on_back), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "pod-search-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Search this podcast"),
                                  -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_search), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "pod-filter-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Filter"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_filter), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "vibeos-refresh-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Refresh"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_refresh), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_more), self);
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (self->bar), "pod-queue-add-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Add to queue"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_queue), self);
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (self->bar), "pod-download-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Download"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_download), self);
  button = vibeos_top_bar_add_selection_action (VIBEOS_TOP_BAR (self->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_select_more), self);
  g_signal_connect (self->bar, "selection-closed", G_CALLBACK (on_selection_closed), self);
  gtk_widget_set_valign (self->bar, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), self->bar);
  gtk_widget_set_parent (self->overlay, GTK_WIDGET (self));

  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroll)), "value-changed",
                    G_CALLBACK (on_scrolled), self);
  if (self->feed)
    g_signal_connect (self->feed, "changed", G_CALLBACK (on_feed_changed), self);
  g_signal_connect (store, "episodes-changed", G_CALLBACK (on_episodes_changed), self);
  g_signal_connect (store, "queue-changed", G_CALLBACK (on_episodes_changed), self);
  g_signal_connect (store, "feeds-changed", G_CALLBACK (on_feeds_changed), self);
  g_object_set_data (G_OBJECT (self), "pod-step", (gpointer) step);
  reload (self);
  return GTK_WIDGET (self);
}

/* ==== renaming ====================================================================================================== */

typedef struct {
  gint64     feed_id;
  GtkWidget *entry;
} Rename;

static void
on_rename_answered (VibeosDialog *dialog, int response, Rename *r)
{
  if (response == VIBEOS_RESPONSE_OK)
    {
      g_autoptr (PodFeed) feed = pod_store_feed (pod_store_get_default (), r->feed_id);
      g_autofree char *name = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (r->entry))));

      if (feed)
        {
          g_free (feed->custom_title);
          /* the feed's own title again when it is emptied, or given back as it was */
          feed->custom_title = *name && g_strcmp0 (name, feed->title) ? g_steal_pointer (&name) : NULL;
          pod_store_save_feed_settings (pod_store_get_default (), feed);
        }
    }
  g_free (r);
}

static void
on_rename_activate (GtkEntry *entry, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
rename_feed (GtkWidget *from, gint64 feed_id)
{
  g_autoptr (PodFeed) feed = pod_store_feed (pod_store_get_default (), feed_id);
  VibeosDialog *dialog;
  Rename *r;

  if (!feed)
    return;
  dialog = vibeos_dialog_new (_("Rename podcast"));
  r = g_new0 (Rename, 1);
  r->feed_id = feed_id;
  r->entry = gtk_entry_new ();
  gtk_widget_add_css_class (r->entry, "vibeos-entry");
  gtk_editable_set_text (GTK_EDITABLE (r->entry), pod_feed_get_title (feed));
  gtk_entry_set_placeholder_text (GTK_ENTRY (r->entry), feed->title);
  g_signal_connect (r->entry, "activate", G_CALLBACK (on_rename_activate), dialog);
  vibeos_dialog_set_message (dialog, _("The name shown for it in the app. Empty, it is the podcast's own."));
  vibeos_dialog_set_content (dialog, r->entry);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Save"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_rename_answered), r);
  vibeos_dialog_present (dialog, from);
}

/* ==== the info page ================================================================================================= */

typedef struct {
  gint64     feed_id;
  PodFeed   *feed;
  GtkWidget *page, *content;
} Info;

static void
info_free (gpointer data)
{
  Info *info = data;

  if (info->feed)
    g_signal_handlers_disconnect_by_data (info->feed, info);
  g_signal_handlers_disconnect_by_data (pod_store_get_default (), info);
  g_clear_object (&info->feed);
  g_free (info);
}

static void
on_info_back (VibeosTopBar *bar, Info *info)
{
  pod_window_pop (info->page);
}

static gboolean
on_link (GtkLabel *label, const char *uri, gpointer data)
{
  pod_action_open_url (GTK_WIDGET (label), uri);
  return TRUE;
}

static void
on_copy_url (VibeosListRow *row, Info *info)
{
  if (info->feed && info->feed->url)
    copy_text (info->page, info->feed->url, _("Feed address copied"));
}

static void
on_open_row (VibeosListRow *row, Info *info)
{
  pod_action_open_url (info->page, g_object_get_data (G_OBJECT (row), "pod-url"));
}

static GtkWidget *
info_row (GtkWidget *list, const char *title, const char *summary)
{
  GtkWidget *row = vibeos_list_row_new (title, summary && *summary ? summary : NULL);

  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  return row;
}

static GtkWidget *
link_row (GtkWidget *list, Info *info, const char *title, const char *url)
{
  GtkWidget *row = vibeos_list_row_new (title, url);

  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (row), "pod-website-symbolic");
  g_object_set_data_full (G_OBJECT (row), "pod-url", g_strdup (url), g_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_open_row), info);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  return row;
}

static char *
format_when (gint64 unix_seconds)
{
  g_autoptr (GDateTime) when = NULL;

  if (unix_seconds <= 0)
    return g_strdup (_("Never"));
  when = g_date_time_new_from_unix_local (unix_seconds);
  return vibeos_format_date (when, "yMMMdjmm");
}

static void
fill_info (Info *info)
{
  PodFeed *feed = info->feed;
  GtkWidget *child, *head, *text, *cover, *list, *label;
  g_autoptr (GArray) stats = NULL;
  g_autoptr (GPtrArray) funding = NULL;
  PodFeedStats mine = { 0 };

  while ((child = gtk_widget_get_first_child (info->content)))
    gtk_box_remove (GTK_BOX (info->content), child);
  if (!feed)
    return;

  /* the cover, the title and the author */
  head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  gtk_widget_add_css_class (head, "pod-info-head");
  cover = pod_cover_new (96);
  pod_cover_set_radius (POD_COVER (cover), 12);
  pod_cover_set (POD_COVER (cover), feed->image, pod_feed_get_title (feed));
  gtk_widget_set_valign (cover, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (head), cover);
  text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (text), label_new (pod_feed_get_title (feed), "pod-info-title", TRUE));
  if (feed->author && *feed->author)
    gtk_box_append (GTK_BOX (text), label_new (feed->author, "pod-info-author", TRUE));
  gtk_box_append (GTK_BOX (head), text);
  gtk_box_append (GTK_BOX (info->content), head);

  /* what the podcast says of itself */
  if (feed->description && *feed->description)
    {
      g_autofree char *markup = pod_html_to_markup (feed->description, FALSE);

      label = label_new (_("Description"), "vibeos-card-list-header", FALSE);
      gtk_widget_add_css_class (label, "pod-info-section");
      gtk_box_append (GTK_BOX (info->content), label);
      /* (not selectable, and its links the app's own: a drag on it scrolls the page; ⋮ copies it) */
      label = label_new (NULL, "pod-info-description", TRUE);
      g_signal_connect (label, "activate-link", G_CALLBACK (on_link), NULL);
      pod_text_set_markup (GTK_LABEL (label), markup);
      gtk_box_append (GTK_BOX (info->content), label);
    }

  /* support it: podcast:funding */
  funding = funding_links (feed);
  if (funding->len)
    {
      list = vibeos_card_list_new ();
      vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _("Support"));
      for (guint i = 0; i < funding->len; i++)
        {
          PodLink *l = funding->pdata[i];
          GtkWidget *row = link_row (list, info, l->text && *l->text ? l->text : _("Support the podcast"), l->url);

          vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "pod-funding-symbolic");
        }
      gtk_box_append (GTK_BOX (info->content), list);
    }

  /* what was played of it */
  stats = pod_store_feed_stats (pod_store_get_default (), 0);
  for (guint i = 0; i < stats->len; i++)
    if (g_array_index (stats, PodFeedStats, i).feed_id == feed->id)
      mine = g_array_index (stats, PodFeedStats, i);
  list = vibeos_card_list_new ();
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _("Statistics"));
  {
    g_autofree char *played = pod_format_duration (mine.played_ms);
    g_autofree char *episodes = g_strdup_printf (g_dngettext (NULL, "%u of %u episode", "%u of %u episodes",
                                                              feed->n_episodes),
                                                 mine.episodes_played, feed->n_episodes);
    g_autofree char *size = pod_format_size (mine.downloaded_bytes);
    g_autofree char *downloads = mine.downloaded
                                   /* TRANSLATORS: "3 episodes, 120 MB" downloaded */
                                   ? g_strdup_printf (g_dngettext (NULL, "%u episode, %s", "%u episodes, %s",
                                                                   mine.downloaded), mine.downloaded, size)
                                   : g_strdup (_("None"));

    info_row (list, _("Time played"), *played ? played : _("None yet"));
    info_row (list, _("Episodes played"), episodes);
    info_row (list, _("Downloaded"), downloads);
  }
  gtk_box_append (GTK_BOX (info->content), list);

  /* where it comes from */
  list = vibeos_card_list_new ();
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), _("Details"));
  {
    GtkWidget *row = vibeos_list_row_new (_("Feed address"), feed->url);
    g_autofree char *language = language_name (feed->language);
    g_autofree char *refreshed = format_when (feed->last_update);

    vibeos_list_row_set_description (VIBEOS_LIST_ROW (row), feed->url);
    g_signal_connect (row, "clicked", G_CALLBACK (on_copy_url), info);
    vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
    if (feed->link && *feed->link)
      link_row (list, info, _("Website"), feed->link);
    if (language)
      info_row (list, _("Language"), language);
    info_row (list, _("Last refreshed"), refreshed);
    if (feed->error)
      {
        row = info_row (list, _("The last refresh failed"), feed->error);
        gtk_widget_add_css_class (row, "pod-info-error");
      }
  }
  gtk_box_append (GTK_BOX (info->content), list);
}

static void
on_info_feed_changed (gpointer object, Info *info)
{
  fill_info (info);
}

/* the description as text: on the page it is not selectable (a drag on it scrolls) */
static void
info_copy_description (gpointer data)
{
  Info *info = data;
  g_autofree char *text = NULL;

  if (!info->feed || !info->feed->description)
    return;
  text = pod_html_to_text (info->feed->description);
  if (*text)
    copy_text (info->page, text, _("Description copied"));
}

static void
info_copy_url (gpointer data)
{
  Info *info = data;

  if (info->feed && info->feed->url)
    copy_text (info->page, info->feed->url, _("Feed address copied"));
}

static void
on_info_more (GtkWidget *button, Info *info)
{
  VibeosMenu *menu = vibeos_menu_new ();

  if (info->feed && info->feed->description && *info->feed->description)
    vibeos_menu_append (menu, _("Copy description"), info_copy_description, info);
  vibeos_menu_append (menu, _("Copy feed address"), info_copy_url, info);
  vibeos_menu_present (menu, button);
}

GtkWidget *
pod_feed_info_page_new (gint64 feed_id)
{
  Info *info = g_new0 (Info, 1);
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new (_("Podcast info"));
  GtkWidget *button;

  info->feed_id = feed_id;
  info->feed = pod_store_feed (pod_store_get_default (), feed_id);
  info->page = page;
  g_object_set_data_full (G_OBJECT (page), "pod-info", info, info_free);
  gtk_widget_add_css_class (page, "pod-page");
  gtk_widget_add_css_class (page, "pod-info-page");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect (bar, "back", G_CALLBACK (on_info_back), info);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "pod-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_info_more), info);
  gtk_box_append (GTK_BOX (page), bar);
  info->content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (info->content, "pod-info-content");
  gtk_box_append (GTK_BOX (page), pod_scroll_new (pod_clamp (info->content)));
  if (info->feed)
    g_signal_connect (info->feed, "changed", G_CALLBACK (on_info_feed_changed), info);
  fill_info (info);
  return page;
}

/* ==== the podcast's settings ======================================================================================== */

typedef struct {
  gint64     feed_id;
  PodFeed   *feed;
  GtkWidget *page;
  GtkWidget *updated, *inbox, *download, *delete, *speed, *intro, *outro, *name;
} Prefs;

static void
prefs_free (gpointer data)
{
  Prefs *p = data;

  if (p->feed)
    g_signal_handlers_disconnect_by_data (p->feed, p);
  g_clear_object (&p->feed);
  g_free (p);
}

static void
save (Prefs *p)
{
  pod_store_save_feed_settings (pod_store_get_default (), p->feed);
}

static char *
seconds_text (int seconds)
{
  if (seconds <= 0)
    return g_strdup (_("Off"));
  /* TRANSLATORS: seconds skipped at an episode's start or end */
  return g_strdup_printf (g_dngettext (NULL, "%d second", "%d seconds", seconds), seconds);
}

static char *
speed_text (double speed)
{
  char number[G_ASCII_DTOSTR_BUF_SIZE];
  g_autofree char *text = NULL;

  /* "1", "1.5", "1.25" */
  g_snprintf (number, sizeof number, "%.2f", speed);
  g_strchomp (number);
  while (strchr (number, '.') && (number[strlen (number) - 1] == '0' || number[strlen (number) - 1] == '.'))
    number[strlen (number) - 1] = 0;
  /* TRANSLATORS: a playback speed: "1.25×" */
  return g_strdup_printf (_("%s×"), number);
}

static const char *
three_way (int value, gboolean app)
{
  if (value < 0)
    return app ? _("As in Settings: on") : _("As in Settings: off");
  return value ? _("Always") : _("Never");
}

static void
sync_prefs (Prefs *p)
{
  PodFeed *feed = p->feed;
  g_autofree char *intro = NULL, *outro = NULL, *speed = NULL;
  int cleanup = g_settings_get_int (pod_settings (), "episode-cleanup");

  if (!feed)
    return;
  vibeos_switch_set_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (p->updated)), feed->keep_updated);
  vibeos_switch_set_active (VIBEOS_SWITCH (vibeos_settings_row_get_switch (p->inbox)), feed->to_inbox);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->download),
                               three_way (feed->auto_download, g_settings_get_boolean (pod_settings (),
                                                                                       "auto-download")));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->delete), three_way (feed->auto_delete, cleanup != -1));
  if (feed->speed > 0)
    speed = speed_text (feed->speed);
  else
    {
      g_autofree char *app = speed_text (g_settings_get_double (pod_settings (), "speed"));

      /* TRANSLATORS: %s is the app's playback speed, "1×" */
      speed = g_strdup_printf (_("As in Settings: %s"), app);
    }
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->speed), speed);
  intro = seconds_text (feed->skip_intro);
  outro = seconds_text (feed->skip_outro);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->intro), intro);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->outro), outro);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->name), pod_feed_get_title (feed));
}

static void
on_prefs_feed_changed (PodFeed *feed, Prefs *p)
{
  sync_prefs (p);
}

static void
on_updated (VibeosSwitch *sw, GParamSpec *pspec, Prefs *p)
{
  if (p->feed && p->feed->keep_updated != vibeos_switch_get_active (sw))
    {
      p->feed->keep_updated = vibeos_switch_get_active (sw);
      save (p);
    }
}

static void
on_inbox (VibeosSwitch *sw, GParamSpec *pspec, Prefs *p)
{
  if (p->feed && p->feed->to_inbox != vibeos_switch_get_active (sw))
    {
      p->feed->to_inbox = vibeos_switch_get_active (sw);
      save (p);
    }
}

static void
on_picker_back (VibeosTopBar *bar, GtkWidget *picker)
{
  pod_window_pop (picker);
}

static void
push_picker (Prefs *p, const char *title, const char *const *labels, guint selected, VibeosSettingsPicked picked)
{
  GtkWidget *picker = vibeos_settings_picker_new (title, labels, selected, picked, p);

  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_picker_back), picker);
  /* the page under it (the settings) outlives it: its Prefs too */
  pod_window_push (p->page, picker);
}

/* the three choices: the app's setting (-1), always (1), never (0), in that order */
static int
three_way_value (guint index)
{
  return index == 0 ? -1 : index == 1 ? 1 : 0;
}

static guint
three_way_index (int value)
{
  return value < 0 ? 0 : value ? 1 : 2;
}

static void
on_download_picked (GtkWidget *picker, guint index, gpointer data)
{
  Prefs *p = data;

  p->feed->auto_download = three_way_value (index);
  save (p);
}

static void
on_download (VibeosListRow *row, Prefs *p)
{
  const char *labels[] = { _("As in Settings"), _("Always"), _("Never"), NULL };

  push_picker (p, _("Download new episodes"), labels, three_way_index (p->feed->auto_download), on_download_picked);
}

static void
on_delete_picked (GtkWidget *picker, guint index, gpointer data)
{
  Prefs *p = data;

  p->feed->auto_delete = three_way_value (index);
  save (p);
}

static void
on_delete (VibeosListRow *row, Prefs *p)
{
  const char *labels[] = { _("As in Settings"), _("Always, once played"), _("Never"), NULL };

  push_picker (p, _("Delete played episodes"), labels, three_way_index (p->feed->auto_delete), on_delete_picked);
}

static void
on_speed_picked (GtkWidget *picker, guint index, gpointer data)
{
  Prefs *p = data;
  g_autoptr (GVariant) speeds = g_settings_get_value (pod_settings (), "speeds");
  gsize n = 0;
  const double *values = g_variant_get_fixed_array (speeds, &n, sizeof (double));

  p->feed->speed = index == 0 || index > n ? 0 : values[index - 1];
  save (p);
}

static void
on_speed (VibeosListRow *row, Prefs *p)
{
  g_autoptr (GVariant) speeds = g_settings_get_value (pod_settings (), "speeds");
  gsize n = 0;
  const double *values = g_variant_get_fixed_array (speeds, &n, sizeof (double));
  g_autoptr (GPtrArray) labels = g_ptr_array_new_with_free_func (g_free);
  guint selected = 0;

  g_ptr_array_add (labels, g_strdup (_("As in Settings")));
  for (gsize i = 0; i < n; i++)
    {
      g_ptr_array_add (labels, speed_text (values[i]));
      if (p->feed->speed > 0 && ABS (p->feed->speed - values[i]) < 0.001)
        selected = i + 1;
    }
  g_ptr_array_add (labels, NULL);
  push_picker (p, _("Playback speed"), (const char *const *) labels->pdata, selected, on_speed_picked);
}

typedef struct {
  Prefs     *p;
  GtkWidget *entry;
  gboolean   outro;
} Seconds;

static void
on_seconds_answered (VibeosDialog *dialog, int response, Seconds *s)
{
  if (response == VIBEOS_RESPONSE_OK && s->p->feed)
    {
      const char *text = gtk_editable_get_text (GTK_EDITABLE (s->entry));
      int seconds = CLAMP ((int) g_ascii_strtoll (text, NULL, 10), 0, 3600);

      if (s->outro)
        s->p->feed->skip_outro = seconds;
      else
        s->p->feed->skip_intro = seconds;
      save (s->p);
    }
  g_free (s);
}

static void
on_seconds_activate (GtkEntry *entry, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

static void
ask_seconds (Prefs *p, gboolean outro)
{
  VibeosDialog *dialog = vibeos_dialog_new (outro ? _("Skip at the end") : _("Skip at the start"));
  Seconds *s = g_new0 (Seconds, 1);
  g_autofree char *now = g_strdup_printf ("%d", outro ? p->feed->skip_outro : p->feed->skip_intro);

  s->p = p;
  s->outro = outro;
  s->entry = gtk_entry_new ();
  gtk_widget_add_css_class (s->entry, "vibeos-entry");
  gtk_entry_set_input_purpose (GTK_ENTRY (s->entry), GTK_INPUT_PURPOSE_DIGITS);
  gtk_editable_set_text (GTK_EDITABLE (s->entry), now);
  g_signal_connect (s->entry, "activate", G_CALLBACK (on_seconds_activate), dialog);
  vibeos_dialog_set_message (dialog, outro ? _("Seconds left out at the end of every episode, such as an outro. "
                                               "0 plays it to its end.")
                                           : _("Seconds left out at the start of every episode, such as an intro. "
                                               "0 plays it from its start."));
  vibeos_dialog_set_content (dialog, s->entry);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Save"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_seconds_answered), s);
  vibeos_dialog_present (dialog, p->page);
}

static void
on_intro (VibeosListRow *row, Prefs *p)
{
  ask_seconds (p, FALSE);
}

static void
on_outro (VibeosListRow *row, Prefs *p)
{
  ask_seconds (p, TRUE);
}

static void
on_name (VibeosListRow *row, Prefs *p)
{
  rename_feed (p->page, p->feed_id);
}

static void
on_prefs_back (VibeosTopBar *bar, Prefs *p)
{
  pod_window_pop (p->page);
}

static GtkWidget *
choice_row (GtkWidget *group, const char *title, GCallback clicked, Prefs *p)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);

  g_signal_connect (row, "clicked", clicked, p);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

GtkWidget *
pod_feed_settings_page_new (gint64 feed_id)
{
  Prefs *p = g_new0 (Prefs, 1);
  GtkWidget *content, *group, *page = vibeos_settings_page_new (_("Podcast settings"), &content);

  p->feed_id = feed_id;
  p->feed = pod_store_feed (pod_store_get_default (), feed_id);
  p->page = page;
  g_object_set_data_full (G_OBJECT (page), "pod-prefs", p, prefs_free);
  gtk_widget_add_css_class (page, "pod-feed-settings");
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (on_prefs_back), p);
  if (!p->feed)
    return page;

  group = vibeos_settings_group (content, NULL);
  p->name = choice_row (group, _("Name"), G_CALLBACK (on_name), p);
  p->updated = vibeos_settings_row_switch (group, NULL, _("Keep updated"),
                                          _("Look for its new episodes when podcasts are refreshed"), NULL, NULL);

  group = vibeos_settings_group (content, _("New episodes"));
  p->inbox = vibeos_settings_row_switch (group, NULL, _("Put them in the inbox"),
                                        _("Otherwise they are only listed here"), NULL, NULL);
  p->download = choice_row (group, _("Download new episodes"), G_CALLBACK (on_download), p);
  p->delete = choice_row (group, _("Delete played episodes"), G_CALLBACK (on_delete), p);

  group = vibeos_settings_group (content, _("Playback"));
  p->speed = choice_row (group, _("Playback speed"), G_CALLBACK (on_speed), p);
  p->intro = choice_row (group, _("Skip at the start"), G_CALLBACK (on_intro), p);
  p->outro = choice_row (group, _("Skip at the end"), G_CALLBACK (on_outro), p);
  sync_prefs (p);
  g_signal_connect (vibeos_settings_row_get_switch (p->updated), "notify::active", G_CALLBACK (on_updated), p);
  g_signal_connect (vibeos_settings_row_get_switch (p->inbox), "notify::active", G_CALLBACK (on_inbox), p);
  g_signal_connect (p->feed, "changed", G_CALLBACK (on_prefs_feed_changed), p);
  return page;
}
