/* The answer screen: see answer-view.h.
 *
 * The view draws everything itself, as one surface: the puck's animations move its parts independently of any
 * layout (the hint text, the disc, the icon on it, the text under it), and the swipe fades and shrinks the
 * contact grid above them.
 *
 * The animations are played by a small tween engine below: each tween is one value animated (from → to, a start
 * delay, a duration and a curve). A tween given only an end value starts from wherever its value is when it starts.
 * The puck's states: ENTRY (the puck
 * flies in), BOUNCE (it hops every 3 s, while the call rings), SWIPE (it follows the finger), SETTLE (100 ms back
 * to rest), HINT (one high jump with "Swipe down to reject" shown, after a tap) and COMPLETED (answered or declined:
 * the puck is gone).
 *
 * The two halves (Two big buttons, Vision help) are drawn further down; which touches on them count is
 * answer-taps.c's. */
#include "answer-view.h"
#include "answer-taps.h"
#include "avatar.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

/* the contact grid: the status line, the caller's name (and photo), the line under it */
#define GRID_TOP        24
#define GRID_SIDE       24
#define ROW_GAP         8
#define STATUS_SIZE     18      /* sp: the status and bottom lines */
#define STATUS_PX      vibeos_sp (STATUS_SIZE)
#define NAME_SIZE       54      /* sp: the name, shrunk as far as NAME_MIN_SIZE to fit */
#define NAME_MIN_SIZE   32
#define ROBOTO          "VibeOS Roboto"
#define NAME_FAMILY     "Google Sans Flex, VibeOS Roboto"
#define AVATAR          172     /* only for a contact with a photo */
#define SPACER          220     /* under the column, over the puck */
#define ENTRY_MS        1000    /* the screen's fade and slide in */

/* the puck, with "Swipe up to answer" over it and "Swipe down to reject" under it */
#define METHOD_SIDE     50      /* the hints' inset; a touch this close to a side starts no swipe */
#define HINT_SIZE       14      /* sp: the hints, italic */
#define HINT_PX        vibeos_sp (HINT_SIZE)
#define SPACE_HOLDER    50
#define ANSWER_GAP      18
#define PUCK_BOX        88      /* the box the disc sits in */
#define PUCK_GAP        10
#define PUCK            72      /* the white disc */
#define PUCK_ICON       30
#define REJECT_GAP      20

/* the swipe */
#define DEAD_ZONE_TOP   150     /* a touch this near the top starts no swipe */
#define THRESHOLD       150     /* the drag, either way, that answers or rejects */
#define FALSING         40      /* a drag shorter than this is not counted as a swipe */
#define TOUCH_SLOP      8       /* the movement before a touch becomes a drag */
#define MIN_FLING       250     /* px/s; twice that for a fling down */
#define HINT_MOVE       0.1     /* progress past which a touch is a swipe, not a tap */
#define FLING_RECENTER  0.1     /* a fling against the drag past this snaps the puck home */
#define SWIPE_RECENTER  0.8     /* a slow release past this still commits */

/* the answer-and-release affordance, in the bottom end corner */
#define SIDE_BOX        56
#define SIDE_ICON       32
#define SIDE_TOUCH      120     /* its touch target, well over the icon */
#define SIDE_TRIGGER    110     /* the drag that triggers it */
#define SIDE_MIN_RADIUS 30      /* the circle behind the icon at its smallest, once a drag starts */
#define SIDE_HINT_GROW  60      /* how far the circle pulses out on a tap */
#define SIDE_ALPHA      0.87    /* the icon's opacity at rest */
#define SIDE_MIN_FLING  50      /* the slowest fling that counts, px/s */
#define SIDE_HINT_MS    5000    /* the puck's hint says how to use the icon this long */

/* font padding: a line's box is the font's bounding box (head yMax/yMin), not its ascent/descent; the pads are
 * the difference, in font units. Roboto: 2163/-555 against 1900/-500 of 2048; Google Sans Flex: 2210/-605 against
 * 1932/-572 of 2000 */
#define ROBOTO_PAD_TOP(size)    ((size) * 263 / 2048.0)
#define ROBOTO_PAD_BOTTOM(size) ((size) * 55 / 2048.0)
#define GSF_PAD_TOP(size)       ((size) * 278 / 2000.0)
#define GSF_PAD_BOTTOM(size)    ((size) * 33 / 2000.0)

/* colours: the screen is dark in light mode too, in the dark tones of the theme's palettes; the greens are libvibeos's
 * fixed call colour; all read as the view draws */
#define BACKGROUND      VIBEOS_PALETTE_NEUTRAL1, 900
#define TEXT_SECONDARY  (0xdd / 255.0)  /* the status and bottom lines: white at this alpha */
#define CALL_GREEN      VIBEOS_CALL     /* the puck's icon until the first touch */
#define ANSWER_ICON     VIBEOS_CALL     /* the puck's icon once touched, fading out as the swipe goes on */
#define ACCEPT_COLOR    VIBEOS_CALL     /* the disc's tint, swiped up */
#define HANGUP_COLOR    VIBEOS_PALETTE_ERROR, 500       /* the disc's tint, swiped down */

/* ---- the tween engine ----------------------------------------------------------------------------------------- */

typedef enum
{
  EASE_LINEAR,
  EASE_FAST_OUT_SLOW_IN,
  EASE_LINEAR_OUT_SLOW_IN,
  EASE_FAST_OUT_LINEAR_IN,
  EASE_ACCELERATE_DECELERATE,   /* the default curve */
  EASE_DECELERATE,
  EASE_ACCELERATE,
  EASE_PATH_0001,               /* cubic Bézier (0, 0, 0, 1) */
  EASE_PATH_4001,               /* cubic Bézier (0.4, 0, 0, 1) */
  EASE_BOUNCE,
} Ease;

typedef enum
{
  GROUP_METHOD,                 /* the puck's state animations: end_animation cancels them */
  GROUP_PROPERTY,               /* one-off animations: only a newer animation of the same value stops them */
  GROUP_FRAGMENT,               /* the screen's own: the contact grid's entry */
} Group;

typedef struct
{
  double *value;
  double from, to;              /* from NAN: the value as it is when the tween starts */
  gint64 start, duration;       /* µs, on the frame clock */
  Ease ease;
  Group group;
  gboolean started;
} Tween;

#define MAX_TWEENS 48

typedef enum
{
  STATE_NONE,
  STATE_ENTRY,
  STATE_BOUNCE,
  STATE_SWIPE,
  STATE_SETTLE,
  STATE_HINT,
  STATE_COMPLETED,
} AnimState;

typedef enum { TARGET_CENTER, TARGET_ACCEPT, TARGET_REJECT } FlingTarget;

struct _AnswerView
{
  GtkWidget parent;

  guint call;
  gboolean waiting;             /* CALL_WAITING: the background does not fade on a decline */
  gboolean other_call, can_hold, held_call;
  PangoLayout *status, *name, *bottom, *answer_text, *reject_text;
  double name_size;
  /* the two halves (a11y-r3 item 5, ui-a11y-r2 §2; Two big buttons, elder-r1 P1-3): the yellow screen, its two halves
   * answer and decline on a deliberate double tap, as the volume keys do; no swipe. Vision help's lines name its
   * speech, Two big buttons' only the taps and the keys */
  AnswerMode mode;
  PangoLayout *v_status, *v_name, *v_answer, *v_answer_line, *v_decline, *v_decline_line;
  PangoLayout *v_again;         /* after a first tap, while the second may come: "Tap again to answer" in place of
                                 * line 2 */
  guint v_armed_id;             /* that time (ui-r4 addendum): the half looks pressed */
  gboolean v_held;              /* Two big buttons: the second press is down in time, so it still looks pressed */
  AnswerTaps taps;
  GdkTexture *photo;
  char *hint;                   /* the puck's hint; NULL: "Swipe up to answer" */
  guint hint_restore;           /* the side icon's hint going back to it */

  /* what the animations move (px, alpha 0…1, degrees) */
  double text_y, text_alpha, reject_y, reject_alpha;
  double puck_x, puck_y, puck_sx, puck_sy, puck_alpha, bg_scale, icon_rotation, icon_alpha;
  GdkRGBA icon_tint;
  double puck_progress;         /* the disc's tint toward accept (+) or decline (−); 0 white */
  gint64 pivot_bottom_until;    /* the hint's squash pivots on the container's foot until then */
  double grid_alpha, grid_scale, entry, entry_alpha;
  double background;            /* the decline's fade of the window, 0…1 */

  /* the state machine */
  AnimState state, after_settle, phase;
  gint64 phase_end;             /* µs: when the running state animation ends; 0: none runs */
  gint64 vibration_start;       /* the puck's ±1 px shiver, 0 for none */
  Tween tweens[MAX_TWEENS];
  guint n_tweens;
  guint tick;
  gboolean answer_clicked, reject_clicked;

  /* the puck's touch */
  gboolean touch_enabled, tracking, slop_exceeded, above_falsing, hint_distance_exceeded;
  double initial_y, zero_y, last_y;
  double accept_line, reject_line;  /* where a swipe from here has gone all the way: up to answer, down to decline */
  double progress;
  SpongyVelocity velocity;
  gboolean flinging;
  double fling_from, fling_to;
  gint64 fling_start, fling_duration;
  Ease fling_ease;

  /* the side icon */
  gboolean side_touch, side_slop, side_finishing, side_done;
  double side_down_x, side_down_y, side_translation, side_translation_on_down;
  double side_radius, side_icon_alpha, side_icon_scale;
  SpongyVelocity side_velocity;
  /* the circle's own animation (appear, disappear, the tap's hint, the commit) */
  gboolean side_anim;
  double side_from, side_to;
  gint64 side_start, side_duration, side_hold_until;
  Ease side_ease;
  int side_hint_phase;          /* 1 growing, 2 holding and shrinking; 0 none */
};

