/* Window mode: see vibeos-window-mode.h.
 *
 * The compositor does the moving: a drag from the header hands the touch to it (xdg_toplevel.move, through
 * gdk_toplevel_begin_move), and mutter moves the window under the finger, taking a maximized one out of its
 * maximized state once the finger has gone its shake threshold (6 x the drag threshold, 48 dp) and keeping the finger
 * on the same part of the header. Only the client knows where its header's buttons are, so the client decides what
 * is a drag of the window; the size, the place and the resize handles are the shell's (extension/freewindows.js). */
#define G_LOG_DOMAIN "vibeos-window-mode"

#include "vibeos-window-mode.h"
#include "vibeos-window-mode-private.h"

#include <glib/gi18n-lib.h>
#include <math.h>

#include "vibeos-layout-private.h"
#include "vibeos-menu.h"
#include "vibeos-pressable.h"
#include "vibeos-top-bar.h"

#define BAND VIBEOS_TOP_BAR_HEIGHT   /* the header: every app's bar is this tall, at the window's top */

/* The header band of a window of its own (the owner, 12-19: "not just black, add some shading on top and bottom of
 * it to separate it from window content"; "make the vibeos apps have same top bar design in window mode", the GTK
 * apps' title bar on the tablet): the whole of the band, BAND dp, one step from the content, and a 1 dp line along
 * its bottom. A veil of the window's text colour over the app's header: what is drawn in that colour (the title, the
 * icons) is as it was, and the surface under it takes the step, whatever the app's header has there (Video's black
 * whatever the scheme). Light text is a dark window's: the step lifts its near black to GTK's grey; dark text a light
 * one's: a light step, not a heavy grey. The line is GTK's title bar's: dark under a dark window's band, a darker
 * step under a light one's. */
#define BAND_VEIL_DARK  0.14    /* on a dark window: the content's #0a0f10 to #282d2e, a toolbar's #131b1c to #2f3738 */
#define BAND_VEIL_LIGHT 0.055   /* on a light window: #f6fafb to #eaeeef */
#define BAND_LINE_DARK  0.85    /* black */
#define BAND_LINE_LIGHT 0.2     /* the text colour */

typedef struct
{
  GtkWindow  *window;           /* the owner: this is its object data */
  GtkWidget  *overlay;          /* the content's root overlay, while there is one */
  GtkWidget  *close;            /* the ×, an overlay of the root overlay */
  GtkWidget  *band;             /* the header band's tone and bottom line, while a window (draw_band) */
  GtkWidget  *grip;             /* the grip at the top's middle, for a header all controls (vibeos_window_mode_add_grip) */
  GtkGesture *drag;             /* on the overlay */
  GdkSurface *surface;          /* while realized */
  GdkFrameClock *clock;
  gboolean    floatable;        /* the app's say (vibeos_window_set_floatable) */
  gboolean    available;        /* where the shell has windows of their own, shown, not full screen proper */
  gboolean    floating;         /* a window of its own */
  gboolean    test_state;       /* set by the tests: the compositor's state is not read */
  /* the touch on the header */
  gboolean    down, moving, second;
  guint32     down_time;
  double      x0, y0;
  /* the tap before it */
  gboolean    tapped;
  guint32     tap_up;
  double      tap_x, tap_y;
  /* the ⋮s and top bars moved in for the × (strong references) */
  GPtrArray  *shifted;
  /* the top bars at the window's top, the band's height while a window (strong references) */
  GPtrArray  *tall;
  /* the search pills at the window's top moved to the band's middle while a window (strong references) */
  GPtrArray  *pills;
  /* the labels in the band with Android's font padding, their text in its middle while a window (strong references) */
  GPtrArray  *padded;
  /* the search fields in the band, given their room while a window (strong references), and what it was worked out
   * from last (sync_room) */
  GPtrArray  *fields;
  guint       room_sig;
  int         room_frames;      /* frames to look again after a change: what moves with it (a ⋮ out of a pill) */
  /* GTK's own frame round a window of its own (an empty title bar of the window's, which makes it client-side
   * decorated; decorated while a window): its corners, its outline and its shadow, as a GTK app's */
  gboolean    framed;
  /* a long press on the header: its menu, opened at a point of the overlay's */
  guint       hold_id;
  GtkWidget  *anchor;
} WindowMode;

static WindowMode *
mode_of (GtkWindow *window)
{
  return window ? g_object_get_data (G_OBJECT (window), "vibeos-window-mode") : NULL;
}

static void sync_state (WindowMode *self);

/* ---- where there are windows of their own ---------------------------------------------------------------------- */

static GSettings *interface;    /* vibeos.Interface, where it has window-mode */
static GList *modes;            /* every window's */

static void
on_window_mode_changed (void)
{
  for (GList *l = modes; l; l = l->next)
    sync_state (l->data);
}

