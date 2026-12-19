/* Window mode (vibeos-window-mode.h): its rules, then a window on a display (test-live-theme.sh: a headless weston of
 * the test's own) put in and out of the state the compositor would give it:
 *   - rules: a double tap is a second tap down within 320 ms and 100 dp of the first one's lift (Android's); a drag
 *     from the header is nothing within the touch slop (8 dp), moves a window any way, and a full-screen app only
 *     down; the × goes at the header's end, the right (the left in a right-to-left language), where the ⋮ is;
 *   - a window of its own: the × shows, the ⋮ of a header the app lays out itself moves in for it (its class), a top
 *     bar's actions too, while a ⋮ in the middle of the window (a list's beside its detail page) stays where it is;
 *     the menu row says "Full screen", and the window gets the class vibeos-floating;
 *   - full screen again: the × goes, and so do the ⋮'s class and the top bar's room; the row says "Open as window";
 *   - on a phone's screen (not available): no row at all;
 *   - the handle: not on a widget with gestures of its own (a map's pan), unless let through, but on a page whose
 *     gestures only watch (the capture phase), and on a nav rail's room above its items;
 *   - the band: as a window, the header band is the bar's height (VIBEOS_TOP_BAR_HEIGHT) from the window's top, and
 *     every element of a header is inside it (a two-pane header: a search pill over a list, a compact top bar with a
 *     back arrow, a title and an action over a page, which is the band's height there, and a drawer's tab bar an app
 *     marked as a header, which is too); nothing of the content
 *     crosses its line; the window is client-side decorated, and decorated (GTK's frame) only while a window;
 *   - room to take hold of: as a window, a search pill in the header leaves 120 dp of it free in a window narrower than
 *     640 dp (this one, 360), in the window's middle, its ⋮ out of it one target before the ×; with too little room,
 *     its magnifier only; full screen again, as it was. */
#include "vibeos.h"
#include "vibeos-window-mode-private.h"

#include <math.h>

