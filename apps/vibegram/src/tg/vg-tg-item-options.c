/* vg-tg-item-options: Telegram's popup menu (vg-tg-item-options.h). Numbers from ItemOptions.java,
 * ActionBarPopupWindow.java (startAnimation 906-975, dismiss 1120-1131) and ActionBarMenuSubItem.java, in dp. */
#include "vg-tg-item-options.h"
#include "vg-tg-dump.h"
#include "vg-tg-icon.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"
#include "vg-draw.h"

#include <math.h>
#include <vibeos.h>

#define ROW_H      48.0
#define ROW_PAD    18.0       /* ActionBarMenuSubItem's padding, each side */
#define TEXT_SKIP  43.0       /* the text's padding after the icon */
#define ICON       24.0
#define GAP_H      8.0
#define RADIUS     12.0       /* popup_fixed_alert4.9.png: a 36 px corner at xxhdpi */
#define PAD        8.0        /* the 9-patch's padding, where its shadow is */
#define EDGE       16.0       /* ItemOptions: room kept below it, else it goes above the anchor */
#define OPEN_MS    150
#define ROW_MS     16
#define CLOSE_MS   150
#define DIM_MS     150

/* ---- a row's content: the icon and the text, drawn ---- */

#define VG_TYPE_TG_ITEM_ROW (vg_tg_item_row_get_type ())
G_DECLARE_FINAL_TYPE (VgTgItemRow, vg_tg_item_row, VG, TG_ITEM_ROW, GtkWidget)

struct _VgTgItemRow {
  GtkWidget    parent;
  char        *icon;
  PangoLayout *text;
  VgTgKey      text_key, icon_key;
};

G_DEFINE_FINAL_TYPE (VgTgItemRow, vg_tg_item_row, GTK_TYPE_WIDGET)

static double
text_x (VgTgItemRow *self)
{
  return ROW_PAD + (self->icon ? TEXT_SKIP : 0);
}

static void
row_refont (VgTgItemRow *self)
{
  vg_draw_layout_font (self->text, 16, 400);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
vg_tg_item_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  VgTgItemRow *self = VG_TG_ITEM_ROW (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      PangoRectangle logical;

      pango_layout_set_width (self->text, -1);
      pango_layout_get_extents (self->text, NULL, &logical);
      *natural = (int) ceil (text_x (self) + (double) logical.width / PANGO_SCALE + ROW_PAD);
      *minimum = (int) (text_x (self) + ROW_PAD + 16);
    }
  else
    *minimum = *natural = (int) ROW_H;
}

static void
vg_tg_item_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgItemRow *self = VG_TG_ITEM_ROW (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget), x = text_x (self);
  GdkRGBA text = vg_tg_color (self->text_key), icon = vg_tg_color (self->icon_key);
  PangoRectangle logical;

  if (self->icon)
    vg_tg_icon_snapshot (snapshot, widget, self->icon, ROW_PAD, (h - ICON) / 2, ICON, &icon);
  pango_layout_set_width (self->text, MAX (1, (int) (w - x - ROW_PAD)) * PANGO_SCALE);
  pango_layout_get_extents (self->text, NULL, &logical);
  vg_draw_text (snapshot, self->text, x, (h - (double) logical.height / PANGO_SCALE) / 2, &text);
}

static void
vg_tg_item_row_dispose (GObject *object)
{
  VgTgItemRow *self = VG_TG_ITEM_ROW (object);

  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_object (&self->text);
  g_clear_pointer (&self->icon, g_free);
  G_OBJECT_CLASS (vg_tg_item_row_parent_class)->dispose (object);
}

static void
vg_tg_item_row_class_init (VgTgItemRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_item_row_dispose;
  widget_class->measure = vg_tg_item_row_measure;
  widget_class->snapshot = vg_tg_item_row_snapshot;
  gtk_widget_class_set_css_name (widget_class, "tg-item-row");
}

static void
vg_tg_item_row_init (VgTgItemRow *self)
{
}

