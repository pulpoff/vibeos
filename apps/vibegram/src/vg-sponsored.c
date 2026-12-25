/* vg-sponsored: see vg-sponsored.h. The sizes are ChatMessageCell's for a sponsored message (A2 §15), in dp. */
#include "vg-sponsored.h"

#include "vg-app.h"
#include "vg-bubble.h"
#include "vg-draw.h"
#include "vg-json.h"
#include "vg-tg-icon.h"
#include "vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>

#define CELL_TOP     3        /* the bubble in its cell, as a run's only bubble */
#define CELL_BOTTOM  4
#define MAX_W        270      /* min (W - 50, 270) */
#define SIDE_ROOM    50
#define CARD_X       9        /* the card in the body */
#define CARD_R       9
#define CARD_Y       8
#define CARD_RADIUS  8        /* floor (bubbleRadius / 2) */
#define BAR          3
#define IN_X         10       /* the card's text from its left, past the bar */
#define IN_R         10
#define IN_TOP       7
#define MEDIA_GAP    6
#define MEDIA_RADIUS 4
#define LINES        6        /* the ad's text, at most */
#define TEXT_GAP     8        /* the text to the button's line */
#define BUTTON_H     42
#define BUTTON_MIN   75       /* the bubble at least the button's text + 10 + 24 + 10 + 31 */
#define PILL_PAD_X   6        /* "what's this?": its text in a pill */
#define PILL_PAD_Y   2
#define PILL_GAP     6        /* the pill after the label */
#define SIDE_GAP     8        /* ✕ and ⋯: their pill beside the body */
#define SIDE_W       32
#define SIDE_TOP     6
#define CLOSE_ICON   15.6     /* msg_voiceclose at 0.65 */
#define MORE_ICON    24

typedef struct {
  int    width;               /* laid out for; 0: not */
  double bx, by, bw, bh;      /* the body */
  double cx, cy, cw, ch;      /* the card, in the widget */
  double media_y, media_h;    /* in the card */
  double label_y, title_y, text_y, line_y;
  double pill_x, pill_w, pill_h;
  double height;
} Geo;

struct _VgSponsored {
  GtkWidget    parent;
  gint64       id;
  char        *url, *title, *text, *button, *info, *additional, *label;
  gboolean     can_report, recommended;
  int          accent;
  GdkTexture  *picture;
  PangoLayout *label_l, *what_l, *title_l, *text_l, *button_l;
  guint        fonts;          /* the text sizes the layouts are for (VgApp's text_layouts) */
  Geo          geo;
  enum { PRESS_NONE, PRESS_CARD, PRESS_MEDIA, PRESS_ABOUT, PRESS_CLOSE, PRESS_MORE } pressed;
};