/* the two halves' yellow screen (Vision help, Two big buttons; its code is further down) */
#define V_YELLOW        "#FFD600"
#define V_MARGIN        16
#define V_GAP           16
#define V_OUTLINE       6
#define V_RADIUS        28
#define V_ICON          56
#define V_WORD_SIZE     28      /* sp: a half's word ("Answer") */
#define V_LINE_SIZE     20      /* sp: what to do, under it ("Tap again" too) */
#define V_FIT_STEP      0.9     /* a large font size: both made this much smaller at a time until they fit the half */

void answer_view_perform (AnswerView *self, gboolean accept);
static void vision_tick (void);
static void vision_set_lines (AnswerView *self);
static void vision_halves (AnswerView *self, graphene_rect_t *answer, graphene_rect_t *decline);
static void vision_arm (AnswerView *self, int half);

G_DEFINE_FINAL_TYPE (AnswerView, answer_view, GTK_TYPE_WIDGET)

/* the yellow screen's two halves, not the puck */
static gboolean
halves (AnswerView *self)
{
  return self->mode != ANSWER_MODE_SWIPE;
}

static const AnswerTapsTiming *
taps_timing (AnswerView *self)
{
  return self->mode == ANSWER_MODE_VISION ? &answer_taps_vision : &answer_taps_buttons;
}

static GdkRGBA
rgb (VibeosColor color, double alpha)
{
  return vibeos_color_alpha (color, alpha);
}

static GdkRGBA
palette_rgb (VibeosPalette palette, int at)
{
  return vibeos_palette_stop (palette, at);
}

/* the bounce curve: it reaches the end, then bounces off it three times, each bounce lower */
static double
bounce (double t)
{
#define B(x) ((x) * (x) * 8.0)
  t *= 1.1226;
  if (t < 0.3535)
    return B (t);
  if (t < 0.7408)
    return B (t - 0.54719) + 0.7;
  if (t < 0.9644)
    return B (t - 0.8526) + 0.9;
  return B (t - 1.0435) + 0.95;
#undef B
}

static double
ease (Ease e, double t)
{
  static SpongyInterp path_4001;
  static gboolean path_ready;

  switch (e)
    {
    case EASE_FAST_OUT_SLOW_IN:
      return spongy_curve (SPONGY_FAST_OUT_SLOW_IN, t);
    case EASE_LINEAR_OUT_SLOW_IN:
      return spongy_curve (SPONGY_LINEAR_OUT_SLOW_IN, t);
    case EASE_FAST_OUT_LINEAR_IN:
      return spongy_curve (SPONGY_FAST_OUT_LINEAR_IN, t);
    case EASE_ACCELERATE_DECELERATE:
      return spongy_curve (SPONGY_ACCELERATE_DECELERATE, t);
    case EASE_DECELERATE:
      return spongy_curve (SPONGY_DECELERATE, t);
    case EASE_ACCELERATE:
      return spongy_curve (SPONGY_ACCELERATE, t);
    case EASE_PATH_0001:
      return spongy_curve (SPONGY_STANDARD_DECELERATE, t);
    case EASE_PATH_4001:
      if (!path_ready)
        {
          spongy_interp_cubic (&path_4001, 0.4f, 0, 0, 1);
          path_ready = TRUE;
        }
      return spongy_interp_get (&path_4001, t);
    case EASE_BOUNCE:
      return bounce (t);
    case EASE_LINEAR:
    default:
      return t;
    }
}

static gint64
now_us (AnswerView *self)
{
  GdkFrameClock *clock = gtk_widget_get_frame_clock (GTK_WIDGET (self));

  return clock ? gdk_frame_clock_get_frame_time (clock) : g_get_monotonic_time ();
}

static void ensure_tick (AnswerView *self);

/* a tween: @value from @from (NAN: from wherever it is then) to @to, @delay ms from now */
static void
tween (AnswerView *self, double *value, double from, double to, guint delay, guint duration, Ease e, Group group)
{
  Tween *t;

  if (self->n_tweens == MAX_TWEENS)
    {
      g_warning ("answer view: too many animations at once");
      return;
    }
  t = &self->tweens[self->n_tweens++];
  *t = (Tween) { value, from, to, now_us (self) + delay * 1000, MAX (duration, 1) * 1000, e, group, FALSE };
  ensure_tick (self);
}

static void
cancel_group (AnswerView *self, Group group)
{
  guint n = 0;

  for (guint i = 0; i < self->n_tweens; i++)
    if (self->tweens[i].group != group)
      self->tweens[n++] = self->tweens[i];
  self->n_tweens = n;
}

/* the one-off animations of the values given stop */
static void
cancel_values (AnswerView *self, double *a, double *b)
{
  guint n = 0;

  for (guint i = 0; i < self->n_tweens; i++)
    {
      Tween *t = &self->tweens[i];

      if (!(t->group == GROUP_PROPERTY && (t->value == a || t->value == b)))
        self->tweens[n++] = *t;
    }
  self->n_tweens = n;
}

/* one step of every tween; FALSE once none is left */
static gboolean
run_tweens (AnswerView *self, gint64 now)
{
  guint n = 0;

  for (guint i = 0; i < self->n_tweens; i++)
    {
      Tween *t = &self->tweens[i];
      double f;

      if (now < t->start)
        {
          self->tweens[n++] = *t;
          continue;
        }
      if (!t->started)
        {
          /* the newest animation of a value wins: the ones of it already running stop */
          for (guint j = 0; j < self->n_tweens; j++)
            if (j != i && self->tweens[j].value == t->value && self->tweens[j].started)
              self->tweens[j].duration = 0;
          t->started = TRUE;
          if (isnan (t->from))
            t->from = *t->value;
        }
      if (t->duration == 0)       /* stopped by a newer one above */
        continue;
      f = CLAMP ((now - t->start) / (double) t->duration, 0, 1);
      *t->value = t->from + (t->to - t->from) * ease (t->ease, f);
      if (f < 1)
        self->tweens[n++] = *t;
    }
  self->n_tweens = n;
  return n > 0;
}

/* ---- text ----------------------------------------------------------------------------------------------------- */

/* the layout's text at `size` sp and `weight` as drawn with Bold text on (Bold text off draws it 300 lighter), as
 * the font size and Bold text are now; unchanged when it is so already */
static void
set_style (PangoLayout *layout, const char *family, double size, int weight, gboolean italic)
{
  g_autoptr(PangoFontDescription) font = pango_font_description_from_string (vibeos_font_families (family));

  pango_font_description_set_absolute_size (font, vibeos_sp (size) * PANGO_SCALE);
  pango_font_description_set_weight (font, vibeos_font_weight (weight - 300));
  if (italic)
    pango_font_description_set_style (font, PANGO_STYLE_ITALIC);
  pango_layout_set_font_description (layout, font);
}

static PangoLayout *
new_layout (AnswerView *self, const char *family, double size, int weight, gboolean italic)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);

  set_style (layout, family, size, weight, italic);
  return layout;
}

static double
layout_height (PangoLayout *layout)
{
  int width, height;

  pango_layout_get_size (layout, &width, &height);
  return height / (double) PANGO_SCALE;
}

static double
layout_width (PangoLayout *layout)
{
  int width, height;

  pango_layout_get_size (layout, &width, &height);
  return width / (double) PANGO_SCALE;
}

static double
roboto_box (PangoLayout *layout, double size)
{
  return ROBOTO_PAD_TOP (size) + layout_height (layout) + ROBOTO_PAD_BOTTOM (size);
}

/* a single line, ellipsized at the end when it is wider than @width */
static void
single_line (PangoLayout *layout, double width)
{
  pango_layout_set_width (layout, (int) (width * PANGO_SCALE));
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
}

/* the largest size from NAME_SIZE down to NAME_MIN_SIZE at which the name fits on one line; below that it is
 * ellipsized */
static void
fit_name (AnswerView *self, double width)
{
  double size;

  pango_layout_set_width (self->name, -1);
  pango_layout_set_ellipsize (self->name, PANGO_ELLIPSIZE_NONE);
  for (size = NAME_SIZE; size > NAME_MIN_SIZE; size--)
    {
      set_style (self->name, NAME_FAMILY, size, 700, FALSE);
      if (layout_width (self->name) <= width)
        break;
    }
  set_style (self->name, NAME_FAMILY, size, 700, FALSE);
  single_line (self->name, width);
  self->name_size = vibeos_sp (size);
}

/* the hints may take two lines in the puck's area's width */
static void
hint_lines (PangoLayout *layout, double width)
{
  pango_layout_set_width (layout, (int) (width * PANGO_SCALE));
  pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
}

static void
draw_layout (GtkSnapshot *snapshot, PangoLayout *layout, double x, double y, double alpha)
{
  GdkRGBA white = vibeos_color_alpha (VIBEOS_WHITE, alpha);

  if (alpha <= 0)
    return;
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x, y));
  gtk_snapshot_append_layout (snapshot, layout, &white);
  gtk_snapshot_restore (snapshot);
}

/* ---- where things are ----------------------------------------------------------------------------------------- */

typedef struct
{
  /* the contact grid's rows, top to bottom, each its top edge (px, before the entry slide) */
  double status_y, name_y, bottom_y, data_y, data_bottom;
  /* the puck's resting places */
  double answer_y, puck_cy, reject_y;
  double side_x, side_y;
} Geometry;