static GtkWidget *
item_row_new (const char *icon, const char *label, VgTgKey text_key, VgTgKey icon_key)
{
  VgTgItemRow *self = g_object_new (VG_TYPE_TG_ITEM_ROW, NULL);

  self->icon = g_strdup (icon);
  self->text_key = text_key;
  self->icon_key = icon_key;
  self->text = vg_draw_layout (GTK_WIDGET (self), 16, 400);
  pango_layout_set_text (self->text, label, -1);
  pango_layout_set_ellipsize (self->text, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->text, TRUE);
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (row_refont), self);
  return GTK_WIDGET (self);
}

/* ---- a gap: GapView, actionBarDefaultSubmenuSeparator with greydivider's shading (tinted windowBackgroundGrayShadow)
 * at its top and foot ---- */

#define VG_TYPE_TG_ITEM_GAP (vg_tg_item_gap_get_type ())
G_DECLARE_FINAL_TYPE (VgTgItemGap, vg_tg_item_gap, VG, TG_ITEM_GAP, GtkWidget)

struct _VgTgItemGap {
  GtkWidget parent;
};

G_DEFINE_FINAL_TYPE (VgTgItemGap, vg_tg_item_gap, GTK_TYPE_WIDGET)

static void
vg_tg_item_gap_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_HORIZONTAL ? 0 : (int) GAP_H;
}

static void
vg_tg_item_gap_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA fill = vg_tg_color (VG_TG_ACTION_BAR_DEFAULT_SUBMENU_SEPARATOR);
  GdkRGBA shade = vg_tg_color (VG_TG_WINDOW_BACKGROUND_GRAY_SHADOW), clear = shade;
  GdkRGBA top = shade, foot = shade;

  gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, w, h));
  /* greydivider.9.png: 14/255 fading out over 5 px at its top, 6/255 in over 3 px at its foot */
  clear.alpha = 0;
  top.alpha *= 14 / 255.0f;
  foot.alpha *= 6 / 255.0f;
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, 5 / 3.0),
                                       &GRAPHENE_POINT_INIT (0, 0), &GRAPHENE_POINT_INIT (0, 5 / 3.0),
                                       (GskColorStop[]) { { 0, top }, { 1, clear } }, 2);
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (0, h - 1, w, 1),
                                       &GRAPHENE_POINT_INIT (0, h - 1), &GRAPHENE_POINT_INIT (0, h),
                                       (GskColorStop[]) { { 0, clear }, { 1, foot } }, 2);
}

static void
vg_tg_item_gap_class_init (VgTgItemGapClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->measure = vg_tg_item_gap_measure;
  widget_class->snapshot = vg_tg_item_gap_snapshot;
  gtk_widget_class_set_css_name (widget_class, "tg-item-gap");
}

static void
vg_tg_item_gap_init (VgTgItemGap *self)
{
}

/* ---- the popup ---- */

typedef struct {
  VgTgItemAction action;
  gpointer       data;
} Action;

struct _VgTgItemOptions {
  GtkWidget       parent;
  GPtrArray      *items;      /* the rows and the gaps, in order (its children) */
  GArray         *actions;    /* Action, by the row's "tg-item" index */
  guint           n_rows;
  VgTgKey         text_key, icon_key;
  int             dim_alpha;
  double          ty;
  gboolean        left;       /* gravity LEFT: its left edge on the anchor's */
  GtkWidget      *anchor;
  graphene_rect_t anchor_bounds;
  graphene_rect_t card;       /* where it is, laid out */
  gboolean        above;      /* shown above its anchor: the rows cascade from the foot (shownFromBottom) */
  VgTgAnim       *open, *close, *dim;
  gboolean        closing;
  /* the scrim: the anchor drawn again over the dim, on its background (set_scrim) */
  gboolean        scrim;
  VgTgKey         scrim_key;
  double          scrim_top_r, scrim_bottom_r, scrim_clip_top;
  GdkPaintable   *scrim_paint;
  graphene_rect_t scrim_clip; /* where it is seen: its list's viewport, less the clip at its top */
};

G_DEFINE_FINAL_TYPE (VgTgItemOptions, vg_tg_item_options, GTK_TYPE_WIDGET)

static void
vg_tg_item_options_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                            int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;    /* it covers the window it is in, to see the taps outside the card */
}

