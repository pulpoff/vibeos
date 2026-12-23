/* VibeosSearchBar and VibeosSearchView: see vibeos-search.h. */
#include "vibeos-search.h"
#include "vibeos-business-private.h"
#include "vibeos-space-private.h"
#include "vibeos-window-mode-private.h"

#include <glib/gi18n-lib.h>
#include "vibeos-anim.h"
#include "vibeos-pressable.h"
#include "vibeos-style.h"
#include "vibeos-top-bar.h"

#include <math.h>

#define BAR_H        VIBEOS_SEARCH_BAR_HEIGHT
#define BAR_SIDE     16
#define BAR_ICON_X   16
#define BAR_TEXT_X   56      /* the hint 16 dp after the magnifier: with the side's 16, 72 dp in, as a title after ← */
#define ICON         24
#define SPACE_BUTTON 36      /* Space's bezel round the glass */
#define END_PAD      4       /* the end widget's inset: a 48 dp button's glyph 28 dp from the pill's end, as the
                                * magnifier's centre from its start */
#define VIEW_BAR_H   VIBEOS_SEARCH_BAR_HEIGHT   /* the view's row with the back button and the entry: the bar's height */
#define VIEW_BACK_X  4
#define VIEW_END_X   (VIBEOS_TOP_BAR_END_CENTRE - BUTTON / 2)   /* the last button's glyph 22 dp from the end, as a bar's */
#define BUTTON       48
#define VIEW_TEXT_X  VIBEOS_TOP_BAR_TITLE_BACK_X   /* the query where a title starts after the back arrow */
#define FADE_IN_MS   250
#define FADE_OUT_MS  150

/* ---- the bar --------------------------------------------------------------------------------------------------- */

struct _VibeosSearchBar {
  GtkWidget  parent;
  GtkWidget *target;           /* the pill's tap target, with the ripple */
  GtkWidget *hint, *end;
  GdkRGBA    fill;
  gboolean   has_fill, outlined;
  int        height, side, icon_x, text_x;
  int        end_inset;        /* room left at the end for the window's × (vibeos-window-mode.c) */
  gboolean   collapsed;        /* its magnifier only, as allocated last (vibeos_search_field_collapsed) */
};

G_DEFINE_FINAL_TYPE (VibeosSearchBar, vibeos_search_bar, GTK_TYPE_WIDGET)

enum { BAR_ACTIVATED, N_BAR_SIGNALS };
static guint bar_signals[N_BAR_SIGNALS];

