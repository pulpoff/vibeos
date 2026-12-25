/* vg-tg-motion: Telegram's curves (vg-tg-motion.h) */
#include "vg-tg-motion.h"

#include <math.h>

/* x(s) and y(s) of a cubic-bezier from (0,0) to (1,1) with control points (x1,y1) and (x2,y2), as Android's
 * PathInterpolator / Telegram's CubicBezierInterpolator: find s for x = t (Newton, then bisection), return y(s) */
static double
bezier_at (double x1, double y1, double x2, double y2, double t)
{
  double s = t, lo = 0, hi = 1;
  if (t <= 0)
    return 0;
  if (t >= 1)
    return 1;
  for (int i = 0; i < 8; i++)
    {
      double x = 3 * (1 - s) * (1 - s) * s * x1 + 3 * (1 - s) * s * s * x2 + s * s * s - t;
      double dx = 3 * (1 - s) * (1 - s) * x1 + 6 * (1 - s) * s * (x2 - x1) + 3 * s * s * (1 - x2);
      if (fabs (x) < 1e-7)
        break;
      if (fabs (dx) < 1e-6)
        {
          s = -1;
          break;
        }
      s -= x / dx;
      if (s < 0 || s > 1)
        {
          s = -1;
          break;
        }
    }
  if (s < 0)
    for (int i = 0; i < 40; i++)
      {
        double mid = (lo + hi) / 2;
        double x = 3 * (1 - mid) * (1 - mid) * mid * x1 + 3 * (1 - mid) * mid * mid * x2 + mid * mid * mid;
        if (x < t)
          lo = mid;
        else
          hi = mid;
      }
  if (s < 0)
    s = (lo + hi) / 2;
  return 3 * (1 - s) * (1 - s) * s * y1 + 3 * (1 - s) * s * s * y2 + s * s * s;
}

double
vg_tg_curve (VgTgCurve curve, double t)
{
  t = CLAMP (t, 0, 1);
  switch (curve)
    {
    case VG_TG_DEFAULT:
      return bezier_at (0.25, 0.1, 0.25, 1, t);
    case VG_TG_EASE_OUT:
      return bezier_at (0, 0, 0.58, 1, t);
    case VG_TG_EASE_OUT_QUINT:
      return bezier_at (0.23, 1, 0.32, 1, t);
    case VG_TG_EASE_IN:
      return bezier_at (0.42, 0, 1, 1, t);
    case VG_TG_EASE_BOTH:
      return bezier_at (0.42, 0, 0.58, 1, t);
    case VG_TG_EASE_OUT_BACK:
      return bezier_at (0.34, 1.56, 0.64, 1, t);
    case VG_TG_CHAT_ITEM:
      return bezier_at (0.19919, 0.01064, 0.27921, 0.91025, t);
    case VG_TG_LIST_ITEM:
      return bezier_at (0.199, 0.0106, 0.279, 0.910, t);
    case VG_TG_DECELERATE:
      return 1 - (1 - t) * (1 - t);
    case VG_TG_DECELERATE_1_5:
      return 1 - pow (1 - t, 3);
    case VG_TG_ACCELERATE:
      return t * t;
    case VG_TG_ACCELERATE_DECELERATE:
      return cos ((t + 1) * G_PI) / 2 + 0.5;
    case VG_TG_OVERSHOOT:
      {
        const double tension = 2;
        double u = t - 1;
        return u * u * ((tension + 1) * u + tension) + 1;
      }
    case VG_TG_BOUNCE:
      /* a scale factor, 1 at both ends: up 10 % in the first third, down to -5 % in the second, back in the last */
      if (t < 1 / 3.)
        return 1 + 0.1 * (t * 3);
      if (t < 2 / 3.)
        return 1 + 0.1 - 0.15 * (t * 3 - 1);
      return 1 - 0.05 * (1 - (t * 3 - 2));
    case VG_TG_QUINT_OUT:
      return pow (t - 1, 5) + 1;
    case VG_TG_LINEAR:
    default:
      return t;
    }
}

struct _VgTgAnim {
  VibeosAnim  *anim;
  VgTgAnimFunc func;
  gpointer     data;
  VgTgCurve    curve;
  double       from, to, value;
};

static void
on_time (VibeosAnim *anim, double t, gpointer data)
{
  VgTgAnim *self = data;
  self->value = self->from + (self->to - self->from) * vg_tg_curve (self->curve, t);
  self->func (self, self->value, self->data);
}

VgTgAnim *
vg_tg_anim_new (GtkWidget *widget, VgTgAnimFunc func, gpointer data)
{
  VgTgAnim *self = g_new0 (VgTgAnim, 1);
  self->func = func;
  self->data = data;
  self->anim = vibeos_anim_new (widget, on_time, self);
  return self;
}

void
vg_tg_anim_free (VgTgAnim *self)
{
  if (self == NULL)
    return;
  vibeos_anim_free (self->anim);
  g_free (self);
}

void
vg_tg_anim_start (VgTgAnim *self, double from, double to, guint duration, guint delay, VgTgCurve curve)
{
  self->from = from;
  self->to = to;
  self->curve = curve;
  self->value = from;
  vibeos_anim_start (self->anim, 0, 1, duration, delay, SPONGY_LINEAR);
}

void
vg_tg_anim_stop (VgTgAnim *self)
{
  vibeos_anim_stop (self->anim);
}

void
vg_tg_anim_finish (VgTgAnim *self)
{
  vibeos_anim_finish (self->anim);
}

gboolean
vg_tg_anim_is_running (VgTgAnim *self)
{
  return vibeos_anim_is_running (self->anim);
}

double
vg_tg_anim_get_value (VgTgAnim *self)
{
  return self->value;
}

double
vg_tg_anim_get_to (VgTgAnim *self)
{
  return self->to;
}
