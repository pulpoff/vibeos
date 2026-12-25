/* vg-tg-motion: Telegram Android's animation curves, on libvibeos's VibeosAnim.
 *
 * Telegram's CubicBezierInterpolator constants, the chat list item curve and the plain Android interpolators it uses
 * (Decelerate with a factor, Overshoot, its own bounce), and a VibeosAnim that runs along any of them. */
#pragma once

#include <gtk/gtk.h>
#include <vibeos.h>

G_BEGIN_DECLS

typedef enum {
  VG_TG_LINEAR,
  VG_TG_DEFAULT,            /* CubicBezierInterpolator.DEFAULT (0.25, 0.1, 0.25, 1) */
  VG_TG_EASE_OUT,           /* (0, 0, 0.58, 1) */
  VG_TG_EASE_OUT_QUINT,     /* (0.23, 1, 0.32, 1): most of the 13.x UI */
  VG_TG_EASE_IN,            /* (0.42, 0, 1, 1) */
  VG_TG_EASE_BOTH,          /* (0.42, 0, 0.58, 1) */
  VG_TG_EASE_OUT_BACK,      /* (0.34, 1.56, 0.64, 1) */
  VG_TG_CHAT_ITEM,          /* ChatListItemAnimator (0.19919, 0.01064, 0.27921, 0.91025), the keyboard too */
  VG_TG_LIST_ITEM,          /* DialogsItemAnimator / chat list rows (0.199, 0.0106, 0.279, 0.910) */
  VG_TG_DECELERATE,         /* Android DecelerateInterpolator(): 1 - (1 - t)^2 */
  VG_TG_DECELERATE_1_5,     /* DecelerateInterpolator(1.5f): pages pushed and popped, 1 - (1 - t)^3 */
  VG_TG_ACCELERATE,         /* AccelerateInterpolator(): t^2 */
  VG_TG_ACCELERATE_DECELERATE, /* ViewPropertyAnimator's default */
  VG_TG_OVERSHOOT,          /* OvershootInterpolator() (tension 2): unread counters appearing */
  VG_TG_BOUNCE,             /* DialogCell.BounceInterpolator: 1 + 0.1 at a third, -0.05 at two thirds, then 1 */
  VG_TG_QUINT_OUT,          /* (t - 1)^5 + 1: the folder pages' settle */
  VG_TG_N_CURVES
} VgTgCurve;

/* the curve's value at time t (0..1); OVERSHOOT, BOUNCE and EASE_OUT_BACK go past 1 on the way */
double vg_tg_curve (VgTgCurve curve, double t);

/* A value animated along one of the curves: a VibeosAnim run in linear time, its time put through vg_tg_curve ().
 * The widget's owner frees it in its dispose; it stops by itself if the widget goes away first. With Reduce
 * animations on it jumps to the end, as VibeosAnim does. */
typedef struct _VgTgAnim VgTgAnim;
typedef void (*VgTgAnimFunc) (VgTgAnim *anim, double value, gpointer data);

VgTgAnim *vg_tg_anim_new        (GtkWidget *widget, VgTgAnimFunc func, gpointer data);
void      vg_tg_anim_free       (VgTgAnim *anim);
void      vg_tg_anim_start      (VgTgAnim *anim, double from, double to, guint duration, guint delay, VgTgCurve curve);
void      vg_tg_anim_stop       (VgTgAnim *anim);   /* where it is, without the last callback */
void      vg_tg_anim_finish     (VgTgAnim *anim);   /* to the end, with the last callback */
gboolean  vg_tg_anim_is_running (VgTgAnim *anim);
double    vg_tg_anim_get_value  (VgTgAnim *anim);
double    vg_tg_anim_get_to     (VgTgAnim *anim);

G_END_DECLS
