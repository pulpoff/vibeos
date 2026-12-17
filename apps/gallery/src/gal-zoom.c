/* gal-zoom (gal-zoom.h). */
#include "gal-zoom.h"

#include <math.h>
#include <string.h>

#define SLIDE_STIFFNESS   500.0    /* the strip's spring: critically damped, at rest in about 300 ms */
#define DISMISS_STIFFNESS 600.0
#define CLOSE_MS          180      /* a closing photo goes on down and out */

static double
clampd (double v, double lo, double hi)
{
  return v < lo ? lo : v > hi ? hi : v;
}

double
gal_zoom_rubber (double pull, double size)
{
  /* UIScrollView's: (1 - 1 / (x c / d + 1)) d, c = 0.55: it gives less and less, never more than d */
  double a = fabs (pull);

  if (size <= 0)
    return 0;
  return copysign ((1 - 1 / (a * 0.55 / size + 1)) * size, pull);
}

void
gal_zoom_init (GalZoom *z)
{
  memset (z, 0, sizeof *z);
  z->zoom = 1;
  z->count = 1;
  spongy_spring_init (&z->slide_spring, SLIDE_STIFFNESS, SPONGY_DAMPING_NO_BOUNCY, 0.5);
  spongy_spring_init (&z->dismiss_spring, DISMISS_STIFFNESS, SPONGY_DAMPING_NO_BOUNCY, 0.5);
  z->fling_x.finished = z->fling_y.finished = true;
}

static double
image_w (const GalZoom *z)
{
  return z->image_w > 0 && z->image_h > 0 ? z->image_w : z->width;
}

static double
image_h (const GalZoom *z)
{
  return z->image_w > 0 && z->image_h > 0 ? z->image_h : z->height;
}

double
gal_zoom_fit_scale (const GalZoom *z)
{
  double w = image_w (z), h = image_h (z);

  if (w <= 0 || h <= 0)
    return 1;
  return fmin (z->width / w, z->height / h);
}

double
gal_zoom_max (const GalZoom *z)
{
  double fit = gal_zoom_fit_scale (z);

  return clampd (GAL_ZOOM_PIXEL_ZOOM / fmax (fit, 1e-6), GAL_ZOOM_MAX_MIN, 16);
}

void
gal_zoom_pan_limits (const GalZoom *z, double zoom, double *max_x, double *max_y)
{
  double fit = gal_zoom_fit_scale (z);

  *max_x = fmax (0, (image_w (z) * fit * zoom - z->width) / 2);
  *max_y = fmax (0, (image_h (z) * fit * zoom - z->height) / 2);
}

static void
clamp_pan (GalZoom *z)
{
  double mx, my;

  gal_zoom_pan_limits (z, z->zoom, &mx, &my);
  z->pan_x = clampd (z->pan_x, -mx, mx);
  z->pan_y = clampd (z->pan_y, -my, my);
}

static void
stop_all (GalZoom *z)
{
  z->slide_spring.running = false;
  z->zooming = false;
  z->panning = false;
  z->fling_x.finished = z->fling_y.finished = true;
  z->dismiss_spring.running = false;
  z->dismissing = false;
}

static void
reset_photo (GalZoom *z)
{
  z->zoom = 1;
  z->pan_x = z->pan_y = 0;
  z->slide = z->slide_raw = 0;
  z->dismiss_x = z->dismiss_y = 0;
  z->image_w = z->image_h = 0;
}

void
gal_zoom_set_count (GalZoom *z, int count)
{
  z->count = count > 0 ? count : 0;
  if (z->index >= z->count)
    z->index = z->count > 0 ? z->count - 1 : 0;
}

void
gal_zoom_set_index (GalZoom *z, int index)
{
  stop_all (z);
  z->closing = false;
  z->mode = GAL_DRAG_NONE;
  z->index = z->count > 0 ? (int) clampd (index, 0, z->count - 1) : 0;
  reset_photo (z);
}

