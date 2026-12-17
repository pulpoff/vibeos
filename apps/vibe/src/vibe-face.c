/* vibe-face: see vibe-face.h.
 *
 * The face is one surface drawn in one snapshot. Not split: the field in the state's colour, the Now strip at its
 * top (the time, the date, the phone's status, the last event), then the shape, the word and line 2 in the middle;
 * or, once something was said, the state's row (the shape small but in full ink, and the word) and what was said
 * under it. Split: the theme's grey field, the summary on top and the two halves under it, as answer-view.c's
 * vision_snapshot draws the Phone's yellow screen. The texts are PangoLayouts sized in sp (vibeos_sp, so Vision
 * help's 1.3× is in them); their widths, the time's size and where the status's items go are set in relayout,
 * whenever the width, the fonts, the time or the status change, so drawing and touch read the same boxes.
 *
 * The status (vibe-face-status.c: Wi-Fi, the mobile network, the battery, Bluetooth, the weather) is a block of its
 * own under the date, not at the time's end as the battery was: at its smallest (72 sp, which Vision help's 1.3×
 * hardly grows) the time "10:16" is about 185 dp wide and leaves some 125 dp beside it on a 360 dp phone, and a
 * 12-hour "12:45 PM" none: room for "80 %", not for a network's name. Under the date the time keeps its 96 sp, and the
 * items run as a line of text does, an icon and its value each, wrapping onto the next line where the next does not
 * fit: three or four lines where a column would take five, in the same order whatever is shown. */
#include "vibe-face.h"

#include "vibe-face-status.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

#define ROBOTO          "VibeOS Roboto"
#define MARGIN          16      /* dp round the field's text */
#define ROW_GAP         4       /* dp between the Now strip's rows */
#define TIME_MAX        96      /* sp, bold: the time, as large as fits the width */
#define TIME_MIN        72
#define STRIP_SIZE      28      /* sp: the date, the status's values and the last event; the status's icons as tall */
#define STATUS_GAP      12      /* dp above and below the status, apart from the date and the last event */
#define ITEM_GAP        24      /* dp between two of the status's items on a line: far more than within one */
#define ICON_GAP        8       /* dp between an item's icon and its value */
#define SHAPE           128     /* dp: the state's shape */
#define SHAPE_GAP       32      /* dp under it, room for its rings */
#define WORD_SIZE       40      /* sp, bold */
#define LINE2_SIZE      24
#define SAID_SIZE       28      /* sp: the last thing said, scrolled when it is longer than the screen */
/* the state's row over the last thing said (a11y-r9 P1-4): its shape small but in full ink, then its word */
#define ROW_SHAPE       44      /* dp */
#define ROW_REACH       10      /* dp the shape's rings go out: within the row */
#define ROW_RING        3       /* dp thick */
#define ROW_WORD_GAP    16      /* dp between the shape and the word */
#define STATE_GAP       12      /* dp between the row and the last thing said */
#define SUMMARY_SIZE    32      /* sp: the split's summary, up to 3 lines */
#define CORNER          48      /* dp: the helper's corner, top right */
#define SWIPE_MIN       80      /* dp: how far two fingers go up or down together for the settings */
#define TAP2_TOGETHER_MS 150    /* two fingers tapped together, a screen reader's pause and resume: down this close, */
#define TAP2_MS         350     /* both up this soon after the first came down, each moving under V_TAP_MOVE */
#define NEUTRAL_DARK    "#202124"
#define NEUTRAL_LIGHT   "#F1F3F4"

/* the split: the Phone's and the Clock's ringing screens (answer-view.c, ringing-window.c), their sizes and their
 * deliberate double tap */
#define V_MARGIN        16
#define V_GAP           16
#define V_OUTLINE       6       /* the no half's outline */
#define V_EDGE          3       /* the yes half's black edge, vibe-band.c's: a light fill apart from a light field */
#define V_RADIUS        28
#define V_ICON          56
#define V_WORD_SIZE     28      /* sp, bold: "Send · Vol +" */
#define V_LINE_SIZE     20
#define V_TAP_MS        400     /* a deliberate tap: this short, */
#define V_TAP_MOVE      16      /* moving this little, */
#define V_DOUBLE_MS     500     /* the second within this of the first, */
#define V_SETTLE_MS     500     /* and none this soon after the split came */
#define HOLD_MS         600     /* a finger held still this long asks what is happening */

/* the movement (a11y-redesign-r7 rule 8, §9.3, §10.3): one cycle in 2 s or slower, never a flash; at most 30
 * frames a second, still 30 s after the last new state */
#define BREATHE_S       2.0
#define SWEEP_S         3.0
#define SPEAK_S         2.0
#define PULSE_S         2.0
#define STILL_AFTER_S   30.0
#define FRAME_US        (G_USEC_PER_SEC / 30 - 3000)    /* the 3 ms take a 60 Hz clock's jitter: every second frame */
#define RING_WIDTH      6       /* dp */
#define RING_REACH      24      /* dp a ring travels out from the shape's box: short of the word under it */
#define RING_ALPHA      0.6
#define SWEEP_LIGHT     0.35    /* white over the field, at the sweeping band's middle */
#define SPEAK_LIGHT     0.18    /* white over the field, at the speaking field's brightest */
#define FRAME           8       /* dp: the dashed frame of a wait */
#define DASH_ON         24
#define DASH_OFF        12
#define DASH_SPEED      12      /* dp/s: one dash and its gap in 3 s */

/* where a touch is */
typedef enum
{
  PART_NONE,                    /* the split's margins and the gap between its halves */
  PART_FIELD,                   /* anywhere, not split */
  PART_CORNER,
  PART_SUMMARY,
  PART_YES,
  PART_NO,
} Part;

enum
{
  SIGNAL_TALK,
  SIGNAL_STATUS,
  SIGNAL_HALF_TAPPED,
  SIGNAL_CHOOSE,
  SIGNAL_SUMMARY_TAPPED,
  SIGNAL_HELPER,
  SIGNAL_SETTINGS,
  SIGNAL_REPEAT,
  N_SIGNALS,
};

static guint signals[N_SIGNALS];

struct _VibeFace
{
  GtkWidget parent;

  /* the state */
  VibeBandColour colour;
  char *icon;
  char *state_label;            /* the word, then line 2: the accessible label, and how a new state is told */
  gboolean dashed;
  VibeFaceMotion motion;
  PangoLayout *word, *line2;
  PangoLayout *row_word;        /* the word again, in the state's row over the last thing said */
  /* the last thing said: all of it, in the whole face under the Now strip and the state's row, scrolled by a finger
   * where it is longer */
  GtkWidget *said_scroll, *said;
  GdkRGBA said_ink;

  /* the Now strip */
  PangoLayout *time, *date, *note;
  guint minute_id;
  GSettings *interface;         /* org.gnome.desktop.interface, for clock-format; NULL without it */
  /* the status under the date: each item's icon (NULL: hidden) and value, where it goes in the status's block
   * (relayout: from the block's top left, the icon at its start, the value after it) and how wide it is */
  VibeFaceStatus *status;
  char *item_icon[VIBE_FACE_STATUS_N];
  char *status_heard;           /* the status as the label last had it, the battery to 10 % (status_worth_hearing) */
  PangoLayout *item_value[VIBE_FACE_STATUS_N];
  double item_x[VIBE_FACE_STATUS_N], item_y[VIBE_FACE_STATUS_N], item_width[VIBE_FACE_STATUS_N];
  double icon_size, item_height, status_height;        /* status_height 0: nothing shown */
  GtkWindow *window;            /* while mapped: its being out of sight (suspended) stops the status too */

