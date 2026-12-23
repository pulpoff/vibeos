/* pdf-mupdf: every kind of document but comic books and TIFF, the backend (pdf-backend.h) that speaks MuPDF: PDF and
 * XPS as they are laid out; EPUB, FictionBook, Word, Excel and PowerPoint (OOXML), Markdown, and the Kindle books and
 * plain text pdf-engine.c turns into an EPUB's files and HTML, laid out by MuPDF's own HTML engine to the reader's
 * page and text (PdfReflow).
 *
 * Each document has a MuPDF context of its own, used on the engine's one thread only: no locks, nothing shared with
 * another document read at the same time (a cover made in the library while a book is open) but the system's font
 * files found for MuPDF, kept under a lock. MuPDF's warnings go to the debug log. The page loaded last and its text
 * are kept, as the same page is drawn, its links read and its text searched one after the other. */
#include "pdf-backend.h"

#include <fontconfig/fontconfig.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>
#include <mupdf/ucdn.h>
#include <string.h>

#define STORE_BYTES  (64u << 20)   /* MuPDF's cache of fonts, pictures and laid-out chapters */
#define META_MAX     4096

typedef struct {
  fz_context *ctx;
  fz_document *doc;
  pdf_document *pdf;             /* the PDF's own (labels, page sizes without loading the pages), or NULL */
  gboolean reflowable;
  gboolean hyphenated;           /* the hyphen packages' patterns given to its context (when first laid out) */
  gboolean direction_found, rtl; /* read right to left (mupdf_right_to_left), found once */
  int n_pages;
  char *title, *author;          /* metadata found by the reader that made the source (a Kindle book), or NULL */
  GBytes *cover;                 /* the cover's picture, found once (`cover_found`) */
  gboolean cover_found;
  GBytes *fb2;                   /* a FictionBook's own XML (for its cover and author) */
  /* the page loaded last */
  int page_number;
  fz_page *page;
  fz_rect bounds;
  /* the text of the page read last: a character an element, its quad, the line it is on (-1 between lines) */
  int text_number;
  gunichar *chars;
  fz_quad *quads;
  int *lines;
  gsize n_chars;
} Engine;

#define ENGINE(data) ((Engine *) (data))

/* ---- MuPDF's context ---------------------------------------------------------------------------------------------- */

static void
on_warning (void *user, const char *message)
{
  g_debug ("mupdf: %s", message);
}

static void
on_error (void *user, const char *message)
{
  g_debug ("mupdf error: %s", message);
}

/* ---- fonts -------------------------------------------------------------------------------------------------------- */

/* VibeOS's MuPDF (libmupdf28.2 1.28.2+ds1-4+vibeos1, patches/mupdf/) has only the 14 standard PDF fonts built in
 * (URW's, made from fonts-urw-base35's Type 1 fonts when it is built): a PDF's Times, Helvetica, Courier, Symbol and
 * ZapfDingbats, their other names (Arial, Times New Roman ...), and a book's serif, sans-serif and monospace are
 * MuPDF's own. The system's OpenType copies would be the same letters, but MuPDF reads no characters from their Symbol
 * (U+FFFD for a PDF's Greek). The rest come from the system's, here, by fontconfig:
 * - a font by its family (the reader's settings', PdfReflow's css; a book's) or a PDF's by its PostScript name, if the
 *   system has that font: not fontconfig's nearest, as MuPDF's own fonts are better than a stranger;
 * - the fonts a PDF in Chinese, Japanese or Korean does not embed: one with the characters of its collection;
 * - a character the font in use has not: a font with the letters of its script (Hebrew, Arabic, Han ...) and, but
 *   for Chinese, Japanese and Korean, the most symbols and emoji, which MuPDF asks for in the script of the text
 *   around them; in black and white (MuPDF draws no colour fonts: DejaVu Sans).
 * fontconfig is asked once a process for each: its answer (a file, or none) is kept. */

/* a letter of each script that has fonts: what a font for the script must have */
static const struct {
  int script;
  gunichar letter;
} script_letters[] = {
  { UCDN_SCRIPT_LATIN, 'a' }, { UCDN_SCRIPT_GREEK, 0x03B1 }, { UCDN_SCRIPT_CYRILLIC, 0x0436 },
  { UCDN_SCRIPT_ARMENIAN, 0x0561 }, { UCDN_SCRIPT_HEBREW, 0x05D0 }, { UCDN_SCRIPT_ARABIC, 0x0627 },
  { UCDN_SCRIPT_SYRIAC, 0x0710 }, { UCDN_SCRIPT_THAANA, 0x0780 }, { UCDN_SCRIPT_NKO, 0x07CA },
  { UCDN_SCRIPT_DEVANAGARI, 0x0915 }, { UCDN_SCRIPT_BENGALI, 0x0995 }, { UCDN_SCRIPT_GURMUKHI, 0x0A15 },
  { UCDN_SCRIPT_GUJARATI, 0x0A95 }, { UCDN_SCRIPT_ORIYA, 0x0B15 }, { UCDN_SCRIPT_TAMIL, 0x0B95 },
  { UCDN_SCRIPT_TELUGU, 0x0C15 }, { UCDN_SCRIPT_KANNADA, 0x0C95 }, { UCDN_SCRIPT_MALAYALAM, 0x0D15 },
  { UCDN_SCRIPT_SINHALA, 0x0D9A }, { UCDN_SCRIPT_THAI, 0x0E01 }, { UCDN_SCRIPT_LAO, 0x0E81 },
  { UCDN_SCRIPT_TIBETAN, 0x0F40 }, { UCDN_SCRIPT_MYANMAR, 0x1000 }, { UCDN_SCRIPT_GEORGIAN, 0x10D0 },
  { UCDN_SCRIPT_HANGUL, 0xAC00 }, { UCDN_SCRIPT_ETHIOPIC, 0x1200 }, { UCDN_SCRIPT_CHEROKEE, 0x13A0 },
  { UCDN_SCRIPT_CANADIAN_ABORIGINAL, 0x1401 }, { UCDN_SCRIPT_OGHAM, 0x1681 }, { UCDN_SCRIPT_RUNIC, 0x16A0 },
  { UCDN_SCRIPT_KHMER, 0x1780 }, { UCDN_SCRIPT_MONGOLIAN, 0x1820 }, { UCDN_SCRIPT_HIRAGANA, 0x3042 },
  { UCDN_SCRIPT_KATAKANA, 0x30A2 }, { UCDN_SCRIPT_BOPOMOFO, 0x3105 }, { UCDN_SCRIPT_HAN, 0x4E2D },
  { UCDN_SCRIPT_YI, 0xA000 }, { UCDN_SCRIPT_TIFINAGH, 0x2D30 }, { UCDN_SCRIPT_VAI, 0xA500 },
  { UCDN_SCRIPT_JAVANESE, 0xA984 }, { UCDN_SCRIPT_BALINESE, 0x1B13 }, { UCDN_SCRIPT_SUNDANESE, 0x1B83 },
  { UCDN_SCRIPT_CHAM, 0xAA00 }, { UCDN_SCRIPT_TAI_THAM, 0x1A20 }, { UCDN_SCRIPT_TAI_VIET, 0xAA80 },
  { UCDN_SCRIPT_TAI_LE, 0x1950 }, { UCDN_SCRIPT_NEW_TAI_LUE, 0x1980 }, { UCDN_SCRIPT_LIMBU, 0x1900 },
  { UCDN_SCRIPT_LEPCHA, 0x1C00 }, { UCDN_SCRIPT_OL_CHIKI, 0x1C5A }, { UCDN_SCRIPT_SAURASHTRA, 0xA882 },
  { UCDN_SCRIPT_GLAGOLITIC, 0x2C30 }, { UCDN_SCRIPT_COPTIC, 0x2C81 }, { UCDN_SCRIPT_BUGINESE, 0x1A00 },
  { UCDN_SCRIPT_TAGALOG, 0x1703 }, { UCDN_SCRIPT_SYLOTI_NAGRI, 0xA800 }, { UCDN_SCRIPT_MEETEI_MAYEK, 0xABC0 },
};

/* what has no script (punctuation, arrows, mathematics, shapes, emoji): MuPDF asks for those in the script of the
 * text around them, so a script's font is the one with its letters and the most of these */
static const gunichar symbols[] = { 0x2192, 0x2211, 0x221E, 0x2500, 0x25CF, 0x2605, 0x263A, 0x2713, 0x1F600, 0x1F44D };

/* a collection's language for fontconfig and a character of it (FZ_ADOBE_CNS, GB, JAPAN, KOREA) */
static const struct {
  const char *lang;
  gunichar letter;
} collections[] = { { "zh-tw", 0x4E2D }, { "zh-cn", 0x4E2D }, { "ja", 0x3042 }, { "ko", 0xAC00 } };