gboolean
vibeos_window_mode_enabled (void)
{
  static gboolean looked;
  const char *env = g_getenv ("VIBEOS_WINDOW_MODE");

  if (env && *env)
    return g_strcmp0 (env, "1") == 0;
  if (!looked)
    {
      GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
      g_autoptr(GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Interface", TRUE)
                                                 : NULL;

      looked = TRUE;
      if (schema && g_settings_schema_has_key (schema, "window-mode"))
        {
          interface = g_settings_new_full (schema, NULL, NULL);
          g_signal_connect (interface, "changed::window-mode", G_CALLBACK (on_window_mode_changed), NULL);
        }
    }
  return interface && g_settings_get_boolean (interface, "window-mode");
}

/* ---- the rules ------------------------------------------------------------------------------------------------- */

gboolean
vibeos_window_mode_is_double_tap (guint32 first_up, double first_x, double first_y, guint32 time, double x, double y)
{
  return time >= first_up && time - first_up <= VIBEOS_WINDOW_MODE_DOUBLE_TAP_MS &&
         hypot (x - first_x, y - first_y) < VIBEOS_WINDOW_MODE_DOUBLE_TAP_SLOP;
}

int
vibeos_window_mode_drag (gboolean floating, double dx, double dy)
{
  if (hypot (dx, dy) < VIBEOS_WINDOW_MODE_TOUCH_SLOP)
    return 0;
  /* a window goes wherever the finger does; a full-screen app only out of full screen, down (Android's handle drag):
   * a drag across or up is the app's own (a list scrolled from under a see-through header) */
  if (floating || (dy > 0 && dy >= fabs (dx)))
    return 1;
  return -1;
}

gboolean
vibeos_window_mode_at_end (const graphene_rect_t *bounds, int width, gboolean rtl, double inset)
{
  if (bounds->origin.y >= BAND || bounds->size.width <= 0)
    return FALSE;
  /* within half the ×'s target of the window's end, where the ⋮ sits (its target runs a little past it) */
  if (rtl)
    return bounds->origin.x - inset <= VIBEOS_WINDOW_MODE_CLOSE / 2.0;
  return bounds->origin.x + bounds->size.width + inset >= width - VIBEOS_WINDOW_MODE_CLOSE / 2.0;
}

/* ---- the header ------------------------------------------------------------------------------------------------ */

/* Whether a touch at (x, y) in the overlay is on the window's handle: in the header, and on nothing there that takes
 * touches itself. A button (a pressable, GTK's), a field, a switch or a scale are; so is a widget with gestures of its
 * own (a map, a viewfinder, a list's rows), whose drags and double taps stay its own. A scroll view is not: what
 * scrolls under a see-through header (a page's sky) is the header there, and the window's drag down goes before its
 * scroll, which a drag across or up still has. */
static gboolean
is_control (WindowMode *self, GtkWidget *w)
{
  return w == self->close || g_object_get_data (G_OBJECT (w), "vibeos-tappable") || GTK_IS_BUTTON (w) ||
         GTK_IS_EDITABLE (w) || GTK_IS_TEXT_VIEW (w) || GTK_IS_SWITCH (w) || GTK_IS_RANGE (w) ||
         GTK_IS_DROP_DOWN (w) || GTK_IS_MENU_BUTTON (w) || GTK_IS_POPOVER (w);
}

/* A control that cannot be used now at (x, y) in the overlay (Dictate's Copy with nothing to copy), set in what the
 * pick found there: GTK passes over it, as it hands its touches to what is under it, but it is still no header (a
 * double tap on it made the app full screen: the critic's G4, round 2). An insensitive layer over the window (a
 * closed drawer's scrim) is not set in it, and what it covers is reached as GTK reaches it. */
static gboolean
dead_control_at (WindowMode *self, double x, double y, GtkWidget *picked)
{
  GtkWidget *dead = gtk_widget_pick (self->overlay, x, y, GTK_PICK_INSENSITIVE);
  gboolean control = FALSE;
  GtkWidget *w;

  if (dead == picked)
    return FALSE;
  for (w = dead; w && w != self->overlay && !gtk_widget_is_sensitive (w); w = gtk_widget_get_parent (w))
    control = control || is_control (self, w);
  return control && w == picked;
}

static gboolean
on_handle (WindowMode *self, double x, double y)
{
  GtkWidget *picked;

  if (y < 0 || y >= BAND)
    return FALSE;
  picked = gtk_widget_pick (self->overlay, x, y, GTK_PICK_DEFAULT);
  if (dead_control_at (self, x, y, picked))
    return FALSE;
  for (GtkWidget *w = picked; w && w != self->overlay; w = gtk_widget_get_parent (w))
    {
      g_autoptr(GListModel) controllers = NULL;

      if (is_control (self, w))
        return FALSE;
      if (GTK_IS_SCROLLED_WINDOW (w) || GTK_IS_VIEWPORT (w) || g_str_has_suffix (G_OBJECT_TYPE_NAME (w), "ScrollView") ||
          g_object_get_data (G_OBJECT (w), "vibeos-window-mode-through"))
        continue;
      /* a widget that knows which of its points take touches (a nav rail: its items, not the room above them) */
      VibeosWindowModeFreeAt free_at = g_object_get_data (G_OBJECT (w), "vibeos-window-mode-free-at");
      if (free_at)
        {
          graphene_point_t p;

          if (!gtk_widget_compute_point (self->overlay, w, &GRAPHENE_POINT_INIT (x, y), &p) || !free_at (w, p.x, p.y))
            return FALSE;
          continue;
        }
      controllers = gtk_widget_observe_controllers (w);
      for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
        {
          g_autoptr(GtkEventController) controller = g_list_model_get_item (controllers, i);

          /* a gesture in the capture phase watches what goes through to the widgets inside (a tap anywhere, a
           * drawer's edge, a page's slide): it makes no control of the header, which still has the touch first */
          if (GTK_IS_GESTURE (controller) &&
              gtk_event_controller_get_propagation_phase (controller) != GTK_PHASE_CAPTURE)
            return FALSE;
        }
    }
  return TRUE;
}

static void
toggle (WindowMode *self)
{
  vibeos_window_set_floating (self->window, !self->floating);
}

/* the touch to the compositor, which moves the window from here on */
static void
begin_move (WindowMode *self)
{
  GtkGesture *gesture = self->drag;
  GtkNative *native = gtk_widget_get_native (self->overlay);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;
  GdkDevice *device = gtk_gesture_get_device (gesture);
  guint32 time = gtk_event_controller_get_current_event_time (GTK_EVENT_CONTROLLER (gesture));
  int button = (int) gtk_gesture_single_get_current_button (GTK_GESTURE_SINGLE (gesture));
  graphene_point_t point;
  double sx, sy;

  if (!GDK_IS_TOPLEVEL (surface) || !device ||
      !gtk_widget_compute_point (self->overlay, GTK_WIDGET (native), &GRAPHENE_POINT_INIT (self->x0, self->y0),
                                 &point))
    return;
  gtk_native_get_surface_transform (native, &sx, &sy);
  self->moving = TRUE;
  self->tapped = self->second = FALSE;
  gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_CLAIMED);
  gdk_toplevel_begin_move (GDK_TOPLEVEL (surface), device, button, point.x + sx, point.y + sy, time);
  gtk_event_controller_reset (GTK_EVENT_CONTROLLER (gesture));
}

static void
stop_hold (WindowMode *self)
{
  g_clear_handle_id (&self->hold_id, g_source_remove);
}

static void
hide_anchor (GtkWidget *menu, GtkWidget *anchor)
{
  gtk_widget_set_visible (anchor, FALSE);
}

/* A long press on the header: a menu there with the row that takes the window out of full screen or back, as every
 * ⋮ menu has it (vibeos-menu.c), for an app with no ⋮ menu (Settings), and a way with no double tap or drag */
static gboolean
on_hold (gpointer data)
{
  WindowMode *self = data;
  VibeosMenu *menu;

  self->hold_id = 0;
  if (!self->down || self->moving || !self->available || !self->overlay)
    return G_SOURCE_REMOVE;
  self->down = self->second = self->tapped = FALSE;
  gtk_gesture_set_state (self->drag, GTK_EVENT_SEQUENCE_CLAIMED);
  gtk_event_controller_reset (GTK_EVENT_CONTROLLER (self->drag));
  gtk_widget_set_margin_start (self->anchor, (int) MAX (0, self->x0 - 24));
  gtk_widget_set_margin_top (self->anchor, (int) MAX (0, self->y0 - 24));
  gtk_widget_set_visible (self->anchor, TRUE);
  menu = vibeos_menu_new ();
  g_signal_connect_object (menu, "destroy", G_CALLBACK (hide_anchor), self->anchor, 0);
  vibeos_menu_present (menu, self->anchor);
  return G_SOURCE_REMOVE;
}

static void
on_drag_begin (GtkGestureDrag *drag, double x, double y, WindowMode *self)
{
  guint32 time = gtk_event_controller_get_current_event_time (GTK_EVENT_CONTROLLER (drag));
  guint button = gtk_gesture_single_get_current_button (GTK_GESTURE_SINGLE (drag));

  self->down = self->moving = self->second = FALSE;
  /* a finger, or a mouse's primary button */
  if (!self->available || button > GDK_BUTTON_PRIMARY || !on_handle (self, x, y))
    {
      self->tapped = FALSE;
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  /* the second tap of a double tap, if it lifts as a tap: nothing is taken from the app until then */
  self->second = self->tapped && vibeos_window_mode_is_double_tap (self->tap_up, self->tap_x, self->tap_y, time, x, y);
  self->tapped = FALSE;
  self->down = TRUE;
  self->down_time = time;
  self->x0 = x;
  self->y0 = y;
  stop_hold (self);
  self->hold_id = g_timeout_add (VIBEOS_WINDOW_MODE_HOLD_MS, on_hold, self);
}

static void
on_drag_update (GtkGestureDrag *drag, double dx, double dy, WindowMode *self)
{
  if (!self->down || self->moving)
    return;
  switch (vibeos_window_mode_drag (self->floating, dx, dy))
    {
    case 1:
      stop_hold (self);
      begin_move (self);
      break;
    case -1:
      stop_hold (self);
      self->down = self->second = FALSE;
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
      break;
    default:
      break;
    }
}

static void
on_drag_end (GtkGestureDrag *drag, double dx, double dy, WindowMode *self)
{
  guint32 time = gtk_event_controller_get_current_event_time (GTK_EVENT_CONTROLLER (drag));
  gboolean tap = self->down && !self->moving && time - self->down_time < VIBEOS_WINDOW_MODE_LONG_PRESS_MS;
  gboolean second = self->second;

  stop_hold (self);
  self->down = self->moving = self->second = FALSE;
  if (tap && second)
    {
      /* Android's: on the second tap's lift (DesktopModeWindowDecorViewModel onDoubleTapEvent) */
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
      toggle (self);
      return;
    }
  /* a tap: the first of a double tap, perhaps */
  self->tapped = tap;
  self->tap_up = time;
  self->tap_x = self->x0;
  self->tap_y = self->y0;
}

static void
on_drag_cancel (GtkGesture *gesture, GdkEventSequence *sequence, WindowMode *self)
{
  stop_hold (self);
  self->down = self->moving = self->second = self->tapped = FALSE;
}

/* ---- the × and the end of the header --------------------------------------------------------------------------- */

/* the window goes, as GTK's own × has it. An app whose "close-request" is Back's (the Dialer: its search, then its
 * screens) asks vibeos_window_mode_closing and lets it go; one that finishes something first (saving, speaking) still
 * does that. `self` can be gone with the window */
static void
on_close_clicked (GtkWidget *button, WindowMode *self)
{
  GtkWindow *window = g_object_ref (self->window);

  g_object_set_data (G_OBJECT (window), "vibeos-window-mode-closing", GINT_TO_POINTER (TRUE));
  gtk_window_close (window);
  g_object_set_data (G_OBJECT (window), "vibeos-window-mode-closing", NULL);
  g_object_unref (window);
}

gboolean
vibeos_window_mode_closing (GtkWindow *window)
{
  g_return_val_if_fail (GTK_IS_WINDOW (window), FALSE);
  return g_object_get_data (G_OBJECT (window), "vibeos-window-mode-closing") != NULL;
}

/* a bar that leaves room at its end itself (it lays its end out): a top bar, a search pill, a search's bar */
static gboolean
is_bar (GtkWidget *widget)
{
  return VIBEOS_IS_TOP_BAR (widget) || VIBEOS_IS_SEARCH_BAR (widget) || VIBEOS_IS_SEARCH_VIEW (widget);
}

/* how far in a widget at the header's end is moved for the window's × (set_inset) */
static int
inset_of (GtkWidget *widget)
{
  return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (widget), "vibeos-window-inset"));
}

