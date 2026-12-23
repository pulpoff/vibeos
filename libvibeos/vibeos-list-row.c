/* VibeosListRow: see vibeos-list-row.h.
 *
 * The row lays out its parts by hand. Its height is exact (lines of text have heights that are not whole px): it
 * draws its card that tall, places its parts by it, and asks for it rounded up. Its children, bottom first: the
 * tap target with the ripple (a VibeosPressable with nothing in it), then the parts. Only the switch takes taps of
 * its own; a tap anywhere else falls through to the target. */
#include "vibeos-list-row.h"
#include "vibeos-baked-private.h"
#include "vibeos-business-private.h"
#include "vibeos-space-private.h"
#include "vibeos-pressable.h"
#include "vibeos-style.h"
#include "vibeos-switch.h"
#include "vibeos-text.h"

#include <math.h>

#define PAD               16    /* over the first line of text and under the last */
#define ONE_LINE_H        72    /* the least height: a row of one line */
#define TITLE_LINE        (68 / 3.0)
#define TITLE_MORE        (61 / 3.0)   /* each further line of a wrapped title */
#define SUMMARY_LINE      20
#define SUMMARY_MORE      (53 / 3.0)   /* each further line of a wrapped summary */
#define TITLE_SIZE        16    /* the title's text and the summary's, in sp (vibeos.css): the lines above are for */
#define SUMMARY_SIZE      14    /* these at a font size of 1, and grow with them */
#define TEXT_PLAIN        16    /* the text's inset with nothing at the start */
#define TEXT_AFTER_START  68    /* and with something there */
#define ICON              24
#define ICON_X            20
#define CIRCLE            40
#define CIRCLE_X          16
#define END_PAD           16    /* the end's inset from the card's edge */
#define TEXT_GAP          16    /* between the text and what is at the end */
#define DIVIDER_H         32
#define DIVIDER_GAP       12    /* between the divider and the switch */
#define OUTER_RADIUS      20
#define SELECTED_RADIUS   28
#define HIGHLIGHT_RADIUS  20
#define SPACE_DIVIDER_IN  18    /* Space's divider between two rows: its ends in from the plate's sides */
#define SPACE_UPRIGHT_GAP 10    /* Space's groove before a switch: how far before the switch, how tall */
#define SPACE_UPRIGHT_H   24
#define FOCUS_RING        3     /* the keyboard focus's ring, inside the card (normal-r1 P1-5) */
/* Beside an end widget or a value, the text needs at least this many ems of the summary's size and room for its
 * longest word; with less (large text, a long button), the end goes on a line of its own under the text, where it
 * lines up with it, rather than squeezing the words until they break inside ("Downlo- aded", normal-r1 P2-17) */
#define STACK_EMS         7
#define STACK_GAP         4     /* between the text and the end under it */
#define TEXT_BUTTON_PAD   12    /* a text button's own padding (vibeos.css): under the text, its label lines up */

typedef enum { START_NONE, START_ICON, START_CIRCLE, START_AVATAR, START_WIDGET } Start;
typedef enum { END_NONE, END_SWITCH, END_SPLIT, END_ICON, END_VALUE, END_WIDGET } End;

struct _VibeosListRow {
  GtkWidget  parent;
  GtkWidget *target;            /* the tap target, with the ripple */
  GtkWidget *start;             /* the icon or the picture, or NULL */
  GtkWidget *initials;          /* an avatar's initials, or NULL */
  GtkWidget *title, *summary;
  GtkWidget *chevron;           /* a split row's, before the divider */
  GtkWidget *end;               /* the switch, the chevron (or another icon), the value or the app's widget, or NULL */
  Start      start_kind;
  End        end_kind;
  GdkRGBA    start_fill;
  GdkRGBA    glyph;             /* an icon circle's icon, drawn in this */
  char      *glyph_name;
  int        text_inset;        /* -1: from the start */
  double     top_radius, bottom_radius;
  double     exact_h;           /* at the width allocated last */
  gboolean   selected;
  gboolean   inert;             /* not activatable: it only shows something */
  char      *description;       /* the app's own for a screen reader, or NULL: the value and the summary */
};

G_DEFINE_FINAL_TYPE (VibeosListRow, vibeos_list_row, GTK_TYPE_WIDGET)

enum { CLICKED, N_SIGNALS };
static guint signals[N_SIGNALS];

/* ---- measuring ------------------------------------------------------------------------------------------------- */

static int
natural_width (GtkWidget *widget)
{
  int min, nat;

  if (!widget || !gtk_widget_get_visible (widget))
    return 0;
  gtk_widget_measure (widget, GTK_ORIENTATION_HORIZONTAL, -1, &min, &nat, NULL, NULL);
  return nat;
}

static int
natural_height (GtkWidget *widget, int width)
{
  int min, nat;

  gtk_widget_measure (widget, GTK_ORIENTATION_VERTICAL, width, &min, &nat, NULL, NULL);
  return nat;
}

/* how many lines a label's text takes at `width` */
static int
line_count (GtkWidget *label, int width)
{
  const char *text = gtk_label_get_text (GTK_LABEL (label));
  PangoLayout *layout;
  int lines;

  if (!gtk_widget_get_visible (label) || !text || !*text)
    return 0;
  layout = gtk_widget_create_pango_layout (label, text);
  pango_layout_set_width (layout, MAX (width, 1) * PANGO_SCALE);
  pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
  lines = pango_layout_get_line_count (layout);
  g_object_unref (layout);
  return lines;
}