static gboolean
timed_out (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

/* the main loop run until `done` holds of `data`, for at most 5 s */
static void
run_until (gboolean (*done) (gpointer), gpointer data)
{
  gboolean late = FALSE;
  guint timeout = g_timeout_add (5000, timed_out, &late);

  while (!late && !done (data))
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (late);
  g_source_remove (timeout);
}

static gboolean
laid_out (gpointer widget)
{
  return gtk_widget_get_width (widget) > 0;
}

static gboolean
has_end_class (gpointer widget)
{
  return gtk_widget_has_css_class (widget, "vibeos-window-end");
}

static gboolean
lacks_end_class (gpointer widget)
{
  return !gtk_widget_has_css_class (widget, "vibeos-window-end");
}

/* a few frames, for what follows a frame drawn */
static void
frames (void)
{
  gboolean late = FALSE;

  g_timeout_add (300, timed_out, &late);
  while (!late)
    g_main_context_iteration (NULL, TRUE);
}

static void
test_rules (void)
{
  graphene_rect_t more = GRAPHENE_RECT_INIT (312, 8, 48, 48), middle = GRAPHENE_RECT_INIT (140, 8, 48, 48);
  graphene_rect_t shifted = GRAPHENE_RECT_INIT (264, 8, 48, 48), low = GRAPHENE_RECT_INIT (312, 70, 48, 48);
  graphene_rect_t start = GRAPHENE_RECT_INIT (-2, 8, 48, 48);

  /* the second down 320 ms after the first lift and under 100 dp away is one; a moment later or further is not (and the
   * flag the shell sets, here VIBEOS_WINDOW_MODE=1) */
  g_assert_true (vibeos_window_mode_enabled ());
  g_assert_true (vibeos_window_mode_is_double_tap (1000, 50, 30, 1320, 50, 30));
  g_assert_true (vibeos_window_mode_is_double_tap (1000, 50, 30, 1100, 110, 109));
  g_assert_false (vibeos_window_mode_is_double_tap (1000, 50, 30, 1321, 50, 30));
  g_assert_false (vibeos_window_mode_is_double_tap (1000, 50, 30, 1100, 150, 30));
  g_assert_true (vibeos_window_mode_is_double_tap (1000, 50, 30, 1100, 149, 30));
  g_assert_false (vibeos_window_mode_is_double_tap (1000, 50, 30, 900, 50, 30));

  /* within the slop nothing; then a window anywhere, a full-screen app down only */
  g_assert_cmpint (vibeos_window_mode_drag (FALSE, 3, 7), ==, 0);
  g_assert_cmpint (vibeos_window_mode_drag (TRUE, -7, 0), ==, 0);
  g_assert_cmpint (vibeos_window_mode_drag (FALSE, 2, 9), ==, 1);
  g_assert_cmpint (vibeos_window_mode_drag (FALSE, 9, 9), ==, 1);
  g_assert_cmpint (vibeos_window_mode_drag (FALSE, 10, 9), ==, -1);
  g_assert_cmpint (vibeos_window_mode_drag (FALSE, 0, -9), ==, -1);
  g_assert_cmpint (vibeos_window_mode_drag (TRUE, 0, -9), ==, 1);
  g_assert_cmpint (vibeos_window_mode_drag (TRUE, -30, 2), ==, 1);

  /* the ⋮ at the end of a window 360 wide, not in the middle nor under the header; moved in, where it was */
  g_assert_true (vibeos_window_mode_at_end (&more, 360, FALSE, 0));
  g_assert_false (vibeos_window_mode_at_end (&middle, 360, FALSE, 0));
  g_assert_false (vibeos_window_mode_at_end (&low, 360, FALSE, 0));
  g_assert_false (vibeos_window_mode_at_end (&shifted, 360, FALSE, 0));
  g_assert_true (vibeos_window_mode_at_end (&shifted, 360, FALSE, VIBEOS_WINDOW_MODE_CLOSE));
  g_assert_true (vibeos_window_mode_at_end (&start, 360, TRUE, 0));
  g_assert_false (vibeos_window_mode_at_end (&more, 360, TRUE, 0));
}

/* a ⋮ as an app lays its own header out (vibeos-top-bar.h) */
static GtkWidget *
more_new (void)
{
  GtkWidget *more = vibeos_icon_button_new ("vibeos-more-symbolic");

  gtk_widget_add_css_class (more, "vibeos-top-bar-end");
  return more;
}

/* a window on a tablet's screen, full screen, with `content` */
static GtkWidget *
window_new (GtkWidget *content)
{
  GtkWidget *window = gtk_window_new ();

  vibeos_window_set_content (GTK_WINDOW (window), content);
  gtk_window_present (GTK_WINDOW (window));
  run_until (laid_out, content);
  vibeos_window_mode_set_state_for_test (GTK_WINDOW (window), TRUE, FALSE);
  return window;
}

static double
end_of (GtkWidget *widget, GtkWidget *window)
{
  graphene_rect_t bounds;

  g_assert_true (gtk_widget_compute_bounds (widget, window, &bounds));
  return bounds.origin.x + bounds.size.width;
}

static void
test_window (void)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *header = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *title = gtk_label_new ("Tasks");
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *own = more_new (), *inner = more_new ();
  GtkWidget *window, *close;

  /* a list's header beside its detail page's: the list's ⋮ in the middle of the window, the page's at its end, both
   * in a header the app lays out itself */
  gtk_widget_set_size_request (list, 180, -1);
  gtk_widget_set_hexpand (inner, TRUE);
  gtk_widget_set_halign (inner, GTK_ALIGN_END);
  gtk_widget_set_valign (inner, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (list), inner);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_box_append (GTK_BOX (header), title);
  gtk_box_append (GTK_BOX (header), own);
  gtk_widget_set_hexpand (column, TRUE);
  gtk_box_append (GTK_BOX (column), header);
  gtk_box_append (GTK_BOX (page), list);
  gtk_box_append (GTK_BOX (page), column);
  window = window_new (page);

  close = vibeos_window_mode_get_close (GTK_WINDOW (window));
  g_assert_nonnull (close);
  g_assert_false (gtk_widget_get_visible (close));
  g_assert_true (vibeos_window_can_float (GTK_WINDOW (window)));
  g_assert_false (vibeos_window_is_floating (GTK_WINDOW (window)));
  g_assert_cmpstr (vibeos_window_mode_menu_label (GTK_WINDOW (window)), ==, "Open as window");
  g_assert_cmpfloat (end_of (inner, window), <, gtk_widget_get_width (window) - VIBEOS_WINDOW_MODE_CLOSE);

  /* out of full screen: the ×, where the page's ⋮ was, which moves in; the list's stays */
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  g_assert_true (vibeos_window_is_floating (GTK_WINDOW (window)));
  g_assert_true (gtk_widget_get_visible (close));
  g_assert_true (gtk_widget_has_css_class (window, "vibeos-floating"));
  g_assert_cmpstr (vibeos_window_mode_menu_label (GTK_WINDOW (window)), ==, "Full screen");
  run_until (has_end_class, own);
  frames ();
  /* the × in the end's slot, its glyph's centre 22 dp from the end as a top bar's ⋮ (VIBEOS_TOP_BAR_END_CENTRE), the
   * ⋮'s 48 dp before it, their targets side by side (the owner, 12-19: "... and x being too close") */
  g_assert_cmpfloat_with_epsilon (end_of (close, window), gtk_widget_get_width (window) + 2, 0.5);
  g_assert_cmpfloat_with_epsilon (gtk_widget_get_width (close), VIBEOS_WINDOW_MODE_CLOSE, 0.5);
  g_assert_cmpfloat_with_epsilon (end_of (own, window), end_of (close, window) - VIBEOS_WINDOW_MODE_CLOSE, 0.5);
  g_assert_false (gtk_widget_has_css_class (inner, "vibeos-window-end"));
  /* the header band's tone and line (draw_band) over the page, under the ×, no touch's */
  {
    GtkWidget *band = NULL;

    for (GtkWidget *w = gtk_widget_get_first_child (gtk_widget_get_parent (close)); w; w = gtk_widget_get_next_sibling (w))
      if (gtk_widget_has_css_class (w, "vibeos-window-band"))
        band = w;
    g_assert_nonnull (band);
    g_assert_true (gtk_widget_get_visible (band));
    g_assert_false (gtk_widget_get_can_target (band));
    vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
    g_assert_false (gtk_widget_get_visible (band));
    vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
    frames ();
  }

  /* back to full screen: all of it goes */
  vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
  g_assert_false (gtk_widget_get_visible (close));
  g_assert_false (gtk_widget_has_css_class (window, "vibeos-floating"));
  run_until (lacks_end_class, own);
  frames ();
  g_assert_cmpfloat (end_of (own, window), >=, gtk_widget_get_width (window));

  /* a phone's screen: no row */
  vibeos_window_mode_set_state_for_test (GTK_WINDOW (window), FALSE, FALSE);
  g_assert_false (vibeos_window_can_float (GTK_WINDOW (window)));
  g_assert_null (vibeos_window_mode_menu_label (GTK_WINDOW (window)));
  /* a window its app keeps full screen (a call coming in): none either */
  vibeos_window_mode_set_state_for_test (GTK_WINDOW (window), TRUE, FALSE);
  g_assert_true (vibeos_window_can_float (GTK_WINDOW (window)));
  vibeos_window_set_floatable (GTK_WINDOW (window), FALSE);
  g_assert_false (vibeos_window_can_float (GTK_WINDOW (window)));
  g_assert_null (vibeos_window_mode_menu_label (GTK_WINDOW (window)));
  gtk_window_destroy (GTK_WINDOW (window));
}