void
gal_zoom_set_image_size (GalZoom *z, double width, double height)
{
  z->image_w = width;
  z->image_h = height;
  clamp_pan (z);
}

/* the strip at rest on its page: a slide that was on its way to the next photo has arrived */
static GalZoomResult
land_slide (GalZoom *z)
{
  int to = z->slide_to;

  z->slide_spring.running = false;
  z->slide_to = 0;
  if (to)
    {
      z->index += to;
      reset_photo (z);
      z->pending |= GAL_ZOOM_INDEX_CHANGED;
      return GAL_ZOOM_INDEX_CHANGED;
    }
  z->slide = z->slide_raw = 0;
  return 0;
}

void
gal_zoom_set_viewport (GalZoom *z, double width, double height)
{
  if (width == z->width && height == z->height)
    return;
  z->width = width;
  z->height = height;
  if (z->slide_spring.running)
    land_slide (z);
  z->slide = z->slide_raw = 0;
  z->zooming = z->panning = false;
  z->zoom = clampd (z->zoom, 1, gal_zoom_max (z));
  clamp_pan (z);
}

static double
page_width (const GalZoom *z)
{
  return z->width + GAL_ZOOM_GAP;
}

/* the strip's place for a pull: the pull itself, or less against the first or the last photo's outer edge */
static void
set_slide (GalZoom *z, double raw)
{
  double page = page_width (z);

  raw = clampd (raw, -page, page);
  z->slide_raw = raw;
  if ((raw > 0 && z->index <= 0) || (raw < 0 && z->index >= z->count - 1))
    z->slide = gal_zoom_rubber (raw, z->width);
  else
    z->slide = raw;
}

static void
slide_to (GalZoom *z, int to, double velocity, double now_ms)
{
  z->slide_to = to;
  /* the spring runs on the drawn place; a rubber band is let go where it shows */
  z->slide_raw = z->slide;
  spongy_spring_animate (&z->slide_spring, z->slide, velocity, -to * page_width (z), now_ms);
}

void
gal_zoom_drag_begin (GalZoom *z, double x, double y, double now_ms)
{
  z->mode = GAL_DRAG_UNDECIDED;
  z->last_dx = z->last_dy = 0;
  z->rebase = false;
  /* a moving strip is caught where it is; a coasting pan stops */
  if (z->slide_spring.running)
    {
      z->slide_spring.running = false;
      if (z->slide_to)
        {
          /* on its way to the next photo: that photo is the current one now, the strip as far from it as it shows */
          double offset = z->slide + z->slide_to * page_width (z);
          int to = z->slide_to;

          z->slide_to = 0;
          z->index += to;
          reset_photo (z);
          z->slide = z->slide_raw = offset;
          z->pending |= GAL_ZOOM_INDEX_CHANGED;
        }
      else
        z->slide_raw = z->slide;
    }
  z->panning = false;
  z->fling_x.finished = z->fling_y.finished = true;
  if (z->zooming)
    {
      /* a zoom animation is finished at once */
      z->zooming = false;
      z->zoom = z->zoom_to;
      z->pan_x = z->zoom_pan_tx;
      z->pan_y = z->zoom_pan_ty;
    }
}

static void
pan_by (GalZoom *z, double ddx, double ddy)
{
  double mx, my;

  gal_zoom_pan_limits (z, z->zoom, &mx, &my);
  z->pan_y = clampd (z->pan_y + ddy, -my, my);
  if (z->slide_raw != 0)
    {
      /* the strip is pulled: the move goes to it first, and what crosses back past its rest goes to the pan */
      double raw = z->slide_raw + ddx;

      if ((z->slide_raw > 0 && raw < 0) || (z->slide_raw < 0 && raw > 0))
        {
          set_slide (z, 0);
          ddx = raw;
        }
      else
        {
          set_slide (z, raw);
          return;
        }
    }
  {
    double pan = z->pan_x + ddx;

    if (pan > mx)
      {
        z->pan_x = mx;
        set_slide (z, pan - mx);
      }
    else if (pan < -mx)
      {
        z->pan_x = -mx;
        set_slide (z, pan + mx);
      }
    else
      z->pan_x = pan;
  }
}