typedef struct {
  char *file;                    /* NULL: none */
  int index;
} FontFile;

static void
font_file_free (gpointer data)
{
  FontFile *f = data;

  g_free (f->file);
  g_free (f);
}

/* the reader's families */
static gboolean
is_reader_font (const char *name)
{
  for (const char *const *f = pdf_reader_fonts; *f; f++)
    if (!g_ascii_strcasecmp (name, *f))
      return TRUE;
  return !g_ascii_strcasecmp (name, "VibeOS Roboto");
}

/* `match` of `family` (any of its names) */
static gboolean
is_family (FcPattern *match, const char *family)
{
  FcChar8 *name;

  for (int i = 0; FcPatternGetString (match, FC_FAMILY, i, &name) == FcResultMatch; i++)
    if (!g_ascii_strcasecmp ((const char *) name, family))
      return TRUE;
  return FALSE;
}

/* `match` with the PostScript name `name` */
static gboolean
is_postscript (FcPattern *match, const char *name)
{
  FcChar8 *found;

  return FcPatternGetString (match, FC_POSTSCRIPT_NAME, 0, &found) == FcResultMatch
         && !g_ascii_strcasecmp ((const char *) found, name);
}

/* `match` with each of `chars` */
static gboolean
has_chars (FcPattern *match, const gunichar *chars, gsize n)
{
  FcCharSet *set;

  if (FcPatternGetCharSet (match, FC_CHARSET, 0, &set) != FcResultMatch)
    return FALSE;
  for (gsize i = 0; i < n; i++)
    if (!FcCharSetHasChar (set, chars[i]))
      return FALSE;
  return TRUE;
}

/* the file fontconfig matches `pattern` with (and destroys it), if it is `family` in the weight and slant asked for,
 * or the font named `postscript` (each: any, given NULL); or, given `chars` (a script's letter, a collection's
 * character), fontconfig's best font that has them. Kept under `key` */
static FontFile *
find_font_file (const char *key, FcPattern *pattern, const char *family, const char *postscript, const gunichar *chars,
                gsize n_chars)
{
  static GMutex lock;
  static GHashTable *found;
  FontFile *f;

  g_mutex_lock (&lock);
  if (!found)
    found = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, font_file_free);
  f = g_hash_table_lookup (found, key);
  if (!f)
    {
      FcPattern *match;
      FcResult result;
      FcChar8 *file;
      int asked, weight, slant;

      f = g_new0 (FontFile, 1);
      FcPatternAddBool (pattern, FC_SCALABLE, FcTrue);
      FcConfigSubstitute (NULL, pattern, FcMatchPattern);
      FcDefaultSubstitute (pattern);
      if (n_chars > 0)
        {
          /* the best that has them: fontconfig's best match may have more of the pattern's other characters but not
           * these */
          FcFontSet *sorted = FcFontSort (NULL, pattern, FcFalse, NULL, &result);

          match = NULL;
          for (int i = 0; sorted && !match && i < sorted->nfont; i++)
            if (has_chars (sorted->fonts[i], chars, n_chars))
              match = FcFontRenderPrepare (NULL, pattern, sorted->fonts[i]);
          if (sorted)
            FcFontSetDestroy (sorted);
        }
      else
        match = FcFontMatch (NULL, pattern, &result);
      if (match && (!family || is_family (match, family)) && (!postscript || is_postscript (match, postscript))
          && FcPatternGetString (match, FC_FILE, 0, &file) == FcResultMatch)
        {
          /* a family's: bold for bold, italic (or oblique) for italic, not the regular face, which MuPDF would not
           * embolden */
          gboolean styled = TRUE;

          if (family && FcPatternGetInteger (pattern, FC_WEIGHT, 0, &asked) == FcResultMatch
              && FcPatternGetInteger (match, FC_WEIGHT, 0, &weight) == FcResultMatch)
            styled = (asked >= FC_WEIGHT_DEMIBOLD) == (weight >= FC_WEIGHT_DEMIBOLD);
          if (family && styled && FcPatternGetInteger (pattern, FC_SLANT, 0, &asked) == FcResultMatch
              && FcPatternGetInteger (match, FC_SLANT, 0, &slant) == FcResultMatch)
            styled = (asked != FC_SLANT_ROMAN) == (slant != FC_SLANT_ROMAN);
          if (styled)
            {
              f->file = g_strdup ((const char *) file);
              FcPatternGetInteger (match, FC_INDEX, 0, &f->index);
            }
        }
      if (match)
        FcPatternDestroy (match);
      g_hash_table_insert (found, g_strdup (key), f);
    }
  g_mutex_unlock (&lock);
  FcPatternDestroy (pattern);
  return f;
}

static fz_font *
font_from_file (fz_context *ctx, const char *name, FontFile *f)
{
  fz_font *font = NULL;

  if (!f->file)
    return NULL;
  g_debug ("font %s: %s", name ? name : "(for a script)", f->file);
  fz_var (font);
  fz_try (ctx)
    font = fz_new_font_from_file (ctx, name, f->file, f->index & 0xffff, 0);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      font = NULL;
    }
  return font;
}

static FcPattern *
styled_pattern (const char *family, gboolean bold, gboolean italic)
{
  return FcPatternBuild (NULL, FC_FAMILY, FcTypeString, (const FcChar8 *) family, FC_WEIGHT, FcTypeInteger,
                         bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR, FC_SLANT, FcTypeInteger,
                         italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN, (char *) NULL);
}

/* a font by name. A PDF's come with the font's own name for it ("DejaVuSans,Bold", "ABCDEF+DejaVuSans"), a book's
 * (fz_load_html_font) with a family and a style. `needs_exact_metrics`: a PDF's font without a descriptor
 * (pdf_load_builtin_font), whose letters MuPDF then draws in its own Times if not here. */
static fz_font *
load_system_font (fz_context *ctx, const char *name, int bold, int italic, int needs_exact_metrics)
{
  const char *plus;
  g_autofree char *key = NULL, *postscript = NULL;
  FcPattern *pattern;
  fz_font *font;

  /* a standard font, by any of its names (pdf_clean_font_name gives another string for those), and a PDF's font
   * without a descriptor: MuPDF's own */
  if (!name || !*name || pdf_clean_font_name (name) != name || needs_exact_metrics)
    return NULL;
  /* the family of that name (the reader's, a book's) */
  key = g_strdup_printf ("family:%s:%d:%d", name, !!bold, !!italic);
  font = font_from_file (ctx, name, find_font_file (key, styled_pattern (name, bold, italic), name, NULL, NULL, 0));
  if (font || is_reader_font (name))
    return font;
  /* the font of that PostScript name (a PDF's), without the tag of a subset, its style after a hyphen */
  plus = strchr (name, '+');
  postscript = g_strdup (plus && plus - name == 6 ? plus + 1 : name);
  g_strdelimit (postscript, ",", '-');
  g_free (key);
  key = g_strdup_printf ("postscript:%s", postscript);
  pattern = FcPatternBuild (NULL, FC_POSTSCRIPT_NAME, FcTypeString, postscript, (char *) NULL);
  return font_from_file (ctx, name, find_font_file (key, pattern, NULL, postscript, NULL, 0));
}

/* a font for a PDF's unembedded Chinese, Japanese or Korean (`ordering`: the character collection) */
static fz_font *
load_system_cjk_font (fz_context *ctx, const char *name, int ordering, int serif)
{
  g_autofree char *key = NULL;
  FcPattern *pattern;

  if (ordering < 0 || ordering >= (int) G_N_ELEMENTS (collections))
    return NULL;
  key = g_strdup_printf ("cjk:%d:%d", ordering, !!serif);
  pattern = FcPatternBuild (NULL, FC_FAMILY, FcTypeString, serif ? "serif" : "sans-serif", FC_LANG, FcTypeString,
                            collections[ordering].lang, FC_COLOR, FcTypeBool, FcFalse, (char *) NULL);
  return font_from_file (ctx, name, find_font_file (key, pattern, NULL, NULL, &collections[ordering].letter, 1));
}