static double
text_x (VibeosListRow *self)
{
  if (self->text_inset >= 0)
    return self->text_inset;
  return self->start_kind == START_NONE ? TEXT_PLAIN : TEXT_AFTER_START;
}

/* the widest word of a label's text, in px at its font */
static int
widest_word (GtkWidget *label)
{
  const char *text = gtk_label_get_text (GTK_LABEL (label));
  g_auto (GStrv) words = NULL;
  int widest = 0;

  if (!gtk_widget_get_visible (label) || !text || !*text)
    return 0;
  words = g_strsplit_set (text, " \n\t", -1);
  for (guint i = 0; words[i]; i++)
    if (*words[i])
      {
        PangoLayout *layout = gtk_widget_create_pango_layout (label, words[i]);
        int w;

        pango_layout_get_pixel_size (layout, &w, NULL);
        widest = MAX (widest, w);
        g_object_unref (layout);
      }
  return widest;
}

/* an end widget or a value under the text rather than beside it, at `width` (STACK_EMS) */
static gboolean
stacked (VibeosListRow *self, int width)
{
  double beside;

  if ((self->end_kind != END_VALUE && self->end_kind != END_WIDGET) || !gtk_widget_get_visible (self->end))
    return FALSE;
  beside = width - END_PAD - natural_width (self->end) - TEXT_GAP - text_x (self);
  return beside < STACK_EMS * vibeos_sp (SUMMARY_SIZE)
         || beside < MAX (widest_word (self->title), widest_word (self->summary));
}

/* the switch's left edge, and the divider's on a split row */
static double
switch_x (VibeosListRow *self, int width)
{
  return width - END_PAD - natural_width (self->end);
}

static double
divider_x (VibeosListRow *self, int width)
{
  return switch_x (self, width) - DIVIDER_GAP - 1;
}

/* where the text has to stop */
static double
text_end (VibeosListRow *self, int width)
{
  switch (self->end_kind)
    {
    case END_SWITCH:
      return switch_x (self, width) - TEXT_GAP;
    case END_SPLIT:
      return divider_x (self, width) - ICON - TEXT_GAP;
    case END_ICON:
      return width - END_PAD - ICON - TEXT_GAP;
    case END_VALUE:
    case END_WIDGET:
      return stacked (self, width) ? width - END_PAD : width - END_PAD - natural_width (self->end) - TEXT_GAP;
    case END_NONE:
    default:
      return width - END_PAD;
    }
}

static int
text_width (VibeosListRow *self, int width)
{
  return MAX (1, (int) floor (text_end (self, width) - text_x (self)));
}

/* the height the title's lines and the summary's take */
static void
text_block (VibeosListRow *self, int width, double *title_h, double *summary_h)
{
  int w = text_width (self, width);
  int title = MAX (1, line_count (self->title, w)), summary = line_count (self->summary, w);

  *title_h = (TITLE_LINE + (title - 1) * TITLE_MORE) * (vibeos_sp (TITLE_SIZE) / TITLE_SIZE);
  *summary_h = summary ? (SUMMARY_LINE + (summary - 1) * SUMMARY_MORE) * (vibeos_sp (SUMMARY_SIZE) / SUMMARY_SIZE) : 0;
}

/* the height the end takes under the text, its gap included; 0 where it is beside it */
static double
end_under (VibeosListRow *self, int width)
{
  if (!stacked (self, width))
    return 0;
  return STACK_GAP + natural_height (self->end, natural_width (self->end));
}

double
vibeos_list_row_get_exact_height (VibeosListRow *self, int width)
{
  double title_h, summary_h;

  text_block (self, width, &title_h, &summary_h);
  return MAX (ONE_LINE_H, PAD + title_h + summary_h + end_under (self, width) + PAD);
}

/* the height depends on the width (its lines wrap): without this GTK measures it for no width, at its natural one */
static GtkSizeRequestMode
vibeos_list_row_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
vibeos_list_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                         int *min_baseline, int *nat_baseline)
{
  VibeosListRow *self = VIBEOS_LIST_ROW (widget);
  int text = MAX (natural_width (self->title), natural_width (self->summary));
  int end = self->end_kind == END_NONE ? 0 : TEXT_GAP + natural_width (self->end)
            + (self->end_kind == END_SPLIT ? ICON + DIVIDER_GAP + 1 : 0);
  int natural = (int) text_x (self) + text + end + END_PAD;

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *min = (int) text_x (self) + END_PAD;
      *nat = MAX (*min, natural);
      return;
    }
  *min = *nat = (int) ceil (vibeos_list_row_get_exact_height (self, for_size > 0 ? for_size : natural));
}

/* ---- layout ---------------------------------------------------------------------------------------------------- */

