/* The search bar: see search-bar.h. */
#include "search-bar.h"
#include "text.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define BAR_HEIGHT      VIBEOS_SEARCH_BAR_HEIGHT        /* the collapsed pill and the expanded row: every search bar's */
#define MARGIN          8       /* round the collapsed bar; none once expanded */
#define CORNER          (BAR_HEIGHT / 2.0)
#define BUTTON          48
#define ICON            24
#define START           8       /* the magnifier's inset */
#define BACK_START      (VIBEOS_TOP_BAR_BACK_CENTRE - BUTTON / 2)       /* the back arrow's: every back arrow's */
#define TEXT_START      (START + BUTTON + 8)    /* the collapsed hint's, from the pill's start: 72 dp in with the margin */
#define FIELD_START     VIBEOS_TOP_BAR_TITLE_BACK_X     /* the field's: where a title starts after the back arrow */
#define CLEAR_END       (VIBEOS_TOP_BAR_END_CENTRE - BUTTON / 2)        /* the ✕'s glyph 22 dp from the end */
#define EXPAND_MS       200
#define MARGIN_FRACTION 0.8     /* where the expand animation starts the margins from */

#define BACKGROUND      VIBEOS_SURFACE_CONTAINER_HIGHEST
#define BAR_ICON        VIBEOS_ON_SURFACE_VARIANT

#define HINT_STYLE      ((TextStyle) { TEXT_ROBOTO, 16, 700 })  /* the collapsed bar's "Search contacts": the field's */

struct _DialerSearchBar
{
  GtkWidget parent;
  GtkWidget *mic, *menu;                /* the collapsed row's buttons */
  GtkWidget *back, *field, *clear;      /* the expanded row */
  PangoLayout *hint;
  VibeosRipple ripple;
  VibeosAnim *anim;
  double progress;              /* the cross-fade: 0 the collapsed row … 1 the expanded one */
  double fraction;              /* the margins, 0 expanded to 1 collapsed */
  gboolean expanded;
  gboolean rounded;             /* the rounded background; the expanded bar is square once it is open */
  gboolean focus;               /* the field takes the focus when the expand ends */
  gboolean skip_change;
};

G_DEFINE_FINAL_TYPE (DialerSearchBar, dialer_search_bar, GTK_TYPE_WIDGET)