/* a font for the characters of `script` (in `language`) a font has not */
static fz_font *
load_system_fallback_font (fz_context *ctx, int script, int language, int serif, int bold, int italic)
{
  g_autofree char *key = NULL;
  const gunichar *chars = NULL;
  const char *lang = NULL;
  gsize n = 0;
  FcPattern *pattern;
  gboolean cjk = script == UCDN_SCRIPT_HAN || script == UCDN_SCRIPT_HIRAGANA || script == UCDN_SCRIPT_KATAKANA
                 || script == UCDN_SCRIPT_HANGUL || script == UCDN_SCRIPT_BOPOMOFO;

  if (script == UCDN_SCRIPT_COMMON || script == UCDN_SCRIPT_INHERITED)
    language = FZ_LANG_UNSET;
  else
    {
      for (gsize i = 0; !chars && i < G_N_ELEMENTS (script_letters); i++)
        if (script_letters[i].script == script)
          chars = &script_letters[i].letter, n = 1;
      if (!chars)
        return NULL;
    }
  if (script == UCDN_SCRIPT_HAN)
    lang = language == FZ_LANG_ja ? "ja" : language == FZ_LANG_ko ? "ko" : language == FZ_LANG_zh_Hant ? "zh-tw"
         : language == FZ_LANG_zh_Hans ? "zh-cn" : NULL;
  else if (script == UCDN_SCRIPT_ARABIC && (language == FZ_LANG_ur || language == FZ_LANG_urd))
    lang = "ur";
  key = g_strdup_printf ("script:%d:%s:%d", script, lang ? lang : "", !!serif);
  pattern = FcPatternBuild (NULL, FC_FAMILY, FcTypeString, serif ? "serif" : "sans-serif", FC_COLOR, FcTypeBool,
                            FcFalse, (char *) NULL);
  if (lang)
    FcPatternAddString (pattern, FC_LANG, (const FcChar8 *) lang);
  {
    FcCharSet *set = FcCharSetCreate ();

    for (gsize i = 0; i < n; i++)
      FcCharSetAddChar (set, chars[i]);
    /* and the symbols, which fontconfig counts the fonts' misses of; but not for Chinese, Japanese or Korean, where
     * the language's letter forms come first */
    for (gsize i = 0; !cjk && i < G_N_ELEMENTS (symbols); i++)
      FcCharSetAddChar (set, symbols[i]);
    FcPatternAddCharSet (pattern, FC_CHARSET, set);
    FcCharSetDestroy (set);
  }
  /* the script's letter, which the font must have; symbols alone: the font with the most of them, though not all */
  return font_from_file (ctx, NULL, find_font_file (key, pattern, NULL, NULL, chars, n));
}

/* ---- hyphenation -------------------------------------------------------------------------------------------------- */

/* MuPDF has TeX's hyphenation patterns of 48 languages built in (Russian, German, Polish and the other European ones;
 * Hebrew is not hyphenated), but not Ukrainian's; and Debian's 1.28 reads a pattern with a letter outside ASCII wrongly
 * (fz_hyphenate_insert_pattern stops after as many bytes as the pattern has characters, half a Cyrillic one), so
 * Russian words break in the wrong places (VibeOS's has the fix: patches/mupdf/). The hyphen packages' patterns (the
 * ones LibreOffice reads: hyphen-de, -es, -fr, -it, -nl, -pl, -ru and -uk, which vibeos-documents depends on, for
 * VibeOS's languages but English; hyphen/hyph_uk_UA.dic in a system data folder) are read here, put into MuPDF's tree
 * of patterns as they should be, and take the place of MuPDF's own: those of VibeOS's languages, and of the user's
 * where they are installed. A book's context is given them when it is first laid out (not a cover's, which is not). */

#define MAX_PATTERN 64

static const char *const always_hyphenated[] = { "de", "es", "fr", "it", "nl", "pl", "ru", "uk" };

/* a hyphen package's patterns for `language`, one a line, in UTF-8 (from the charset of its first line: German's and
 * Dutch's are Latin-1, Polish's Latin-2, Russian's KOI8-R). Left out: its settings (LEFTHYPHENMIN 2), comments, the
 * patterns that change a word's letters (with a "/"), and in a file of two levels (German's, French's) the first, for
 * compound words, which MuPDF's one level cannot use: the second is the ordinary patterns. NULL when there are none. */
static GBytes *
read_hyphen_patterns (const char *language)
{
  g_autofree char *prefix = g_strconcat ("hyph_", language, NULL);

  for (const char *const *data_dir = g_get_system_data_dirs (); *data_dir; data_dir++)
    {
      g_autofree char *folder = g_build_filename (*data_dir, "hyphen", NULL);
      g_autoptr (GDir) dir = g_dir_open (folder, 0, NULL);
      const char *name;

      while (dir && (name = g_dir_read_name (dir)))
        {
          g_autofree char *path = NULL, *contents = NULL, *text = NULL, *charset = NULL;
          g_auto (GStrv) lines = NULL;
          const char *rest;
          gsize length = 0;
          GString *patterns;

          if (!g_str_has_prefix (name, prefix) || !strchr ("_.", name[strlen (prefix)])
              || !g_str_has_suffix (name, ".dic"))
            continue;
          path = g_build_filename (folder, name, NULL);
          if (!g_file_get_contents (path, &contents, &length, NULL))
            continue;
          rest = memchr (contents, '\n', length);
          if (!rest)
            continue;
          charset = g_strstrip (g_strndup (contents, rest - contents));
          rest++;
          length -= rest - contents;
          if (!g_ascii_strcasecmp (charset, "UTF-8"))
            text = g_utf8_validate_len (rest, length, NULL) ? g_strndup (rest, length) : NULL;
          else
            text = g_convert (rest, length, "UTF-8", charset, NULL, NULL, NULL);
          if (!text)
            continue;
          lines = g_strsplit (text, "\n", -1);
          patterns = g_string_new (NULL);
          for (char **line = lines; *line; line++)
            {
              char *pattern = g_strstrip (*line);

              /* the first word of the line */
              pattern[strcspn (pattern, " \t")] = '\0';
              if (g_str_equal (pattern, "NEXTLEVEL"))
                {
                  g_string_truncate (patterns, 0);
                  continue;
                }
              if (!*pattern || *pattern == '%' || *pattern == '#' || g_ascii_isupper (*pattern)
                  || strchr (pattern, '/') || g_utf8_strlen (pattern, -1) >= MAX_PATTERN)
                continue;
              g_string_append_printf (patterns, "%s\n", pattern);
            }
          if (patterns->len)
            return g_string_free_to_bytes (patterns);
          g_string_free (patterns, TRUE);
        }
    }
  return NULL;
}

typedef struct {
  char *language;
  GBytes *patterns;
} Hyphenation;

static void
hyphenation_free (Hyphenation *h)
{
  g_free (h->language);
  g_clear_pointer (&h->patterns, g_bytes_unref);
  g_free (h);
}

/* the patterns there are of VibeOS's languages and of the user's, read once */
static GPtrArray *
hyphenations (void)
{
  static GPtrArray *found;
  static gsize done;

  if (g_once_init_enter (&done))
    {
      GPtrArray *all = g_ptr_array_new_with_free_func ((GDestroyNotify) hyphenation_free);
      g_autoptr (GPtrArray) languages = g_ptr_array_new_with_free_func (g_free);

      for (guint i = 0; i < G_N_ELEMENTS (always_hyphenated); i++)
        g_ptr_array_add (languages, g_strdup (always_hyphenated[i]));
      /* "uk_UA.UTF-8": "uk" */
      for (const char *const *name = g_get_language_names (); *name; name++)
        {
          g_autofree char *language = g_strndup (*name, strcspn (*name, "_.@"));

          if (strlen (language) >= 2 && strlen (language) <= 3 && g_ascii_islower (language[0])
              && !g_ptr_array_find_with_equal_func (languages, language, g_str_equal, NULL))
            g_ptr_array_add (languages, g_steal_pointer (&language));
        }
      for (guint i = 0; i < languages->len; i++)
        {
          GBytes *patterns = read_hyphen_patterns (languages->pdata[i]);

          if (patterns)
            {
              Hyphenation *h = g_new0 (Hyphenation, 1);

              h->language = g_strdup (languages->pdata[i]);
              h->patterns = patterns;
              g_ptr_array_add (all, h);
            }
        }
      found = all;
      g_once_init_leave (&done, 1);
    }
  return found;
}

/* `pattern` ("1ст", "а1", digits between the letters) put into `hyph`'s tree: its letters a path, its values at the end
 * of it, as fz_hyphenate_word reads them */