static void
vg_tg_item_options_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgItemOptions *self = VG_TG_ITEM_OPTIONS (widget);
  graphene_rect_t at;
  double w = 0, h = 0, x, y, top;

  if (self->anchor && gtk_widget_get_mapped (self->anchor) && gtk_widget_get_width (self->anchor) > 0
      && gtk_widget_compute_bounds (self->anchor, widget, &at))
    self->anchor_bounds = at;
  if (self->scrim)
    {
      GtkWidget *view = self->anchor ? gtk_widget_get_ancestor (self->anchor, GTK_TYPE_SCROLLED_WINDOW) : NULL;

      graphene_rect_init (&self->scrim_clip, 0, 0, width, height);
      if (view && gtk_widget_compute_bounds (view, widget, &at))
        self->scrim_clip = at;
      self->scrim_clip.origin.y += self->scrim_clip_top;
      self->scrim_clip.size.height = MAX (0, self->scrim_clip.size.height - self->scrim_clip_top);
    }
  for (guint i = 0; i < self->items->len; i++)
    {
      int min, nat;

      gtk_widget_measure (self->items->pdata[i], GTK_ORIENTATION_HORIZONTAL, -1, &min, &nat, NULL, NULL);
      w = MAX (w, nat);
      gtk_widget_measure (self->items->pdata[i], GTK_ORIENTATION_VERTICAL, -1, &min, &nat, NULL, NULL);
      h += nat;
    }
  w = MIN (w, width - 2 * PAD);
  h = MIN (h, height - 2 * PAD);
  /* gravity RIGHT: its right edge on the anchor's (ItemOptions 1715); under the anchor, or above it when it would come
   * within 16 dp of the window's foot (1745-1757), then moved by its translation */
  x = CLAMP (self->left ? self->anchor_bounds.origin.x
                         : self->anchor_bounds.origin.x + self->anchor_bounds.size.width - w,
             PAD, MAX (PAD, width - PAD - w));
  top = self->anchor_bounds.origin.y + self->anchor_bounds.size.height;
  self->above = top + PAD + h + PAD + EDGE > height;
  y = self->above ? self->anchor_bounds.origin.y - h - PAD : top + PAD;
  y = CLAMP (y + self->ty, 0, MAX (0, height - h));
  graphene_rect_init (&self->card, x, y, w, h);
  for (guint i = 0; i < self->items->len; i++)
    {
      GtkWidget *item = self->items->pdata[i];
      int min, nat;

      gtk_widget_measure (item, GTK_ORIENTATION_VERTICAL, -1, &min, &nat, NULL, NULL);
      gtk_widget_allocate (item, (int) w, nat, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
      y += nat;
    }
}

/* AndroidUtilities.cascade: the share of the wave `position` of `count` has had at `t`, waves 4 long */
static double
cascade (double t, double position, double count, double wave)
{
  double duration, offset;

  if (count <= 0)
    return t;
  duration = 1 / count * MIN (wave, count);
  offset = position / count * (1 - duration);
  return CLAMP ((t - offset) / duration, 0, 1);
}