/* x from the start: the left, or in a right-to-left language the right of the parent (parent wide) */
static void
put (GtkWidget *child, int parent, double x, double y, int width, int height)
{
  if (gtk_widget_get_direction (child) == GTK_TEXT_DIR_RTL)
    x = parent - x - width;
  gtk_widget_allocate (child, width, height, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
}

static void
natural (GtkWidget *widget, int for_width, int *width, int *height)
{
  int unused;

  gtk_widget_measure (widget, GTK_ORIENTATION_HORIZONTAL, -1, &unused, width, NULL, NULL);
  gtk_widget_measure (widget, GTK_ORIENTATION_VERTICAL, for_width >= 0 ? for_width : *width, &unused, height,
                      NULL, NULL);
}

/* ---- the width ------------------------------------------------------------------------------------------------- */

static gboolean
floating (GtkWidget *widget)
{
  GtkRoot *root = gtk_widget_get_root (widget);

  return GTK_IS_WINDOW (root) && vibeos_window_is_floating (GTK_WINDOW (root));
}

double
vibeos_search_field_width (GtkWidget *widget, double available)
{
  GtkRoot *root = gtk_widget_get_root (widget);
  double row = available;

  if (floating (widget))
    {
      /* a window of its own: a phone's field at most, and in the header what the window's handle leaves it */
      int room = vibeos_window_mode_field_room (widget);

      row = MIN (available, VIBEOS_SEARCH_FIELD_MAX);
      if (vibeos_search_field_collapsed (widget))
        row = MIN (available, BUTTON);
      else if (room > 0)
        row = MIN (row, MAX (room, MIN (available, VIBEOS_SEARCH_FIELD_LEAST)));
    }
  else if (root && gtk_widget_get_width (GTK_WIDGET (root)) > VIBEOS_SEARCH_WIDE_WINDOW)
    row = MIN (available, VIBEOS_SEARCH_FIELD_MAX);
  vibeos_window_mode_field_seen (widget, row);
  return row;
}

double
vibeos_search_field_fit (GtkWidget *widget, double wanted)
{
  int room = floating (widget) ? vibeos_window_mode_field_room (widget) : 0;

  if (room > 0)
    wanted = MIN (wanted, MAX (room, VIBEOS_SEARCH_FIELD_LEAST));
  vibeos_window_mode_field_seen (widget, wanted);
  return wanted;
}

gboolean
vibeos_search_field_collapsed (GtkWidget *widget)
{
  int room = vibeos_window_mode_field_room (widget);

  return room > 0 && room < VIBEOS_SEARCH_FIELD_LEAST && gtk_widget_has_css_class (widget, "vibeos-search-collapsible") &&
         floating (widget);
}

double
vibeos_search_field_x (GtkWidget *widget, double width, double field)
{
  GtkWidget *overlay;
  graphene_point_t at;
  double x = (width - field) / 2;

  if (floating (widget) && (overlay = GTK_WIDGET (vibeos_window_get_overlay (widget))) &&
      gtk_widget_compute_point (widget, overlay, &GRAPHENE_POINT_INIT (0, 0), &at))
    {
      /* the window's middle, in `widget`'s own coordinates (from its start: its right in a right-to-left language) */
      double middle = gtk_widget_get_width (overlay) / 2.0 - at.x;

      if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
        middle = width - middle;
      x = CLAMP (middle - field / 2, 0, MAX (width - field, 0));
    }
  return x;
}

/* the pill: `side` in from both ends of the field's row (the bar's width, or on a wide window a phone's in the middle
 * of it), and at the end clear of the window's × (8 dp from it) when it has one there. In a window of its own with the
 * bar at its end and the pill narrower than the bar, the pill's end widget (its ⋮) is at the bar's end instead, one
 * target from the window's × as every header's ⋮ (vibeos-window-mode.c), and the pill short of it; collapsed, the pill
 * is a 48 dp circle round its magnifier, before the end widget or at the end. From the start (put mirrors it). */
static graphene_rect_t
pill_rect (VibeosSearchBar *self, double *end_x)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self));
  double row = vibeos_search_field_width (GTK_WIDGET (self), width);
  /* (Space on a phone: its plates' narrower side) */
  int side = _vibeos_space_side (self->side, row);
  int end = self->end_inset && row >= width ? MAX (side, self->end_inset + 8) : side;
  gboolean out = self->end_inset && row < width;
  double x, limit = width - self->end_inset - VIBEOS_TOP_BAR_END_CENTRE + BUTTON / 2.0;
  int w = 0, h;

  gboolean collapsed = vibeos_search_field_collapsed (GTK_WIDGET (self));

  if (self->end && out)
    {
      natural (self->end, -1, &w, &h);
      /* its glyph a bar's last one's from the end: 22 dp, before the ×'s room */
      limit = width - self->end_inset - VIBEOS_TOP_BAR_END_CENTRE - w / 2.0;
    }
  else if (collapsed)
    {
      /* (a bar not at the window's end: the circle and its end widget at the bar's end) */
      if (self->end)
        natural (self->end, -1, &w, &h);
      limit = width - side - w;
      out = self->end != NULL;
    }
  if (end_x)
    *end_x = out ? limit : -1;
  if (collapsed)
    return GRAPHENE_RECT_INIT (MAX (limit - BUTTON, 0), MAX ((self->height - BUTTON) / 2.0, 0), BUTTON,
                               MIN (BUTTON, self->height));
  if (!out)
    return GRAPHENE_RECT_INIT ((width - row) / 2 + side, 0, MAX (row - side - end, 0), self->height);
  x = vibeos_search_field_x (GTK_WIDGET (self), width, row) + side;
  return GRAPHENE_RECT_INIT (x, 0, CLAMP (row - 2 * side, 0, MAX (limit - END_PAD - x, 0)), self->height);
}

