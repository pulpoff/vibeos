/* Window mode inside libvibeos: the window's controller, the top bar's room for the ×, and the rules on their own for
 * the tests.
 *
 * Private to libvibeos: not installed. */
#pragma once

#include <gtk/gtk.h>

#include "vibeos-top-bar.h"

G_BEGIN_DECLS

/* Android's ViewConfiguration: a touch moved less than TOUCH_SLOP dp is a tap; a second tap down within
 * DOUBLE_TAP_TIMEOUT ms of the first one's lift and DOUBLE_TAP_SLOP dp of its place makes a double tap */
#define VIBEOS_WINDOW_MODE_TOUCH_SLOP      8
#define VIBEOS_WINDOW_MODE_DOUBLE_TAP_MS   300
#define VIBEOS_WINDOW_MODE_DOUBLE_TAP_SLOP 100
/* a touch held this long is a long press, not a tap (ViewConfiguration's DEFAULT_LONG_PRESS_TIMEOUT) */
#define VIBEOS_WINDOW_MODE_LONG_PRESS_MS   400
/* the ×'s touch target, which is what the ⋮ moves in by */
#define VIBEOS_WINDOW_MODE_CLOSE           48

/* `window`'s window mode, on `overlay`, its content's root overlay (vibeos_window_set_content); again for a new one */
void     vibeos_window_mode_attach          (GtkWindow *window, GtkWidget *overlay);
/* whether a second tap down at `time` (ms) at (x, y) makes a double tap with a first one lifted at `first_up` at
 * (first_x, first_y) */
gboolean vibeos_window_mode_is_double_tap   (guint32 first_up, double first_x, double first_y,
                                             guint32 time, double x, double y);
/* what a drag of (dx, dy) from the header does so far: 0 nothing yet (within the touch slop), 1 it moves the window,
 * -1 it is not the window's (a full-screen app moves only down, out of full screen) */
int      vibeos_window_mode_drag            (gboolean floating, double dx, double dy);
/* whether a widget with `bounds` in a window `width` wide sits at the header's end, where the × goes (`rtl`: the
 * left); `shifted`: it has moved in for the × already, and is measured where it was */
gboolean vibeos_window_mode_at_end          (const graphene_rect_t *bounds, int width, gboolean rtl, gboolean shifted);
/* whether the shell has windows of their own here (vibeos.Interface window-mode; VIBEOS_WINDOW_MODE=1 or 0 says
 * otherwise, for the tests): a tablet's own session */
gboolean vibeos_window_mode_enabled         (void);
/* the window's state as the compositor would set it, for the tests: `available` on a tablet's screen, `floating` a
 * window of its own */
void     vibeos_window_mode_set_state_for_test (GtkWindow *window, gboolean available, gboolean floating);
/* the × of `window`, for the tests */
GtkWidget *vibeos_window_mode_get_close     (GtkWindow *window);

/* VibeosTopBar's room at its end for the × (0: none) */
void     vibeos_top_bar_set_end_inset       (VibeosTopBar *self, int inset);

G_END_DECLS
