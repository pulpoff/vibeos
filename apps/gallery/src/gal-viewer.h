/* GalViewer: one photo or video at a time, full screen on black, the others a swipe away.
 *
 * Touch, as gal-zoom.h works it out: the photo follows the finger sideways and snaps to the next or previous one,
 * rubber-banding at the ends; two fingers zoom around their midpoint; a double tap zooms in around it or back out;
 * zoomed, a swipe pans until the photo's edge, then moves on to the next; pulled down, the viewer closes; swiped up,
 * the details. A tap shows or hides the bars: at the top the way back, when it was taken and the menu; at the bottom
 * Share, Delete and Details. With a mouse: the wheel pans a zoomed photo or turns the page, Ctrl and the wheel zoom;
 * the keyboard's arrows turn the page, + and - zoom, 0 fits.
 *
 * The photos are decoded in a thread at the screen's size (the cached x-large thumbnail first, at once), the next
 * and the previous ones ahead of a swipe, and the current one at its full size when it is zoomed in. A video shows
 * its thumbnail and a play button, which hands it to the Video Player. */
#pragma once

#include <gtk/gtk.h>
#include "gal-media.h"

G_BEGIN_DECLS

#define GAL_TYPE_VIEWER (gal_viewer_get_type ())
G_DECLARE_FINAL_TYPE (GalViewer, gal_viewer, GAL, VIEWER, GtkWidget)

GtkWidget *gal_viewer_new          (void);
/* the items it pages through and the one it shows; the zoom back to fit */
void       gal_viewer_set_media    (GalViewer *self, GPtrArray *media, int index);
/* the items again (one deleted, new ones), keeping the one it shows if it is still there, else the one now at its
 * place */
void       gal_viewer_update_media (GalViewer *self, GPtrArray *media);
GPtrArray *gal_viewer_get_media    (GalViewer *self);
int        gal_viewer_get_index    (GalViewer *self);
GalMedia  *gal_viewer_get_current  (GalViewer *self);
void       gal_viewer_set_bars_visible (GalViewer *self, gboolean visible);
/* the photo's box on screen now, to animate it back into its tile */
gboolean   gal_viewer_get_photo_bounds (GalViewer *self, graphene_rect_t *bounds);

/* Signals: "close" () (pulled down, the back button, Escape: the window closes it, animating it as it likes);
 * "index-changed" (); "action" (const char *name): "share", "delete", "details", "wallpaper", "play" */

G_END_DECLS