/* room at the end of a widget at the header's end for the window's × (or none again): a bar's, or a margin more than
 * its own (a ⋮'s, a box of actions', a pill's: the widget's margin, which adds to its style's) */
static void
set_inset (GtkWidget *widget, int inset)
{
  int now = inset_of (widget);

  if (inset == now)
    return;
  if (VIBEOS_IS_TOP_BAR (widget))
    vibeos_top_bar_set_end_inset (VIBEOS_TOP_BAR (widget), inset);
  else if (VIBEOS_IS_SEARCH_BAR (widget))
    vibeos_search_bar_set_end_inset (VIBEOS_SEARCH_BAR (widget), inset);
  else if (VIBEOS_IS_SEARCH_VIEW (widget))
    vibeos_search_view_set_end_inset (VIBEOS_SEARCH_VIEW (widget), inset);
  else
    gtk_widget_set_margin_end (widget, gtk_widget_get_margin_end (widget) - now + inset);
  if (inset)
    gtk_widget_add_css_class (widget, "vibeos-window-end");
  else
    gtk_widget_remove_css_class (widget, "vibeos-window-end");
  g_object_set_data (G_OBJECT (widget), "vibeos-window-inset", GINT_TO_POINTER (inset));
}

/* the distance from the overlay's end of the middle of `widget` in the header, or -1 */
static double
from_end (WindowMode *self, GtkWidget *widget, int width, gboolean rtl)
{
  graphene_rect_t b;

  if (!gtk_widget_compute_bounds (widget, self->overlay, &b) || b.origin.y >= BAND)
    return -1;
  return rtl ? b.origin.x + b.size.width / 2 : width - (b.origin.x + b.size.width / 2);
}

/* the distance from the overlay's end of the end of `widget` in the header, or -1 */
static double
edge_from_end (WindowMode *self, GtkWidget *widget, int width, gboolean rtl)
{
  graphene_rect_t b;

  if (!gtk_widget_compute_bounds (widget, self->overlay, &b) || b.origin.y >= BAND)
    return -1;
  return rtl ? b.origin.x : width - (b.origin.x + b.size.width);
}

/* the same of the glyph nearest the end in `widget` (its ⋮), or -1 where it shows none */
static double
end_glyph (WindowMode *self, GtkWidget *widget, int width, gboolean rtl)
{
  double best = -1;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      double d;

      if (!gtk_widget_get_mapped (child))
        continue;
      d = GTK_IS_IMAGE (child) ? from_end (self, child, width, rtl) : end_glyph (self, child, width, rtl);
      if (d >= 0 && (best < 0 || d < best))
        best = d;
    }
  return best;
}

static void
unshift (GtkWidget *widget)
{
  set_inset (widget, 0);
}

/* the ⋮s and top bars at the header's end, found under `widget` */
static void
find_ends (WindowMode *self, GtkWidget *widget, int width, gboolean rtl, GPtrArray *found)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      graphene_rect_t bounds;
      gboolean bar;

      if (child == self->close || !gtk_widget_get_mapped (child))
        continue;
      bar = is_bar (child);
      if ((bar || gtk_widget_has_css_class (child, "vibeos-top-bar-end") ||
           gtk_widget_has_css_class (child, "vibeos-header-end")) &&
          gtk_widget_compute_bounds (child, self->overlay, &bounds) &&
          vibeos_window_mode_at_end (&bounds, width, rtl, bar ? 0 : inset_of (child)))
        {
          /* what is in it moves in with it */
          g_ptr_array_add (found, g_object_ref (child));
          continue;
        }
      if (!bar)
        find_ends (self, child, width, rtl, found);
    }
}

/* As a window, the ⋮ (and the actions of a VibeosTopBar) at the end of the header moves in so that the × takes its
 * place: the ⋮'s glyph one 48 dp target from the ×'s, wherever the app's own header put it (a top bar's 22 dp from
 * the end, as the ×'s; a search pill's further in, which then moves in less), their targets side by side (the owner,
 * 12-19: "... and x being too close"); anything else, and everything once the window is full screen again, is where
 * it was. Checked after each frame drawn while it is a window: a page pushed brings a new header, a list beside its
 * detail page puts its header's end in the middle of the window, where no × is. */
static void
sync_ends (WindowMode *self)
{
  g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func (g_object_unref);
  gboolean rtl = FALSE;
  double close = -1;
  int width = 0;

  if (self->floating && self->overlay)
    {
      graphene_rect_t b;

      width = gtk_widget_get_width (self->overlay);
      rtl = gtk_widget_get_direction (self->overlay) == GTK_TEXT_DIR_RTL;
      find_ends (self, self->overlay, width, rtl, found);
      if (gtk_widget_get_mapped (self->close) && gtk_widget_compute_bounds (self->close, self->overlay, &b))
        close = rtl ? b.origin.x + b.size.width / 2 : width - (b.origin.x + b.size.width / 2);
    }
  for (guint i = 0; i < self->shifted->len; i++)
    {
      GtkWidget *widget = g_ptr_array_index (self->shifted, i);

      if (!g_ptr_array_find (found, widget, NULL))
        unshift (widget);
    }
  for (guint i = 0; i < found->len; i++)
    {
      GtkWidget *widget = g_ptr_array_index (found, i);
      double glyph = close < 0 ? -1 : end_glyph (self, widget, width, rtl);
      /* the glyph's centre one target from the ×'s; an end with no glyph (a text button: Vibe's Skip) by its own end,
       * its target beside the ×'s (the same for a target of 48 dp; a wider one does not reach under the ×) */
      double to = VIBEOS_WINDOW_MODE_CLOSE;
      int inset = VIBEOS_WINDOW_MODE_CLOSE;

      if (close >= 0 && glyph < 0 && !is_bar (widget))
        {
          glyph = edge_from_end (self, widget, width, rtl);
          to = VIBEOS_WINDOW_MODE_CLOSE / 2.0;
        }
      /* (where it was full screen: as far from the end less what it is moved in now; a glyph nearer the start than a
       * target and a half, a bar's back arrow or a pill's search icon with nothing at its end, is not the end's) */
      if (glyph >= 0)
        glyph -= inset_of (widget);
      if (glyph >= 0 && glyph <= 1.5 * VIBEOS_WINDOW_MODE_CLOSE)
        inset = CLAMP ((int) round (close + to - glyph), 0, 2 * VIBEOS_WINDOW_MODE_CLOSE);
      set_inset (widget, inset);
    }
  g_ptr_array_set_size (self->shifted, 0);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (self->shifted, g_object_ref (g_ptr_array_index (found, i)));
}

/* a top bar, or a header an app marked (vibeos_window_mode_set_header) */
static gboolean
is_header (GtkWidget *widget)
{
  return VIBEOS_IS_TOP_BAR (widget) || VIBEOS_IS_SEARCH_VIEW (widget) ||
         g_object_get_data (G_OBJECT (widget), "vibeos-window-header");
}

/* a header at the window's top the band's height, or its own again: a top bar's own, or the size it asked for */
static void
set_in_band (GtkWidget *widget, gboolean in_band)
{
  int asked;

  if (VIBEOS_IS_TOP_BAR (widget))
    {
      vibeos_top_bar_set_in_band (VIBEOS_TOP_BAR (widget), in_band);
      return;
    }
  if (VIBEOS_IS_SEARCH_VIEW (widget))
    {
      vibeos_search_view_set_in_band (VIBEOS_SEARCH_VIEW (widget), in_band);
      return;
    }
  if (in_band == !!g_object_get_data (G_OBJECT (widget), "vibeos-window-header-in"))
    return;
  if (in_band)
    {
      gtk_widget_get_size_request (widget, NULL, &asked);
      g_object_set_data (G_OBJECT (widget), "vibeos-window-header-asked", GINT_TO_POINTER (asked + 2));
      gtk_widget_set_size_request (widget, -1, BAND);
    }
  else
    {
      asked = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (widget), "vibeos-window-header-asked")) - 2;
      gtk_widget_set_size_request (widget, -1, asked);
    }
  g_object_set_data (G_OBJECT (widget), "vibeos-window-header-in", GINT_TO_POINTER (in_band));
}

