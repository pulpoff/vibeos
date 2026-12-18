/* GalGrid (gal-grid.h). */
#include "gal-grid.h"
#include "gal-dates.h"
#include "gal-grid-layout.h"
#include "gal-thumbs.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define RADIUS        4.0     /* a tile's corners (LineageOS's gallery: about 3 dp) */
#define SELECT_INSET  0.12    /* a selected tile shrinks by this share, as it does in Google Photos */
#define MARK_SIZE     22.0    /* the selection circle */
#define PRESS_DELAY   100     /* ms before a touched tile darkens: a finger about to scroll does not flash it */
#define TOUCH_SLOP    16      /* dp a tap may slide (VibeosPressable's leniency: a thumb rolls as it lifts) */
#define OVERSCAN      0.5     /* tiles made this many screens beyond the visible ones */
#define PREFETCH      1.5     /* thumbnails asked for this many screens ahead and behind */

/* ---- a tile ---------------------------------------------------------------------------------------------------- */

#define GAL_TYPE_TILE (gal_tile_get_type ())
G_DECLARE_FINAL_TYPE (GalTile, gal_tile, GAL, TILE, GtkWidget)

struct _GalTile {
  GtkWidget   parent;
  GalMedia   *media;
  GdkTexture *texture;
  int         index;
  gboolean    selected, selecting, pressed;
  double      select;        /* 0 … 1: how far it has shrunk for being selected */
  VibeosAnim *select_anim;
};

G_DEFINE_FINAL_TYPE (GalTile, gal_tile, GTK_TYPE_WIDGET)

enum { TILE_ACTIVATE, TILE_TOGGLE, N_TILE_SIGNALS };
static guint tile_signals[N_TILE_SIGNALS];

static void
gal_tile_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GalTile *self = GAL_TILE (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  double inset = self->select * SELECT_INSET * w / 2;
  double radius = RADIUS + self->select * 8;
  graphene_rect_t box = GRAPHENE_RECT_INIT (inset, inset, w - 2 * inset, h - 2 * inset);
  GskRoundedRect clip;

  gsk_rounded_rect_init_from_rect (&clip, &box, radius);
  gtk_snapshot_push_rounded_clip (snapshot, &clip);
  if (self->texture)
    gtk_snapshot_append_scaled_texture (snapshot, self->texture, GSK_SCALING_FILTER_LINEAR, &box);
  else
    {
      GdkRGBA fill = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGH);

      gtk_snapshot_append_color (snapshot, &fill, &box);
    }
  if (self->pressed || (self->selecting && self->selected))
    {
      GdkRGBA dim = { 0, 0, 0, self->pressed ? 0.25 : 0.15 };

      gtk_snapshot_append_color (snapshot, &dim, &box);
    }
  gtk_snapshot_pop (snapshot);
  if (self->media && self->media->video)
    {
      /* a video: a play glyph at the top right, on a soft shadow */
      GdkRGBA white = { 1, 1, 1, 1 }, shadow = { 0, 0, 0, 0.35 };
      double size = MIN (20, w / 4), x = w - inset - size - 4, y = inset + 4;
      GskRoundedRect disc;

      gsk_rounded_rect_init_from_rect (&disc, &GRAPHENE_RECT_INIT (x - 2, y - 2, size + 4, size + 4), size / 2 + 2);
      gtk_snapshot_push_rounded_clip (snapshot, &disc);
      gtk_snapshot_append_color (snapshot, &shadow, &disc.bounds);
      gtk_snapshot_pop (snapshot);
      vibeos_snapshot_icon (snapshot, widget, "gal-play-symbolic", x, y, size, &white);
    }
  if (self->selecting)
    {
      /* the selection mark at the top left: an empty ring, or the check on a filled circle */
      double x = 6, y = 6, size = MARK_SIZE;
      GskRoundedRect mark;

      gsk_rounded_rect_init_from_rect (&mark, &GRAPHENE_RECT_INIT (x, y, size, size), size / 2);
      if (self->selected)
        {
          GdkRGBA fill = vibeos_color (VIBEOS_PRIMARY), on = vibeos_color (VIBEOS_ON_PRIMARY);

          gtk_snapshot_push_rounded_clip (snapshot, &mark);
          gtk_snapshot_append_color (snapshot, &fill, &mark.bounds);
          gtk_snapshot_pop (snapshot);
          vibeos_snapshot_icon (snapshot, widget, "gal-check-symbolic", x + 3, y + 3, size - 6, &on);
        }
      else
        {
          GdkRGBA ring[4] = { { 1, 1, 1, 0.95 }, { 1, 1, 1, 0.95 }, { 1, 1, 1, 0.95 }, { 1, 1, 1, 0.95 } };
          GdkRGBA shadow = { 0, 0, 0, 0.2 };
          float widths[4] = { 2, 2, 2, 2 };

          gtk_snapshot_push_rounded_clip (snapshot, &mark);
          gtk_snapshot_append_color (snapshot, &shadow, &mark.bounds);
          gtk_snapshot_pop (snapshot);
          gtk_snapshot_append_border (snapshot, &mark, widths, ring);
        }
    }
}

