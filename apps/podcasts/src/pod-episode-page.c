/* pod-episode-page: see pod-episode-page.h */
#include "pod-episode-page.h"
#include "pod-actions.h"
#include "pod-download.h"
#include "pod-feed.h"
#include "pod-parse.h"
#include "pod-player.h"
#include "pod-settings.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <json-glib/json-glib.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

struct _PodEpisodePage {
  GtkWidget   parent_instance;
  PodEpisode *episode;
  PodFeed    *feed;
  GtkWidget  *box, *bar, *scroll, *head;
  GtkWidget  *cover, *podcast, *title, *star, *meta;
  GtkWidget  *play, *play_icon, *play_label;
  GtkWidget  *download, *download_icon, *download_label;
  GtkWidget  *queue, *queue_icon;
  GtkWidget  *heard, *heard_bar, *heard_text;
  GtkWidget  *loading, *loading_bar;
  GtkWidget  *notes, *chapters_title, *chapters, *links, *buttons;
  VibeosLayout *layout;
  gboolean    titled;
  int         chapter;          /* the chapter marked as playing */
  int         percent;          /* the download's, as shown on its button */
};

#define POD_TYPE_EPISODE_PAGE (pod_episode_page_get_type ())
G_DECLARE_FINAL_TYPE (PodEpisodePage, pod_episode_page, POD, EPISODE_PAGE, GtkWidget)
G_DEFINE_FINAL_TYPE (PodEpisodePage, pod_episode_page, GTK_TYPE_WIDGET)

static gboolean
is_current (PodEpisodePage *self)
{
  PodEpisode *current = pod_player_get_episode (pod_player_get_default ());

  return current && current->id == self->episode->id;
}

static gboolean
is_downloading (PodEpisode *e)
{
  return e->download == POD_DOWNLOAD_RUNNING || e->download == POD_DOWNLOAD_QUEUED;
}

/* plays it from `ms` on: a time in its show notes, a chapter */
static void
play_from (PodEpisodePage *self, gint64 ms)
{
  PodPlayer *player = pod_player_get_default ();

  if (is_current (self))
    {
      pod_player_seek (player, ms);
      if (!pod_player_is_playing (player))
        pod_player_play (player);
      return;
    }
  pod_store_set_position (pod_store_get_default (), self->episode, ms, FALSE);
  pod_player_play_episode (player, self->episode);
}

/* ---- what changes as it plays and downloads -------------------------------------------------------------------- */

static void
set_button (GtkWidget *icon, GtkWidget *label, GtkWidget *button, const char *icon_name, const char *text)
{
  gtk_image_set_from_icon_name (GTK_IMAGE (icon), icon_name);
  gtk_label_set_text (GTK_LABEL (label), text);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

/* the download button and bar; `all`: the button's icon too, else (its progress alone) the text only when the
 * percentage is another */
static void
update_download (PodEpisodePage *self, gboolean all)
{
  PodEpisode *e = self->episode;
  int percent = e->download == POD_DOWNLOAD_RUNNING ? (int) (e->progress * 100) : -1;

  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (self->loading_bar), CLAMP (e->progress, 0, 1));
  if (!all && percent == self->percent)
    return;
  self->percent = percent;
  if (is_downloading (e))
    {
      g_autofree char *text = e->download == POD_DOWNLOAD_RUNNING
                                /* TRANSLATORS: the download button while it downloads: "Cancel · 40%" */
                                ? g_strdup_printf (_("Cancel · %d%%"), percent)
                                : g_strdup (_("Cancel"));

      if (all)
        set_button (self->download_icon, self->download_label, self->download, "pod-cancel-symbolic", text);
      else
        {
          gtk_label_set_text (GTK_LABEL (self->download_label), text);
          gtk_accessible_update_property (GTK_ACCESSIBLE (self->download), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
        }
    }
  else if (pod_episode_is_downloaded (e))
    set_button (self->download_icon, self->download_label, self->download, "pod-delete-symbolic", _("Delete"));
  else
    set_button (self->download_icon, self->download_label, self->download, "pod-download-symbolic", _("Download"));
  gtk_widget_set_visible (self->loading, e->download == POD_DOWNLOAD_RUNNING);
}

static void
update_progress (PodEpisodePage *self)
{
  PodEpisode *e = self->episode;
  PodPlayer *player = pod_player_get_default ();
  gboolean current = is_current (self);
  gint64 position = current ? pod_player_get_position (player) : e->position_ms;
  gint64 duration = current && pod_player_get_duration (player) > 0 ? pod_player_get_duration (player)
                                                                    : e->duration_ms;
  gboolean show = duration > 0 && position > 0 && (current || e->state != POD_STATE_PLAYED);

  gtk_widget_set_visible (self->heard, show);
  if (show)
    {
      g_autofree char *at = pod_format_time (position), *length = pod_format_time (duration);
      /* TRANSLATORS: how far an episode was heard: "12:34 of 45:00" */
      g_autofree char *text = g_strdup_printf (_("%s of %s"), at, length);

      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (self->heard_bar), CLAMP ((double) position / duration, 0, 1));
      gtk_label_set_text (GTK_LABEL (self->heard_text), text);
    }
}