static void
insert_pattern (fz_context *ctx, fz_hyphenator *hyph, const char *pattern)
{
  int letters[MAX_PATTERN];
  char values[MAX_PATTERN + 1] = { 0 };
  int n = 0;
  fz_hyph_trie *node = hyph->trie;
  char *at_end;

  for (const char *p = pattern; *p && n < MAX_PATTERN; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (c >= '0' && c <= '9')
        values[n] = (char) (values[n] * 10 + (c - '0'));
      else
        letters[n++] = (int) c;
    }
  if (n == 0)
    return;
  for (int i = 0; i < n; i++)
    {
      fz_hyph_trie *child;

      for (child = node->child; child && child->ch != letters[i]; child = child->next)
        ;
      if (!child)
        {
          child = fz_pool_alloc (ctx, hyph->pool, sizeof *child);
          memset (child, 0, sizeof *child);
          child->ch = letters[i];
          child->next = node->child;
          node->child = child;
          hyph->node_count++;
        }
      node = child;
    }
  /* a multiple of 8: the pool rounds to 4 only, and the next node's pointers would not be aligned */
  at_end = fz_pool_alloc (ctx, hyph->pool, ((size_t) n + 1 + 7) & ~(size_t) 7);
  memcpy (at_end, values, (size_t) n + 1);
  node->patlen = (short) n;
  node->patval = at_end;
  hyph->pattern_count++;
}

/* `h`'s patterns given to a book's context, in the place of MuPDF's own of its language */
static void
add_hyphenator (fz_context *ctx, const Hyphenation *h)
{
  fz_hyphenator *hyph = NULL;
  fz_stream *empty = NULL;
  gsize size;
  const char *data = g_bytes_get_data (h->patterns, &size);
  g_auto (GStrv) patterns = g_strsplit (data, "\n", -1);

  fz_var (hyph);
  fz_var (empty);
  fz_try (ctx)
    {
      /* a hyphenator with no patterns: its pool and the tree's root */
      empty = fz_open_memory (ctx, (const unsigned char *) "", 0);
      hyph = fz_new_hyphenator_from_stream (ctx, empty);
      for (char **pattern = patterns; *pattern; pattern++)
        insert_pattern (ctx, hyph, *pattern);
      fz_register_hyphenator (ctx, fz_text_language_from_string (h->language), hyph);
      hyph = NULL;
    }
  fz_always (ctx)
    fz_drop_stream (ctx, empty);
  fz_catch (ctx)
    {
      g_debug ("mupdf: no hyphenation for %s: %s", h->language, fz_caught_message (ctx));
      fz_ignore_error (ctx);
      if (hyph)
        fz_drop_hyphenator (ctx, hyph);
    }
}

/* a book's context given the patterns read here */
static void
add_hyphenators (fz_context *ctx)
{
  GPtrArray *all = hyphenations ();

  for (guint i = 0; i < all->len; i++)
    add_hyphenator (ctx, all->pdata[i]);
}

static fz_context *
new_context (void)
{
  fz_context *ctx = fz_new_context (NULL, NULL, STORE_BYTES);

  if (!ctx)
    return NULL;
  fz_set_warning_callback (ctx, on_warning, NULL);
  fz_set_error_callback (ctx, on_error, NULL);
  fz_try (ctx)
    fz_register_document_handlers (ctx);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      fz_drop_context (ctx);
      return NULL;
    }
  fz_install_load_system_font_funcs (ctx, load_system_font, load_system_cjk_font, load_system_fallback_font);
  return ctx;
}

/* ---- the page and its text ---------------------------------------------------------------------------------------- */

static void
drop_text (Engine *e)
{
  e->text_number = -1;
  g_clear_pointer (&e->chars, g_free);
  g_clear_pointer (&e->quads, g_free);
  g_clear_pointer (&e->lines, g_free);
  e->n_chars = 0;
}

static void
drop_page (Engine *e)
{
  if (e->page)
    fz_drop_page (e->ctx, e->page);
  e->page = NULL;
  e->page_number = -1;
  drop_text (e);
}

static fz_page *
load_page (Engine *e, int number)
{
  fz_context *ctx = e->ctx;

  if (number < 0 || number >= e->n_pages)
    return NULL;
  if (e->page && e->page_number == number)
    return e->page;
  if (e->page)
    fz_drop_page (ctx, e->page);
  e->page = NULL;
  e->page_number = -1;
  fz_try (ctx)
    {
      e->page = fz_load_page (ctx, e->doc, number);
      e->bounds = fz_bound_page (ctx, e->page);
      e->page_number = number;
    }
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      if (e->page)
        fz_drop_page (ctx, e->page);
      e->page = NULL;
    }
  return e->page;
}

static void
add_char (GArray *chars, GArray *quads, GArray *lines, gunichar c, fz_quad q, int line)
{
  g_array_append_val (chars, c);
  g_array_append_val (quads, q);
  g_array_append_val (lines, line);
}

static void
read_block (fz_stext_block *block, GArray *chars, GArray *quads, GArray *lines, int *line)
{
  static const fz_quad none = { { 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 } };

  for (; block; block = block->next)
    {
      if (block->type == FZ_STEXT_BLOCK_STRUCT && block->u.s.down)
        {
          read_block (block->u.s.down->first_block, chars, quads, lines, line);
          continue;
        }
      if (block->type != FZ_STEXT_BLOCK_TEXT)
        continue;
      for (fz_stext_line *l = block->u.t.first_line; l; l = l->next)
        {
          gsize start = chars->len;

          if (!l->first_char)
            continue;
          /* "\r\n" between lines, as PDFium had it (pdf-text.c and the search go by it) */
          if (chars->len > 0)
            {
              add_char (chars, quads, lines, '\r', none, -1);
              add_char (chars, quads, lines, '\n', none, -1);
            }
          for (fz_stext_char *ch = l->first_char; ch; ch = ch->next)
            {
              gunichar c = ch->c > 0 && ch->c <= 0x10FFFF ? (gunichar) ch->c : 0xFFFD;

              add_char (chars, quads, lines, c, ch->quad, *line);
              /* a character outside the BMP takes two elements, as UTF-16 does: the second 0 */
              if (c > 0xFFFF)
                add_char (chars, quads, lines, 0, ch->quad, *line);
            }
          /* a word broken at the line's end ("astro-" then "nomy"): its hyphen is a soft one, which the search
           * joins across the break */
          if (chars->len - start >= 2 && l->next)
            {
              gunichar *last = &g_array_index (chars, gunichar, chars->len - 1);
              gunichar before = g_array_index (chars, gunichar, chars->len - 2);
              fz_stext_char *next = l->next->first_char;

              if ((*last == '-' || *last == 0x2010) && g_unichar_isalpha (before) && next
                  && g_unichar_islower ((gunichar) next->c))
                *last = 0x00AD;
            }
          (*line)++;
        }
    }
}

/* the page's text read (and kept), FALSE when it cannot be */
static gboolean
read_text (Engine *e, int number)
{
  fz_context *ctx = e->ctx;
  fz_page *page;
  fz_stext_page *text = NULL;
  GArray *chars, *quads, *lines;
  int line = 0;
  gboolean ok = TRUE;

  if (e->text_number == number && e->chars)
    return TRUE;
  drop_text (e);
  if (!(page = load_page (e, number)))
    return FALSE;
  chars = g_array_new (TRUE, FALSE, sizeof (gunichar));
  quads = g_array_new (FALSE, FALSE, sizeof (fz_quad));
  lines = g_array_new (FALSE, FALSE, sizeof (int));
  fz_var (text);
  fz_var (ok);
  fz_try (ctx)
    {
      fz_stext_options options = { 0 };

      options.flags = FZ_STEXT_CLIP;
      text = fz_new_stext_page_from_page (ctx, page, &options);
      read_block (text->first_block, chars, quads, lines, &line);
    }
  fz_always (ctx)
    fz_drop_stext_page (ctx, text);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      ok = FALSE;
    }
  e->n_chars = chars->len;
  e->chars = (gunichar *) g_array_free (chars, FALSE);
  e->quads = (fz_quad *) g_array_free (quads, FALSE);
  e->lines = (int *) g_array_free (lines, FALSE);
  e->text_number = number;
  return ok;
}

/* ---- opening -------------------------------------------------------------------------------------------------------- */

static void
mupdf_free (gpointer data)
{
  Engine *e = ENGINE (data);

  drop_page (e);
  if (e->doc)
    fz_drop_document (e->ctx, e->doc);
  fz_drop_context (e->ctx);
  g_free (e->title);
  g_free (e->author);
  g_clear_pointer (&e->cover, g_bytes_unref);
  g_clear_pointer (&e->fb2, g_bytes_unref);
  g_free (e);
}

