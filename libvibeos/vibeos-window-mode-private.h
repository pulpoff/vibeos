/* Window mode inside libvibeos: the window's controller, the top bar's room for the ×, and the rules on their own for
 * the tests.
 *
 * Private to libvibeos: not installed. */
#pragma once

#include <gtk/gtk.h>

#include "vibeos-search.h"
#include "vibeos-top-bar.h"
#include "vibeos-window-mode.h"

G_BEGIN_DECLS

/* Android's ViewConfiguration: a touch moved less than TOUCH_SLOP dp is a tap; a second tap down within
 * DOUBLE_TAP_TIMEOUT ms of the first one's lift and DOUBLE_TAP_SLOP dp of its place makes a double tap. The time is
 * Android's 300 ms and 20 more: a tap's times are the compositor's, and a quick second tap 300 ms after the first
 * was missed half the time (the critic's G1) */
#define VIBEOS_WINDOW_MODE_TOUCH_SLOP      8
#define VIBEOS_WINDOW_MODE_DOUBLE_TAP_MS   320
#define VIBEOS_WINDOW_MODE_DOUBLE_TAP_SLOP 100
/* a touch held this long is a long press, not a tap (ViewConfiguration's DEFAULT_LONG_PRESS_TIMEOUT) */
#define VIBEOS_WINDOW_MODE_LONG_PRESS_MS   400
/* ... and held this long on the header opens its menu (GTK's long press: 1.5 x its 333 ms) */
#define VIBEOS_WINDOW_MODE_HOLD_MS         500

/* whether (x, y), in `widget`'s own coordinates, is on nothing of its that takes touches */
typedef gboolean (*VibeosWindowModeFreeAt) (GtkWidget *widget, double x, double y);
/* for a widget with gestures of its own that takes touches only at some of its points (a nav rail's items) */
void     vibeos_window_mode_set_free_at     (GtkWidget *widget, VibeosWindowModeFreeAt free_at);
/* where the header is the window's handle, for VIBEOS_DUMP: a row of # (handle) and . every 8 dp, at y 8, 24, 40, 56 */
char    *vibeos_window_mode_handle_map      (GtkWindow *window);
/* the ×'s touch target, which is what the ⋮ moves in by */
#define VIBEOS_WINDOW_MODE_CLOSE           48

/* the window's child round the root overlay vibeos_window_set_content puts the content in: it draws it with one tone
 * across the band while a window */
GtkWidget *vibeos_window_mode_wrap          (GtkWidget *overlay);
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
gboolean vibeos_window_mode_at_end          (const graphene_rect_t *bounds, int width, gboolean rtl, double inset);
/* the window's state as the compositor would set it, for the tests: `available` on a tablet's screen, `floating` a
 * window of its own */
void     vibeos_window_mode_set_state_for_test (GtkWindow *window, gboolean available, gboolean floating);
/* the × of `window`, for the tests */
GtkWidget *vibeos_window_mode_get_close     (GtkWindow *window);

/* VibeosTopBar's room at its end for the × (0: none) */
void     vibeos_top_bar_set_end_inset       (VibeosTopBar *self, int inset);
/* whether a VibeosTopBar is at the top of a window of its own: there it is VIBEOS_TOP_BAR_HEIGHT, the band's height,
 * a compact one too */
void     vibeos_top_bar_set_in_band         (VibeosTopBar *self, gboolean in_band);
void     vibeos_search_bar_set_end_inset    (VibeosSearchBar *self, int inset);
/* A search field's room in the header of a window of its own (vibeos-search.h): what it may take, in dp, or 0 for no
 * limit (set by the window mode), and what it took last (vibeos_search_field_width says, which marks it a field) */
int      vibeos_window_mode_field_room      (GtkWidget *field);
void     vibeos_window_mode_field_seen      (GtkWidget *field, double width);
void     vibeos_search_view_set_end_inset   (VibeosSearchView *self, int inset);
/* `child`, just put in the window's root overlay, moved under the window's header band and its × (a search view
 * over the whole content: as a window, the × closes the window while it shows too) */
void     vibeos_window_mode_put_under_band  (GtkWidget *child);
/* whether a VibeosSearchView is at the top of a window of its own: its row the band's height, in the band's tone */
void     vibeos_search_view_set_in_band     (VibeosSearchView *self, gboolean in_band);

G_END_DECLS
