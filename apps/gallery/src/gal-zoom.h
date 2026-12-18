/* gal-zoom: the photo viewer's touch, as numbers: which photo shows, how far the strip of photos is pulled sideways,
 * how much the photo is zoomed and where it is panned, and how far it is pulled down to close. The viewer widget
 * (gal-viewer.c) feeds it GTK's gestures and draws what it says; the tests feed it touches and check the numbers.
 *
 *   one finger, not zoomed   sideways: the strip follows the finger; let go past half a page, or flung, it moves on
 *                            to the next or previous photo on a spring, else back; at the first and the last photo it
 *                            rubber-bands and springs back. Down: the photo follows the finger and shrinks; let go far
 *                            enough down, or flung down, the viewer closes, else it springs back. Up: the details.
 *   one finger, zoomed       pans the photo, inside its edges; past the left or right edge the rest of the move pulls
 *                            the strip, so a swipe pans until the edge, then changes photo. Let go, the pan coasts on
 *                            (libspongy's fling) and stops at the edges.
 *   two fingers              zoom around their midpoint, which the photo follows as the fingers move; under the fitted
 *                            size, or over the largest, it gives way, and springs back when they lift.
 *   a double tap             zooms in around the tap (to fill the screen, or 2.5 times), or back out to fit.
 *
 * Sizes are px of the viewer, times are milliseconds, speeds px per second. No GTK: plain C on libspongy. */
#pragma once

#include <stdbool.h>
#include <spongy.h>

typedef enum {
  GAL_DRAG_NONE,
  GAL_DRAG_UNDECIDED,     /* down, not past the slop yet */
  GAL_DRAG_PAGE,
  GAL_DRAG_PAN,
  GAL_DRAG_DISMISS,
  GAL_DRAG_UP,
} GalDragMode;

/* what a step asks of the viewer */
typedef enum {
  GAL_ZOOM_ANIMATING     = 1 << 0,   /* draw again next frame */
  GAL_ZOOM_INDEX_CHANGED = 1 << 1,   /* another photo is the current one */
  GAL_ZOOM_CLOSE         = 1 << 2,   /* pulled down: close the viewer */
  GAL_ZOOM_DETAILS       = 1 << 3,   /* swiped up: show the details */
} GalZoomResult;

#define GAL_ZOOM_GAP            16.0    /* between photos on the strip */
#define GAL_ZOOM_SLOP           8.0     /* a finger moves this far before it drags */
#define GAL_ZOOM_FLING_VELOCITY 300.0   /* px/s: a let-go faster than this flings to the next photo */
#define GAL_ZOOM_FLING_DISTANCE 16.0    /* … when it has moved at least this far */
#define GAL_ZOOM_DOUBLE_TAP     2.5     /* a double tap's zoom, when filling the screen is less than 1.6 */
#define GAL_ZOOM_MAX_MIN        4.0     /* the largest zoom is at least this … */
#define GAL_ZOOM_PIXEL_ZOOM     2.0     /* … or a photo pixel this many viewer px */
#define GAL_ZOOM_DISMISS_SHARE  0.18    /* pulled down this share of the height, the viewer closes */
#define GAL_ZOOM_DURATION       250     /* ms: a double tap's zoom, and the spring back after a pinch */