/* an app whose close-request is Back's (the Dialer: its search closes first): Back keeps the window, its × does not */
static gboolean
on_back_request (GtkWindow *window, int *asked)
{
  (*asked)++;
  return !vibeos_window_mode_closing (window);
}

static void
test_close (void)
{
  GtkWidget *window = window_new (more_new ()), *close;
  int asked = 0;

  g_object_add_weak_pointer (G_OBJECT (window), (gpointer *) &window);
  g_signal_connect (window, "close-request", G_CALLBACK (on_back_request), &asked);
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  close = vibeos_window_mode_get_close (GTK_WINDOW (window));
  g_assert_true (gtk_widget_get_visible (close));
  /* Back (the shell's, a key): the app's first step, the window stays */
  gtk_window_close (GTK_WINDOW (window));
  g_assert_cmpint (asked, ==, 1);
  g_assert_nonnull (window);
  g_assert_false (vibeos_window_mode_closing (GTK_WINDOW (window)));
  /* the ×: the app is asked, told it is the ×'s, and the window goes */
  g_signal_emit_by_name (close, "clicked");
  g_assert_cmpint (asked, ==, 2);
  g_assert_null (window);
}

/* a top bar lays its actions out itself: they move in by the ×'s width, and back */
/* the handle map's row at y 24 (vibeos_window_mode_handle_map): its character at x, a # where the header is a handle */
static char
handle_at (GtkWidget *window, int x)
{
  g_autofree char *map = vibeos_window_mode_handle_map (GTK_WINDOW (window));
  const char *row = strstr (map, " 24:");

  g_assert_nonnull (row);
  return row[4 + x / 8];
}

/* where the header is the window's: not on a page whose gesture is in the bubble phase (a map), unless let through; on
 * one whose gestures are in the capture phase (a tap anywhere, a drawer's edge); on a nav rail above its items, not on
 * them nor on its menu button; never below the header */