static void
measure_geometry (AnswerView *self, Geometry *g)
{
  double height = gtk_widget_get_height (GTK_WIDGET (self)), width = gtk_widget_get_width (GTK_WIDGET (self));
  double hint_box = roboto_box (self->reject_text, HINT_PX);

  g->status_y = GRID_TOP;
  g->name_y = g->status_y + roboto_box (self->status, STATUS_PX) + ROW_GAP;
  g->bottom_y = g->name_y + GSF_PAD_TOP (self->name_size) + layout_height (self->name) + GSF_PAD_BOTTOM (self->name_size)
                + ROW_GAP;
  g->data_y = g->bottom_y + roboto_box (self->bottom, STATUS_PX);
  g->data_bottom = height - SPACER;

  /* the puck's column is anchored at the foot: reject hint, puck, answer hint, from the bottom up */
  g->reject_y = height - REJECT_GAP - hint_box;
  g->puck_cy = g->reject_y - PUCK_GAP - PUCK_BOX / 2.0;
  g->answer_y = g->puck_cy - PUCK_BOX / 2.0 - ANSWER_GAP - roboto_box (self->answer_text, HINT_PX);

  g->side_x = width - SIDE_BOX / 2.0;
  g->side_y = height - SIDE_BOX / 2.0;
}

/* ---- the puck's states ---------------------------------------------------------------------------------------- */

static void set_state (AnswerView *self, AnimState state);
static void side_reset (AnswerView *self, gboolean animate);
static void side_hide (AnswerView *self);
static void restore_hint (AnswerView *self);

/* every state animation stops where it is; the shiver ends at rest */
static void
end_animation (AnswerView *self)
{
  /* a settle cut short does not lead anywhere */
  if (self->phase == STATE_SETTLE && self->phase_end)
    self->after_settle = STATE_NONE;
  cancel_group (self, GROUP_METHOD);
  self->phase = STATE_NONE;
  self->phase_end = 0;
  self->vibration_start = 0;
  self->puck_x = 0;
}

static void
start_phase (AnswerView *self, AnimState phase, guint duration)
{
  self->phase = phase;
  self->phase_end = now_us (self) + duration * 1000;
  ensure_tick (self);
}

/* the side icon back to rest, the window's colour back */
static void
reset_answer_progress (AnswerView *self)
{
  side_reset (self, TRUE);
  self->background = 0;
}