  /* the decision split */
  gboolean split;
  char *decision_label;         /* the summary, then each half's word and line 2 */
  VibeBandColour yes_colour;
  char *yes_icon;
  PangoLayout *summary, *yes_word, *yes_line, *no_word, *no_line;
  PangoLayout *again;           /* after a first tap on a half, for 500 ms: "Tap again" in place of its line 2 */
  gint64 shown_at;
  guint armed_id;

  /* the movement */
  gint64 moved_at;              /* µs: the last new state, where the movement starts */
  gint64 drawn_at;              /* µs: the frame time last drawn at */
  guint tick;

  /* the touch */
  Part down_part, tap_part;
  gint64 down_at, tap_at;       /* µs: this touch went down; the last tap, for a double tap (0: none) */
  gboolean moved;
  guint hold_id;
  /* the fingers on the face, for the two-finger swipe: the first two's sequences, where they came down and are */
  guint fingers;
  /* a second finger has been down since the first of this touch came: no tap and no hold until the next touch
   * begins, however often GTK begins the drag again on the way (a11y-r9 P2-1) */
  gboolean two;
  gboolean cancelled;           /* a finger of this touch taken by another: not the settings' swipe */
  GdkEventSequence *touch[2];
  graphene_point_t touch_from[2], touch_at[2];
  /* for the two-finger tap: when the first two came down (the events' ms), how many fingers came in all, and
   * whether one of the two went further than a tap's tolerance */
  guint32 touch_down[2];
  guint touches;
  gboolean wandered;
};

G_DEFINE_FINAL_TYPE (VibeFace, vibe_face, GTK_TYPE_WIDGET)

/* ---- text ----------------------------------------------------------------------------------------------------- */

/* the layout's text at `size` sp and `weight` as drawn with Bold text on (Bold text off draws it 300 lighter), as
 * answer-view.c's set_style */
static void
set_style (PangoLayout *layout, double size, int weight)
{
  g_autoptr (PangoFontDescription) font = pango_font_description_from_string (vibeos_font_families (ROBOTO));

  pango_font_description_set_absolute_size (font, vibeos_sp (size) * PANGO_SCALE);
  pango_font_description_set_weight (font, vibeos_font_weight (weight - 300));
  pango_layout_set_font_description (layout, font);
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

static gboolean
has_text (PangoLayout *layout)
{
  return *pango_layout_get_text (layout) != '\0';
}

/* `width` wide and at most `lines` lines, the last ellipsized; by height, not by Pango's lines per paragraph, as a
 * summary ("To Anna:", then the text) or a reply may come in several */
static void
max_lines (PangoLayout *layout, double width, int lines)
{
  PangoFontMetrics *metrics = pango_context_get_metrics (pango_layout_get_context (layout),
                                                         pango_layout_get_font_description (layout), NULL);
  int line = pango_font_metrics_get_height (metrics);

  pango_layout_set_width (layout, (int) (MAX (1, width) * PANGO_SCALE));
  pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
  /* half a line more, for the layout's lines being a little taller than the font's */
  pango_layout_set_height (layout, lines * line + line / 2);
  pango_font_metrics_unref (metrics);
}

/* "Cancel · Vol −": the key's name never split from itself, nor the dot from the word before it; the line may
 * break only after the dot (answer-view.c's vision_label) */
static void
half_label (PangoLayout *layout, const char *label)
{
  GString *text = g_string_new (NULL);
  const char *dot = label ? strstr (label, "·") : NULL;

  for (const char *p = label ? label : ""; *p; p++)
    if (*p == ' ' && dot && (p + 1 == dot || p > dot + strlen ("·")))
      g_string_append (text, "\u00a0");
    else
      g_string_append_c (text, *p);
  pango_layout_set_text (layout, text->str, -1);
  g_string_free (text, TRUE);
}

/* the texts that are there, a line each, as the accessible label reads them */
static char *
label_of (const char *const *texts, guint n)
{
  GString *label = g_string_new (NULL);

  for (guint i = 0; i < n; i++)
    if (texts[i] && *texts[i])
      g_string_append_printf (label, "%s%s", label->len ? "\n" : "", texts[i]);
  return g_string_free (label, FALSE);
}

/* the state's word and line 2 (or the split's summary and halves), then, not split, the status as the top shows
 * it, a line each ("Wi-Fi: Home"): a screen reader reads what the icons say */
static void
update_label (VibeFace *self)
{
  const char *lines[1 + VIBE_FACE_STATUS_N] = { self->split ? self->decision_label : self->state_label };
  g_autofree char *label = NULL;

  for (guint i = 0; !self->split && i < VIBE_FACE_STATUS_N; i++)
    vibe_face_status_get_item (self->status, i, NULL, NULL, &lines[1 + i]);
  label = label_of (lines, G_N_ELEMENTS (lines));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}

/* what a finger can do here, a line each, as the signals (vibe-face.h) answer it: a screen reader's user finds the
 * face's gestures without being taught them. The helper's corner is not in it: it is for someone who sees. */
static void
update_description (VibeFace *self)
{
  const char *plain[] = {
    /* TRANSLATORS: Vision help's face, its gestures as a screen reader describes them, a line each */
    _("Tap: talk"),
    _("Hold: what's happening"),
    _("Two fingers up or down: settings"),
    _("Two fingers tap: say it again"),
  };
  const char *split[] = {
    /* TRANSLATORS: Vision help's face while it asks a yes or a no, split in two halves */
    _("Tap a half: hear what it does"),
    _("Double tap a half: do it"),
    _("Tap the top: hear the question again"),
    _("Hold: what's happening"),
  };
  g_autofree char *description = self->split ? label_of (split, G_N_ELEMENTS (split))
                                             : label_of (plain, G_N_ELEMENTS (plain));

  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, description, -1);
}

/* where the status's items go in its block, `inner` wide: in their order, an icon as tall as the text with its value
 * after it, as many to a line as fit; a value too long for a line of its own (a network's or a device's name) ends
 * in "…". Right to left, each line runs from the right and the icon is on its value's right. */
static void
status_layout (VibeFace *self, double inner)
{
  gboolean rtl = gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL;
  double x = 0, y = 0, text = MAX (1, inner - self->icon_size - ICON_GAP);

  /* every line as tall as the tallest item, a name in another script's font among them */
  self->item_height = self->icon_size;
  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    if (self->item_icon[i])
      {
        pango_layout_set_width (self->item_value[i], -1);
        if (layout_width (self->item_value[i]) > text)
          pango_layout_set_width (self->item_value[i], (int) (text * PANGO_SCALE));
        self->item_width[i] = self->icon_size + ICON_GAP + layout_width (self->item_value[i]);
        self->item_height = MAX (self->item_height, layout_height (self->item_value[i]));
      }
  self->status_height = 0;
  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      if (!self->item_icon[i])
        continue;
      if (x > 0 && x + ITEM_GAP + self->item_width[i] > inner)
        {
          x = 0;
          y += self->item_height + ROW_GAP;
        }
      else if (x > 0)
        x += ITEM_GAP;
      self->item_x[i] = rtl ? inner - x - self->item_width[i] : x;
      self->item_y[i] = y;
      x += self->item_width[i];
      self->status_height = y + self->item_height;
    }
}

/* the widths of the texts, the time's size and the status's places: for the width the face has and the fonts in
 * effect */
