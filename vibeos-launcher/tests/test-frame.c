/* What a frame draws is on the GPU when its draws run, textures written while it is drawn too: the launcher's own
 * renderer (gfx.c) and text (text.c), over a backend of the test's that keeps to gfx-backend.h's order as a GPU does.
 * The copies it is handed during a frame land when the frame is submitted, ahead of the frame's draws, which then run
 * on its textures as they are by then; a copy handed after the frame is not in it. Each glyph quad's pixels are summed
 * from the atlas as its draw finds it.
 *   - The widgets' clocks lay their text out as they draw it, in the screen's pass. A home at rest draws the minute's
 *     frame and no other, so every glyph of every minute of a day (24 and 12 hours, at the clocks' sizes, centred as
 *     they are) and of every date of a year must show in the first frame that draws it: as many pixels as when the
 *     frame is drawn again with nothing new.
 *   - The same for a picture made while a frame is drawn (a widget's symbolic icon).
 *   - More written in a frame than its staging takes: gfx_frame_end asks for the next frame, which has the rest. */
#include "gfx-backend.h"
#include "text.h"

#include <glib.h>
#include <string.h>

/* ---- a backend, as a GPU runs it ---- */

typedef struct {
  GfxTex  base;
  guint8 *px;                    /* on the GPU */
} FakeTex;

typedef struct {
  FakeTex *tex;
  int      x, y, w, h;
  guint8  *data;
} Copy;

typedef struct {
  FakeTex *tex;
  GfxInst  inst;
} Drawn;

static struct {
  GfxInst *inst;                 /* the frame's instance memory */
  bool     in_frame, in_pass;
  GArray  *copies;               /* Copy: this frame's, landing at its submit */
  GArray  *drawn;                /* Drawn: this frame's draws */
  GArray  *ink;                  /* double: the last frame's quads' pixels, in their draw order */
  gsize    stage_left;           /* bytes of this frame's staging still free */
  gsize    stage_size;
  int      uploads_outside;      /* copies asked for outside a frame */
} F;

static bool
fake_init (struct wl_display *display, struct wl_surface *surface, int w, int h, bool allow_cpu)
{
  F.inst = g_malloc0 (GFX_INST_BYTES);
  F.copies = g_array_new (FALSE, FALSE, sizeof (Copy));
  F.drawn = g_array_new (FALSE, FALSE, sizeof (Drawn));
  F.ink = g_array_new (FALSE, FALSE, sizeof (double));
  F.stage_size = 8u << 20;
  return true;
}

static void fake_resize (int w, int h) { }
static void fake_screen_size (int *w, int *h) { *w = 1080; *h = 2400; }
static void fake_finish (void) { }

static int
bpp (GfxTex *t)
{
  return t->format == GFX_FORMAT_R8 ? 1 : 4;
}

static GfxTex *
fake_tex_new (int w, int h, GfxFormat format, bool target)
{
  FakeTex *t = g_new0 (FakeTex, 1);
  t->base = (GfxTex) { w, h, format, target };
  t->px = g_malloc0 ((gsize) w * h * (format == GFX_FORMAT_R8 ? 1 : 4));
  return &t->base;
}

static void
fake_tex_destroy (GfxTex *t)
{
  g_free (((FakeTex *) t)->px);
  g_free (t);
}

static void
land (FakeTex *t, int x, int y, int w, int h, const guint8 *data, int stride)
{
  int b = bpp (&t->base);
  for (int r = 0; r < h; r++)
    memcpy (t->px + ((gsize) (y + r) * t->base.w + x) * b, data + (gsize) r * stride, (gsize) w * b);
}

static bool
fake_upload (GfxTex *t, int x, int y, int w, int h, const void *pixels)
{
  if (!F.in_frame) {
    F.uploads_outside++;
    return true;
  }
  gsize size = (gsize) w * h * bpp (t);
  if (size > F.stage_left)
    return false;
  F.stage_left -= size;
  Copy c = { (FakeTex *) t, x, y, w, h, g_memdup2 (pixels, size) };
  g_array_append_val (F.copies, c);
  return true;
}