enum { SEARCH_CLICKED, BACK_CLICKED, QUERY_CHANGED, VOICE_CLICKED, MENU_CLICKED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* ---- geometry ------------------------------------------------------------------------------------------------- */

/* the bar is BAR_HEIGHT tall, collapsed or expanded; its margins are rounded down to whole device pixels. It
 * starts with MARGIN margins (which fraction 1 gives too); after a collapse they stay where the animation left them,
 * at MARGIN_FRACTION, so a bar that has been opened once sits a little higher. The widget is the bar and both
 * margins tall in every state: expanded, the row is at its top. */
static double
px_floor (GtkWidget *widget, double dp)
{
  int scale = vibeos_device_scale (widget);

  return floor (dp * scale) / scale;
}

/* the bar's row: the widget's width, or on a wide window a phone's in the middle of it (in a window of its own the
 * window's middle, and no more than its header leaves it), the header free at its sides (libvibeos's
 * vibeos-search.h); only the row takes touches */
static double
row_start (GtkWidget *widget, double *row)
{
  double width = gtk_widget_get_width (widget);

  double x;

  *row = vibeos_search_field_width (widget, width);
  x = vibeos_search_field_x (widget, width, *row);
  /* (from the left: the field's x is from the start, the right in a right-to-left language) */
  if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
    x = width - x - *row;
  return px_floor (widget, x);
}

/* at the top of a tablet's window of its own (libvibeos's vibeos-window-mode.h): the bar, collapsed or expanded, in
 * the middle of the window's header band with the window's other header parts (the owner, 12-19: "in window header
 * the texts and ... and x buttons are not vertically centered"), and the open row the band's tone, with no colour of
 * its own (one top bar) */
static gboolean
in_band (GtkWidget *widget)
{
  GtkRoot *root = gtk_widget_get_root (widget);
  GtkOverlay *overlay = vibeos_window_get_overlay (widget);
  graphene_point_t top;

  return GTK_IS_WINDOW (root) && vibeos_window_is_floating (GTK_WINDOW (root)) && overlay &&
         gtk_widget_compute_point (widget, GTK_WIDGET (overlay), &GRAPHENE_POINT_INIT (0, 0), &top) &&
         fabs (top.y) < 1;
}

/* In a window of its own, a row narrower than the bar at the window's end: its ⋮ out of it, at the bar's end, its
 * centre one 48 dp target before the ×'s as every header's ⋮ (the owner's one rule, 12-19), and the row short of it;
 * -1 where the ⋮ is in the row */
static double
menu_out (DialerSearchBar *self, double start, double row)
{
  GtkWidget *widget = GTK_WIDGET (self);
  GtkOverlay *overlay = vibeos_window_get_overlay (widget);
  double width = gtk_widget_get_width (widget);
  graphene_point_t end;

  if (row >= width || !in_band (widget) || !overlay ||
      !gtk_widget_compute_point (widget, GTK_WIDGET (overlay), &GRAPHENE_POINT_INIT (width, 0), &end) ||
      fabs (end.x - gtk_widget_get_width (GTK_WIDGET (overlay))) > 1)
    return -1;
  return width - VIBEOS_TOP_BAR_END_CENTRE - 48 - BUTTON / 2.0;
}

static graphene_rect_t
bar_rect (DialerSearchBar *self)
{
  GtkWidget *widget = GTK_WIDGET (self);
  double margin = px_floor (widget, MARGIN * self->fraction);
  double row, start = row_start (widget, &row), menu = menu_out (self, start, row);

  if (menu >= 0)
    row = MAX (MIN (row, menu - 4 + margin - start), 2 * margin + 2 * BUTTON + TEXT_START);

  GtkRoot *root = gtk_widget_get_root (widget);
  /* on a tablet's window of its own, its end clear of the window's × (libvibeos's vibeos-window-mode.h): the bar is at
   * the window's top, its ⋮ where the × goes; the ⋮'s centre one 48 dp target before the ×'s, which is a top bar's ⋮'s
   * place (VIBEOS_TOP_BAR_END_CENTRE), the bar's end then where the ×'s target begins (the owner, 12-19: "... and x
   * being too close"; 48 alone left it 56 dp from the ×); a phone's row in the middle of a wide window is clear of it */
  double room = row >= gtk_widget_get_width (widget) && GTK_IS_WINDOW (root) &&
                vibeos_window_is_floating (GTK_WINDOW (root))
                  ? VIBEOS_TOP_BAR_END_CENTRE + 48 - margin - BUTTON / 2.0 : 0;

  start += gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? room : 0;
  return GRAPHENE_RECT_INIT (start + margin, in_band (widget) ? (VIBEOS_TOP_BAR_HEIGHT - BAR_HEIGHT) / 2.0 : margin,
                             row - 2 * margin - room, BAR_HEIGHT);
}

/* the background: the bar, and as it expands on a wide window out to the widget's sides, the open row's band across
 * as on a phone */
static graphene_rect_t
band_rect (DialerSearchBar *self, const graphene_rect_t *bar)
{
  GtkWidget *widget = GTK_WIDGET (self);
  double row, start = row_start (widget, &row);
  double before = start * self->progress, after = (gtk_widget_get_width (widget) - start - row) * self->progress;

  return GRAPHENE_RECT_INIT (bar->origin.x - before, bar->origin.y, bar->size.width + before + after, BAR_HEIGHT);
}

static void
dialer_search_bar_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  DialerSearchBar *self = DIALER_SEARCH_BAR (widget);
  graphene_rect_t bar = bar_rect (self);
  double x = bar.origin.x, right = bar.origin.x + bar.size.width;
  double button_y = bar.origin.y + (BAR_HEIGHT - BUTTON) / 2;
  double field_end = gtk_widget_get_visible (self->clear) ? right - CLEAR_END - BUTTON : right;
  int field_h;

  double row, start = row_start (widget, &row), menu = menu_out (self, start, row);
  int in_row = menu >= 0 ? 1 : 2;