/* a book's files (name -> GBytes) as an archive MuPDF reads: an EPUB's, of a Kindle book */
static fz_archive *
tree_archive (fz_context *ctx, GHashTable *files)
{
  GHashTableIter iter;
  gpointer key, value;
  fz_tree *tree = NULL;
  fz_archive *archive = NULL;
  fz_buffer *buffer = NULL;

  fz_var (tree);
  fz_var (buffer);
  fz_var (archive);
  fz_try (ctx)
    {
      g_hash_table_iter_init (&iter, files);
      while (g_hash_table_iter_next (&iter, &key, &value))
        {
          gsize size;
          const guint8 *data = g_bytes_get_data (value, &size);

          buffer = fz_new_buffer_from_copied_data (ctx, data, size);
          tree = fz_tree_insert (ctx, tree, key, buffer);
          buffer = NULL;
        }
      archive = fz_new_tree_archive (ctx, tree);
    }
  fz_catch (ctx)
    {
      fz_drop_buffer (ctx, buffer);
      fz_drop_tree (ctx, tree, (void (*) (fz_context *, void *)) fz_drop_buffer);
      fz_rethrow (ctx);
    }
  return archive;
}

gpointer
pdf_mupdf_open (const PdfSource *source, const char *password, PdfEngineStatus *status)
{
  fz_context *ctx = new_context ();
  fz_document *doc = NULL;
  fz_stream *stream = NULL;
  fz_archive *dir = NULL;
  fz_buffer *buffer = NULL;
  Engine *e;
  int n = 0, needs = 0, authenticated = 1, reflowable = 0;

  if (!ctx)
    {
      *status = PDF_ENGINE_FAILED;
      return NULL;
    }
  *status = PDF_ENGINE_OK;
  fz_var (doc);
  fz_var (stream);
  fz_var (dir);
  fz_var (buffer);
  fz_try (ctx)
    {
      if (source->files)
        dir = tree_archive (ctx, source->files);
      if (source->bytes)
        {
          gsize size;
          const guint8 *data = g_bytes_get_data (source->bytes, &size);

          buffer = fz_new_buffer_from_copied_data (ctx, data, size);
          stream = fz_open_buffer (ctx, buffer);
        }
      else if (source->path && !dir)
        stream = fz_open_file (ctx, source->path);
      doc = fz_open_document_with_stream_and_dir (ctx, source->magic, stream, dir);
      needs = fz_needs_password (ctx, doc);
      if (needs)
        authenticated = password && fz_authenticate_password (ctx, doc, password);
      if (authenticated)
        {
          reflowable = fz_is_document_reflowable (ctx, doc);
          /* a book is laid out first to the reader's page (pdf_engine_layout): counting its pages now would lay it
           * out to MuPDF's own */
          n = reflowable ? 1 : fz_count_pages (ctx, doc);
        }
    }
  fz_always (ctx)
    {
      fz_drop_stream (ctx, stream);
      fz_drop_archive (ctx, dir);
      fz_drop_buffer (ctx, buffer);
    }
  fz_catch (ctx)
    {
      int code = fz_caught (ctx);

      g_debug ("mupdf: %s cannot be opened: %s", source->path ? source->path : "a document", fz_caught_message (ctx));
      fz_ignore_error (ctx);
      *status = code == FZ_ERROR_SYSTEM ? PDF_ENGINE_NOT_FOUND
                : code == FZ_ERROR_UNSUPPORTED && doc ? PDF_ENGINE_UNSUPPORTED : PDF_ENGINE_NOT_PDF;
    }
  if (*status == PDF_ENGINE_OK && !authenticated)
    *status = PDF_ENGINE_PASSWORD;
  if (*status == PDF_ENGINE_OK && n < 1)
    *status = PDF_ENGINE_NOT_PDF;
  if (*status != PDF_ENGINE_OK)
    {
      if (doc)
        fz_drop_document (ctx, doc);
      fz_drop_context (ctx);
      return NULL;
    }
  e = g_new0 (Engine, 1);
  e->ctx = ctx;
  e->doc = doc;
  e->pdf = pdf_specifics (ctx, doc);
  e->reflowable = reflowable;
  e->n_pages = n;
  e->page_number = e->text_number = -1;
  e->title = g_strdup (source->title);
  e->author = g_strdup (source->author);
  if (source->cover)
    {
      e->cover = g_bytes_ref (source->cover);
      e->cover_found = TRUE;
    }
  if (source->magic && g_str_equal (source->magic, "application/x-fictionbook+xml") && source->bytes)
    e->fb2 = g_bytes_ref (source->bytes);
  return e;
}

/* ---- the pages ---------------------------------------------------------------------------------------------------- */

static gboolean
mupdf_reflowable (gpointer data)
{
  return ENGINE (data)->reflowable;
}

/* the book laid out to `reflow` (and its direction, when found right to left) */
static void
lay_out (Engine *e, const PdfReflow *reflow)
{
  fz_context *ctx = e->ctx;
  g_autofree char *css = g_strconcat (reflow->css ? reflow->css : "", e->rtl ? "@page{direction:rtl}" : "", NULL);
  int n = e->n_pages;

  drop_page (e);
  fz_var (n);
  fz_try (ctx)
    {
      fz_style_document (ctx, e->doc, 1, css);
      fz_layout_document (ctx, e->doc, MAX (reflow->width, 72), MAX (reflow->height, 72), MAX (reflow->em, 4));
      n = fz_count_pages (ctx, e->doc);
    }
  fz_catch (ctx)
    {
      g_warning ("pdf: the book cannot be laid out: %s", fz_caught_message (ctx));
      fz_ignore_error (ctx);
    }
  e->n_pages = MAX (n, 1);
}

static gboolean mupdf_right_to_left (gpointer data);

/* A book read right to left is laid out so: right to left the base direction of each of its paragraphs (MuPDF takes
 * a book's as left to right unless its markup says otherwise, which few do: their headings and the last lines of
 * their paragraphs went to the left), found from the first layout's pages, which is then done again */
static int
mupdf_layout (gpointer data, const PdfReflow *reflow)
{
  Engine *e = ENGINE (data);

  if (!e->reflowable)
    return e->n_pages;
  if (!e->hyphenated)
    {
      add_hyphenators (e->ctx);
      e->hyphenated = TRUE;
    }
  lay_out (e, reflow);
  if (!e->direction_found && mupdf_right_to_left (e))
    lay_out (e, reflow);
  return e->n_pages;
}

static GArray *
mupdf_chapters (gpointer data)
{
  Engine *e = ENGINE (data);
  fz_context *ctx = e->ctx;
  GArray *first = g_array_new (FALSE, FALSE, sizeof (int));
  int at = 0;

  fz_try (ctx)
    {
      int n = fz_count_chapters (ctx, e->doc);

      for (int c = 0; c < n; c++)
        {
          g_array_append_val (first, at);
          at += fz_count_chapter_pages (ctx, e->doc, c);
        }
    }
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      g_array_set_size (first, 0);
    }
  if (first->len == 0)
    g_array_append_val (first, at);
  return first;
}

static int
mupdf_n_pages (gpointer data)
{
  return ENGINE (data)->n_pages;
}

static void
mupdf_page_size (gpointer data, int page, double *width, double *height)
{
  Engine *e = ENGINE (data);
  fz_context *ctx = e->ctx;
  fz_rect box = fz_empty_rect;
  gboolean known = FALSE;

  /* a PDF's pages measured from their dictionaries, none loaded: a book of a thousand pages opens at once */
  if (e->pdf)
    {
      /* braced: fz_try and fz_catch are statements of their own, not one */
      fz_var (known);
      fz_try (ctx)
        {
          pdf_obj *object = pdf_lookup_page_obj (ctx, e->pdf, page);
          fz_matrix ctm;

          pdf_page_obj_transform (ctx, object, &box, &ctm);
          box = fz_transform_rect (box, ctm);
          known = TRUE;
        }
      fz_catch (ctx)
        {
          fz_report_error (ctx);
          known = FALSE;
        }
    }
  if (!known && load_page (e, page))
    {
      box = e->bounds;
      known = TRUE;
    }
  /* a page that says nothing of its size: A4 */
  *width = known && box.x1 - box.x0 >= 1 ? box.x1 - box.x0 : 595;
  *height = known && box.y1 - box.y0 >= 1 ? box.y1 - box.y0 : 842;
}

static char *
mupdf_page_label (gpointer data, int page)
{
  Engine *e = ENGINE (data);
  char label[256] = "";

  if (!e->pdf)
    return NULL;
  fz_try (e->ctx)
    pdf_page_label (e->ctx, e->pdf, page, label, sizeof label);
  fz_catch (e->ctx)
    {
      fz_report_error (e->ctx);
      return NULL;
    }
  g_strstrip (label);
  if (!*label || !g_utf8_validate (label, -1, NULL))
    return NULL;
  {
    g_autofree char *number = g_strdup_printf ("%d", page + 1);

    if (g_str_equal (label, number))
      return NULL;
  }
  return g_strdup (label);
}