static void
vibeos_search_bar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                           int *min_baseline, int *nat_baseline)
{
  VibeosSearchBar *self = VIBEOS_SEARCH_BAR (widget);

  if (orientation == GTK_ORIENTATION_VERTICAL)
    *min = *nat = self->height;
  else
    *min = *nat = 2 * self->side + self->text_x + BUTTON;
}

static void
vibeos_search_bar_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VibeosSearchBar *self = VIBEOS_SEARCH_BAR (widget);
  double out;
  graphene_rect_t pill = pill_rect (self, &out);
  double end = pill.origin.x + pill.size.width;
  gboolean collapsed = vibeos_search_field_collapsed (widget);
  int w, h;

  put (self->target, width, pill.origin.x, pill.origin.y, (int) pill.size.width, (int) pill.size.height);
  if (collapsed != self->collapsed)
    {
      self->collapsed = collapsed;
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->target),
                                   collapsed ? VIBEOS_RIPPLE_CIRCLE : VIBEOS_RIPPLE_BOUNDED,
                                   collapsed ? BUTTON / 2.0 : self->height / 2.0);
    }
  if (self->end)
    {
      natural (self->end, -1, &w, &h);
      end = out >= 0 ? out : end - END_PAD - w;
      put (self->end, width, end, (self->height - h) / 2.0, w, h);
    }
  gtk_widget_set_child_visible (self->hint, !collapsed);
  w = MAX ((int) (end - pill.origin.x - self->text_x - 8), 0);
  gtk_widget_measure (self->hint, GTK_ORIENTATION_VERTICAL, w, &h, &h, NULL, NULL);
  put (self->hint, width, pill.origin.x + self->text_x, (self->height - h) / 2.0, w, h);
}

static void
vibeos_search_bar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VibeosSearchBar *self = VIBEOS_SEARCH_BAR (widget);
  graphene_rect_t pill = pill_rect (self, NULL);
  gboolean collapsed = vibeos_search_field_collapsed (widget);
  GskRoundedRect round;
  GdkRGBA fill = self->has_fill ? self->fill : vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGH);
  GdkRGBA icon = vibeos_color (collapsed ? VIBEOS_ON_SURFACE : VIBEOS_ON_SURFACE_VARIANT);
  double icon_x;
  gboolean space = _vibeos_space (), drawn = _vibeos_business () || space;

  if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
    pill.origin.x = gtk_widget_get_width (widget) - pill.origin.x - pill.size.width;
  gsk_rounded_rect_init_from_rect (&round, &pill, pill.size.height / 2.0);
  /* Business: a pill of leather in a rose-gold rim (collapsed, an icon button's: none), its glass bronze */
  if (_vibeos_business ())
    {
      if (!collapsed)
        _vibeos_business_card (snapshot, widget, &round, VIBEOS_BUSINESS_TOP | VIBEOS_BUSINESS_BOTTOM,
                               pill.origin.x, pill.origin.y);
      icon = _vibeos_business_rgba (VIBEOS_BUSINESS_BRONZE, 1);
    }
  /* Space: a plate in its frame, cut at the corners (collapsed, none), the glass pale on a round bezel, the mock-ups'
   * round search button */
  if (space)
    {
      if (!collapsed)
        _vibeos_space_card (snapshot, widget, &pill, VIBEOS_SPACE_TOP | VIBEOS_SPACE_BOTTOM, pill.origin.x,
                            pill.origin.y);
      icon = _vibeos_space_rgba (VIBEOS_SPACE_GLYPH, 1);
    }
  gtk_snapshot_push_rounded_clip (snapshot, &round);
  /* collapsed, an icon button's: no fill, no outline */
  if (!collapsed && !drawn && (self->has_fill || !self->outlined))
    gtk_snapshot_append_color (snapshot, &fill, &pill);
  gtk_widget_snapshot_child (widget, self->target, snapshot);
  gtk_snapshot_pop (snapshot);
  if (self->outlined && !collapsed && !drawn)
    {
      GdkRGBA line = vibeos_color (VIBEOS_OUTLINE_VARIANT);

      gtk_snapshot_append_border (snapshot, &round, (float[4]) { 1, 1, 1, 1 },
                                  (GdkRGBA[4]) { line, line, line, line });
    }
  icon_x = collapsed ? pill.origin.x + (BUTTON - ICON) / 2.0 : pill.origin.x + self->icon_x;
  if (!collapsed && gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
    icon_x = pill.origin.x + pill.size.width - self->icon_x - ICON;
  if (space)
    {
      double d = SPACE_BUTTON;

      _vibeos_space_bezel (snapshot, widget,
                           &GRAPHENE_RECT_INIT (icon_x + ICON / 2.0 - d / 2, self->height / 2.0 - d / 2, d, d),
                           "system-search-symbolic", ICON);
    }
  else
    vibeos_snapshot_icon (snapshot, widget, "system-search-symbolic", icon_x, (self->height - ICON) / 2.0, ICON,
                          &icon);
  gtk_widget_snapshot_child (widget, self->hint, snapshot);
  if (self->end)
    gtk_widget_snapshot_child (widget, self->end, snapshot);
}