  /* collapsed: centred in the bar; ⋮ at the end (or out of it, at the bar's end: menu_out), the mic before it */
  gtk_widget_allocate (self->menu, BUTTON, BUTTON, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (menu >= 0 ? menu : right - BUTTON,
                                                                            button_y)));
  gtk_widget_allocate (self->mic, BUTTON, BUTTON, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (right - in_row * BUTTON, button_y)));
  /* the collapsed hint ends short of the mic, ellipsized at a large font size */
  pango_layout_set_width (self->hint, MAX (0, (int) ((right - in_row * BUTTON - x - TEXT_START) * PANGO_SCALE)));
  pango_layout_set_ellipsize (self->hint, PANGO_ELLIPSIZE_END);
  /* expanded: the same row, its views centred in it */
  gtk_widget_allocate (self->back, BUTTON, BUTTON, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x + BACK_START, button_y)));
  gtk_widget_allocate (self->clear, BUTTON, BUTTON, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (right - CLEAR_END - BUTTON, button_y)));
  gtk_widget_measure (self->field, GTK_ORIENTATION_VERTICAL, -1, NULL, &field_h, NULL, NULL);
  field_h = MAX (field_h, BUTTON);
  gtk_widget_allocate (self->field, MAX (0, (int) (field_end - x - FIELD_START)), field_h, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x + FIELD_START,
                                                                            bar.origin.y + (BAR_HEIGHT - field_h) / 2)));
}

static void
dialer_search_bar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                           int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? BAR_HEIGHT + 2 * MARGIN : 0;
}

/* a new font size: the hint in it */
static void
on_text_changed (DialerSearchBar *self)
{
  text_layout_set_style (self->hint, HINT_STYLE);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

static void
dialer_search_bar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  DialerSearchBar *self = DIALER_SEARCH_BAR (widget);
  graphene_rect_t bar = bar_rect (self), band = band_rect (self, &bar);
  GskRoundedRect shape;
  GdkRGBA background = text_rgb (BACKGROUND);

  /* in a window's header band, the open row has the band's tone: the pill's colour fades out as it opens */
  if (in_band (widget))
    background.alpha *= 1 - self->progress;
  /* fully round ends */
  gsk_rounded_rect_init_from_rect (&shape, &band, self->rounded ? CORNER : 0);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &background, &band);
  /* the bar's ripple, the theme's */
  if (vibeos_ripple_is_active (&self->ripple))
    {
      GdkRGBA ripple = vibeos_ripple_default_color ();

      vibeos_ripple_snapshot (&self->ripple, snapshot, &bar, &ripple);
    }
  gtk_snapshot_pop (snapshot);

  if (self->progress < 1)
    {
      GdkRGBA icon = text_rgb (BAR_ICON), hint = text_rgb (COLOR_TEXT_SECONDARY);
      double cy = bar.origin.y + bar.size.height / 2;

      gtk_snapshot_push_opacity (snapshot, 1 - self->progress);
      vibeos_snapshot_icon (snapshot, widget, "dialer-search-symbolic", bar.origin.x + START + (BUTTON - ICON) / 2.0,
                         cy - ICON / 2.0, ICON, &icon);
      text_draw (snapshot, self->hint, HINT_STYLE, bar.origin.x + TEXT_START,
                 cy - text_box_height (self->hint, HINT_STYLE) / 2, &hint);
      gtk_widget_snapshot_child (widget, self->mic, snapshot);
      gtk_widget_snapshot_child (widget, self->menu, snapshot);
      gtk_snapshot_pop (snapshot);
    }
  if (self->progress > 0)
    {
      gtk_snapshot_push_opacity (snapshot, self->progress);
      gtk_widget_snapshot_child (widget, self->back, snapshot);
      gtk_widget_snapshot_child (widget, self->field, snapshot);
      gtk_widget_snapshot_child (widget, self->clear, snapshot);
      gtk_snapshot_pop (snapshot);
    }
}

/* ---- expanding and collapsing --------------------------------------------------------------------------------- */

static void
set_rows (DialerSearchBar *self)
{
  /* a row that has faded out takes no touches (View.GONE / INVISIBLE at the end of the fade) */
  gtk_widget_set_child_visible (self->mic, self->progress < 1);
  gtk_widget_set_child_visible (self->menu, self->progress < 1);
  gtk_widget_set_child_visible (self->back, self->progress > 0);
  gtk_widget_set_child_visible (self->field, self->progress > 0);
  gtk_widget_set_child_visible (self->clear, self->progress > 0);
}