static void
test_handle (void)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *rail = vibeos_nav_rail_new ();
  GtkWidget *map = gtk_drawing_area_new (), *page = gtk_drawing_area_new (), *window;
  GtkWidget *menu = vibeos_icon_button_new ("open-menu-symbolic");
  GtkGesture *pan = gtk_gesture_drag_new (), *tap = gtk_gesture_click_new ();
  g_autofree char *map_before = NULL;

  /* 280 dp in all, inside the test compositor's 360 dp screen (a wider window is a protocol error in full screen) */
  gtk_widget_set_size_request (map, 100, 400);
  gtk_widget_set_size_request (page, 100, 400);
  gtk_widget_add_controller (map, GTK_EVENT_CONTROLLER (pan));
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (tap), GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (page, GTK_EVENT_CONTROLLER (tap));
  vibeos_nav_rail_set_header (VIBEOS_NAV_RAIL (rail), menu);
  vibeos_nav_rail_append (VIBEOS_NAV_RAIL (rail), "go-home-symbolic", "Home");
  gtk_box_append (GTK_BOX (row), rail);
  gtk_box_append (GTK_BOX (row), map);
  gtk_box_append (GTK_BOX (row), page);
  window = window_new (row);

  /* the rail is 80 dp: its menu button in its middle (16 to 64), room either side of it */
  g_assert_cmpint (handle_at (window, 4), ==, '#');
  g_assert_cmpint (handle_at (window, 36), ==, '.');
  g_assert_cmpint (handle_at (window, 76), ==, '#');
  /* a button that cannot be pressed now is still no header */
  gtk_widget_set_sensitive (menu, FALSE);
  g_assert_cmpint (handle_at (window, 36), ==, '.');
  g_assert_cmpint (handle_at (window, 4), ==, '#');
  gtk_widget_set_sensitive (menu, TRUE);
  /* the map's pan, then the page's tap anywhere */
  g_assert_cmpint (handle_at (window, 130), ==, '.');
  g_assert_cmpint (handle_at (window, 230), ==, '#');
  vibeos_window_mode_let_through (map, TRUE);
  g_assert_cmpint (handle_at (window, 130), ==, '#');
  g_assert_true (vibeos_window_mode_owns_point (map, 50, 24));
  g_assert_false (vibeos_window_mode_owns_point (map, 50, 80));
  vibeos_window_mode_let_through (map, FALSE);
  g_assert_cmpint (handle_at (window, 130), ==, '.');
  g_assert_false (vibeos_window_mode_owns_point (map, 50, 24));
  /* where it cannot be a window (a phone's screen), nothing is the window's */
  vibeos_window_mode_let_through (map, TRUE);
  vibeos_window_mode_set_state_for_test (GTK_WINDOW (window), FALSE, FALSE);
  g_assert_false (vibeos_window_mode_owns_point (map, 50, 24));
  frames ();
  gtk_window_destroy (GTK_WINDOW (window));
  frames ();

  /* an insensitive layer over the whole window (a closed drawer's scrim, with its tap to close) is passed over, as
   * GTK passes over it: the header under it is the window's (Files' header was none) */
  {
    GtkWidget *stack = gtk_overlay_new (), *under = gtk_drawing_area_new (), *scrim = gtk_drawing_area_new ();

    gtk_widget_set_size_request (under, 280, 400);
    gtk_overlay_set_child (GTK_OVERLAY (stack), under);
    gtk_widget_add_controller (scrim, GTK_EVENT_CONTROLLER (gtk_gesture_click_new ()));
    gtk_widget_set_sensitive (scrim, FALSE);
    gtk_overlay_add_overlay (GTK_OVERLAY (stack), scrim);
    window = window_new (stack);
    g_assert_cmpint (handle_at (window, 100), ==, '#');
    gtk_widget_set_sensitive (scrim, TRUE);
    g_assert_cmpint (handle_at (window, 100), ==, '.');
    frames ();
    gtk_window_destroy (GTK_WINDOW (window));
    frames ();
  }
}

/* a search pill across the header: its end, the ⋮ at it, clear of the × while a window; a box of actions marked as a
 * header's end (vibeos-header-end) moves in as a whole; the grip shows wherever window mode is, full screen too, and
 * nowhere else */
static void
test_search_and_grip (void)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *pill = vibeos_search_bar_new ("Search");
  GtkWidget *more = vibeos_icon_button_new ("vibeos-more-symbolic"), *window, *close, *grip = NULL;
  double before;

  vibeos_search_bar_set_end (VIBEOS_SEARCH_BAR (pill), more);
  gtk_box_append (GTK_BOX (page), pill);
  window = window_new (page);
  vibeos_window_mode_add_grip (GTK_WINDOW (window));
  close = vibeos_window_mode_get_close (GTK_WINDOW (window));
  for (GtkWidget *w = gtk_widget_get_first_child (gtk_widget_get_parent (close)); w; w = gtk_widget_get_next_sibling (w))
    if (gtk_widget_has_css_class (w, "vibeos-window-grip"))
      grip = w;
  g_assert_nonnull (grip);
  /* a target only: nothing of it drawn (the owner, 12-19: "small white bar on top in the middle ... remove it") */
  g_assert_null (gtk_widget_get_first_child (grip));
  frames ();
  g_assert_true (gtk_widget_get_visible (grip));
  g_assert_true (vibeos_window_mode_owns_point (page, gtk_widget_get_width (page) / 2.0, 12));
  before = end_of (more, window);
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  frames ();
  g_assert_true (gtk_widget_get_visible (grip));
  g_assert_cmpfloat (end_of (more, window), <=, end_of (close, window) - VIBEOS_WINDOW_MODE_CLOSE);
  /* the grip is the window's handle, though over the pill */
  g_assert_true (vibeos_window_mode_owns_point (page, gtk_widget_get_width (page) / 2.0, 12));
  vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
  frames ();
  g_assert_true (gtk_widget_get_visible (grip));
  g_assert_cmpfloat_with_epsilon (end_of (more, window), before, 1);
  /* no window mode (a phone): no grip, and the pill's own touch */
  vibeos_window_mode_set_state_for_test (GTK_WINDOW (window), FALSE, FALSE);
  frames ();
  g_assert_false (gtk_widget_get_visible (grip));
  g_assert_false (vibeos_window_mode_owns_point (page, gtk_widget_get_width (page) / 2.0, 12));
  gtk_window_destroy (GTK_WINDOW (window));
}

/* the header band beside the ×, among the root overlay's children */
static GtkWidget *
band_of (GtkWidget *close)
{
  for (GtkWidget *w = gtk_widget_get_first_child (gtk_widget_get_parent (close)); w; w = gtk_widget_get_next_sibling (w))
    if (gtk_widget_has_css_class (w, "vibeos-window-band"))
      return w;
  return NULL;
}