enum { SIG_OPEN, SIG_MENU, SIG_ABOUT, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (VgSponsored, vg_sponsored, GTK_TYPE_WIDGET)

static GdkRGBA
accent (VgSponsored *self)
{
  return vg_tg_color (vg_tg_name_key (self->accent));
}

static PangoLayout *
text_layout (VgSponsored *self, double sp, int weight, int lines)
{
  PangoLayout *layout = vg_draw_layout (GTK_WIDGET (self), sp, weight);

  pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_height (layout, -lines);
  return layout;
}

static void
ensure_layouts (VgSponsored *self)
{
  if (self->label_l && self->fonts == vg_app ()->text_layouts)
    return;
  /* made again for the font settings in effect (Font size, Bold text) */
  g_clear_object (&self->label_l);
  g_clear_object (&self->what_l);
  g_clear_object (&self->title_l);
  g_clear_object (&self->text_l);
  g_clear_object (&self->button_l);
  self->fonts = vg_app ()->text_layouts;
  self->geo.width = 0;
  self->label_l = text_layout (self, 14, 500, 1);
  pango_layout_set_text (self->label_l, self->label, -1);
  self->what_l = text_layout (self, 12, 400, 1);
  pango_layout_set_text (self->what_l, _("what's this?"), -1);
  self->title_l = text_layout (self, 14, 500, 2);
  pango_layout_set_text (self->title_l, self->title, -1);
  self->text_l = text_layout (self, 14, 400, LINES);
  pango_layout_set_text (self->text_l, self->text, -1);
  self->button_l = text_layout (self, 13, 500, 1);
  pango_layout_set_alignment (self->button_l, PANGO_ALIGN_CENTER);
  pango_layout_set_text (self->button_l, self->button, -1);
}

static int
layout_height (PangoLayout *layout, double width)
{
  int w, h;

  pango_layout_set_width (layout, (int) (width * PANGO_SCALE));
  vg_draw_size (layout, &w, &h);
  return h;
}

static void
lay_out (VgSponsored *self, int width)
{
  Geo *g = &self->geo;
  double inner, y;
  int bw_text, h;

  ensure_layouts (self);
  if (g->width == width)
    return;
  g->width = width;
  pango_layout_set_width (self->button_l, -1);
  vg_draw_size (self->button_l, &bw_text, &h);
  g->bw = MAX (MIN (width - SIDE_ROOM, MAX_W), MIN (bw_text + BUTTON_MIN, width - VG_BUBBLE_SIDE * 2));
  g->bx = VG_BUBBLE_SIDE;
  g->by = CELL_TOP;
  g->cx = g->bx + CARD_X;
  g->cy = g->by + CARD_Y;
  g->cw = g->bw - CARD_X - CARD_R;
  inner = g->cw - IN_X - IN_R;
  y = IN_TOP;
  g->media_y = y;
  g->media_h = 0;
  if (self->picture)
    {
      double mw = g->cw - 17, ratio = (double) gdk_texture_get_height (self->picture) /
                                      MAX (1, gdk_texture_get_width (self->picture));

      g->media_h = round (mw * CLAMP (ratio, 0.5, 1.25));
      y += g->media_h + MEDIA_GAP;
    }
  g->label_y = y;
  y += layout_height (self->label_l, inner);
  if (self->can_report)
    {
      int ww, wh, lw, lh;

      pango_layout_set_width (self->what_l, -1);
      vg_draw_size (self->what_l, &ww, &wh);
      pango_layout_set_width (self->label_l, -1);
      vg_draw_size (self->label_l, &lw, &lh);
      g->pill_x = IN_X + lw + PILL_GAP;
      g->pill_w = ww + 2 * PILL_PAD_X;
      g->pill_h = wh + 2 * PILL_PAD_Y;
      pango_layout_set_width (self->label_l, (int) (inner * PANGO_SCALE));
    }
  g->title_y = y;
  if (*self->title)
    y += layout_height (self->title_l, inner);
  g->text_y = y;
  if (*self->text)
    y += layout_height (self->text_l, inner);
  y += TEXT_GAP;
  g->line_y = y;
  pango_layout_set_width (self->button_l, (int) (inner * PANGO_SCALE));
  y += BUTTON_H;
  g->ch = y;
  g->bh = CARD_Y + g->ch + CARD_Y;
  g->height = CELL_TOP + g->bh + CELL_BOTTOM;
}

static void
vg_sponsored_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  VgSponsored *self = VG_SPONSORED (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = 0;
      *natural = MAX_W + SIDE_ROOM;
      return;
    }
  lay_out (self, for_size > 0 ? for_size : MAX_W + SIDE_ROOM);
  *minimum = *natural = (int) ceil (self->geo.height);
}

static void
vg_sponsored_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  lay_out (VG_SPONSORED (widget), width);
}

static void
side_rects (VgSponsored *self, graphene_rect_t *close, graphene_rect_t *more)
{
  Geo *g = &self->geo;
  double x = g->bx + g->bw + SIDE_GAP, y = g->by + SIDE_TOP;

  if (close)
    graphene_rect_init (close, x, y, SIDE_W, SIDE_W);
  if (more)
    graphene_rect_init (more, x, y + SIDE_W, SIDE_W, self->can_report ? SIDE_W : 0);
}

