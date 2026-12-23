/* An app's label (see labels.h). */
#include "labels.h"

#include <glib.h>
#include <math.h>
#include <stdlib.h>

/* what two lines, and a hyphen, are worth against one line of the same size */
#define TWO_LINES      0.95f
#define HYPHENATED     0.65f

/* ---- the font-size curve: libvibeos's (vibeos-text.c), the same numbers, so that the labels grow as the apps' text
 * does. A curve is the px of a few text sizes at one font size; sizes between them are interpolated, sizes under the
 * smallest one interpolated from 0, and sizes over the largest one keep its ratio. Font sizes between two curves
 * interpolate between them; under the first one, and over the last one, sp is plain multiplication. */

#define N_SIZES 9

static const float curve_sizes[N_SIZES] = { 8, 10, 12, 14, 18, 20, 24, 30, 100 };

static const struct {
  int   key;                    /* the font size times 100 */
  float px[N_SIZES];
} curves[] = {
  { 105, { 8.4f, 10.5f, 12.6f, 14.8f, 18.6f, 20.6f, 24.4f, 30, 100 } },
  { 110, { 8.8f, 11, 13.2f, 15.6f, 19.2f, 21.2f, 24.8f, 30, 100 } },
  { 115, { 9.2f, 11.5f, 13.8f, 16.4f, 19.8f, 21.8f, 25.2f, 30, 100 } },
  { 120, { 9.6f, 12, 14.4f, 17.2f, 20.4f, 22.4f, 25.6f, 30, 100 } },
  { 130, { 10.4f, 13, 15.6f, 18.8f, 21.6f, 23.6f, 26.4f, 30, 100 } },
  { 150, { 12, 15, 18, 22, 24, 26, 28, 30, 100 } },
  { 180, { 14.4f, 18, 21.6f, 24.4f, 27.6f, 30.8f, 32.8f, 34.8f, 100 } },
  { 200, { 16, 20, 24, 26, 30, 34, 36, 38, 100 } },
};

#define CURVE_START (curves[0].key / 100.0f - 0.01f)

static float
lerp (float from, float to, float t)
{
  return from + (to - from) * t;
}

static float
lerp_inverse (float from, float to, float value)
{
  return from != to ? CLAMP ((value - from) / (to - from), 0.0f, 1.0f) : 0.0f;
}

static float
curve_px (const float *px, float sp)
{
  float size = fabsf (sp), sign = sp < 0 ? -1.0f : sp > 0 ? 1.0f : 0.0f;
  float from_sp = 0, to_sp, from_px = 0, to_px;
  int below = -1;

  for (int i = 0; i < N_SIZES; i++) {
    if (curve_sizes[i] == size)
      return sign * px[i];
    if (curve_sizes[i] < size)
      below = i;
  }
  if (below == N_SIZES - 1)
    return sp * (px[N_SIZES - 1] / curve_sizes[N_SIZES - 1]);
  if (below >= 0) {
    from_sp = curve_sizes[below];
    from_px = px[below];
  }
  to_sp = curve_sizes[below + 1];
  to_px = px[below + 1];
  return sign * lerp (from_px, to_px, lerp_inverse (from_sp, to_sp, size));
}

double
label_sp_at_scale (double sp, double scale)
{
  float s = (float) scale, value = (float) sp;
  int key, higher;
  float t, px[N_SIZES];

  if (s < CURVE_START)
    return sp * scale;
  key = (int) (s * 100.0f);
  for (higher = 0; higher < (int) G_N_ELEMENTS (curves) && curves[higher].key < key; higher++)
    ;
  if (higher < (int) G_N_ELEMENTS (curves) && curves[higher].key == key)
    return curve_px (curves[higher].px, value);
  if (higher == 0 || higher == (int) G_N_ELEMENTS (curves))
    return sp * scale;
  t = lerp_inverse (curves[higher - 1].key / 100.0f, curves[higher].key / 100.0f, s);
  for (int i = 0; i < N_SIZES; i++)
    px[i] = lerp (curve_px (curves[higher - 1].px, curve_sizes[i]), curve_px (curves[higher].px, curve_sizes[i]), t);
  return curve_px (px, value);
}