static void
fake_upload_now (GfxTex *t, int x, int y, int w, int h, const void *pixels, int stride)
{
  land ((FakeTex *) t, x, y, w, h, pixels, stride);
}

static GfxInst *
fake_frame_begin (void)
{
  g_assert_false (F.in_frame);
  F.in_frame = true;
  F.stage_left = F.stage_size;
  g_array_set_size (F.drawn, 0);
  return F.inst;
}

/* the quad's pixels in its texture, as its draw samples them: the sum over its texel rect, 0..1 each */
static double
sample (const Drawn *d)
{
  FakeTex *t = d->tex;
  int W = t->base.w, H = t->base.h, b = bpp (&t->base);
  int x0 = (int) (d->inst.u0 * W + 0.5f), x1 = (int) (d->inst.u1 * W + 0.5f);
  int y0 = (int) (d->inst.v0 * H + 0.5f), y1 = (int) (d->inst.v1 * H + 0.5f);
  double sum = 0;
  for (int y = MAX (0, y0); y < MIN (H, y1); y++)
    for (int x = MAX (0, x0); x < MIN (W, x1); x++)
      sum += t->px[((gsize) y * W + x) * b + (b == 4 ? 3 : 0)] / 255.0;
  return sum;
}

static void
fake_frame_end (void)
{
  g_assert_true (F.in_frame);
  g_assert_false (F.in_pass);
  /* the submit: the frame's copies, then its draws */
  for (guint i = 0; i < F.copies->len; i++) {
    Copy *c = &g_array_index (F.copies, Copy, i);
    land (c->tex, c->x, c->y, c->w, c->h, c->data, c->w * bpp (&c->tex->base));
    g_free (c->data);
  }
  g_array_set_size (F.copies, 0);
  g_array_set_size (F.ink, 0);
  for (guint i = 0; i < F.drawn->len; i++) {
    double s = sample (&g_array_index (F.drawn, Drawn, i));
    g_array_append_val (F.ink, s);
  }
  F.in_frame = false;
}

static void
fake_pass_begin (GfxTex *target, int w, int h, const float clear[4])
{
  g_assert_true (F.in_frame);
  F.in_pass = true;
}

static void
fake_pass_end (void)
{
  F.in_pass = false;
}

static void
fake_draw (GfxPipe pipe, GfxTex *tex, const GfxPush *push, uint32_t first, uint32_t count)
{
  g_assert_true (F.in_pass);
  for (uint32_t i = 0; i < count; i++) {
    const GfxInst *q = &F.inst[first + i];
    if (q->w <= 0 || q->h <= 0 || ((int) q->mode != GFX_MODE_MASK && (int) q->mode != GFX_MODE_TEX))
      continue;
    Drawn d = { (FakeTex *) tex, *q };
    g_array_append_val (F.drawn, d);
  }
}

#define FAKE { \
  .name = "fake", \
  .frames_in_flight = 0, \
  .max_upload = 4u << 20, \
  .init = fake_init, \
  .resize = fake_resize, \
  .screen_size = fake_screen_size, \
  .finish = fake_finish, \
  .tex_new = fake_tex_new, \
  .tex_destroy = fake_tex_destroy, \
  .upload = fake_upload, \
  .upload_now = fake_upload_now, \
  .frame_begin = fake_frame_begin, \
  .frame_end = fake_frame_end, \
  .pass_begin = fake_pass_begin, \
  .pass_end = fake_pass_end, \
  .draw = fake_draw, \
}

/* gfx.c takes one of these two: both are the test's */
const GfxBackend gfx_vk_backend = FAKE;
const GfxBackend gfx_gl_backend = FAKE;

/* ---- the clocks' text, as the widgets draw it ---- */

typedef struct {
  TextFont *f;
  const char *what;
} Sized;

static Sized fonts[6];
static int n_fonts;

/* a frame drawing `texts` (one per font) laid out in its screen pass, as widget-draw.c's lay does; the layouts kept
 * in `keep` to be drawn again; returns the frame's gfx_frame_end */