static void
on_anim (VibeosAnim *anim, double value, gpointer data)
{
  DialerSearchBar *self = data;

  self->progress = value;
  self->fraction = MARGIN_FRACTION * (1 - value);
  set_rows (self);
  if (!vibeos_anim_is_running (anim))
    {
      if (self->expanded)
        {
          /* the animation over: the square background, and the focus if asked for */
          self->rounded = FALSE;
          if (self->focus)
            gtk_widget_grab_focus (self->field);
        }
      else
        {
          self->rounded = TRUE;
          dialer_search_bar_set_query (self, "");
        }
    }
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
dialer_search_bar_expand (DialerSearchBar *self, gboolean focus)
{
  if (self->expanded)
    return;
  self->expanded = TRUE;
  self->focus = focus;
  /* the margins jump to 0.8 of theirs as it starts, and shrink with the cross-fade (accelerate-decelerate) */
  vibeos_anim_start (self->anim, 0, 1, EXPAND_MS, 0, SPONGY_ACCELERATE_DECELERATE);
}

void
dialer_search_bar_collapse (DialerSearchBar *self)
{
  if (!self->expanded)
    return;
  self->expanded = FALSE;
  dialer_search_bar_hide_keyboard (self);
  vibeos_anim_start (self->anim, 1, 0, EXPAND_MS, 0, SPONGY_ACCELERATE_DECELERATE);
}

gboolean
dialer_search_bar_get_expanded (DialerSearchBar *self)
{
  return self->expanded;
}

const char *
dialer_search_bar_get_query (DialerSearchBar *self)
{
  return gtk_editable_get_text (GTK_EDITABLE (self->field));
}

void
dialer_search_bar_set_query (DialerSearchBar *self, const char *query)
{
  if (g_strcmp0 (query, dialer_search_bar_get_query (self)) == 0)
    return;
  self->skip_change = TRUE;
  gtk_editable_set_text (GTK_EDITABLE (self->field), query);
  gtk_editable_set_position (GTK_EDITABLE (self->field), -1);
  self->skip_change = FALSE;
}

/* the keyboard goes with the focus */
void
dialer_search_bar_hide_keyboard (DialerSearchBar *self)
{
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));

  if (root && gtk_widget_has_focus (self->field))
    gtk_root_set_focus (root, NULL);
}

GtkWidget *
dialer_search_bar_get_menu_button (DialerSearchBar *self)
{
  return self->menu;
}

/* ---- input ---------------------------------------------------------------------------------------------------- */

static void
on_changed (GtkEditable *field, DialerSearchBar *self)
{
  gboolean empty = !*gtk_editable_get_text (field);

  if (gtk_widget_get_visible (self->clear) == empty)
    {
      gtk_widget_set_visible (self->clear, !empty);
      gtk_widget_queue_allocate (GTK_WIDGET (self));
    }
  if (!self->skip_change)
    g_signal_emit (self, signals[QUERY_CHANGED], 0);
}

static void
on_clear (DialerSearchBar *self)
{
  gtk_editable_set_text (GTK_EDITABLE (self->field), "");
}

static void
on_voice (DialerSearchBar *self)
{
  g_signal_emit (self, signals[VOICE_CLICKED], 0);
}

static void
on_menu (DialerSearchBar *self)
{
  g_signal_emit (self, signals[MENU_CLICKED], 0);
}

static void
on_back (DialerSearchBar *self)
{
  if (self->expanded)
    g_signal_emit (self, signals[BACK_CLICKED], 0);
}

