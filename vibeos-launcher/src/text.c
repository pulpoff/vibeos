/* Text (see text.h). */
#include "text.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include <glib.h>
#include <hb-ft.h>
#include <hb.h>
#include <math.h>
#include <string.h>
#include <unicode/ubidi.h>
#include <unicode/uchar.h>

#define ATLAS     2048
#define SUBPIXELS 4            /* horizontal glyph positions per pixel */

typedef struct {
  FT_Face    face;
  hb_font_t *hb;
} Face;

struct TextFont {
  int        id;
  float      px;
  int        weight;
  FcFontSet *set;              /* the family and its fallbacks, best first */
  Face      *faces;            /* loaded on first use, one per font in set */
  float      ascent, descent;
  char      *axes;             /* "opsz=18,ROND=0": variable font axes besides the weight */
};

typedef struct {
  float u0, v0, u1, v1;
  int   left, top, w, h;       /* the bitmap from the pen position, y up */
} Glyph;

typedef struct {
  int    x, y;                 /* the bitmap's top left from the layout's */
  Glyph *g;
} Placed;

struct TextLayout {
  GArray *placed;              /* Placed */
  int     lines;
  float   width, line_h;
};

/* A shaped glyph before the lines are broken, in the string's order (a right-to-left run's too) */
typedef struct {
  int    face;
  guint  gid;
  float  advance, dx, dy;      /* pixels */
  guint  cluster;              /* byte offset in the string */
  guint8 level;                /* its bidi embedding level: odd is right to left */
} Shaped;

static struct {
  FT_Library  ft;
  GHashTable *fonts;           /* "picked|family|weight|px|axes" -> TextFont */
  char       *picked;          /* the font picked, before VibeOS Roboto; NULL for the system's */
  GHashTable *glyphs;          /* guint64* -> Glyph */
  GPtrArray  *retired;         /* Glyphs text_clear_glyphs emptied: a layout made before may still point at one */
  GfxTex     *atlas;
  int         shelf_x, shelf_y, shelf_h;
  bool        full;
  int         nfonts;
} T;

bool
text_init (void)
{
  if (FT_Init_FreeType (&T.ft))
    return false;
  FcInit ();
  T.fonts = g_hash_table_new (g_str_hash, g_str_equal);
  T.glyphs = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, g_free);
  T.atlas = gfx_tex_new (ATLAS, ATLAS, GFX_FORMAT_R8);
  if (!T.atlas)
    return false;
  guint8 *zero = g_malloc0 (ATLAS * ATLAS);
  gfx_tex_write (T.atlas, 0, 0, ATLAS, ATLAS, zero, ATLAS);
  g_free (zero);
  return true;
}

static Face *
face_get (TextFont *f, int i)
{
  Face *fc = &f->faces[i];
  if (fc->face)
    return fc;
  FcChar8 *file = NULL;
  int index = 0;
  FcPatternGetString (f->set->fonts[i], FC_FILE, 0, &file);
  FcPatternGetInteger (f->set->fonts[i], FC_INDEX, 0, &index);
  if (!file || FT_New_Face (T.ft, (const char *) file, index, &fc->face)) {
    g_warning ("text: cannot open %s", file);
    fc->face = NULL;
    return i ? face_get (f, 0) : NULL;
  }
  if (FT_HAS_MULTIPLE_MASTERS (fc->face)) {
    /* a variable font: its weight axis at the asked weight */
    FT_MM_Var *mm = NULL;
    if (!FT_Get_MM_Var (fc->face, &mm)) {
      FT_Fixed coords[16];
      FT_UInt n = MIN (mm->num_axis, 16);
      FT_Get_Var_Design_Coordinates (fc->face, n, coords);
      g_auto (GStrv) axes = g_strsplit (f->axes ? f->axes : "", ",", -1);
      for (FT_UInt a = 0; a < n; a++) {
        FT_ULong tag = mm->axis[a].tag;
        double v = NAN;
        if (tag == FT_MAKE_TAG ('w', 'g', 'h', 't'))
          v = f->weight;
        for (int i = 0; axes[i]; i++)
          if (strlen (axes[i]) > 5 && axes[i][4] == '=' &&
              tag == FT_MAKE_TAG (axes[i][0], axes[i][1], axes[i][2], axes[i][3]))
            v = g_ascii_strtod (axes[i] + 5, NULL);
        if (!isnan (v))
          coords[a] = CLAMP ((FT_Fixed) lround (v * 65536), mm->axis[a].minimum, mm->axis[a].maximum);
      }
      FT_Set_Var_Design_Coordinates (fc->face, n, coords);
      FT_Done_MM_Var (T.ft, mm);
    }
  }
  FT_Set_Char_Size (fc->face, 0, (FT_F26Dot6) lroundf (f->px * 64), 72, 72);
  fc->hb = hb_ft_font_create_referenced (fc->face);
  hb_ft_font_set_load_flags (fc->hb, FT_LOAD_NO_HINTING);
  return fc;
}