static void
update_chapter (PodEpisodePage *self)
{
  int playing = is_current (self) ? pod_player_get_chapter (pod_player_get_default ()) : -1, i = 0;

  if (playing == self->chapter)
    return;
  self->chapter = playing;
  for (GtkWidget *row = gtk_widget_get_first_child (self->chapters); row; row = gtk_widget_get_next_sibling (row), i++)
    if (i == playing)
      gtk_widget_add_css_class (row, "pod-current");
    else
      gtk_widget_remove_css_class (row, "pod-current");
}

static void fill_chapters (PodEpisodePage *self);

static void
update (PodEpisodePage *self)
{
  PodEpisode *e = self->episode;
  PodPlayer *player = pod_player_get_default ();
  gboolean current = is_current (self);
  g_autofree char *meta = pod_episode_meta (e);

  pod_cover_set (POD_COVER (self->cover), pod_episode_get_image (e), e->feed_title);
  gtk_label_set_text (GTK_LABEL (self->podcast), e->feed_title ? e->feed_title : "");
  gtk_label_set_text (GTK_LABEL (self->title), e->title ? e->title : "");
  if (e->state == POD_STATE_PLAYED)
    {
      /* TRANSLATORS: an episode's line once it was heard to its end: "Played · 3 Dec · 45 min" */
      g_autofree char *played = g_strdup_printf (_("Played · %s"), meta);

      gtk_label_set_text (GTK_LABEL (self->meta), played);
    }
  else if (e->state == POD_STATE_NEW)
    {
      /* TRANSLATORS: a new episode's line: "New · 3 Dec · 45 min" */
      g_autofree char *fresh = g_strdup_printf (_("New · %s"), meta);

      gtk_label_set_text (GTK_LABEL (self->meta), fresh);
    }
  else
    gtk_label_set_text (GTK_LABEL (self->meta), meta);
  gtk_widget_set_visible (self->star, e->favorite);

  /* play, stream or pause: what a tap does next */
  if (current && pod_player_is_playing (player))
    set_button (self->play_icon, self->play_label, self->play, "pod-pause-symbolic", _("Pause"));
  else if (pod_episode_is_downloaded (e) || current)
    set_button (self->play_icon, self->play_label, self->play, "pod-play-symbolic", _("Play"));
  else
    set_button (self->play_icon, self->play_label, self->play, "pod-stream-symbolic", _("Stream"));

  /* download, cancel it, or delete it */
  update_download (self, TRUE);

  gtk_image_set_from_icon_name (GTK_IMAGE (self->queue_icon), e->in_queue ? "pod-queue-symbolic"
                                                                         : "pod-queue-add-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->queue), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  e->in_queue ? _("Remove from queue") : _("Add to queue"), -1);
  /* in the queue: the button lit, as a toggle that is on */
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (self->queue),
                                  e->in_queue ? VIBEOS_PRIMARY_CONTAINER : VIBEOS_SECONDARY_CONTAINER, FALSE);
  if (e->in_queue)
    gtk_widget_add_css_class (self->queue, "pod-on");
  else
    gtk_widget_remove_css_class (self->queue, "pod-on");
  update_progress (self);
  update_chapter (self);
}

static void
on_episode_changed (PodEpisode *episode, PodEpisodePage *self)
{
  update (self);
}

static void
on_download_progress (PodEpisode *episode, PodEpisodePage *self)
{
  update_download (self, FALSE);
}

static void
on_player_changed (PodPlayer *player, PodEpisodePage *self)
{
  update (self);
}