static void
on_bar_clicked (VibeosPressable *target, VibeosSearchBar *self)
{
  g_signal_emit (self, bar_signals[BAR_ACTIVATED], 0);
}

void
vibeos_search_bar_set_hint (VibeosSearchBar *self, const char *hint)
{
  gtk_label_set_text (GTK_LABEL (self->hint), hint ? hint : "");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
}

void
vibeos_search_bar_set_geometry (VibeosSearchBar *self, int height, int side, int icon_x, int text_x)
{
  self->height = height;
  self->side = side;
  self->icon_x = icon_x;
  self->text_x = text_x;
  self->collapsed = FALSE;
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->target), VIBEOS_RIPPLE_BOUNDED, height / 2.0);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vibeos_search_bar_set_fill (VibeosSearchBar *self, const GdkRGBA *fill)
{
  self->has_fill = fill != NULL;
  if (fill)
    self->fill = *fill;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vibeos_search_bar_set_outlined (VibeosSearchBar *self, gboolean outlined)
{
  self->outlined = outlined;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vibeos_search_bar_set_end (VibeosSearchBar *self, GtkWidget *end)
{
  g_clear_pointer (&self->end, gtk_widget_unparent);
  self->end = end;
  if (end)
    gtk_widget_set_parent (end, GTK_WIDGET (self));
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
vibeos_search_bar_dispose (GObject *object)
{
  VibeosSearchBar *self = VIBEOS_SEARCH_BAR (object);

  g_clear_pointer (&self->end, gtk_widget_unparent);
  g_clear_pointer (&self->hint, gtk_widget_unparent);
  g_clear_pointer (&self->target, gtk_widget_unparent);
  G_OBJECT_CLASS (vibeos_search_bar_parent_class)->dispose (object);
}

static void
vibeos_search_bar_class_init (VibeosSearchBarClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vibeos_search_bar_dispose;
  widget_class->measure = vibeos_search_bar_measure;
  widget_class->size_allocate = vibeos_search_bar_size_allocate;
  widget_class->snapshot = vibeos_search_bar_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vibeos-search-bar");

  bar_signals[BAR_ACTIVATED] = g_signal_new ("activated", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                             NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
vibeos_search_bar_init (VibeosSearchBar *self)
{
  self->target = vibeos_pressable_new (NULL);
  gtk_widget_add_css_class (GTK_WIDGET (self), "vibeos-search-collapsible");
  gtk_widget_add_css_class (self->target, "vibeos-search-pill");
  gtk_widget_set_parent (self->target, GTK_WIDGET (self));
  g_signal_connect (self->target, "clicked", G_CALLBACK (on_bar_clicked), self);

  self->hint = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (self->hint), 0);
  gtk_label_set_ellipsize (GTK_LABEL (self->hint), PANGO_ELLIPSIZE_END);
  gtk_widget_set_can_target (self->hint, FALSE);
  gtk_widget_add_css_class (self->hint, "vibeos-search-hint");
  gtk_widget_set_parent (self->hint, GTK_WIDGET (self));

  vibeos_search_bar_set_geometry (self, BAR_H, BAR_SIDE, BAR_ICON_X, BAR_TEXT_X);
}

GtkWidget *
vibeos_search_bar_new (const char *hint)
{
  VibeosSearchBar *self = g_object_new (VIBEOS_TYPE_SEARCH_BAR, NULL);

  vibeos_search_bar_set_hint (self, hint);
  return GTK_WIDGET (self);
}

/* ---- the view -------------------------------------------------------------------------------------------------- */

struct _VibeosSearchView {
  GtkWidget   parent;
  GtkWidget  *back, *entry, *clear, *end, *content;
  VibeosAnim *fade;
  double      opacity;
  gboolean    closing;
  int         end_inset;       /* room left at the end for the window's × (vibeos-window-mode.c) */
  gboolean    in_band;         /* at the top of a window of its own: its row the band's (vibeos-window-mode.c) */
};

G_DEFINE_FINAL_TYPE (VibeosSearchView, vibeos_search_view, GTK_TYPE_WIDGET)

enum { VIEW_CHANGED, VIEW_CLOSED, VIEW_ACTIVATED, N_VIEW_SIGNALS };
static guint view_signals[N_VIEW_SIGNALS];

/* the view's row: the bar's height; at the top of a window of its own, the window's header band's, its back arrow, its
 * query and its buttons in the band's middle with the window's other header parts, the band's tone and line its own
 * (no bar of its own colour, no line of its own) */
static int
view_bar_h (VibeosSearchView *self)
{
  return self->in_band ? VIBEOS_TOP_BAR_HEIGHT : VIEW_BAR_H;
}

static void
vibeos_search_view_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                            int *min_baseline, int *nat_baseline)
{
  VibeosSearchView *self = VIBEOS_SEARCH_VIEW (widget);

  *min = *nat = orientation == GTK_ORIENTATION_VERTICAL ? view_bar_h (self) : VIEW_TEXT_X + 2 * BUTTON;
}

static void
vibeos_search_view_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VibeosSearchView *self = VIBEOS_SEARCH_VIEW (widget);
  /* the row as a phone's: the whole width, or on a wide window a phone's in the middle (vibeos-search.h) */
  double row = vibeos_search_field_width (widget, width), start = vibeos_search_field_x (widget, width, row);
  int w, h, entry_w, last, end = width - self->end_inset, bar = view_bar_h (self);

  put (self->back, width, start + VIEW_BACK_X, (bar - BUTTON) / 2.0, BUTTON, BUTTON);
  /* the last button's glyph 22 dp from the row's end, as a bar's; as a window, clear of its × (vibeos-window-mode.c) */
  last = self->end_inset && row >= width ? end - VIEW_BACK_X - BUTTON : start + row - VIEW_END_X - BUTTON;
  put (self->clear, width, last, (bar - BUTTON) / 2.0, BUTTON, BUTTON);
  if (self->end)
    put (self->end, width, last, (bar - BUTTON) / 2.0, BUTTON, BUTTON);
  entry_w = MAX (last - start - VIEW_TEXT_X, 1);
  natural (self->entry, entry_w, &w, &h);
  put (self->entry, width, start + VIEW_TEXT_X, (bar - h) / 2.0, entry_w, h);
  if (self->content)
    {
      int top = self->in_band ? bar : bar + 1;
      put (self->content, width, 0, top, width, MAX (height - top, 0));
    }
}

static void
vibeos_search_view_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VibeosSearchView *self = VIBEOS_SEARCH_VIEW (widget);
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  GdkRGBA bar = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGH), page = vibeos_color (VIBEOS_SURFACE_CONTAINER);
  GdkRGBA line = vibeos_color (VIBEOS_OUTLINE);

  gtk_snapshot_push_opacity (snapshot, self->opacity);
  gtk_snapshot_append_color (snapshot, &page, &GRAPHENE_RECT_INIT (0, 0, width, height));
  if (!self->in_band)
    {
      gtk_snapshot_append_color (snapshot, &bar, &GRAPHENE_RECT_INIT (0, 0, width, VIEW_BAR_H));
      gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (0, VIEW_BAR_H, width, 1));
    }
  GTK_WIDGET_CLASS (vibeos_search_view_parent_class)->snapshot (widget, snapshot);
  gtk_snapshot_pop (snapshot);
}