static void
relayout (VibeFace *self)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self)), inner = MAX (1, width - 2 * MARGIN);
  double half_text = MAX (1, width - 2 * V_MARGIN - (24 + V_ICON + 20) - 20);
  double size;

  /* the Now strip's first row: the time alone, as large as fits, from 96 sp down to 72 (a 12-hour "12:45 PM") */
  for (size = TIME_MAX; size > TIME_MIN; size -= 2)
    {
      set_style (self->time, size, 700);
      if (layout_width (self->time) <= inner)
        break;
    }
  set_style (self->time, size, 700);
  status_layout (self, inner);
  max_lines (self->date, inner, 2);
  max_lines (self->note, inner, 1);
  max_lines (self->word, inner, 2);
  max_lines (self->row_word, inner - ROW_SHAPE - ROW_WORD_GAP, 2);
  max_lines (self->line2, inner, 3);
  max_lines (self->summary, width - 2 * V_MARGIN, 3);
  pango_layout_set_width (self->yes_word, (int) (half_text * PANGO_SCALE));
  pango_layout_set_width (self->yes_line, (int) (half_text * PANGO_SCALE));
  pango_layout_set_width (self->no_word, (int) (half_text * PANGO_SCALE));
  pango_layout_set_width (self->no_line, (int) (half_text * PANGO_SCALE));
  pango_layout_set_width (self->again, (int) (half_text * PANGO_SCALE));
}

static void said_restyle (VibeFace *self);

/* the fonts at the font size and Bold text in effect (Vision help's 1.3× in them); the time's in relayout */
static void
restyle (VibeFace *self)
{
  set_style (self->date, STRIP_SIZE, 500);
  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    set_style (self->item_value[i], STRIP_SIZE, 500);
  /* the status's icons grow with its text */
  self->icon_size = round (vibeos_sp (STRIP_SIZE));
  set_style (self->note, STRIP_SIZE, 500);
  set_style (self->word, WORD_SIZE, 700);
  set_style (self->row_word, WORD_SIZE, 700);
  set_style (self->line2, LINE2_SIZE, 500);
  said_restyle (self);
  set_style (self->summary, SUMMARY_SIZE, 500);
  set_style (self->yes_word, V_WORD_SIZE, 700);
  set_style (self->yes_line, V_LINE_SIZE, 500);
  set_style (self->no_word, V_WORD_SIZE, 700);
  set_style (self->no_line, V_LINE_SIZE, 500);
  set_style (self->again, V_LINE_SIZE, 700);
  relayout (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- the Now strip -------------------------------------------------------------------------------------------- */

static void update_time (VibeFace *self);

static gboolean
on_minute (gpointer data)
{
  VibeFace *self = data;

  self->minute_id = 0;
  update_time (self);
  return G_SOURCE_REMOVE;
}

/* the time (as the home and lock screens' clocks write it, by the 12/24-hour setting) and the date, read again at
 * the next minute while the face shows */
static void
update_time (VibeFace *self)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *time = vibeos_format_clock (now), *date = vibeos_format_date (now, "EEEEMMMMd");

  pango_layout_set_text (self->time, time, -1);
  pango_layout_set_text (self->date, date, -1);
  g_clear_handle_id (&self->minute_id, g_source_remove);
  if (gtk_widget_get_mapped (GTK_WIDGET (self)))
    self->minute_id = g_timeout_add ((guint) ((60 - g_date_time_get_seconds (now)) * 1000) + 50, on_minute, self);
  relayout (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* The label again only for a change worth hearing: a screen reader reads a changed name out whole, and a battery
 * a percent lower is not worth the state and every item again (a11y-r9 P2-12). The battery counts by tens, and
 * charging or not; the other items as they would be said */
static gboolean
status_worth_hearing (VibeFace *self)
{
  GString *heard = g_string_new (NULL);
  int percent = -1;
  gboolean charging = FALSE, worth;

  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      const char *spoken = NULL;

      if (i == VIBE_FACE_STATUS_BATTERY)
        {
          if (vibe_face_status_get_battery (self->status, &percent, &charging))
            g_string_append_printf (heard, "%d%c\n", percent / 10, charging ? '+' : '-');
          else
            g_string_append (heard, "\n");
          continue;
        }
      vibe_face_status_get_item (self->status, i, NULL, NULL, &spoken);
      g_string_append_printf (heard, "%s\n", spoken ? spoken : "");
    }
  worth = g_strcmp0 (heard->str, self->status_heard) != 0;
  g_free (self->status_heard);
  self->status_heard = g_string_free (heard, FALSE);
  return worth;
}

/* an item of the status shown, hidden or changed: the strip laid out again (its height with it, so the last thing said
 * moves), and the accessible label when the change is worth hearing */
static void
status_changed (VibeFace *self)
{
  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      const char *icon = NULL, *value = NULL;

      vibe_face_status_get_item (self->status, i, &icon, &value, NULL);
      g_free (self->item_icon[i]);
      self->item_icon[i] = g_strdup (icon);
      pango_layout_set_text (self->item_value[i], value ? value : "", -1);
    }
  relayout (self);
  if (status_worth_hearing (self))
    update_label (self);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

/* the radios watched and the weather asked for only while the face is in sight: mapped, and its window not out of
 * sight (suspended: under the lock screen, or minimized, where the compositor says so) */
static void
status_sync (VibeFace *self)
{
  if (!self->status)
    return;
  vibe_face_status_set_active (self->status, gtk_widget_get_mapped (GTK_WIDGET (self))
                                             && !(self->window && gtk_window_is_suspended (self->window)));
}

/* ---- the movement --------------------------------------------------------------------------------------------- */

/* whether the face moves at `now` (µs): never while the system's animations are off, and only for 30 s after a new
 * state; while split, only the frame's dashes */
static gboolean
moving (VibeFace *self, gint64 now)
{
  double since = (now - self->moved_at) / (double) G_USEC_PER_SEC;
  gboolean animate = TRUE;

  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-enable-animations", &animate, NULL);
  if (!animate || since >= STILL_AFTER_S)
    return FALSE;
  if (self->dashed)
    return TRUE;
  if (self->split)
    return FALSE;
  switch (self->motion)
    {
    case VIBE_FACE_STILL:
      return FALSE;
    case VIBE_FACE_PULSE:
      return since < PULSE_S;
    case VIBE_FACE_BREATHE:
    case VIBE_FACE_SWEEP:
    case VIBE_FACE_SPEAK:
      return TRUE;
    }
  return FALSE;
}

/* each frame while moving, drawing every other one at 60 Hz; once still, one last draw in the still pose */
static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  VibeFace *self = VIBE_FACE (widget);
  gint64 now = gdk_frame_clock_get_frame_time (clock);

  if (!moving (self, now))
    {
      self->tick = 0;
      gtk_widget_queue_draw (widget);
      return G_SOURCE_REMOVE;
    }
  if (now - self->drawn_at >= FRAME_US)
    {
      self->drawn_at = now;
      gtk_widget_queue_draw (widget);
    }
  return G_SOURCE_CONTINUE;
}

/* the tick, only while shown and moving: a still face costs no frames */
static void
ensure_tick (VibeFace *self)
{
  if (!self->tick && gtk_widget_get_mapped (GTK_WIDGET (self)) && moving (self, g_get_monotonic_time ()))
    self->tick = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_tick, NULL, NULL);
}

/* a new state: its movement from the start */
static void
restart (VibeFace *self)
{
  self->moved_at = g_get_monotonic_time ();
  ensure_tick (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- drawing -------------------------------------------------------------------------------------------------- */

/* a field's fill and its text's colour: black on every colour; the neutral field the theme's grey, its text white
 * in the dark theme and black in the light one (a11y-redesign-r7 §9.3) */
static void
field_colours (VibeBandColour colour, GdkRGBA *fill, GdkRGBA *ink)
{
  gboolean dark = vibeos_theme_get_dark (vibeos_theme_get_default ());

  if (vibe_band_colour_rgba (colour, fill))
    *ink = (GdkRGBA) { 0, 0, 0, 1 };
  else
    {
      gdk_rgba_parse (fill, dark ? NEUTRAL_DARK : NEUTRAL_LIGHT);
      *ink = dark ? (GdkRGBA) { 1, 1, 1, 1 } : (GdkRGBA) { 0, 0, 0, 1 };
    }
}

static void
draw_text (GtkSnapshot *snapshot, PangoLayout *layout, double x, double y, const GdkRGBA *ink)
{
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x, y));
  gtk_snapshot_append_layout (snapshot, layout, ink);
  gtk_snapshot_restore (snapshot);
}