static GBytes *
mupdf_render (gpointer data, int page, int full_width, int full_height, int x, int y, int width, int height,
              gsize *stride)
{
  Engine *e = ENGINE (data);
  fz_context *ctx = e->ctx;
  fz_pixmap *pixmap = NULL;
  fz_device *device = NULL;
  GBytes *bytes = NULL;
  fz_page *p = load_page (e, page);

  if (!p)
    return NULL;
  fz_var (pixmap);
  fz_var (device);
  fz_var (bytes);
  fz_try (ctx)
    {
      double pw = MAX (e->bounds.x1 - e->bounds.x0, 1), ph = MAX (e->bounds.y1 - e->bounds.y0, 1);
      fz_matrix ctm = fz_translate (-e->bounds.x0, -e->bounds.y0);

      ctm = fz_concat (ctm, fz_scale (full_width / pw, full_height / ph));
      ctm = fz_concat (ctm, fz_translate (-x, -y));
      /* B G R A, premultiplied, on white */
      pixmap = fz_new_pixmap (ctx, fz_device_bgr (ctx), width, height, NULL, 1);
      fz_clear_pixmap_with_value (ctx, pixmap, 255);
      device = fz_new_draw_device (ctx, fz_identity, pixmap);
      fz_run_page (ctx, p, device, ctm, NULL);
      fz_close_device (ctx, device);
      *stride = fz_pixmap_stride (ctx, pixmap);
      bytes = g_bytes_new (fz_pixmap_samples (ctx, pixmap), *stride * height);
    }
  fz_always (ctx)
    {
      fz_drop_device (ctx, device);
      fz_drop_pixmap (ctx, pixmap);
    }
  fz_catch (ctx)
    {
      g_debug ("mupdf: page %d not drawn: %s", page, fz_caught_message (ctx));
      fz_ignore_error (ctx);
      g_clear_pointer (&bytes, g_bytes_unref);
    }
  return bytes;
}

/* ---- metadata ------------------------------------------------------------------------------------------------------ */

static char *
lookup (Engine *e, const char *key)
{
  char *value = g_malloc0 (META_MAX);
  int n = -1;

  fz_try (e->ctx)
    n = fz_lookup_metadata (e->ctx, e->doc, key, value, META_MAX);
  fz_catch (e->ctx)
    {
      fz_report_error (e->ctx);
      n = -1;
    }
  if (n <= 0 || !g_utf8_validate (value, -1, NULL))
    {
      g_free (value);
      return NULL;
    }
  g_strstrip (value);
  if (!*value)
    g_clear_pointer (&value, g_free);
  return value;
}

/* a FictionBook's XML: `what` "author" (its authors' names) or "cover" (the coverpage's binary's id) */
static fz_xml *
fb2_parse (Engine *e)
{
  fz_context *ctx = e->ctx;
  fz_buffer *buffer = NULL;
  fz_xml *xml = NULL;
  gsize size;
  const guint8 *data;

  if (!e->fb2)
    return NULL;
  data = g_bytes_get_data (e->fb2, &size);
  fz_var (buffer);
  fz_var (xml);
  fz_try (ctx)
    {
      /* a copy: the parser ends the buffer with a NUL, which it cannot do to shared storage */
      buffer = fz_new_buffer_from_copied_data (ctx, data, size);
      xml = fz_parse_xml (ctx, buffer, 0);
    }
  fz_always (ctx)
    fz_drop_buffer (ctx, buffer);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      xml = NULL;
    }
  return xml;
}

static fz_xml *
fb2_title_info (fz_xml *root)
{
  fz_xml *book = fz_xml_find (root, "FictionBook");
  fz_xml *description = book ? fz_xml_find_down (book, "description") : NULL;

  return description ? fz_xml_find_down (description, "title-info") : NULL;
}

static char *
fb2_text (fz_xml *node)
{
  fz_xml *child = node ? fz_xml_down (node) : NULL;
  const char *text = child ? fz_xml_text (child) : NULL;

  return text ? g_strstrip (g_strdup (text)) : g_strdup ("");
}

static char *
fb2_authors (Engine *e)
{
  fz_xml *root = fb2_parse (e), *info = root ? fb2_title_info (root) : NULL;
  GString *names = g_string_new (NULL);

  for (fz_xml *a = info ? fz_xml_find_down (info, "author") : NULL; a; a = fz_xml_find_next (a, "author"))
    {
      g_autofree char *first = fb2_text (fz_xml_find_down (a, "first-name"));
      g_autofree char *middle = fb2_text (fz_xml_find_down (a, "middle-name"));
      g_autofree char *last = fb2_text (fz_xml_find_down (a, "last-name"));
      g_autofree char *nick = fb2_text (fz_xml_find_down (a, "nickname"));
      g_autofree char *name = g_strjoin (" ", first, middle, last, NULL);
      char **parts = g_strsplit (name, " ", -1);
      g_autofree char *joined = NULL;
      GStrvBuilder *builder = g_strv_builder_new ();
      g_auto (GStrv) words = NULL;

      for (char **p = parts; *p; p++)
        if (**p)
          g_strv_builder_add (builder, *p);
      words = g_strv_builder_end (builder);
      g_strv_builder_unref (builder);
      g_strfreev (parts);
      joined = g_strjoinv (" ", words);
      if (!*joined)
        g_set_str (&joined, nick);
      if (*joined)
        g_string_append_printf (names, "%s%s", names->len ? ", " : "", joined);
    }
  if (root)
    fz_drop_xml (e->ctx, root);
  if (!names->len || !g_utf8_validate (names->str, -1, NULL))
    {
      g_string_free (names, TRUE);
      return NULL;
    }
  return g_string_free (names, FALSE);
}

static char *
mupdf_metadata (gpointer data, PdfMeta field)
{
  Engine *e = ENGINE (data);
  static const char *const keys[] = {
    FZ_META_INFO_TITLE, FZ_META_INFO_AUTHOR, FZ_META_INFO_SUBJECT, FZ_META_INFO_KEYWORDS, FZ_META_INFO_CREATOR,
    FZ_META_INFO_PRODUCER,
  };

  if (field == PDF_META_TITLE && e->title)
    return g_strdup (e->title);
  if (field == PDF_META_AUTHOR && e->author)
    return g_strdup (e->author);
  if (field == PDF_META_AUTHOR && e->fb2)
    return fb2_authors (e);
  return lookup (e, keys[field]);
}

/* "D:20261201093000+01'00'": a PDF's date */
static GDateTime *
parse_date (const char *text)
{
  int y = 0, mo = 1, d = 1, h = 0, mi = 0, s = 0, oh = 0, om = 0, sign = 0;
  const char *p = text;
  g_autoptr (GTimeZone) zone = NULL;

  if (g_str_has_prefix (p, "D:"))
    p += 2;
#define DIGITS(var, n)                                                                                                \
  do                                                                                                                 \
    {                                                                                                                \
      int v = 0, k;                                                                                                  \
      for (k = 0; k < (n) && g_ascii_isdigit (p[k]); k++)                                                            \
        v = v * 10 + (p[k] - '0');                                                                                   \
      if (k < (n))                                                                                                   \
        goto done;                                                                                                   \
      (var) = v;                                                                                                     \
      p += (n);                                                                                                      \
    }                                                                                                                \
  while (0)
  DIGITS (y, 4);
  DIGITS (mo, 2);
  DIGITS (d, 2);
  DIGITS (h, 2);
  DIGITS (mi, 2);
  DIGITS (s, 2);
  if (*p == '+' || *p == '-')
    {
      sign = *p == '+' ? 1 : -1;
      p++;
      DIGITS (oh, 2);
      if (*p == '\'')
        p++;
      DIGITS (om, 2);
    }
done:
#undef DIGITS
  if (y < 1)
    return NULL;
  zone = sign ? g_time_zone_new_offset (sign * (oh * 3600 + om * 60)) : g_time_zone_new_utc ();
  return g_date_time_new (zone, y, CLAMP (mo, 1, 12), CLAMP (d, 1, 31), CLAMP (h, 0, 23), CLAMP (mi, 0, 59),
                          CLAMP (s, 0, 59));
}

static GDateTime *
mupdf_date (gpointer data, gboolean modified)
{
  g_autofree char *text = lookup (ENGINE (data), modified ? FZ_META_INFO_MODIFICATIONDATE
                                                          : FZ_META_INFO_CREATIONDATE);
  GDateTime *date = text ? parse_date (text) : NULL;
  GDateTime *utc = date ? g_date_time_to_utc (date) : NULL;

  g_clear_pointer (&date, g_date_time_unref);
  return utc;
}

/* ---- the cover ---------------------------------------------------------------------------------------------------- */