static void
on_select_anim (VibeosAnim *anim, double value, gpointer data)
{
  GalTile *self = data;

  self->select = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
tile_update_accessible (GalTile *self)
{
  g_autofree char *date = NULL, *time = NULL, *label = NULL;

  if (!self->media)
    return;
  date = gal_format_date (self->media->taken);
  time = gal_format_time (self->media->taken);
  /* TRANSLATORS: a tile in the grid, for screen readers: "Photo, Dec 9, 2026, 14:05" */
  label = g_strdup_printf (self->media->video ? _("Video, %s, %s") : _("Photo, %s, %s"), date, time);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  if (self->selecting)
    gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_CHECKED,
                                 self->selected ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
  else
    gtk_accessible_reset_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_CHECKED);
}

static void
gal_tile_set_selected (GalTile *self, gboolean selecting, gboolean selected, gboolean animate)
{
  double to = selecting && selected ? 1 : 0;

  if (self->selecting == selecting && self->selected == selected)
    return;
  self->selecting = selecting;
  self->selected = selected;
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vibeos_anim_start (self->select_anim, self->select, to, 150, 0, SPONGY_FAST_OUT_SLOW_IN);
  else
    {
      vibeos_anim_stop (self->select_anim);
      self->select = to;
    }
  tile_update_accessible (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
gal_tile_set_texture (GalTile *self, GdkTexture *texture)
{
  if (self->texture == texture)
    return;
  g_set_object (&self->texture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
gal_tile_dispose (GObject *object)
{
  GalTile *self = GAL_TILE (object);

  g_clear_pointer (&self->select_anim, vibeos_anim_free);
  g_clear_object (&self->texture);
  g_clear_pointer (&self->media, gal_media_unref);
  G_OBJECT_CLASS (gal_tile_parent_class)->dispose (object);
}

static void
gal_tile_class_init (GalTileClass *klass)
{
  GtkWidgetClass *wc = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = gal_tile_dispose;
  wc->snapshot = gal_tile_snapshot;
  gtk_widget_class_set_css_name (wc, "gal-tile");
  gtk_widget_class_set_accessible_role (wc, GTK_ACCESSIBLE_ROLE_BUTTON);
  tile_signals[TILE_ACTIVATE] = g_signal_new ("activate", G_TYPE_FROM_CLASS (klass),
                                              G_SIGNAL_RUN_LAST | G_SIGNAL_ACTION, 0, NULL, NULL, NULL,
                                              G_TYPE_NONE, 0);
  tile_signals[TILE_TOGGLE] = g_signal_new ("toggle", G_TYPE_FROM_CLASS (klass),
                                            G_SIGNAL_RUN_LAST | G_SIGNAL_ACTION, 0, NULL, NULL, NULL,
                                            G_TYPE_NONE, 0);
  gtk_widget_class_set_activate_signal (wc, tile_signals[TILE_ACTIVATE]);
  gtk_widget_class_add_binding_signal (wc, GDK_KEY_space, 0, "activate", NULL);
  gtk_widget_class_add_binding_signal (wc, GDK_KEY_Return, 0, "activate", NULL);
  gtk_widget_class_add_binding_signal (wc, GDK_KEY_KP_Enter, 0, "activate", NULL);
  gtk_widget_class_add_binding_signal (wc, GDK_KEY_space, GDK_CONTROL_MASK, "toggle", NULL);
}

static void
gal_tile_init (GalTile *self)
{
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  self->select_anim = vibeos_anim_new (GTK_WIDGET (self), on_select_anim, self);
}

/* ---- the grid ---------------------------------------------------------------------------------------------------- */

struct _GalGrid {
  GtkWidget      parent;
  GPtrArray     *media;
  int           *days;           /* each item's day, or NULL without headers */
  gboolean       headers;
  GalGridLayout  layout;
  double         layout_width;
  gboolean       layout_dirty;

  GtkAdjustment *hadj, *vadj;
  GtkScrollablePolicy hpolicy, vpolicy;

  GHashTable    *tiles;          /* item index -> GalTile on screen */
  GHashTable    *by_path;        /* path -> GalTile on screen */
  GPtrArray     *spare_tiles;
  GHashTable    *headers_on;     /* line index -> GtkLabel */
  GPtrArray     *spare_headers;
  int            today;
  int            thumb_size;     /* px */
  double         prefetch_from, prefetch_to;

  gboolean       selecting;
  GHashTable    *selected;       /* paths */
  gboolean       pick;           /* the pick mode's: shared with the other grids, and selecting even when empty */
  gboolean       unselectable;   /* a long press opens, as a tap does (a pick of one) */

  GtkGesture    *click, *long_press;   /* click: a drag gesture, which keeps a press that slides a little */
  double         down_x, down_y;
  GalTile       *pressed;
  guint          press_timeout;
  gboolean       long_pressed;
  int            focus_after_allocate;
};

enum { PROP_0, PROP_HADJUSTMENT, PROP_VADJUSTMENT, PROP_HSCROLL_POLICY, PROP_VSCROLL_POLICY };
enum { SIG_ACTIVATE, SIG_SELECTION_CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE_WITH_CODE (GalGrid, gal_grid, GTK_TYPE_WIDGET,
                               G_IMPLEMENT_INTERFACE (GTK_TYPE_SCROLLABLE, NULL))

static double
offset (GalGrid *self)
{
  return self->vadj ? gtk_adjustment_get_value (self->vadj) : 0;
}

static GalMedia *
item (GalGrid *self, int index)
{
  return self->media && index >= 0 && index < (int) self->media->len ? self->media->pdata[index] : NULL;
}

static void
build_layout (GalGrid *self, double width)
{
  gal_grid_layout_build (&self->layout, width, self->headers ? self->days : NULL,
                         self->media ? (int) self->media->len : 0);
  self->layout_width = width;
  self->layout_dirty = FALSE;
}

/* the top of what shows, to keep there when the layout changes: an item and how far below its line's top it is */
static void
anchor_get (GalGrid *self, int *index, double *delta, gboolean *header)
{
  guint i = gal_grid_layout_line_at (&self->layout, offset (self));
  GalLine *line;

  *index = -1;
  if (i >= self->layout.lines->len)
    return;
  line = &g_array_index (self->layout.lines, GalLine, i);
  *index = line->first;
  *delta = offset (self) - line->y;
  *header = line->kind == GAL_LINE_HEADER;
}

static void
anchor_restore (GalGrid *self, int index, double delta, gboolean header)
{
  guint i;
  GalLine *line;
  double value;

  if (index < 0 || !self->layout.lines->len || !self->vadj)
    return;
  i = gal_grid_layout_line_of (&self->layout, index);
  if (header && i > 0 && g_array_index (self->layout.lines, GalLine, i - 1).kind == GAL_LINE_HEADER)
    i--;
  line = &g_array_index (self->layout.lines, GalLine, i);
  value = line->y + MIN (delta, line->height);
  gtk_adjustment_set_value (self->vadj, value);
}

static void
configure_adjustment (GalGrid *self, int height)
{
  double upper = MAX (self->layout.height, height);
  double value;

  if (!self->vadj)
    return;
  value = CLAMP (gtk_adjustment_get_value (self->vadj), 0, upper - height);
  gtk_adjustment_configure (self->vadj, value, 0, upper, height * 0.1, height * 0.9, height);
}

static void
release_tile (GalGrid *self, GalTile *tile)
{
  if (tile->media)
    {
      gal_thumbs_cancel (gal_thumbs_get_default (), tile->media);
      g_hash_table_remove (self->by_path, tile->media->path);
    }
  if (self->pressed == tile)
    self->pressed = NULL;
  tile->pressed = FALSE;
  gtk_widget_set_child_visible (GTK_WIDGET (tile), FALSE);
  g_ptr_array_add (self->spare_tiles, tile);
}

static void
release_all (GalGrid *self)
{
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, self->tiles);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      release_tile (self, value);
      g_hash_table_iter_remove (&iter);
    }
  g_hash_table_iter_init (&iter, self->headers_on);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      gtk_widget_set_child_visible (value, FALSE);
      g_ptr_array_add (self->spare_headers, value);
      g_hash_table_iter_remove (&iter);
    }
}

static void
on_tile_activate (GalTile *tile, GalGrid *self)
{
  if (self->selecting)
    gal_grid_set_selected (self, tile->index, !tile->selected);
  else
    g_signal_emit (self, signals[SIG_ACTIVATE], 0, tile->index);
}

static void
on_tile_toggle (GalTile *tile, GalGrid *self)
{
  if (self->unselectable)
    {
      g_signal_emit (self, signals[SIG_ACTIVATE], 0, tile->index);
      return;
    }
  if (!self->selecting)
    gal_grid_set_selection_mode (self, TRUE);
  gal_grid_set_selected (self, tile->index, !tile->selected);
}

static GalTile *
take_tile (GalGrid *self, int index)
{
  GalTile *tile = g_hash_table_lookup (self->tiles, GINT_TO_POINTER (index));
  GalMedia *m = item (self, index);
  GdkTexture *texture;

  if (tile)
    return tile;
  if (self->spare_tiles->len)
    tile = g_ptr_array_steal_index_fast (self->spare_tiles, self->spare_tiles->len - 1);
  else
    {
      tile = g_object_new (GAL_TYPE_TILE, NULL);
      gtk_widget_set_parent (GTK_WIDGET (tile), GTK_WIDGET (self));
      g_signal_connect (tile, "activate", G_CALLBACK (on_tile_activate), self);
      g_signal_connect (tile, "toggle", G_CALLBACK (on_tile_toggle), self);
    }
  gtk_widget_set_child_visible (GTK_WIDGET (tile), TRUE);
  tile->index = index;
  if (tile->media != m)
    {
      g_clear_pointer (&tile->media, gal_media_unref);
      tile->media = gal_media_ref (m);
      g_clear_object (&tile->texture);
    }
  texture = gal_thumbs_lookup (gal_thumbs_get_default (), m);
  gal_tile_set_texture (tile, texture);
  if (!texture)
    gal_thumbs_request (gal_thumbs_get_default (), m, self->thumb_size);
  gal_tile_set_selected (tile, self->selecting, g_hash_table_contains (self->selected, m->path), FALSE);
  tile_update_accessible (tile);
  g_hash_table_insert (self->tiles, GINT_TO_POINTER (index), tile);
  g_hash_table_insert (self->by_path, m->path, tile);
  return tile;
}

static GtkWidget *
take_header (GalGrid *self, guint line_index, GalLine *line)
{
  GtkWidget *label = g_hash_table_lookup (self->headers_on, GUINT_TO_POINTER (line_index));
  g_autofree char *text = NULL;

  if (label)
    return label;
  if (self->spare_headers->len)
    label = g_ptr_array_steal_index_fast (self->spare_headers, self->spare_headers->len - 1);
  else
    {
      label = gtk_label_new (NULL);
      gtk_widget_add_css_class (label, "gal-day-header");
      gtk_widget_add_css_class (label, "vibeos-title-medium");
      gtk_label_set_xalign (GTK_LABEL (label), 0);
      gtk_label_set_yalign (GTK_LABEL (label), 1);
      gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
      gtk_accessible_update_property (GTK_ACCESSIBLE (label), GTK_ACCESSIBLE_PROPERTY_LEVEL, 2, -1);
      gtk_widget_set_parent (label, GTK_WIDGET (self));
    }
  gtk_widget_set_child_visible (label, TRUE);
  text = gal_day_label (self->days[line->first], self->today);
  gtk_label_set_text (GTK_LABEL (label), text);
  g_hash_table_insert (self->headers_on, GUINT_TO_POINTER (line_index), label);
  return label;
}

/* thumbnails asked for ahead of the scroll and behind it, before the ones on screen (asked last, so served first) */
static void
prefetch (GalGrid *self, double top, double bottom, double height)
{
  double from = top - height * PREFETCH, to = bottom + height * PREFETCH;
  GalThumbs *thumbs = gal_thumbs_get_default ();

  /* only when the range has moved a good way: not every frame of a fling */
  if (fabs (from - self->prefetch_from) < height * 0.5 && fabs (to - self->prefetch_to) < height * 0.5)
    return;
  self->prefetch_from = from;
  self->prefetch_to = to;
  for (guint i = gal_grid_layout_line_at (&self->layout, from); i < self->layout.lines->len; i++)
    {
      GalLine *line = &g_array_index (self->layout.lines, GalLine, i);

      if (line->y > to)
        break;
      if (line->kind != GAL_LINE_ROW || (line->y + line->height > top && line->y < bottom))
        continue;
      for (int k = line->first; k < line->first + line->count; k++)
        if (!gal_thumbs_lookup (thumbs, item (self, k)))
          gal_thumbs_request (thumbs, item (self, k), self->thumb_size);
    }
}

static void
gal_grid_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GalGrid *self = GAL_GRID (widget);
  double top, bottom, scroll;
  g_autoptr(GHashTable) keep = g_hash_table_new (NULL, NULL);
  g_autoptr(GHashTable) keep_headers = g_hash_table_new (NULL, NULL);
  GHashTableIter iter;
  gpointer key, value;
  int thumb_size;

  if (width != self->layout_width || self->layout_dirty)
    {
      int anchor = -1;
      double delta = 0;
      gboolean header = FALSE;

      if (self->layout_width > 0 && !self->layout_dirty)
        anchor_get (self, &anchor, &delta, &header);
      build_layout (self, width);
      configure_adjustment (self, height);
      anchor_restore (self, anchor, delta, header);
      release_all (self);
      self->prefetch_from = self->prefetch_to = -1e9;
    }
  configure_adjustment (self, height);
  /* the thumbnails at the tile's size on the screen, in steps of 32 px (512 at most: the cache's size) */
  thumb_size = (int) ceil (self->layout.tile * vibeos_device_scale (widget) / 32) * 32;
  self->thumb_size = CLAMP (thumb_size, 64, 512);
  scroll = offset (self);
  top = scroll - height * OVERSCAN;
  bottom = scroll + height * (1 + OVERSCAN);
  prefetch (self, scroll, scroll + height, height);
  for (guint i = gal_grid_layout_line_at (&self->layout, top); i < self->layout.lines->len; i++)
    {
      GalLine *line = &g_array_index (self->layout.lines, GalLine, i);
      GskTransform *t;

      if (line->y > bottom)
        break;
      if (line->kind == GAL_LINE_HEADER)
        {
          GtkWidget *label = take_header (self, i, line);
          double x = self->layout.margin + 4;

          g_hash_table_add (keep_headers, label);
          t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, line->y - scroll));
          gtk_widget_allocate (label, MAX (1, width - x - self->layout.margin), (int) line->height - 12, -1, t);
          continue;
        }
      for (int k = line->first; k < line->first + line->count; k++)
        {
          GalTile *tile = take_tile (self, k);
          double x = self->layout.margin + (k - line->first) * (self->layout.tile + self->layout.gap);

          g_hash_table_add (keep, tile);
          t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, line->y - scroll));
          /* the size rounds; the place does not, so the gaps stay even as the grid scrolls */
          gtk_widget_allocate (GTK_WIDGET (tile), (int) ceil (self->layout.tile), (int) ceil (self->layout.tile), -1,
                               t);
        }
    }
  /* what scrolled off is kept for the tiles that come on */
  g_hash_table_iter_init (&iter, self->tiles);
  while (g_hash_table_iter_next (&iter, &key, &value))
    if (!g_hash_table_contains (keep, value))
      {
        release_tile (self, value);
        g_hash_table_iter_remove (&iter);
      }
  g_hash_table_iter_init (&iter, self->headers_on);
  while (g_hash_table_iter_next (&iter, &key, &value))
    if (!g_hash_table_contains (keep_headers, value))
      {
        gtk_widget_set_child_visible (value, FALSE);
        g_ptr_array_add (self->spare_headers, value);
        g_hash_table_iter_remove (&iter);
      }
  if (self->focus_after_allocate >= 0)
    {
      GalTile *tile = g_hash_table_lookup (self->tiles, GINT_TO_POINTER (self->focus_after_allocate));

      self->focus_after_allocate = -1;
      if (tile)
        gtk_widget_grab_focus (GTK_WIDGET (tile));
    }
}