/* the speaking field's brightness rising and falling, the working field's lighter band sweeping across; `t` s into
 * the movement */
static void
motion_under (VibeFace *self, GtkSnapshot *snapshot, double width, double height, double t)
{
  if (self->motion == VIBE_FACE_SPEAK)
    {
      double light = SPEAK_LIGHT * (1 - cos (2 * G_PI * t / SPEAK_S)) / 2;

      gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 1, 1, 1, light }, &GRAPHENE_RECT_INIT (0, 0, width, height));
    }
  else if (self->motion == VIBE_FACE_SWEEP)
    {
      double band = width / 2, x = -band + (width + band) * fmod (t, SWEEP_S) / SWEEP_S;
      const GskColorStop stops[] = {
        { 0, { 1, 1, 1, 0 } }, { 0.5, { 1, 1, 1, SWEEP_LIGHT } }, { 1, { 1, 1, 1, 0 } },
      };

      gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (x, 0, band, height),
                                           &GRAPHENE_POINT_INIT (x, 0), &GRAPHENE_POINT_INIT (x + band, 0), stops,
                                           G_N_ELEMENTS (stops));
    }
}

/* one ring `p` (0 to 1) of its way out from a shape `shape` dp across, `reach` dp at most and `width` thick, fading
 * in and out as it goes: never a flash */
static void
ring (GtkSnapshot *snapshot, double cx, double cy, double shape, double reach, double width, double p,
      const GdkRGBA *ink)
{
  GskPathBuilder *builder = gsk_path_builder_new ();
  g_autoptr (GskPath) path = NULL;
  g_autoptr (GskStroke) stroke = gsk_stroke_new (width);

  gsk_path_builder_add_circle (builder, &GRAPHENE_POINT_INIT (cx, cy), shape / 2.0 + reach * p);
  path = gsk_path_builder_free_to_path (builder);
  gtk_snapshot_append_stroke (snapshot, path, stroke,
                              &(GdkRGBA) { ink->red, ink->green, ink->blue, RING_ALPHA * sin (G_PI * p) });
}

/* listening breathes a ring out of the shape (`shape` dp across, the rings `reach` far and `width` thick) every 2 s;
 * an event sends one, once */
static void
motion_rings (VibeFace *self, GtkSnapshot *snapshot, double cx, double cy, double shape, double reach, double width,
              const GdkRGBA *ink, double t)
{
  if (self->motion == VIBE_FACE_BREATHE)
    ring (snapshot, cx, cy, shape, reach, width, fmod (t, BREATHE_S) / BREATHE_S, ink);
  else if (self->motion == VIBE_FACE_PULSE && t < PULSE_S)
    ring (snapshot, cx, cy, shape, reach, width, t / PULSE_S, ink);
}

/* the dashed frame of a wait round the whole face, its dashes creeping round; still at `t` < 0 */
static void
frame_snapshot (GtkSnapshot *snapshot, double width, double height, const GdkRGBA *ink, double t)
{
  GskPathBuilder *builder = gsk_path_builder_new ();
  g_autoptr (GskPath) path = NULL;
  g_autoptr (GskStroke) stroke = gsk_stroke_new (FRAME);

  gsk_path_builder_add_rect (builder, &GRAPHENE_RECT_INIT (FRAME / 2.0, FRAME / 2.0, MAX (0, width - FRAME),
                                                           MAX (0, height - FRAME)));
  path = gsk_path_builder_free_to_path (builder);
  gsk_stroke_set_dash (stroke, (float[2]) { DASH_ON, DASH_OFF }, 2);
  gsk_stroke_set_dash_offset (stroke, fmod (MAX (t, 0) * DASH_SPEED, DASH_ON + DASH_OFF));
  gtk_snapshot_append_stroke (snapshot, path, stroke, ink);
}

/* where the Now strip ends (its time, the date, the status, the note), and the rest of the face begins */
static double
strip_bottom (VibeFace *self)
{
  double y = MARGIN + layout_height (self->time) + ROW_GAP + layout_height (self->date);

  if (self->status_height > 0)
    y += STATUS_GAP + self->status_height;
  if (has_text (self->note))
    y += (self->status_height > 0 ? STATUS_GAP : ROW_GAP) + layout_height (self->note);
  return y + MARGIN;
}

/* the status's block, its top at `top`: each item's icon in the text's colour, and its value */
static void
status_snapshot (VibeFace *self, GtkSnapshot *snapshot, double top, const GdkRGBA *ink)
{
  gboolean rtl = gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL;

  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      double x = MARGIN + self->item_x[i], y = top + self->item_y[i];
      double text_h = layout_height (self->item_value[i]);

      if (!self->item_icon[i])
        continue;
      vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), self->item_icon[i],
                            rtl ? x + self->item_width[i] - self->icon_size : x,
                            y + (self->item_height - self->icon_size) / 2, self->icon_size, ink);
      draw_text (snapshot, self->item_value[i], rtl ? x : x + self->icon_size + ICON_GAP,
                 y + (self->item_height - text_h) / 2, ink);
    }
}

static gboolean
said_shown (VibeFace *self)
{
  return !self->split && *gtk_label_get_text (GTK_LABEL (self->said));
}

/* the state's row over the last thing said: as tall as its shape with its rings, or its word if that is taller */
static double
state_row_height (VibeFace *self)
{
  return MAX (ROW_SHAPE + 2 * ROW_REACH, layout_height (self->row_word));
}

/* where the last thing said begins: under the strip and the state's row */
static double
said_top (VibeFace *self)
{
  return strip_bottom (self) + state_row_height (self) + STATE_GAP;
}

/* the movement with something said on the face: only round the state row's shape, so nothing moves under the text
 * (a11y-r9 P2-5). Listening's and an event's rings come out of it; speaking's light and working's band stay in a disc
 * behind it. */
static void
row_motion (VibeFace *self, GtkSnapshot *snapshot, double cx, double cy, const GdkRGBA *ink, double t)
{
  double d = ROW_SHAPE + 2 * ROW_REACH;
  GskRoundedRect disc;

  if (self->motion != VIBE_FACE_SPEAK && self->motion != VIBE_FACE_SWEEP)
    {
      motion_rings (self, snapshot, cx, cy, ROW_SHAPE, ROW_REACH, ROW_RING, ink, t);
      return;
    }
  gsk_rounded_rect_init_from_rect (&disc, &GRAPHENE_RECT_INIT (cx - d / 2, cy - d / 2, d, d), d / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &disc);
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx - d / 2, cy - d / 2));
  motion_under (self, snapshot, d, d, t);
  gtk_snapshot_restore (snapshot);
  gtk_snapshot_pop (snapshot);
}

/* not split: the Now strip, then the shape with the word and line 2 in the middle of what is left; or, once Vibe
 * has said something, the state's row under the strip (its shape small, its word) and all of what was said under
 * that; `t` s into the movement, < 0 still */