/* `href` (relative to `base`, the folder of the file it is in) as an archive's entry name */
static char *
resolve (const char *base, const char *href)
{
  g_autofree char *unescaped = g_uri_unescape_string (href, NULL);
  g_autofree char *joined = NULL;
  char **parts;
  GPtrArray *out = g_ptr_array_new ();
  char *result;

  if (!unescaped)
    unescaped = g_strdup (href);
  if (strchr (unescaped, '#'))
    *strchr (unescaped, '#') = 0;
  joined = base && *base && unescaped[0] != '/' ? g_strconcat (base, "/", unescaped, NULL) : g_strdup (unescaped);
  parts = g_strsplit (joined, "/", -1);
  for (char **p = parts; *p; p++)
    if (!**p || g_str_equal (*p, "."))
      continue;
    else if (g_str_equal (*p, ".."))
      {
        if (out->len)
          g_ptr_array_remove_index (out, out->len - 1);
      }
    else
      g_ptr_array_add (out, *p);
  g_ptr_array_add (out, NULL);
  result = g_strjoinv ("/", (char **) out->pdata);
  g_ptr_array_unref (out);
  g_strfreev (parts);
  return result;
}

static fz_xml *
parse_entry (fz_context *ctx, fz_archive *zip, const char *name)
{
  fz_buffer *buffer = NULL;
  fz_xml *xml = NULL;

  fz_var (buffer);
  fz_var (xml);
  fz_try (ctx)
    {
      buffer = fz_try_read_archive_entry (ctx, zip, name);
      if (buffer)
        xml = fz_parse_xml (ctx, buffer, 0);
    }
  fz_always (ctx)
    fz_drop_buffer (ctx, buffer);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      xml = NULL;
    }
  return xml;
}

static GBytes *
read_entry (fz_context *ctx, fz_archive *zip, const char *name)
{
  fz_buffer *buffer = NULL;
  GBytes *bytes = NULL;

  fz_var (buffer);
  fz_var (bytes);
  fz_try (ctx)
    {
      buffer = fz_try_read_archive_entry (ctx, zip, name);
      if (buffer)
        {
          unsigned char *data;
          size_t size = fz_buffer_storage (ctx, buffer, &data);

          bytes = g_bytes_new (data, size);
        }
    }
  fz_always (ctx)
    fz_drop_buffer (ctx, buffer);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      bytes = NULL;
    }
  return bytes;
}

static gboolean
is_image_type (const char *type)
{
  return type && (g_str_equal (type, "image/jpeg") || g_str_equal (type, "image/png") || g_str_equal (type, "image/gif"));
}

/* an EPUB's cover: the picture its package names (EPUB 3's cover-image, EPUB 2's <meta name="cover">), or the one
 * whose name says it is */
static GBytes *
epub_cover (fz_context *ctx, const char *path)
{
  fz_archive *zip = NULL;
  fz_xml *container = NULL, *opf = NULL;
  GBytes *cover = NULL;

  fz_var (zip);
  fz_var (cover);
  fz_try (ctx)
    zip = fz_open_archive (ctx, path);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      return NULL;
    }
  container = parse_entry (ctx, zip, "META-INF/container.xml");
  {
    fz_xml *root = container ? fz_xml_find (container, "container") : NULL;
    fz_xml *files = root ? fz_xml_find_down (root, "rootfiles") : NULL;
    fz_xml *file = files ? fz_xml_find_down (files, "rootfile") : NULL;
    const char *opf_path = file ? fz_xml_att (file, "full-path") : NULL;
    g_autofree char *base = opf_path ? g_path_get_dirname (opf_path) : NULL;
    fz_xml *package, *metadata, *manifest;
    const char *cover_id = NULL, *href = NULL;

    if (base && g_str_equal (base, "."))
      g_clear_pointer (&base, g_free);
    opf = opf_path ? parse_entry (ctx, zip, opf_path) : NULL;
    package = opf ? fz_xml_find (opf, "package") : NULL;
    metadata = package ? fz_xml_find_down (package, "metadata") : NULL;
    manifest = package ? fz_xml_find_down (package, "manifest") : NULL;
    for (fz_xml *m = metadata ? fz_xml_find_down (metadata, "meta") : NULL; m && !cover_id; m = fz_xml_find_next (m, "meta"))
      if (fz_xml_att (m, "name") && g_str_equal (fz_xml_att (m, "name"), "cover"))
        cover_id = fz_xml_att (m, "content");
    for (fz_xml *item = manifest ? fz_xml_find_down (manifest, "item") : NULL; item; item = fz_xml_find_next (item, "item"))
      {
        const char *id = fz_xml_att (item, "id"), *properties = fz_xml_att (item, "properties");
        const char *type = fz_xml_att (item, "media-type");

        if (!is_image_type (type))
          continue;
        if ((properties && strstr (properties, "cover-image")) || (cover_id && id && g_str_equal (id, cover_id)))
          {
            href = fz_xml_att (item, "href");
            break;
          }
        if (!href && id && g_ascii_strncasecmp (id, "cover", 5) == 0)
          href = fz_xml_att (item, "href");
      }
    if (href)
      {
        g_autofree char *name = resolve (base, href);

        cover = read_entry (ctx, zip, name);
      }
  }
  if (opf)
    fz_drop_xml (ctx, opf);
  if (container)
    fz_drop_xml (ctx, container);
  fz_drop_archive (ctx, zip);
  return cover;
}

/* a FictionBook's cover: the coverpage's picture, a <binary> in base64 */
static GBytes *
fb2_cover (Engine *e)
{
  fz_context *ctx = e->ctx;
  fz_xml *root = fb2_parse (e), *info = root ? fb2_title_info (root) : NULL;
  fz_xml *page = info ? fz_xml_find_down (info, "coverpage") : NULL;
  fz_xml *image = page ? fz_xml_find_down (page, "image") : NULL;
  const char *href = NULL;
  GBytes *cover = NULL;

  if (image)
    {
      /* l:href or xlink:href: whatever the prefix */
      for (const char *const *a = (const char *const[]) { "l:href", "xlink:href", "href", NULL }; *a && !href; a++)
        href = fz_xml_att (image, *a);
    }
  if (href && href[0] == '#')
    {
      fz_xml *book = fz_xml_find (root, "FictionBook");

      for (fz_xml *b = book ? fz_xml_find_down (book, "binary") : NULL; b; b = fz_xml_find_next (b, "binary"))
        if (fz_xml_att (b, "id") && g_str_equal (fz_xml_att (b, "id"), href + 1))
          {
            fz_xml *text = fz_xml_down (b);
            const char *base64 = text ? fz_xml_text (text) : NULL;

            if (base64)
              {
                gsize size = 0;
                g_autofree char *copy = g_strdup (base64);
                guchar *data = g_base64_decode_inplace (copy, &size);

                if (size > 0)
                  cover = g_bytes_new (data, size);
              }
            break;
          }
    }
  if (root)
    fz_drop_xml (ctx, root);
  return cover;
}

/* a script written right to left */
static gboolean
is_rtl_script (GUnicodeScript script)
{
  switch (script)
    {
    case G_UNICODE_SCRIPT_HEBREW:
    case G_UNICODE_SCRIPT_ARABIC:
    case G_UNICODE_SCRIPT_SYRIAC:
    case G_UNICODE_SCRIPT_THAANA:
    case G_UNICODE_SCRIPT_NKO:
    case G_UNICODE_SCRIPT_SAMARITAN:
    case G_UNICODE_SCRIPT_MANDAIC:
    case G_UNICODE_SCRIPT_ADLAM:
      return TRUE;
    default:
      return FALSE;
    }
}

#define RTL_PAGES   4            /* a book's first pages read for its direction */
#define RTL_LETTERS 2000         /* or so many letters */

/* read right to left: a PDF that says so (its viewer preferences' Direction, R2L); a book whose first pages' letters
 * are mostly of a script written so (Hebrew, Arabic ...), found once */
static gboolean
mupdf_right_to_left (gpointer data)
{
  Engine *e = ENGINE (data);
  fz_context *ctx = e->ctx;
  int rtl = 0, ltr = 0;

  if (e->direction_found)
    return e->rtl;
  e->direction_found = TRUE;
  if (e->pdf)
    {
      fz_try (ctx)
        {
          pdf_obj *direction = pdf_dict_getp (ctx, pdf_trailer (ctx, e->pdf), "Root/ViewerPreferences/Direction");

          e->rtl = pdf_is_name (ctx, direction) && !strcmp (pdf_to_name (ctx, direction), "R2L");
        }
      fz_catch (ctx)
        fz_ignore_error (ctx);
      return e->rtl;
    }
  if (!e->reflowable)
    return FALSE;
  for (int page = 0; page < MIN (e->n_pages, RTL_PAGES) && rtl + ltr < RTL_LETTERS; page++)
    {
      if (!read_text (e, page))
        continue;
      for (gsize i = 0; i < e->n_chars; i++)
        {
          GUnicodeScript script;

          if (!e->chars[i] || !g_unichar_isalpha (e->chars[i]))
            continue;
          script = g_unichar_get_script (e->chars[i]);
          if (is_rtl_script (script))
            rtl++;
          else if (script != G_UNICODE_SCRIPT_COMMON && script != G_UNICODE_SCRIPT_INHERITED)
            ltr++;
        }
    }
  e->rtl = rtl > ltr;
  return e->rtl;
}