static void
gal_grid_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
                  int *nat_base)
{
  *min = *nat = 0;
}

static void
on_value_changed (GtkAdjustment *adj, GalGrid *self)
{
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
set_vadjustment (GalGrid *self, GtkAdjustment *adj)
{
  if (self->vadj == adj)
    return;
  if (self->vadj)
    {
      g_signal_handlers_disconnect_by_data (self->vadj, self);
      g_object_unref (self->vadj);
    }
  self->vadj = adj ? g_object_ref_sink (adj) : NULL;
  if (self->vadj)
    g_signal_connect (self->vadj, "value-changed", G_CALLBACK (on_value_changed), self);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
gal_grid_set_property (GObject *object, guint prop, const GValue *value, GParamSpec *pspec)
{
  GalGrid *self = GAL_GRID (object);

  switch (prop)
    {
    case PROP_HADJUSTMENT:
      g_set_object (&self->hadj, g_value_get_object (value));
      break;
    case PROP_VADJUSTMENT:
      set_vadjustment (self, g_value_get_object (value));
      break;
    case PROP_HSCROLL_POLICY:
      self->hpolicy = g_value_get_enum (value);
      break;
    case PROP_VSCROLL_POLICY:
      self->vpolicy = g_value_get_enum (value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop, pspec);
    }
}

static void
gal_grid_get_property (GObject *object, guint prop, GValue *value, GParamSpec *pspec)
{
  GalGrid *self = GAL_GRID (object);

  switch (prop)
    {
    case PROP_HADJUSTMENT:
      g_value_set_object (value, self->hadj);
      break;
    case PROP_VADJUSTMENT:
      g_value_set_object (value, self->vadj);
      break;
    case PROP_HSCROLL_POLICY:
      g_value_set_enum (value, self->hpolicy);
      break;
    case PROP_VSCROLL_POLICY:
      g_value_set_enum (value, self->vpolicy);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop, pspec);
    }
}

/* ---- touch ---- */

static GalTile *
tile_at (GalGrid *self, double x, double y)
{
  int index = gal_grid_layout_item_at (&self->layout, x, y + offset (self));

  return index >= 0 ? g_hash_table_lookup (self->tiles, GINT_TO_POINTER (index)) : NULL;
}

static void
unpress (GalGrid *self)
{
  g_clear_handle_id (&self->press_timeout, g_source_remove);
  if (self->pressed)
    {
      self->pressed->pressed = FALSE;
      gtk_widget_queue_draw (GTK_WIDGET (self->pressed));
      self->pressed = NULL;
    }
}

static gboolean
on_press_timeout (gpointer data)
{
  GalGrid *self = data;

  self->press_timeout = 0;
  if (self->pressed)
    {
      self->pressed->pressed = TRUE;
      gtk_widget_queue_draw (GTK_WIDGET (self->pressed));
    }
  return G_SOURCE_REMOVE;
}

/* A tap is a drag gesture's press and release, as VibeosPressable's: GtkGestureClick gives up once the finger has
 * moved 5 dp, and a tap that rolled a little was lost. The finger may slide TOUCH_SLOP; a drag that scrolls is the
 * scroll view's past its own slop (8 dp), which takes the touch and cancels this one. */
static void
on_pressed (GtkGestureDrag *gesture, double x, double y, GalGrid *self)
{
  unpress (self);
  self->long_pressed = FALSE;
  self->down_x = x;
  self->down_y = y;
  self->pressed = tile_at (self, x, y);
  if (self->pressed)
    self->press_timeout = g_timeout_add (PRESS_DELAY, on_press_timeout, self);
}

static void
on_moved (GtkGestureDrag *gesture, double dx, double dy, GalGrid *self)
{
  if (self->pressed && hypot (dx, dy) > TOUCH_SLOP)
    unpress (self);
}

static void
on_released (GtkGestureDrag *gesture, double dx, double dy, GalGrid *self)
{
  GalTile *tile = self->pressed;

  unpress (self);
  if (!tile || self->long_pressed)
    return;
  on_tile_activate (tile, self);
}

static void
on_click_cancel (GtkGesture *gesture, GdkEventSequence *sequence, GalGrid *self)
{
  unpress (self);
}

static void
on_long_pressed (GtkGestureLongPress *gesture, double x, double y, GalGrid *self)
{
  GalTile *tile = tile_at (self, x, y);

  unpress (self);
  if (!tile)
    return;
  self->long_pressed = TRUE;
  if (self->unselectable)
    {
      g_signal_emit (self, signals[SIG_ACTIVATE], 0, tile->index);
      return;
    }
  /* a long press starts selecting with that item, or adds to the selection */
  if (!self->selecting)
    gal_grid_set_selection_mode (self, TRUE);
  gal_grid_set_selected (self, tile->index, TRUE);
}

/* the arrows move the focus between tiles, scrolling to the one they reach */
static gboolean
gal_grid_focus (GtkWidget *widget, GtkDirectionType direction)
{
  GalGrid *self = GAL_GRID (widget);
  GtkWidget *focus = gtk_widget_get_focus_child (widget);
  int index, to, n = self->media ? (int) self->media->len : 0;

  if (!n)
    return FALSE;
  if (!focus || !GAL_IS_TILE (focus))
    {
      /* coming in: the first tile on screen (the first of all before the grid is laid out: a window shown with the
       * library already scanned, as a pick window often is) */
      int first = self->layout.lines && self->layout.lines->len
                    ? gal_grid_layout_item_at (&self->layout, self->layout.margin + 1,
                                               g_array_index (self->layout.lines, GalLine,
                                                              MIN (gal_grid_layout_line_at (&self->layout,
                                                                                            offset (self)) + 1,
                                                                   self->layout.lines->len - 1)).y + 1)
                    : 0;
      GalTile *tile;

      if (direction == GTK_DIR_TAB_BACKWARD || direction == GTK_DIR_TAB_FORWARD || first < 0)
        first = first < 0 ? 0 : first;
      tile = g_hash_table_lookup (self->tiles, GINT_TO_POINTER (first));
      if (tile)
        return gtk_widget_grab_focus (GTK_WIDGET (tile));
      gal_grid_scroll_to_item (self, first);
      self->focus_after_allocate = first;
      return TRUE;
    }
  index = GAL_TILE (focus)->index;
  switch (direction)
    {
    case GTK_DIR_LEFT:
      to = index - (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? -1 : 1);
      break;
    case GTK_DIR_RIGHT:
      to = index + (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL ? -1 : 1);
      break;
    case GTK_DIR_UP:
    case GTK_DIR_DOWN:
      {
        guint line = gal_grid_layout_line_of (&self->layout, index);
        GalLine *here = &g_array_index (self->layout.lines, GalLine, line);
        int column = index - here->first;
        int step = direction == GTK_DIR_UP ? -1 : 1;

        to = -1;
        for (int l = (int) line + step; l >= 0 && l < (int) self->layout.lines->len; l += step)
          {
            GalLine *other = &g_array_index (self->layout.lines, GalLine, l);

            if (other->kind == GAL_LINE_ROW)
              {
                to = other->first + MIN (column, other->count - 1);
                break;
              }
          }
        if (to < 0)
          return FALSE;
        break;
      }
    default:
      /* Tab leaves the grid: the tiles are one stop, the arrows move inside it */
      return FALSE;
    }
  if (to < 0 || to >= n)
    return FALSE;
  {
    GalTile *tile;

    gal_grid_scroll_to_item (self, to);
    tile = g_hash_table_lookup (self->tiles, GINT_TO_POINTER (to));
    if (tile)
      gtk_widget_grab_focus (GTK_WIDGET (tile));
    else
      self->focus_after_allocate = to;
  }
  return TRUE;
}

/* ---- the API ---- */

static void
on_thumb_ready (GalThumbs *thumbs, const char *path, GalGrid *self)
{
  GalTile *tile = g_hash_table_lookup (self->by_path, path);

  if (tile)
    gal_tile_set_texture (tile, gal_thumbs_lookup (thumbs, tile->media));
}

static void
gal_grid_dispose (GObject *object)
{
  GalGrid *self = GAL_GRID (object);
  GtkWidget *child;

  g_clear_handle_id (&self->press_timeout, g_source_remove);
  g_signal_handlers_disconnect_by_data (gal_thumbs_get_default (), self);
  set_vadjustment (self, NULL);
  g_clear_object (&self->hadj);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (child);
  g_clear_pointer (&self->tiles, g_hash_table_unref);
  g_clear_pointer (&self->by_path, g_hash_table_unref);
  g_clear_pointer (&self->headers_on, g_hash_table_unref);
  g_clear_pointer (&self->spare_tiles, g_ptr_array_unref);
  g_clear_pointer (&self->spare_headers, g_ptr_array_unref);
  g_clear_pointer (&self->selected, g_hash_table_unref);
  g_clear_pointer (&self->media, g_ptr_array_unref);
  g_clear_pointer (&self->days, g_free);
  gal_grid_layout_clear (&self->layout);
  G_OBJECT_CLASS (gal_grid_parent_class)->dispose (object);
}

static void
gal_grid_class_init (GalGridClass *klass)
{
  GObjectClass *oc = G_OBJECT_CLASS (klass);
  GtkWidgetClass *wc = GTK_WIDGET_CLASS (klass);

  oc->dispose = gal_grid_dispose;
  oc->set_property = gal_grid_set_property;
  oc->get_property = gal_grid_get_property;
  wc->measure = gal_grid_measure;
  wc->size_allocate = gal_grid_size_allocate;
  wc->focus = gal_grid_focus;
  g_object_class_override_property (oc, PROP_HADJUSTMENT, "hadjustment");
  g_object_class_override_property (oc, PROP_VADJUSTMENT, "vadjustment");
  g_object_class_override_property (oc, PROP_HSCROLL_POLICY, "hscroll-policy");
  g_object_class_override_property (oc, PROP_VSCROLL_POLICY, "vscroll-policy");
  signals[SIG_ACTIVATE] = g_signal_new ("activate", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 1, G_TYPE_INT);
  signals[SIG_SELECTION_CHANGED] = g_signal_new ("selection-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST,
                                                 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  gtk_widget_class_set_css_name (wc, "gal-grid");
  gtk_widget_class_set_accessible_role (wc, GTK_ACCESSIBLE_ROLE_GRID);
}

static void
gal_grid_init (GalGrid *self)
{
  gal_grid_layout_init (&self->layout);
  self->tiles = g_hash_table_new (NULL, NULL);
  self->by_path = g_hash_table_new (g_str_hash, g_str_equal);
  self->headers_on = g_hash_table_new (NULL, NULL);
  self->spare_tiles = g_ptr_array_new ();
  self->spare_headers = g_ptr_array_new ();
  self->selected = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  self->thumb_size = 256;
  self->focus_after_allocate = -1;
  self->today = gal_day_key (g_get_real_time () / G_USEC_PER_SEC);
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_focusable (GTK_WIDGET (self), FALSE);

  self->click = gtk_gesture_drag_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (self->click), GDK_BUTTON_PRIMARY);
  g_signal_connect (self->click, "drag-begin", G_CALLBACK (on_pressed), self);
  g_signal_connect (self->click, "drag-update", G_CALLBACK (on_moved), self);
  g_signal_connect (self->click, "drag-end", G_CALLBACK (on_released), self);
  g_signal_connect (self->click, "cancel", G_CALLBACK (on_click_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (self->click));
  self->long_press = gtk_gesture_long_press_new ();
  gtk_gesture_long_press_set_delay_factor (GTK_GESTURE_LONG_PRESS (self->long_press), 1.0);
  g_signal_connect (self->long_press, "pressed", G_CALLBACK (on_long_pressed), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (self->long_press));
  g_signal_connect_object (gal_thumbs_get_default (), "ready", G_CALLBACK (on_thumb_ready), self, 0);
}

GtkWidget *
gal_grid_new (void)
{
  return g_object_new (GAL_TYPE_GRID, NULL);
}

void
gal_grid_set_media (GalGrid *self, GPtrArray *media, gboolean headers)
{
  g_autofree char *anchor_path = NULL;
  double delta = 0;
  gboolean header = FALSE, at_top;
  int anchor = -1;

  /* the item at the top stays at the top, unless the grid is at its very top (new photos then show above) */
  at_top = offset (self) < 1;
  if (self->media && self->layout.lines->len && !at_top)
    {
      anchor_get (self, &anchor, &delta, &header);
      if (item (self, anchor))
        anchor_path = g_strdup (item (self, anchor)->path);
    }
  release_all (self);
  g_clear_pointer (&self->media, g_ptr_array_unref);
  g_clear_pointer (&self->days, g_free);
  self->media = media ? g_ptr_array_ref (media) : NULL;
  self->headers = headers;
  self->today = gal_day_key (g_get_real_time () / G_USEC_PER_SEC);
  if (self->media && self->media->len)
    {
      self->days = g_new (int, self->media->len);
      for (guint i = 0; i < self->media->len; i++)
        self->days[i] = gal_day_key (((GalMedia *) self->media->pdata[i])->taken);
    }
  /* a selected item that is gone is no longer selected (a pick's selection is the other grids' too: the window
   * keeps it) */
  if (!self->pick && g_hash_table_size (self->selected))
    {
      g_autoptr(GHashTable) present = g_hash_table_new (g_str_hash, g_str_equal);
      GHashTableIter iter;
      gpointer key;

      for (guint i = 0; self->media && i < self->media->len; i++)
        g_hash_table_add (present, ((GalMedia *) self->media->pdata[i])->path);
      g_hash_table_iter_init (&iter, self->selected);
      while (g_hash_table_iter_next (&iter, &key, NULL))
        if (!g_hash_table_contains (present, key))
          g_hash_table_iter_remove (&iter);
    }
  if (self->layout_width > 0)
    {
      build_layout (self, self->layout_width);
      configure_adjustment (self, gtk_widget_get_height (GTK_WIDGET (self)));
      anchor = -1;
      for (guint i = 0; anchor_path && self->media && i < self->media->len; i++)
        if (!g_strcmp0 (((GalMedia *) self->media->pdata[i])->path, anchor_path))
          anchor = i;
      if (anchor >= 0)
        anchor_restore (self, anchor, delta, header);
      else if (at_top && self->vadj)
        gtk_adjustment_set_value (self->vadj, 0);
    }
  else
    self->layout_dirty = TRUE;
  self->prefetch_from = self->prefetch_to = -1e9;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
  if (self->selecting)
    g_signal_emit (self, signals[SIG_SELECTION_CHANGED], 0);
}

GPtrArray *
gal_grid_get_media (GalGrid *self)
{
  return self->media;
}

void
gal_grid_set_target_size (GalGrid *self, double target)
{
  if (self->layout.target == target)
    return;
  self->layout.target = target;
  self->layout_dirty = self->layout_width > 0;
  if (self->layout_dirty)
    {
      /* keep the top item where it is: the next allocation rebuilds around it */
      int anchor = -1;
      double delta = 0;
      gboolean header = FALSE;

      anchor_get (self, &anchor, &delta, &header);
      build_layout (self, self->layout_width);
      configure_adjustment (self, gtk_widget_get_height (GTK_WIDGET (self)));
      anchor_restore (self, anchor, delta, header);
      release_all (self);
    }
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
gal_grid_set_bottom_space (GalGrid *self, double space)
{
  self->layout.bottom = space;
  self->layout_dirty = TRUE;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
update_tiles_selection (GalGrid *self, gboolean animate)
{
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, self->tiles);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      GalTile *tile = value;

      gal_tile_set_selected (tile, self->selecting, g_hash_table_contains (self->selected, tile->media->path),
                             animate);
    }
}

void
gal_grid_set_pick_selection (GalGrid *self, GHashTable *selected)
{
  g_return_if_fail (selected != NULL);
  g_hash_table_ref (selected);
  g_hash_table_unref (self->selected);
  self->selected = selected;
  self->pick = TRUE;
  self->selecting = TRUE;
  update_tiles_selection (self, FALSE);
}

void
gal_grid_set_selectable (GalGrid *self, gboolean selectable)
{
  self->unselectable = !selectable;
  if (!selectable)
    gal_grid_set_selection_mode (self, FALSE);
}

void
gal_grid_sync_selection (GalGrid *self)
{
  update_tiles_selection (self, FALSE);
}

void
gal_grid_set_selection_mode (GalGrid *self, gboolean selecting)
{
  if (self->pick || self->selecting == !!selecting)
    return;
  self->selecting = !!selecting;
  if (!selecting)
    g_hash_table_remove_all (self->selected);
  update_tiles_selection (self, TRUE);
  g_signal_emit (self, signals[SIG_SELECTION_CHANGED], 0);
}

gboolean
gal_grid_get_selection_mode (GalGrid *self)
{
  return self->selecting;
}

GPtrArray *
gal_grid_get_selected (GalGrid *self)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) gal_media_unref);

  for (guint i = 0; self->media && i < self->media->len; i++)
    if (g_hash_table_contains (self->selected, ((GalMedia *) self->media->pdata[i])->path))
      g_ptr_array_add (out, gal_media_ref (self->media->pdata[i]));
  return out;
}