static void
field_snapshot (VibeFace *self, GtkSnapshot *snapshot, double width, double height, const GdkRGBA *ink, double t)
{
  double top, bottom, content, y;

  /* the field moves only where no text is over it */
  if (t >= 0 && !said_shown (self))
    motion_under (self, snapshot, width, height, t);
  /* the Now strip */
  y = MARGIN;
  draw_text (snapshot, self->time, MARGIN, y, ink);
  y += layout_height (self->time) + ROW_GAP;
  draw_text (snapshot, self->date, MARGIN, y, ink);
  y += layout_height (self->date);
  if (self->status_height > 0)
    {
      status_snapshot (self, snapshot, y + STATUS_GAP, ink);
      y += STATUS_GAP + self->status_height;
    }
  if (has_text (self->note))
    {
      y += self->status_height > 0 ? STATUS_GAP : ROW_GAP;
      draw_text (snapshot, self->note, MARGIN, y, ink);
      y += layout_height (self->note);
    }
  top = y + MARGIN;
  bottom = height;
  /* something said: the state's row, its shape in full ink and its word (not by colour alone, a11y-r9 P1-4; line 2
   * left out), then what was said under it. Right to left, the shape is on the right. */
  if (said_shown (self))
    {
      gboolean rtl = gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL;
      double cx = rtl ? width - MARGIN - ROW_SHAPE / 2.0 : MARGIN + ROW_SHAPE / 2.0;
      double cy = top + state_row_height (self) / 2;

      if (t >= 0)
        row_motion (self, snapshot, cx, cy, ink, t);
      if (self->icon)
        vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), self->icon, cx - ROW_SHAPE / 2.0, cy - ROW_SHAPE / 2.0,
                              ROW_SHAPE, ink);
      draw_text (snapshot, self->row_word, rtl ? MARGIN : MARGIN + ROW_SHAPE + ROW_WORD_GAP,
                 cy - layout_height (self->row_word) / 2, ink);
      gtk_widget_snapshot_child (GTK_WIDGET (self), self->said_scroll, snapshot);
      return;
    }
  /* the middle */
  content = SHAPE + SHAPE_GAP + layout_height (self->word)
            + (has_text (self->line2) ? 8 + layout_height (self->line2) : 0);
  y = top + MAX (0, (bottom - top - content) / 2);
  if (t >= 0)
    motion_rings (self, snapshot, width / 2, y + SHAPE / 2.0, SHAPE, RING_REACH, RING_WIDTH, ink, t);
  if (self->icon)
    vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), self->icon, (width - SHAPE) / 2, y, SHAPE, ink);
  y += SHAPE + SHAPE_GAP;
  draw_text (snapshot, self->word, MARGIN, y, ink);
  if (has_text (self->line2))
    draw_text (snapshot, self->line2, MARGIN, y + layout_height (self->word) + 8, ink);
}

/* the split: the summary on its fifth on top (a third at the most, as answer-view.c's caller), then the yes half
 * over the no half, as the volume rocker: about 40 % each */
static void
split_boxes (VibeFace *self, graphene_rect_t *summary, graphene_rect_t *yes, graphene_rect_t *no)
{
  double width = gtk_widget_get_width (GTK_WIDGET (self)), height = gtk_widget_get_height (GTK_WIDGET (self));
  double top = CLAMP (layout_height (self->summary) + 2 * V_MARGIN, height / 5, height / 3);
  double each = (height - top - V_MARGIN - V_GAP) / 2;

  *summary = GRAPHENE_RECT_INIT (0, 0, width, top);
  *yes = GRAPHENE_RECT_INIT (V_MARGIN, top, width - 2 * V_MARGIN, each);
  *no = GRAPHENE_RECT_INIT (V_MARGIN, top + each + V_GAP, width - 2 * V_MARGIN, each);
}

static gboolean
disarm (gpointer data)
{
  VibeFace *self = data;

  self->armed_id = 0;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  return G_SOURCE_REMOVE;
}

/* a first tap on a half: for the second tap's 500 ms the half (tap_part) looks pressed and says "Tap again", so a
 * helper who tapped once knows it was felt (ui-r4 addendum); FALSE: back as it was */
static void
arm (VibeFace *self, gboolean on)
{
  g_clear_handle_id (&self->armed_id, g_source_remove);
  if (on)
    self->armed_id = g_timeout_add (V_DOUBLE_MS, disarm, self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* one half: its fill and outline, the glyph, the word with its key, and what to do. Yes: its colour, black text,
 * vibe-band.c's edge; no: white (black in the dark theme), so of the field's lightness, with a thick outline */
static void
split_half (VibeFace *self, GtkSnapshot *snapshot, const graphene_rect_t *box, gboolean yes)
{
  gboolean dark = vibeos_theme_get_dark (vibeos_theme_get_default ());
  GdkRGBA black = { 0, 0, 0, 1 }, white = { 1, 1, 1, 1 }, fill, ink, edge;
  gboolean armed = self->armed_id && self->tap_part == (yes ? PART_YES : PART_NO);
  PangoLayout *word = yes ? self->yes_word : self->no_word;
  PangoLayout *line = armed ? self->again : yes ? self->yes_line : self->no_line;
  const char *icon = yes ? self->yes_icon : "dictate-close-symbolic";
  double text_x = box->origin.x + 24 + V_ICON + 20, word_h = layout_height (word), line_h = layout_height (line);
  double y = box->origin.y + (box->size.height - word_h - 8 - line_h) / 2;
  float outline = yes ? V_EDGE : V_OUTLINE;
  GskRoundedRect shape;

  if (yes)
    {
      if (!vibe_band_colour_rgba (self->yes_colour, &fill))
        vibe_band_colour_rgba (VIBE_BAND_WAITING, &fill);
      ink = edge = black;
    }
  else
    {
      fill = dark ? black : white;
      ink = edge = dark ? white : black;
    }
  gsk_rounded_rect_init_from_rect (&shape, box, V_RADIUS);
  gtk_snapshot_push_rounded_clip (snapshot, &shape);
  gtk_snapshot_append_color (snapshot, &fill, box);
  /* tapped once: pressed, the ink washed over it */
  if (armed)
    gtk_snapshot_append_color (snapshot, &(GdkRGBA) { ink.red, ink.green, ink.blue, dark && !yes ? 0.28 : 0.16 },
                               box);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_append_border (snapshot, &shape, (float[4]) { outline, outline, outline, outline },
                              (GdkRGBA[4]) { edge, edge, edge, edge });
  if (icon)
    vibeos_snapshot_icon (snapshot, GTK_WIDGET (self), icon, box->origin.x + 24,
                          box->origin.y + (box->size.height - V_ICON) / 2, V_ICON, &ink);
  draw_text (snapshot, word, text_x, y, &ink);
  draw_text (snapshot, line, text_x, y + word_h + 8, &ink);
}

static void
vibe_face_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VibeFace *self = VIBE_FACE (widget);
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  /* seconds into the movement, as of the frame drawn; < 0: still */
  double t = self->tick && self->drawn_at >= self->moved_at
             ? (self->drawn_at - self->moved_at) / (double) G_USEC_PER_SEC : -1;
  GdkRGBA fill, ink;

  /* split, the field is the theme's grey: the halves carry the colours */
  field_colours (self->split ? VIBE_BAND_NEUTRAL : self->colour, &fill, &ink);
  gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, width, height));
  if (self->split)
    {
      graphene_rect_t summary, yes, no;

      split_boxes (self, &summary, &yes, &no);
      draw_text (snapshot, self->summary, V_MARGIN,
                 summary.origin.y + MAX (V_MARGIN, (summary.size.height - layout_height (self->summary)) / 2), &ink);
      split_half (self, snapshot, &yes, TRUE);
      split_half (self, snapshot, &no, FALSE);
    }
  else
    field_snapshot (self, snapshot, width, height, &ink, t);
  if (self->dashed)
    frame_snapshot (snapshot, width, height, &ink, t);
}