/* the top bars at the window's top, found under `widget` (what starts below the band is not looked into) */
static void
find_top_bars (WindowMode *self, GtkWidget *widget, GPtrArray *found)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      graphene_rect_t b;

      if (child == self->close || child == self->band || !gtk_widget_get_mapped (child) ||
          !gtk_widget_compute_bounds (child, self->overlay, &b) || b.origin.y >= BAND)
        continue;
      if (is_header (child))
        {
          if (fabs (b.origin.y) < 1)
            g_ptr_array_add (found, g_object_ref (child));
          continue;
        }
      find_top_bars (self, child, found);
    }
}

/* As a window, a top bar at the window's top is the band's height, a compact one too (a settings page's 56 dp would
 * leave its content's first card under the band's line), and so is a header an app marked; full screen again, its
 * own */
static void
sync_top_bars (WindowMode *self)
{
  g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func (g_object_unref);

  if (self->floating && self->overlay)
    find_top_bars (self, self->overlay, found);
  for (guint i = 0; i < self->tall->len; i++)
    {
      GtkWidget *bar = g_ptr_array_index (self->tall, i);

      if (!g_ptr_array_find (found, bar, NULL))
        set_in_band (bar, FALSE);
    }
  for (guint i = 0; i < found->len; i++)
    set_in_band (g_ptr_array_index (found, i), TRUE);
  g_ptr_array_set_size (self->tall, 0);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (self->tall, g_object_ref (g_ptr_array_index (found, i)));
}

/* A search pill at the window's top (a VibeosSearchBar the app put a gap above: Contacts' 8 dp) in the middle of the
 * band while a window, as the bars' parts are (VIBEOS_TOP_BAR_HEIGHT / 2: the owner, 12-19, "in window header the
 * texts and ... and x buttons are not vertically centered"); full screen at its own gap again. Its top margin moves
 * and its bottom one the other way, so what is under it stays where it was. (A gap of the app's style, not a margin
 * of the widget's, is the app's to move: Software's, Notes') */
static void
set_pill_top (GtkWidget *pill, int delta)
{
  int saved = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (pill), "vibeos-window-pill-margin"));
  int top = gtk_widget_get_margin_top (pill), bottom = gtk_widget_get_margin_bottom (pill);

  if (delta)
    {
      delta = CLAMP (delta, -top, bottom);
      if (!delta)
        return;
      if (!saved)
        g_object_set_data (G_OBJECT (pill), "vibeos-window-pill-margin", GINT_TO_POINTER (delta));
      else
        g_object_set_data (G_OBJECT (pill), "vibeos-window-pill-margin", GINT_TO_POINTER (saved + delta));
      gtk_widget_set_margin_top (pill, top + delta);
      gtk_widget_set_margin_bottom (pill, bottom - delta);
    }
  else if (saved)
    {
      gtk_widget_set_margin_top (pill, top - saved);
      gtk_widget_set_margin_bottom (pill, bottom + saved);
      g_object_set_data (G_OBJECT (pill), "vibeos-window-pill-margin", NULL);
    }
}

static void
find_pills (WindowMode *self, GtkWidget *widget, GPtrArray *found)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      graphene_rect_t b;

      if (child == self->close || child == self->band || !gtk_widget_get_mapped (child) || VIBEOS_IS_TOP_BAR (child) ||
          !gtk_widget_compute_bounds (child, self->overlay, &b) || b.origin.y >= BAND)
        continue;
      if (VIBEOS_IS_SEARCH_BAR (child))
        {
          if (b.origin.y > -0.5 && b.origin.y + b.size.height <= BAND + 0.5)
            g_ptr_array_add (found, g_object_ref (child));
          continue;
        }
      find_pills (self, child, found);
    }
}

static void
sync_pills (WindowMode *self)
{
  g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func (g_object_unref);

  if (self->floating && self->overlay)
    find_pills (self, self->overlay, found);
  for (guint i = 0; i < self->pills->len; i++)
    {
      GtkWidget *pill = g_ptr_array_index (self->pills, i);

      if (!g_ptr_array_find (found, pill, NULL))
        set_pill_top (pill, 0);
    }
  for (guint i = 0; i < found->len; i++)
    {
      GtkWidget *pill = g_ptr_array_index (found, i);
      graphene_rect_t b;
      int delta;

      if (!gtk_widget_compute_bounds (pill, self->overlay, &b))
        continue;
      delta = (int) round ((BAND - b.size.height) / 2 - b.origin.y);
      if (delta)
        set_pill_top (pill, delta);
    }
  g_ptr_array_set_size (self->pills, 0);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (self->pills, g_object_ref (g_ptr_array_index (found, i)));
}

/* A label with Android's font padding (vibeos_label_set_font_padding: 3 dp over a 22 sp title, 1 under it) sits 1 dp
 * low in a bar; in the band as a window, its two margins evened out (the same room: nothing moves but its text), so
 * its box and its text are in the band's middle with the window's other header parts (the owner, 12-19: "the texts
 * ... are not vertically centered, lower than center"); full screen, Android's again. Its own margins are kept as
 * "vibeos-window-padding" (top x 1024 + bottom + 1), and taken again where the label set them anew (a new text
 * size) */
static void
set_padding_even (GtkWidget *label, gboolean even)
{
  int kept = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (label), "vibeos-window-padding"));
  int top = gtk_widget_get_margin_top (label), bottom = gtk_widget_get_margin_bottom (label);

  if (even)
    {
      if (kept && top == (top + bottom) / 2 + (top + bottom) % 2 && bottom == (top + bottom) / 2)
        {
          int was_top = (kept - 1) / 1024, was_bottom = (kept - 1) % 1024;

          if (was_top + was_bottom == top + bottom)
            return;
        }
      g_object_set_data (G_OBJECT (label), "vibeos-window-padding", GINT_TO_POINTER (top * 1024 + bottom + 1));
      gtk_widget_set_margin_top (label, (top + bottom) / 2 + (top + bottom) % 2);
      gtk_widget_set_margin_bottom (label, (top + bottom) / 2);
    }
  else if (kept)
    {
      gtk_widget_set_margin_top (label, (kept - 1) / 1024);
      gtk_widget_set_margin_bottom (label, (kept - 1) % 1024);
      g_object_set_data (G_OBJECT (label), "vibeos-window-padding", NULL);
    }
}

static void
find_padded (WindowMode *self, GtkWidget *widget, GPtrArray *found)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      graphene_rect_t b;

      if (child == self->close || child == self->band || !gtk_widget_get_mapped (child) ||
          !gtk_widget_compute_bounds (child, self->overlay, &b) || b.origin.y >= BAND)
        continue;
      if (GTK_IS_LABEL (child))
        {
          if (g_object_get_data (G_OBJECT (child), "vibeos-font-padding") && b.origin.y > -0.5 &&
              b.origin.y + b.size.height <= BAND + 0.5)
            g_ptr_array_add (found, g_object_ref (child));
          continue;
        }
      find_padded (self, child, found);
    }
}

static void
sync_padded (WindowMode *self)
{
  g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func (g_object_unref);

  if (self->floating && self->overlay)
    find_padded (self, self->overlay, found);
  for (guint i = 0; i < self->padded->len; i++)
    if (!g_ptr_array_find (found, g_ptr_array_index (self->padded, i), NULL))
      set_padding_even (g_ptr_array_index (self->padded, i), FALSE);
  for (guint i = 0; i < found->len; i++)
    set_padding_even (g_ptr_array_index (found, i), TRUE);
  g_ptr_array_set_size (self->padded, 0);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (self->padded, g_object_ref (g_ptr_array_index (found, i)));
}

/* ---- room to take hold of ------------------------------------------------------------------------------------- */