/* x from the start: the left, or in a right-to-left language the right of the row (row wide) */
static void
put (GtkWidget *child, int row, double x, double y, int width, int height)
{
  if (gtk_widget_get_direction (child) == GTK_TEXT_DIR_RTL)
    x = row - x - width;
  gtk_widget_allocate (child, width, height, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
}

static void
vibeos_list_row_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VibeosListRow *self = VIBEOS_LIST_ROW (widget);
  double h, title_h, summary_h, under, x = text_x (self), y;
  int w = text_width (self, width);

  text_block (self, width, &title_h, &summary_h);
  under = end_under (self, width);
  h = MAX (ONE_LINE_H, PAD + title_h + summary_h + under + PAD);
  /* the height asked for is the exact one rounded up: that is drawn exact; a parent that gives more gets it filled */
  h = self->exact_h = height - h < 1 ? h : height;

  put (self->target, width, 0, 0, self->end_kind == END_SPLIT ? (int) divider_x (self, width) : width, (int) ceil (h));

  if (self->start_kind == START_ICON)
    put (self->start, width, ICON_X, (h - ICON) / 2, ICON, ICON);
  else if (self->start)
    put (self->start, width, CIRCLE_X, (h - CIRCLE) / 2, CIRCLE, CIRCLE);
  if (self->initials)
    put (self->initials, width, CIRCLE_X, (h - CIRCLE) / 2, CIRCLE, CIRCLE);

  /* the lines centred in the row (on one of two lines and more, that is under the padding), and the end under them
   * where it has no room beside them */
  y = (h - title_h - summary_h - under) / 2;
  put (self->title, width, x, y, w, MAX ((int) ceil (title_h), natural_height (self->title, w)));
  if (gtk_widget_get_visible (self->summary))
    put (self->summary, width, x, y + title_h, w, MAX ((int) ceil (summary_h), natural_height (self->summary, w)));
  if (under > 0)
    {
      /* a text button's label, not its padding, under the text's start */
      double end_x = x - (gtk_widget_has_css_class (self->end, "vibeos-text-button") ? TEXT_BUTTON_PAD : 0);
      int end_w = MIN (natural_width (self->end), (int) floor (width - END_PAD - end_x));

      put (self->end, width, end_x, y + title_h + summary_h + STACK_GAP, end_w, natural_height (self->end, end_w));
      return;
    }

  switch (self->end_kind)
    {
    case END_SPLIT:
      put (self->chevron, width, divider_x (self, width) - ICON, (h - ICON) / 2, ICON, ICON);
      G_GNUC_FALLTHROUGH;
    case END_SWITCH:
    case END_VALUE:
    case END_WIDGET:
      {
        int end_w = natural_width (self->end), end_h;

        if (!gtk_widget_get_visible (self->end))
          break;
        end_h = natural_height (self->end, end_w);
        put (self->end, width, width - END_PAD - end_w, (h - end_h) / 2, end_w, end_h);
        break;
      }
    case END_ICON:
      put (self->end, width, width - END_PAD - ICON, (h - ICON) / 2, ICON, ICON);
      break;
    case END_NONE:
    default:
      break;
    }
}

/* Tab goes through the row as it reads: the row itself, then its end (a split row's switch, a button), and back the
 * other way. GTK's own order is by the parts' centres, which the row's rounding puts a fraction of a pixel apart, so
 * the end used to come first (normal-r1 P1-5) */
static gboolean
vibeos_list_row_focus (GtkWidget *widget, GtkDirectionType direction)
{
  VibeosListRow *self = VIBEOS_LIST_ROW (widget);
  GtkWidget *order[2] = { self->target, self->end };
  GtkWidget *now = gtk_widget_get_focus_child (widget);
  int step = direction == GTK_DIR_TAB_FORWARD ? 1 : -1, i = step > 0 ? 0 : 1;

  if (direction != GTK_DIR_TAB_FORWARD && direction != GTK_DIR_TAB_BACKWARD)
    return GTK_WIDGET_CLASS (vibeos_list_row_parent_class)->focus (widget, direction);
  if (now && (now == order[0] || now == order[1]))
    {
      /* within the part first (an end widget with parts of its own), then on from it */
      if (gtk_widget_child_focus (now, direction))
        return TRUE;
      i = (now == order[0] ? 0 : 1) + step;
    }
  for (; i >= 0 && i < 2; i += step)
    if (order[i] && gtk_widget_child_focus (order[i], direction))
      return TRUE;
  return FALSE;
}

/* ---- drawing --------------------------------------------------------------------------------------------------- */

static GskRoundedRect
card_shape (VibeosListRow *self, double width, double height)
{
  GskRoundedRect shape;
  graphene_size_t top = GRAPHENE_SIZE_INIT (self->top_radius, self->top_radius);
  graphene_size_t bottom = GRAPHENE_SIZE_INIT (self->bottom_radius, self->bottom_radius);

  gsk_rounded_rect_init (&shape, &GRAPHENE_RECT_INIT (0, 0, width, height), &top, &top, &bottom, &bottom);
  return shape;
}

static void
fill_rounded (GtkSnapshot *snapshot, const graphene_rect_t *rect, double radius, const GdkRGBA *color)
{
  GskRoundedRect rounded;

  gsk_rounded_rect_init_from_rect (&rounded, rect, MIN (radius, MIN (rect->size.width, rect->size.height) / 2));
  gtk_snapshot_push_rounded_clip (snapshot, &rounded);
  gtk_snapshot_append_color (snapshot, color, rect);
  gtk_snapshot_pop (snapshot);
}

