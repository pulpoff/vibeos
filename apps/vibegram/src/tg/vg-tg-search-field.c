/* vg-tg-search-field: Telegram's search field at rest (vg-tg-search-field.h). FragmentSearchField.java:98-171
 * (the pieces), 186-217 (the colours). */
#include "vg-tg-search-field.h"
#include "vg-tg-icon.h"
#include "vg-tg-theme.h"
#include "vg-draw.h"

#include <vibeos.h>

#define PADDING  4.0
#define RADIUS   20.0
#define ICON_X   12.0
#define TEXT_X   48.0

struct _VgTgSearchField {
  GtkWidget    parent;
  PangoLayout *hint;
};

G_DEFINE_FINAL_TYPE (VgTgSearchField, vg_tg_search_field, GTK_TYPE_WIDGET)

enum { SIG_ACTIVATE, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
vg_tg_search_field_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                            int *minimum_baseline, int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = (int) (2 * PADDING + TEXT_X + 24);
  else
    *minimum = *natural = VG_TG_SEARCH_FIELD_HEIGHT;
}

static void
vg_tg_search_field_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgSearchField *self = VG_TG_SEARCH_FIELD (widget);
  double w = gtk_widget_get_width (widget) - 2 * PADDING, h = VG_TG_SEARCH_FIELD_HEIGHT - 2 * PADDING;
  GdkRGBA fill = vg_tg_color_alpha (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT, vg_tg_dark () ? 0.07f : 0.05f);
  GdkRGBA icon = vg_tg_color_alpha (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT, 0.6f);
  GdkRGBA hint = vg_tg_color_alpha (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT, 0.5f);
  PangoRectangle logical;

  if (w <= 0)
    return;
  vg_draw_rect (snapshot, PADDING, PADDING, w, h, RADIUS, &fill);
  vg_tg_icon_snapshot (snapshot, widget, "outline_search_1_24", PADDING + ICON_X, PADDING + (h - 24) / 2, 24, &icon);
  pango_layout_set_width (self->hint, MAX (1, (int) (w - 2 * TEXT_X)) * PANGO_SCALE);
  pango_layout_get_extents (self->hint, NULL, &logical);
  vg_draw_text (snapshot, self->hint, PADDING + TEXT_X, PADDING + (h - (double) logical.height / PANGO_SCALE) / 2,
                &hint);
}

static void
on_released (GtkGestureClick *gesture, int n, double x, double y, VgTgSearchField *self)
{
  if (y >= PADDING && y <= VG_TG_SEARCH_FIELD_HEIGHT - PADDING)
    g_signal_emit (self, signals[SIG_ACTIVATE], 0);
}

static void
refont (VgTgSearchField *self)
{
  vg_draw_layout_font (self->hint, 15, 400);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_tg_search_field_dispose (GObject *object)
{
  VgTgSearchField *self = VG_TG_SEARCH_FIELD (object);

  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_object (&self->hint);
  G_OBJECT_CLASS (vg_tg_search_field_parent_class)->dispose (object);
}

static void
vg_tg_search_field_class_init (VgTgSearchFieldClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_search_field_dispose;
  widget_class->measure = vg_tg_search_field_measure;
  widget_class->snapshot = vg_tg_search_field_snapshot;
  signals[SIG_ACTIVATE] = g_signal_new ("activate", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 0);
  gtk_widget_class_set_activate_signal (widget_class, signals[SIG_ACTIVATE]);
  gtk_widget_class_set_css_name (widget_class, "vg-tg-search-field");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_BUTTON);
}

static void
vg_tg_search_field_init (VgTgSearchField *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->hint = vg_draw_layout (GTK_WIDGET (self), 15, 400);
  pango_layout_set_ellipsize (self->hint, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->hint, TRUE);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  gtk_widget_set_cursor_from_name (GTK_WIDGET (self), "text");
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (refont), self);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
}

GtkWidget *
vg_tg_search_field_new (const char *hint)
{
  GtkWidget *self = g_object_new (VG_TYPE_TG_SEARCH_FIELD, NULL);

  vg_tg_search_field_set_hint (VG_TG_SEARCH_FIELD (self), hint);
  return self;
}

void
vg_tg_search_field_set_hint (VgTgSearchField *self, const char *hint)
{
  g_return_if_fail (VG_IS_TG_SEARCH_FIELD (self));
  pango_layout_set_text (self->hint, hint ? hint : "", -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, hint ? hint : "", -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}