/* A window of its own keeps room on its header to take hold of, to move it (the owner's Mi Pad round, 12-19): of the
 * band, ROOM_WIDE dp on nothing that takes touches in a window ROOM_WIDE_WINDOW dp wide or more, ROOM_NARROW in a
 * narrower one, on each of three rows (a 48 dp button's top, middle and bottom), looked at as the touch is
 * (on_handle) in steps of ROOM_CELL dp. A search field in the band gives way, as what it takes is what frees room
 * there (a pill in the middle of a row that is no control): it takes what the rest of the band leaves
 * (vibeos_search_field_width), or with too little its magnifier only (vibeos-search.h). Worked out again as the
 * window's width or a field changes, after the frame is drawn, and for a few frames after, until it holds: what the
 * change moves too (a pill's ⋮ out of it, at the header's end) is laid out a frame later. */
#define ROOM_WIDE_WINDOW 640
#define ROOM_WIDE        200
#define ROOM_NARROW      120
#define ROOM_CELL        8

int
vibeos_window_mode_field_room (GtkWidget *field)
{
  return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (field), "vibeos-window-field-room"));
}

void
vibeos_window_mode_field_seen (GtkWidget *field, double width)
{
  g_object_set_data (G_OBJECT (field), "vibeos-window-field-width", GINT_TO_POINTER ((int) round (width) + 1));
}

/* what a field took last, dp */
static int
field_took (GtkWidget *field)
{
  return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (field), "vibeos-window-field-width")) - 1;
}

/* the search fields in the band: a search view's row is there too, at the top of the view */
static void
find_fields (WindowMode *self, GtkWidget *widget, GPtrArray *found)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      graphene_rect_t b;

      if (child == self->close || child == self->band || !gtk_widget_get_mapped (child) ||
          !gtk_widget_compute_bounds (child, self->overlay, &b) || b.origin.y >= BAND ||
          b.origin.y + b.size.height <= 0)
        continue;
      /* (a field's widget may be a little taller than the band, its row in the band's middle: the Dialer's bar, with
       * its margins round the pill; not a page that holds one further down) */
      if (field_took (child) >= 0 &&
          (VIBEOS_IS_SEARCH_VIEW (child) ? b.origin.y < 0.5
                                         : b.origin.y > -0.5 && b.origin.y < BAND / 2 && b.size.height <= BAND + 16))
        {
          g_ptr_array_add (found, g_object_ref (child));
          continue;
        }
      find_fields (self, child, found);
    }
}

static void
set_room (WindowMode *self, GtkWidget *field, int room)
{
  gboolean collapsed = self->floating && room > 0 && room < VIBEOS_SEARCH_FIELD_LEAST &&
                       gtk_widget_has_css_class (field, "vibeos-search-collapsible");

  if (room == vibeos_window_mode_field_room (field))
    return;
  g_object_set_data (G_OBJECT (field), "vibeos-window-field-room", GINT_TO_POINTER (room));
  if (collapsed)
    gtk_widget_add_css_class (field, "vibeos-search-collapsed");
  else
    gtk_widget_remove_css_class (field, "vibeos-search-collapsed");
  gtk_widget_queue_resize (field);
}

static void
sync_room (WindowMode *self)
{
  static const int rows[] = { 8, 24, 40 };
  g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func (g_object_unref);
  int width, free_least = G_MAXINT, need, share;
  guint sig;

  if (self->floating && self->overlay)
    find_fields (self, self->overlay, found);
  for (guint i = 0; i < self->fields->len; i++)
    if (!g_ptr_array_find (found, g_ptr_array_index (self->fields, i), NULL))
      set_room (self, g_ptr_array_index (self->fields, i), 0);
  g_ptr_array_set_size (self->fields, 0);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (self->fields, g_object_ref (g_ptr_array_index (found, i)));
  if (!found->len)
    {
      self->room_sig = 0;
      return;
    }
  width = gtk_widget_get_width (self->overlay);
  sig = (guint) width;
  for (guint i = 0; i < found->len; i++)
    {
      GtkWidget *field = g_ptr_array_index (found, i);

      sig = sig * 31 + GPOINTER_TO_UINT (field) + (guint) field_took (field) * 7 +
            (guint) vibeos_window_mode_field_room (field) * 13;
    }
  if (sig != self->room_sig)
    self->room_frames = 4;
  else if (self->room_frames <= 0)
    return;
  self->room_sig = sig;
  self->room_frames--;
  for (guint r = 0; r < G_N_ELEMENTS (rows); r++)
    {
      int n = 0;

      for (int x = ROOM_CELL / 2; x < width; x += ROOM_CELL)
        n += on_handle (self, x, rows[r]);
      free_least = MIN (free_least, n * ROOM_CELL);
    }
  need = (width >= ROOM_WIDE_WINDOW ? ROOM_WIDE : ROOM_NARROW) - free_least;
  /* (shared out among the fields: a pill in each pane's header) */
  share = need > 0 ? (need + (int) found->len - 1) / (int) found->len : need / (int) found->len;
  for (guint i = 0; i < found->len; i++)
    {
      GtkWidget *field = g_ptr_array_index (found, i);
      int room = vibeos_window_mode_field_room (field), took = field_took (field), want;

      if (need > 0)
        want = took - share;
      /* room again as the window is made wider: what is free past what it must keep, two steps of it at least */
      else if (room > 0 && need <= -2 * ROOM_CELL)
        want = MAX (took - share, room);
      else
        continue;
      if (!gtk_widget_has_css_class (field, "vibeos-search-collapsible"))
        want = MAX (want, VIBEOS_SEARCH_FIELD_LEAST);
      want = MAX (want, 1);
      set_room (self, field, want >= VIBEOS_SEARCH_FIELD_MAX ? 0 : want);
    }
}

/* GTK's frame round a window of its own is its shadow and, round the window, a ring of GTK's own resize from every
 * edge (12 px, the input region GTK sets on each allocation: update_realized_window_properties). A window of its own
 * is resized by the shell, from its bottom corners and bottom middle (extension/freewindows.js Handles), and a touch
 * beside it is what is under it: the input is the window's, its frame's (the shadow's room leaves it out) */
static void
clip_input (WindowMode *self)
{
  cairo_rectangle_int_t frame;
  cairo_region_t *region;
  double x, y;

  if (!self->framed || !self->floating || !self->surface)
    return;
  gtk_native_get_surface_transform (GTK_NATIVE (self->window), &x, &y);
  frame = (cairo_rectangle_int_t) { (int) round (x), (int) round (y), gtk_widget_get_width (GTK_WIDGET (self->window)),
                                    gtk_widget_get_height (GTK_WIDGET (self->window)) };
  if (frame.width <= 0 || frame.height <= 0)
    return;
  region = cairo_region_create_rectangle (&frame);
  gdk_surface_set_input_region (self->surface, region);
  cairo_region_destroy (region);
}

/* after GTK's layout, before the frame is drawn and committed: GTK's input region is set again with each allocation */
static void
on_layout (GdkFrameClock *clock, WindowMode *self)
{
  clip_input (self);
}

static void
on_after_paint (GdkFrameClock *clock, WindowMode *self)
{
  if (self->floating || self->shifted->len)
    sync_ends (self);
  if (self->floating || self->tall->len)
    sync_top_bars (self);
  if (self->floating || self->pills->len)
    sync_pills (self);
  if (self->floating || self->padded->len)
    sync_padded (self);
  if (self->floating || self->fields->len)
    sync_room (self);
}

/* ---- one tone across the band ---------------------------------------------------------------------------------- */

/* The band is a veil over what the app has at its top: two panes' tops of two colours (a rail of the window's surface
 * beside a page of a container's, Settings' sidebar beside its page, a search view's bar) made it two tones. As a
 * window, every surface the app paints across the band's whole height is, in the band, the one at its end, where the
 * × is (the owner's one top bar, 12-19: "the rail or sidebar heads take the band's veil over the same base as the
 * rest"); below the band each keeps its own. A surface is an opaque colour as tall as the band from the window's
 * top: a control (a pill, a button's ripple) is shorter, a picture is not a colour. Done on the content's drawing,
 * round the root overlay (vibeos_window_mode_wrap), only while a window */

typedef struct { float x, y; } Offset;

/* a walk of the content's drawing, in paint order, up to the band's own (a cairo node at the top, the band's size):
 * what the app draws over the band after it (a sheet, a drawer, a menu, a dialog) is left as it is */
typedef struct
{
  float    end;           /* where the band's end is: under the × */
  float    band_w;        /* the band's size */
  gboolean passed;        /* the band's drawing is behind */
  gboolean found;         /* base found */
  GdkRGBA  base;          /* the surface's colour at the end */
} Walk;