static void
vibeos_list_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VibeosListRow *self = VIBEOS_LIST_ROW (widget);
  double w = gtk_widget_get_width (widget);
  double h = self->exact_h > 0 ? self->exact_h : gtk_widget_get_height (widget);
  graphene_rect_t box = GRAPHENE_RECT_INIT (0, 0, w, h);
  GskRoundedRect card = card_shape (self, w, h);
  GdkRGBA fill = vibeos_color (VIBEOS_SURFACE_BRIGHT);
  gboolean business = _vibeos_business ();
  gboolean space = !business && _vibeos_space ();

  /* selected, the row is a pill in the colour of the pane beside it instead of its card */
  if (self->selected)
    {
      gsk_rounded_rect_init_from_rect (&card, &box, MIN (SELECTED_RADIUS, h / 2));
      fill = vibeos_color (VIBEOS_SURFACE_CONTAINER);
    }
  /* Business: its part of the card's leather and rim, the grain laid from the list's corner so the rows of a card
   * show one hide, and the hairline over it from the row above (vibeos-business.c); the card list puts the rows of a
   * card edge to edge (vibeos-card-list.c) */
  if (business && !self->selected)
    {
      GtkWidget *parent = gtk_widget_get_parent (widget);
      graphene_point_t at = GRAPHENE_POINT_INIT (0, 0);
      VibeosBusinessEdges edges = (self->top_radius >= 8 ? VIBEOS_BUSINESS_TOP : 0) |
                                  (self->bottom_radius >= 8 ? VIBEOS_BUSINESS_BOTTOM : 0);

      if (parent && !gtk_widget_compute_point (widget, parent, &GRAPHENE_POINT_INIT (0, 0), &at))
        at = GRAPHENE_POINT_INIT (0, 0);
      _vibeos_business_card (snapshot, widget, &card, edges, -at.x, -at.y);
      if (!(edges & VIBEOS_BUSINESS_TOP))
        {
          double x0 = text_x (self), x1 = w - END_PAD;

          if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
            x0 = END_PAD, x1 = w - text_x (self);
          _vibeos_business_separator (snapshot, widget, x0, x1, 0);
        }
      fill.alpha = 0;
    }
  /* Space: its part of the plate and its frame, the brushing laid from the list's corner, and the notched divider
   * over it from the row above (vibeos-space.c); the corners' radii only say where a plate starts and ends */
  if (space && !self->selected)
    {
      GtkWidget *parent = gtk_widget_get_parent (widget);
      graphene_point_t at = GRAPHENE_POINT_INIT (0, 0);
      VibeosSpaceEdges edges = (self->top_radius >= 8 ? VIBEOS_SPACE_TOP : 0) |
                               (self->bottom_radius >= 8 ? VIBEOS_SPACE_BOTTOM : 0);

      if (parent && !gtk_widget_compute_point (widget, parent, &GRAPHENE_POINT_INIT (0, 0), &at))
        at = GRAPHENE_POINT_INIT (0, 0);
      _vibeos_space_card (snapshot, widget, &box, edges, -at.x, -at.y);
      if (!(edges & VIBEOS_SPACE_TOP))
        _vibeos_space_separator (snapshot, widget, SPACE_DIVIDER_IN, w - SPACE_DIVIDER_IN, 0, w);
      fill.alpha = 0;
    }
  gtk_snapshot_push_rounded_clip (snapshot, &card);
  if (fill.alpha > 0)
    gtk_snapshot_append_color (snapshot, &fill, &box);
  /* the press highlight, kept on while the page it opens comes */
  if (gtk_widget_has_css_class (widget, "vibeos-highlighted"))
    {
      GdkRGBA tint = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.1f);
      fill_rounded (snapshot, &box, HIGHLIGHT_RADIUS, &tint);
    }
  gtk_widget_snapshot_child (widget, self->target, snapshot);
  gtk_snapshot_pop (snapshot);

  if (self->start_kind == START_CIRCLE || self->start_kind == START_AVATAR)
    {
      GtkWidget *holder = self->start ? self->start : self->initials;
      graphene_rect_t circle;
      GskRoundedRect round;

      if (!holder || !gtk_widget_compute_bounds (holder, widget, &circle))
        circle = GRAPHENE_RECT_INIT (CIRCLE_X, (h - CIRCLE) / 2, CIRCLE, CIRCLE);
      if (business && self->start_kind == START_CIRCLE)
        {
          /* a rose-gold coin, the icon pressed into it, whatever colours the app gave the circle */
          _vibeos_business_coin (snapshot, widget, &circle, self->glyph_name, ICON);
          goto text;
        }
      if (space && self->start_kind == START_CIRCLE)
        {
          /* a machined bezel, the icon pale on its face, whatever colours the app gave the circle */
          _vibeos_space_bezel (snapshot, widget, &circle, self->glyph_name, ICON);
          goto text;
        }
      gsk_rounded_rect_init_from_rect (&round, &circle, CIRCLE / 2.0);
      gtk_snapshot_push_rounded_clip (snapshot, &round);
      gtk_snapshot_append_color (snapshot, &self->start_fill, &circle);
      if (self->start_kind == START_CIRCLE)
        /* the icon in the circle's own colour, which no stylesheet knows */
        vibeos_snapshot_icon (snapshot, widget, self->glyph_name, circle.origin.x + (CIRCLE - ICON) / 2.0,
                              circle.origin.y + (CIRCLE - ICON) / 2.0, ICON, &self->glyph);
      else if (holder)
        gtk_widget_snapshot_child (widget, holder, snapshot);
      gtk_snapshot_pop (snapshot);
    }
  else if (business && self->start_kind == START_ICON && self->glyph_name)
    {
      /* a plain glyph is a coin too while Business is the UI, where the menu's circles are, its glyph pressed in */
      graphene_rect_t circle = GRAPHENE_RECT_INIT (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL
                                                    ? w - CIRCLE_X - CIRCLE : CIRCLE_X, (h - CIRCLE) / 2, CIRCLE,
                                                   CIRCLE);

      _vibeos_business_coin (snapshot, widget, &circle, self->glyph_name, ICON);
    }
  else if (space && self->start_kind == START_ICON && self->glyph_name)
    {
      /* and a bezel while Space is */
      graphene_rect_t circle = GRAPHENE_RECT_INIT (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL
                                                    ? w - CIRCLE_X - CIRCLE : CIRCLE_X, (h - CIRCLE) / 2, CIRCLE,
                                                   CIRCLE);

      _vibeos_space_bezel (snapshot, widget, &circle, self->glyph_name, ICON);
    }
  else if (self->start)
    gtk_widget_snapshot_child (widget, self->start, snapshot);

