/* vg-tg-cells: see vg-tg-cells.h. The cells draw themselves (vg-draw.h), each in a VibeosPressable. */
#include "vg-tg-cells.h"

#include "vg-draw.h"
#include "vg-tg-icon.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef enum {
  CELL_TEXT,
  CELL_SETTING,
  CELL_CHECK,
  CELL_SESSION,
  CELL_RADIO,
  CELL_DETAIL,      /* TextDetailCell (18): the text over its label */
  CELL_ABOUT,       /* AboutLinkCell: a text of many lines over its label */
} CellKind;

#define TILE        28
#define TILE_RADIUS 10
#define ICON        24
#define SWITCH_W    37
#define SWITCH_H    20
#define SWITCH_END  22
#define CHECK_MS    200     /* Switch.checkAnimator */
#define CIRCLE      42
#define SECTION_R   16      /* setSections: the cards' corners */
#define FOLD_LINES  3       /* AboutLinkCell: firstThreeLinesLayout */
#define FOLD_MS     500     /* updateCollapse's spring (380, 20.17), most of the way there */
#define FOLD_FADE   24      /* gradient_left under "more" */

#define VG_TYPE_TG_CELL_VIEW (vg_tg_cell_view_get_type ())
G_DECLARE_FINAL_TYPE (VgTgCellView, vg_tg_cell_view, VG, TG_CELL_VIEW, GtkWidget)

struct _VgTgCellView {
  GtkWidget  parent_instance;
  CellKind   kind;
  char      *icon, *title, *subtitle, *value, *detail;
  guint32    tile_top, tile_bottom;      /* both 0: no tile */
  gboolean   circle;
  VgTgKey    circle_top, circle_bottom;
  int        title_key, value_key;       /* -1: the kind's own */
  gboolean   active;
  double     progress;                   /* the switch's or the radio's: 0 off, 1 on */
  VgTgAnim  *anim;
  GSettings *settings;
  char      *key;
  /* while drawing: right to left (Hebrew's), and the width the cell is drawn at */
  gboolean   rtl;
  int        drawn_w;
  /* an AboutLinkCell's fold: three lines and "more" until a tap opens it (0 folded, 1 open) */
  gboolean   foldable;
  double     open;
  VgTgAnim  *fold;
};

G_DEFINE_FINAL_TYPE (VgTgCellView, vg_tg_cell_view, GTK_TYPE_WIDGET)

static VgTgCellView *
view_of (GtkWidget *cell)
{
  return cell ? g_object_get_data (G_OBJECT (cell), "vg-tg-cell") : NULL;
}

static gboolean
has_tile (VgTgCellView *self)
{
  return self->tile_top != 0 || self->tile_bottom != 0;
}