/* another episode loaded: this one's chapters are the feed's again, or the player's */
static void
on_player_episode (PodPlayer *player, PodEpisodePage *self)
{
  fill_chapters (self);
  update (self);
}

static void
on_position (PodPlayer *player, gint64 ms, PodEpisodePage *self)
{
  if (is_current (self))
    {
      update_progress (self);
      update_chapter (self);
    }
}

/* ---- the buttons ---------------------------------------------------------------------------------------------- */

static void
on_play (GtkWidget *button, PodEpisodePage *self)
{
  pod_action_play (GTK_WIDGET (self), self->episode);
}

static void
on_download (GtkWidget *button, PodEpisodePage *self)
{
  if (is_downloading (self->episode))
    pod_downloader_cancel (pod_downloader_get_default (), self->episode);
  else if (pod_episode_is_downloaded (self->episode))
    pod_action_delete (GTK_WIDGET (self), self->episode);
  else
    pod_action_download (GTK_WIDGET (self), self->episode);
}

static void
on_queue (GtkWidget *button, PodEpisodePage *self)
{
  pod_action_toggle_queue (GTK_WIDGET (self), self->episode);
}

static void
on_podcast (GtkWidget *button, PodEpisodePage *self)
{
  pod_window_open_feed (GTK_WIDGET (self), self->episode->feed_id);
}

/* a filled or tonal button: a glyph and a word on a pill */
static GtkWidget *
pill_new (const char *css, VibeosColor fill, GtkWidget **icon, GtkWidget **label, GCallback clicked,
          PodEpisodePage *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8), *button;

  gtk_widget_add_css_class (box, "pod-pill-content");
  *icon = gtk_image_new ();
  gtk_box_append (GTK_BOX (box), *icon);
  *label = gtk_label_new (NULL);
  gtk_label_set_ellipsize (GTK_LABEL (*label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (box), *label);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  button = vibeos_pressable_new (box);
  gtk_widget_add_css_class (button, "pod-pill");
  gtk_widget_add_css_class (button, css);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 20);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (button), fill, FALSE);
  gtk_widget_set_hexpand (button, TRUE);
  g_signal_connect (button, "clicked", clicked, self);
  return button;
}

/* ---- ⋮ ------------------------------------------------------------------------------------------------------- */

static void
menu_played (gpointer data)
{
  PodEpisodePage *self = data;

  pod_action_toggle_played (GTK_WIDGET (self), self->episode);
}

static void
menu_queue (gpointer data)
{
  PodEpisodePage *self = data;

  pod_action_toggle_queue (GTK_WIDGET (self), self->episode);
}

static void
menu_favorite (gpointer data)
{
  PodEpisodePage *self = data;

  pod_action_toggle_favorite (GTK_WIDGET (self), self->episode);
}

static void
menu_inbox (gpointer data)
{
  PodEpisodePage *self = data;

  pod_action_remove_from_inbox (GTK_WIDGET (self), self->episode);
}

static void
menu_delete (gpointer data)
{
  PodEpisodePage *self = data;

  pod_action_delete (GTK_WIDGET (self), self->episode);
}

static void
menu_reset (gpointer data)
{
  PodEpisodePage *self = data;

  pod_store_set_position (pod_store_get_default (), self->episode, 0, FALSE);
}

static void
menu_website (gpointer data)
{
  PodEpisodePage *self = data;

  pod_action_open_url (GTK_WIDGET (self), self->episode->link);
}

static void
menu_podcast (gpointer data)
{
  PodEpisodePage *self = data;

  pod_window_open_feed (GTK_WIDGET (self), self->episode->feed_id);
}


static void
menu_copy (gpointer data)
{
  PodEpisodePage *self = data;
  const char *url = self->episode->link && *self->episode->link ? self->episode->link : self->episode->url;

  if (!url)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), url);
  pod_window_toast (GTK_WIDGET (self), _("Address copied"));
}

/* the show notes as text: the notes themselves are not selectable (a drag on them scrolls) */
static void
menu_copy_notes (gpointer data)
{
  PodEpisodePage *self = data;
  g_autofree char *text = pod_html_to_text (self->episode->description ? self->episode->description : "");

  if (!*text)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), text);
  pod_window_toast (GTK_WIDGET (self), _("Show notes copied"));
}