static graphene_rect_t
bounds_of (GtkWidget *widget, GtkWidget *window)
{
  graphene_rect_t b;

  g_assert_true (gtk_widget_compute_bounds (widget, window, &b));
  return b;
}

/* `widget` and all it shows inside the band, the window's top VIBEOS_TOP_BAR_HEIGHT dp */
static void
assert_in_band (GtkWidget *widget, GtkWidget *window)
{
  graphene_rect_t b;

  if (!gtk_widget_get_mapped (widget))
    return;
  b = bounds_of (widget, window);
  if (b.size.width > 0 && b.size.height > 0)
    {
      g_assert_cmpfloat (b.origin.y, >=, -0.5);
      g_assert_cmpfloat (b.origin.y + b.size.height, <=, VIBEOS_TOP_BAR_HEIGHT + 0.5);
    }
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    assert_in_band (c, window);
}

/* nothing under `widget` crosses the band's line: what starts below the window's top and above the line ends above it
 * (a page or a pane from the window's top is under the band as a whole) */
static void
assert_clear_of_line (GtkWidget *widget, GtkWidget *window)
{
  graphene_rect_t b;

  if (!gtk_widget_get_mapped (widget))
    return;
  b = bounds_of (widget, window);
  if (b.origin.y > 0.5 && b.size.height > 0 && b.origin.y < VIBEOS_TOP_BAR_HEIGHT - 0.5)
    g_assert_cmpfloat (b.origin.y + b.size.height, <=, VIBEOS_TOP_BAR_HEIGHT + 0.5);
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    assert_clear_of_line (c, window);
}

/* the header's parts in the band's middle while a window (the owner, 12-19: "in window header the texts and ... and x
 * buttons are not vertically centered, lower than center"): every control's, icon's, label's and pill's box in the
 * band at most half a dp from its middle, MIDDLE down the content (the root overlay): the middle of its tone, over
 * its 1 dp line (a 48 dp button at 8..56 is in it) */
#define MIDDLE ((VIBEOS_TOP_BAR_HEIGHT - 1) / 2.0)
static void
assert_centred (GtkWidget *widget, GtkWidget *top)
{
  graphene_rect_t b;

  if (!gtk_widget_get_mapped (widget) || gtk_widget_get_opacity (widget) == 0)
    return;
  g_assert_true (gtk_widget_compute_bounds (widget, top, &b));
  if ((GTK_IS_LABEL (widget) || GTK_IS_IMAGE (widget) || GTK_IS_TEXT (widget) || VIBEOS_IS_PRESSABLE (widget) ||
       GTK_IS_BUTTON (widget) || VIBEOS_IS_SEARCH_BAR (widget)) &&
      b.size.height >= 12 && b.origin.y > -0.5 && b.origin.y + b.size.height <= VIBEOS_TOP_BAR_HEIGHT + 0.5)
    {
      if (fabs (b.origin.y + b.size.height / 2 - MIDDLE) > 0.51)
        g_printerr ("off the band's middle: %s %s at %g..%g\n", G_OBJECT_TYPE_NAME (widget),
                    GTK_IS_LABEL (widget) ? gtk_label_get_text (GTK_LABEL (widget)) : "", b.origin.y,
                    b.origin.y + b.size.height);
      g_assert_cmpfloat_with_epsilon (b.origin.y + b.size.height / 2, MIDDLE, 0.51);
    }
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    assert_centred (c, top);
}

/* one tone across the band: what is drawn at the band's top (y 2), at the window's start and its end, with no
 * header part there, is one colour; below the band each pane keeps its own */
static guint32
pixel_at (GtkWidget *window, double x, double y)
{
  GdkPaintable *paintable = gtk_widget_paintable_new (window);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  int w = gtk_widget_get_width (window), h = gtk_widget_get_height (window);
  GskRenderNode *node;
  GskRenderer *renderer;
  GdkTexture *texture;
  GdkTextureDownloader *downloader;
  guchar *data;
  gsize stride;
  guint32 pixel;

  gdk_paintable_snapshot (paintable, snapshot, w, h);
  node = gtk_snapshot_free_to_node (snapshot);
  renderer = gsk_cairo_renderer_new ();
  g_assert_true (gsk_renderer_realize_for_display (renderer, gdk_display_get_default (), NULL));
  texture = gsk_renderer_render_texture (renderer, node, &GRAPHENE_RECT_INIT (0, 0, w, h));
  downloader = gdk_texture_downloader_new (texture);
  gdk_texture_downloader_set_format (downloader, GDK_MEMORY_R8G8B8A8);
  data = g_malloc ((gsize) w * h * 4);
  stride = (gsize) w * 4;
  gdk_texture_downloader_download_into (downloader, data, stride);
  pixel = *(guint32 *) (data + (gsize) y * stride + (gsize) x * 4);
  g_free (data);
  gdk_texture_downloader_free (downloader);
  g_object_unref (texture);
  gsk_renderer_unrealize (renderer);
  g_object_unref (renderer);
  gsk_render_node_unref (node);
  g_object_unref (paintable);
  return pixel;
}

static gboolean
is_band_high (gpointer widget)
{
  return gtk_widget_get_height (widget) == VIBEOS_TOP_BAR_HEIGHT;
}