static gboolean
spans_band (const graphene_rect_t *r)
{
  return r->origin.y <= 0.5 && r->origin.y + r->size.height >= BAND - 1 && r->size.width > 0;
}

/* whether `node`, at `b` in the overlay's coordinates, is the band's drawing: then the walk is past it */
static gboolean
is_band_node (GskRenderNode *node, const graphene_rect_t *b, Walk *w)
{
  return gsk_render_node_get_node_type (node) == GSK_CAIRO_NODE && fabs (b->origin.x) < 0.5 &&
         fabs (b->origin.y) < 0.5 && fabs (b->size.width - w->band_w) < 0.5 && fabs (b->size.height - BAND) < 0.5;
}

/* the opaque colour of the last surface across the band at the end, before the band */
static void
find_base (GskRenderNode *node, Offset at, Walk *w)
{
  graphene_rect_t b;

  if (w->passed)
    return;
  gsk_render_node_get_bounds (node, &b);
  b.origin.x += at.x;
  b.origin.y += at.y;
  if (is_band_node (node, &b, w))
    {
      w->passed = TRUE;
      return;
    }
  if (b.origin.y >= BAND || b.origin.y + b.size.height <= 0)
    return;
  switch (gsk_render_node_get_node_type (node))
    {
    case GSK_COLOR_NODE:
      if (spans_band (&b) && b.origin.x <= w->end && w->end < b.origin.x + b.size.width &&
          gsk_color_node_get_color (node)->alpha >= 0.999)
        {
          w->base = *gsk_color_node_get_color (node);
          w->found = TRUE;
        }
      break;
    case GSK_CONTAINER_NODE:
      for (guint i = 0; i < gsk_container_node_get_n_children (node); i++)
        find_base (gsk_container_node_get_child (node, i), at, w);
      break;
    case GSK_TRANSFORM_NODE:
      {
        GskTransform *t = gsk_transform_node_get_transform (node);
        float dx, dy;

        if (gsk_transform_get_category (t) >= GSK_TRANSFORM_CATEGORY_2D_TRANSLATE)
          {
            gsk_transform_to_translate (t, &dx, &dy);
            find_base (gsk_transform_node_get_child (node), (Offset) { at.x + dx, at.y + dy }, w);
          }
      }
      break;
    case GSK_CLIP_NODE:
      find_base (gsk_clip_node_get_child (node), at, w);
      break;
    case GSK_ROUNDED_CLIP_NODE:
      find_base (gsk_rounded_clip_node_get_child (node), at, w);
      break;
    case GSK_DEBUG_NODE:
      find_base (gsk_debug_node_get_child (node), at, w);
      break;
    default:
      break;
    }
}

static gboolean
same_colour (const GdkRGBA *a, const GdkRGBA *b)
{
  return fabs (a->red - b->red) < 0.002 && fabs (a->green - b->green) < 0.002 && fabs (a->blue - b->blue) < 0.002 &&
         fabs (a->alpha - b->alpha) < 0.002;
}

/* `node` with its surfaces across the band, before the band's drawing, in the base colour there; `node` itself (a
 * new reference) where nothing changes */
static GskRenderNode *
rebase (GskRenderNode *node, Offset at, Walk *w)
{
  graphene_rect_t b, local;
  GskRenderNode *child, *done;

  if (w->passed)
    return gsk_render_node_ref (node);
  gsk_render_node_get_bounds (node, &local);
  b = local;
  b.origin.x += at.x;
  b.origin.y += at.y;
  if (is_band_node (node, &b, w))
    {
      w->passed = TRUE;
      return gsk_render_node_ref (node);
    }
  if (b.origin.y >= BAND || b.origin.y + b.size.height <= 0)
    return gsk_render_node_ref (node);
  switch (gsk_render_node_get_node_type (node))
    {
    case GSK_COLOR_NODE:
      {
        const GdkRGBA *colour = gsk_color_node_get_color (node);
        GskRenderNode *parts[2];
        float top = BAND - at.y - local.origin.y;   /* the band's height down the node, in its own coordinates */

        if (!spans_band (&b) || colour->alpha < 0.999 || same_colour (colour, &w->base))
          return gsk_render_node_ref (node);
        parts[0] = gsk_color_node_new (&w->base, &GRAPHENE_RECT_INIT (local.origin.x, local.origin.y,
                                                                      local.size.width, MIN (top, local.size.height)));
        if (top >= local.size.height)
          return parts[0];
        parts[1] = gsk_color_node_new (colour, &GRAPHENE_RECT_INIT (local.origin.x, local.origin.y + top,
                                                                    local.size.width, local.size.height - top));
        done = gsk_container_node_new (parts, 2);
        gsk_render_node_unref (parts[0]);
        gsk_render_node_unref (parts[1]);
        return done;
      }
    case GSK_CONTAINER_NODE:
      {
        guint n = gsk_container_node_get_n_children (node);
        GskRenderNode **children = g_new (GskRenderNode *, n);
        gboolean changed = FALSE;

        for (guint i = 0; i < n; i++)
          {
            children[i] = rebase (gsk_container_node_get_child (node, i), at, w);
            changed |= children[i] != gsk_container_node_get_child (node, i);
          }
        done = changed ? gsk_container_node_new (children, n) : gsk_render_node_ref (node);
        for (guint i = 0; i < n; i++)
          gsk_render_node_unref (children[i]);
        g_free (children);
        return done;
      }
    case GSK_TRANSFORM_NODE:
      {
        GskTransform *t = gsk_transform_node_get_transform (node);
        float dx, dy;

        if (gsk_transform_get_category (t) < GSK_TRANSFORM_CATEGORY_2D_TRANSLATE)
          return gsk_render_node_ref (node);
        gsk_transform_to_translate (t, &dx, &dy);
        child = rebase (gsk_transform_node_get_child (node), (Offset) { at.x + dx, at.y + dy }, w);
        done = child == gsk_transform_node_get_child (node) ? gsk_render_node_ref (node)
                                                            : gsk_transform_node_new (child, t);
        gsk_render_node_unref (child);
        return done;
      }
    case GSK_CLIP_NODE:
      child = rebase (gsk_clip_node_get_child (node), at, w);
      done = child == gsk_clip_node_get_child (node) ? gsk_render_node_ref (node)
                                                     : gsk_clip_node_new (child, gsk_clip_node_get_clip (node));
      gsk_render_node_unref (child);
      return done;
    case GSK_ROUNDED_CLIP_NODE:
      child = rebase (gsk_rounded_clip_node_get_child (node), at, w);
      done = child == gsk_rounded_clip_node_get_child (node)
               ? gsk_render_node_ref (node) : gsk_rounded_clip_node_new (child, gsk_rounded_clip_node_get_clip (node));
      gsk_render_node_unref (child);
      return done;
    case GSK_DEBUG_NODE:
      child = rebase (gsk_debug_node_get_child (node), at, w);
      done = child == gsk_debug_node_get_child (node)
               ? gsk_render_node_ref (node)
               : gsk_debug_node_new (child, g_strdup (gsk_debug_node_get_message (node)));
      gsk_render_node_unref (child);
      return done;
    default:
      return gsk_render_node_ref (node);
    }
}

/* the window's child, round its root overlay (GtkOverlay is final): draws it with one tone across the band while a
 * window */
typedef struct { GtkWidget parent; } VibeosBandBase;
typedef struct { GtkWidgetClass parent_class; } VibeosBandBaseClass;

static GType vibeos_band_base_get_type (void);
G_DEFINE_FINAL_TYPE (VibeosBandBase, vibeos_band_base, GTK_TYPE_WIDGET)

static void
vibeos_band_base_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GtkRoot *root = gtk_widget_get_root (widget);
  WindowMode *self = GTK_IS_WINDOW (root) ? mode_of (GTK_WINDOW (root)) : NULL;
  GtkWidget *child = gtk_widget_get_first_child (widget);
  GtkSnapshot *own;
  GskRenderNode *node, *done;
  Walk w = { 0 };

  if (!child)
    return;
  if (!self || !self->floating || self->overlay != child || !self->band || !gtk_widget_get_mapped (self->band))
    {
      gtk_widget_snapshot_child (widget, child, snapshot);
      return;
    }
  own = gtk_snapshot_new ();
  gtk_widget_snapshot_child (widget, child, own);
  node = gtk_snapshot_free_to_node (own);
  if (!node)
    return;
  /* the end: under the ×, the right but in a right-to-left language */
  w.end = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? 1 : gtk_widget_get_width (widget) - 1;
  w.band_w = gtk_widget_get_width (self->band);
  find_base (node, (Offset) { 0, 0 }, &w);
  w.passed = FALSE;
  done = w.found ? rebase (node, (Offset) { 0, 0 }, &w) : gsk_render_node_ref (node);
  gtk_snapshot_append_node (snapshot, done);
  gsk_render_node_unref (done);
  gsk_render_node_unref (node);
}