static GdkRGBA
argb (guint32 c)
{
  return (GdkRGBA) { ((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f,
                     ((c >> 24) & 0xff) / 255.0f };
}

static GdkRGBA
mix (GdkRGBA a, GdkRGBA b, double t)
{
  return (GdkRGBA) { a.red + (b.red - a.red) * t, a.green + (b.green - a.green) * t, a.blue + (b.blue - a.blue) * t,
                     a.alpha + (b.alpha - a.alpha) * t };
}

/* where the text starts */
static double
text_x (VgTgCellView *self)
{
  switch (self->kind)
    {
    case CELL_TEXT:
      if (has_tile (self))
        return 65;
      if (self->icon)
        return 71;
      return self->subtitle ? 21 : 20;
    case CELL_SETTING:
      return self->icon ? 18 + TILE + 18 : 20;   /* the text 2 dp in without the icon */
    case CELL_CHECK:
      return 21;
    case CELL_SESSION:
      return 72;
    case CELL_DETAIL:
    case CELL_ABOUT:
      return 18;
    case CELL_RADIO:
    default:
      return 51;
    }
}

/* where the divider starts, -1 for none */
static double
divider_x (VgTgCellView *self)
{
  switch (self->kind)
    {
    case CELL_TEXT:
      return has_tile (self) ? 65 : self->icon ? 71 : 20;
    case CELL_CHECK:
      return 20;
    case CELL_SESSION:
      return 72;
    default:
      return -1;
    }
}

/* how wide the subtitle may be at `width`, for the kinds that wrap it */
static double
subtitle_width (VgTgCellView *self, int width)
{
  return self->kind == CELL_CHECK ? width - 21 - 70 : width - text_x (self) - 21;
}

/* whether `text` has a letter of a script, that sets the way it runs (not only digits, signs and spaces) */
static gboolean
has_letters (const char *text)
{
  for (const char *c = text; c && *c; c = g_utf8_next_char (c))
    {
      GUnicodeScript script = g_unichar_get_script (g_utf8_get_char (c));

      if (script != G_UNICODE_SCRIPT_COMMON && script != G_UNICODE_SCRIPT_INHERITED &&
          script != G_UNICODE_SCRIPT_UNKNOWN)
        return TRUE;
    }
  return FALSE;
}

static PangoLayout *
text_layout (GtkWidget *widget, double sp, const char *text, double width, gboolean wrap)
{
  PangoLayout *layout = vg_draw_layout (widget, sp, 400);

  /* right to left, a number ("+44 20 7946 0000") still reads left to right: a left-to-right mark first */
  if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL && text && *text && !has_letters (text))
    {
      g_autofree char *marked = g_strconcat ("\u200E", text, NULL);

      pango_layout_set_text (layout, marked, -1);
    }
  else
    pango_layout_set_text (layout, text ? text : "", -1);
  if (width > 0)
    {
      pango_layout_set_width (layout, (int) (width * PANGO_SCALE));
      if (wrap)
        pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
      else
        pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
    }
  return layout;
}

/* a subtitle in lines of its own (TextCheckCell's multiline value, TextDetailSettingsCell's multiline detail) */
static PangoLayout *
subtitle_layout (VgTgCellView *self, int width)
{
  return text_layout (GTK_WIDGET (self), 13, self->subtitle, MAX (1, subtitle_width (self, width)), TRUE);
}

/* AboutLinkCell's text: 16 sp (profile_aboutTextPaint) in lines between 18 dp margins */
static PangoLayout *
about_layout (VgTgCellView *self, int width)
{
  return text_layout (GTK_WIDGET (self), 16, self->title, MAX (1, width - 36), TRUE);
}

/* checkTextLayout's shouldExpand: four lines or more; where the third ends (from the text's top) */
static gboolean
folds (VgTgCellView *self, PangoLayout *layout, double *third_bottom)
{
  PangoLayoutIter *iter;
  PangoRectangle line;

  if (!self->foldable || pango_layout_get_line_count (layout) <= FOLD_LINES)
    return FALSE;
  iter = pango_layout_get_iter (layout);
  for (int i = 1; i < FOLD_LINES; i++)
    pango_layout_iter_next_line (iter);
  pango_layout_iter_get_line_extents (iter, NULL, &line);
  pango_layout_iter_free (iter);
  if (third_bottom)
    *third_bottom = (line.y + line.height) / (double) PANGO_SCALE;
  return TRUE;
}

static int
cell_height (VgTgCellView *self, int width)
{
  switch (self->kind)
    {
    case CELL_DETAIL:
      return 60;
    case CELL_ABOUT:
      {
        g_autoptr (PangoLayout) layout = about_layout (self, width);
        int h, full;
        double third;

        vg_draw_size (layout, NULL, &h);
        /* textHeight: the text and 16, 23 more for the label */
        full = h + 16 + (self->subtitle ? 23 : 0);
        if (!folds (self, layout, &third))
          return full;
        /* updateHeight: from the three lines (COLLAPSED_HEIGHT, 20 more for the label) to the whole text */
        {
          double folded = MIN (8 + third + 8 + (self->subtitle ? 20 : 0), full);

          return (int) round (folded + (full - folded) * self->open);
        }
      }
    case CELL_SETTING:
      return self->subtitle ? 60 : 50;
    case CELL_SESSION:
      return 70;
    case CELL_RADIO:
      return 50;
    case CELL_TEXT:
    case CELL_CHECK:
    default:
      if (!self->subtitle)
        return 50;
      {
        g_autoptr (PangoLayout) layout = subtitle_layout (self, width);
        int h;

        if (pango_layout_get_line_count (layout) <= 1)
          return 64;
        vg_draw_size (layout, NULL, &h);
        return 35 + h + 11;
      }
    }
}

static void
vg_tg_cell_view_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                         int *min_baseline, int *nat_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *min = *nat = 0;
  else
    *min = *nat = cell_height (VG_TG_CELL_VIEW (widget), for_size > 0 ? for_size : 336);
}

/* ---- drawing ---- */

/* SettingCell.Background: the 28 dp tile, its gradient down it, the rim in a dark theme */
static void
draw_tile (GtkSnapshot *snapshot, double x, double y, guint32 top, guint32 bottom)
{
  graphene_rect_t box = GRAPHENE_RECT_INIT (x, y, TILE, TILE);
  GskRoundedRect rect;
  GskColorStop stops[2] = { { 0, argb (top) }, { 1, argb (bottom) } };

  gsk_rounded_rect_init_from_rect (&rect, &box, TILE_RADIUS);
  gtk_snapshot_push_rounded_clip (snapshot, &rect);
  gtk_snapshot_append_linear_gradient (snapshot, &box, &GRAPHENE_POINT_INIT (x, y), &GRAPHENE_POINT_INIT (x, y + TILE),
                                       stops, 2);
  gtk_snapshot_pop (snapshot);
  if (vg_tg_dark ())
    {
      GskColorStop rim[3] = { { 0, argb (0x4dffffff) }, { 0.5f, argb (0x00ffffff) }, { 1, argb (0x1affffff) } };
      GskPathBuilder *builder = gsk_path_builder_new ();
      GskRoundedRect inset;
      GskPath *path;
      GskStroke *stroke = gsk_stroke_new (1);

      gsk_rounded_rect_init_from_rect (&inset, &GRAPHENE_RECT_INIT (x + 0.5f, y + 0.5f, TILE - 1, TILE - 1),
                                       TILE_RADIUS);
      gsk_path_builder_add_rounded_rect (builder, &inset);
      path = gsk_path_builder_free_to_path (builder);
      gtk_snapshot_push_stroke (snapshot, path, stroke);
      gtk_snapshot_append_linear_gradient (snapshot, &box, &GRAPHENE_POINT_INIT (x, y),
                                           &GRAPHENE_POINT_INIT (x, y + TILE), rim, 3);
      gtk_snapshot_pop (snapshot);
      gsk_path_unref (path);
      gsk_stroke_free (stroke);
    }
}

static void
draw_circle (GtkSnapshot *snapshot, double cx, double cy, double r, const GdkRGBA *color)
{
  GskRoundedRect rect;

  gsk_rounded_rect_init_from_rect (&rect, &GRAPHENE_RECT_INIT (cx - r, cy - r, 2 * r, 2 * r), r);
  gtk_snapshot_push_rounded_clip (snapshot, &rect);
  gtk_snapshot_append_color (snapshot, color, &rect.bounds);
  gtk_snapshot_pop (snapshot);
}