static void
vg_sponsored_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgSponsored *self = VG_SPONSORED (widget);
  Geo *g = &self->geo;
  GdkRGBA color = accent (self), fill = color, line = color, text = vg_tg_color (VG_TG_CHAT_MESSAGE_TEXT_IN);
  GdkRGBA service = vg_tg_color (VG_TG_CHAT_SERVICE_BACKGROUND), icon = vg_tg_color (VG_TG_CHAT_SERVICE_ICON);
  double inner = g->cw - IN_X - IN_R;
  GskRoundedRect card;
  graphene_rect_t close, more;

  lay_out (self, gtk_widget_get_width (widget));
  /* the body, as a run's only incoming bubble */
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (g->bx, g->by));
  vg_bubble_draw_body (snapshot, widget, g->bw, g->bh, FALSE, TRUE,
                       self->pressed == PRESS_CARD || self->pressed == PRESS_MEDIA);
  gtk_snapshot_restore (snapshot);

  /* the card: its fill and its bar, the bar cut by the card's corners (ReplyMessageLine) */
  gsk_rounded_rect_init_from_rect (&card, &GRAPHENE_RECT_INIT (g->cx, g->cy, g->cw, g->ch), CARD_RADIUS);
  gtk_snapshot_push_rounded_clip (snapshot, &card);
  fill.alpha *= 0.10f;
  gtk_snapshot_append_color (snapshot, &fill, &card.bounds);
  gtk_snapshot_append_color (snapshot, &color, &GRAPHENE_RECT_INIT (g->cx, g->cy, BAR, g->ch));
  gtk_snapshot_pop (snapshot);

  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (g->cx, g->cy));
  if (self->picture)
    vg_draw_picture (snapshot, self->picture, IN_X, g->media_y, g->cw - 17, g->media_h, MEDIA_RADIUS);
  vg_draw_text (snapshot, self->label_l, IN_X, g->label_y, &color);
  if (self->can_report)
    {
      int lw, lh;
      double py;
      GdkRGBA pill = color;

      vg_draw_size (self->label_l, &lw, &lh);
      py = g->label_y + (lh - g->pill_h) / 2;
      pill.alpha *= self->pressed == PRESS_ABOUT ? 0.22f : 0.11f;
      vg_draw_rect (snapshot, g->pill_x, py, g->pill_w, g->pill_h, g->pill_h / 2, &pill);
      vg_draw_text (snapshot, self->what_l, g->pill_x + PILL_PAD_X, py + PILL_PAD_Y, &color);
    }
  if (*self->title)
    {
      pango_layout_set_width (self->title_l, (int) (inner * PANGO_SCALE));
      vg_draw_text (snapshot, self->title_l, IN_X, g->title_y, &text);
    }
  if (*self->text)
    {
      pango_layout_set_width (self->text_l, (int) (inner * PANGO_SCALE));
      vg_draw_text (snapshot, self->text_l, IN_X, g->text_y, &text);
    }
  /* the button: a 0.66 dp line over it, its text centred */
  line.alpha *= 0.2f;
  gtk_snapshot_append_color (snapshot, &line, &GRAPHENE_RECT_INIT (IN_X, g->line_y, inner, 0.66));
  {
    int bw, bh;

    vg_draw_size (self->button_l, &bw, &bh);
    vg_draw_text (snapshot, self->button_l, IN_X, g->line_y + (BUTTON_H - bh) / 2.0, &color);
  }
  gtk_snapshot_restore (snapshot);

  /* ✕ and ⋯ beside the body, on the service colour */
  side_rects (self, &close, &more);
  {
    double h = close.size.height + more.size.height;
    GdkRGBA pressed = icon;

    vg_draw_rect (snapshot, close.origin.x, close.origin.y, SIDE_W, h, SIDE_W / 2.0, &service);
    pressed.alpha *= 0.15f;
    if (self->pressed == PRESS_CLOSE)
      vg_draw_rect (snapshot, close.origin.x, close.origin.y, SIDE_W, SIDE_W, SIDE_W / 2.0, &pressed);
    if (self->pressed == PRESS_MORE)
      vg_draw_rect (snapshot, more.origin.x, more.origin.y, SIDE_W, SIDE_W, SIDE_W / 2.0, &pressed);
    vg_tg_icon_snapshot (snapshot, widget, "msg_voiceclose", close.origin.x + (SIDE_W - CLOSE_ICON) / 2,
                         close.origin.y + (SIDE_W - CLOSE_ICON) / 2, CLOSE_ICON, &icon);
    if (self->can_report)
      vg_tg_icon_snapshot (snapshot, widget, "media_more", more.origin.x + (SIDE_W - MORE_ICON) / 2,
                           more.origin.y + (SIDE_W - MORE_ICON) / 2, MORE_ICON, &icon);
  }
}