/* a search view's row the band's: its back arrow in the band's middle */
static gboolean
is_band_high_view (gpointer view)
{
  graphene_rect_t b;
  GtkWidget *back = gtk_widget_get_first_child (view);

  return back && gtk_widget_get_mapped (back) && gtk_widget_compute_bounds (back, view, &b) &&
         fabs (b.origin.y + b.size.height / 2 - VIBEOS_TOP_BAR_HEIGHT / 2.0) < 0.5;
}

static gboolean
is_compact (gpointer widget)
{
  return gtk_widget_get_height (widget) < VIBEOS_TOP_BAR_HEIGHT;
}

static void
test_band (void)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *detail = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *pill = vibeos_search_bar_new ("Search settings");
  GtkWidget *bar = vibeos_top_bar_new ("Network and Internet"), *row = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *window, *band;
  GtkWidget *drawer = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *tabs = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *item = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *rail = vibeos_nav_rail_new ();
  GtkWidget *fab = gtk_button_new (), *top, *view, *name = gtk_label_new ("Files"), *sheet;
  GtkCssProvider *css = gtk_css_provider_new ();
  int compact;
  guint32 start_tone, end_tone;

  /* Settings' two panes: the list's search pill, the page's compact bar (a back arrow, a title, a ⋮), a card under
   * each */
  vibeos_top_bar_set_compact (VIBEOS_TOP_BAR (bar), TRUE);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "vibeos-more-symbolic");
  gtk_widget_set_size_request (list, 100, -1);
  /* (the pill 8 dp from the top and 4 above the row, as Contacts has it: moved to the band's middle as a window) */
  gtk_widget_set_margin_top (pill, 8);
  gtk_widget_set_margin_bottom (pill, 4);
  gtk_widget_set_size_request (row, -1, 75);
  gtk_widget_set_size_request (card, -1, 75);
  gtk_box_append (GTK_BOX (list), pill);
  gtk_box_append (GTK_BOX (list), row);
  gtk_widget_set_hexpand (detail, TRUE);
  gtk_box_append (GTK_BOX (detail), bar);
  gtk_box_append (GTK_BOX (detail), card);
  /* and a drawer's tab bar, a header the app lays out itself, 48 dp full screen (Files') */
  gtk_widget_set_size_request (drawer, 20, -1);
  gtk_widget_set_size_request (tabs, -1, 48);
  gtk_widget_set_size_request (item, -1, 52);
  vibeos_window_mode_set_header (tabs);
  /* its title with Android's font padding (3 dp over it, 1 under), as Files', the Clock's and Calendar's own bars */
  gtk_label_set_ellipsize (GTK_LABEL (name), PANGO_ELLIPSIZE_END);
  gtk_widget_set_valign (name, GTK_ALIGN_CENTER);
  vibeos_label_set_font_padding_sp (name, 22);
  gtk_box_append (GTK_BOX (tabs), name);
  gtk_box_append (GTK_BOX (drawer), tabs);
  gtk_box_append (GTK_BOX (drawer), item);
  /* and a nav rail with a 56 dp FAB at its top (Contacts', the Phone's), its own colour: the window's surface beside
   * the panes' container (one tone in the band as a window) */
  gtk_widget_set_size_request (fab, 56, 56);
  vibeos_nav_rail_set_header (VIBEOS_NAV_RAIL (rail), fab);
  vibeos_nav_rail_append (VIBEOS_NAV_RAIL (rail), "vibeos-more-symbolic", "One");
  gtk_widget_add_css_class (rail, "test-rail");
  gtk_widget_add_css_class (page, "test-page");
  gtk_css_provider_load_from_string (css, ".test-rail { background-color: #102030; } "
                                          ".test-page { background-color: #304050; } "
                                          ".test-sheet { background-color: #506070; }");
  gtk_style_context_add_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  gtk_box_append (GTK_BOX (page), rail);
  gtk_box_append (GTK_BOX (page), drawer);
  gtk_box_append (GTK_BOX (page), list);
  gtk_box_append (GTK_BOX (page), detail);
  window = window_new (page);
  top = GTK_WIDGET (vibeos_window_get_overlay (page));
  band = band_of (vibeos_window_mode_get_close (GTK_WINDOW (window)));
  g_assert_nonnull (band);
  frames ();

  /* full screen: the compact bar its own height, the card under it; no band; client-side decorated (for the frame it
   * has as a window), not decorated */
  compact = gtk_widget_get_height (bar);
  g_assert_cmpint (compact, <, VIBEOS_TOP_BAR_HEIGHT);
  g_assert_cmpfloat_with_epsilon (bounds_of (card, window).origin.y, compact, 0.5);
  g_assert_cmpint (gtk_widget_get_height (tabs), ==, 48);
  g_assert_false (gtk_widget_get_visible (band));
  g_assert_true (gtk_widget_has_css_class (window, "csd"));
  g_assert_false (gtk_window_get_decorated (GTK_WINDOW (window)));

  /* a window of its own: the band, from the window's top, the bar's height; the bars in it; the cards below its line;
   * decorated, GTK's frame round it */
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  run_until (is_band_high, bar);
  frames ();
  g_assert_true (gtk_widget_get_visible (band));
  g_assert_cmpfloat_with_epsilon (bounds_of (band, window).origin.y, 0, 0.5);
  g_assert_cmpfloat_with_epsilon (bounds_of (band, window).size.height, VIBEOS_TOP_BAR_HEIGHT, 0.5);
  assert_in_band (bar, window);
  assert_in_band (pill, window);
  g_assert_cmpfloat (bounds_of (card, window).origin.y, >=, VIBEOS_TOP_BAR_HEIGHT);
  g_assert_cmpfloat (bounds_of (row, window).origin.y, >=, VIBEOS_TOP_BAR_HEIGHT);
  g_assert_cmpint (gtk_widget_get_height (tabs), ==, VIBEOS_TOP_BAR_HEIGHT);
  g_assert_cmpfloat (bounds_of (item, window).origin.y, >=, VIBEOS_TOP_BAR_HEIGHT);
  assert_clear_of_line (page, window);
  g_assert_true (gtk_window_get_decorated (GTK_WINDOW (window)));
  /* every header part in the band's middle: the bar's, the pill, the tab bar's, the rail's FAB, the × */
  frames ();
  assert_centred (top, top);
  /* one tone: the rail's top as the page's at the end (above the band's veil, over the rail at x 2 and the page at the
   * window's end, under no part); below the band, the rail's own colour */
  {
    graphene_point_t o;

    g_assert_true (gtk_widget_compute_point (top, window, &GRAPHENE_POINT_INIT (0, 0), &o));
    start_tone = pixel_at (window, o.x + 2, o.y + 2);
    end_tone = pixel_at (window, o.x + gtk_widget_get_width (top) - 2, o.y + 2);
    g_assert_cmphex (start_tone, ==, end_tone);
    g_assert_cmphex (pixel_at (window, o.x + 2, o.y + gtk_widget_get_height (top) - 2), !=,
                     pixel_at (window, o.x + gtk_widget_get_width (top) - 2, o.y + gtk_widget_get_height (top) - 2));
    /* what the app puts over the band after it (a drawer's sheet, from the top) keeps its own colour there */
    sheet = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class (sheet, "test-sheet");
    gtk_widget_set_size_request (sheet, 40, -1);
    gtk_widget_set_halign (sheet, GTK_ALIGN_START);
    gtk_overlay_add_overlay (GTK_OVERLAY (top), sheet);
    frames ();
    g_assert_cmphex (pixel_at (window, o.x + 2, o.y + 2), ==,
                     pixel_at (window, o.x + 2, o.y + gtk_widget_get_height (top) - 2));
    gtk_overlay_remove_overlay (GTK_OVERLAY (top), sheet);
    frames ();
  }
  /* an open search view at the top: its row the band's, its parts in the band's middle */
  view = vibeos_search_view_new ("Search settings");
  vibeos_search_view_open_in (VIBEOS_SEARCH_VIEW (view), GTK_OVERLAY (top));
  run_until (is_band_high_view, view);
  frames ();
  assert_centred (top, top);
  /* in the root overlay, under the band and the × (the × still closes the window) */
  {
    gboolean under = FALSE;

    for (GtkWidget *c = gtk_widget_get_next_sibling (view); c; c = gtk_widget_get_next_sibling (c))
      under |= c == vibeos_window_mode_get_close (GTK_WINDOW (window));
    g_assert_true (under);
  }
  vibeos_search_view_close (VIBEOS_SEARCH_VIEW (view));
  frames ();

  /* full screen again: as it was */
  vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
  run_until (is_compact, bar);
  frames ();
  g_assert_cmpint (gtk_widget_get_height (bar), ==, compact);
  g_assert_cmpfloat_with_epsilon (bounds_of (card, window).origin.y, compact, 0.5);
  /* Android's font padding and the pill's 8 dp gap again */
  g_assert_cmpint (gtk_widget_get_margin_top (name), >, gtk_widget_get_margin_bottom (name));
  g_assert_cmpint (gtk_widget_get_margin_top (pill), ==, 8);
  g_assert_cmpint (gtk_widget_get_margin_bottom (pill), ==, 4);
  g_assert_cmpint (gtk_widget_get_height (tabs), ==, 48);
  g_assert_false (gtk_widget_get_visible (band));
  g_assert_false (gtk_window_get_decorated (GTK_WINDOW (window)));
  gtk_window_destroy (GTK_WINDOW (window));
  gtk_style_context_remove_provider_for_display (gdk_display_get_default (), GTK_STYLE_PROVIDER (css));
  g_object_unref (css);
}