TextFont *
text_font (const char *family, int weight, float px)
{
  return text_font_axes (family, weight, px, NULL);
}

void
text_set_picked (const char *family)
{
  g_free (T.picked);
  T.picked = family && *family ? g_strdup (family) : NULL;
}

void
text_clear_glyphs (void)
{
  GHashTableIter it;
  gpointer key, value;

  if (!T.retired)
    T.retired = g_ptr_array_new_with_free_func (g_free);
  g_hash_table_iter_init (&it, T.glyphs);
  while (g_hash_table_iter_next (&it, &key, &value)) {
    /* emptied, not freed: drawn, it is a quad of no size */
    memset (value, 0, sizeof (Glyph));
    g_ptr_array_add (T.retired, value);
    g_free (key);
    g_hash_table_iter_steal (&it);
  }
  /* the new glyphs write their whole cells, border and all, over what was there */
  T.shelf_x = T.shelf_y = T.shelf_h = 0;
  T.full = false;
}

TextFont *
text_font_axes (const char *family, int weight, float px, const char *axes)
{
  /* the system's family takes the font picked first; its axes are VibeOS Roboto's, which a font without them ignores */
  const char *first = T.picked && !strcmp (family, "VibeOS Roboto") ? T.picked : NULL;
  char *key = g_strdup_printf ("%s|%s|%d|%.2f|%s", first ? first : "", family, weight, px, axes ? axes : "");
  TextFont *f = g_hash_table_lookup (T.fonts, key);
  if (f) {
    g_free (key);
    return f;
  }
  f = g_new0 (TextFont, 1);
  f->id = ++T.nfonts;
  f->px = px;
  f->weight = weight;
  f->axes = g_strdup (axes);
  FcPattern *pat = FcPatternCreate ();
  if (first)
    FcPatternAddString (pat, FC_FAMILY, (const FcChar8 *) first);
  FcPatternAddString (pat, FC_FAMILY, (const FcChar8 *) family);
  FcPatternAddInteger (pat, FC_WEIGHT, FcWeightFromOpenType (weight));
  FcPatternAddDouble (pat, FC_PIXEL_SIZE, px);
  FcConfigSubstitute (NULL, pat, FcMatchPattern);
  FcDefaultSubstitute (pat);
  FcResult res;
  f->set = FcFontSort (NULL, pat, FcTrue, NULL, &res);
  FcPatternDestroy (pat);
  if (!f->set || !f->set->nfont) {
    g_warning ("text: no font for %s", family);
    return NULL;
  }
  f->faces = g_new0 (Face, f->set->nfont);
  Face *fc = face_get (f, 0);
  if (fc) {
    float upem = fc->face->units_per_EM;
    f->ascent = fc->face->ascender * px / upem;
    f->descent = -fc->face->descender * px / upem;
  }
  g_hash_table_insert (T.fonts, key, f);
  return f;
}

