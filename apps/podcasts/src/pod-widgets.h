/* pod-widgets: the pieces every screen of Podcasts is made of.
 *
 *   PodCover        a podcast's or an episode's picture, rounded, loaded from the cache (downloaded first when it is
 *                   not there yet), at the size it is drawn; a tinted square with the podcast's initial meanwhile
 *   PodEpisodeRow   an episode in a list, as the original shows it: its cover, title, the date, length and size with
 *                   small marks (queued, downloaded, favorite), a dot for a new one, how far it was heard, and at its
 *                   end the button that plays, streams, downloads or cancels, with the download's progress round it
 *   PodTile         a podcast in the subscriptions' grid: its cover with a count on it, and (optionally) its title
 *   empty states, chips, and the texts: "3 Dec", "1:02:03", "45 min", "66 MB"
 *
 * Sizes are dp. */
#pragma once

#include "pod-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* ---- covers ---- */

#define POD_TYPE_COVER (pod_cover_get_type ())
G_DECLARE_FINAL_TYPE (PodCover, pod_cover, POD, COVER, GtkWidget)

/* a cover `size` dp square (0: it fills the space it gets, square, as a grid's tiles do) */
GtkWidget *pod_cover_new          (int size);
/* the picture at `url` (NULL: the placeholder), `title` giving the placeholder its initial and tint */
void       pod_cover_set          (PodCover *self, const char *url, const char *title);
void       pod_cover_set_radius   (PodCover *self, double radius);
/* the picture shown; NULL while the placeholder shows (none, or still loading) */
GdkTexture *pod_cover_get_texture (PodCover *self);
/* a picture (a chapter's, for one) from the cache into a GdkTexture about `px` pixels across, in the background */
void       pod_texture_load       (const char *url, int px, GCancellable *cancellable, GAsyncReadyCallback callback,
                                   gpointer data);
GdkTexture *pod_texture_load_finish (GAsyncResult *result, GError **error);
/* for the tests: the decodes run so far, and those dropped before they started (no one waited any longer) */
void       pod_texture_counts     (guint *run, guint *dropped);

/* ---- an episode's row ---- */

typedef enum {
  POD_ROW_COVER         = 1 << 0,   /* its cover at the start (a podcast's own page leaves it out) */
  POD_ROW_PODCAST       = 1 << 1,   /* the podcast's name over the title (lists of many podcasts) */
  POD_ROW_HANDLE        = 1 << 2,   /* a drag handle at the start (the queue, unlocked) */
  POD_ROW_NO_ACTION     = 1 << 3,   /* no button at the end */
} PodRowFlags;

#define POD_TYPE_EPISODE_ROW (pod_episode_row_get_type ())
G_DECLARE_FINAL_TYPE (PodEpisodeRow, pod_episode_row, POD, EPISODE_ROW, GtkWidget)

GtkWidget  *pod_episode_row_new     (PodRowFlags flags);
/* the episode shown (NULL: none, for a list item being recycled); it follows its changes and the player's */
void        pod_episode_row_set_episode (PodEpisodeRow *self, PodEpisode *episode);
PodEpisode *pod_episode_row_get_episode (PodEpisodeRow *self);
/* the download's ring as drawn: 0 to 1, below 0 none */
double      pod_episode_row_get_ring (PodEpisodeRow *self);
void        pod_episode_row_set_flags (PodEpisodeRow *self, PodRowFlags flags);
/* selection mode: a check box instead of the end button */
void        pod_episode_row_set_selecting (PodEpisodeRow *self, gboolean selecting, gboolean selected);
/* the drag handle (POD_ROW_HANDLE), for the list to hang a drag source on */
GtkWidget  *pod_episode_row_get_handle (PodEpisodeRow *self);
/* Signals: "activate" (): tapped (opens the episode); "menu" (): held, or right-clicked (its actions);
 * "toggled" (): its check box tapped in selection mode. The end button acts itself (pod-actions.h). */

/* ---- a podcast's tile ---- */

#define POD_TYPE_TILE (pod_tile_get_type ())
G_DECLARE_FINAL_TYPE (PodTile, pod_tile, POD, TILE, GtkWidget)

GtkWidget *pod_tile_new           (void);
/* `count` on its corner (0: none), its title under it when `show_title` */
void       pod_tile_set_feed      (PodTile *self, PodFeed *feed, guint count, gboolean show_title);
PodFeed   *pod_tile_get_feed      (PodTile *self);
/* Signals: "activate" (), "menu" () */

/* ---- the rest ---- */

/* an empty list's message: a glyph, a title and a line under it */
GtkWidget *pod_empty_new          (const char *icon_name, const char *title, const char *text);
/* a filter chip: a toggle with the chip's look */
GtkWidget *pod_chip_new           (const char *label);
/* a page's column on a tablet: no wider than 840 dp, centred */
GtkWidget *pod_clamp              (GtkWidget *child);
/* a scrolled view of `child` (spongy's, with its overscroll), filling its space */
GtkWidget *pod_scroll_new         (GtkWidget *child);

/* Text that scrolls with its page (show notes, a description): `markup` (Pango's, with <a href> links) on `label`,
 * which is never selectable and whose links are not GtkLabel's own, as GtkLabel takes every touch that starts on a
 * label with links or a selectable one, so that a drag on the text selected it instead of scrolling the page. The
 * links look as GtkLabel draws them; a tap on one emits the label's "activate-link". Call it again to change it. */
void       pod_text_set_markup    (GtkLabel *label, const char *markup);
/* the address of its link under (x, y) (the label's own coordinates), or NULL */
const char *pod_text_link_at      (GtkLabel *label, double x, double y);

/* "1:02:03" or "42:10" */
char      *pod_format_time        (gint64 ms);
/* "1 hr 5 min", "45 min", "30 s"; "" for 0 */
char      *pod_format_duration    (gint64 ms);
/* "Today", "Yesterday", "3 Dec", "3 Dec 2025" (another year) */
char      *pod_format_date        (gint64 unix_seconds);
/* "66 MB", "1.2 GB" */
char      *pod_format_size        (gint64 bytes);
/* "3 Dec · 45 min · 66 MB", with what is known */
char      *pod_episode_meta       (PodEpisode *episode);
/* a podcast's initials' tint, from its title */
GdkRGBA    pod_tint_for           (const char *title);

G_END_DECLS