/* the bar is one button while collapsed; its own buttons take their taps */
static void
on_pressed (GtkGestureClick *click, int n_press, double x, double y, DialerSearchBar *self)
{
  if (self->expanded || vibeos_pick_is_tappable (GTK_WIDGET (self), x, y))
    {
      gtk_gesture_set_state (GTK_GESTURE (click), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  vibeos_ripple_press (&self->ripple, x, y);
}

static void
on_released (GtkGestureClick *click, int n_press, double x, double y, DialerSearchBar *self)
{
  vibeos_ripple_release (&self->ripple);
  if (!self->expanded)
    g_signal_emit (self, signals[SEARCH_CLICKED], 0);
}

static void
on_stopped (GtkGestureClick *click, DialerSearchBar *self)
{
  vibeos_ripple_release (&self->ripple);
}

/* the row only: on a wide window a touch beside it is the header's, the window's handle (vibeos-window-mode.h) */
static gboolean
dialer_search_bar_contains (GtkWidget *widget, double x, double y)
{
  double row, start = row_start (widget, &row);

  return x >= start && x < start + row &&
         GTK_WIDGET_CLASS (dialer_search_bar_parent_class)->contains (widget, x, y);
}

/* ---- GObject -------------------------------------------------------------------------------------------------- */

static void
dialer_search_bar_dispose (GObject *object)
{
  DialerSearchBar *self = DIALER_SEARCH_BAR (object);
  GtkWidget *child;

  g_clear_pointer (&self->anim, vibeos_anim_free);
  vibeos_ripple_clear (&self->ripple);
  g_clear_object (&self->hint);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (dialer_search_bar_parent_class)->dispose (object);
}

static void
dialer_search_bar_class_init (DialerSearchBarClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = dialer_search_bar_dispose;
  widget_class->measure = dialer_search_bar_measure;
  widget_class->size_allocate = dialer_search_bar_size_allocate;
  widget_class->snapshot = dialer_search_bar_snapshot;
  widget_class->contains = dialer_search_bar_contains;
  gtk_widget_class_set_css_name (widget_class, "dialer-search-bar");
  signals[SEARCH_CLICKED] = g_signal_new ("search-clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                          NULL, NULL, G_TYPE_NONE, 0);
  signals[BACK_CLICKED] = g_signal_new ("back-clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                        NULL, NULL, G_TYPE_NONE, 0);
  signals[QUERY_CHANGED] = g_signal_new ("query-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                         NULL, NULL, G_TYPE_NONE, 0);
  signals[VOICE_CLICKED] = g_signal_new ("voice-clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                         NULL, NULL, G_TYPE_NONE, 0);
  signals[MENU_CLICKED] = g_signal_new ("menu-clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                        NULL, NULL, G_TYPE_NONE, 0);
}

static GtkWidget *
icon_button (DialerSearchBar *self, const char *icon, const char *css_class, const char *description)
{
  GtkWidget *button = vibeos_icon_button_new (icon);

  gtk_widget_add_css_class (button, css_class);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, description, -1);
  gtk_widget_set_parent (button, GTK_WIDGET (self));
  return button;
}

static void
dialer_search_bar_init (DialerSearchBar *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->fraction = 1;
  self->rounded = TRUE;
  self->hint = text_layout (GTK_WIDGET (self), HINT_STYLE, _("Search contacts"), 0);
  g_signal_connect_object (vibeos_text_get_default (), "changed", G_CALLBACK (on_text_changed), self,
                           G_CONNECT_SWAPPED);

  self->mic = icon_button (self, "dialer-mic-symbolic", "search-bar-icon", _("Start voice search"));
  self->menu = icon_button (self, "vibeos-more-symbolic", "search-bar-icon", _("More options"));
  /* named "Back", the button the shell's back gesture clicks; "stop searching" is its description */
  self->back = icon_button (self, "dialer-back-symbolic", "dialer-icon", _("Back"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("stop searching"), -1);
  /* the field is not darkened with the rest: its colours are in dialer.css */
  self->field = gtk_text_new ();
  gtk_widget_add_css_class (self->field, "dialer-search-field");
  gtk_text_set_placeholder_text (GTK_TEXT (self->field), _("Search contacts"));
  gtk_widget_set_parent (self->field, GTK_WIDGET (self));
  self->clear = icon_button (self, "dialer-close-symbolic", "dialer-icon", _("Clear search"));
  gtk_widget_set_visible (self->clear, FALSE);
  g_signal_connect_swapped (self->mic, "clicked", G_CALLBACK (on_voice), self);
  g_signal_connect_swapped (self->menu, "clicked", G_CALLBACK (on_menu), self);
  g_signal_connect_swapped (self->back, "clicked", G_CALLBACK (on_back), self);
  g_signal_connect_swapped (self->clear, "clicked", G_CALLBACK (on_clear), self);
  g_signal_connect (self->field, "changed", G_CALLBACK (on_changed), self);

  vibeos_ripple_init (&self->ripple, GTK_WIDGET (self));
  self->anim = vibeos_anim_new (GTK_WIDGET (self), on_anim, self);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect (click, "stopped", G_CALLBACK (on_stopped), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  set_rows (self);
}

GtkWidget *
dialer_search_bar_new (void)
{
  return g_object_new (DIALER_TYPE_SEARCH_BAR, NULL);
}