static void
vibeos_band_base_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (vibeos_band_base_parent_class)->dispose (object);
}

static void
vibeos_band_base_class_init (VibeosBandBaseClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vibeos_band_base_dispose;
  GTK_WIDGET_CLASS (klass)->snapshot = vibeos_band_base_snapshot;
  gtk_widget_class_set_layout_manager_type (GTK_WIDGET_CLASS (klass), GTK_TYPE_BIN_LAYOUT);
}

static void
vibeos_band_base_init (VibeosBandBase *self)
{
}

GtkWidget *
vibeos_window_mode_wrap (GtkWidget *overlay)
{
  GtkWidget *base = g_object_new (vibeos_band_base_get_type (), NULL);

  gtk_widget_set_parent (overlay, base);
  return base;
}

/* ---- the state ------------------------------------------------------------------------------------------------- */

static void
relayout (GtkWidget *widget)
{
  gtk_widget_queue_allocate (widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    relayout (child);
}

static void
apply (WindowMode *self, gboolean available, gboolean floating)
{
  floating = available && floating;
  if (self->available == available && self->floating == floating)
    return;
  self->available = available;
  self->floating = floating;
  self->tapped = FALSE;
  if (self->close)
    gtk_widget_set_visible (self->close, floating);
  if (self->band)
    gtk_widget_set_visible (self->band, floating);
  if (self->grip)
    gtk_widget_set_visible (self->grip, available);
  if (floating)
    gtk_widget_add_css_class (GTK_WIDGET (self->window), "vibeos-floating");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (self->window), "vibeos-floating");
  /* GTK's frame round a window of its own: its shadow outside the window's size (the compositor's window geometry
   * leaves it out, so the shell's frame is the window's), none full screen */
  if (self->framed)
    {
      gtk_window_set_decorated (self->window, floating);
      clip_input (self);
    }
  sync_ends (self);
  sync_top_bars (self);
  sync_pills (self);
  sync_padded (self);
  sync_room (self);
  /* what places its parts by the window's state (a rail's header: vibeos-nav-rail.c; an app's own search bar) laid out
   * again, as a window's new size would (a state with no new size: the tests') */
  if (self->overlay)
    relayout (self->overlay);
}

static void
sync_state (WindowMode *self)
{
  GdkToplevelState state;
  gboolean available;

  if (self->test_state)
    return;
  available = self->surface && GDK_IS_TOPLEVEL (self->surface) && gdk_surface_get_mapped (self->surface) &&
              vibeos_window_mode_enabled ();
  state = available ? gdk_toplevel_get_state (GDK_TOPLEVEL (self->surface)) : 0;
  /* in full screen proper (a video's) there is no header to take hold of */
  available = available && self->floatable && !(state & GDK_TOPLEVEL_STATE_FULLSCREEN);
  apply (self, available, !(state & VIBEOS_LAYOUT_NOT_FLOATING));
}

static void
on_realize (GtkWidget *window, WindowMode *self)
{
  self->surface = g_object_ref (gtk_native_get_surface (GTK_NATIVE (window)));
  g_signal_connect_swapped (self->surface, "notify::state", G_CALLBACK (sync_state), self);
  g_signal_connect_swapped (self->surface, "notify::mapped", G_CALLBACK (sync_state), self);
  g_signal_connect_swapped (self->surface, "enter-monitor", G_CALLBACK (sync_state), self);
  self->clock = gdk_surface_get_frame_clock (self->surface);
  if (self->clock)
    {
      g_object_ref (self->clock);
      g_signal_connect (self->clock, "after-paint", G_CALLBACK (on_after_paint), self);
      g_signal_connect_after (self->clock, "layout", G_CALLBACK (on_layout), self);
    }
  sync_state (self);
}

static void
on_unrealize (GtkWidget *window, WindowMode *self)
{
  if (self->surface)
    g_signal_handlers_disconnect_by_data (self->surface, self);
  g_clear_object (&self->surface);
  if (self->clock)
    g_signal_handlers_disconnect_by_data (self->clock, self);
  g_clear_object (&self->clock);
  sync_state (self);
}

static void
detach (WindowMode *self)
{
  if (!self->overlay)
    return;
  gtk_widget_remove_controller (self->overlay, GTK_EVENT_CONTROLLER (self->drag));
  stop_hold (self);
  if (self->close && gtk_widget_get_parent (self->close) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->close);
  if (self->band && gtk_widget_get_parent (self->band) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->band);
  if (self->anchor && gtk_widget_get_parent (self->anchor) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->anchor);
  if (self->grip && gtk_widget_get_parent (self->grip) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->grip);
  g_clear_object (&self->grip);
  g_clear_object (&self->close);
  g_clear_object (&self->band);
  g_clear_object (&self->anchor);
  g_clear_object (&self->overlay);
  self->drag = NULL;
}

static void
mode_free (gpointer data)
{
  WindowMode *self = data;

  detach (self);
  if (self->surface)
    g_signal_handlers_disconnect_by_data (self->surface, self);
  g_clear_object (&self->surface);
  if (self->clock)
    g_signal_handlers_disconnect_by_data (self->clock, self);
  g_clear_object (&self->clock);
  g_ptr_array_unref (self->shifted);
  g_ptr_array_unref (self->tall);
  g_ptr_array_unref (self->pills);
  g_ptr_array_unref (self->padded);
  g_ptr_array_unref (self->fields);
  modes = g_list_remove (modes, self);
  g_free (self);
}

static void
draw_band (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  GdkRGBA text;
  gboolean dark;

  gtk_widget_get_color (GTK_WIDGET (area), &text);
  /* light text: a dark window */
  dark = 0.2126 * text.red + 0.7152 * text.green + 0.0722 * text.blue > 0.5;
  cairo_set_source_rgba (cr, text.red, text.green, text.blue, dark ? BAND_VEIL_DARK : BAND_VEIL_LIGHT);
  cairo_rectangle (cr, 0, 0, width, height - 1);
  cairo_fill (cr);
  if (dark)
    cairo_set_source_rgba (cr, 0, 0, 0, BAND_LINE_DARK);
  else
    cairo_set_source_rgba (cr, text.red, text.green, text.blue, BAND_LINE_LIGHT);
  cairo_rectangle (cr, 0, height - 1, width, 1);
  cairo_fill (cr);
}

/* the grip: a target in the middle of the window's top, as tall as a third of the header, over what the app has there;
 * nothing in it takes touches, so the touches there are the window's handle's. Wherever the window can be one of its
 * own, full screen too: it is the only way in by a double tap or a drag for a header that is all controls. Nothing
 * of it is drawn (the owner, 12-19: "small white bar on top in the middle ... remove it", full screen too; it was
 * Android's caption handle, a 32 x 4 bar) */
static void
add_grip (WindowMode *self)
{
  self->grip = g_object_ref (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
  gtk_widget_add_css_class (self->grip, "vibeos-window-grip");
  gtk_widget_set_halign (self->grip, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->grip, GTK_ALIGN_START);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->grip), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
  gtk_widget_set_visible (self->grip, self->available);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), self->grip);
}