/* Switch.onDraw: the 31 x 14 track and the thumb's 10 dp ring in the track's colour, the 8 dp thumb in
 * windowBackgroundWhite over it */
static void
draw_switch (GtkSnapshot *snapshot, double x, double y, double place, double progress)
{
  GdkRGBA track = mix (vg_tg_color (VG_TG_SWITCH_TRACK), vg_tg_color (VG_TG_SWITCH_TRACK_CHECKED), progress);
  GdkRGBA thumb = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE);
  double tx = x + 3 + 7 + 17 * place, ty = y + SWITCH_H / 2.0;   /* place: the thumb along the track, 0 at its start */

  vg_draw_rect (snapshot, x + 3, y + 3, 31, 14, 7, &track);
  draw_circle (snapshot, tx, ty, 10, &track);
  draw_circle (snapshot, tx, ty, 8, &thumb);
}

/* RadioButton (20 dp): the ring of radius 9, 2 dp wide, and the 5 dp dot when chosen */
static void
draw_radio (GtkSnapshot *snapshot, double cx, double cy, double progress)
{
  GdkRGBA color = mix (vg_tg_color (VG_TG_DIALOG_RADIO_BACKGROUND), vg_tg_color (VG_TG_DIALOG_RADIO_BACKGROUND_CHECKED),
                       progress);
  GskPathBuilder *builder = gsk_path_builder_new ();
  GskPath *path;
  GskStroke *stroke = gsk_stroke_new (2);

  gsk_path_builder_add_circle (builder, &GRAPHENE_POINT_INIT (cx, cy), 9);
  path = gsk_path_builder_free_to_path (builder);
  gtk_snapshot_append_stroke (snapshot, path, stroke, &color);
  gsk_path_unref (path);
  gsk_stroke_free (stroke);
  if (progress > 0)
    draw_circle (snapshot, cx, cy, 5 * progress, &color);
}

/* whether another cell follows this one in its section */
static gboolean
followed (GtkWidget *widget)
{
  GtkWidget *cell = gtk_widget_get_parent (widget);

  for (GtkWidget *next = cell ? gtk_widget_get_next_sibling (cell) : NULL; next; next = gtk_widget_get_next_sibling (next))
    if (gtk_widget_get_visible (next))
      return view_of (next) != NULL;
  return FALSE;
}

static GdkRGBA
key_color (int key, VgTgKey fallback)
{
  return vg_tg_color (key >= 0 ? (VgTgKey) key : fallback);
}

/* Right to left, Telegram's cells are mirrored (LocaleController.isRTL): a box at x, `width` wide, where it is drawn */
static double
mx (VgTgCellView *self, double x, double width)
{
  return self->rtl ? self->drawn_w - x - width : x;
}

PangoAlignment
vg_tg_align_right (PangoLayout *layout)
{
  PangoDirection base = pango_context_get_base_dir (pango_layout_get_context (layout));
  PangoDirection own = pango_layout_line_get_resolved_direction (pango_layout_get_line_readonly (layout, 0));
  gboolean base_rtl = base == PANGO_DIRECTION_RTL || base == PANGO_DIRECTION_WEAK_RTL;

  /* a paragraph whose own direction is not the context's has LEFT and RIGHT swapped (pango_layout_set_auto_dir) */
  return pango_layout_get_auto_dir (layout) && (own == PANGO_DIRECTION_RTL) != base_rtl ? PANGO_ALIGN_LEFT
                                                                                         : PANGO_ALIGN_RIGHT;
}

/* right to left, a label's lines to the right whatever its text's own direction (gravity RIGHT): GtkLabel's start
 * alignment is the right only for a right to left paragraph */
static void
label_align (GtkWidget *label)
{
  GtkJustification justify = GTK_JUSTIFY_LEFT;

  if (gtk_widget_get_direction (label) == GTK_TEXT_DIR_RTL && *gtk_label_get_text (GTK_LABEL (label)))
    {
      PangoLayout *layout = gtk_label_get_layout (GTK_LABEL (label));

      if (pango_layout_line_get_resolved_direction (pango_layout_get_line_readonly (layout, 0)) != PANGO_DIRECTION_RTL)
        justify = GTK_JUSTIFY_RIGHT;
    }
  if (gtk_label_get_justify (GTK_LABEL (label)) != justify)
    gtk_label_set_justify (GTK_LABEL (label), justify);
}

static void
on_label_text (GtkWidget *label, GParamSpec *pspec, gpointer data)
{
  label_align (label);
}

static void
on_label_direction (GtkWidget *label, GtkTextDirection previous, gpointer data)
{
  label_align (label);
}

void
vg_tg_label_follow_rtl (GtkWidget *label)
{
  g_return_if_fail (GTK_IS_LABEL (label));
  g_signal_connect (label, "notify::label", G_CALLBACK (on_label_text), NULL);
  g_signal_connect (label, "direction-changed", G_CALLBACK (on_label_direction), NULL);
  label_align (label);
}

static void
draw_icon (GtkSnapshot *snapshot, VgTgCellView *self, const char *icon, double x, double y, double size,
           const GdkRGBA *color)
{
  if (icon)
    vg_tg_icon_snapshot (snapshot, GTK_WIDGET (self), icon, mx (self, x, size), y, size, color);
}

/* a text that starts at x (its line's start, as left to right): right to left, it ends at the mirrored x, its lines
 * set to the right (gravity RIGHT, whatever the text's own direction) */