static void
vg_tg_item_options_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgItemOptions *self = VG_TG_ITEM_OPTIONS (widget);
  double p = vg_tg_anim_get_value (self->open), c = vg_tg_anim_get_value (self->close);
  double dim = vg_tg_anim_get_value (self->dim);
  graphene_rect_t back = self->card;
  GskRoundedRect shape;
  GdkRGBA fill = vg_tg_color (VG_TG_ACTION_BAR_DEFAULT_SUBMENU_BACKGROUND);
  guint count = self->items->len;

  if (dim > 0 && self->dim_alpha > 0)
    {
      GdkRGBA black = { 0, 0, 0, dim * self->dim_alpha / 255.0 };

      gtk_snapshot_append_color (snapshot, &black,
                                 &GRAPHENE_RECT_INIT (0, 0, gtk_widget_get_width (widget),
                                                      gtk_widget_get_height (widget)));
    }
  if (self->scrim && self->scrim_paint && dim > 0)
    {
      /* DimView.onDraw: the scrim view over the dim, where it is, on its background (setScrimViewBackground: its
       * section's card there, RecyclerListView.getClipBackground); the background fades in with the dim, and the whole
       * fades out with it as the menu goes */
      graphene_rect_t r = self->anchor_bounds;
      GskRoundedRect shape;
      GdkRGBA bg = vg_tg_color (self->scrim_key);

      gsk_rounded_rect_init (&shape, &r, &GRAPHENE_SIZE_INIT (self->scrim_top_r, self->scrim_top_r),
                             &GRAPHENE_SIZE_INIT (self->scrim_top_r, self->scrim_top_r),
                             &GRAPHENE_SIZE_INIT (self->scrim_bottom_r, self->scrim_bottom_r),
                             &GRAPHENE_SIZE_INIT (self->scrim_bottom_r, self->scrim_bottom_r));
      gtk_snapshot_push_clip (snapshot, &self->scrim_clip);
      if (self->closing)
        gtk_snapshot_push_opacity (snapshot, dim);
      else
        bg.alpha *= dim;
      gtk_snapshot_push_rounded_clip (snapshot, &shape);
      gtk_snapshot_append_color (snapshot, &bg, &r);
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &r.origin);
      gdk_paintable_snapshot (self->scrim_paint, snapshot, r.size.width, r.size.height);
      gtk_snapshot_restore (snapshot);
      gtk_snapshot_pop (snapshot);
      if (self->closing)
        gtk_snapshot_pop (snapshot);
      gtk_snapshot_pop (snapshot);
      if (vg_tg_dump_enabled ())
        vg_tg_dump_rect (widget, "item-options.scrim", r.origin.x, r.origin.y, r.size.width, r.size.height);
    }
  if (vg_tg_dump_enabled ())
    vg_tg_dump_rect (widget, "item-options.card", self->card.origin.x, self->card.origin.y, self->card.size.width,
                     self->card.size.height);
  /* closing: 5 dp up (down when shown above) as it fades */
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (0, (self->above ? 5 : -5) * c));
  gtk_snapshot_push_opacity (snapshot, 1 - c);
  /* opening: the card grows from its top (from its foot when above: shownFromBottom) as it fades in */
  back.size.height *= p;
  if (self->above)
    back.origin.y += self->card.size.height - back.size.height;
  gsk_rounded_rect_init_from_rect (&shape, &back, MIN (RADIUS, back.size.height / 2));
  gtk_snapshot_push_opacity (snapshot, p);
  /* popup_fixed_alert4's shadow: a 1 px edge at 33/255 and a soft fall-off to the 9-patch's 8 dp */
  gtk_snapshot_append_outset_shadow (snapshot, &shape, &(GdkRGBA) { 0, 0, 0, 0.06 }, 0, 0.5, 0, 3);
  gtk_snapshot_append_outset_shadow (snapshot, &shape, &(GdkRGBA) { 0, 0, 0, 0.13 }, 0, 0, 1 / 3.0, 0);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &fill, &back);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_pop (snapshot);
  /* the rows, clipped to it, each fading in 6 dp from above in turn */
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  for (guint i = 0; i < count; i++)
    {
      GtkWidget *item = self->items->pdata[i];
      double at;

      if (VG_IS_TG_ITEM_GAP (item))
        {
          gtk_widget_snapshot_child (widget, item, snapshot);
          continue;
        }
      at = cascade (p, self->above ? count - 1 - i : i, count, 4);
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (0, (1 - at) * -6));
      gtk_snapshot_push_opacity (snapshot, at);
      gtk_widget_snapshot_child (widget, item, snapshot);
      gtk_snapshot_pop (snapshot);
      gtk_snapshot_restore (snapshot);
    }
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_restore (snapshot);
}

static void
on_anim (VgTgAnim *anim, double value, gpointer data)
{
  gtk_widget_queue_draw (GTK_WIDGET (data));
}

static void
gone (gpointer data)
{
  GtkWidget *self = data;
  GtkWidget *overlay = gtk_widget_get_parent (self);

  if (GTK_IS_OVERLAY (overlay))
    gtk_overlay_remove_overlay (GTK_OVERLAY (overlay), self);
  g_object_unref (self);
}

static void
on_close (VgTgAnim *anim, double value, gpointer data)
{
  VgTgItemOptions *self = data;

  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (value >= 1 && !vg_tg_anim_is_running (anim))
    g_idle_add_once (gone, g_object_ref (self));
}