static void
on_more (GtkWidget *button, PodEpisodePage *self)
{
  PodEpisode *e = self->episode;
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, e->state == POD_STATE_PLAYED ? _("Mark as unplayed") : _("Mark as played"), menu_played,
                      self);
  vibeos_menu_append (menu, e->in_queue ? _("Remove from queue") : _("Add to queue"), menu_queue, self);
  vibeos_menu_append (menu, e->favorite ? _("Remove from favorites") : _("Add to favorites"), menu_favorite, self);
  if (e->state == POD_STATE_NEW)
    vibeos_menu_append (menu, _("Remove from inbox"), menu_inbox, self);
  if (pod_episode_is_downloaded (e))
    vibeos_menu_append (menu, _("Delete download"), menu_delete, self);
  if (pod_episode_in_progress (e))
    vibeos_menu_append (menu, _("Reset playback position"), menu_reset, self);
  vibeos_menu_append (menu, _("Copy address"), menu_copy, self);
  if (e->description && *e->description)
    vibeos_menu_append (menu, _("Copy show notes"), menu_copy_notes, self);
  if (e->link && *e->link)
    vibeos_menu_append (menu, _("Visit website"), menu_website, self);
  vibeos_menu_append (menu, _("Open podcast"), menu_podcast, self);
  vibeos_menu_present (menu, button);
}

/* ---- the show notes, the chapters and the links ------------------------------------------------------------------ */

static gboolean
on_link (GtkLabel *label, const char *uri, PodEpisodePage *self)
{
  if (g_str_has_prefix (uri, POD_SEEK_SCHEME))
    play_from (self, g_ascii_strtoll (uri + strlen (POD_SEEK_SCHEME), NULL, 10));
  else
    pod_action_open_url (GTK_WIDGET (self), uri);
  return TRUE;
}

static void
on_chapter (GtkWidget *row, PodEpisodePage *self)
{
  play_from (self, GPOINTER_TO_SIZE (g_object_get_data (G_OBJECT (row), "pod-start")));
}

static void
fill_chapters (PodEpisodePage *self)
{
  g_autoptr (GPtrArray) chapters = NULL;
  GtkWidget *child;

  /* the player's when it is this one (a chapters file fetched, the download's tag), else the feed's */
  if (is_current (self) && pod_player_get_chapters (pod_player_get_default ()))
    chapters = g_ptr_array_ref (pod_player_get_chapters (pod_player_get_default ()));
  else if (self->episode->chapters)
    chapters = pod_chapters_from_json (self->episode->chapters);
  while ((child = gtk_widget_get_first_child (self->chapters)))
    gtk_box_remove (GTK_BOX (self->chapters), child);
  self->chapter = -1;
  for (guint i = 0; chapters && i < chapters->len; i++)
    {
      PodChapter *c = chapters->pdata[i];
      GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *row;
      g_autofree char *at = pod_format_time (c->start_ms);
      GtkWidget *time = gtk_label_new (at), *title = gtk_label_new (c->title ? c->title : "");

      gtk_widget_add_css_class (time, "pod-chapter-time");
      gtk_widget_add_css_class (time, "vibeos-tabular");
      gtk_label_set_xalign (GTK_LABEL (time), 0);
      gtk_box_append (GTK_BOX (line), time);
      gtk_widget_add_css_class (title, "pod-chapter-title");
      gtk_label_set_xalign (GTK_LABEL (title), 0);
      gtk_label_set_wrap (GTK_LABEL (title), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (title), PANGO_WRAP_WORD_CHAR);
      gtk_widget_set_hexpand (title, TRUE);
      gtk_box_append (GTK_BOX (line), title);
      gtk_widget_add_css_class (line, "pod-chapter");
      row = vibeos_pressable_new (line);
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 12);
      g_object_set_data (G_OBJECT (row), "pod-start", GSIZE_TO_POINTER ((gsize) MAX (c->start_ms, 0)));
      g_signal_connect (row, "clicked", G_CALLBACK (on_chapter), self);
      gtk_box_append (GTK_BOX (self->chapters), row);
    }
  gtk_widget_set_visible (self->chapters_title, chapters && chapters->len);
  gtk_widget_set_visible (self->chapters, chapters && chapters->len);
  update_chapter (self);
}

static void
on_chapters_changed (PodPlayer *player, PodEpisodePage *self)
{
  if (is_current (self))
    fill_chapters (self);
}