/* out of the overlay once faded out: from an idle, since leaving it can drop the last reference, and with it the
 * animation running this */
static gboolean
leave_overlay (gpointer data)
{
  VibeosSearchView *self = data;
  GtkWidget *parent = gtk_widget_get_parent (GTK_WIDGET (self));

  if (self->closing && GTK_IS_OVERLAY (parent))
    {
      self->closing = FALSE;
      gtk_overlay_remove_overlay (GTK_OVERLAY (parent), GTK_WIDGET (self));
    }
  return G_SOURCE_REMOVE;
}

static void
on_fade (VibeosAnim *anim, double value, gpointer data)
{
  VibeosSearchView *self = data;

  self->opacity = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (!vibeos_anim_is_running (anim) && self->closing)
    g_idle_add_full (G_PRIORITY_DEFAULT, leave_overlay, g_object_ref (self), g_object_unref);
}

static void
on_text_changed (GtkEditable *entry, VibeosSearchView *self)
{
  const char *text = gtk_editable_get_text (entry);

  gtk_widget_set_visible (self->clear, text && *text);
  if (self->end)
    gtk_widget_set_visible (self->end, !text || !*text);
  g_signal_emit (self, view_signals[VIEW_CHANGED], 0, text);
}

/* Enter: the search as typed, for a view whose results come only when asked for */
static void
on_text_activate (GtkText *entry, VibeosSearchView *self)
{
  g_signal_emit (self, view_signals[VIEW_ACTIVATED], 0, gtk_editable_get_text (GTK_EDITABLE (entry)));
}