void
vg_tg_item_options_dismiss (VgTgItemOptions *self)
{
  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  if (self->closing)
    return;
  self->closing = TRUE;
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  vg_tg_anim_start (self->close, 0, 1, CLOSE_MS, 0, VG_TG_ACCELERATE_DECELERATE);
  vg_tg_anim_start (self->dim, vg_tg_anim_get_value (self->dim), 0, DIM_MS, 0, VG_TG_LINEAR);
}

static void
on_row_clicked (GtkWidget *row, VgTgItemOptions *self)
{
  Action action = g_array_index (self->actions, Action,
                                 GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "tg-item")));

  if (self->closing)
    return;
  /* the menu goes, then the action runs: it may open a page or a dialog over where the menu was */
  vg_tg_item_options_dismiss (self);
  if (action.action)
    action.action (action.data);
}

static void
on_pressed (GtkGestureClick *click, int n_press, double x, double y, VgTgItemOptions *self)
{
  if (graphene_rect_contains_point (&self->card, &GRAPHENE_POINT_INIT (x, y)))
    return;
  /* a touch outside: the menu goes and the touch does nothing else */
  gtk_gesture_set_state (GTK_GESTURE (click), GTK_EVENT_SEQUENCE_CLAIMED);
  vg_tg_item_options_dismiss (self);
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, VgTgItemOptions *self)
{
  gboolean alt_left = (keyval == GDK_KEY_Left || keyval == GDK_KEY_KP_Left) && (state & GDK_ALT_MASK);

  /* the window closes on Escape and Alt+Left: while the menu shows, they close only the menu */
  if (keyval != GDK_KEY_Escape && keyval != GDK_KEY_Back && !alt_left)
    return FALSE;
  vg_tg_item_options_dismiss (self);
  return TRUE;
}

static void
vg_tg_item_options_dispose (GObject *object)
{
  VgTgItemOptions *self = VG_TG_ITEM_OPTIONS (object);

  g_clear_pointer (&self->open, vg_tg_anim_free);
  g_clear_pointer (&self->close, vg_tg_anim_free);
  g_clear_pointer (&self->dim, vg_tg_anim_free);
  if (self->items)
    {
      for (guint i = 0; i < self->items->len; i++)
        gtk_widget_unparent (self->items->pdata[i]);
      g_clear_pointer (&self->items, g_ptr_array_unref);
    }
  g_clear_pointer (&self->actions, g_array_unref);
  if (self->scrim_paint)
    g_signal_handlers_disconnect_by_data (self->scrim_paint, self);
  g_clear_object (&self->scrim_paint);
  g_clear_object (&self->anchor);
  G_OBJECT_CLASS (vg_tg_item_options_parent_class)->dispose (object);
}

static void
vg_tg_item_options_class_init (VgTgItemOptionsClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_item_options_dispose;
  widget_class->measure = vg_tg_item_options_measure;
  widget_class->size_allocate = vg_tg_item_options_size_allocate;
  widget_class->snapshot = vg_tg_item_options_snapshot;
  gtk_widget_class_set_css_name (widget_class, "tg-item-options");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_MENU);
}

static void
vg_tg_item_options_init (VgTgItemOptions *self)
{
  GtkGesture *click = gtk_gesture_click_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();

  self->items = g_ptr_array_new ();
  self->actions = g_array_new (FALSE, FALSE, sizeof (Action));
  self->text_key = VG_TG_ACTION_BAR_DEFAULT_SUBMENU_ITEM;
  self->icon_key = VG_TG_ACTION_BAR_DEFAULT_SUBMENU_ITEM_ICON;
  self->dim_alpha = 0x1A;
  self->open = vg_tg_anim_new (GTK_WIDGET (self), on_anim, self);
  self->close = vg_tg_anim_new (GTK_WIDGET (self), on_close, self);
  self->dim = vg_tg_anim_new (GTK_WIDGET (self), on_anim, self);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), keys);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
}

VgTgItemOptions *
vg_tg_item_options_new (void)
{
  return g_object_new (VG_TYPE_TG_ITEM_OPTIONS, NULL);
}

void
vg_tg_item_options_set_colors (VgTgItemOptions *self, VgTgKey text, VgTgKey icon)
{
  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  self->text_key = text;
  self->icon_key = icon;
}

void
vg_tg_item_options_set_dim (VgTgItemOptions *self, int alpha)
{
  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  self->dim_alpha = CLAMP (alpha, 0, 255);
}