/* the puck's colours back, everything it touched animating home */
static void
reset_touch_state (AnswerView *self)
{
  tween (self, &self->puck_sx, NAN, 1, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
  tween (self, &self->puck_sy, NAN, 1, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
  tween (self, &self->bg_scale, NAN, 1, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
  self->puck_progress = 0;
  self->icon_tint = rgb (ANSWER_ICON, 1);
  tween (self, &self->icon_rotation, NAN, 0, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
  reset_answer_progress (self);
  tween (self, &self->text_alpha, NAN, 1, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
  tween (self, &self->puck_alpha, NAN, 1, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
  tween (self, &self->icon_alpha, NAN, 1, 0, 300, EASE_ACCELERATE_DECELERATE, GROUP_PROPERTY);
}

/* ENTRY: the puck flies up from below the screen, overshoots and settles; the hint text rides up with it */
static void
start_entry (AnswerView *self)
{
  end_animation (self);
  /* the text up, fast-out-slow-in, and down on the default curve */
  tween (self, &self->text_y, 192, -20, 0, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->text_y, -20, 0, 1500, 1333, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  /* the reject hint shows, 333 ms after the puck is up */
  self->reject_alpha = 0;
  tween (self, &self->reject_alpha, NAN, 1, 1833, 667, EASE_FAST_OUT_LINEAR_IN, GROUP_METHOD);
  tween (self, &self->reject_y, -8, 0, 1833, 667, EASE_FAST_OUT_LINEAR_IN, GROUP_METHOD);
  /* the puck up, then down */
  tween (self, &self->puck_y, 400, -12, 0, 1500, EASE_PATH_0001, GROUP_METHOD);
  tween (self, &self->puck_y, -12, 0, 1500, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  /* the disc swells, then shrinks back */
  tween (self, &self->bg_scale, 0.33, 1.1, 0, 1333, EASE_PATH_4001, GROUP_METHOD);
  tween (self, &self->bg_scale, 1.1, 1, 1500, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  self->vibration_start = now_us (self);
  start_phase (self, STATE_ENTRY, 1500 + 1333);
}

/* BOUNCE, one 3 s breath: the puck and its text hop 42 px and back, the disc swells, the
 * reject hint fades out and back in. It starts again when it ends, for as long as the state lasts. */
static void
start_bounce (AnswerView *self)
{
  end_animation (self);
  /* up, after 167 ms */
  tween (self, &self->text_y, 0, -42, 167, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->reject_alpha, NAN, 0, 167, 667, EASE_FAST_OUT_LINEAR_IN, GROUP_METHOD);
  tween (self, &self->reject_y, 0, -8, 167, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->puck_y, NAN, -42, 167, 1500, EASE_PATH_4001, GROUP_METHOD);
  tween (self, &self->bg_scale, 1, 1.0625, 167, 1333, EASE_PATH_4001, GROUP_METHOD);
  /* down, once the puck is up */
  tween (self, &self->puck_y, NAN, 0, 1667, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->text_y, -42, 0, 1667, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->bg_scale, 1.0625, 1, 1667, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->reject_alpha, NAN, 1, 1667 + 333, 667, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->reject_y, -8, 0, 1667, 1333, EASE_FAST_OUT_SLOW_IN, GROUP_METHOD);
  self->vibration_start = now_us (self);
  start_phase (self, STATE_BOUNCE, 3000);
}

/* SETTLE: 100 ms to rest after a swipe, then on to the bounce or the hint */
static void
start_settle (AnswerView *self)
{
  end_animation (self);
  tween (self, &self->bg_scale, NAN, 1, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->icon_rotation, NAN, 0, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->text_alpha, NAN, 1, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->puck_alpha, NAN, 1, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->icon_alpha, NAN, 1, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->puck_x, NAN, 0, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->puck_y, NAN, 0, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  start_phase (self, STATE_SETTLE, 100);
}

/* HINT, after a tap: the puck squashes, jumps 60 px and bounces back, and "Swipe down to reject" shows for 2 s */
static void
start_hint (AnswerView *self)
{
  double text_offset = 60 + (1.15 - 1) * PUCK;

  end_animation (self);
  reset_touch_state (self);
  /* the puck squashes and springs back (pivot at the foot), and goes back to its place */
  tween (self, &self->puck_sy, NAN, 0.95, 0, 100, EASE_DECELERATE, GROUP_METHOD);
  tween (self, &self->puck_sy, 0.95, 1, 100, 100, EASE_ACCELERATE, GROUP_METHOD);
  tween (self, &self->puck_sx, NAN, 1.05, 0, 100, EASE_DECELERATE, GROUP_METHOD);
  tween (self, &self->puck_sx, 1.05, 1, 100, 100, EASE_ACCELERATE, GROUP_METHOD);
  self->pivot_bottom_until = now_us (self) + 200 * 1000;
  tween (self, &self->puck_y, NAN, 0, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  tween (self, &self->puck_x, NAN, 0, 0, 100, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  /* up, after the squash (200 ms) */
  tween (self, &self->text_y, NAN, -text_offset, 200, 200, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->puck_y, NAN, -60, 200, 200, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->bg_scale, 1, 1.15, 200, 200, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->reject_y, NAN, 8, 200, 200, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->reject_alpha, NAN, 1, 200, 200, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  /* down, once the puck is up (400 ms; the puck on the bounce curve) */
  tween (self, &self->text_y, NAN, 0, 400, 400, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->puck_y, NAN, 0, 400, 400, EASE_BOUNCE, GROUP_METHOD);
  tween (self, &self->bg_scale, 1.15, 1, 400, 200, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  tween (self, &self->reject_y, NAN, 0, 400, 400, EASE_LINEAR_OUT_SLOW_IN, GROUP_METHOD);
  /* the reject hint hides after 2 s */
  tween (self, &self->reject_alpha, NAN, 0, 2000, 300, EASE_ACCELERATE_DECELERATE, GROUP_METHOD);
  start_phase (self, STATE_HINT, 2000 + 300);
}

/* HINT and BOUNCE out of a swipe go through SETTLE first; nothing follows COMPLETED */
static void
set_state (AnswerView *self, AnimState state)
{
  if (state != STATE_HINT && self->state == state)
    return;
  if (self->state == STATE_COMPLETED)
    return;
  if ((state == STATE_HINT || state == STATE_BOUNCE) && self->state == STATE_SWIPE)
    {
      self->after_settle = state;
      state = STATE_SETTLE;
    }
  self->state = state;
  switch (state)
    {
    case STATE_ENTRY:
      start_entry (self);
      break;
    case STATE_BOUNCE:
      start_bounce (self);
      break;
    case STATE_SWIPE:
      /* the swipe follows the finger */
      reset_touch_state (self);
      end_animation (self);
      break;
    case STATE_SETTLE:
      start_settle (self);
      break;
    case STATE_HINT:
      start_hint (self);
      break;
    case STATE_COMPLETED:
      end_animation (self);
      break;
    case STATE_NONE:
    default:
      break;
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* a state animation ran to its end */
static void
on_phase_end (AnswerView *self)
{
  AnimState phase = self->phase, next;

  self->phase = STATE_NONE;
  self->phase_end = 0;
  switch (phase)
    {
    case STATE_ENTRY:
      if (self->state == STATE_ENTRY)
        set_state (self, STATE_BOUNCE);
      break;
    case STATE_BOUNCE:
      /* a new breath once the last has ended */
      if (self->state == STATE_BOUNCE)
        start_bounce (self);
      break;
    case STATE_SETTLE:
      next = self->after_settle;
      self->after_settle = STATE_NONE;
      if (next != STATE_NONE)
        set_state (self, next);
      break;
    case STATE_HINT:
      if (self->state == STATE_HINT)
        set_state (self, STATE_BOUNCE);
      break;
    default:
      break;
    }
}

/* the shiver: ±1 px sideways, ramping up at 583 ms, full until 1583 ms, gone by 1833 ms. Its
 * sine runs at 80 radians a millisecond, far above the frame rate, so what shows is a jitter. */
static double
vibration (double ms)
{
  double slider = 0;

  if (ms > 583 && ms < 750)
    slider = spongy_curve (SPONGY_FAST_OUT_SLOW_IN, (ms - 583) / 167);
  else if (ms >= 750 && ms <= 1583)
    slider = 1;
  else if (ms > 1583 && ms < 1833)
    slider = 1 - spongy_curve (SPONGY_FAST_OUT_SLOW_IN, (ms - 1583) / 250);
  return slider * sin (ms * 80 * slider);
}

/* ---- the swipe ------------------------------------------------------------------------------------------------ */

static double
lerp (double a, double b, double t)
{
  return a + (b - a) * t;
}

/* as the swipe goes on, the window fades on a decline, the contact grid fades and shrinks from a
 * quarter of the way on, and the side icon goes */
static void
on_answer_progress (AnswerView *self, double p)
{
  double header = MAX (0, (fabs (p) - 1) / (1 - 0.25) + 1);

  self->background = !self->waiting && p < 0 ? -p : 0;
  self->grid_alpha = lerp (self->grid_alpha, 1 - header, 0.5);
  self->grid_scale = lerp (self->grid_scale, lerp (1, 0.75, header), 0.5);
  if (fabs (p) >= 0.0001)
    {
      side_hide (self);
      restore_hint (self);
    }
}

/* each value moves halfway toward where the progress puts it */
static void
update_swipe (AnswerView *self)
{
  double p = CLAMP (self->progress, -1, 1), a = fabs (p);
  gboolean accepting = p >= 0;
  double text_alpha = MAX (0, 1 - a * 9);

  cancel_values (self, &self->text_alpha, &self->text_y);
  cancel_values (self, &self->icon_rotation, &self->icon_alpha);
  self->text_alpha = lerp (self->text_alpha, text_alpha, 0.5);
  self->reject_alpha = lerp (self->reject_alpha, MIN (text_alpha, self->reject_alpha), 0.5);
  self->text_y = lerp (self->text_y, 0, 0.5);
  self->puck_progress = p;
  self->icon_rotation = lerp (self->icon_rotation, accepting ? 0 : a * 135, 0.5);
  self->icon_tint = rgb (ANSWER_ICON, 1 - MIN (1, a * 4));
  self->puck_y = lerp (self->puck_y, -p * (accepting ? THRESHOLD : 24), 0.5);
  on_answer_progress (self, p);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
set_progress (AnswerView *self, double progress)
{
  if (fabs (progress) > HINT_MOVE)
    self->hint_distance_exceeded = TRUE;
  self->progress = progress;
  if (self->state == STATE_SWIPE)
    update_swipe (self);
}

/* answer or decline: the puck goes, the call is answered or declined (once) */
static void
perform (AnswerView *self, gboolean accept)
{
  set_state (self, STATE_COMPLETED);
  if (accept && !self->answer_clicked)
    {
      self->answer_clicked = TRUE;
      calls_client_answer (calls_client_get (), self->call);
    }
  else if (!accept && !self->reject_clicked)
    {
      self->reject_clicked = TRUE;
      calls_client_decline (calls_client_get (), self->call);
    }
}

/* the finger let go: the puck commits or goes home */
static void
on_move_ended (AnswerView *self)
{
  if (self->progress == 0)
    {
      set_state (self, self->hint_distance_exceeded ? STATE_BOUNCE : STATE_HINT);
      reset_touch_state (self);
      reset_answer_progress (self);
    }
  else
    {
      self->touch_enabled = FALSE;
      perform (self, self->progress > 0);
    }
}

static double
y_to_progress (AnswerView *self, double y)
{
  gboolean below = y > self->zero_y;
  double nearest = below ? self->reject_line : self->accept_line;

  if (nearest == self->zero_y)
    return 0;
  return CLAMP ((y - self->zero_y) / (nearest - self->zero_y) * (below ? -1 : 1), -1, 1);
}

static FlingTarget
fling_target (AnswerView *self, double y, double velocity)
{
  double progress = y_to_progress (self, y), min = MIN_FLING;
  gboolean same_direction;

  if (velocity > 0)
    min *= 2;                   /* a reject needs a firmer fling */
  if (fabs (velocity) < min)
    {
      if (fabs (progress) > SWIPE_RECENTER)
        return progress > 0 ? TARGET_ACCEPT : TARGET_REJECT;
      return TARGET_CENTER;
    }
  same_direction = (velocity < 0) == (progress > 0);
  if (!same_direction && fabs (progress) >= FLING_RECENTER)
    return TARGET_CENTER;
  return velocity < 0 ? TARGET_ACCEPT : TARGET_REJECT;
}

/* the progress animated to its target. The distance is measured in progress against a speed in
 * pixels a second, so a real fling takes a frame; a release without speed takes 350 ms */
static void
fling (AnswerView *self, double velocity, FlingTarget target, gboolean falsing)
{
  self->flinging = TRUE;
  self->fling_from = self->progress;
  self->fling_to = target == TARGET_ACCEPT ? 1 : target == TARGET_REJECT ? -1 : 0;
  self->fling_start = now_us (self);
  if (velocity == 0 || (target == TARGET_CENTER && falsing))
    {
      self->fling_duration = 350 * 1000;
      self->fling_ease = EASE_FAST_OUT_SLOW_IN;
    }
  else
    {
      self->fling_duration = 1;
      self->fling_ease = EASE_LINEAR_OUT_SLOW_IN;
    }
  ensure_tick (self);
}

static void
end_motion (AnswerView *self, double y, double t_ms, gboolean cancel)
{
  if ((self->tracking && self->slop_exceeded) || fabs (y - self->initial_y) > TOUCH_SLOP || cancel)
    {
      float vx, vy;
      double vector;
      gboolean false_touch = !self->above_falsing;

      spongy_velocity_get (&self->velocity, t_ms, &vx, &vy);
      vector = copysign (hypot (vx, vy), vy);
      self->tracking = FALSE;
      fling (self, vy, false_touch || !self->slop_exceeded || cancel ? TARGET_CENTER : fling_target (self, y, vector),
             false_touch);
    }
  else
    {
      self->tracking = FALSE;
      set_progress (self, 0);
      on_move_ended (self);
    }
}

/* ---- the side icon -------------------------------------------------------------------------------------------- */

static gboolean
side_visible (AnswerView *self)
{
  return self->other_call && !self->side_done;
}

/* the side icon's circle animated to @radius */
static void
side_animate (AnswerView *self, double radius, guint delay, guint duration, Ease e)
{
  self->side_anim = TRUE;
  self->side_from = self->side_radius;
  self->side_to = radius;
  self->side_start = now_us (self) + delay * 1000;
  self->side_duration = MAX (duration, 1) * 1000;
  self->side_ease = e;
  ensure_tick (self);
}

/* the circle comes in over 80 ms and goes over up to 200 ms; in between it follows at once */
static void
side_set_radius (AnswerView *self, double radius)
{
  gboolean hidden = !self->side_anim && self->side_radius == 0, now_hidden = radius == 0;

  if (hidden == now_hidden && !self->side_anim)
    self->side_radius = radius;
  else if (hidden != now_hidden)
    side_animate (self, radius, 0, now_hidden ? 200 : 80,
                  now_hidden ? EASE_FAST_OUT_LINEAR_IN : EASE_LINEAR_OUT_SLOW_IN);
  else
    self->side_to = radius;
}

/* the icon grows and brightens as the swipe goes on */
static void
side_set_icon (AnswerView *self, double alpha)
{
  self->side_icon_scale = MIN (alpha / SIDE_ALPHA * 0.2 + 0.8, 1.5);
  self->side_icon_alpha = MIN (alpha, 1);
}

static double
side_radius_for (double translation)
{
  return translation <= TOUCH_SLOP ? 0 : (translation - TOUCH_SLOP) * 0.25 + SIDE_MIN_RADIUS;
}

static void
side_set_translation (AnswerView *self, double translation)
{
  double amount = fabs (translation), alpha = amount / SIDE_TRIGGER;

  self->side_translation = MIN (0, translation);
  side_set_radius (self, side_radius_for (amount));
  side_set_icon (self, alpha + MAX (0, 1 - alpha) * SIDE_ALPHA);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* reset: the icon back at rest, its circle gone */
static void
side_reset (AnswerView *self, gboolean animate)
{
  if (self->side_finishing)
    return;
  self->side_hint_phase = 0;
  self->side_translation = 0;
  if (animate)
    side_set_radius (self, 0);
  else
    {
      self->side_anim = FALSE;
      self->side_radius = 0;
    }
  side_set_icon (self, SIDE_ALPHA);
}

/* a swipe of the puck has begun: the side icon goes */
static void
side_hide (AnswerView *self)
{
  if (self->side_finishing)
    return;
  self->side_hint_phase = 0;
  side_set_radius (self, 0);
  side_set_icon (self, 0);
}

/* the commit: the circle covers the screen, the icon fades, then the call is answered and the other ended */
static void
side_commit (AnswerView *self)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self)), height = gtk_widget_get_height (GTK_WIDGET (self));
  Geometry g;

  measure_geometry (self, &g);
  self->side_finishing = TRUE;
  self->side_hint_phase = 0;
  side_animate (self, hypot (MAX (g.side_x, width - g.side_x), MAX (g.side_y, height - g.side_y)), 0, 300,
                EASE_FAST_OUT_SLOW_IN);
  self->side_icon_alpha = 0;
}

static gboolean
on_hint_restore (gpointer data)
{
  AnswerView *self = data;

  self->hint_restore = 0;
  restore_hint (self);
  return G_SOURCE_REMOVE;
}

/* a tap on the icon: the circle pulses out to 60 px and back, and the puck's hint says what the icon does */
static void
side_hint (AnswerView *self)
{
  self->side_hint_phase = 1;
  side_animate (self, SIDE_HINT_GROW, 0, 200, EASE_LINEAR_OUT_SLOW_IN);
  g_free (self->hint);
  self->hint = g_strdup (_("Swipe from icon to answer and end ongoing call"));
  pango_layout_set_text (self->answer_text, self->hint, -1);
  g_clear_handle_id (&self->hint_restore, g_source_remove);
  self->hint_restore = g_timeout_add (SIDE_HINT_MS, on_hint_restore, self);
}

/* one frame of the circle's own animation */
static void
side_frame (AnswerView *self, gint64 now)
{
  double f;

  if (!self->side_anim || now < self->side_start)
    return;
  f = CLAMP ((now - self->side_start) / (double) self->side_duration, 0, 1);
  self->side_radius = lerp (self->side_from, self->side_to, ease (self->side_ease, f));
  if (self->side_hint_phase)
    {
      /* the icon follows the circle as if it were being swiped */
      double translation = self->side_radius > SIDE_MIN_RADIUS ? (self->side_radius - SIDE_MIN_RADIUS) / 0.25 + TOUCH_SLOP
                                                               : 0;
      double alpha = translation / SIDE_TRIGGER;

      side_set_icon (self, alpha + MAX (0, 1 - alpha) * SIDE_ALPHA);
    }
  if (f < 1)
    return;
  self->side_anim = FALSE;
  if (self->side_hint_phase == 1)
    {
      /* held open 500 ms, then back over 350 ms */
      self->side_hint_phase = 2;
      side_animate (self, 0, 500, 350, EASE_FAST_OUT_LINEAR_IN);
    }
  else if (self->side_hint_phase == 2)
    self->side_hint_phase = 0;
  else if (self->side_finishing)
    {
      self->side_finishing = FALSE;
      self->side_done = TRUE;
      self->touch_enabled = FALSE;
      set_state (self, STATE_COMPLETED);
      if (!self->answer_clicked)
        {
          self->answer_clicked = TRUE;
          calls_client_answer_and_release (calls_client_get (), self->call);
        }
    }
}

/* a release: past 110 px it commits, unless flicked back; otherwise it snaps home */
static void
side_end (AnswerView *self, double x, double y, double t_ms, gboolean cancel)
{
  float vx, vy;
  double bx = x - self->side_down_x, by = y - self->side_down_y, length = hypot (bx, by), velocity;
  gboolean snap_back, wrong_way;

  spongy_velocity_get (&self->side_velocity, t_ms, &vx, &vy);
  /* the speed along the swipe, positive toward the left (the right icon's way) */
  velocity = length > 0 ? -(vx * bx + vy * by) / length : 0;
  snap_back = fabs (self->side_translation) < fabs (self->side_translation_on_down) + SIDE_TRIGGER;
  wrong_way = velocity * self->side_translation < 0;
  snap_back |= fabs (velocity) > SIDE_MIN_FLING && wrong_way;
  self->side_touch = FALSE;
  if (snap_back || cancel)
    side_reset (self, TRUE);
  else
    side_commit (self);
  /* a tap: the hint */
  if (!self->side_slop && !cancel)
    side_hint (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* what the puck's hint says while another call is up */
static void
restore_hint (AnswerView *self)
{
  g_clear_handle_id (&self->hint_restore, g_source_remove);
  g_clear_pointer (&self->hint, g_free);
  if (self->other_call)
    {
      if (self->held_call)
        self->hint = g_strdup (_("Swipe up to answer and end call on hold"));
      else if (self->can_hold)
        self->hint = g_strdup (_("Swipe up to answer and hold ongoing call"));
    }
  pango_layout_set_text (self->answer_text, self->hint ? self->hint : _("Swipe up to answer"), -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- touch ---------------------------------------------------------------------------------------------------- */

static double
event_ms (GtkGesture *gesture)
{
  return gtk_event_controller_get_current_event_time (GTK_EVENT_CONTROLLER (gesture));
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, AnswerView *self)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self));
  Geometry g;

  measure_geometry (self, &g);
  if (!self->touch_enabled || self->state == STATE_COMPLETED)
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  /* the two halves: a double tap on one acts (in Vision help a sighted helper can answer too); no swipe */
  if (halves (self))
    {
      graphene_rect_t answer, decline;
      int half;

      vision_halves (self, &answer, &decline);
      half = graphene_rect_contains_point (&answer, &GRAPHENE_POINT_INIT (x, y)) ? 1
             : graphene_rect_contains_point (&decline, &GRAPHENE_POINT_INIT (x, y)) ? -1 : 0;
      /* not the hand that picks the phone up as it starts ringing */
      half = answer_taps_down (&self->taps, half, g_get_monotonic_time ());
      /* Two big buttons: a second press in time keeps "Tap again" for as long as it is held */
      if (self->mode == ANSWER_MODE_BUTTONS && answer_taps_second_down (&self->taps))
        {
          g_clear_handle_id (&self->v_armed_id, g_source_remove);
          self->v_held = TRUE;
          gtk_widget_queue_draw (GTK_WIDGET (self));
        }
      gtk_gesture_set_state (GTK_GESTURE (gesture), half ? GTK_EVENT_SEQUENCE_CLAIMED : GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  /* a touch on the side icon is taken before the puck sees it */
  if (side_visible (self) && !self->side_finishing && hypot (x - g.side_x, y - g.side_y) <= SIDE_TOUCH / 2.0)
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      self->side_touch = TRUE;
      self->side_slop = FALSE;
      self->side_hint_phase = 0;
      self->side_anim = FALSE;
      self->side_down_x = x;
      self->side_down_y = y;
      self->side_translation_on_down = self->side_translation;
      spongy_velocity_clear (&self->side_velocity);
      spongy_velocity_add (&self->side_velocity, event_ms (GTK_GESTURE (gesture)), x, y);
      return;
    }
  /* the puck's area: inside its side margins, below the dead zone at the top */
  if (x < METHOD_SIDE || x > width - METHOD_SIDE || y < DEAD_ZONE_TOP)
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  /* the drag starts */
  self->initial_y = self->last_y = y;
  self->hint_distance_exceeded = FALSE;
  if (self->progress <= 0.25)
    {
      self->accept_line = MAX (0, y - THRESHOLD);
      self->reject_line = MIN (gtk_widget_get_height (GTK_WIDGET (self)), y + THRESHOLD);
      self->zero_y = y;
    }
  self->above_falsing = FALSE;
  spongy_velocity_clear (&self->velocity);
  spongy_velocity_add (&self->velocity, event_ms (GTK_GESTURE (gesture)), x, y);
  /* a touch that catches the puck in flight is a swipe already */
  self->slop_exceeded = self->flinging;
  self->flinging = FALSE;
  self->tracking = TRUE;
  set_state (self, STATE_SWIPE);
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, AnswerView *self)
{
  double x, y;

  gtk_gesture_drag_get_start_point (gesture, &x, &y);
  x += dx;
  y += dy;
  if (self->side_touch)
    {
      double distance = hypot (x - self->side_down_x, y - self->side_down_y);

      spongy_velocity_add (&self->side_velocity, event_ms (GTK_GESTURE (gesture)), x, y);
      if (distance > TOUCH_SLOP)
        self->side_slop = TRUE;
      side_set_translation (self, MIN (0, self->side_translation_on_down - distance));
      return;
    }
  if (!self->tracking)
    return;
  self->last_y = y;
  if (fabs (y - self->initial_y) > TOUCH_SLOP)
    self->slop_exceeded = TRUE;
  if (fabs (y - self->initial_y) >= FALSING)
    self->above_falsing = TRUE;
  set_progress (self, y_to_progress (self, y));
  spongy_velocity_add (&self->velocity, event_ms (GTK_GESTURE (gesture)), x, y);
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, AnswerView *self)
{
  double x, y;

  gtk_gesture_drag_get_start_point (gesture, &x, &y);
  x += dx;
  y += dy;
  if (self->taps.down_half)
    {
      graphene_rect_t answer, decline;
      int half = self->taps.down_half, released_on;
      gint64 now = g_get_monotonic_time ();
      gboolean held = self->v_held;

      self->v_held = FALSE;
      vision_halves (self, &answer, &decline);
      released_on = graphene_rect_contains_point (&answer, &GRAPHENE_POINT_INIT (x, y)) ? 1
                    : graphene_rect_contains_point (&decline, &GRAPHENE_POINT_INIT (x, y)) ? -1 : 0;
      switch (halves (self) ? answer_taps_up (&self->taps, released_on, hypot (dx, dy), now) : ANSWER_TAPS_NONE)
        {
        case ANSWER_TAPS_ACT:
          vision_arm (self, 0);
          g_message ("answer: a half double-tapped (%s): %s",
                     self->mode == ANSWER_MODE_VISION ? "Vision help" : "Two big buttons",
                     half > 0 ? "answer" : "decline");
          answer_view_perform (self, half > 0);
          break;
        case ANSWER_TAPS_ARMED:
          vision_tick ();
          vision_arm (self, half);
          break;
        case ANSWER_TAPS_NONE:
        default:
          /* not a tap (too long, moved, let go elsewhere): a second press that was keeping "Tap again" lets it go */
          self->taps.tap_at = 0;
          if (held)
            vision_arm (self, 0);
          break;
        }
      return;
    }
  if (self->side_touch)
    {
      spongy_velocity_add (&self->side_velocity, event_ms (GTK_GESTURE (gesture)), x, y);
      side_end (self, x, y, event_ms (GTK_GESTURE (gesture)), FALSE);
      return;
    }
  if (!self->tracking)
    return;
  spongy_velocity_add (&self->velocity, event_ms (GTK_GESTURE (gesture)), x, y);
  end_motion (self, y, event_ms (GTK_GESTURE (gesture)), FALSE);
}

static void
on_drag_cancel (GtkGesture *gesture, GdkEventSequence *sequence, AnswerView *self)
{
  answer_taps_cancel (&self->taps);
  if (self->v_held)
    {
      self->v_held = FALSE;
      vision_arm (self, 0);
    }
  if (self->side_touch)
    side_end (self, self->side_down_x, self->side_down_y, event_ms (gesture), TRUE);
  else if (self->tracking)
    end_motion (self, self->last_y, event_ms (gesture), TRUE);
}

/* ---- the frame ------------------------------------------------------------------------------------------------ */

static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  AnswerView *self = ANSWER_VIEW (widget);
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  gboolean running;

  running = run_tweens (self, now);
  if (self->vibration_start)
    {
      double ms = (now - self->vibration_start) / 1000.0;

      self->puck_x = ms < 1833 ? vibration (ms) : 0;
      if (ms >= 1833)
        self->vibration_start = 0;
    }
  if (self->flinging)
    {
      double f = CLAMP ((now - self->fling_start) / (double) self->fling_duration, 0, 1);

      set_progress (self, lerp (self->fling_from, self->fling_to, ease (self->fling_ease, f)));
      if (f >= 1)
        {
          self->flinging = FALSE;
          on_move_ended (self);
        }
    }
  side_frame (self, now);
  if (self->phase_end && now >= self->phase_end)
    on_phase_end (self);
  gtk_widget_queue_draw (widget);

  running = running || self->n_tweens > 0 || self->phase_end || self->vibration_start || self->flinging
            || self->side_anim;
  if (!running)
    self->tick = 0;
  return running ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static void
ensure_tick (AnswerView *self)
{
  if (!self->tick && gtk_widget_get_mapped (GTK_WIDGET (self)))
    self->tick = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_tick, NULL, NULL);
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

static void
draw_centered (GtkSnapshot *snapshot, PangoLayout *layout, double width, double y, double alpha)
{
  PangoRectangle logical;

  /* the layout centres its line in its own width already: its logical box says where the line starts */
  pango_layout_get_pixel_extents (layout, NULL, &logical);
  draw_layout (snapshot, layout, round ((width - logical.width) / 2) - logical.x, y, alpha);
}

static void
draw_grid (AnswerView *self, GtkSnapshot *snapshot, const Geometry *g, double width, double height)
{
  /* each row slides up from half its offset in the column */
  double slide = 1 - self->entry;
  double alpha = self->grid_alpha * self->entry_alpha;
  double cy = GRID_TOP + (height - GRID_TOP) / 2;

  if (alpha <= 0)
    return;
  gtk_snapshot_save (snapshot);
  /* the contact grid's container scales about its centre */
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (width / 2, cy));
  gtk_snapshot_scale (snapshot, self->grid_scale, self->grid_scale);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-width / 2, -cy));
  gtk_snapshot_push_opacity (snapshot, alpha);
  draw_centered (snapshot, self->status, width, g->status_y + ROBOTO_PAD_TOP (STATUS_PX), TEXT_SECONDARY);
  draw_centered (snapshot, self->name, width,
                 g->name_y + (g->name_y - GRID_TOP) * 0.5 * slide + GSF_PAD_TOP (self->name_size), 1);
  draw_centered (snapshot, self->bottom, width,
                 g->bottom_y + (g->bottom_y - GRID_TOP) * 0.5 * slide + ROBOTO_PAD_TOP (STATUS_PX), TEXT_SECONDARY);
  if (self->photo && g->data_bottom - g->data_y >= AVATAR)
    avatar_snapshot (snapshot, GTK_WIDGET (self), width / 2,
                     (g->data_y + g->data_bottom) / 2 + (g->data_y - GRID_TOP) * 0.5 * slide, AVATAR, NULL, NULL,
                     self->photo);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_restore (snapshot);
}

static void
draw_puck (AnswerView *self, GtkSnapshot *snapshot, const Geometry *g, double width)
{
  double cx = width / 2 + self->puck_x, cy = g->puck_cy + self->puck_y;
  double pivot = self->pivot_bottom_until > now_us (self) ? PUCK_BOX / 2.0 : 0;
  double r = PUCK / 2.0 * self->bg_scale, a = fabs (self->puck_progress);
  GdkRGBA white = vibeos_color (VIBEOS_WHITE);
  GdkRGBA tint = self->puck_progress >= 0 ? rgb (ACCEPT_COLOR, 1) : palette_rgb (HANGUP_COLOR);
  GdkRGBA disc = vibeos_rgba_mix (&white, &tint, a);
  graphene_rect_t box = GRAPHENE_RECT_INIT (-r, -r, 2 * r, 2 * r);
  GskRoundedRect shape;
  GdkRGBA icon = self->icon_tint;
  GdkRGBA far = vibeos_color_alpha (VIBEOS_SHADOW, 0.18), near = vibeos_color_alpha (VIBEOS_SHADOW, 0.3);

  if (self->puck_alpha <= 0)
    return;
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy + pivot));
  gtk_snapshot_scale (snapshot, self->puck_sx, self->puck_sy);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (0, -pivot));
  gtk_snapshot_push_opacity (snapshot, self->puck_alpha);

  /* the disc's shadow, deeper while the finger is on it */
  gsk_rounded_rect_init_from_rect (&shape, &box, r);
  gtk_snapshot_append_outset_shadow (snapshot, &shape, &far, 0, self->tracking ? 6 : 4, 1, self->tracking ? 12 : 8);
  gtk_snapshot_append_outset_shadow (snapshot, &shape, &near, 0, 1, 0, 3);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &disc, &box);
  gtk_snapshot_pop (snapshot);

  /* the phone, turning toward "hang up" on a decline */
  icon.alpha *= self->icon_alpha;
  if (icon.alpha > 0)
    {
      gtk_snapshot_rotate (snapshot, self->icon_rotation);
      vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), "dialer-call-symbolic", -PUCK_ICON / 2.0, -PUCK_ICON / 2.0,
                         PUCK_ICON, &icon);
    }
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_restore (snapshot);
}

/* a colour between two: the channels mixed in linear light (gamma 2.2) */
static GdkRGBA
argb_evaluate (const GdkRGBA *a, const GdkRGBA *b, double t)
{
#define MIX(c) pow (pow (a->c, 2.2) + (pow (b->c, 2.2) - pow (a->c, 2.2)) * t, 1 / 2.2)
  return (GdkRGBA) { MIX (red), MIX (green), MIX (blue), a->alpha + (b->alpha - a->alpha) * t };
#undef MIX
}

static void
draw_side (AnswerView *self, GtkSnapshot *snapshot, const Geometry *g)
{
  /* the call screen is dark in either mode: white and black are its own, from libvibeos's fixed white and the
   * palettes' darkest tone */
  GdkRGBA white = vibeos_color (VIBEOS_WHITE), black = vibeos_palette_stop (VIBEOS_PALETTE_NEUTRAL1, 1000), icon;
  double size = SIDE_ICON * self->side_icon_scale;

  if (!self->other_call || (self->side_done && !self->side_finishing))
    return;
  if (self->side_radius > 0)
    {
      /* the circle's colour: half-white at the smallest circle, opaque from 1.5 times that */
      double fraction = 0.5 + 0.5 * CLAMP ((self->side_radius - SIDE_MIN_RADIUS) / (0.5 * SIDE_MIN_RADIUS), 0, 1);
      graphene_rect_t box = GRAPHENE_RECT_INIT (g->side_x - self->side_radius, g->side_y - self->side_radius,
                                                2 * self->side_radius, 2 * self->side_radius);
      GskRoundedRect circle;
      GdkRGBA fill = vibeos_color_alpha (VIBEOS_WHITE, fraction);

      gsk_rounded_rect_init_from_rect (&circle, &box, self->side_radius);
      gtk_snapshot_push_rounded_clip (snapshot, &circle);
      gtk_snapshot_append_color (snapshot, &fill, &box);
      gtk_snapshot_pop (snapshot);
    }
  /* the icon's colour: white to black as the circle grows to its smallest size */
  icon = argb_evaluate (&white, &black, MIN (1, self->side_radius / SIDE_MIN_RADIUS));
  icon.alpha = self->side_icon_alpha;
  if (icon.alpha > 0)
    vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), "dialer-end-answer-symbolic", g->side_x - size / 2,
                       g->side_y - size / 2, size, &icon);
}

/* ---- the two halves: the yellow screen (Vision help, Two big buttons) ----------------------------------------- */


/* one short tick: the tap was felt, and does nothing on its own */
static void
vision_tick (void)
{
  g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  GVariantBuilder pattern;

  if (!bus)
    return;
  g_variant_builder_init (&pattern, G_VARIANT_TYPE ("a(du)"));
  g_variant_builder_add (&pattern, "(du)", 1.0, 30);
  g_dbus_connection_call (bus, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback", "org.sigxcpu.Feedback.Haptic",
                          "Vibrate", g_variant_new ("(sa(du))", "vibeos.Dialer", &pattern), NULL,
                          G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* "Decline · Vol −": the key's name never split from itself, nor the dot from the word before it; the line may
 * break only after the dot */
static void
vision_label (PangoLayout *layout, const char *label)
{
  GString *text = g_string_new (NULL);
  const char *dot = strstr (label, "·");

  for (const char *p = label; *p; p++)
    if (*p == ' ' && dot && (p + 1 == dot || p > dot + strlen ("·")))
      g_string_append (text, "\u00a0");
    else
      g_string_append_c (text, *p);
  pango_layout_set_text (layout, text->str, -1);
  g_string_free (text, TRUE);
}

/* the halves: the bottom two thirds, answer above decline, as the rocker */
static void
vision_halves (AnswerView *self, graphene_rect_t *answer, graphene_rect_t *decline)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self)), height = gtk_widget_get_height (GTK_WIDGET (self));
  double top = height / 3, each = (height - top - V_MARGIN - V_GAP) / 2;

  *answer = GRAPHENE_RECT_INIT (V_MARGIN, top, width - 2 * V_MARGIN, each);
  *decline = GRAPHENE_RECT_INIT (V_MARGIN, top + each + V_GAP, width - 2 * V_MARGIN, each);
}

static void
vision_text (GtkSnapshot *snapshot, PangoLayout *layout, double x, double y, const GdkRGBA *colour)
{
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x, y));
  gtk_snapshot_append_layout (snapshot, layout, colour);
  gtk_snapshot_restore (snapshot);
}

static gboolean
vision_disarm (gpointer data)
{
  AnswerView *self = data;

  self->v_armed_id = 0;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  return G_SOURCE_REMOVE;
}

/* a first tap on a half (1 answer, -1 decline): for as long as the second tap may come (500 ms in Vision help, 2 s
 * with Two big buttons) it looks pressed and says "Tap again", so a helper who tapped once knows it was felt (ui-r4
 * addendum); 0: back as it was */
static void
vision_arm (AnswerView *self, int half)
{
  g_clear_handle_id (&self->v_armed_id, g_source_remove);
  self->v_held = FALSE;
  if (half)
    {
      pango_layout_set_text (self->v_again, half > 0 ? _("Tap again to answer") : _("Tap again to decline"), -1);
      self->v_armed_id = g_timeout_add (taps_timing (self)->double_ms, vision_disarm, self);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the halves' words and lines: Vision help's name the volume key and its speech, Two big buttons' the taps and the
 * keys (no speech there: Vibe does not announce the call) */
static void
vision_set_lines (AnswerView *self)
{
  if (self->mode == ANSWER_MODE_VISION)
    {
      /* TRANSLATORS: the answer screen in Vision help: the word, and the volume key that does it ("Vol +") */
      vision_label (self->v_answer, _("Answer · Vol +"));
      /* TRANSLATORS: the answer screen in Vision help; a double tap on this half answers too */
      pango_layout_set_text (self->v_answer_line, _("Volume up, or say answer, or double tap"), -1);
      /* TRANSLATORS: the answer screen in Vision help ("Vol −": the volume down key) */
      vision_label (self->v_decline, _("Decline · Vol −"));
      pango_layout_set_text (self->v_decline_line, _("Volume down, or say decline, or double tap"), -1);
      return;
    }
  /* TRANSLATORS: the answer screen with "Answer calls with: Two big buttons": the upper button's word */
  pango_layout_set_text (self->v_answer, C_("answer button", "Answer"), -1);
  /* TRANSLATORS: the answer screen with Two big buttons, under "Answer": two taps on the button, or the volume key */
  pango_layout_set_text (self->v_answer_line, _("Tap twice, or press volume up"), -1);
  /* TRANSLATORS: the answer screen with Two big buttons: the lower button's word */
  pango_layout_set_text (self->v_decline, C_("answer button", "Decline"), -1);
  pango_layout_set_text (self->v_decline_line, _("Tap twice, or press volume down"), -1);
}

/* `layout`'s font at `px` */
static void
set_px (PangoLayout *layout, double px)
{
  PangoFontDescription *font = pango_font_description_copy (pango_layout_get_font_description (layout));

  pango_font_description_set_absolute_size (font, px * PANGO_SCALE);
  pango_layout_set_font_description (layout, font);
  pango_font_description_free (font);
}

/* A half's word and line at the font size in effect, made smaller as far as their size at a font size of 1 until they
 * fit the half: no word wider than the text's room (a word is not broken while it can be made smaller), both within
 * `room_h`. At the sizes the screen was drawn for they fit as they are; a large font size (and Vision help's ×1.3)
 * spilled them over the half's edges, a long language's most of all. */
static void
vision_fit (PangoLayout *word, PangoLayout *line, double text_w, double room_h)
{
  double word_px = vibeos_sp (V_WORD_SIZE), line_px = vibeos_sp (V_LINE_SIZE);
  double word_min = MIN (word_px, V_WORD_SIZE), line_min = MIN (line_px, V_LINE_SIZE);

  for (;;)
    {
      gboolean last = word_px <= word_min && line_px <= line_min;
      PangoRectangle w, l;

      set_px (word, MAX (word_px, word_min));
      set_px (line, MAX (line_px, line_min));
      /* by words while it may still be made smaller, so that a word too long shows; broken inside it at the end */
      pango_layout_set_wrap (word, last ? PANGO_WRAP_WORD_CHAR : PANGO_WRAP_WORD);
      pango_layout_set_wrap (line, last ? PANGO_WRAP_WORD_CHAR : PANGO_WRAP_WORD);
      pango_layout_set_width (word, MAX (1, text_w) * PANGO_SCALE);
      pango_layout_set_width (line, MAX (1, text_w) * PANGO_SCALE);
      pango_layout_get_pixel_extents (word, NULL, &w);
      pango_layout_get_pixel_extents (line, NULL, &l);
      if (last || (w.width <= text_w && l.width <= text_w && w.height + 8 + l.height <= room_h))
        return;
      word_px *= V_FIT_STEP;
      line_px *= V_FIT_STEP;
    }
}

/* one half: its fill (and outline), the glyph, the word with the key's name, and what to do */
static void
vision_half (AnswerView *self, GtkSnapshot *snapshot, const graphene_rect_t *box, gboolean answer)
{
  GdkRGBA yellow, black = { 0, 0, 0, 1 };
  const GdkRGBA *fill = answer ? &black : &yellow, *ink = answer ? &yellow : &black;
  PangoLayout *word = answer ? self->v_answer : self->v_decline;
  gboolean armed = (self->v_armed_id || self->v_held) && self->taps.tap_half == (answer ? 1 : -1);
  PangoLayout *line = armed ? self->v_again : answer ? self->v_answer_line : self->v_decline_line;
  double text_x = box->origin.x + 24 + V_ICON + 20, text_w = box->size.width - (text_x - box->origin.x) - 20;
  double word_h, line_h, y;
  GskRoundedRect shape;

  gdk_rgba_parse (&yellow, V_YELLOW);
  gsk_rounded_rect_init_from_rect (&shape, box, V_RADIUS);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, fill, box);
  /* tapped once: pressed, the ink washed over it */
  if (armed)
    gtk_snapshot_append_color (snapshot, &(GdkRGBA) { ink->red, ink->green, ink->blue, answer ? 0.28 : 0.16 }, box);
  gtk_snapshot_pop (snapshot);
  /* decline: yellow on yellow, so a black outline (6 dp) */
  if (!answer)
    {
      GdkRGBA border[4] = { black, black, black, black };
      float widths[4] = { V_OUTLINE, V_OUTLINE, V_OUTLINE, V_OUTLINE };

      gtk_snapshot_append_border (snapshot, &shape, widths, border);
    }
  vision_fit (word, line, text_w, box->size.height - 2 * V_MARGIN);
  word_h = layout_height (word);
  line_h = layout_height (line);
  y = box->origin.y + (box->size.height - word_h - 8 - line_h) / 2;
  vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), answer ? "dialer-call-symbolic" : "dialer-call-end-symbolic",
                        box->origin.x + 24, box->origin.y + (box->size.height - V_ICON) / 2, V_ICON, ink);
  vision_text (snapshot, word, text_x, y, ink);
  vision_text (snapshot, line, text_x, y + word_h + 8, ink);
}

static void
vision_snapshot (AnswerView *self, GtkSnapshot *snapshot)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self)), height = gtk_widget_get_height (GTK_WIDGET (self));
  GdkRGBA yellow, black = { 0, 0, 0, 1 };
  graphene_rect_t answer, decline;
  double status_h, name_h, y;

  gdk_rgba_parse (&yellow, V_YELLOW);
  gtk_snapshot_append_color (snapshot, &yellow, &GRAPHENE_RECT_INIT (0, 0, width, height));
  /* the top third: "Incoming call" (28 sp) and who (54 sp), black */
  pango_layout_set_text (self->v_status, pango_layout_get_text (self->status), -1);
  pango_layout_set_text (self->v_name, pango_layout_get_text (self->name), -1);
  pango_layout_set_width (self->v_status, (width - 2 * V_MARGIN) * PANGO_SCALE);
  pango_layout_set_width (self->v_name, (width - 2 * V_MARGIN) * PANGO_SCALE);
  status_h = layout_height (self->v_status);
  name_h = layout_height (self->v_name);
  y = MAX (V_MARGIN, (height / 3 - status_h - 8 - name_h) / 2);
  vision_text (snapshot, self->v_status, V_MARGIN, y, &black);
  vision_text (snapshot, self->v_name, V_MARGIN, y + status_h + 8, &black);
  if (self->state == STATE_COMPLETED)
    return;
  vision_halves (self, &answer, &decline);
  vision_half (self, snapshot, &answer, TRUE);
  vision_half (self, snapshot, &decline, FALSE);
}

