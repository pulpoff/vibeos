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
 * shows the results in. It
 * emits "search-changed" with the text as it is typed, "search-activated" with it when Enter is pressed (a search
 * that runs only when asked for), and "closed" when the back button or Escape closes it. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* every search bar's and search field's height, dp */
#define VIBEOS_SEARCH_BAR_HEIGHT 52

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
