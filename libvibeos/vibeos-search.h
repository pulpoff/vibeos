/* VibeosSearchBar and VibeosSearchView: Material 3's search, as a bar at the top of a list and the view it opens.
 *
 * VibeosSearchBar is the pill a list shows over its first items: a magnifier, a hint ("Search settings"), and
 * optionally something at the end (an avatar, a menu). It does no typing itself; a tap on it emits "activated", and
 * the app opens a VibeosSearchView. It is VIBEOS_SEARCH_BAR_HEIGHT tall in every app, as is a search field an app
 * makes itself (the CSS class vibeos-search-field), its corners half that; the icon's and the hint's insets and its
 * colour can be set.
 *
 * VibeosSearchView covers the window (vibeos_search_view_open puts it in the window's overlay, fading in): a back
 * button, the entry, a clear button once there is text, in a row the bar's height, and under them whatever the app
 * shows the results in. On a wide window that row is a phone's, in the middle (the bar across the window). It
 * emits "search-changed" with the text as it is typed, "search-activated" with it when Enter is pressed (a search
 * that runs only when asked for), and "closed" when the back button or Escape closes it. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* every search bar's and search field's height, dp */
#define VIBEOS_SEARCH_BAR_HEIGHT 52

/* On a wide window (wider than VIBEOS_SEARCH_WIDE_WINDOW dp: a tablet's, full screen or a window of its own) a search
 * field is a phone's, no wider than VIBEOS_SEARCH_FIELD_MAX dp (the pill with the room at its sides, as a phone's
 * screen has it), in the middle of its row: the header keeps room on both sides to take hold of, to make the app a
 * window of its own and to move it (vibeos-window-mode.h). On a phone and in a narrow window a field has its row's
 * width. VibeosSearchBar and VibeosSearchView keep to it themselves; an app's own pill or field is put in a
 * vibeos_search_clamp_new. Both follow the window's size as it changes. */
#define VIBEOS_SEARCH_WIDE_WINDOW 720
#define VIBEOS_SEARCH_FIELD_MAX   360
/* In a window of its own (vibeos-window-mode.h) a field is a phone's at most, whatever the window's width, in the middle
 * of the window as far as its row lets it. One in the header leaves the window's handle room there (200 dp free of
 * anything that takes touches in a window 640 dp wide or more, 120 dp in a narrower one: the window mode works out
 * what the field may take); with less than VIBEOS_SEARCH_FIELD_LEAST dp to take, a field that can (a VibeosSearchBar,
 * or a field with the class vibeos-search-collapsible: an app's pill that has its magnifier to show then) is its
 * magnifier only, a 48 dp button, and has the class vibeos-search-collapsed; one that cannot keeps the least. */
#define VIBEOS_SEARCH_FIELD_LEAST 160
/* the width a search field in `widget` (a search bar, an app's pill with the room at its sides) takes of `available`:
 * all of it, or on a wide window no more than VIBEOS_SEARCH_FIELD_MAX, in a window of its own no more than the
 * header leaves it, or 48 collapsed */
double     vibeos_search_field_width (GtkWidget *widget, double available);
/* where in `widget`, `width` wide, a field `field` wide starts: in its middle, or in a window of its own in the middle
 * of the window as far as `widget` lets it (a field beside a rail or a sidebar) */
double     vibeos_search_field_x     (GtkWidget *widget, double width, double field);
/* whether a field in the header of a window of its own is its magnifier only now (see above) */
gboolean   vibeos_search_field_collapsed (GtkWidget *widget);
/* for a field of the app's own width (Browser's address: half the window): `wanted`, or in the header of a window of
 * its own no more than the room the window's handle leaves it, though not under the least (a field so laid out is
 * one, as one in vibeos_search_field_width is) */
double     vibeos_search_field_fit   (GtkWidget *widget, double wanted);
/* `child`, an app's own search pill or field with the room at its sides, so: as wide as the clamp, or on a wide window
 * no wider than VIBEOS_SEARCH_FIELD_MAX, in the middle of the clamp (which takes what its row gives it: a button
 * beside it stays where it is) */
GtkWidget *vibeos_search_clamp_new   (GtkWidget *child);

#define VIBEOS_TYPE_SEARCH_BAR (vibeos_search_bar_get_type ())
G_DECLARE_FINAL_TYPE (VibeosSearchBar, vibeos_search_bar, VIBEOS, SEARCH_BAR, GtkWidget)

GtkWidget *vibeos_search_bar_new          (const char *hint);
void       vibeos_search_bar_set_hint     (VibeosSearchBar *self, const char *hint);
/* the pill's height (VIBEOS_SEARCH_BAR_HEIGHT: every app's), its margin from the sides, the magnifier's inset and
 * the hint's, all in px */
void       vibeos_search_bar_set_geometry (VibeosSearchBar *self, int height, int side, int icon_x, int text_x);
/* the pill's colour (NULL: the default container colour) */
void       vibeos_search_bar_set_fill     (VibeosSearchBar *self, const GdkRGBA *fill);
/* an outlined pill, as Android 17's Settings has: a 1 px line of the outline-variant colour round what is behind it
 * (a fill set with set_fill still shows inside) */
void       vibeos_search_bar_set_outlined (VibeosSearchBar *self, gboolean outlined);
/* a widget at the pill's end, or NULL */
void       vibeos_search_bar_set_end      (VibeosSearchBar *self, GtkWidget *end);

/* Signals: "activated" () */

#define VIBEOS_TYPE_SEARCH_VIEW (vibeos_search_view_get_type ())
G_DECLARE_FINAL_TYPE (VibeosSearchView, vibeos_search_view, VIBEOS, SEARCH_VIEW, GtkWidget)

GtkWidget  *vibeos_search_view_new         (const char *hint);
/* what shows under the entry: the results, the recent searches */
void        vibeos_search_view_set_content (VibeosSearchView *self, GtkWidget *content);
/* a button at the bar's end while the entry is empty, where the clear button comes once there is text (Google's
 * microphone), or NULL */
void        vibeos_search_view_set_end     (VibeosSearchView *self, GtkWidget *end);
const char *vibeos_search_view_get_text    (VibeosSearchView *self);
void        vibeos_search_view_set_text    (VibeosSearchView *self, const char *text);
/* over everything in `widget`'s window, fading in, the entry focused */
void        vibeos_search_view_open        (VibeosSearchView *self, GtkWidget *widget);
/* the same over `overlay` only: an app's pages beside its rail on a tablet, the rail staying beside the search */
void        vibeos_search_view_open_in     (VibeosSearchView *self, GtkOverlay *overlay);
/* fades out and leaves the window; emits "closed" */
void        vibeos_search_view_close       (VibeosSearchView *self);

/* Signals: "search-changed" (const char *text), "search-activated" (const char *text), "closed" () */

G_END_DECLS