static void
answer_view_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  AnswerView *self = ANSWER_VIEW (widget);
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  graphene_rect_t all = GRAPHENE_RECT_INIT (0, 0, width, height);
  GdkRGBA background = palette_rgb (BACKGROUND);
  Geometry g;

  if (halves (self))
    {
      vision_snapshot (self, snapshot);
      return;
    }
  measure_geometry (self, &g);
  /* the window's background: blended toward black at 40 % opacity, alpha too, over what is behind (here black) */
  if (self->background > 0)
    {
      double t = self->background;
      GdkRGBA black = vibeos_palette_stop (VIBEOS_PALETTE_NEUTRAL1, 1000);

      gtk_snapshot_append_color (snapshot, &black, &all);
      background = (GdkRGBA) { background.red * (1 - t), background.green * (1 - t), background.blue * (1 - t),
                               1 - t + 0.4 * t };
    }
  gtk_snapshot_append_color (snapshot, &background, &all);

  draw_grid (self, snapshot, &g, width, height);
  if (self->state != STATE_COMPLETED)
    {
      draw_layout (snapshot, self->answer_text, METHOD_SIDE,
                   g.answer_y + self->text_y + ROBOTO_PAD_TOP (HINT_PX), self->text_alpha * TEXT_SECONDARY);
      draw_puck (self, snapshot, &g, width);
    }
  draw_layout (snapshot, self->reject_text, METHOD_SIDE, g.reject_y + self->reject_y + ROBOTO_PAD_TOP (HINT_PX),
               self->reject_alpha * TEXT_SECONDARY);
  draw_side (self, snapshot, &g);
}