static void
on_clear (VibeosPressable *button, VibeosSearchView *self)
{
  gtk_editable_set_text (GTK_EDITABLE (self->entry), "");
  gtk_widget_grab_focus (self->entry);
}

static void
on_back (VibeosPressable *button, VibeosSearchView *self)
{
  vibeos_search_view_close (self);
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, VibeosSearchView *self)
{
  if (keyval != GDK_KEY_Escape)
    return FALSE;
  vibeos_search_view_close (self);
  return TRUE;
}

void
vibeos_search_view_set_content (VibeosSearchView *self, GtkWidget *content)
{
  g_clear_pointer (&self->content, gtk_widget_unparent);
  self->content = content;
  if (content)
    gtk_widget_set_parent (content, GTK_WIDGET (self));
}

void
vibeos_search_view_set_end (VibeosSearchView *self, GtkWidget *end)
{
  const char *text = gtk_editable_get_text (GTK_EDITABLE (self->entry));

  g_clear_pointer (&self->end, gtk_widget_unparent);
  self->end = end;
  if (!end)
    return;
  gtk_widget_set_parent (end, GTK_WIDGET (self));
  gtk_widget_set_visible (end, !text || !*text);
}

const char *
vibeos_search_view_get_text (VibeosSearchView *self)
{
  return gtk_editable_get_text (GTK_EDITABLE (self->entry));
}

void
vibeos_search_view_set_text (VibeosSearchView *self, const char *text)
{
  gtk_editable_set_text (GTK_EDITABLE (self->entry), text ? text : "");
}

void
vibeos_search_view_open (VibeosSearchView *self, GtkWidget *widget)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (widget);

  g_return_if_fail (overlay != NULL);
  vibeos_search_view_open_in (self, overlay);
}

void
vibeos_search_view_open_in (VibeosSearchView *self, GtkOverlay *overlay)
{
  GtkWidget *parent = gtk_widget_get_parent (GTK_WIDGET (self));

  g_return_if_fail (GTK_IS_OVERLAY (overlay));
  /* held while it moves: still fading out of another overlay, it leaves that one first */
  g_object_ref (self);
  if (parent && parent != GTK_WIDGET (overlay))
    gtk_overlay_remove_overlay (GTK_OVERLAY (parent), GTK_WIDGET (self));

  self->closing = FALSE;
  if (gtk_widget_get_parent (GTK_WIDGET (self)) != GTK_WIDGET (overlay))
    {
      gtk_widget_set_halign (GTK_WIDGET (self), GTK_ALIGN_FILL);
      gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_FILL);
      gtk_overlay_add_overlay (overlay, GTK_WIDGET (self));
      /* in the window's root overlay, under a window's header band and its × (vibeos-window-mode.c) */
      vibeos_window_mode_put_under_band (GTK_WIDGET (self));
    }
  vibeos_anim_start (self->fade, self->opacity, 1, FADE_IN_MS, 0, SPONGY_LINEAR_OUT_SLOW_IN);
  gtk_widget_grab_focus (self->entry);
  g_object_unref (self);
}

