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
#include "vibeos-pressable.h"
#include "vibeos-top-bar.h"

#define BAND VIBEOS_TOP_BAR_HEIGHT   /* the header: every app's bar is this tall, at the window's top */

typedef struct
{
  GtkWindow  *window;           /* the owner: this is its object data */
  GtkWidget  *overlay;          /* the content's root overlay, while there is one */
  GtkWidget  *close;            /* the ×, an overlay of the root overlay */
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
         hypot (x - first_x, y - first_y) <= VIBEOS_WINDOW_MODE_DOUBLE_TAP_SLOP;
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
on_handle (WindowMode *self, double x, double y)
{
  GtkWidget *picked;

  if (y < 0 || y >= BAND)
    return FALSE;
  picked = gtk_widget_pick (self->overlay, x, y, GTK_PICK_DEFAULT);
  for (GtkWidget *w = picked; w && w != self->overlay; w = gtk_widget_get_parent (w))
    {
      g_autoptr(GListModel) controllers = NULL;

      if (w == self->close || g_object_get_data (G_OBJECT (w), "vibeos-tappable") || GTK_IS_BUTTON (w) ||
          GTK_IS_EDITABLE (w) || GTK_IS_TEXT_VIEW (w) || GTK_IS_SWITCH (w) || GTK_IS_RANGE (w) ||
          GTK_IS_DROP_DOWN (w) || GTK_IS_MENU_BUTTON (w) || GTK_IS_POPOVER (w))
        return FALSE;
      if (GTK_IS_SCROLLED_WINDOW (w) || GTK_IS_VIEWPORT (w) || g_str_has_suffix (G_OBJECT_TYPE_NAME (w), "ScrollView"))
        continue;
      controllers = gtk_widget_observe_controllers (w);
      for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
        {
          g_autoptr(GtkEventController) controller = g_list_model_get_item (controllers, i);

          if (GTK_IS_GESTURE (controller))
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
}

static void
on_drag_update (GtkGestureDrag *drag, double dx, double dy, WindowMode *self)
{
  if (!self->down || self->moving)
    return;
  switch (vibeos_window_mode_drag (self->floating, dx, dy))
    {
    case 1:
      begin_move (self);
      break;
    case -1:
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
  self->down = self->moving = self->second = self->tapped = FALSE;
}

/* ---- the × and the end of the header --------------------------------------------------------------------------- */

static void
on_close_clicked (GtkWidget *button, WindowMode *self)
{
  gtk_window_close (self->window);
}

static void
unshift (GtkWidget *widget)
{
  if (VIBEOS_IS_TOP_BAR (widget))
    vibeos_top_bar_set_end_inset (VIBEOS_TOP_BAR (widget), 0);
  else
    gtk_widget_remove_css_class (widget, "vibeos-window-end");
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
      bar = VIBEOS_IS_TOP_BAR (child);
      if ((bar || gtk_widget_has_css_class (child, "vibeos-top-bar-end")) &&
          gtk_widget_compute_bounds (child, self->overlay, &bounds) &&
          vibeos_window_mode_at_end (&bounds, width, rtl,
                                     !bar && gtk_widget_has_css_class (child, "vibeos-window-end")))
        g_ptr_array_add (found, g_object_ref (child));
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

      if (VIBEOS_IS_TOP_BAR (widget))
        vibeos_top_bar_set_end_inset (VIBEOS_TOP_BAR (widget), VIBEOS_WINDOW_MODE_CLOSE);
      else
        gtk_widget_add_css_class (widget, "vibeos-window-end");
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
  if (self->close && gtk_widget_get_parent (self->close) == self->overlay)
    gtk_overlay_remove_overlay (GTK_OVERLAY (self->overlay), self->close);
  g_clear_object (&self->close);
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