static bool
frame (char **texts, TextLayout **keep)
{
  g_assert_true (gfx_frame_begin ());
  gfx_pass_begin (NULL, (GfxColor) { 0, 0, 0, 1 });
  gfx_rect (0, 0, 1080, 2400, 0, (GfxColor) { 0.1f, 0.1f, 0.1f, 1 });
  for (int i = 0; i < n_fonts; i++) {
    if (!keep[i])
      keep[i] = text_layout (fonts[i].f, texts[i], 0, 1, TEXT_CENTER);
    text_draw (keep[i], 540.3f, 300 + 200 * i, (GfxColor) { 1, 1, 1, 1 });
  }
  gfx_pass_end ();
  return gfx_frame_end ();
}

static GArray *
ink_copy (void)
{
  GArray *a = g_array_sized_new (FALSE, FALSE, sizeof (double), F.ink->len);
  g_array_append_vals (a, F.ink->data, F.ink->len);
  return a;
}

/* each text drawn in a first frame that lays it out and in a second one that draws it again: the same pixels, and
 * every glyph some; returns the glyphs that showed fewer the first time */
static int
check (char **texts, const char *label)
{
  TextLayout *keep[G_N_ELEMENTS (fonts)] = { NULL };
  int missing = 0;

  g_assert_false (frame (texts, keep));
  g_autoptr (GArray) first = ink_copy ();
  g_assert_false (frame (texts, keep));
  g_assert_cmpuint (first->len, ==, F.ink->len);
  g_assert_cmpuint (F.ink->len, >, 0);
  for (guint i = 0; i < F.ink->len; i++) {
    double again = g_array_index (F.ink, double, i), was = g_array_index (first, double, i);
    g_assert_cmpfloat (again, >, 0);
    if (was < again - 1e-6) {
      if (missing++ == 0)
        g_test_message ("%s: glyph %u of the frame showed %.0f of its %.0f px", label, i, was, again);
    }
  }
  for (int i = 0; i < n_fonts; i++)
    text_layout_free (keep[i]);
  return missing;
}

static void
fonts_clocks (void)
{
  /* at a density of 3: the VibeOS clock's time (51 dp) and date (9 dp), DeskClock's time at its largest (80 dp), its
   * date (18 dp), the weather's temperature (28 dp), a 12 dp label */
  n_fonts = 0;
  fonts[n_fonts++] = (Sized) { text_font_axes ("VibeOS Roboto", 600, 152, "opsz=144,wdth=86"), "time" };
  fonts[n_fonts++] = (Sized) { text_font_axes ("VibeOS Roboto", 700, 27, "opsz=18,ROND=100"), "date" };
  fonts[n_fonts++] = (Sized) { text_font_axes ("VibeOS Roboto", 300, 240, "opsz=144"), "big time" };
  fonts[n_fonts++] = (Sized) { text_font_axes ("VibeOS Roboto", 500, 54, "opsz=18"), "big date" };
  fonts[n_fonts++] = (Sized) { text_font_axes ("VibeOS Roboto", 400, 84, "opsz=36"), "temperature" };
  fonts[n_fonts++] = (Sized) { text_font_axes ("VibeOS Roboto", 500, 36, "opsz=14"), "label" };
  for (int i = 0; i < n_fonts; i++)
    g_assert_nonnull (fonts[i].f);
}

/* every minute of a day, in 24 and 12 hours */
static void
test_minutes (void)
{
  int missing = 0, frames = 0;

  text_clear_glyphs ();
  fonts_clocks ();
  for (int h12 = 0; h12 < 2; h12++)
    for (int m = 0; m < 24 * 60; m++) {
      int h = m / 60, h12h = (h + 11) % 12 + 1;
      g_autofree char *time = h12 ? g_strdup_printf ("%d:%02d", h12h, m % 60)
                                  : g_strdup_printf ("%02d:%02d", h, m % 60);
      g_autofree char *ampm = g_strdup_printf ("%d:%02d %s", h12h, m % 60, h < 12 ? "AM" : "PM");
      g_autofree char *temp = g_strdup_printf ("%d°", m % 61 - 20);
      char *texts[] = { time, "Tue 22 Dec", time, "Tuesday, December 22", temp, ampm };
      missing += check (texts, time) > 0;
      frames++;
    }
  g_test_message ("%d of %d minutes had a glyph missing from their first frame", missing, frames);
  g_assert_cmpint (missing, ==, 0);
}