text:
  if (business || space)
    {
      /* the text pressed into the leather or the metal: its shade drawn here from copies of its glyphs, as the look's
       * stylesheet would give it (business.css, space.css: none for a row's own labels), but without GTK's offscreen
       * blur of each label each frame */
      _vibeos_snapshot_shaded (widget, self->title, snapshot, 1, space ? 2 : 1, space ? 0.7f : 0.65f);
      _vibeos_snapshot_shaded (widget, self->summary, snapshot, 1, 1, space ? 0.55f : 0.5f);
    }
  else
    {
      gtk_widget_snapshot_child (widget, self->title, snapshot);
      gtk_widget_snapshot_child (widget, self->summary, snapshot);
    }
  if (self->end_kind == END_SPLIT)
    {
      GdkRGBA line = vibeos_color (VIBEOS_OUTLINE_VARIANT);

      gtk_widget_snapshot_child (widget, self->chevron, snapshot);
      gtk_snapshot_append_color (snapshot, &line,
                                 &GRAPHENE_RECT_INIT (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL
                                                       ? w - divider_x (self, (int) w) - 1 : divider_x (self, (int) w),
                                                       (h - DIVIDER_H) / 2, 1, DIVIDER_H));
    }
  if (self->end && self->end_kind == END_VALUE && (business || space))
    _vibeos_snapshot_shaded (widget, self->end, snapshot, 1, 1, space ? 0.55f : 0.5f);
  else if (self->end)
    gtk_widget_snapshot_child (widget, self->end, snapshot);
  /* Space: a short upright groove before a switch, as the mock-ups' rows of switches */
  if (space && !self->selected && self->end && self->end_kind != END_SPLIT && VIBEOS_IS_SWITCH (self->end))
    {
      graphene_rect_t sw;

      if (gtk_widget_compute_bounds (self->end, widget, &sw))
        {
          gboolean rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;

          _vibeos_space_upright (snapshot, rtl ? sw.origin.x + sw.size.width + SPACE_UPRIGHT_GAP
                                               : sw.origin.x - SPACE_UPRIGHT_GAP, h / 2, SPACE_UPRIGHT_H);
        }
    }

  /* the keyboard's focus on the row (normal-r1 P1-5): a ring inside the card's own shape, which the target, a plain
   * box under the card's corners, could not draw (vibeos.css leaves it to the row) */
  if (gtk_widget_get_state_flags (self->target) & GTK_STATE_FLAG_FOCUS_VISIBLE)
    {
      GdkRGBA ring = vibeos_color (VIBEOS_PRIMARY);
      float widths[4] = { FOCUS_RING, FOCUS_RING, FOCUS_RING, FOCUS_RING };
      GdkRGBA colors[4] = { ring, ring, ring, ring };

      gtk_snapshot_append_border (snapshot, &card, widths, colors);
    }
}

/* ---- the parts ------------------------------------------------------------------------------------------------- */

static void
on_target_clicked (VibeosPressable *target, VibeosListRow *self)
{
  if (self->end_kind == END_SWITCH)
    vibeos_switch_set_active (VIBEOS_SWITCH (self->end), !vibeos_switch_get_active (VIBEOS_SWITCH (self->end)));
  g_signal_emit (self, signals[CLICKED], 0);
}

/* the focus came or went: the row draws its ring */
static void
on_target_state (GtkWidget *target, GtkStateFlags previous, VibeosListRow *self)
{
  if ((previous ^ gtk_widget_get_state_flags (target)) & GTK_STATE_FLAG_FOCUS_VISIBLE)
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* What a screen reader says after the row's name: the app's own words, or else the value and the summary, which
 * nothing else reads ("English. What Vibe hears and speaks"; normal-r1 P2-15) */
static void
sync_description (VibeosListRow *self)
{
  const char *summary = gtk_widget_get_visible (self->summary) ? gtk_label_get_text (GTK_LABEL (self->summary)) : NULL;
  const char *value = self->end_kind == END_VALUE ? gtk_label_get_text (GTK_LABEL (self->end)) : NULL;
  const char *description = self->description;
  g_autofree char *both = NULL;

  if (!description && value && *value && summary && *summary)
    description = both = g_strdup_printf ("%s. %s", value, summary);
  else if (!description)
    description = value && *value ? value : summary;
  if (description && *description)
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description,
                                    -1);
  else
    gtk_accessible_reset_property (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION);
}