static void
put_text (GtkSnapshot *snapshot, VgTgCellView *self, PangoLayout *layout, double x, double y, const GdkRGBA *color)
{
  PangoRectangle logical;
  double box;

  if (!self->rtl)
    {
      vg_draw_text (snapshot, layout, x, y, color);
      return;
    }
  box = pango_layout_get_width (layout) > 0 ? pango_layout_get_width (layout) / (double) PANGO_SCALE : -1;
  if (box > 0 && pango_layout_get_line_count (layout) > 1)
    {
      pango_layout_set_alignment (layout, vg_tg_align_right (layout));
      vg_draw_text (snapshot, layout, self->drawn_w - x - box, y, color);
      return;
    }
  pango_layout_get_pixel_extents (layout, NULL, &logical);
  vg_draw_text (snapshot, layout, self->drawn_w - x - logical.x - logical.width, y, color);
}

static void
vg_tg_cell_view_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgCellView *self = VG_TG_CELL_VIEW (widget);
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget), tw, th;
  double x = text_x (self), value_w = 0;
  GdkRGBA title_color = key_color (self->title_key, self->kind == CELL_RADIO ? VG_TG_DIALOG_TEXT_BLACK
                                                                              : VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
  GdkRGBA white = vg_tg_color (VG_TG_AVATAR_TEXT);
  g_autoptr (PangoLayout) value = NULL;
  g_autoptr (PangoLayout) title = NULL;
  g_autoptr (PangoLayout) sub = NULL;

  self->rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
  self->drawn_w = w;
  switch (self->kind)
    {
    case CELL_TEXT:
      {
        GdkRGBA icon_color = key_color (self->title_key, VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_ICON);

        if (self->value)
          {
            GdkRGBA c = key_color (self->value_key, VG_TG_WINDOW_BACKGROUND_WHITE_VALUE_TEXT);

            value = text_layout (widget, 16, self->value, MAX (1, w / 2.5), FALSE);
            vg_draw_size (value, &tw, &th);
            value_w = tw;
            put_text (snapshot, self, value, w - 14 - tw, (h - th) / 2.0, &c);
          }
        if (has_tile (self))
          {
            draw_tile (snapshot, mx (self, 18, TILE), (h - TILE) / 2.0, self->tile_top, self->tile_bottom);
            draw_icon (snapshot, self, self->icon, 20, (h - ICON) / 2.0, ICON, &white);
          }
        else if (self->subtitle)
          draw_icon (snapshot, self, self->icon, 34 - ICON / 2.0, 32 - ICON / 2.0, ICON, &icon_color);
        else
          draw_icon (snapshot, self, self->icon, 21, (h - ICON) / 2.0, ICON, &icon_color);
        title = text_layout (widget, 16, self->title, MAX (1, w - x - 20 - (value_w > 0 ? value_w + 8 : 0)), FALSE);
        vg_draw_size (title, &tw, &th);
        if (self->subtitle)
          {
            GdkRGBA c = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT2);

            put_text (snapshot, self, title, x, 10, &title_color);
            sub = subtitle_layout (self, w);
            put_text (snapshot, self, sub, x, 35, &c);
          }
        else
          put_text (snapshot, self, title, x, (h - th) / 2.0, &title_color);
        break;
      }

    case CELL_SETTING:
      {
        int sh = 0;
        double y;

        if (self->value)
          {
            GdkRGBA c = key_color (self->value_key, VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT);

            value = text_layout (widget, 16, self->value, MAX (1, w / 2.5), FALSE);
            vg_draw_size (value, &tw, &th);
            value_w = tw;
            put_text (snapshot, self, value, w - 20 - tw, (h - th) / 2.0, &c);
          }
        if (self->icon)
          {
            if (has_tile (self))
              draw_tile (snapshot, mx (self, 18, TILE), (h - TILE) / 2.0, self->tile_top, self->tile_bottom);
            draw_icon (snapshot, self, self->icon, 18 + (TILE - ICON) / 2.0, (h - ICON) / 2.0, ICON, &white);
          }
        title = text_layout (widget, 16, self->title, MAX (1, w - x - 20 - (value_w > 0 ? value_w + 20 : 0)), FALSE);
        vg_draw_size (title, &tw, &th);
        if (self->subtitle)
          {
            sub = text_layout (widget, 13, self->subtitle, MAX (1, w - x - 20 - (value_w > 0 ? value_w + 20 : 0)),
                               FALSE);
            vg_draw_size (sub, NULL, &sh);
          }
        y = (h - th - (sub ? 4 + sh : 0)) / 2.0;
        put_text (snapshot, self, title, x, y, &title_color);
        if (sub)
          {
            GdkRGBA c = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT);

            put_text (snapshot, self, sub, x, y + th + 4, &c);
          }
        break;
      }

    case CELL_CHECK:
      title = text_layout (widget, 16, self->title, MAX (1, w - x - 70), FALSE);
      vg_draw_size (title, &tw, &th);
      if (self->subtitle)
        {
          GdkRGBA c = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT2);

          put_text (snapshot, self, title, x, 10, &title_color);
          sub = subtitle_layout (self, w);
          put_text (snapshot, self, sub, x, 35, &c);
        }
      else
        put_text (snapshot, self, title, x, (h - th) / 2.0, &title_color);
      draw_switch (snapshot, mx (self, w - SWITCH_END - SWITCH_W, SWITCH_W), (h - SWITCH_H) / 2.0,
                   self->rtl ? 1 - self->progress : self->progress, self->progress);
      break;

    case CELL_SESSION:
      {
        GdkRGBA gray = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT3);

        if (self->circle)
          {
            GskRoundedRect rect;
            double cx = mx (self, 16, CIRCLE);
            graphene_rect_t box = GRAPHENE_RECT_INIT (cx, 9, CIRCLE, CIRCLE);
            GskColorStop stops[2] = { { 0, vg_tg_color (self->circle_top) }, { 1, vg_tg_color (self->circle_bottom) } };

            gsk_rounded_rect_init_from_rect (&rect, &box, CIRCLE / 2.0);
            gtk_snapshot_push_rounded_clip (snapshot, &rect);
            gtk_snapshot_append_linear_gradient (snapshot, &box, &GRAPHENE_POINT_INIT (cx, 9),
                                                 &GRAPHENE_POINT_INIT (cx, 9 + CIRCLE), stops, 2);
            gtk_snapshot_pop (snapshot);
            draw_icon (snapshot, self, self->icon, 16, 9, CIRCLE, &white);
          }
        if (self->value)
          {
            GdkRGBA c = key_color (self->value_key, VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT3);

            value = text_layout (widget, 12, self->value, MAX (1, w / 2.5), FALSE);
            vg_draw_size (value, &tw, &th);
            value_w = tw;
            put_text (snapshot, self, value, w - 15 - tw, 6.333 + 2, &c);
          }
        title = vg_draw_layout (widget, 15, 400);
        pango_layout_set_text (title, self->title ? self->title : "", -1);
        pango_layout_set_width (title, (int) (MAX (1, w - x - 15 - (value_w > 0 ? value_w + 10 : 0)) * PANGO_SCALE));
        pango_layout_set_ellipsize (title, PANGO_ELLIPSIZE_END);
        put_text (snapshot, self, title, x, 6.333, &title_color);
        if (self->subtitle)
          {
            sub = text_layout (widget, 13, self->subtitle, MAX (1, w - x - 21), FALSE);
            put_text (snapshot, self, sub, x, 28, &title_color);
          }
        if (self->detail)
          {
            g_autoptr (PangoLayout) detail = text_layout (widget, 13, self->detail, MAX (1, w - x - 21), FALSE);

            put_text (snapshot, self, detail, x, 46, &gray);
          }
        break;
      }

    case CELL_DETAIL:
      {
        GdkRGBA c = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT2);

        /* the text 8 dp down (its view at 6, 2 of padding), the label 13 sp at 32 */
        title = text_layout (widget, 16, self->title, MAX (1, w - 36), FALSE);
        put_text (snapshot, self, title, x, 8, &title_color);
        if (self->subtitle)
          {
            sub = text_layout (widget, 13, self->subtitle, MAX (1, w - 36), FALSE);
            put_text (snapshot, self, sub, x, 32, &c);
          }
        break;
      }

    case CELL_ABOUT:
      {
        GdkRGBA c = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT2);
        double third, bottom = h - (self->subtitle ? 23 : 8);

        title = about_layout (self, w);
        if (folds (self, title, &third) && self->open < 1)
          {
            GdkRGBA back = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE), clear = back, blue;
            g_autoptr (PangoLayout) more = vg_draw_layout (widget, 16, 400);
            double fade = 1 - self->open, mw, mh, mxl, text_bottom = MAX (8 + third, bottom), y0;
            int iw, ih;

            /* the text as far as the cell has opened, what comes in under the three lines fading out at the foot
             * (bottomShadow, (1 - t)^2) */
            gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 8, w, text_bottom - 8));
            put_text (snapshot, self, title, x, 8, &title_color);
            gtk_snapshot_pop (snapshot);
            clear.alpha = 0;
            back.alpha *= fade * fade;
            y0 = MAX (8 + third, text_bottom - 12);
            if (text_bottom - y0 > 0.5)
              gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (16, y0, w - 32, text_bottom - y0),
                                                   &GRAPHENE_POINT_INIT (0, text_bottom - 12),
                                                   &GRAPHENE_POINT_INIT (0, text_bottom),
                                                   (GskColorStop[]) { { 0, clear }, { 1, back } }, 2);
            /* "more" at the third line's end on the right, the text going out under the fade before it */
            pango_layout_set_text (more, _("more"), -1);
            vg_draw_size (more, &iw, &ih);
            mw = iw + 4;
            mh = ih;
            mxl = w - 18 - mw;
            back = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE);
            back.alpha *= fade;
            clear = back;
            clear.alpha = 0;
            gtk_snapshot_append_linear_gradient (snapshot,
                                                 &GRAPHENE_RECT_INIT (mxl - FOLD_FADE, 8 + third - mh, FOLD_FADE, mh),
                                                 &GRAPHENE_POINT_INIT (mxl - FOLD_FADE, 0),
                                                 &GRAPHENE_POINT_INIT (mxl, 0),
                                                 (GskColorStop[]) { { 0, clear }, { 1, back } }, 2);
            gtk_snapshot_append_color (snapshot, &back, &GRAPHENE_RECT_INIT (mxl, 8 + third - mh, mw + 18, mh));
            blue = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT);
            blue.alpha *= fade;
            vg_draw_text (snapshot, more, mxl + 2, 8 + third - mh, &blue);
          }
        else
          put_text (snapshot, self, title, x, 8, &title_color);
        if (self->subtitle)
          {
            /* the label's foot 10 dp over the cell's */
            sub = text_layout (widget, 13, self->subtitle, MAX (1, w - 36), FALSE);
            vg_draw_size (sub, NULL, &th);
            put_text (snapshot, self, sub, x, h - 10 - th, &c);
          }
        break;
      }

    case CELL_RADIO:
      draw_radio (snapshot, mx (self, 18, 22) + 11, h / 2.0, self->progress);
      title = text_layout (widget, 16, self->title, MAX (1, w - x - 21), FALSE);
      put_text (snapshot, self, title, x, 13, &title_color);
      break;
    }

  if (divider_x (self) >= 0 && followed (widget))
    {
      GdkRGBA c = vg_tg_color (VG_TG_DIVIDER);
      double px = 1.0 / MAX (1, gtk_widget_get_scale_factor (widget));

      vg_draw_rect (snapshot, self->rtl ? 0 : divider_x (self), h - px, w - divider_x (self), px, 0, &c);
    }
}