void
gal_zoom_drag_update (GalZoom *z, double dx, double dy, double now_ms)
{
  double ddx, ddy;

  if (z->pinching || z->closing)
    {
      z->last_dx = dx;
      z->last_dy = dy;
      return;
    }
  if (z->rebase)
    {
      /* after a pinch the finger left on the screen pans from where it is (or does nothing, fitted) */
      z->rebase = false;
      z->last_dx = dx;
      z->last_dy = dy;
      z->mode = z->zoom_to > 1.01 ? GAL_DRAG_PAN : GAL_DRAG_NONE;
      return;
    }
  if (z->mode == GAL_DRAG_NONE)
    {
      z->last_dx = dx;
      z->last_dy = dy;
      return;
    }
  if (z->mode == GAL_DRAG_UNDECIDED)
    {
      double len = hypot (dx, dy);

      if (len < GAL_ZOOM_SLOP)
        return;
      if (z->slide_raw != 0)
        z->mode = z->zoom > 1.01 ? GAL_DRAG_PAN : GAL_DRAG_PAGE;
      else if (z->zoom > 1.01)
        z->mode = GAL_DRAG_PAN;
      else if (fabs (dx) >= fabs (dy))
        z->mode = GAL_DRAG_PAGE;
      else
        z->mode = dy > 0 ? GAL_DRAG_DISMISS : GAL_DRAG_UP;
      /* the move starts where the slop ends: no jump */
      z->last_dx = dx * GAL_ZOOM_SLOP / len;
      z->last_dy = dy * GAL_ZOOM_SLOP / len;
    }
  ddx = dx - z->last_dx;
  ddy = dy - z->last_dy;
  z->last_dx = dx;
  z->last_dy = dy;
  switch (z->mode)
    {
    case GAL_DRAG_PAGE:
      set_slide (z, z->slide_raw + ddx);
      break;
    case GAL_DRAG_PAN:
      if (z->zooming)
        {
          /* the spring back after a pinch, finished under the finger that pans */
          z->zooming = false;
          z->zoom = z->zoom_to;
          z->pan_x = z->zoom_pan_tx;
          z->pan_y = z->zoom_pan_ty;
        }
      pan_by (z, ddx, ddy);
      break;
    case GAL_DRAG_DISMISS:
      z->dismiss_x += ddx;
      z->dismiss_y = fmax (0, z->dismiss_y + ddy);
      break;
    default:
      break;
    }
}

/* the strip let go: on to the next or the previous photo, or back */
static void
release_slide (GalZoom *z, double vx, double now_ms)
{
  double page = page_width (z);
  double moved = z->slide_raw;
  int to = 0;

  if (fabs (vx) > GAL_ZOOM_FLING_VELOCITY && fabs (moved) > GAL_ZOOM_FLING_DISTANCE && (vx < 0) == (moved < 0))
    to = vx < 0 ? 1 : -1;
  else if (fabs (moved) > page / 2)
    to = moved < 0 ? 1 : -1;
  if (z->index + to < 0 || z->index + to >= z->count)
    to = 0;
  slide_to (z, to, vx, now_ms);
}