void
vg_tg_item_options_set_translation_y (VgTgItemOptions *self, double dy)
{
  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  self->ty = dy;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_tg_item_options_set_gravity_left (VgTgItemOptions *self, gboolean left)
{
  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  self->left = left;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_tg_item_options_set_scrim (VgTgItemOptions *self, VgTgKey background, double top_radius, double bottom_radius,
                               double clip_top)
{
  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  self->scrim = TRUE;
  self->scrim_key = background;
  self->scrim_top_r = top_radius;
  self->scrim_bottom_r = bottom_radius;
  self->scrim_clip_top = clip_top;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

/* the ripple, the text's colour at 12 % (ItemOptions: setSelectorColorKey (textColorKey, .12f)), as the theme goes */
static void
restyle_row (GtkWidget *row)
{
  VgTgItemRow *content = VG_TG_ITEM_ROW (vibeos_pressable_get_child (VIBEOS_PRESSABLE (row)));
  GdkRGBA ripple = vg_tg_color_alpha (content->text_key, 0.12f);

  vibeos_pressable_set_ripple_color (VIBEOS_PRESSABLE (row), &ripple);
}

GtkWidget *
vg_tg_item_options_add (VgTgItemOptions *self, const char *icon, const char *label, VgTgItemAction action,
                        gpointer data)
{
  Action a = { action, data };
  GtkWidget *row;

  g_return_val_if_fail (VG_IS_TG_ITEM_OPTIONS (self), NULL);
  row = vibeos_pressable_new (item_row_new (icon, label, self->text_key, self->icon_key));
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
  restyle_row (row);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (restyle_row), row,
                           G_CONNECT_SWAPPED);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_object_set_data (G_OBJECT (row), "tg-item", GUINT_TO_POINTER (self->actions->len));
  /* what the tests find it by */
  g_object_set_data_full (G_OBJECT (row), "tg-item-label", g_strdup (label), g_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_row_clicked), self);
  gtk_widget_set_parent (row, GTK_WIDGET (self));
  g_ptr_array_add (self->items, row);
  g_array_append_val (self->actions, a);
  self->n_rows++;
  return row;
}

void
vg_tg_item_options_add_gap (VgTgItemOptions *self)
{
  GtkWidget *gap;

  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self));
  gap = g_object_new (VG_TYPE_TG_ITEM_GAP, NULL);
  gtk_widget_set_parent (gap, GTK_WIDGET (self));
  g_ptr_array_add (self->items, gap);
}

guint
vg_tg_item_options_get_n_items (VgTgItemOptions *self)
{
  g_return_val_if_fail (VG_IS_TG_ITEM_OPTIONS (self), 0);
  return self->n_rows;
}

void
vg_tg_item_options_present (VgTgItemOptions *self, GtkWidget *anchor)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (anchor);

  g_return_if_fail (VG_IS_TG_ITEM_OPTIONS (self) && overlay != NULL);
  g_set_object (&self->anchor, anchor);
  if (self->scrim)
    {
      /* the anchor as it is drawn, kept up as it is drawn again (its ripple going) */
      self->scrim_paint = gtk_widget_paintable_new (anchor);
      g_signal_connect_swapped (self->scrim_paint, "invalidate-contents", G_CALLBACK (gtk_widget_queue_draw), self);
    }
  if (!gtk_widget_compute_bounds (anchor, GTK_WIDGET (overlay), &self->anchor_bounds))
    graphene_rect_init (&self->anchor_bounds, 0, 0, 0, 0);
  gtk_overlay_add_overlay (overlay, GTK_WIDGET (self));
  gtk_overlay_set_measure_overlay (overlay, GTK_WIDGET (self), FALSE);
  gtk_overlay_set_clip_overlay (overlay, GTK_WIDGET (self), TRUE);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  gtk_widget_grab_focus (GTK_WIDGET (self));
  /* ActionBarPopupWindow.startAnimation: 150 + 16 x the rows shown, the default interpolator */
  vg_tg_anim_start (self->open, 0, 1, OPEN_MS + ROW_MS * self->n_rows, 0, VG_TG_ACCELERATE_DECELERATE);
  vg_tg_anim_start (self->dim, 0, 1, DIM_MS, 0, VG_TG_LINEAR);
}