void
vibeos_window_mode_attach (GtkWindow *window, GtkWidget *overlay)
{
  WindowMode *self = mode_of (window);
  GtkGesture *drag;

  if (!self)
    {
      self = g_new0 (WindowMode, 1);
      self->window = window;
      self->floatable = !g_object_get_data (G_OBJECT (window), "vibeos-window-unfloatable");
      modes = g_list_prepend (modes, self);
      self->shifted = g_ptr_array_new_with_free_func (g_object_unref);
      self->pills = g_ptr_array_new_with_free_func (g_object_unref);
      self->padded = g_ptr_array_new_with_free_func (g_object_unref);
      self->fields = g_ptr_array_new_with_free_func (g_object_unref);
      self->tall = g_ptr_array_new_with_free_func (g_object_unref);
      g_object_set_data_full (G_OBJECT (window), "vibeos-window-mode", self, mode_free);
      g_signal_connect (window, "realize", G_CALLBACK (on_realize), self);
      g_signal_connect (window, "unrealize", G_CALLBACK (on_unrealize), self);
      if (gtk_widget_get_realized (GTK_WIDGET (window)))
        on_realize (GTK_WIDGET (window), self);
    }
  detach (self);
  self->overlay = g_object_ref (overlay);

  /* GTK's frame, where there are windows of their own (a tablet; never a phone's): an empty title bar, before the
   * window is shown, makes it client-side decorated; it is decorated, its frame drawn, only while a window (apply) */
  if (!self->framed && !gtk_widget_get_realized (GTK_WIDGET (window)) && !gtk_window_get_titlebar (window) &&
      vibeos_window_mode_enabled ())
    {
      GtkWidget *none = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

      gtk_widget_set_visible (none, FALSE);
      gtk_window_set_titlebar (window, none);
      gtk_window_set_decorated (window, FALSE);
      self->framed = TRUE;
    }

  /* the header band of a window of its own, as a GTK app's title bar on the tablet (draw_band): BAND dp, the bar's
   * height, set here and nowhere else. Under the ×, and under whatever the app puts over its content after it; it
   * takes no touches */
  self->band = g_object_ref (gtk_drawing_area_new ());
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (self->band), draw_band, NULL, NULL);
  gtk_widget_add_css_class (self->band, "vibeos-window-band");
  gtk_widget_set_size_request (self->band, -1, BAND);
  gtk_widget_set_valign (self->band, GTK_ALIGN_START);
  gtk_widget_set_can_target (self->band, FALSE);
  gtk_widget_set_can_focus (self->band, FALSE);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->band), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
  gtk_widget_set_visible (self->band, self->floating);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->band);

  /* the ×, at the end of the header, where the ⋮ is (vibeos-top-bar.h): under whatever the app puts over its content
   * after it (a menu, a sheet, a dialog's scrim) */
  self->close = g_object_ref (vibeos_icon_button_new ("window-close-symbolic"));
  gtk_widget_add_css_class (self->close, "vibeos-top-bar-end");
  gtk_widget_add_css_class (self->close, "vibeos-window-close");
  gtk_widget_set_halign (self->close, GTK_ALIGN_END);
  gtk_widget_set_valign (self->close, GTK_ALIGN_START);
  gtk_widget_set_margin_top (self->close, (BAND - VIBEOS_WINDOW_MODE_CLOSE) / 2);
  gtk_widget_set_size_request (self->close, -1, VIBEOS_WINDOW_MODE_CLOSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->close), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Close"), -1);
  g_signal_connect (self->close, "clicked", G_CALLBACK (on_close_clicked), self);
  gtk_widget_set_visible (self->close, self->floating);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->close);

  if (g_object_get_data (G_OBJECT (self->window), "vibeos-window-grip"))
    add_grip (self);

  /* where the long press's menu opens from: a 48 dp target's place round the finger, seen by nothing */
  self->anchor = g_object_ref (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
  gtk_widget_set_size_request (self->anchor, 48, 48);
  gtk_widget_set_halign (self->anchor, GTK_ALIGN_START);
  gtk_widget_set_valign (self->anchor, GTK_ALIGN_START);
  gtk_widget_set_can_target (self->anchor, FALSE);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->anchor), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
  gtk_widget_set_visible (self->anchor, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), self->anchor);

  /* before the content's own gestures (the capture phase), so that a drag down from a see-through header is the
   * window's before a scroll view under it takes it; it claims nothing until it is a double tap or a drag */
  drag = gtk_gesture_drag_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (drag), 0);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
  gtk_event_controller_set_name (GTK_EVENT_CONTROLLER (drag), "vibeos-window-mode");
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_drag_cancel), self);
  gtk_widget_add_controller (overlay, GTK_EVENT_CONTROLLER (drag));
  self->drag = drag;
  sync_ends (self);
}

void
vibeos_window_mode_put_under_band (GtkWidget *child)
{
  GtkRoot *root = gtk_widget_get_root (child);
  WindowMode *self = GTK_IS_WINDOW (root) ? mode_of (GTK_WINDOW (root)) : NULL;

  if (self && self->band && self->overlay && gtk_widget_get_parent (child) == self->overlay &&
      gtk_widget_get_parent (self->band) == self->overlay)
    gtk_widget_insert_before (child, self->overlay, self->band);
}

/* ---- the API --------------------------------------------------------------------------------------------------- */

gboolean
vibeos_window_can_float (GtkWindow *window)
{
  WindowMode *self = mode_of (window);

  return self && self->available;
}

void
vibeos_window_set_floatable (GtkWindow *window, gboolean floatable)
{
  WindowMode *self = mode_of (window);

  if (!self)
    {
      /* before its content: kept until then */
      g_object_set_data (G_OBJECT (window), "vibeos-window-unfloatable", GINT_TO_POINTER (!floatable));
      return;
    }
  self->floatable = floatable;
  if (self->test_state)
    {
      if (!floatable)
        apply (self, FALSE, FALSE);
      return;
    }
  if (!floatable && self->floating)
    gtk_window_maximize (window);
  sync_state (self);
}

gboolean
vibeos_window_is_floating (GtkWindow *window)
{
  WindowMode *self = mode_of (window);

  return self && self->floating;
}

void
vibeos_window_set_floating (GtkWindow *window, gboolean floating)
{
  WindowMode *self = mode_of (window);

  if (!self || !self->available)
    return;
  if (self->test_state)
    {
      apply (self, TRUE, floating);
      return;
    }
  /* the shell gives the window its size and place, the one it last had as a window (freewindows.js) */
  if (floating)
    gtk_window_unmaximize (window);
  else
    gtk_window_maximize (window);
}

const char *
vibeos_window_mode_menu_label (GtkWindow *window)
{
  WindowMode *self = mode_of (window);

  if (!self || !self->available)
    return NULL;
  return self->floating ? _("Full screen") : _("Open as window");
}

void
vibeos_window_mode_set_state_for_test (GtkWindow *window, gboolean available, gboolean floating)
{
  WindowMode *self = mode_of (window);

  g_return_if_fail (self != NULL);
  self->test_state = TRUE;
  apply (self, available, floating);
}

GtkWidget *
vibeos_window_mode_get_close (GtkWindow *window)
{
  WindowMode *self = mode_of (window);

  return self ? self->close : NULL;
}

void
vibeos_window_mode_let_through (GtkWidget *widget, gboolean through)
{
  g_object_set_data (G_OBJECT (widget), "vibeos-window-mode-through", GINT_TO_POINTER (through));
}

gboolean
vibeos_window_mode_owns_point (GtkWidget *widget, double x, double y)
{
  GtkRoot *root = gtk_widget_get_root (widget);
  WindowMode *self = GTK_IS_WINDOW (root) ? mode_of (GTK_WINDOW (root)) : NULL;
  graphene_point_t p;

  return self && self->available && self->overlay &&
         gtk_widget_compute_point (widget, self->overlay, &GRAPHENE_POINT_INIT (x, y), &p) && on_handle (self, p.x, p.y);
}

void
vibeos_window_mode_set_free_at (GtkWidget *widget, VibeosWindowModeFreeAt free_at)
{
  g_object_set_data (G_OBJECT (widget), "vibeos-window-mode-free-at", free_at);
}

char *
vibeos_window_mode_handle_map (GtkWindow *window)
{
  WindowMode *self = mode_of (window);
  GString *out;
  int width;

  if (!self || !self->overlay)
    return NULL;
  width = gtk_widget_get_width (self->overlay);
  out = g_string_new (NULL);
  for (int y = 8; y < BAND; y += 16)
    {
      g_string_append_printf (out, "%s%d:", out->len ? " " : "", y);
      for (int x = 4; x < width; x += 8)
        g_string_append_c (out, on_handle (self, x, y) ? '#' : '.');
    }
  return g_string_free (out, FALSE);
}

void
vibeos_window_mode_set_header (GtkWidget *widget)
{
  g_object_set_data (G_OBJECT (widget), "vibeos-window-header", GINT_TO_POINTER (TRUE));
}

void
vibeos_window_mode_add_grip (GtkWindow *window)
{
  WindowMode *self = mode_of (window);

  g_object_set_data (G_OBJECT (window), "vibeos-window-grip", GINT_TO_POINTER (TRUE));
  if (self && self->overlay && !self->grip)
    add_grip (self);
}