typedef struct {
  double width, height;          /* the viewer */
  int    index, count;
  double image_w, image_h;       /* the current photo, upright, in its own px (0: not known yet) */

  double zoom;                   /* over the fitted size: 1 fits */
  double pan_x, pan_y;           /* the photo's centre from the viewer's */
  double slide;                  /* the strip: 0 shows `index` in the middle; negative toward the next photo */
  double slide_raw;              /* the finger's pull, before the rubber band at the ends */
  double dismiss_x, dismiss_y;   /* pulled to close */

  GalDragMode mode;
  double last_dx, last_dy;
  bool   rebase;                 /* a pinch just ended: the next drag update only takes its place */
  bool   pinching;
  double pinch_zoom, pinch_pan_x, pinch_pan_y, pinch_cx, pinch_cy, pinch_last_cx, pinch_last_cy;

  /* the strip's spring, to the page `slide_to` (-1, 0, +1) */
  SpongySpring slide_spring;
  int    slide_to;
  /* a zoom animation: from (zoom, pan) to (to_zoom, to_pan) around a point, along an easing curve */
  bool   zooming;
  double zoom_from, zoom_to, zoom_fx, zoom_fy, zoom_pan_fx, zoom_pan_fy, zoom_pan_tx, zoom_pan_ty;
  double zoom_start_ms;
  /* the pan coasting after a let-go */
  bool   panning;
  SpongyFling fling_x, fling_y;
  /* pulled down: back to 0, or out and closed */
  SpongySpring dismiss_spring;
  bool   dismissing, closing;
  double dismiss_from_y, dismiss_from_x, dismiss_start_ms;
  /* what happened outside gal_zoom_tick (a strip caught on its way to the next photo), for its next call */
  GalZoomResult pending;
} GalZoom;

void   gal_zoom_init           (GalZoom *z);
/* the viewer's size: the zoom is kept, the pan kept inside the edges, a moving strip put on its page */
void   gal_zoom_set_viewport   (GalZoom *z, double width, double height);
/* how many photos, and which one shows: back to fit, nothing moving */
void   gal_zoom_set_count      (GalZoom *z, int count);
void   gal_zoom_set_index      (GalZoom *z, int index);
/* the current photo's size, once it is known: the zoom stays, the pan is kept inside the edges */
void   gal_zoom_set_image_size (GalZoom *z, double width, double height);

/* one finger: the offsets are from where it went down */
void          gal_zoom_drag_begin  (GalZoom *z, double x, double y, double now_ms);
void          gal_zoom_drag_update (GalZoom *z, double dx, double dy, double now_ms);
GalZoomResult gal_zoom_drag_end    (GalZoom *z, double vx, double vy, double now_ms);
/* two fingers: `scale` from when they went down, (cx, cy) their midpoint now */
void          gal_zoom_pinch_begin  (GalZoom *z, double cx, double cy, double now_ms);
void          gal_zoom_pinch_update (GalZoom *z, double scale, double cx, double cy, double now_ms);
void          gal_zoom_pinch_end    (GalZoom *z, double now_ms);
void          gal_zoom_double_tap   (GalZoom *z, double x, double y, double now_ms);
/* zoom by `factor` around (x, y), animated (a mouse wheel with Ctrl, the keyboard's + and -) */
void          gal_zoom_zoom_by      (GalZoom *z, double factor, double x, double y, double now_ms);
/* to the next (+1) or the previous (-1) photo, sliding; FALSE when there is none */
bool          gal_zoom_go           (GalZoom *z, int direction, double now_ms);
/* steps every animation to `now`; also returns what the calls since the last tick did (a photo that became the
 * current one as a moving strip was caught): call it after each of them */
GalZoomResult gal_zoom_tick         (GalZoom *z, double now_ms);
bool          gal_zoom_is_animating (const GalZoom *z);

/* the current photo's scale at zoom 1: viewer px per photo px */
double gal_zoom_fit_scale  (const GalZoom *z);
double gal_zoom_max        (const GalZoom *z);
/* where photo `index + k` is drawn (k = -1, 0, 1): its box in the viewer, with the zoom, pan, strip and pull */
void   gal_zoom_page_rect  (const GalZoom *z, int k, double image_w, double image_h, double *x, double *y, double *w,
                            double *h);
/* how far the pull to close has gone, 0 to 1: the background's fade */
double gal_zoom_dismiss_progress (const GalZoom *z);
/* the pan's limits at a zoom: the photo's edges stay at or outside the viewer's */
void   gal_zoom_pan_limits (const GalZoom *z, double zoom, double *max_x, double *max_y);
/* the rubber band: a pull of `pull` px against an edge, as far as it shows; `size` the viewer's extent */
double gal_zoom_rubber     (double pull, double size);