float text_ascent (TextFont *f) { return f->ascent; }
float text_descent (TextFont *f) { return f->descent; }
float text_line_height (TextFont *f) { return f->ascent + f->descent; }

/* ---- glyphs --------------------------------------------------------------------------------------------------- */

static Glyph *
glyph_get (TextFont *f, int face, guint gid, int sub)
{
  guint64 k = ((guint64) f->id << 40) | ((guint64) face << 32) | ((guint64) gid << 2) | (guint64) sub;
  Glyph *g = g_hash_table_lookup (T.glyphs, &k);
  if (g)
    return g;
  g = g_new0 (Glyph, 1);
  g_hash_table_insert (T.glyphs, g_memdup2 (&k, sizeof k), g);
  Face *fc = face_get (f, face);
  if (!fc || FT_Load_Glyph (fc->face, gid, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP))
    return g;
  FT_GlyphSlot slot = fc->face->glyph;
  if (slot->format == FT_GLYPH_FORMAT_OUTLINE)
    FT_Outline_Translate (&slot->outline, sub * 64 / SUBPIXELS, 0);
  if (FT_Render_Glyph (slot, FT_RENDER_MODE_NORMAL) || slot->bitmap.pixel_mode != FT_PIXEL_MODE_GRAY)
    return g;
  FT_Bitmap *b = &slot->bitmap;
  int w = b->width, h = b->rows;
  if (!w || !h)
    return g;
  /* a shelf in the atlas, with a pixel of nothing round the glyph so a scaled quad samples no neighbour */
  int pw = w + 2, ph = h + 2;
  if (T.shelf_x + pw > ATLAS) {
    T.shelf_y += T.shelf_h;
    T.shelf_x = 0;
    T.shelf_h = 0;
  }
  if (T.shelf_y + ph > ATLAS) {
    if (!T.full)
      g_warning ("text: the glyph atlas is full");
    T.full = true;
    return g;
  }
  int ax = T.shelf_x, ay = T.shelf_y;
  T.shelf_x += pw;
  T.shelf_h = MAX (T.shelf_h, ph);
  guint8 *buf = g_malloc0 ((gsize) pw * ph);
  for (int y = 0; y < h; y++)
    memcpy (buf + (gsize) (y + 1) * pw + 1, b->buffer + (gsize) y * b->pitch, w);
  gfx_tex_write (T.atlas, ax, ay, pw, ph, buf, pw);
  g_free (buf);
  g->u0 = (ax + 1) / (float) ATLAS;
  g->v0 = (ay + 1) / (float) ATLAS;
  g->u1 = (ax + 1 + w) / (float) ATLAS;
  g->v1 = (ay + 1 + h) / (float) ATLAS;
  g->left = slot->bitmap_left;
  g->top = slot->bitmap_top;
  g->w = w;
  g->h = h;
  return g;
}

/* ---- shaping -------------------------------------------------------------------------------------------------- */

static int
face_for (TextFont *f, gunichar c, int current)
{
  /* spaces, joiners and marks stay in the run they are in */
  if (current >= 0 && (g_unichar_isspace (c) || g_unichar_ismark (c) || c == 0x200d || (c >= 0xfe00 && c <= 0xfe0f)))
    return current;
  for (int i = 0; i < f->set->nfont; i++) {
    FcCharSet *cs = NULL;
    if (FcPatternGetCharSet (f->set->fonts[i], FC_CHARSET, 0, &cs) == FcResultMatch && FcCharSetHasChar (cs, c))
      return i;
  }
  return current >= 0 ? current : 0;
}

