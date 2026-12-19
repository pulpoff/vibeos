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

typedef struct
{
  GtkWindow  *window;           /* the owner: this is its object data */
  GtkWidget  *overlay;          /* the content's root overlay, while there is one */
  GtkWidget  *close;            /* the ×, an overlay of the root overlay */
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
vibeos_window_mode_at_end (const graphene_rect_t *bounds, int width, gboolean rtl, gboolean shifted)
{
  double inset = shifted ? VIBEOS_WINDOW_MODE_CLOSE : 0;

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

static void
on_close_clicked (GtkWidget *button, WindowMode *self)
{
  gtk_window_close (self->window);
}

/* a bar that leaves room at its end itself (it lays its end out): a top bar, a search pill, a search's bar */
static gboolean
is_bar (GtkWidget *widget)
{
  return VIBEOS_IS_TOP_BAR (widget) || VIBEOS_IS_SEARCH_BAR (widget) || VIBEOS_IS_SEARCH_VIEW (widget);
}

/* room at the end of a widget at the header's end for the window's × (or none again): a bar's, or a ⋮'s margin */
static void
set_inset (GtkWidget *widget, int inset)
{
  if (VIBEOS_IS_TOP_BAR (widget))
    vibeos_top_bar_set_end_inset (VIBEOS_TOP_BAR (widget), inset);
  else if (VIBEOS_IS_SEARCH_BAR (widget))
    vibeos_search_bar_set_end_inset (VIBEOS_SEARCH_BAR (widget), inset);
  else if (VIBEOS_IS_SEARCH_VIEW (widget))
    vibeos_search_view_set_end_inset (VIBEOS_SEARCH_VIEW (widget), inset);
  else if (inset)
    gtk_widget_add_css_class (widget, "vibeos-window-end");
  else
    gtk_widget_remove_css_class (widget, "vibeos-window-end");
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
          vibeos_window_mode_at_end (&bounds, width, rtl,
                                     !bar && gtk_widget_has_css_class (child, "vibeos-window-end")))
        {
          /* what is in it moves in with it */
          g_ptr_array_add (found, g_object_ref (child));
          continue;
        }
      if (!bar)
        find_ends (self, child, width, rtl, found);
    }
}

/* As a window, the ⋮ (and the actions of a VibeosTopBar) at the end of the header moves in by the ×'s width, so that
 * the × takes its place; anything else, and everything once the window is full screen again, is where it was. Checked
 * after each frame drawn while it is a window: a page pushed brings a new header, a list beside its detail page
 * puts its header's end in the middle of the window, where no × is. */
static void
sync_ends (WindowMode *self)
{
  g_autoptr(GPtrArray) found = g_ptr_array_new_with_free_func (g_object_unref);

  if (self->floating && self->overlay)
    find_ends (self, self->overlay, gtk_widget_get_width (self->overlay),
               gtk_widget_get_direction (self->overlay) == GTK_TEXT_DIR_RTL, found);
  for (guint i = 0; i < self->shifted->len; i++)
    {
      GtkWidget *widget = g_ptr_array_index (self->shifted, i);

      if (!g_ptr_array_find (found, widget, NULL))
        unshift (widget);
    }
  for (guint i = 0; i < found->len; i++)
    {
      GtkWidget *widget = g_ptr_array_index (found, i);

      set_inset (widget, VIBEOS_WINDOW_MODE_CLOSE);
    }
  g_ptr_array_set_size (self->shifted, 0);
  for (guint i = 0; i < found->len; i++)
    g_ptr_array_add (self->shifted, g_object_ref (g_ptr_array_index (found, i)));
}

static void
on_after_paint (GdkFrameClock *clock, WindowMode *self)
{
  if (self->floating || self->shifted->len)
    sync_ends (self);
}

/* ---- the state ------------------------------------------------------------------------------------------------- */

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
  if (self->grip)
    gtk_widget_set_visible (self->grip, available);
  if (floating)
    gtk_widget_add_css_class (GTK_WIDGET (self->window), "vibeos-floating");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (self->window), "vibeos-floating");
  sync_ends (self);
  if (self->overlay)
    gtk_widget_queue_draw (self->overlay);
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
  if (self->anchor && gtk_widget_get_parent (self->anchor) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->anchor);
  if (self->grip && gtk_widget_get_parent (self->grip) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->grip);
  g_clear_object (&self->grip);
  g_clear_object (&self->close);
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
  modes = g_list_remove (modes, self);
  g_free (self);
}

/* the grip: a short bar in the middle of the window's top, on a target as tall as a third of the header, over what
 * the app has there; nothing in it takes touches, so the touches there are the window's handle's. Wherever the window
 * can be one of its own, full screen too, as Android's app handle on a tablet's full-screen app: it is the only way
 * in by a double tap or a drag for a header that is all controls */
static void
add_grip (WindowMode *self)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  self->grip = g_object_ref (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
  gtk_widget_add_css_class (self->grip, "vibeos-window-grip");
  gtk_widget_set_halign (self->grip, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->grip, GTK_ALIGN_START);
  gtk_widget_set_halign (bar, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (bar, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (self->grip), bar);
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
      g_object_set_data_full (G_OBJECT (window), "vibeos-window-mode", self, mode_free);
      g_signal_connect (window, "realize", G_CALLBACK (on_realize), self);
      g_signal_connect (window, "unrealize", G_CALLBACK (on_unrealize), self);
      if (gtk_widget_get_realized (GTK_WIDGET (window)))
        on_realize (GTK_WIDGET (window), self);
    }
  detach (self);
  self->overlay = g_object_ref (overlay);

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
vibeos_window_mode_add_grip (GtkWindow *window)
{
  WindowMode *self = mode_of (window);

  g_object_set_data (G_OBJECT (window), "vibeos-window-grip", GINT_TO_POINTER (TRUE));
  if (self && self->overlay && !self->grip)
    add_grip (self);
}