static void
vg_tg_cell_view_dispose (GObject *object)
{
  VgTgCellView *self = VG_TG_CELL_VIEW (object);

  g_clear_pointer (&self->anim, vg_tg_anim_free);
  g_clear_pointer (&self->fold, vg_tg_anim_free);
  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_object (&self->settings);
  G_OBJECT_CLASS (vg_tg_cell_view_parent_class)->dispose (object);
}

static void
vg_tg_cell_view_finalize (GObject *object)
{
  VgTgCellView *self = VG_TG_CELL_VIEW (object);

  g_free (self->icon);
  g_free (self->title);
  g_free (self->subtitle);
  g_free (self->value);
  g_free (self->detail);
  g_free (self->key);
  G_OBJECT_CLASS (vg_tg_cell_view_parent_class)->finalize (object);
}

static void
vg_tg_cell_view_class_init (VgTgCellViewClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_cell_view_dispose;
  G_OBJECT_CLASS (klass)->finalize = vg_tg_cell_view_finalize;
  widget_class->measure = vg_tg_cell_view_measure;
  widget_class->snapshot = vg_tg_cell_view_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-cell");
}

static void
vg_tg_cell_view_init (VgTgCellView *self)
{
  self->title_key = self->value_key = -1;
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

/* ---- the cells ---- */

static void
update_accessible (GtkWidget *cell)
{
  VgTgCellView *self = view_of (cell);
  g_autoptr (GString) description = g_string_new (NULL);

  for (const char **part = (const char *[]) { self->value, self->subtitle, self->detail, NULL }, **end = part + 3;
       part < end; part++)
    if (*part)
      g_string_append_printf (description, "%s%s", description->len ? ", " : "", *part);
  gtk_accessible_update_property (GTK_ACCESSIBLE (cell), GTK_ACCESSIBLE_PROPERTY_LABEL, self->title ? self->title : "",
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description->str, -1);
  if (self->kind == CELL_CHECK || self->kind == CELL_RADIO)
    gtk_accessible_update_state (GTK_ACCESSIBLE (cell), GTK_ACCESSIBLE_STATE_PRESSED,
                                 self->active ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
}

static GtkWidget *
cell_wrap (GtkWidget *section, VgTgCellView *self)
{
  GtkWidget *cell = vibeos_pressable_new (GTK_WIDGET (self));

  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (cell), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_widget_add_css_class (cell, "tg-cell");
  g_object_set_data (G_OBJECT (cell), "vg-tg-cell", self);
  if (section)
    {
      GtkWidget *last = gtk_widget_get_last_child (section);

      gtk_box_append (GTK_BOX (section), cell);
      /* the cell before it gets its divider */
      if (last)
        gtk_widget_queue_draw (view_of (last) ? GTK_WIDGET (view_of (last)) : last);
    }
  update_accessible (cell);
  return cell;
}

static VgTgCellView *
view_new (CellKind kind, const char *icon, const char *title, const char *subtitle)
{
  VgTgCellView *self = g_object_new (VG_TYPE_TG_CELL_VIEW, NULL);

  self->kind = kind;
  self->icon = g_strdup (icon);
  self->title = g_strdup (title);
  self->subtitle = subtitle && *subtitle ? g_strdup (subtitle) : NULL;
  return self;
}

GtkWidget *
vg_tg_cell_new (GtkWidget *section, const char *icon, const char *title)
{
  return cell_wrap (section, view_new (CELL_TEXT, icon, title, NULL));
}

GtkWidget *
vg_tg_setting_cell_new (GtkWidget *section, const char *icon, guint32 top, guint32 bottom, const char *title,
                        const char *subtitle)
{
  VgTgCellView *self = view_new (CELL_SETTING, icon, title, subtitle);

  self->tile_top = top;
  self->tile_bottom = bottom;
  return cell_wrap (section, self);
}

static void
on_progress (VgTgAnim *anim, double value, gpointer data)
{
  VgTgCellView *self = data;

  self->progress = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
set_active (VgTgCellView *self, gboolean active, gboolean animate)
{
  GtkWidget *cell = gtk_widget_get_parent (GTK_WIDGET (self));

  if (self->active == active && !(self->anim && vg_tg_anim_is_running (self->anim)))
    return;
  self->active = active;
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    {
      if (!self->anim)
        self->anim = vg_tg_anim_new (GTK_WIDGET (self), on_progress, self);
      vg_tg_anim_start (self->anim, self->progress, active ? 1 : 0, CHECK_MS, 0, VG_TG_EASE_BOTH);
    }
  else
    {
      if (self->anim)
        vg_tg_anim_stop (self->anim);
      self->progress = active ? 1 : 0;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
  if (cell)
    update_accessible (cell);
}

static void
on_setting_changed (GSettings *settings, const char *key, VgTgCellView *self)
{
  set_active (self, g_settings_get_boolean (settings, key), TRUE);
}

static void
on_check_clicked (GtkWidget *cell, VgTgCellView *self)
{
  set_active (self, !self->active, TRUE);
  if (self->settings && g_settings_get_boolean (self->settings, self->key) != self->active)
    g_settings_set_boolean (self->settings, self->key, self->active);
}

GtkWidget *
vg_tg_check_cell_new (GtkWidget *section, const char *title, const char *subtitle, GSettings *settings,
                      const char *key)
{
  VgTgCellView *self = view_new (CELL_CHECK, NULL, title, subtitle);
  GtkWidget *cell = cell_wrap (section, self);

  if (settings && key)
    {
      g_autofree char *signal = g_strconcat ("changed::", key, NULL);

      self->settings = g_object_ref (settings);
      self->key = g_strdup (key);
      set_active (self, g_settings_get_boolean (settings, key), FALSE);
      g_signal_connect (settings, signal, G_CALLBACK (on_setting_changed), self);
    }
  g_signal_connect (cell, "clicked", G_CALLBACK (on_check_clicked), self);
  return cell;
}

GtkWidget *
vg_tg_detail_cell_new (GtkWidget *section, const char *text, const char *label)
{
  return cell_wrap (section, view_new (CELL_DETAIL, NULL, text, label));
}

GtkWidget *
vg_tg_about_cell_new (GtkWidget *section, const char *text, const char *label)
{
  return cell_wrap (section, view_new (CELL_ABOUT, NULL, text, label));
}

void
vg_tg_about_cell_set_foldable (GtkWidget *cell, gboolean foldable)
{
  VgTgCellView *self = view_of (cell);

  g_return_if_fail (self && self->kind == CELL_ABOUT);
  if (self->foldable == foldable)
    return;
  self->foldable = foldable;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
on_fold (VgTgAnim *anim, double value, gpointer data)
{
  VgTgCellView *self = data;

  self->open = value;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

gboolean
vg_tg_about_cell_open (GtkWidget *cell)
{
  VgTgCellView *self = view_of (cell);
  int width;
  g_autoptr (PangoLayout) layout = NULL;

  g_return_val_if_fail (self && self->kind == CELL_ABOUT, FALSE);
  width = gtk_widget_get_width (GTK_WIDGET (self));
  layout = about_layout (self, width > 0 ? width : 360);
  /* onClick: only a folded one, once */
  if (self->open > 0 || !folds (self, layout, NULL))
    return FALSE;
  if (!self->fold)
    self->fold = vg_tg_anim_new (GTK_WIDGET (self), on_fold, self);
  vg_tg_anim_start (self->fold, 0, 1, FOLD_MS, 0, VG_TG_EASE_OUT_QUINT);
  return TRUE;
}

gboolean
vg_tg_about_cell_is_folded (GtkWidget *cell)
{
  VgTgCellView *self = view_of (cell);
  int width;
  g_autoptr (PangoLayout) layout = NULL;

  g_return_val_if_fail (self && self->kind == CELL_ABOUT, FALSE);
  width = gtk_widget_get_width (GTK_WIDGET (self));
  layout = about_layout (self, width > 0 ? width : 360);
  return self->open < 1 && folds (self, layout, NULL);
}

GtkWidget *
vg_tg_session_cell_new (GtkWidget *section)
{
  return cell_wrap (section, view_new (CELL_SESSION, NULL, NULL, NULL));
}

static void
set_text (char **field, const char *text, GtkWidget *cell, gboolean resize)
{
  VgTgCellView *self = view_of (cell);
  const char *now = text && *text ? text : NULL;

  if (g_strcmp0 (*field, now) == 0)
    return;
  g_free (*field);
  *field = g_strdup (now);
  update_accessible (cell);
  if (resize)
    gtk_widget_queue_resize (GTK_WIDGET (self));
  else
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_tg_cell_set_title (GtkWidget *cell, const char *title)
{
  g_return_if_fail (view_of (cell));
  /* an AboutLinkCell's text sets its height */
  set_text (&view_of (cell)->title, title, cell, view_of (cell)->kind == CELL_ABOUT);
}

const char *
vg_tg_cell_get_title (GtkWidget *cell)
{
  return view_of (cell) ? view_of (cell)->title : NULL;
}

void
vg_tg_cell_set_subtitle (GtkWidget *cell, const char *subtitle)
{
  g_return_if_fail (view_of (cell));
  set_text (&view_of (cell)->subtitle, subtitle, cell, TRUE);
}

void
vg_tg_cell_set_value (GtkWidget *cell, const char *value)
{
  g_return_if_fail (view_of (cell));
  set_text (&view_of (cell)->value, value, cell, FALSE);
}

const char *
vg_tg_cell_get_value (GtkWidget *cell)
{
  return view_of (cell) ? view_of (cell)->value : NULL;
}

void
vg_tg_cell_set_detail (GtkWidget *cell, const char *detail)
{
  g_return_if_fail (view_of (cell));
  set_text (&view_of (cell)->detail, detail, cell, FALSE);
}

void
vg_tg_cell_set_color (GtkWidget *cell, VgTgKey key)
{
  g_return_if_fail (view_of (cell));
  view_of (cell)->title_key = key;
  gtk_widget_queue_draw (GTK_WIDGET (view_of (cell)));
}

void
vg_tg_cell_set_value_color (GtkWidget *cell, VgTgKey key)
{
  g_return_if_fail (view_of (cell));
  view_of (cell)->value_key = key;
  gtk_widget_queue_draw (GTK_WIDGET (view_of (cell)));
}

void
vg_tg_cell_set_tile (GtkWidget *cell, guint32 top, guint32 bottom)
{
  VgTgCellView *self = view_of (cell);

  g_return_if_fail (self);
  self->tile_top = top;
  self->tile_bottom = bottom;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_tg_cell_set_circle (GtkWidget *cell, const char *icon, VgTgKey top, VgTgKey bottom)
{
  VgTgCellView *self = view_of (cell);

  g_return_if_fail (self);
  g_free (self->icon);
  self->icon = g_strdup (icon);
  self->circle = TRUE;
  self->circle_top = top;
  self->circle_bottom = bottom;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
vg_tg_cell_get_active (GtkWidget *cell)
{
  return view_of (cell) && view_of (cell)->active;
}

void
vg_tg_cell_set_active (GtkWidget *cell, gboolean active, gboolean animate)
{
  g_return_if_fail (view_of (cell));
  set_active (view_of (cell), active, animate);
}

/* ---- the list ---- */

GtkWidget *
vg_tg_list_new (GtkWidget **column)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (*column, "tg-list");
  gtk_widget_add_css_class (scroll, "tg-list-view");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), *column);
  gtk_widget_set_vexpand (scroll, TRUE);
  return scroll;
}

GtkWidget *
vg_tg_section_new (GtkWidget *column)
{
  GtkWidget *section = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (section, "tg-section");
  gtk_widget_set_overflow (section, GTK_OVERFLOW_HIDDEN);
  gtk_box_append (GTK_BOX (column), section);
  return section;
}

/* RecyclerListView.getClipBackground: the section's corners at its ends, none where a row is next to it */
void
vg_tg_cell_get_corners (GtkWidget *cell, double *top, double *bottom)
{
  GtkWidget *w;

  *top = *bottom = SECTION_R;
  for (w = gtk_widget_get_prev_sibling (cell); w && !gtk_widget_get_visible (w); w = gtk_widget_get_prev_sibling (w))
    ;
  if (w)
    *top = 0;
  for (w = gtk_widget_get_next_sibling (cell); w && !gtk_widget_get_visible (w); w = gtk_widget_get_next_sibling (w))
    ;
  if (w)
    *bottom = 0;
}

GtkWidget *
vg_tg_shadow_new (GtkWidget *column, const char *text)
{
  GtkWidget *shadow;

  if (text)
    {
      shadow = gtk_label_new (text);
      gtk_label_set_wrap (GTK_LABEL (shadow), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (shadow), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_xalign (GTK_LABEL (shadow), 0);
      gtk_widget_add_css_class (shadow, "tg-info-cell");
      vg_tg_label_follow_rtl (shadow);
    }
  else
    {
      shadow = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      gtk_widget_add_css_class (shadow, "tg-shadow");
    }
  gtk_box_append (GTK_BOX (column), shadow);
  return shadow;
}

GtkWidget *
vg_tg_header_new (GtkWidget *section, const char *text)
{
  GtkWidget *label = g_object_new (GTK_TYPE_LABEL, "label", text, "accessible-role", GTK_ACCESSIBLE_ROLE_HEADING, NULL);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (label, "tg-header-cell");
  vg_tg_label_follow_rtl (label);
  gtk_accessible_update_property (GTK_ACCESSIBLE (label), GTK_ACCESSIBLE_PROPERTY_LEVEL, 2, -1);
  gtk_box_append (GTK_BOX (section), label);
  return label;
}

/* ---- the single choice alert ---- */

typedef struct {
  VibeosDialog *dialog;
  GPtrArray    *cells;
  VgTgPicked    picked;
  gpointer      data;
  gboolean      done;
} Choice;

static void
on_choice_clicked (GtkWidget *cell, Choice *c)
{
  guint index = 0;

  if (c->done)
    return;
  c->done = TRUE;
  for (guint i = 0; i < c->cells->len; i++)
    {
      set_active (view_of (c->cells->pdata[i]), c->cells->pdata[i] == cell, TRUE);
      if (c->cells->pdata[i] == cell)
        index = i;
    }
  if (c->picked)
    c->picked (index, c->data);
  vibeos_dialog_respond (c->dialog, VIBEOS_RESPONSE_CANCEL);
}

static void
choice_free (gpointer data)
{
  Choice *c = data;

  g_ptr_array_unref (c->cells);
  g_free (c);
}

GtkWidget *
vg_tg_choice_new (GtkWidget *from, const char *title, const char *const *labels, guint selected, VgTgPicked picked,
                  gpointer data)
{
  Choice *c = g_new0 (Choice, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  c->dialog = vibeos_dialog_new (title);
  c->cells = g_ptr_array_new ();
  c->picked = picked;
  c->data = data;
  gtk_widget_add_css_class (GTK_WIDGET (c->dialog), "tg-choice");
  gtk_widget_add_css_class (box, "tg-choice-list");
  for (guint i = 0; labels[i]; i++)
    {
      VgTgCellView *self = view_new (CELL_RADIO, NULL, labels[i], NULL);
      GtkWidget *cell = cell_wrap (box, self);

      set_active (self, i == selected, FALSE);
      g_signal_connect (cell, "clicked", G_CALLBACK (on_choice_clicked), c);
      g_ptr_array_add (c->cells, cell);
    }
  vibeos_dialog_set_content (c->dialog, box);
  vibeos_dialog_add_button (c->dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  g_object_set_data_full (G_OBJECT (c->dialog), "vg-tg-choice", c, choice_free);
  vibeos_dialog_present (c->dialog, from);
  return GTK_WIDGET (c->dialog);
}

gboolean
vg_tg_choice_pick (GtkWidget *window, guint index)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = overlay ? gtk_widget_get_last_child (GTK_WIDGET (overlay)) : NULL; child;
       child = gtk_widget_get_prev_sibling (child))
    {
      Choice *c = g_object_get_data (G_OBJECT (child), "vg-tg-choice");

      if (c && !c->done && index < c->cells->len)
        {
          on_choice_clicked (c->cells->pdata[index], c);
          return TRUE;
        }
    }
  return FALSE;
}