static void
on_open_row (VibeosListRow *row, PodEpisodePage *self)
{
  pod_action_open_url (GTK_WIDGET (self), g_object_get_data (G_OBJECT (row), "pod-url"));
}

static void
link_row (PodEpisodePage *self, const char *icon, const char *title, const char *url)
{
  GtkWidget *row = vibeos_list_row_new (title, url);

  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), icon);
  vibeos_list_row_set_end_icon (VIBEOS_LIST_ROW (row), "pod-website-symbolic");
  g_object_set_data_full (G_OBJECT (row), "pod-url", g_strdup (url), g_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_open_row), self);
  vibeos_card_list_append (VIBEOS_CARD_LIST (self->links), row);
  gtk_widget_set_visible (self->links, TRUE);
}

static void
fill_links (PodEpisodePage *self)
{
  g_autoptr (JsonParser) parser = json_parser_new ();

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (self->links));
  gtk_widget_set_visible (self->links, FALSE);
  if (self->episode->transcript_url && *self->episode->transcript_url)
    link_row (self, "pod-transcript-symbolic", _("Transcript"), self->episode->transcript_url);
  /* the podcast's podcast:funding */
  if (self->feed && self->feed->funding && json_parser_load_from_data (parser, self->feed->funding, -1, NULL)
      && JSON_NODE_HOLDS_ARRAY (json_parser_get_root (parser)))
    {
      JsonArray *array = json_node_get_array (json_parser_get_root (parser));

      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          JsonNode *node = json_array_get_element (array, i);
          JsonObject *o = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
          const char *url = o ? json_object_get_string_member_with_default (o, "url", NULL) : NULL;
          const char *text = o ? json_object_get_string_member_with_default (o, "text", NULL) : NULL;

          if (url && *url)
            link_row (self, "pod-funding-symbolic", text && *text ? text : _("Support the podcast"), url);
        }
    }
}

static void
fill_notes (PodEpisodePage *self)
{
  const char *html = self->episode->description;
  g_autofree char *markup = html && *html ? pod_html_to_markup (html, TRUE) : NULL;

  if (markup && *markup)
    pod_text_set_markup (GTK_LABEL (self->notes), markup);
  else
    {
      g_autofree char *none = g_markup_escape_text (_("This episode has no show notes."), -1);

      pod_text_set_markup (GTK_LABEL (self->notes), none);
    }
  gtk_widget_set_opacity (self->notes, markup && *markup ? 1 : 0.7);
}

/* ---- the top bar: the title in it once the head has scrolled under it ----------------------------------------------- */

static void
on_scrolled (GtkAdjustment *adjustment, PodEpisodePage *self)
{
  gboolean titled = gtk_adjustment_get_value (adjustment) > gtk_widget_get_height (self->head);

  if (titled == self->titled)
    return;
  self->titled = titled;
  vibeos_top_bar_set_title (VIBEOS_TOP_BAR (self->bar), titled ? self->episode->title : "");
}

static void
on_back (VibeosTopBar *bar, PodEpisodePage *self)
{
  pod_window_pop (GTK_WIDGET (self));
}

/* ---- the page --------------------------------------------------------------------------------------------------- */

/* the buttons across a phone; on a wider window, the two spacers after them take half of the room the buttons would
 * have grown into, so that they are not stretched across a tablet. (No size asked for: a window in window mode
 * may be made as narrow as a phone whatever the layout was.) */
static void
on_layout_changed (VibeosLayout *layout, PodEpisodePage *self)
{
  gboolean wide = vibeos_layout_get_width (layout) >= 600;

  for (GtkWidget *spacer = gtk_widget_get_next_sibling (self->queue); spacer;
       spacer = gtk_widget_get_next_sibling (spacer))
    gtk_widget_set_visible (spacer, wide);
}

static void
pod_episode_page_root (GtkWidget *widget)
{
  PodEpisodePage *self = POD_EPISODE_PAGE (widget);

  GTK_WIDGET_CLASS (pod_episode_page_parent_class)->root (widget);
  self->layout = vibeos_layout_get (widget);
  if (self->layout)
    {
      g_object_ref (self->layout);
      g_signal_connect (self->layout, "changed", G_CALLBACK (on_layout_changed), self);
      on_layout_changed (self->layout, self);
    }
}