static void
answer_view_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  AnswerView *self = ANSWER_VIEW (widget);

  /* the text at the font size and Bold text in effect (they may have changed since the last time) */
  set_style (self->status, ROBOTO, STATUS_SIZE, 700, FALSE);
  set_style (self->bottom, ROBOTO, STATUS_SIZE, 700, FALSE);
  set_style (self->answer_text, ROBOTO, HINT_SIZE, 700, TRUE);
  set_style (self->reject_text, ROBOTO, HINT_SIZE, 700, TRUE);
  single_line (self->status, width - 2 * GRID_SIDE);
  single_line (self->bottom, width - 2 * GRID_SIDE);
  fit_name (self, width - 2 * GRID_SIDE);
  hint_lines (self->answer_text, width - 2 * METHOD_SIDE);
  hint_lines (self->reject_text, width - 2 * METHOD_SIDE);
}

/* ---- the call ------------------------------------------------------------------------------------------------- */

static void
on_entry (AnswerView *self)
{
  /* the entry: the grid fades in (its alpha on the default curve) as its rows slide up (linear-out-slow-in) */
  self->entry = 0;
  self->entry_alpha = 0;
  tween (self, &self->entry, 0, 1, 0, ENTRY_MS, EASE_LINEAR_OUT_SLOW_IN, GROUP_FRAGMENT);
  tween (self, &self->entry_alpha, 0, 1, 0, ENTRY_MS, EASE_ACCELERATE_DECELERATE, GROUP_FRAGMENT);
}