/* The parts that only show text are hidden from a screen reader while the target says them (its name and
 * description); a row that only shows something has its target hidden instead, and its text is read as text
 * (normal-r1 P2-15) */
static void
sync_hidden (VibeosListRow *self)
{
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_STATE_HIDDEN, self->inert, -1);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->title), GTK_ACCESSIBLE_STATE_HIDDEN, !self->inert, -1);
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->summary), GTK_ACCESSIBLE_STATE_HIDDEN, !self->inert, -1);
  if (self->end_kind == END_VALUE)
    gtk_accessible_update_state (GTK_ACCESSIBLE (self->end), GTK_ACCESSIBLE_STATE_HIDDEN, !self->inert, -1);
}

static GtkWidget *
target_new (VibeosListRow *self, GtkAccessibleRole role)
{
  GtkWidget *target = g_object_new (VIBEOS_TYPE_PRESSABLE, "accessible-role", role, NULL);

  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (target), VIBEOS_RIPPLE_BOUNDED, 0);
  g_signal_connect (target, "clicked", G_CALLBACK (on_target_clicked), self);
  g_signal_connect (target, "state-flags-changed", G_CALLBACK (on_target_state), self);
  return target;
}

/* The target anew with `role`, the node a screen reader lands on: a switch row's is a switch, which a reader says on
 * or off (normal-r1 P2-14), every other a button. A widget's role is set only as it is made */
static void
set_target_role (VibeosListRow *self, GtkAccessibleRole role)
{
  GtkWidget *old = self->target;
  gboolean focused = gtk_widget_has_focus (old);

  if (gtk_accessible_get_accessible_role (GTK_ACCESSIBLE (old)) == role)
    return;
  self->target = target_new (self, role);
  gtk_widget_insert_before (self->target, GTK_WIDGET (self), old);
  g_signal_handlers_disconnect_by_data (old, self);
  gtk_widget_unparent (old);
  gtk_widget_set_can_target (self->target, !self->inert);
  gtk_widget_set_focusable (self->target, !self->inert);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  gtk_label_get_text (GTK_LABEL (self->title)), -1);
  sync_description (self);
  sync_hidden (self);
  if (focused)
    gtk_widget_grab_focus (self->target);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

/* a switch row's switch moved: the target, which speaks for it, says so */
static void
on_switch_active (GObject *toggle, GParamSpec *pspec, VibeosListRow *self)
{
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_STATE_CHECKED,
                               vibeos_switch_get_active (VIBEOS_SWITCH (toggle)) ? GTK_ACCESSIBLE_TRISTATE_TRUE
                                                                                : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
}

/* An icon of the row's: a picture beside text the target already says (a chevron, a setting's symbol), which a screen
 * reader skips, where it would stop on an image with no name (normal-r1 P2-15) */
static GtkWidget *
icon_new (const char *icon_name)
{
  return g_object_new (GTK_TYPE_IMAGE, "icon-name", icon_name, "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION,
                       NULL);
}

/* a part that only shows: a tap on it is the row's */
static GtkWidget *
part (VibeosListRow *self, GtkWidget *widget)
{
  gtk_widget_set_can_target (widget, FALSE);
  gtk_widget_set_parent (widget, GTK_WIDGET (self));
  return widget;
}