static void
pod_episode_page_unroot (GtkWidget *widget)
{
  PodEpisodePage *self = POD_EPISODE_PAGE (widget);

  if (self->layout)
    {
      g_signal_handlers_disconnect_by_data (self->layout, self);
      g_clear_object (&self->layout);
    }
  GTK_WIDGET_CLASS (pod_episode_page_parent_class)->unroot (widget);
}

static void
pod_episode_page_dispose (GObject *object)
{
  PodEpisodePage *self = POD_EPISODE_PAGE (object);

  g_signal_handlers_disconnect_by_data (pod_player_get_default (), self);
  if (self->episode)
    g_signal_handlers_disconnect_by_data (self->episode, self);
  g_clear_pointer (&self->box, gtk_widget_unparent);
  g_clear_object (&self->episode);
  g_clear_object (&self->feed);
  G_OBJECT_CLASS (pod_episode_page_parent_class)->dispose (object);
}

static void
pod_episode_page_class_init (PodEpisodePageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_episode_page_dispose;
  widget_class->root = pod_episode_page_root;
  widget_class->unroot = pod_episode_page_unroot;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
}

static void
pod_episode_page_init (PodEpisodePage *self)
{
  self->chapter = -1;
  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-page");
  gtk_widget_add_css_class (GTK_WIDGET (self), "pod-episode-page");
}

static GtkWidget *
text_label (const char *css, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
    }
  else
    gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (label, css);
  return label;
}