static void
vibe_face_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VibeFace *self = VIBE_FACE (widget);
  int top, inner = MAX (1, width - 2 * MARGIN), min;

  relayout (self);
  top = (int) ceil (said_top (self));
  gtk_widget_measure (self->said_scroll, GTK_ORIENTATION_VERTICAL, inner, &min, NULL, NULL, NULL);
  gtk_widget_size_allocate (self->said_scroll,
                            &(GtkAllocation) { MARGIN, top, inner, MAX (min, height - top - MARGIN) }, -1);
}

/* the text's colour as the field's ink, and its font as the face's other text (Bold text, the font size) */
static void
said_restyle (VibeFace *self)
{
  g_autoptr (PangoFontDescription) font = pango_font_description_from_string (vibeos_font_families (ROBOTO));
  PangoAttrList *attrs = pango_attr_list_new ();
  GdkRGBA fill, ink;

  field_colours (self->colour, &fill, &ink);
  self->said_ink = ink;
  pango_font_description_set_absolute_size (font, vibeos_sp (SAID_SIZE) * PANGO_SCALE);
  /* 700 with Bold text on, 400 with it off: the whole answer is read on the field, never ExtraLight (a11y-r9 P2-6) */
  pango_font_description_set_weight (font, vibeos_font_weight (700 - 300));
  pango_attr_list_insert (attrs, pango_attr_font_desc_new (font));
  pango_attr_list_insert (attrs, pango_attr_foreground_new ((guint16) (ink.red * 65535), (guint16) (ink.green * 65535),
                                                            (guint16) (ink.blue * 65535)));
  gtk_label_set_attributes (GTK_LABEL (self->said), attrs);
  pango_attr_list_unref (attrs);
}