GalZoomResult
gal_zoom_drag_end (GalZoom *z, double vx, double vy, double now_ms)
{
  GalDragMode mode = z->mode;
  GalZoomResult result = 0;

  z->mode = GAL_DRAG_NONE;
  if (z->pinching || z->closing)
    return 0;
  switch (mode)
    {
    case GAL_DRAG_PAGE:
      release_slide (z, vx, now_ms);
      break;
    case GAL_DRAG_PAN:
      if (z->slide_raw != 0)
        release_slide (z, vx, now_ms);
      else
        {
          double mx, my;

          gal_zoom_pan_limits (z, z->zoom, &mx, &my);
          spongy_fling_start (&z->fling_x, (float) z->pan_x, (float) vx, (float) -mx, (float) mx, now_ms);
          spongy_fling_start (&z->fling_y, (float) z->pan_y, (float) vy, (float) -my, (float) my, now_ms);
          z->panning = !z->fling_x.finished || !z->fling_y.finished;
        }
      break;
    case GAL_DRAG_DISMISS:
      if (z->dismiss_y > z->height * GAL_ZOOM_DISMISS_SHARE
          || (vy > GAL_ZOOM_FLING_VELOCITY * 3 && z->dismiss_y > GAL_ZOOM_FLING_DISTANCE))
        {
          /* on down and out, faster than it came, then closed */
          z->closing = true;
          z->dismissing = true;
          z->dismiss_from_y = z->dismiss_y;
          z->dismiss_from_x = z->dismiss_x;
          z->dismiss_start_ms = now_ms;
        }
      else
        {
          z->dismissing = true;
          z->dismiss_from_x = z->dismiss_x;
          spongy_spring_animate (&z->dismiss_spring, z->dismiss_y, vy, 0, now_ms);
        }
      break;
    case GAL_DRAG_UP:
      if (z->last_dy < -z->height * 0.12 || vy < -GAL_ZOOM_FLING_VELOCITY * 3)
        result |= GAL_ZOOM_DETAILS;
      break;
    default:
      /* a strip caught while it moved, and let go without a move: on to the nearer photo */
      if (z->slide_raw != 0)
        release_slide (z, 0, now_ms);
      break;
    }
  return result | (gal_zoom_is_animating (z) ? GAL_ZOOM_ANIMATING : 0);
}

/* ---- zoom ---- */

/* the pan that keeps the photo's point under (fx, fy) at zoom `from` under (tx, ty) at zoom `to` */
static void
focal_pan (const GalZoom *z, double pan_x, double pan_y, double from, double to, double fx, double fy, double tx,
           double ty, double *out_x, double *out_y)
{
  double cx = z->width / 2, cy = z->height / 2;

  *out_x = (tx - cx) - (fx - cx - pan_x) * (to / from);
  *out_y = (ty - cy) - (fy - cy - pan_y) * (to / from);
}

static void
animate_zoom (GalZoom *z, double to, double fx, double fy, double now_ms)
{
  double mx, my, px, py;

  z->zoom_from = z->zoom;
  z->zoom_to = to;
  z->zoom_fx = fx;
  z->zoom_fy = fy;
  z->zoom_pan_fx = z->pan_x;
  z->zoom_pan_fy = z->pan_y;
  /* the end: the point under the finger stays there, as far as the edges let it */
  focal_pan (z, z->pan_x, z->pan_y, z->zoom, to, fx, fy, fx, fy, &px, &py);
  gal_zoom_pan_limits (z, to, &mx, &my);
  z->zoom_pan_tx = clampd (px, -mx, mx);
  z->zoom_pan_ty = clampd (py, -my, my);
  z->zoom_start_ms = now_ms;
  z->zooming = true;
  z->panning = false;
}

void
gal_zoom_double_tap (GalZoom *z, double x, double y, double now_ms)
{
  double fill, to;

  if (z->closing)
    return;
  if (z->slide_spring.running || z->slide != 0)
    return;
  if (z->zoom > 1.05)
    {
      animate_zoom (z, 1, x, y, now_ms);
      return;
    }
  /* in: to fill the screen (a wide photo on a tall screen), or 2.5 times when it nearly does already */
  {
    double fit = gal_zoom_fit_scale (z), w = image_w (z) * fit, h = image_h (z) * fit;

    fill = fmax (z->width / fmax (w, 1), z->height / fmax (h, 1));
  }
  to = fill >= 1.6 ? fill : GAL_ZOOM_DOUBLE_TAP;
  animate_zoom (z, fmin (to, gal_zoom_max (z)), x, y, now_ms);
}