GtkWidget *
pod_episode_page_new (PodEpisode *episode)
{
  PodEpisodePage *self = g_object_new (POD_TYPE_EPISODE_PAGE, NULL);
  PodStore *store = pod_store_get_default ();
  PodPlayer *player = pod_player_get_default ();
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *text, *line, *buttons, *button, *box;
  g_autoptr (PodEpisode) full = NULL;

  /* the lists' episodes come without their show notes: read again, whole (the same object) */
  full = pod_store_episode (store, episode->id);
  self->episode = g_object_ref (full ? full : episode);
  self->feed = pod_store_feed (store, self->episode->feed_id);

  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->bar = vibeos_top_bar_new (NULL);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (self->bar), TRUE);
  g_signal_connect (self->bar, "back", G_CALLBACK (on_back), self);
  button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (button, "clicked", G_CALLBACK (on_more), self);
  gtk_box_append (GTK_BOX (self->box), self->bar);

  /* the cover, the podcast (a tap opens it) and the title */
  gtk_widget_add_css_class (content, "pod-episode-content");
  self->head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  gtk_widget_add_css_class (line, "pod-episode-head");
  self->cover = pod_cover_new (80);
  pod_cover_set_radius (POD_COVER (self->cover), 12);
  gtk_widget_set_valign (self->cover, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (line), self->cover);
  text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (text, TRUE);
  self->podcast = text_label ("pod-episode-podcast-name", FALSE);
  button = vibeos_pressable_new (self->podcast);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 4);
  gtk_widget_set_halign (button, GTK_ALIGN_START);
  g_signal_connect (button, "clicked", G_CALLBACK (on_podcast), self);
  gtk_box_append (GTK_BOX (text), button);
  self->title = text_label ("pod-episode-page-title", TRUE);
  gtk_label_set_selectable (GTK_LABEL (self->title), FALSE);
  gtk_box_append (GTK_BOX (text), self->title);
  gtk_box_append (GTK_BOX (line), text);
  gtk_box_append (GTK_BOX (self->head), line);

  /* date · length · size, a star when it is a favorite */
  line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_add_css_class (line, "pod-episode-meta-line");
  self->star = gtk_image_new_from_icon_name ("pod-star-symbolic");
  gtk_widget_add_css_class (self->star, "pod-episode-star");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->star), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Favorite"), -1);
  gtk_box_append (GTK_BOX (line), self->star);
  self->meta = text_label ("pod-episode-page-meta", TRUE);
  gtk_widget_set_hexpand (self->meta, TRUE);
  gtk_box_append (GTK_BOX (line), self->meta);
  gtk_box_append (GTK_BOX (self->head), line);
  gtk_box_append (GTK_BOX (content), self->head);

  /* the buttons: play (filled), download (tonal), the queue (tonal, a glyph) */
  /* (the gaps margins, not the box's spacing, which the spacers would add to) */
  buttons = self->buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (buttons, "pod-episode-buttons");
  self->play = pill_new ("pod-filled", VIBEOS_PRIMARY, &self->play_icon, &self->play_label, G_CALLBACK (on_play),
                         self);
  gtk_widget_set_margin_end (self->play, 8);
  gtk_box_append (GTK_BOX (buttons), self->play);
  self->download = pill_new ("pod-tonal", VIBEOS_SECONDARY_CONTAINER, &self->download_icon, &self->download_label,
                             G_CALLBACK (on_download), self);
  gtk_widget_set_margin_end (self->download, 8);
  gtk_box_append (GTK_BOX (buttons), self->download);
  self->queue_icon = gtk_image_new ();
  self->queue = vibeos_pressable_new (self->queue_icon);
  gtk_widget_add_css_class (self->queue, "pod-pill");
  gtk_widget_add_css_class (self->queue, "pod-tonal");
  gtk_widget_add_css_class (self->queue, "pod-pill-icon");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->queue), VIBEOS_RIPPLE_BOUNDED, 20);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (self->queue), VIBEOS_SECONDARY_CONTAINER, FALSE);
  g_signal_connect (self->queue, "clicked", G_CALLBACK (on_queue), self);
  gtk_box_append (GTK_BOX (buttons), self->queue);
  for (int i = 0; i < 2; i++)
    {
      GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

      gtk_widget_set_hexpand (spacer, TRUE);
      gtk_widget_set_visible (spacer, FALSE);
      gtk_box_append (GTK_BOX (buttons), spacer);
    }
  gtk_box_append (GTK_BOX (content), buttons);

  /* the download's progress, then how far it was heard */
  self->loading = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->loading, "pod-episode-loading");
  self->loading_bar = gtk_progress_bar_new ();
  gtk_widget_add_css_class (self->loading_bar, "pod-progress");
  gtk_box_append (GTK_BOX (self->loading), self->loading_bar);
  gtk_box_append (GTK_BOX (content), self->loading);
  self->heard = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_add_css_class (self->heard, "pod-episode-heard");
  self->heard_bar = gtk_progress_bar_new ();
  gtk_widget_add_css_class (self->heard_bar, "pod-progress");
  gtk_widget_set_hexpand (self->heard_bar, TRUE);
  gtk_widget_set_valign (self->heard_bar, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (self->heard), self->heard_bar);
  self->heard_text = text_label ("pod-episode-heard-text", FALSE);
  gtk_widget_add_css_class (self->heard_text, "vibeos-tabular");
  gtk_box_append (GTK_BOX (self->heard), self->heard_text);
  gtk_box_append (GTK_BOX (content), self->heard);

  /* the show notes */
  /* (not selectable, and its links the app's own: a drag on the notes scrolls the page) */
  self->notes = text_label ("pod-episode-notes", TRUE);
  g_signal_connect (self->notes, "activate-link", G_CALLBACK (on_link), self);
  gtk_box_append (GTK_BOX (content), self->notes);

  /* the chapters, and the transcript and support links */
  self->chapters_title = text_label ("pod-section-header", FALSE);
  gtk_label_set_text (GTK_LABEL (self->chapters_title), _("Chapters"));
  gtk_widget_add_css_class (self->chapters_title, "pod-episode-section");
  gtk_box_append (GTK_BOX (content), self->chapters_title);
  self->chapters = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->chapters, "pod-chapters");
  gtk_box_append (GTK_BOX (content), self->chapters);
  self->links = vibeos_card_list_new ();
  gtk_widget_add_css_class (self->links, "pod-episode-links");
  gtk_box_append (GTK_BOX (content), self->links);

  box = pod_clamp (content);
  self->scroll = pod_scroll_new (box);
  gtk_box_append (GTK_BOX (self->box), self->scroll);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));

  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroll)), "value-changed",
                    G_CALLBACK (on_scrolled), self);
  g_signal_connect (self->episode, "changed", G_CALLBACK (on_episode_changed), self);
  g_signal_connect (self->episode, "progress-changed", G_CALLBACK (on_download_progress), self);
  g_signal_connect (player, "state-changed", G_CALLBACK (on_player_changed), self);
  g_signal_connect (player, "episode-changed", G_CALLBACK (on_player_episode), self);
  g_signal_connect (player, "position", G_CALLBACK (on_position), self);
  g_signal_connect (player, "chapters-changed", G_CALLBACK (on_chapters_changed), self);
  fill_notes (self);
  fill_chapters (self);
  fill_links (self);
  update (self);
  return GTK_WIDGET (self);
}