/* every date of a year, at 03:50 */
static void
test_dates (void)
{
  int missing = 0, frames = 0;

  text_clear_glyphs ();
  fonts_clocks ();
  for (int d = 0; d < 366; d++) {
    g_autoptr (GDateTime) jan1 = g_date_time_new_utc (2026, 1, 1, 3, 50, 0);
    g_autoptr (GDateTime) t = g_date_time_add_days (jan1, d);
    int dom = g_date_time_get_day_of_month (t);
    g_autofree char *wd = g_date_time_format (t, "%a"), *wday = g_date_time_format (t, "%A");
    g_autofree char *mon = g_date_time_format (t, "%b"), *month = g_date_time_format (t, "%B");
    g_autofree char *date = g_strdup_printf ("%s %d %s", wd, dom, mon);
    g_autofree char *full = g_strdup_printf ("%s, %s %d", wday, month, dom);
    g_autofree char *day = g_strdup_printf ("%d", dom);
    char *texts[] = { "03:50", date, day, full, day, full };
    missing += check (texts, date) > 0;
    frames++;
  }
  g_test_message ("%d of %d dates had a glyph missing from their first frame", missing, frames);
  g_assert_cmpint (missing, ==, 0);
}

/* a picture made while a frame is drawn (a symbolic icon, widget-draw.c) is there for it */
static void
test_picture (void)
{
  guint32 px[16 * 16];
  for (int i = 0; i < 16 * 16; i++)
    px[i] = 0xffffffff;
  g_assert_true (gfx_frame_begin ());
  gfx_pass_begin (NULL, (GfxColor) { 0, 0, 0, 1 });
  GfxTex *t = gfx_tex_from_bgra (16, 16, px, 16 * 4);
  gfx_image (t, 10, 10, 16, 16, 0, 1);
  gfx_pass_end ();
  g_assert_false (gfx_frame_end ());
  g_assert_cmpuint (F.ink->len, ==, 1);
  g_assert_cmpfloat (g_array_index (F.ink, double, 0), ==, 16 * 16);
  gfx_tex_free (t);
}

/* more written in a frame than its staging takes: the next frame is asked for, and has the rest */
static void
test_staging_full (void)
{
  TextLayout *keep[G_N_ELEMENTS (fonts)] = { NULL };
  char *texts[G_N_ELEMENTS (fonts)];

  text_clear_glyphs ();
  fonts_clocks ();
  n_fonts = 1;
  texts[0] = "0123456789";
  F.stage_size = 20000;            /* a glyph or two of 152 px */
  bool more = frame (texts, keep);
  g_assert_true (more);
  for (int i = 0; i < 20 && more; i++)
    more = frame (texts, keep);
  g_assert_false (more);
  for (guint i = 0; i < F.ink->len; i++)
    g_assert_cmpfloat (g_array_index (F.ink, double, i), >, 0);
  F.stage_size = 8u << 20;
  text_layout_free (keep[0]);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_assert_nonnull (g_getenv ("FONTCONFIG_FILE"));
  g_assert_true (gfx_init (NULL, NULL, 1080, 2400));
  g_assert_true (text_init ());
  g_test_add_func ("/frame/minutes", test_minutes);
  g_test_add_func ("/frame/dates", test_dates);
  g_test_add_func ("/frame/picture", test_picture);
  g_test_add_func ("/frame/staging-full", test_staging_full);
  int r = g_test_run ();
  g_assert_cmpint (F.uploads_outside, ==, 0);
  return r;
}