void
gal_zoom_zoom_by (GalZoom *z, double factor, double x, double y, double now_ms)
{
  double base = z->zooming ? z->zoom_to : z->zoom;

  if (z->closing || z->slide != 0)
    return;
  if (z->zooming)
    {
      z->zooming = false;
      z->zoom = z->zoom_to;
      z->pan_x = z->zoom_pan_tx;
      z->pan_y = z->zoom_pan_ty;
    }
  animate_zoom (z, clampd (base * factor, 1, gal_zoom_max (z)), x, y, now_ms);
}

void
gal_zoom_pinch_begin (GalZoom *z, double cx, double cy, double now_ms)
{
  if (z->closing)
    return;
  /* the strip goes back to its page at once: two fingers are on one photo */
  if (z->slide_spring.running)
    land_slide (z);
  z->slide = z->slide_raw = 0;
  z->dismiss_x = z->dismiss_y = 0;
  z->zooming = z->panning = false;
  z->fling_x.finished = z->fling_y.finished = true;
  z->dismiss_spring.running = false;
  z->dismissing = false;
  z->pinching = true;
  z->mode = GAL_DRAG_NONE;
  z->pinch_zoom = z->zoom;
  z->pinch_pan_x = z->pan_x;
  z->pinch_pan_y = z->pan_y;
  z->pinch_cx = z->pinch_last_cx = cx;
  z->pinch_cy = z->pinch_last_cy = cy;
}

void
gal_zoom_pinch_update (GalZoom *z, double scale, double cx, double cy, double now_ms)
{
  double raw, max = gal_zoom_max (z), to;

  if (!z->pinching)
    return;
  raw = z->pinch_zoom * scale;
  /* under the fitted size, or over the largest, it gives way */
  if (raw < 1)
    to = 1 - (1 - raw) * 0.5;
  else if (raw > max)
    to = max + (raw - max) * 0.3;
  else
    to = raw;
  to = fmax (to, 0.5);
  focal_pan (z, z->pinch_pan_x, z->pinch_pan_y, z->pinch_zoom, to, z->pinch_cx, z->pinch_cy, cx, cy, &z->pan_x,
             &z->pan_y);
  z->zoom = to;
  z->pinch_last_cx = cx;
  z->pinch_last_cy = cy;
}

void
gal_zoom_pinch_end (GalZoom *z, double now_ms)
{
  double to;

  if (!z->pinching)
    return;
  z->pinching = false;
  z->rebase = true;
  to = clampd (z->zoom, 1, gal_zoom_max (z));
  /* back inside the limits around the fingers' last midpoint, or just the pan inside the edges */
  animate_zoom (z, to, z->pinch_last_cx, z->pinch_last_cy, now_ms);
  if (to == z->zoom && z->pan_x == z->zoom_pan_tx && z->pan_y == z->zoom_pan_ty)
    z->zooming = false;
  if (to <= 1.0001)
    {
      z->zoom_pan_tx = 0;
      z->zoom_pan_ty = 0;
    }
}

bool
gal_zoom_go (GalZoom *z, int direction, double now_ms)
{
  if (z->closing || z->index + direction < 0 || z->index + direction >= z->count)
    return false;
  if (z->slide_spring.running)
    land_slide (z);
  z->zooming = z->panning = false;
  slide_to (z, direction, 0, now_ms);
  return true;
}

/* ---- frames ---- */

bool
gal_zoom_is_animating (const GalZoom *z)
{
  return z->slide_spring.running || z->zooming || z->panning || z->dismissing;
}