static void
start_over (AnswerView *self)
{
  self->n_tweens = 0;
  self->state = STATE_NONE;
  self->after_settle = STATE_NONE;
  self->phase = STATE_NONE;
  self->phase_end = 0;
  self->answer_clicked = self->reject_clicked = FALSE;
  self->touch_enabled = TRUE;
  self->tracking = self->flinging = FALSE;
  self->progress = 0;
  self->side_done = self->side_finishing = self->side_touch = FALSE;
  self->text_y = self->reject_y = self->puck_x = self->puck_y = self->icon_rotation = 0;
  self->text_alpha = self->puck_alpha = self->icon_alpha = 1;
  self->reject_alpha = 0;
  self->puck_sx = self->puck_sy = self->bg_scale = 1;
  self->icon_tint = rgb (CALL_GREEN, 1);
  self->puck_progress = 0;
  self->grid_alpha = self->grid_scale = 1;
  self->background = 0;
  side_reset (self, FALSE);
  restore_hint (self);
  if (gtk_widget_get_mapped (GTK_WIDGET (self)))
    {
      on_entry (self);
      set_state (self, STATE_ENTRY);
    }
}

void
answer_view_set_call (AnswerView *self, const CallInfo *call, const Caller *caller)
{
  g_autofree char *bottom = caller_label_and_number (caller);
  gboolean same = self->call == call->id;

  self->call = call->id;
  self->waiting = call->state == CALL_STATE_CALL_WAITING;
  /* the top row: "Call from"; the bottom row: the number's kind and the number, for a contact */
  pango_layout_set_text (self->status, _("Call from"), -1);
  pango_layout_set_text (self->name, caller->name, -1);
  pango_layout_set_text (self->bottom, bottom ? bottom : "", -1);
  g_clear_object (&self->photo);
  self->photo = avatar_texture_from_bytes (caller->photo);
  gtk_widget_queue_resize (GTK_WIDGET (self));
  if (!same)
    {
      answer_taps_reset (&self->taps, taps_timing (self), g_get_monotonic_time ());
      vision_arm (self, 0);
      start_over (self);
    }
}