static void
shape_run (TextFont *f, int face, guint8 level, const char *utf8, int len, int start, int run_len, GArray *out)
{
  Face *fc = face_get (f, face);
  if (!fc)
    return;
  hb_buffer_t *buf = hb_buffer_create ();
  hb_buffer_add_utf8 (buf, utf8, len, start, run_len);
  hb_buffer_set_direction (buf, level & 1 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
  hb_buffer_guess_segment_properties (buf);
  hb_shape (fc->hb, buf, NULL, 0);
  unsigned n;
  hb_glyph_info_t *info = hb_buffer_get_glyph_infos (buf, &n);
  hb_glyph_position_t *pos = hb_buffer_get_glyph_positions (buf, &n);
  /* HarfBuzz gives a right-to-left run's glyphs in the order they are drawn: taken back into the string's, for the
   * lines to break in it, and put in the drawing order again line by line (text_layout) */
  for (unsigned k = 0; k < n; k++) {
    unsigned i = level & 1 ? n - 1 - k : k;
    Shaped s = { face, info[i].codepoint, pos[i].x_advance / 64.f, pos[i].x_offset / 64.f, pos[i].y_offset / 64.f,
                 info[i].cluster, level };
    g_array_append_val (out, s);
  }
  hb_buffer_destroy (buf);
}

/* The Unicode bidi algorithm's level for each byte of `utf8` (a character's on all of its bytes), and the paragraph's
 * (`*para`): its first strong character's direction, left to right when it has none, as Android's TextView does by
 * default. NULL when the whole string is left to right, as nearly every string is. */
static guint8 *
bidi_levels (const char *utf8, int len, guint8 *para)
{
  *para = 0;
  gboolean rtl = FALSE;
  for (const char *p = utf8; *p && !rtl; p = g_utf8_next_char (p)) {
    UCharDirection d = u_charDirection ((UChar32) g_utf8_get_char (p));
    rtl = d == U_RIGHT_TO_LEFT || d == U_RIGHT_TO_LEFT_ARABIC || d == U_RIGHT_TO_LEFT_EMBEDDING ||
          d == U_RIGHT_TO_LEFT_OVERRIDE || d == U_RIGHT_TO_LEFT_ISOLATE;
  }
  if (!rtl)
    return NULL;
  glong n16 = 0;
  gunichar2 *u16 = g_utf8_to_utf16 (utf8, len, NULL, &n16, NULL);
  UErrorCode err = U_ZERO_ERROR;
  UBiDi *bidi = ubidi_openSized ((int32_t) n16, 0, &err);
  if (u16)
    ubidi_setPara (bidi, (const UChar *) u16, (int32_t) n16, UBIDI_DEFAULT_LTR, NULL, &err);
  guint8 *levels = NULL;
  if (u16 && U_SUCCESS (err)) {
    levels = g_malloc0 (len + 1);
    *para = ubidi_getParaLevel (bidi);
    int32_t at = 0;
    for (const char *p = utf8; *p; p = g_utf8_next_char (p)) {
      guint8 level = ubidi_getLevelAt (bidi, at);
      memset (levels + (p - utf8), level, g_utf8_next_char (p) - p);
      at += g_utf8_get_char (p) > 0xffff ? 2 : 1;
    }
  }
  ubidi_close (bidi);
  g_free (u16);
  return levels;
}

/* the string's glyphs in its own order, a run for each face and bidi level; `para`: the paragraph's level (or NULL) */
static GArray *
shape_para (TextFont *f, const char *utf8, guint8 *para)
{
  GArray *out = g_array_new (FALSE, FALSE, sizeof (Shaped));
  int len = strlen (utf8);
  guint8 base = 0;
  g_autofree guint8 *levels = bidi_levels (utf8, len, &base);
  if (para)
    *para = base;
  int run_start = 0, run_face = -1;
  for (const char *p = utf8; *p; p = g_utf8_next_char (p)) {
    int face = face_for (f, g_utf8_get_char (p), run_face);
    if (run_face >= 0 && (face != run_face || (levels && levels[p - utf8] != levels[run_start]))) {
      shape_run (f, run_face, levels ? levels[run_start] : 0, utf8, len, run_start, (int) (p - utf8) - run_start, out);
      run_start = p - utf8;
    }
    run_face = face;
  }
  if (run_face >= 0)
    shape_run (f, run_face, levels ? levels[run_start] : 0, utf8, len, run_start, len - run_start, out);
  return out;
}

static GArray *
shape (TextFont *f, const char *utf8)
{
  return shape_para (f, utf8, NULL);
}

static float
span_width (GArray *g, guint a, guint b)
{
  float w = 0;
  for (guint i = a; i < b; i++)
    w += g_array_index (g, Shaped, i).advance;
  return w;
}

/* ---- line breaking -------------------------------------------------------------------------------------------- */

/* How a line too narrow for a word is broken: anywhere in it (text_layout's, as the launcher always did); only after
 * spaces, a word too wide for the line making the text not fit; or also inside a long word, before a likely syllable,
 * a hyphen ending the line (an app's label, text_layout_words) */
typedef enum { BREAK_ANY, BREAK_WORDS, BREAK_HYPHENATE } BreakMode;

#define MAX_LINES      16
#define HYPHEN_WORD    8        /* the fewest letters a word broken by a hyphen has, */
#define HYPHEN_PART    3        /* ... and each of its two parts */

/* a vowel of the Latin or Cyrillic alphabets, an accented one too (a syllable's core, for hyphen_point) */
static gboolean
is_vowel (gunichar c)
{
  gunichar d[4];
  gsize n = g_unichar_fully_decompose (g_unichar_tolower (c), FALSE, d, G_N_ELEMENTS (d));
  c = n ? d[0] : g_unichar_tolower (c);
  return (c < 0x80 && strchr ("aeiouy", (int) c)) || c == 0xe6 || c == 0xf8 || c == 0x153 ||
         g_utf8_strchr ("аеёиоуыэюяіїє", -1, c) != NULL;
}

static gunichar
char_at (const char *utf8, guint byte)
{
  return g_utf8_get_char (utf8 + byte);
}

/* two consonants a syllable may start with, never broken: a stop or f, v before r or l (tr, pl, пр, бл), ch, ph, sh,
 * th, ck */
static gboolean
onset (gunichar a, gunichar b)
{
  a = g_unichar_tolower (a);
  b = g_unichar_tolower (b);
  if ((b == 'r' || b == 'l') && a > 0 && a < 0x80 && strchr ("bcdfgkptv", (int) a))
    return TRUE;
  if ((b == 0x440 || b == 0x43b) && g_utf8_strchr ("бвгдкптф", -1, a))     /* р, л */
    return TRUE;
  if (b == 'h' && a > 0 && a < 0x80 && strchr ("cpst", (int) a))
    return TRUE;
  return a == 'c' && b == 'k';
}

/* the letter after the one at `byte`, 0 at `last` */
static gunichar
after (const char *utf8, guint byte, guint last)
{
  const char *n = g_utf8_next_char (utf8 + byte);
  return (guint) (n - utf8) < last ? g_utf8_get_char (n) : 0;
}

/* whether a syllable starts at the letter at `byte` (`before` the one before it): a consonant before a vowel, or the
 * start of a pair onset () keeps (or of sch) before one; not the inside of such a pair */
static gboolean
syllable_start (const char *utf8, guint byte, guint last, gunichar before)
{
  gunichar c = char_at (utf8, byte);
  if (is_vowel (c) || onset (before, c))
    return FALSE;
  guint b1 = (guint) (g_utf8_next_char (utf8 + byte) - utf8);
  gunichar n1 = after (utf8, byte, last), n2 = n1 ? after (utf8, b1, last) : 0;
  if (g_unichar_tolower (before) == 's' && g_unichar_tolower (c) == 'c' && g_unichar_tolower (n1) == 'h')
    return FALSE;
  if (is_vowel (n1))
    return TRUE;
  if (n1 && onset (c, n1) && is_vowel (n2))
    return TRUE;
  if (g_unichar_tolower (c) == 's' && g_unichar_tolower (n1) == 'c' && g_unichar_tolower (n2) == 'h') {
    guint b2 = (guint) (g_utf8_next_char (utf8 + b1) - utf8);
    return is_vowel (after (utf8, b2, last));
  }
  return FALSE;
}

/* Where a word starting at glyph `at` (the line's start) may be broken so that its first part and a hyphen take no
 * more than `room`: the glyph the next line starts with, 0 for nowhere. A word of HYPHEN_WORD letters or more, broken
 * between two letters with HYPHEN_PART letters on each side, at the start of a likely syllable where one fits (a
 * consonant before a vowel, or two that start one: Calcu-lator, Einstellun-gen, Сооб-щения, Rekenma-chine,
 * Bild-betrachter); nowhere else (Кале-ндарь is worse than a smaller size), never in right-to-left text. */
static guint
hyphen_point (GArray *g, const char *utf8, guint at, float room)
{
  guint end = at;
  while (end < g->len && !g_unichar_isspace (char_at (utf8, g_array_index (g, Shaped, end).cluster)))
    end++;
  guint first = g_array_index (g, Shaped, at).cluster;
  guint last = end < g->len ? g_array_index (g, Shaped, end).cluster : (guint) strlen (utf8);
  if (g_utf8_strlen (utf8 + first, last - first) < HYPHEN_WORD)
    return 0;
  guint syllable = 0;
  float w = 0;
  for (guint p = at + 1; p < end; p++) {
    Shaped *prev = &g_array_index (g, Shaped, p - 1), *s = &g_array_index (g, Shaped, p);
    w += prev->advance;
    if (w > room)
      break;
    if (s->cluster == prev->cluster || (s->level & 1) || (prev->level & 1))
      continue;
    gunichar before = char_at (utf8, prev->cluster), c = char_at (utf8, s->cluster);
    if (!g_unichar_isalpha (before) || !g_unichar_isalpha (c) ||
        g_utf8_strlen (utf8 + first, s->cluster - first) < HYPHEN_PART ||
        g_utf8_strlen (utf8 + s->cluster, last - s->cluster) < HYPHEN_PART)
      continue;
    if (syllable_start (utf8, s->cluster, last, before))
      syllable = p;
  }
  /* the last syllable's start that fits */
  return syllable;
}

/* The lines as [start, end) of g, greedy: broken after a space, else as `mode` says; hyph[line] when the line ends in
 * a hyphen. The last line allowed takes the rest. *fits: no word cut but by a hyphen, and every line within
 * max_width. */
static int
break_lines (GArray *g, const char *utf8, float max_width, int max_lines, BreakMode mode, float hyphen_w,
             guint *starts, guint *ends, gboolean *hyph, gboolean *fits)
{
  int nl = 0;
  guint at = 0;
  *fits = TRUE;
  while (at < g->len && nl < MIN (max_lines, MAX_LINES)) {
    hyph[nl] = FALSE;
    if (nl == max_lines - 1 || max_width <= 0) {
      starts[nl] = at;
      ends[nl++] = g->len;
      break;
    }
    float w = 0;
    guint i = at;
    int brk = -1;
    for (; i < g->len; i++) {
      Shaped *s = &g_array_index (g, Shaped, i);
      if (w + s->advance > max_width && i > at)
        break;
      w += s->advance;
      if (utf8[s->cluster] == ' ')
        brk = i;
    }
    /* a space where the line is full: the line ends before it (it is not drawn) */
    if (i < g->len && utf8[g_array_index (g, Shaped, i).cluster] == ' ')
      brk = i;
    starts[nl] = at;
    if (i == g->len) {
      ends[nl++] = i;
      break;
    }
    if (brk > (int) at) {
      ends[nl++] = brk;
      at = brk + 1;
    } else {
      /* one word wider than the line */
      guint p = mode == BREAK_HYPHENATE ? hyphen_point (g, utf8, at, max_width - hyphen_w) : 0;
      if (p) {
        hyph[nl] = TRUE;
        ends[nl++] = p;
        at = p;
      } else {
        if (mode != BREAK_ANY)
          *fits = FALSE;
        ends[nl++] = i;
        at = i;
      }
    }
    while (at < g->len && utf8[g_array_index (g, Shaped, at).cluster] == ' ')
      at++;
  }
  for (int line = 0; line < nl && max_width > 0; line++)
    if (span_width (g, starts[line], ends[line]) + (hyph[line] ? hyphen_w : 0) > max_width)
      *fits = FALSE;
  return nl;
}

/* ---- layout --------------------------------------------------------------------------------------------------- */

static TextLayout *
layout_lines (TextFont *f, const char *utf8, float max_width, int max_lines, TextAlign align, BreakMode mode,
              bool *fits_out)
{
  TextLayout *l = g_new0 (TextLayout, 1);
  l->placed = g_array_new (FALSE, FALSE, sizeof (Placed));
  if (fits_out)
    *fits_out = true;
  if (!f)
    return l;
  l->line_h = text_line_height (f);
  if (!utf8 || !*utf8)
    return l;
  guint8 para = 0;
  GArray *g = shape_para (f, utf8, &para);
  /* a right-to-left paragraph starts on the right: a start-aligned one that has a width to align in is put there */
  if (para & 1 && align == TEXT_LEFT && max_width > 0)
    align = TEXT_RIGHT;
  if (max_width <= 0 || max_lines < 1)
    max_lines = 1;

  guint starts[MAX_LINES], ends[MAX_LINES];
  gboolean hyph[MAX_LINES], fits;
  GArray *hyphen = mode == BREAK_HYPHENATE ? shape (f, "-") : NULL;
  int nl = break_lines (g, utf8, max_width, max_lines, mode, hyphen ? span_width (hyphen, 0, hyphen->len) : 0,
                        starts, ends, hyph, &fits);
  if (fits_out)
    *fits_out = fits;

  /* the last line too wide: cut it short and end it in an ellipsis */
  GArray *ell = NULL;
  if (max_width > 0 && nl && span_width (g, starts[nl - 1], ends[nl - 1]) > max_width) {
    ell = shape (f, "\xe2\x80\xa6");
    hyph[nl - 1] = FALSE;
    float ew = span_width (ell, 0, ell->len);
    guint e = ends[nl - 1];
    while (e > starts[nl - 1] && span_width (g, starts[nl - 1], e) + ew > max_width)
      e--;
    while (e > starts[nl - 1] && utf8[g_array_index (g, Shaped, e - 1).cluster] == ' ')
      e--;
    ends[nl - 1] = e;
  }

  for (int line = 0; line < nl; line++) {
    /* what ends the line after its own glyphs: the ellipsis, or a hyphen */
    GArray *end = ell && line == nl - 1 ? ell : hyph[line] ? hyphen : NULL;
    float lw = span_width (g, starts[line], ends[line]);
    if (end)
      lw += span_width (end, 0, end->len);
    l->width = MAX (l->width, lw);
    float x = 0;
    if (align == TEXT_CENTER)
      x = max_width > 0 ? (max_width - lw) / 2 : -lw / 2;
    else if (align == TEXT_RIGHT)
      x = max_width > 0 ? max_width - lw : -lw;
    float baseline = roundf (line * l->line_h + f->ascent);
    /* the line's glyphs, and the ellipsis or hyphen at its end, in the order they are drawn: the bidi algorithm's
     * reordering of the line by the glyphs' levels (L2), the ellipsis at the paragraph's level; all of them left to
     * right in the string's order when every level is 0 */
    guint n_line = ends[line] - starts[line], n_ell = end ? end->len : 0, n = n_line + n_ell;
    g_autofree Shaped **logical = g_new (Shaped *, n + 1);
    g_autofree Shaped **order = g_new (Shaped *, n + 1);
    g_autofree UBiDiLevel *levels = g_new (UBiDiLevel, n + 1);
    gboolean mixed = FALSE;
    for (guint i = 0; i < n; i++) {
      logical[i] = i < n_line ? &g_array_index (g, Shaped, starts[line] + i) : &g_array_index (end, Shaped, i - n_line);
      if (i >= n_line)
        logical[i]->level = para;
      mixed |= (levels[i] = logical[i]->level) != 0;
      order[i] = logical[i];
    }
    if (mixed) {
      g_autofree int32_t *map = g_new (int32_t, n + 1);
      ubidi_reorderVisual (levels, (int32_t) n, map);
      for (guint i = 0; i < n; i++)
        order[i] = logical[map[i]];
    }
    for (guint i = 0; i < n; i++) {
      Shaped *s = order[i];
      float pen = x + s->dx;
      float fl = floorf (pen);
      int sub = (int) lroundf ((pen - fl) * SUBPIXELS);
      if (sub == SUBPIXELS) {
        sub = 0;
        fl += 1;
      }
      Glyph *gl = glyph_get (f, s->face, s->gid, sub);
      if (gl->w) {
        Placed p = { (int) fl + gl->left, (int) (baseline - roundf (s->dy)) - gl->top, gl };
        g_array_append_val (l->placed, p);
      }
      x += s->advance;
    }
  }
  l->lines = nl;
  g_array_unref (g);
  if (ell)
    g_array_unref (ell);
  if (hyphen)
    g_array_unref (hyphen);
  return l;
}

TextLayout *
text_layout (TextFont *f, const char *utf8, float max_width, int max_lines, TextAlign align)
{
  return layout_lines (f, utf8, max_width, max_lines, align, BREAK_ANY, NULL);
}

TextLayout *
text_layout_words (TextFont *f, const char *utf8, float max_width, int max_lines, TextAlign align, bool hyphenate,
                   bool *fits)
{
  return layout_lines (f, utf8, max_width, max_lines, align, hyphenate ? BREAK_HYPHENATE : BREAK_WORDS, fits);
}

bool
text_fits_words (TextFont *f, const char *utf8, float max_width, int max_lines, bool hyphenate, int *lines)
{
  if (lines)
    *lines = 0;
  if (!f || !utf8 || !*utf8)
    return true;
  GArray *g = shape (f, utf8);
  GArray *hyphen = hyphenate ? shape (f, "-") : NULL;
  guint starts[MAX_LINES], ends[MAX_LINES];
  gboolean hyph[MAX_LINES], fits;
  int nl = break_lines (g, utf8, max_width, MAX (max_lines, 1), hyphenate ? BREAK_HYPHENATE : BREAK_WORDS,
                        hyphen ? span_width (hyphen, 0, hyphen->len) : 0, starts, ends, hyph, &fits);
  g_array_unref (g);
  if (hyphen)
    g_array_unref (hyphen);
  if (lines)
    *lines = nl;
  return fits;
}

void
text_layout_free (TextLayout *l)
{
  if (!l)
    return;
  g_array_unref (l->placed);
  g_free (l);
}

float text_layout_width (TextLayout *l) { return l->width; }
float text_layout_height (TextLayout *l) { return l->lines * l->line_h; }
int text_layout_lines (TextLayout *l) { return l->lines; }

void
text_draw (TextLayout *l, float x, float y, GfxColor c)
{
  if (!l || !l->placed->len)
    return;
  x = roundf (x);
  y = roundf (y);
  for (guint i = 0; i < l->placed->len; i++) {
    Placed *p = &g_array_index (l->placed, Placed, i);
    GfxInst *q = gfx_push (T.atlas, GFX_PIPE_QUAD);
    float a = c.a * q->a;
    q->x = x + p->x;
    q->y = y + p->y;
    q->w = p->g->w;
    q->h = p->g->h;
    q->u0 = p->g->u0; q->v0 = p->g->v0; q->u1 = p->g->u1; q->v1 = p->g->v1;
    q->r = c.r * a; q->g = c.g * a; q->b = c.b * a; q->a = a;
    q->mode = GFX_MODE_MASK;
  }
}

float
text_width (TextFont *f, const char *utf8)
{
  GArray *g = shape (f, utf8);
  float w = span_width (g, 0, g->len);
  g_array_unref (g);
  return w;
}
