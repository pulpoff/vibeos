/* Text fields for a finger (nt-touch.h), as the Contacts editor does it. */
#include "nt-touch.h"

#include <math.h>

#define TOUCH_SLOP_DP 8.0

/* GTK asks for the keyboard as a tap on a field lifts, and the compositor takes the request in with the next commit,
 * which a tap handled here does not bring: a change to the field's hints commits (one hint the keyboard ignores, on
 * and off) */
static void
on_released (GtkGestureClick *gesture, int n_press, double x, double y, GtkWidget *editable)
{
  GdkEvent *event = gtk_event_controller_get_current_event (GTK_EVENT_CONTROLLER (gesture));
  GtkInputHints hints;

  if (!event || gdk_device_get_source (gdk_event_get_device (event)) != GDK_SOURCE_TOUCHSCREEN
      || !gtk_widget_has_focus (editable))
    return;
  if (GTK_IS_TEXT (editable))
    {
      hints = gtk_text_get_input_hints (GTK_TEXT (editable));
      gtk_text_set_input_hints (GTK_TEXT (editable), hints ^ GTK_INPUT_HINT_VERTICAL_WRITING);
      gtk_text_set_input_hints (GTK_TEXT (editable), hints);
    }
  else if (GTK_IS_TEXT_VIEW (editable))
    {
      hints = gtk_text_view_get_input_hints (GTK_TEXT_VIEW (editable));
      gtk_text_view_set_input_hints (GTK_TEXT_VIEW (editable), hints ^ GTK_INPUT_HINT_VERTICAL_WRITING);
      gtk_text_view_set_input_hints (GTK_TEXT_VIEW (editable), hints);
    }
}

static void
find_gestures (GtkWidget *editable)
{
  GListModel *controllers = gtk_widget_observe_controllers (editable);

  for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
    {
      g_autoptr(GObject) controller = g_list_model_get_item (controllers, i);

      if (GTK_IS_GESTURE_CLICK (controller) && !g_object_get_data (G_OBJECT (editable), "nt-click"))
        {
          g_object_set_data (G_OBJECT (editable), "nt-click", controller);
          g_signal_connect_after (controller, "released", G_CALLBACK (on_released), editable);
        }
      else if (GTK_IS_GESTURE_DRAG (controller) && !g_object_get_data (G_OBJECT (editable), "nt-drag"))
        g_object_set_data (G_OBJECT (editable), "nt-drag", controller);
    }
  g_object_unref (controllers);
}

static void
hold (GtkWidget *editable, gboolean on)
{
  static const struct { const char *key, *signal; } claims[] = { { "nt-click", "pressed" }, { "nt-drag", "drag-update" } };

  if (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (editable), "nt-held")) == on)
    return;
  g_object_set_data (G_OBJECT (editable), "nt-held", GINT_TO_POINTER (on));
  for (guint i = 0; i < G_N_ELEMENTS (claims); i++)
    {
      GObject *gesture = g_object_get_data (G_OBJECT (editable), claims[i].key);
      guint id = gesture ? g_signal_lookup (claims[i].signal, G_OBJECT_TYPE (gesture)) : 0;

      if (!id)
        continue;
      if (on)
        g_signal_handlers_block_matched (gesture, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DATA, id, 0, NULL, NULL, editable);
      else
        g_signal_handlers_unblock_matched (gesture, G_SIGNAL_MATCH_ID | G_SIGNAL_MATCH_DATA, id, 0, NULL, NULL,
                                           editable);
    }
}

static gboolean
event_point (GdkEvent *event, GtkWidget *widget, graphene_point_t *out)
{
  GtkNative *native = gtk_widget_get_native (widget);
  double x, y, nx, ny;

  if (!native)
    return FALSE;
  gdk_event_get_position (event, &x, &y);
  gtk_native_get_surface_transform (native, &nx, &ny);
  return gtk_widget_compute_point (GTK_WIDGET (native), widget,
                                   &GRAPHENE_POINT_INIT ((float) (x - nx), (float) (y - ny)), out);
}

static void
place_cursor (GtkWidget *editable, GdkEvent *event)
{
  graphene_point_t p;

  if (!event_point (event, editable, &p))
    return;
  if (GTK_IS_TEXT_VIEW (editable))
    {
      GtkTextIter iter;
      int bx, by;

      gtk_text_view_window_to_buffer_coords (GTK_TEXT_VIEW (editable), GTK_TEXT_WINDOW_WIDGET, (int) p.x, (int) p.y,
                                             &bx, &by);
      gtk_text_view_get_iter_at_location (GTK_TEXT_VIEW (editable), &iter, bx, by);
      gtk_text_buffer_place_cursor (gtk_text_view_get_buffer (GTK_TEXT_VIEW (editable)), &iter);
    }
  else
    {
      const char *text = gtk_editable_get_text (GTK_EDITABLE (editable));
      g_autoptr(PangoLayout) layout = gtk_widget_create_pango_layout (editable, text);
      int index = 0, trailing = 0;

      pango_layout_xy_to_index (layout, (int) (p.x * PANGO_SCALE), 0, &index, &trailing);
      gtk_editable_set_position (GTK_EDITABLE (editable), (int) g_utf8_pointer_to_offset (text, text + index) + trailing);
    }
}

static gboolean
on_touch (GtkEventControllerLegacy *controller, GdkEvent *event, GtkWidget *editable)
{
  GdkEventType type = gdk_event_get_event_type (event);
  double x, y;

  if (type != GDK_TOUCH_BEGIN && type != GDK_TOUCH_UPDATE && type != GDK_TOUCH_END && type != GDK_TOUCH_CANCEL)
    return GDK_EVENT_PROPAGATE;
  gdk_event_get_position (event, &x, &y);
  if (type == GDK_TOUCH_BEGIN)
    {
      g_object_set_data (G_OBJECT (editable), "nt-x", GINT_TO_POINTER ((int) x));
      g_object_set_data (G_OBJECT (editable), "nt-y", GINT_TO_POINTER ((int) y));
      hold (editable, TRUE);
    }
  else if (type == GDK_TOUCH_END
           && hypot (x - GPOINTER_TO_INT (g_object_get_data (G_OBJECT (editable), "nt-x")),
                     y - GPOINTER_TO_INT (g_object_get_data (G_OBJECT (editable), "nt-y"))) < TOUCH_SLOP_DP)
    {
      if (gtk_widget_has_focus (editable))
        place_cursor (editable, event);
      else
        {
          gtk_widget_grab_focus (editable);
          place_cursor (editable, event);
        }
    }
  if (type == GDK_TOUCH_END || type == GDK_TOUCH_CANCEL)
    hold (editable, FALSE);
  return GDK_EVENT_PROPAGATE;
}

void
nt_touch_field (GtkWidget *area, GtkWidget *editable)
{
  GtkEventController *touch = gtk_event_controller_legacy_new ();

  gtk_event_controller_set_propagation_phase (touch, GTK_PHASE_CAPTURE);
  g_signal_connect (touch, "event", G_CALLBACK (on_touch), editable);
  gtk_widget_add_controller (area, touch);
  find_gestures (editable);
}