static void
test_top_bar (void)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *bar = vibeos_top_bar_new ("Notes");
  GtkWidget *more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "vibeos-more-symbolic");
  GtkWidget *window;
  double before;

  gtk_box_append (GTK_BOX (page), bar);
  window = window_new (page);
  frames ();
  before = end_of (more, window);
  g_assert_cmpfloat (before, >=, gtk_widget_get_width (window) - 2);
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  frames ();
  /* the bar's actions clear of the ×, which takes the ⋮'s place: the ⋮ one 48 dp target before it */
  g_assert_cmpfloat_with_epsilon (end_of (more, window),
                                  end_of (vibeos_window_mode_get_close (GTK_WINDOW (window)), window) -
                                  VIBEOS_WINDOW_MODE_CLOSE, 1);
  g_assert_cmpfloat_with_epsilon (end_of (more, window), before - VIBEOS_WINDOW_MODE_CLOSE, 1);
  vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
  frames ();
  g_assert_cmpfloat_with_epsilon (end_of (more, window), before, 1);
  gtk_window_destroy (GTK_WINDOW (window));
}

/* the header's room to take hold of, dp: the least, on three rows (a 48 dp button's top, middle and bottom), of what
 * the window's handle is in steps of 8 dp, as the window mode looks at it */
static int
free_room (GtkWidget *page)
{
  int least = G_MAXINT;

  for (int y = 8; y <= 40; y += 16)
    {
      int n = 0;

      for (int x = 4; x < gtk_widget_get_width (page); x += 8)
        n += vibeos_window_mode_owns_point (page, x, y);
      least = MIN (least, n * 8);
    }
  return least;
}