static GBytes *
mupdf_cover (gpointer data, const char *path)
{
  Engine *e = ENGINE (data);

  if (!e->cover_found)
    {
      g_autofree char *format = lookup (e, FZ_META_FORMAT);

      e->cover_found = TRUE;
      if (e->fb2)
        e->cover = fb2_cover (e);
      else if (format && g_str_has_prefix (format, "EPUB") && path)
        e->cover = epub_cover (e->ctx, path);
    }
  return e->cover ? g_bytes_ref (e->cover) : NULL;
}

/* ---- text ---------------------------------------------------------------------------------------------------------- */

static gunichar *
mupdf_page_chars (gpointer data, int page, gsize *length)
{
  Engine *e = ENGINE (data);

  if (!read_text (e, page))
    {
      *length = 0;
      return g_new0 (gunichar, 1);
    }
  *length = e->n_chars;
  return g_memdup2 (e->chars, (e->n_chars + 1) * sizeof (gunichar));
}

static char *
mupdf_page_text (gpointer data, int page)
{
  Engine *e = ENGINE (data);
  GString *text = g_string_new (NULL);

  if (read_text (e, page))
    for (gsize i = 0; i < e->n_chars; i++)
      if (e->chars[i])
        g_string_append_unichar (text, e->chars[i]);
  return g_string_free (text, FALSE);
}

static GArray *
mupdf_text_rects (gpointer data, int page, int start, int length)
{
  Engine *e = ENGINE (data);
  GArray *rects = g_array_new (FALSE, FALSE, sizeof (PdfRect));
  fz_rect box = fz_empty_rect;
  int line = -1;

  if (!read_text (e, page) || start < 0 || length <= 0)
    return rects;
  /* one rectangle a line: the characters' quads on it put together */
  for (gsize i = start; i <= (gsize) start + length && i <= e->n_chars; i++)
    {
      gboolean end = i == (gsize) start + length || i == e->n_chars;

      if (!end && e->lines[i] < 0)
        continue;
      if ((end || e->lines[i] != line) && !fz_is_empty_rect (box))
        {
          PdfRect r = { box.x0 - e->bounds.x0, box.y0 - e->bounds.y0, box.x1 - box.x0, box.y1 - box.y0 };

          if (r.width > 0 && r.height > 0)
            g_array_append_val (rects, r);
          box = fz_empty_rect;
        }
      if (end)
        break;
      line = e->lines[i];
      box = fz_union_rect (box, fz_rect_from_quad (e->quads[i]));
    }
  return rects;
}

/* ---- the outline and links ----------------------------------------------------------------------------------------- */

static void
outline_item_free (gpointer data)
{
  PdfOutlineItem *item = data;

  g_free (item->title);
  g_free (item);
}

/* where a link of the document goes: its page and how far down it (-1: the top) */
static int
resolve_target (Engine *e, const char *uri, fz_location location, double *y)
{
  fz_context *ctx = e->ctx;
  int page = -1;

  *y = -1;
  fz_var (page);
  fz_try (ctx)
    {
      fz_link_dest dest;

      if (uri && *uri && !fz_is_external_link (ctx, uri))
        {
          dest = fz_resolve_link_dest (ctx, e->doc, uri);
          location = dest.loc;
          if (dest.type == FZ_LINK_DEST_XYZ || dest.type == FZ_LINK_DEST_FIT_H || dest.type == FZ_LINK_DEST_FIT_BH
              || dest.type == FZ_LINK_DEST_FIT_R)
            *y = dest.y;
        }
      if (location.chapter >= 0 && location.page >= 0)
        page = fz_page_number_from_location (ctx, e->doc, location);
    }
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      page = -1;
    }
  /* MuPDF's NaN for "the place it is at": the page's top */
  if (!(*y > 0) || *y != *y)
    *y = -1;
  if (page >= e->n_pages)
    page = -1;
  return page;
}

static void
outline_walk (Engine *e, fz_outline *node, int level, GPtrArray *items)
{
  for (; node; node = node->next)
    {
      PdfOutlineItem *item = g_new0 (PdfOutlineItem, 1);
      double y = -1;

      item->level = level;
      item->title = node->title && g_utf8_validate (node->title, -1, NULL) ? g_strstrip (g_strdup (node->title))
                                                                          : g_strdup ("");
      /* a book's places are found again in the layout of the moment: the outline's own are MuPDF's first guess */
      if (e->reflowable && node->uri)
        item->page = resolve_target (e, node->uri, fz_make_location (-1, -1), &y);
      else
        {
          item->page = resolve_target (e, NULL, node->page, &y);
          y = node->y > 0 && node->y == node->y ? node->y : -1;
          if (item->page < 0 && node->uri)
            item->page = resolve_target (e, node->uri, node->page, &y);
        }
      item->y = y;
      g_ptr_array_add (items, item);
      if (level < 32)
        outline_walk (e, node->down, level + 1, items);
    }
}

static GPtrArray *
mupdf_outline (gpointer data)
{
  Engine *e = ENGINE (data);
  GPtrArray *items = g_ptr_array_new_with_free_func (outline_item_free);
  fz_outline *outline = NULL;

  fz_var (outline);
  fz_try (e->ctx)
    {
      outline = fz_load_outline (e->ctx, e->doc);
      outline_walk (e, outline, 0, items);
    }
  fz_always (e->ctx)
    fz_drop_outline (e->ctx, outline);
  fz_catch (e->ctx)
    {
      fz_report_error (e->ctx);
      g_ptr_array_set_size (items, 0);
    }
  return items;
}

/* a web address (or mail, a phone number), not a place in the document; its own function, so that no fz_try runs inside
 * the loop over the links (a longjmp there could clobber the loop's variables) */
static gboolean
is_external (fz_context *ctx, const char *uri)
{
  int external = 0;

  if (!uri)
    return FALSE;
  fz_var (external);
  fz_try (ctx)
    external = fz_is_external_link (ctx, uri);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      external = 0;
    }
  return external != 0;
}

static void
link_free (gpointer data)
{
  PdfLink *link = data;

  g_free (link->uri);
  g_free (link);
}

static GPtrArray *
mupdf_links (gpointer data, int page)
{
  Engine *e = ENGINE (data);
  fz_context *ctx = e->ctx;
  GPtrArray *links = g_ptr_array_new_with_free_func (link_free);
  fz_link *first = NULL;
  fz_page *p = load_page (e, page);

  if (!p)
    return links;
  fz_var (first);
  fz_try (ctx)
    first = fz_load_links (ctx, p);
  fz_catch (ctx)
    {
      fz_report_error (ctx);
      first = NULL;
    }
  for (fz_link *l = first; l; l = l->next)
    {
      PdfLink *link = g_new0 (PdfLink, 1);

      link->x = l->rect.x0 - e->bounds.x0;
      link->y = l->rect.y0 - e->bounds.y0;
      link->width = l->rect.x1 - l->rect.x0;
      link->height = l->rect.y1 - l->rect.y0;
      if (is_external (ctx, l->uri))
        {
          link->page = -1;
          link->uri = g_utf8_make_valid (l->uri, -1);
        }
      else
        link->page = resolve_target (e, l->uri, fz_make_location (-1, -1), &link->dest_y);
      if (link->width <= 0 || link->height <= 0 || (!link->uri && link->page < 0))
        {
          link_free (link);
          continue;
        }
      g_ptr_array_add (links, link);
    }
  fz_drop_link (ctx, first);
  return links;
}

const PdfBackend pdf_mupdf_backend = {
  .pictures = FALSE,
  .free = mupdf_free,
  .n_pages = mupdf_n_pages,
  .page_size = mupdf_page_size,
  .render = mupdf_render,
  .page_label = mupdf_page_label,
  .metadata = mupdf_metadata,
  .date = mupdf_date,
  .page_chars = mupdf_page_chars,
  .page_text = mupdf_page_text,
  .text_rects = mupdf_text_rects,
  .outline = mupdf_outline,
  .links = mupdf_links,
  .reflowable = mupdf_reflowable,
  .layout = mupdf_layout,
  .chapters = mupdf_chapters,
  .cover = mupdf_cover,
  .right_to_left = mupdf_right_to_left,
};