double
label_scale (double setting)
{
  const char *env = g_getenv ("VIBEOS_FONT_SCALE");
  if (env && *env) {
    char *end;
    double value = g_ascii_strtod (env, &end);
    if (!*end && value > 0)
      setting = value;
  }
  if (!(setting > 0))
    setting = 1;
  return MIN (setting, LABEL_SCALE_MAX);
}

/* ---- fitting ------------------------------------------------------------------------------------------------- */

/* where the first line's top goes so that the ink's top is where it is at the size of 1 */
static float
top_for (TextFont *f, float px, float base_px, const LabelRoom *room)
{
  return room->baseline + LABEL_CAP_HEIGHT * (px - base_px) - text_ascent (f);
}

/* how deep `lines` lines of `f` reach below the ink's top */
static float
depth_of (TextFont *f, float px, int lines)
{
  return lines * text_line_height (f) - (text_ascent (f) - LABEL_CAP_HEIGHT * px);
}

/* the size from `from` down to `to` (in steps of `step`) and the way at which `name` does best in the wide room; 0
 * for none */
static float
search (const char *name, float from, float to, float step, const LabelRoom *room, LabelFont font_at, int *lines_out,
        bool *hyphen_out)
{
  float best = 0, best_px = 0;
  for (float s = from;; s = MAX (s - step, to)) {
    if (s <= best)
      break;
    TextFont *fs = font_at (s);
    int lines = 0;
    if (text_fits_words (fs, name, room->wide, 1, false, NULL)) {
      best = best_px = s;
      *lines_out = 1;
      *hyphen_out = false;
    } else if (s * TWO_LINES > best && depth_of (fs, s, 2) <= room->depth) {
      if (text_fits_words (fs, name, room->wide, 2, false, &lines) && lines == 2) {
        best = s * TWO_LINES;
        best_px = s;
        *lines_out = 2;
        *hyphen_out = false;
      } else if (s * HYPHENATED > best && text_fits_words (fs, name, room->wide, 2, true, &lines)) {
        best = s * HYPHENATED;
        best_px = s;
        *lines_out = lines;
        *hyphen_out = true;
      }
    }
    if (s <= to)
      break;
  }
  return best_px;
}

Label
label_fit (const char *name, float px, float base_px, float min_px, float step, const LabelRoom *room,
           LabelFont font_at)
{
  Label l = { 0 };
  TextFont *f = font_at (px);

  /* as it was: one line in the narrow room */
  if (text_fits_words (f, name, room->narrow, 1, false, NULL)) {
    l.layout = text_layout (f, name, room->narrow, 1, TEXT_CENTER);
    l.room = room->narrow;
    l.px = px;
    l.top = top_for (f, px, base_px, room);
    return l;
  }
  /* else the size and the way that do it best, no smaller than at a font size of 1 where any way fits (at 1: on two
   * lines, as a name cut short before is now), and smaller only where none does */
  int lines = 1;
  bool hyphen = false;
  step = MAX (step, 0.25f);
  float floor_px = MIN (px, base_px);
  float best_px = search (name, px, floor_px, step, room, font_at, &lines, &hyphen);
  if (!best_px && floor_px > min_px)
    best_px = search (name, MAX (floor_px - step, min_px), min_px, step, room, font_at, &lines, &hyphen);
  if (!best_px) {
    /* nothing fits: two lines at the least size, the second ending in "…" */
    TextFont *fm = font_at (min_px);
    l.layout = text_layout_words (fm, name, room->wide, 2, TEXT_CENTER, true, NULL);
    l.room = room->wide;
    l.px = min_px;
    l.top = top_for (fm, min_px, base_px, room);
    l.cut = true;
    return l;
  }
  TextFont *fb = font_at (best_px);
  bool fits = true;
  l.layout = text_layout_words (fb, name, room->wide, MAX (lines, 1), TEXT_CENTER, hyphen, &fits);
  l.room = room->wide;
  l.px = best_px;
  l.top = top_for (fb, best_px, base_px, room);
  l.cut = !fits;
  return l;
}

void
label_clear (Label *l)
{
  text_layout_free (l->layout);
  *l = (Label) { 0 };
}