static GtkWidget *
pill_of (GtkWidget *bar)
{
  for (GtkWidget *w = gtk_widget_get_first_child (bar); w; w = gtk_widget_get_next_sibling (w))
    if (gtk_widget_has_css_class (w, "vibeos-search-pill"))
      return w;
  g_assert_not_reached ();
}

static void
test_room (void)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *bar = vibeos_search_bar_new ("Search");
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *menu = vibeos_icon_button_new ("vibeos-menu-symbolic");
  GtkWidget *more = vibeos_icon_button_new ("vibeos-more-symbolic"), *window, *close;
  graphene_rect_t pill;
  double before;
  int width;

  gtk_widget_set_visible (menu, FALSE);
  gtk_widget_set_hexpand (bar, TRUE);
  gtk_box_append (GTK_BOX (head), menu);
  gtk_box_append (GTK_BOX (head), bar);
  gtk_box_append (GTK_BOX (page), head);
  window = window_new (page);
  close = vibeos_window_mode_get_close (GTK_WINDOW (window));
  frames ();
  width = gtk_widget_get_width (page);
  before = bounds_of (pill_of (bar), page).size.width;
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  frames ();
  /* the pill alone: in the window's middle, as wide as the room it leaves */
  pill = bounds_of (pill_of (bar), page);
  g_assert_cmpint (free_room (page), >=, 120);
  g_assert_cmpint (free_room (page), <, 120 + 3 * 8 + 2 * 16);
  g_assert_cmpfloat_with_epsilon (pill.origin.x + pill.size.width / 2, width / 2.0, 1);
  g_assert_false (gtk_widget_has_css_class (bar, "vibeos-search-collapsed"));
  vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
  frames ();
  g_assert_cmpfloat_with_epsilon (bounds_of (pill_of (bar), page).size.width, before, 1);

  /* with a ⋮ and a ☰ before it: the ⋮ at the header's end, one target before the ×, and the pill its magnifier only,
   * 48 dp, before the ⋮ */
  vibeos_search_bar_set_end (VIBEOS_SEARCH_BAR (bar), more);
  gtk_widget_set_visible (menu, TRUE);
  frames ();
  before = bounds_of (pill_of (bar), page).size.width;
  vibeos_window_set_floating (GTK_WINDOW (window), TRUE);
  frames ();
  g_assert_cmpfloat_with_epsilon (end_of (more, page), end_of (close, page) - VIBEOS_WINDOW_MODE_CLOSE, 1);
  g_assert_true (gtk_widget_has_css_class (bar, "vibeos-search-collapsed"));
  pill = bounds_of (pill_of (bar), page);
  g_assert_cmpfloat_with_epsilon (pill.size.width, 48, 0.5);
  g_assert_cmpfloat_with_epsilon (pill.origin.x + pill.size.width, bounds_of (more, page).origin.x, 1);
  g_assert_cmpint (free_room (page), >=, 120);
  vibeos_window_set_floating (GTK_WINDOW (window), FALSE);
  frames ();
  g_assert_false (gtk_widget_has_css_class (bar, "vibeos-search-collapsed"));
  g_assert_cmpfloat_with_epsilon (bounds_of (pill_of (bar), page).size.width, before, 1);
  gtk_window_destroy (GTK_WINDOW (window));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/window-mode/rules", test_rules);
  if (gtk_init_check ())
    {
      /* (as test-live-theme: libvibeos's @media rules are a warning on GTK before 4.20, not the test's failure) */
      g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
      vibeos_init ();
      g_test_add_func ("/window-mode/window", test_window);
      g_test_add_func ("/window-mode/close", test_close);
      g_test_add_func ("/window-mode/top-bar", test_top_bar);
      g_test_add_func ("/window-mode/handle", test_handle);
      g_test_add_func ("/window-mode/search-and-grip", test_search_and_grip);
      g_test_add_func ("/window-mode/band", test_band);
      g_test_add_func ("/window-mode/room", test_room);
    }
  else
    g_printerr ("test-window-mode: no display: the rules only\n");
  return g_test_run ();
}