guint
gal_grid_get_n_selected (GalGrid *self)
{
  return g_hash_table_size (self->selected);
}

void
gal_grid_select_all (GalGrid *self)
{
  for (guint i = 0; self->media && i < self->media->len; i++)
    g_hash_table_add (self->selected, g_strdup (((GalMedia *) self->media->pdata[i])->path));
  if (!self->selecting)
    self->selecting = TRUE;
  update_tiles_selection (self, TRUE);
  g_signal_emit (self, signals[SIG_SELECTION_CHANGED], 0);
}

void
gal_grid_set_selected (GalGrid *self, int index, gboolean selected)
{
  GalMedia *m = item (self, index);
  GalTile *tile;

  if (!m)
    return;
  if (selected)
    g_hash_table_add (self->selected, g_strdup (m->path));
  else
    g_hash_table_remove (self->selected, m->path);
  if ((tile = g_hash_table_lookup (self->tiles, GINT_TO_POINTER (index))))
    gal_tile_set_selected (tile, self->selecting, selected, TRUE);
  /* the last one unselected ends selecting, as the reference gallery does (not while picking) */
  if (self->selecting && !self->pick && !g_hash_table_size (self->selected))
    {
      self->selecting = FALSE;
      update_tiles_selection (self, TRUE);
    }
  g_signal_emit (self, signals[SIG_SELECTION_CHANGED], 0);
}

void
gal_grid_scroll_to_item (GalGrid *self, int index)
{
  double x, y, w, h, top, height;

  if (!self->vadj || !gal_grid_layout_item_rect (&self->layout, index, &x, &y, &w, &h))
    return;
  top = gtk_adjustment_get_value (self->vadj);
  height = gtk_adjustment_get_page_size (self->vadj);
  /* its day's header with it, when it is the first row of the day */
  if (y < top + (self->headers ? self->layout.header_height : 0))
    gtk_adjustment_set_value (self->vadj, MAX (0, y - (self->headers ? self->layout.header_height : 0)));
  else if (y + h > top + height)
    gtk_adjustment_set_value (self->vadj, y + h - height + self->layout.gap);
}

gboolean
gal_grid_get_item_bounds (GalGrid *self, int index, GtkWidget *widget, graphene_rect_t *bounds)
{
  GalTile *tile = g_hash_table_lookup (self->tiles, GINT_TO_POINTER (index));

  if (!tile || !gtk_widget_get_child_visible (GTK_WIDGET (tile)))
    return FALSE;
  return gtk_widget_compute_bounds (GTK_WIDGET (tile), widget, bounds);
}
