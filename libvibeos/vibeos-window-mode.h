/* Window mode: on a tablet an app leaves full screen for a window of its own, which can be moved and resized, and goes
 * back again, as Android's desktop windowing has it. Every window made by vibeos_window_new and given its content by
 * vibeos_window_set_content has it, with nothing more to do; on a phone there is none, nor on the desktop of a phone
 * docked to a display (the shell says where: vibeos.Interface window-mode, written by extension/freewindows.js).
 *
 * The header is the window's top VIBEOS_TOP_BAR_HEIGHT dp, where every app has its bar: the app's name and the ⋮. A
 * place there that takes no touches of its own (not a button, a field or a widget with gestures of its own, such as
 * a map; a nav rail's room above its items is a handle) is the window's handle:
 *
 *   a double tap         full screen to a window, and a window back to full screen, as the second tap lifts
 *                        (320 ms between them, Android's 300 and the time a touch takes to arrive, and 100 dp, each
 *                        shorter than a long press)
 *   a drag down          the app leaves full screen and follows the finger (the shell lets go of it once the finger
 *                        has gone the compositor's 48 dp)
 *   a drag, as a window  the window follows the finger anywhere; let go with the finger in the status bar, it is full
 *                        screen again
 *   a long press         a menu there with "Open as window" or "Full screen" (for an app with no ⋮ menu, and one way
 *                        with no double tap and no drag)
 *
 * As a window it has a × at the end of its header, where the ⋮ was (the ⋮ and a VibeosTopBar's actions move in by
 * its width, and a search pill's end): it closes the window as GTK's own × does (gtk_window_close), and an app whose
 * "close-request" is Back's lets it (vibeos_window_mode_closing). A header an app
 * lays out itself marks its end with the class vibeos-top-bar-end (a ⋮), or vibeos-header-end (a box of actions with
 * margins of its own), which moves in as the × shows; one it allocates itself leaves vibeos_window_is_floating's 48 dp. Every VibeosMenu has a row for it, before
 * About: "Open as window", or "Full screen" (vibeos_menu_present adds it). Its size, its place and the resize handles
 * at its bottom corners and edge are the shell's (extension/freewindows.js), which also holds every other app
 * full screen; the layout of a window of its own follows its size (vibeos-layout.h). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* whether apps have windows of their own where this one runs: on a tablet's shell, none on a phone or docked
 * (vibeos.Interface window-mode; VIBEOS_WINDOW_MODE=1 or 0 in the environment says otherwise, for tests) */
gboolean    vibeos_window_mode_enabled       (void);
/* whether `window` can leave full screen now: where the shell has windows of their own, shown, not in full screen
 * proper (a video's), and not kept full screen by its app */
gboolean    vibeos_window_can_float          (GtkWindow *window);
/* An app's screen that is never a window of its own, whatever is on its header: a call coming in, an alarm ringing,
 * which come over everything (TRUE by default) */
void        vibeos_window_set_floatable      (GtkWindow *window, gboolean floatable);
/* whether `window` is a window of its own now */
gboolean    vibeos_window_is_floating        (GtkWindow *window);
/* out of full screen into a window, or back; nothing where it cannot float */
void        vibeos_window_set_floating       (GtkWindow *window, gboolean floating);
/* A place on the header is no handle where a widget under it has gestures of its own, but for gestures in the capture
 * phase, which watch every touch inside (a tap anywhere, a drawer's edge, a page's slide). An app's page with such
 * gestures in the bubble phase (a player's tap, which shows its controls) has its header be a handle while `through`
 * (while the controls show). Either way the app leaves alone, in its handlers, a touch that
 * vibeos_window_mode_owns_point says is the window's: the first tap of a double tap there is not the app's. */
void        vibeos_window_mode_let_through   (GtkWidget *widget, gboolean through);
/* whether a touch at (x, y), in `widget`'s coordinates, is the window's: on its header's handle, where it can be a
 * window of its own now */
gboolean    vibeos_window_mode_owns_point    (GtkWidget *widget, double x, double y);
/* For an app whose header is all controls (a search bar across it): wherever it can be a window of its own (a
 * tablet), full screen and as a window, a grip in the middle of its top, over what is there, a short bar on a
 * 64 x 24 dp target that is the window's handle. Before or after its content. */
void        vibeos_window_mode_add_grip      (GtkWindow *window);
/* A part of a header an app lays out itself that is lower than the bar full screen (a drawer's tab bar, a rail's
 * ☰), or a box round one: at the top of a window of its own it is VIBEOS_TOP_BAR_HEIGHT dp, the header band's
 * height (what is in it centred, or at its bottom, as its own layout has it), so that nothing under it crosses the
 * band's line; full screen, its own height. VibeosTopBar does this itself (a compact one too). */
void        vibeos_window_mode_set_header    (GtkWidget *widget);
/* whether `window` is being closed by its × (asked in its "close-request"): the window goes then, whatever Back would
 * close first in an app whose close-request is Back's (the Dialer's search) */
gboolean    vibeos_window_mode_closing       (GtkWindow *window);
/* the menu row that does it, in the user's language: "Open as window", "Full screen", or NULL where `window` cannot
 * float (for an app's own menu: VibeosMenu has it already) */
const char *vibeos_window_mode_menu_label    (GtkWindow *window);

G_END_DECLS