/* what is under (x, y) */
static int
hit (VgSponsored *self, double x, double y)
{
  Geo *g = &self->geo;
  graphene_rect_t close, more;
  graphene_point_t p = GRAPHENE_POINT_INIT (x, y);

  side_rects (self, &close, &more);
  if (graphene_rect_contains_point (&close, &p))
    return PRESS_CLOSE;
  if (self->can_report && graphene_rect_contains_point (&more, &p))
    return PRESS_MORE;
  if (x < g->bx || x > g->bx + g->bw || y < g->by || y > g->by + g->bh)
    return PRESS_NONE;
  if (self->can_report)
    {
      int lw, lh;
      double py;

      vg_draw_size (self->label_l, &lw, &lh);
      py = g->cy + g->label_y + (lh - g->pill_h) / 2;
      if (x >= g->cx + g->pill_x - 4 && x <= g->cx + g->pill_x + g->pill_w + 4 && y >= py - 6 &&
          y <= py + g->pill_h + 6)
        return PRESS_ABOUT;
    }
  if (self->picture && x >= g->cx + IN_X && x <= g->cx + g->cw - 7 && y >= g->cy + g->media_y &&
      y <= g->cy + g->media_y + g->media_h)
    return PRESS_MEDIA;
  return PRESS_CARD;
}

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgSponsored *self)
{
  self->pressed = hit (self, x, y);
  if (self->pressed == PRESS_NONE)
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_released (GtkGestureClick *gesture, int n, double x, double y, VgSponsored *self)
{
  int was = self->pressed;

  self->pressed = PRESS_NONE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (hit (self, x, y) != was)
    return;
  switch (was)
    {
    case PRESS_CARD:
    case PRESS_MEDIA:
      g_signal_emit (self, signals[SIG_OPEN], 0, was == PRESS_MEDIA);
      break;
    case PRESS_ABOUT:
      g_signal_emit (self, signals[SIG_ABOUT], 0);
      break;
    case PRESS_CLOSE:
    case PRESS_MORE:
      /* ✕ hides ads only for Premium, which VibeGram does not have: it opens ⋯'s menu (D2) */
      g_signal_emit (self, signals[SIG_MENU], 0);
      break;
    default:
      break;
    }
}

static void
on_stopped (GtkGestureClick *gesture, VgSponsored *self)
{
  self->pressed = PRESS_NONE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, VgSponsored *self)
{
  if (hit (self, x, y) == PRESS_NONE)
    return;
  self->pressed = PRESS_NONE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  g_signal_emit (self, signals[SIG_MENU], 0);
}

static gboolean
vg_sponsored_contains (GtkWidget *widget, double x, double y)
{
  return hit (VG_SPONSORED (widget), x, y) != PRESS_NONE;
}

static void
vg_sponsored_dispose (GObject *object)
{
  VgSponsored *self = VG_SPONSORED (object);

  g_clear_object (&self->picture);
  g_clear_object (&self->label_l);
  g_clear_object (&self->what_l);
  g_clear_object (&self->title_l);
  g_clear_object (&self->text_l);
  g_clear_object (&self->button_l);
  G_OBJECT_CLASS (vg_sponsored_parent_class)->dispose (object);
}

static void
vg_sponsored_finalize (GObject *object)
{
  VgSponsored *self = VG_SPONSORED (object);

  g_free (self->url);
  g_free (self->title);
  g_free (self->text);
  g_free (self->button);
  g_free (self->info);
  g_free (self->additional);
  g_free (self->label);
  G_OBJECT_CLASS (vg_sponsored_parent_class)->finalize (object);
}

static void
vg_sponsored_class_init (VgSponsoredClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = vg_sponsored_dispose;
  object_class->finalize = vg_sponsored_finalize;
  widget_class->measure = vg_sponsored_measure;
  widget_class->size_allocate = vg_sponsored_size_allocate;
  widget_class->snapshot = vg_sponsored_snapshot;
  widget_class->contains = vg_sponsored_contains;
  gtk_widget_class_set_css_name (widget_class, "vg-sponsored");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_BUTTON);
  signals[SIG_OPEN] = g_signal_new ("open", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
  signals[SIG_MENU] = g_signal_new ("menu", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 0);
  signals[SIG_ABOUT] = g_signal_new ("about", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 0);
}

static void
vg_sponsored_init (VgSponsored *self)
{
  GtkGesture *click = gtk_gesture_click_new (), *press = gtk_gesture_long_press_new ();

  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect (click, "stopped", G_CALLBACK (on_stopped), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect (press, "pressed", G_CALLBACK (on_long_press), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (press));
  /* one of them has the touch: a long press is no click */
  gtk_gesture_group (press, click);
}

/* the content's text: a text ad's, or a photo's or video's caption */
static char *
content_text (JsonObject *content)
{
  JsonObject *text = vg_json_object (content, "text");

  if (!text)
    text = vg_json_object (content, "caption");
  return g_strdup (text ? vg_json_string (text, "text") : "");
}

GtkWidget *
vg_sponsored_new (JsonObject *message, GdkTexture *picture)
{
  VgSponsored *self = g_object_new (VG_TYPE_SPONSORED, NULL);
  JsonObject *sponsor = vg_json_object (message, "sponsor");
  g_autofree char *described = NULL;

  self->id = vg_json_int (message, "message_id");
  self->can_report = vg_json_bool (message, "can_be_reported");
  self->recommended = vg_json_bool (message, "is_recommended");
  self->accent = (int) vg_json_int (message, "accent_color_id");
  self->title = g_strdup (vg_json_string (message, "title"));
  self->button = g_strdup (vg_json_string (message, "button_text"));
  self->additional = g_strdup (vg_json_string (message, "additional_info"));
  self->url = g_strdup (sponsor ? vg_json_string (sponsor, "url") : "");
  self->info = g_strdup (sponsor ? vg_json_string (sponsor, "info") : "");
  self->text = content_text (vg_json_object (message, "content"));
  self->label = g_strdup (self->can_report ? _("Ad") : self->recommended ? _("Recommended") : _("Sponsored"));
  self->picture = picture ? g_object_ref (picture) : NULL;
  described = g_strjoin (". ", self->label, self->title, self->text, self->button, NULL);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, described, -1);
  return GTK_WIDGET (self);
}

gint64
vg_sponsored_get_id (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), 0);
  return self->id;
}

const char *
vg_sponsored_get_url (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), "");
  return self->url;
}

const char *
vg_sponsored_get_title (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), "");
  return self->title;
}

const char *
vg_sponsored_get_info (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), "");
  return self->info;
}

const char *
vg_sponsored_get_additional (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), "");
  return self->additional;
}

gboolean
vg_sponsored_can_report (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), FALSE);
  return self->can_report;
}

const char *
vg_sponsored_get_label (VgSponsored *self)
{
  g_return_val_if_fail (VG_IS_SPONSORED (self), "");
  return self->label;
}

void
vg_sponsored_get_side (VgSponsored *self, graphene_rect_t *close, graphene_rect_t *more)
{
  g_return_if_fail (VG_IS_SPONSORED (self));
  side_rects (self, close, more);
}