void
vibeos_search_view_close (VibeosSearchView *self)
{
  if (self->closing || !gtk_widget_get_parent (GTK_WIDGET (self)))
    return;
  self->closing = TRUE;
  g_signal_emit (self, view_signals[VIEW_CLOSED], 0);
  vibeos_anim_start (self->fade, self->opacity, 0, FADE_OUT_MS, 0, SPONGY_FAST_OUT_LINEAR_IN);
}

static void
vibeos_search_view_dispose (GObject *object)
{
  VibeosSearchView *self = VIBEOS_SEARCH_VIEW (object);

  g_clear_pointer (&self->fade, vibeos_anim_free);
  g_clear_pointer (&self->content, gtk_widget_unparent);
  g_clear_pointer (&self->back, gtk_widget_unparent);
  g_clear_pointer (&self->entry, gtk_widget_unparent);
  g_clear_pointer (&self->clear, gtk_widget_unparent);
  g_clear_pointer (&self->end, gtk_widget_unparent);
  G_OBJECT_CLASS (vibeos_search_view_parent_class)->dispose (object);
}

static void
vibeos_search_view_class_init (VibeosSearchViewClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vibeos_search_view_dispose;
  widget_class->measure = vibeos_search_view_measure;
  widget_class->size_allocate = vibeos_search_view_size_allocate;
  widget_class->snapshot = vibeos_search_view_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vibeos-search-view");

  view_signals[VIEW_CHANGED] = g_signal_new ("search-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                             NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
  view_signals[VIEW_CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                            NULL, NULL, NULL, G_TYPE_NONE, 0);
  view_signals[VIEW_ACTIVATED] = g_signal_new ("search-activated", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                               NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
vibeos_search_view_init (VibeosSearchView *self)
{
  GtkWidget *widget = GTK_WIDGET (self);
  GtkEventController *keys = gtk_event_controller_key_new ();

  self->back = vibeos_icon_button_new ("vibeos-back-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  g_signal_connect (self->back, "clicked", G_CALLBACK (on_back), self);
  gtk_widget_set_parent (self->back, widget);

  self->entry = gtk_text_new ();
  gtk_widget_add_css_class (self->entry, "vibeos-search-entry");
  g_signal_connect (self->entry, "changed", G_CALLBACK (on_text_changed), self);
  g_signal_connect (self->entry, "activate", G_CALLBACK (on_text_activate), self);
  gtk_widget_set_parent (self->entry, widget);

  self->clear = vibeos_icon_button_new ("edit-clear-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->clear), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Clear"), -1);
  g_signal_connect (self->clear, "clicked", G_CALLBACK (on_clear), self);
  gtk_widget_set_parent (self->clear, widget);
  gtk_widget_set_visible (self->clear, FALSE);

  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (widget, keys);
  self->fade = vibeos_anim_new (widget, on_fade, self);
}

GtkWidget *
vibeos_search_view_new (const char *hint)
{
  VibeosSearchView *self = g_object_new (VIBEOS_TYPE_SEARCH_VIEW, NULL);

  gtk_text_set_placeholder_text (GTK_TEXT (self->entry), hint);
  return GTK_WIDGET (self);
}

void
vibeos_search_bar_set_end_inset (VibeosSearchBar *self, int inset)
{
  if (self->end_inset == inset)
    return;
  self->end_inset = inset;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vibeos_search_view_set_in_band (VibeosSearchView *self, gboolean in_band)
{
  if (self->in_band == !!in_band)
    return;
  self->in_band = !!in_band;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vibeos_search_view_set_end_inset (VibeosSearchView *self, int inset)
{
  if (self->end_inset == inset)
    return;
  self->end_inset = inset;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}