static void
said_sync (VibeFace *self)
{
  gtk_widget_set_child_visible (self->said_scroll, said_shown (self));
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

/* ---- touch ---------------------------------------------------------------------------------------------------- */

static Part
part_at (VibeFace *self, double x, double y)
{
  graphene_rect_t summary, yes, no;
  graphene_point_t at = GRAPHENE_POINT_INIT (x, y);

  if (x >= gtk_widget_get_width (GTK_WIDGET (self)) - CORNER && y < CORNER)
    return PART_CORNER;
  if (!self->split)
    return PART_FIELD;
  split_boxes (self, &summary, &yes, &no);
  return graphene_rect_contains_point (&yes, &at) ? PART_YES
         : graphene_rect_contains_point (&no, &at) ? PART_NO
         : graphene_rect_contains_point (&summary, &at) ? PART_SUMMARY : PART_NONE;
}

static gboolean
on_hold (gpointer data)
{
  VibeFace *self = data;

  self->hold_id = 0;
  self->tap_at = 0;
  g_signal_emit (self, signals[SIGNAL_STATUS], 0);
  return G_SOURCE_REMOVE;
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, VibeFace *self)
{
  graphene_rect_t said;

  /* the drag begun again as one of two fingers lifted (GTK checks the gesture again on every touch): that finger's
   * end is no tap, and its resting no hold */
  if (self->two)
    return;
  /* claimed at once, except over the last thing said: its scrolling takes a finger that moves there (and this
   * gesture is cancelled), while a tap there still reaches drag-end unclaimed */
  if (!said_shown (self) || !gtk_widget_compute_bounds (self->said_scroll, GTK_WIDGET (self), &said)
      || !graphene_rect_contains_point (&said, &GRAPHENE_POINT_INIT (x, y)))
    gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  self->down_part = part_at (self, x, y);
  self->down_at = g_get_monotonic_time ();
  self->moved = FALSE;
  g_clear_handle_id (&self->hold_id, g_source_remove);
  self->hold_id = g_timeout_add (HOLD_MS, on_hold, self);
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, VibeFace *self)
{
  /* a finger that moves is neither a tap nor a hold */
  if (hypot (dx, dy) > V_TAP_MOVE)
    {
      self->moved = TRUE;
      g_clear_handle_id (&self->hold_id, g_source_remove);
    }
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, VibeFace *self)
{
  gint64 now = g_get_monotonic_time ();
  Part part = self->down_part;
  gboolean again;
  double x, y;

  g_clear_handle_id (&self->hold_id, g_source_remove);
  self->down_part = PART_NONE;
  gtk_gesture_drag_get_start_point (gesture, &x, &y);
  /* a deliberate tap: one finger all along (not the end of two), short (so not a hold), still, let go where it went
   * down; on the split, not from a hand that was on the screen as it came */
  if (self->two || part == PART_NONE || self->moved || now - self->down_at > V_TAP_MS * 1000
      || hypot (dx, dy) > V_TAP_MOVE
      || part_at (self, x + dx, y + dy) != part
      || (self->split && self->down_at - self->shown_at < V_SETTLE_MS * 1000))
    {
      self->tap_at = 0;
      return;
    }
  again = self->tap_at && self->tap_part == part && now - self->tap_at <= V_DOUBLE_MS * 1000;
  self->tap_at = again ? 0 : now;
  self->tap_part = part;
  switch (part)
    {
    case PART_CORNER:
      /* a helper's double tap; one tap is nothing, so that the helper's first does not talk */
      if (again)
        g_signal_emit (self, signals[SIGNAL_HELPER], 0);
      break;
    case PART_FIELD:
    case PART_SUMMARY:
      /* a double tap is the same as a tap: its second is not one more */
      if (!again)
        g_signal_emit (self, signals[part == PART_FIELD ? SIGNAL_TALK : SIGNAL_SUMMARY_TAPPED], 0);
      break;
    case PART_YES:
    case PART_NO:
      arm (self, !again);
      g_signal_emit (self, signals[again ? SIGNAL_CHOOSE : SIGNAL_HALF_TAPPED], 0, part == PART_YES);
      break;
    case PART_NONE:
      break;
    }
}

/* two fingers drawn the same way, up or down, mostly straight and far enough */
static gboolean
swiped (VibeFace *self)
{
  double dy[2], dx[2];

  for (guint i = 0; i < 2; i++)
    {
      if (!self->touch[i])
        return FALSE;
      dx[i] = self->touch_at[i].x - self->touch_from[i].x;
      dy[i] = self->touch_at[i].y - self->touch_from[i].y;
      if (fabs (dy[i]) < SWIPE_MIN || fabs (dx[i]) > fabs (dy[i]) / 2)
        return FALSE;
    }
  return (dy[0] > 0) == (dy[1] > 0);
}

/* two fingers tapped together, the touch now over: down within TAP2_TOGETHER_MS of each other, up within TAP2_MS of
 * the first, neither gone further than a tap may, and no third. A screen reader's pause and resume, so a reader's
 * habit works here; not on the split, whose halves have rules of their own and whose card the window reads itself */
static gboolean
tapped_two (VibeFace *self, guint32 up)
{
  guint32 first = MIN (self->touch_down[0], self->touch_down[1]);

  return !self->split && self->touches == 2 && !self->wandered && !self->cancelled
         && MAX (self->touch_down[0], self->touch_down[1]) - first <= TAP2_TOGETHER_MS && up - first <= TAP2_MS;
}

/* every touch, before the drag gesture sees it (which follows the first finger only): a second finger makes it no
 * tap and no hold, two drawn up or down together are the settings, and two tapped together say it again */
static gboolean
on_touch (GtkEventControllerLegacy *legacy, GdkEvent *event, VibeFace *self)
{
  GdkEventType type = gdk_event_get_event_type (event);
  GdkEventSequence *sequence;
  double x, y;
  int slot = -1;

  /* a mouse's press (the desk) is a touch of its own: no second finger in it */
  if (type == GDK_BUTTON_PRESS)
    self->two = FALSE;
  if (type != GDK_TOUCH_BEGIN && type != GDK_TOUCH_UPDATE && type != GDK_TOUCH_END && type != GDK_TOUCH_CANCEL)
    return FALSE;
  sequence = gdk_event_get_event_sequence (event);
  for (int i = 0; i < 2; i++)
    if (self->touch[i] && self->touch[i] == sequence)
      slot = i;
  gdk_event_get_position (event, &x, &y);
  switch (type)
    {
    case GDK_TOUCH_BEGIN:
      /* a new touch: the only place a second finger's mark is cleared */
      if (self->fingers == 0)
        {
          self->two = self->cancelled = self->wandered = FALSE;
          self->touches = 0;
          self->touch[0] = self->touch[1] = NULL;
        }
      self->fingers++;
      self->touches++;
      for (int i = 0; slot < 0 && i < 2; i++)
        if (!self->touch[i])
          {
            slot = i;
            self->touch[i] = sequence;
            self->touch_from[i] = self->touch_at[i] = GRAPHENE_POINT_INIT (x, y);
            self->touch_down[i] = gdk_event_get_time (event);
          }
      if (self->fingers >= 2)
        {
          self->two = TRUE;
          self->moved = TRUE;
          self->tap_at = 0;
          g_clear_handle_id (&self->hold_id, g_source_remove);
        }
      break;
    case GDK_TOUCH_UPDATE:
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
    default:
      if (slot >= 0)
        {
          self->touch_at[slot] = GRAPHENE_POINT_INIT (x, y);
          if (hypot (x - self->touch_from[slot].x, y - self->touch_from[slot].y) > V_TAP_MOVE)
            self->wandered = TRUE;
        }
      if (type == GDK_TOUCH_UPDATE)
        break;
      if (self->fingers > 0)
        self->fingers--;
      if (type == GDK_TOUCH_CANCEL)
        self->cancelled = TRUE;
      /* the last finger up: the settings, if the two were drawn together, or again what was said, if they were tapped
       * (never both: a swipe goes further than a tap may); `two` stays set, for the drag-end of this same event,
       * which comes after this (capture) phase, so neither is also a one-finger tap */
      if (self->fingers == 0)
        {
          gboolean settings = self->two && !self->cancelled && swiped (self);
          gboolean repeat = !settings && self->two && tapped_two (self, gdk_event_get_time (event));

          self->touch[0] = self->touch[1] = NULL;
          if (settings)
            g_signal_emit (self, signals[SIGNAL_SETTINGS], 0);
          else if (repeat)
            g_signal_emit (self, signals[SIGNAL_REPEAT], 0);
        }
      break;
    }
  return FALSE;
}

/* the touch taken by another (the drag-end that may follow is then no tap) */
static void
on_drag_cancel (GtkGesture *gesture, GdkEventSequence *sequence, VibeFace *self)
{
  g_clear_handle_id (&self->hold_id, g_source_remove);
  self->down_part = PART_NONE;
}

/* ---- the face ------------------------------------------------------------------------------------------------- */

void
vibe_face_set_state (VibeFace *self, VibeBandColour colour, const char *icon, const char *word, const char *line2,
                     gboolean dashed, VibeFaceMotion motion)
{
  g_autofree char *label = NULL;

  g_return_if_fail (VIBE_IS_FACE (self) && colour < VIBE_BAND_N);
  label = label_of ((const char *[]) { word, line2 }, 2);
  /* the same state again (the window tells it on any change at all): the movement goes on as it was, and stops in
   * its time */
  if (colour == self->colour && !g_strcmp0 (icon, self->icon) && !g_strcmp0 (label, self->state_label)
      && !dashed == !self->dashed && motion == self->motion)
    return;
  self->colour = colour;
  said_restyle (self);
  g_free (self->icon);
  self->icon = g_strdup (icon);
  g_free (self->state_label);
  self->state_label = g_steal_pointer (&label);
  pango_layout_set_text (self->word, word ? word : "", -1);
  pango_layout_set_text (self->row_word, word ? word : "", -1);
  pango_layout_set_text (self->line2, line2 ? line2 : "", -1);
  self->dashed = dashed;
  self->motion = motion;
  update_label (self);
  /* the state's row may take a line more or less, and what was said moves with it */
  if (said_shown (self))
    gtk_widget_queue_allocate (GTK_WIDGET (self));
  restart (self);
}

VibeBandColour
vibe_face_get_colour (VibeFace *self)
{
  g_return_val_if_fail (VIBE_IS_FACE (self), VIBE_BAND_NEUTRAL);
  return self->colour;
}

void
vibe_face_set_said (VibeFace *self, const char *text)
{
  g_return_if_fail (VIBE_IS_FACE (self));
  const char *was = gtk_label_get_text (GTK_LABEL (self->said));

  text = text ? text : "";
  if (!g_strcmp0 (text, was))
    return;
  /* something new from its start (not the same reply grown as it comes): read from its top */
  if (!*was || !g_str_has_prefix (text, was))
    gtk_adjustment_set_value (gtk_scrolled_window_get_vadjustment (GTK_SCROLLED_WINDOW (self->said_scroll)), 0);
  gtk_label_set_text (GTK_LABEL (self->said), text);
  said_sync (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vibe_face_set_note (VibeFace *self, const char *note)
{
  g_return_if_fail (VIBE_IS_FACE (self));
  pango_layout_set_text (self->note, note ? note : "", -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
vibe_face_get_battery (VibeFace *self, int *percent, gboolean *charging)
{
  g_return_val_if_fail (VIBE_IS_FACE (self), FALSE);
  return vibe_face_status_get_battery (self->status, percent, charging);
}

void
vibe_face_set_decision (VibeFace *self, const char *summary, VibeBandColour yes_colour, const char *yes_icon,
                        const char *yes_word, const char *yes_line2, const char *no_word, const char *no_line2)
{
  g_autofree char *label = NULL;

  g_return_if_fail (VIBE_IS_FACE (self) && yes_colour < VIBE_BAND_N);
  label = label_of ((const char *[]) { summary, yes_word, yes_line2, no_word, no_line2 }, 5);
  if (self->split && yes_colour == self->yes_colour && !g_strcmp0 (yes_icon, self->yes_icon)
      && !g_strcmp0 (label, self->decision_label))
    return;
  /* a new decision: no tap counts for its first 500 ms, nor does a tap from before it */
  self->split = TRUE;
  said_sync (self);
  self->shown_at = g_get_monotonic_time ();
  self->tap_at = 0;
  arm (self, FALSE);
  g_free (self->decision_label);
  self->decision_label = g_steal_pointer (&label);
  self->yes_colour = yes_colour;
  g_free (self->yes_icon);
  self->yes_icon = g_strdup (yes_icon);
  pango_layout_set_text (self->summary, summary ? summary : "", -1);
  half_label (self->yes_word, yes_word);
  pango_layout_set_text (self->yes_line, yes_line2 ? yes_line2 : "", -1);
  half_label (self->no_word, no_word);
  pango_layout_set_text (self->no_line, no_line2 ? no_line2 : "", -1);
  update_label (self);
  update_description (self);
  restart (self);
}

void
vibe_face_clear_decision (VibeFace *self)
{
  g_return_if_fail (VIBE_IS_FACE (self));
  if (!self->split)
    return;
  self->split = FALSE;
  said_sync (self);
  self->tap_at = 0;
  arm (self, FALSE);
  g_clear_pointer (&self->decision_label, g_free);
  g_clear_pointer (&self->yes_icon, g_free);
  update_label (self);
  update_description (self);
}

gboolean
vibe_face_has_decision (VibeFace *self)
{
  g_return_val_if_fail (VIBE_IS_FACE (self), FALSE);
  return self->split;
}

/* ---- GObject -------------------------------------------------------------------------------------------------- */

static void
vibe_face_map (GtkWidget *widget)
{
  VibeFace *self = VIBE_FACE (widget);

  GTK_WIDGET_CLASS (vibe_face_parent_class)->map (widget);
  /* the time read again, and its minute's timer, only while the face shows; the status's radios and weather too */
  update_time (self);
  ensure_tick (self);
  self->window = GTK_IS_WINDOW (gtk_widget_get_root (widget)) ? GTK_WINDOW (gtk_widget_get_root (widget)) : NULL;
  if (self->window)
    g_signal_connect_swapped (self->window, "notify::suspended", G_CALLBACK (status_sync), self);
  status_sync (self);
}

/* hidden: no frame and no timer (a11y-redesign-r7 §10.3), nothing watched but the battery */
static void
vibe_face_unmap (GtkWidget *widget)
{
  VibeFace *self = VIBE_FACE (widget);

  if (self->tick)
    gtk_widget_remove_tick_callback (widget, self->tick);
  self->tick = 0;
  g_clear_handle_id (&self->minute_id, g_source_remove);
  if (self->window)
    g_signal_handlers_disconnect_by_data (self->window, self);
  self->window = NULL;
  GTK_WIDGET_CLASS (vibe_face_parent_class)->unmap (widget);
  status_sync (self);
}

static void
vibe_face_dispose (GObject *object)
{
  VibeFace *self = VIBE_FACE (object);

  if (self->window)
    g_signal_handlers_disconnect_by_data (self->window, self);
  self->window = NULL;
  if (self->status)
    {
      g_signal_handlers_disconnect_by_data (self->status, self);
      vibe_face_status_set_active (self->status, FALSE);
    }
  g_clear_object (&self->status);
  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      g_clear_pointer (&self->item_icon[i], g_free);
      g_clear_object (&self->item_value[i]);
    }
  g_clear_pointer (&self->status_heard, g_free);
  g_clear_object (&self->interface);
  g_clear_handle_id (&self->minute_id, g_source_remove);
  g_clear_handle_id (&self->hold_id, g_source_remove);
  g_clear_handle_id (&self->armed_id, g_source_remove);
  g_clear_object (&self->word);
  g_clear_object (&self->line2);
  g_clear_object (&self->row_word);
  g_clear_pointer (&self->said_scroll, gtk_widget_unparent);
  g_clear_object (&self->time);
  g_clear_object (&self->date);
  g_clear_object (&self->note);
  g_clear_object (&self->summary);
  g_clear_object (&self->yes_word);
  g_clear_object (&self->yes_line);
  g_clear_object (&self->no_word);
  g_clear_object (&self->no_line);
  g_clear_object (&self->again);
  g_clear_pointer (&self->icon, g_free);
  g_clear_pointer (&self->state_label, g_free);
  g_clear_pointer (&self->decision_label, g_free);
  g_clear_pointer (&self->yes_icon, g_free);
  G_OBJECT_CLASS (vibe_face_parent_class)->dispose (object);
}

static void
vibe_face_class_init (VibeFaceClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vibe_face_dispose;
  widget_class->snapshot = vibe_face_snapshot;
  widget_class->size_allocate = vibe_face_size_allocate;
  widget_class->map = vibe_face_map;
  widget_class->unmap = vibe_face_unmap;
  gtk_widget_class_set_css_name (widget_class, "vibe-face");
  /* the colour band's role, the face being the band grown to the whole window */
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_STATUS);

  signals[SIGNAL_TALK] = g_signal_new ("talk", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 0);
  signals[SIGNAL_STATUS] = g_signal_new ("status", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 0);
  signals[SIGNAL_HALF_TAPPED] = g_signal_new ("half-tapped", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                              NULL, NULL, G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
  signals[SIGNAL_CHOOSE] = g_signal_new ("choose", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 1, G_TYPE_BOOLEAN);
  signals[SIGNAL_SUMMARY_TAPPED] = g_signal_new ("summary-tapped", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                                 NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_HELPER] = g_signal_new ("helper", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 0);
  signals[SIGNAL_SETTINGS] = g_signal_new ("settings", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                           NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_REPEAT] = g_signal_new ("repeat", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 0);
}

static void
vibe_face_init (VibeFace *self)
{
  GtkGesture *drag = gtk_gesture_drag_new ();
  GtkEventController *touches = gtk_event_controller_legacy_new ();
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "org.gnome.desktop.interface",
                                                                                 TRUE)
                                              : NULL;
  PangoLayout **layouts[] = {
    &self->word, &self->line2, &self->row_word, &self->time, &self->date, &self->note, &self->summary,
    &self->yes_word, &self->yes_line, &self->no_word, &self->no_line, &self->again,
  };

  self->colour = VIBE_BAND_NEUTRAL;
  self->motion = VIBE_FACE_STILL;
  self->said = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (self->said), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (self->said), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_xalign (GTK_LABEL (self->said), 0);
  gtk_label_set_yalign (GTK_LABEL (self->said), 0);
  gtk_widget_set_valign (self->said, GTK_ALIGN_START);
  self->said_scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (self->said_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (self->said_scroll), self->said);
  gtk_widget_set_parent (self->said_scroll, GTK_WIDGET (self));
  gtk_widget_set_child_visible (self->said_scroll, FALSE);
  for (guint i = 0; i < G_N_ELEMENTS (layouts); i++)
    *layouts[i] = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
  /* the status's values: a line each, ended in "…" where it is too long (status_layout) */
  for (guint i = 0; i < VIBE_FACE_STATUS_N; i++)
    {
      self->item_value[i] = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      pango_layout_set_single_paragraph_mode (self->item_value[i], TRUE);
      pango_layout_set_ellipsize (self->item_value[i], PANGO_ELLIPSIZE_END);
    }
  pango_layout_set_alignment (self->word, PANGO_ALIGN_CENTER);
  pango_layout_set_alignment (self->line2, PANGO_ALIGN_CENTER);
  pango_layout_set_wrap (self->yes_word, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->yes_line, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->no_word, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->no_line, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_wrap (self->again, PANGO_WRAP_WORD_CHAR);
  /* TRANSLATORS: Vision help's face, on a yes or no half tapped once: a second tap within half a second chooses it */
  pango_layout_set_text (self->again, _("Tap again"), -1);
  restyle (self);
  /* the font size and Bold text, Vision help's 1.3× among them, as they change */
  g_signal_connect_object (vibeos_text_get_default (), "changed", G_CALLBACK (restyle), self, G_CONNECT_SWAPPED);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (restyle), self, G_CONNECT_SWAPPED);

  /* the 12/24-hour setting as it changes; GSettings tells of a key's changes only once it has been read */
  if (schema && g_settings_schema_has_key (schema, "clock-format"))
    {
      self->interface = g_settings_new_full (schema, NULL, NULL);
      g_signal_connect_swapped (self->interface, "changed::clock-format", G_CALLBACK (update_time), self);
      g_free (g_settings_get_string (self->interface, "clock-format"));
    }
  update_time (self);
  /* Wi-Fi, the mobile network, the battery, Bluetooth and the weather under the date (the battery watched from now
   * on, the rest while the face is in sight: status_sync) */
  self->status = vibe_face_status_new ();
  g_signal_connect_swapped (self->status, "changed", G_CALLBACK (status_changed), self);
  update_description (self);

  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (drag), 0);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), self);
  g_signal_connect (drag, "cancel", G_CALLBACK (on_drag_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (drag));
  /* in the capture phase: before the drag gesture, whose claimed first finger would otherwise stop them here */
  gtk_event_controller_set_propagation_phase (touches, GTK_PHASE_CAPTURE);
  g_signal_connect (touches, "event", G_CALLBACK (on_touch), self);
  gtk_widget_add_controller (GTK_WIDGET (self), touches);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
}

GtkWidget *
vibe_face_new (void)
{
  return g_object_new (VIBE_TYPE_FACE, NULL);
}