GalZoomResult
gal_zoom_tick (GalZoom *z, double now_ms)
{
  GalZoomResult result = z->pending;

  z->pending = 0;
  if (z->slide_spring.running)
    {
      bool running = spongy_spring_update (&z->slide_spring, now_ms);

      z->slide = z->slide_raw = z->slide_spring.value;
      if (!running)
        {
          land_slide (z);
          result |= z->pending;
          z->pending = 0;
        }
    }
  if (z->zooming)
    {
      double t = clampd ((now_ms - z->zoom_start_ms) / GAL_ZOOM_DURATION, 0, 1);
      double e = spongy_curve (SPONGY_FAST_OUT_SLOW_IN, (float) t);
      double zoom = z->zoom_from + (z->zoom_to - z->zoom_from) * e;
      double px, py, ex, ey;

      /* around the point, with the correction that keeps the edges in drawn in as it goes */
      focal_pan (z, z->zoom_pan_fx, z->zoom_pan_fy, z->zoom_from, zoom, z->zoom_fx, z->zoom_fy, z->zoom_fx,
                 z->zoom_fy, &px, &py);
      focal_pan (z, z->zoom_pan_fx, z->zoom_pan_fy, z->zoom_from, z->zoom_to, z->zoom_fx, z->zoom_fy, z->zoom_fx,
                 z->zoom_fy, &ex, &ey);
      z->zoom = zoom;
      z->pan_x = px + (z->zoom_pan_tx - ex) * e;
      z->pan_y = py + (z->zoom_pan_ty - ey) * e;
      if (t >= 1)
        {
          z->zooming = false;
          z->zoom = z->zoom_to;
          z->pan_x = z->zoom_pan_tx;
          z->pan_y = z->zoom_pan_ty;
        }
    }
  if (z->panning)
    {
      /* (a finished fling's position is where it ended) */
      bool x = spongy_fling_update (&z->fling_x, now_ms);
      bool y = spongy_fling_update (&z->fling_y, now_ms);

      z->pan_x = z->fling_x.position;
      z->pan_y = z->fling_y.position;
      z->panning = x || y;
      clamp_pan (z);
    }
  if (z->dismissing)
    {
      if (z->closing)
        {
          double t = clampd ((now_ms - z->dismiss_start_ms) / CLOSE_MS, 0, 1);
          double e = spongy_curve (SPONGY_FAST_OUT_LINEAR_IN, (float) t);

          z->dismiss_y = z->dismiss_from_y + (z->height - z->dismiss_from_y) * e;
          if (t >= 1)
            {
              z->dismissing = false;
              result |= GAL_ZOOM_CLOSE;
            }
        }
      else
        {
          bool running = spongy_spring_update (&z->dismiss_spring, now_ms);
          double share = z->dismiss_from_y > 0 ? z->dismiss_spring.value / z->dismiss_from_y : 0;

          z->dismiss_y = fmax (0, z->dismiss_spring.value);
          z->dismiss_x = z->dismiss_from_x * clampd (share, 0, 1);
          if (!running)
            {
              z->dismissing = false;
              z->dismiss_x = z->dismiss_y = 0;
            }
        }
    }
  if (gal_zoom_is_animating (z))
    result |= GAL_ZOOM_ANIMATING;
  return result;
}

double
gal_zoom_dismiss_progress (const GalZoom *z)
{
  return z->height > 0 ? clampd (z->dismiss_y / (z->height * 0.6), 0, 1) : 0;
}

void
gal_zoom_page_rect (const GalZoom *z, int k, double iw, double ih, double *x, double *y, double *w, double *h)
{
  double fit, dw, dh, cx, cy;

  if (iw <= 0 || ih <= 0)
    {
      iw = z->width;
      ih = z->height;
    }
  fit = fmin (z->width / iw, z->height / ih);
  dw = iw * fit;
  dh = ih * fit;
  cx = z->width / 2 + k * page_width (z) + z->slide;
  cy = z->height / 2;
  if (k == 0)
    {
      /* the current photo: zoomed, panned, and pulled down, shrinking as it goes */
      double shrink = 1 - 0.3 * gal_zoom_dismiss_progress (z);

      dw *= z->zoom * shrink;
      dh *= z->zoom * shrink;
      cx += z->pan_x + z->dismiss_x;
      cy += z->pan_y + z->dismiss_y;
    }
  *x = cx - dw / 2;
  *y = cy - dh / 2;
  *w = dw;
  *h = dh;
}