void
vibeos_list_row_clear_start (VibeosListRow *self)
{
  g_clear_pointer (&self->start, gtk_widget_unparent);
  g_clear_pointer (&self->initials, gtk_widget_unparent);
  self->start_kind = START_NONE;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vibeos_list_row_set_icon (VibeosListRow *self, const char *icon_name)
{
  GtkWidget *image = icon_new (icon_name);

  vibeos_list_row_clear_start (self);
  gtk_image_set_pixel_size (GTK_IMAGE (image), ICON);
  gtk_widget_add_css_class (image, "vibeos-list-row-icon");
  self->start = part (self, image);
  self->start_kind = START_ICON;
  /* a symbolic glyph, which Business presses into a coin; an icon in colours of its own stays as it is */
  g_free (self->glyph_name);
  self->glyph_name = icon_name && g_str_has_suffix (icon_name, "-symbolic") ? g_strdup (icon_name) : NULL;
}

void
vibeos_list_row_set_icon_circle (VibeosListRow *self, const char *icon_name, const GdkRGBA *fill,
                                 const GdkRGBA *glyph)
{
  /* the image only holds the circle's place; the row draws the circle and the icon itself */
  GtkWidget *image = icon_new (icon_name);

  vibeos_list_row_clear_start (self);
  gtk_image_set_pixel_size (GTK_IMAGE (image), ICON);
  gtk_widget_add_css_class (image, "vibeos-list-row-icon-circle");
  self->start = part (self, image);
  self->start_kind = START_CIRCLE;
  self->start_fill = fill ? *fill : vibeos_color (VIBEOS_PRIMARY_CONTAINER);
  self->glyph = glyph ? *glyph : vibeos_color (VIBEOS_ON_PRIMARY_CONTAINER);
  g_free (self->glyph_name);
  self->glyph_name = g_strdup (icon_name);
}

void
vibeos_list_row_set_avatar (VibeosListRow *self, GdkPaintable *picture, const char *initials, const GdkRGBA *fill)
{
  vibeos_list_row_clear_start (self);
  self->start_kind = START_AVATAR;
  self->start_fill = fill ? *fill : vibeos_color (VIBEOS_PRIMARY_CONTAINER);
  if (picture)
    {
      GtkWidget *image = gtk_image_new_from_paintable (picture);

      gtk_image_set_pixel_size (GTK_IMAGE (image), CIRCLE);
      self->start = part (self, image);
      return;
    }
  self->initials = part (self, gtk_label_new (initials));
  gtk_widget_add_css_class (self->initials, "vibeos-list-row-initials");
}

void
vibeos_list_row_set_start_widget (VibeosListRow *self, GtkWidget *widget)
{
  g_return_if_fail (VIBEOS_IS_LIST_ROW (self));
  g_return_if_fail (GTK_IS_WIDGET (widget));

  vibeos_list_row_clear_start (self);
  self->start = part (self, widget);
  self->start_kind = START_WIDGET;
}

void
vibeos_list_row_set_text_inset (VibeosListRow *self, int inset)
{
  self->text_inset = inset;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

/* the end's widgets gone (the row's own handlers on them first: an app may hold the switch for a while longer) */
static void
drop_end (VibeosListRow *self)
{
  if (self->end)
    g_signal_handlers_disconnect_by_data (self->end, self);
  g_clear_pointer (&self->end, gtk_widget_unparent);
  g_clear_pointer (&self->chevron, gtk_widget_unparent);
  self->end_kind = END_NONE;
}

void
vibeos_list_row_clear_end (VibeosListRow *self)
{
  drop_end (self);
  set_target_role (self, GTK_ACCESSIBLE_ROLE_BUTTON);
  gtk_accessible_reset_state (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_STATE_CHECKED);
  sync_description (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

GtkWidget *
vibeos_list_row_set_switch (VibeosListRow *self, gboolean split)
{
  /* A row's switch is the row's to a screen reader and the keyboard: the target is the switch they find, named by
   * the title and on or off as the switch is, and the switch itself is not there for them (normal-r1 P2-14). A split
   * row's target opens its page, so there the switch is one of its own, named by the title too */
  GtkWidget *toggle = g_object_new (VIBEOS_TYPE_SWITCH, "accessible-role",
                                    split ? GTK_ACCESSIBLE_ROLE_SWITCH : GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);

  vibeos_list_row_clear_end (self);
  if (split)
    {
      self->chevron = part (self, icon_new ("go-next-symbolic"));
      gtk_image_set_pixel_size (GTK_IMAGE (self->chevron), ICON);
      gtk_widget_add_css_class (self->chevron, "vibeos-list-row-icon");
      gtk_accessible_update_property (GTK_ACCESSIBLE (toggle), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      gtk_label_get_text (GTK_LABEL (self->title)), -1);
    }
  else
    gtk_widget_set_focusable (toggle, FALSE);
  self->end = toggle;
  gtk_widget_set_parent (toggle, GTK_WIDGET (self));
  self->end_kind = split ? END_SPLIT : END_SWITCH;
  if (!split)
    {
      set_target_role (self, GTK_ACCESSIBLE_ROLE_SWITCH);
      g_signal_connect (toggle, "notify::active", G_CALLBACK (on_switch_active), self);
      on_switch_active (G_OBJECT (toggle), NULL, self);
    }
  return toggle;
}

void
vibeos_list_row_set_end_icon (VibeosListRow *self, const char *icon_name)
{
  GtkWidget *image = icon_new (icon_name);

  vibeos_list_row_clear_end (self);
  gtk_image_set_pixel_size (GTK_IMAGE (image), ICON);
  gtk_widget_add_css_class (image, "vibeos-list-row-icon");
  self->end = part (self, image);
  self->end_kind = END_ICON;
}

void
vibeos_list_row_set_chevron (VibeosListRow *self)
{
  vibeos_list_row_set_end_icon (self, "go-next-symbolic");
}

void
vibeos_list_row_set_value (VibeosListRow *self, const char *value)
{
  GtkWidget *label = gtk_label_new (value);

  vibeos_list_row_clear_end (self);
  gtk_widget_add_css_class (label, "vibeos-list-row-value");
  self->end = part (self, label);
  self->end_kind = END_VALUE;
  /* (said after the name, normal-r1 P2-15) */
  sync_description (self);
  sync_hidden (self);
}

void
vibeos_list_row_set_end_widget (VibeosListRow *self, GtkWidget *widget)
{
  g_return_if_fail (VIBEOS_IS_LIST_ROW (self));
  g_return_if_fail (GTK_IS_WIDGET (widget));

  vibeos_list_row_clear_end (self);
  self->end = widget;
  gtk_widget_set_parent (widget, GTK_WIDGET (self));
  self->end_kind = END_WIDGET;
}

void
vibeos_list_row_set_activatable (VibeosListRow *self, gboolean activatable)
{
  g_return_if_fail (VIBEOS_IS_LIST_ROW (self));

  self->inert = !activatable;
  gtk_widget_set_can_target (self->target, activatable);
  /* nothing to press: no stop for Tab, and its text read as text (normal-r1 P1-5, P2-15) */
  gtk_widget_set_focusable (self->target, activatable);
  sync_hidden (self);
}

gboolean
vibeos_list_row_get_activatable (VibeosListRow *self)
{
  g_return_val_if_fail (VIBEOS_IS_LIST_ROW (self), FALSE);

  return !self->inert;
}

void
vibeos_list_row_set_title (VibeosListRow *self, const char *title)
{
  gtk_label_set_text (GTK_LABEL (self->title), title ? title : "");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->target), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  /* a split row's switch is named by the title too */
  if (self->end_kind == END_SPLIT)
    gtk_accessible_update_property (GTK_ACCESSIBLE (self->end), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vibeos_list_row_set_summary (VibeosListRow *self, const char *summary)
{
  gtk_label_set_text (GTK_LABEL (self->summary), summary ? summary : "");
  gtk_widget_set_visible (self->summary, summary && *summary);
  /* (said after the name, normal-r1 P2-15; shown, it was mapped, which shows it to a reader again) */
  sync_description (self);
  sync_hidden (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

/* the row's pressable is the node a screen reader lands on (a button or a switch, named by the title): its
 * description is read after the name, where the row's own widget, a generic one, is not read at all. The app's own
 * stands until it is set to NULL, which brings back the value and the summary */
void
vibeos_list_row_set_description (VibeosListRow *self, const char *description)
{
  g_return_if_fail (VIBEOS_IS_LIST_ROW (self));

  g_free (self->description);
  self->description = description && *description ? g_strdup (description) : NULL;
  sync_description (self);
}

void
vibeos_list_row_set_selected (VibeosListRow *self, gboolean selected)
{
  self->selected = !!selected;
  if (selected)
    gtk_widget_add_css_class (self->title, "selected");
  else
    gtk_widget_remove_css_class (self->title, "selected");
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
vibeos_list_row_get_selected (VibeosListRow *self)
{
  return self->selected;
}

void
vibeos_list_row_set_corners (VibeosListRow *self, double top, double bottom)
{
  self->top_radius = top;
  self->bottom_radius = bottom;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- GObject --------------------------------------------------------------------------------------------------- */

static void
vibeos_list_row_dispose (GObject *object)
{
  VibeosListRow *self = VIBEOS_LIST_ROW (object);

  vibeos_list_row_clear_start (self);
  drop_end (self);
  g_clear_pointer (&self->title, gtk_widget_unparent);
  g_clear_pointer (&self->summary, gtk_widget_unparent);
  if (self->target)
    g_signal_handlers_disconnect_by_data (self->target, self);
  g_clear_pointer (&self->target, gtk_widget_unparent);
  g_clear_pointer (&self->glyph_name, g_free);
  g_clear_pointer (&self->description, g_free);
  G_OBJECT_CLASS (vibeos_list_row_parent_class)->dispose (object);
}

/* GTK shows each part to a screen reader as it maps (gtk_widget_map clears HIDDEN): the title, the summary and the
 * value, which the target speaks for, are hidden from it again, or a reader would land on each of them after the
 * switch or button that already said them (normal-r1 P2-15) */
static void
vibeos_list_row_map (GtkWidget *widget)
{
  GTK_WIDGET_CLASS (vibeos_list_row_parent_class)->map (widget);
  sync_hidden (VIBEOS_LIST_ROW (widget));
}

static void
vibeos_list_row_class_init (VibeosListRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vibeos_list_row_dispose;
  widget_class->measure = vibeos_list_row_measure;
  widget_class->get_request_mode = vibeos_list_row_get_request_mode;
  widget_class->size_allocate = vibeos_list_row_size_allocate;
  widget_class->snapshot = vibeos_list_row_snapshot;
  widget_class->focus = vibeos_list_row_focus;
  widget_class->map = vibeos_list_row_map;
  gtk_widget_class_set_css_name (widget_class, "vibeos-list-row");

  signals[CLICKED] = g_signal_new ("clicked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                   NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static GtkWidget *
text_label (const char *css_class)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_label_set_yalign (GTK_LABEL (label), 0.5);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  gtk_widget_add_css_class (label, css_class);
  return label;
}

static void
vibeos_list_row_init (VibeosListRow *self)
{
  self->text_inset = -1;
  self->top_radius = self->bottom_radius = OUTER_RADIUS;

  self->target = target_new (self, GTK_ACCESSIBLE_ROLE_BUTTON);
  gtk_widget_set_parent (self->target, GTK_WIDGET (self));

  self->title = part (self, text_label ("vibeos-list-row-title"));
  self->summary = part (self, text_label ("vibeos-list-row-summary"));
  gtk_widget_set_visible (self->summary, FALSE);
  sync_hidden (self);
}

GtkWidget *
vibeos_list_row_new (const char *title, const char *summary)
{
  VibeosListRow *self = g_object_new (VIBEOS_TYPE_LIST_ROW, NULL);

  vibeos_list_row_set_title (self, title);
  vibeos_list_row_set_summary (self, summary);
  return GTK_WIDGET (self);
}