void
answer_view_perform (AnswerView *self, gboolean accept)
{
  if (self->state != STATE_COMPLETED)
    perform (self, accept);
}

void
answer_view_set_mode (AnswerView *self, AnswerMode mode)
{
  if (self->mode == mode)
    return;
  self->mode = mode;
  answer_taps_reset (&self->taps, taps_timing (self), g_get_monotonic_time ());
  vision_arm (self, 0);
  vision_set_lines (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

AnswerMode
answer_view_get_mode (AnswerView *self)
{
  return self->mode;
}

guint
answer_view_get_call (AnswerView *self)
{
  return self->call;
}

void
answer_view_set_other_call (AnswerView *self, gboolean other_call, gboolean can_hold, gboolean held_call)
{
  if (self->other_call == other_call && self->can_hold == can_hold && self->held_call == held_call)
    return;
  self->other_call = other_call;
  self->can_hold = can_hold;
  self->held_call = held_call;
  if (!self->hint_restore)
    restore_hint (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
answer_view_reset (AnswerView *self)
{
  start_over (self);
}

/* ---- GObject -------------------------------------------------------------------------------------------------- */

static void
answer_view_map (GtkWidget *widget)
{
  AnswerView *self = ANSWER_VIEW (widget);

  GTK_WIDGET_CLASS (answer_view_parent_class)->map (widget);
  /* shown: the entry, or the puck back at rest after a swipe the screen lost */
  if (self->state == STATE_NONE)
    {
      on_entry (self);
      set_state (self, STATE_ENTRY);
    }
  else if (self->state == STATE_SWIPE || self->state == STATE_HINT)
    {
      self->tracking = self->flinging = FALSE;
      self->progress = 0;
      set_state (self, STATE_BOUNCE);
      reset_touch_state (self);
    }
  ensure_tick (self);
}

static void
answer_view_unmap (GtkWidget *widget)
{
  AnswerView *self = ANSWER_VIEW (widget);

  if (self->tick)
    gtk_widget_remove_tick_callback (widget, self->tick);
  self->tick = 0;
  GTK_WIDGET_CLASS (answer_view_parent_class)->unmap (widget);
}

static void
answer_view_dispose (GObject *object)
{
  AnswerView *self = ANSWER_VIEW (object);

  g_clear_handle_id (&self->hint_restore, g_source_remove);
  g_clear_object (&self->status);
  g_clear_object (&self->name);
  g_clear_object (&self->bottom);
  g_clear_object (&self->answer_text);
  g_clear_object (&self->reject_text);
  g_clear_object (&self->v_status);
  g_clear_object (&self->v_name);
  g_clear_object (&self->v_answer);
  g_clear_object (&self->v_answer_line);
  g_clear_object (&self->v_decline);
  g_clear_object (&self->v_decline_line);
  g_clear_object (&self->v_again);
  g_clear_handle_id (&self->v_armed_id, g_source_remove);
  g_clear_object (&self->photo);
  g_clear_pointer (&self->hint, g_free);
  G_OBJECT_CLASS (answer_view_parent_class)->dispose (object);
}

static void
answer_view_class_init (AnswerViewClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = answer_view_dispose;
  widget_class->snapshot = answer_view_snapshot;
  widget_class->size_allocate = answer_view_size_allocate;
  widget_class->map = answer_view_map;
  widget_class->unmap = answer_view_unmap;
  gtk_widget_class_set_css_name (widget_class, "answer-view");
}

static void
answer_view_init (AnswerView *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();

  /* 700, not 400: the phone's Bold text setting is on */
  self->status = new_layout (self, ROBOTO, STATUS_SIZE, 700, FALSE);
  self->name = new_layout (self, NAME_FAMILY, NAME_SIZE, 700, FALSE);
  self->bottom = new_layout (self, ROBOTO, STATUS_SIZE, 700, FALSE);
  self->answer_text = new_layout (self, ROBOTO, HINT_SIZE, 700, TRUE);
  self->reject_text = new_layout (self, ROBOTO, HINT_SIZE, 700, TRUE);
  pango_layout_set_text (self->answer_text, _("Swipe up to answer"), -1);
  pango_layout_set_text (self->reject_text, _("Swipe down to reject"), -1);
  self->v_status = new_layout (self, ROBOTO, 28, 700, FALSE);
  self->v_name = new_layout (self, NAME_FAMILY, NAME_SIZE, 700, FALSE);
  self->v_answer = new_layout (self, ROBOTO, V_WORD_SIZE, 700, FALSE);
  self->v_answer_line = new_layout (self, ROBOTO, V_LINE_SIZE, 500, FALSE);
  self->v_decline = new_layout (self, ROBOTO, V_WORD_SIZE, 700, FALSE);
  self->v_decline_line = new_layout (self, ROBOTO, V_LINE_SIZE, 500, FALSE);
  self->v_again = new_layout (self, ROBOTO, V_LINE_SIZE, 700, FALSE);
  pango_layout_set_wrap (self->v_again, PANGO_WRAP_WORD_CHAR);
  vision_set_lines (self);
  pango_layout_set_alignment (self->v_status, PANGO_ALIGN_CENTER);
  pango_layout_set_alignment (self->v_name, PANGO_ALIGN_CENTER);
  pango_layout_set_wrap (self->v_status, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->v_name, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->v_answer, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->v_answer_line, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->v_decline, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->v_decline_line, PANGO_WRAP_WORD_CHAR);
  self->name_size = vibeos_sp (NAME_SIZE);
  self->touch_enabled = TRUE;
  self->grid_alpha = self->grid_scale = self->entry = self->entry_alpha = 1;
  self->text_alpha = self->puck_alpha = self->icon_alpha = 1;
  self->puck_sx = self->puck_sy = self->bg_scale = 1;
  self->icon_tint = rgb (CALL_GREEN, 1);
  self->side_icon_alpha = SIDE_ALPHA;
  self->side_icon_scale = 1;

  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (drag), 0);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_drag_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
answer_view_new (void)
{
  return g_object_new (ANSWER_TYPE_VIEW, NULL);
}
