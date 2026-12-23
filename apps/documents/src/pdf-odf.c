/* pdf-odf: see pdf-odf.h */
#include "pdf-odf.h"

#include <archive.h>
#include <archive_entry.h>
#include <gio/gio.h>
#include <math.h>
#include <string.h>

#define CELLS_MAX      256       /* a row's cells at most: a sheet's columns beyond are left out */
#define ROWS_MAX       20000     /* a table's rows at most */
#define EMPTY_ROWS_MAX 20        /* empty rows kept between two with something in them */
#define DEPTH_MAX      400       /* elements inside each other at most */
#define TEXT_WIDTH     481.9     /* a page's text, when no page layout says: A4 less 2 cm each side, in points */

/* ---- styles ------------------------------------------------------------------------------------------------------ */

typedef struct {
  char *name, *parent, *list_style, *align, *language;
  int bold, italic, underline, strike, position, break_before, break_after, rtl, hidden;   /* -1: not said */
  double size_pt, size_percent;                                                           /* 0: not said */
  double margin_left, indent;                                                             /* NAN: not said */
} Style;

#define STYLE_UNSET { .bold = -1, .italic = -1, .underline = -1, .strike = -1, .position = -1, .break_before = -1, \
                      .break_after = -1, .rtl = -1, .hidden = -1, .margin_left = NAN, .indent = NAN }

/* a style as an element of the page has it: its CSS and what else it says */
typedef struct {
  char *css;
  const char *language;
  gboolean rtl, hidden, title, break_before;
} Look;

/* a page break: MuPDF 1.28 keeps a block's page-break-after, not its page-break-before (nor its pagebreak element's),
 * so an empty block that ends a page goes before what starts one */
#define PAGE_BREAK "<div style=\"page-break-after:always\"></div>"

static void
style_free (gpointer data)
{
  Style *s = data;

  g_free (s->name);
  g_free (s->parent);
  g_free (s->list_style);
  g_free (s->align);
  g_free (s->language);
  g_free (s);
}

static void
look_free (gpointer data)
{
  Look *l = data;

  g_free (l->css);
  g_free (l);
}

/* ---- the converter's state ---------------------------------------------------------------------------------------- */

typedef enum {
  E_NONE,
  E_PARAGRAPH,                   /* text:p, text:h */
  E_TABLE,
  E_ROW,
  E_CELL,
  E_LIST,
  E_NOTE,
  E_NOTE_BODY,
  E_FRAME,
  E_IMAGE,
  E_BINARY,
} Kind;

typedef struct {
  Kind kind;
  char *close;                   /* what ends it on the page */
  GString *out;                  /* where the page went on before it, when it changed that */
  int para_depth;                /* and how deep in paragraphs it was */
  /* a frame's: the one around it */
  double width;
  gboolean title, image_done;
  char *href;                    /* an image's */
  int note;                      /* a note's number */
} Frame;

typedef struct {
  GString *html, *row, *cell;
  char *name;
  int rows_repeat, cells_repeat, cells, empty_cells, empty_rows, rows;
  gsize mark;                    /* o->content when the cell began */
  gboolean row_used;
} Table;

typedef struct {
  GHashTable *styles;            /* "family:name" -> Style */
  GHashTable *defaults;          /* family -> Style */
  GHashTable *numbered;          /* a list style's name -> its numbered levels (bit n: level n) */
  GHashTable *looks;             /* "span|family:name" -> Look */
  GHashTable *files;             /* name -> GBytes */
  GString *body, *notes, *out;
  GArray *frames;                /* Frame, one for each element of the body open now */
  GPtrArray *tables;             /* Table, each open now */
  GPtrArray *lists;              /* the list style of each list open now (not owned) */
  int depth, skip_depth, para_depth, notes_n, pending_mark, slides, pictures;
  gboolean in_body, spreadsheet, presentation;
  gsize content;                 /* letters and pictures on the page so far */
  double default_size, text_width;
  gboolean text_width_known;
  Style *style;                  /* the style being read */
  char *list_style;              /* the list style being read */
  GString *meta;                 /* the metadata field being read */
  int meta_field;
  char *title, *creator, *initial_creator, *language;
  GString *binary;               /* an image's office:binary-data, base64 */
} Odf;

static const char *
attr (const char **names, const char **values, const char *name)
{
  for (int i = 0; names[i]; i++)
    if (strcmp (names[i], name) == 0)
      return values[i];
  return NULL;
}

static int
attr_int (const char **names, const char **values, const char *name, int fallback, int max)
{
  const char *v = attr (names, values, name);
  gint64 n = v ? g_ascii_strtoll (v, NULL, 10) : fallback;

  return (int) CLAMP (n, 1, max);
}

/* a length in points: pt, cm, mm, in, pc, px; NAN for none or another kind */
static double
length_pt (const char *v)
{
  char *end = NULL;
  double x;

  if (!v)
    return NAN;
  x = g_ascii_strtod (v, &end);
  if (end == v)
    return NAN;
  if (g_str_has_prefix (end, "pt"))
    return x;
  if (g_str_has_prefix (end, "cm"))
    return x * 72 / 2.54;
  if (g_str_has_prefix (end, "mm"))
    return x * 72 / 25.4;
  if (g_str_has_prefix (end, "in"))
    return x * 72;
  if (g_str_has_prefix (end, "pc"))
    return x * 12;
  if (g_str_has_prefix (end, "px"))
    return x * 0.75;
  return NAN;
}

static void
escape (GString *out, const char *text, gssize length)
{
  const char *end = length < 0 ? text + strlen (text) : text + length;

  for (const char *p = text; p < end; p++)
    switch (*p)
      {
      case '&':
        g_string_append (out, "&amp;");
        break;
      case '<':
        g_string_append (out, "&lt;");
        break;
      case '>':
        g_string_append (out, "&gt;");
        break;
      case '"':
        g_string_append (out, "&quot;");
        break;
      default:
        g_string_append_c (out, *p);
      }
}

/* "uk-UA", "uk": "uk"; none for "zxx" (no language) and "none" */
static char *
primary_language (const char *language)
{
  gsize n = language ? strcspn (language, "-_") : 0;

  if (n < 2 || n > 3 || g_str_has_prefix (language, "zxx") || g_str_has_prefix (language, "none"))
    return NULL;
  return g_ascii_strdown (language, n);
}

/* ---- reading the styles -------------------------------------------------------------------------------------------- */

static void
read_properties (Odf *o, const char *element, const char **names, const char **values)
{
  Style *s = o->style;
  const char *v;

  if (strcmp (element, "style:text-properties") == 0)
    {
      if ((v = attr (names, values, "fo:font-weight")))
        s->bold = strcmp (v, "bold") == 0 || g_ascii_strtoll (v, NULL, 10) >= 600;
      if ((v = attr (names, values, "fo:font-style")))
        s->italic = strcmp (v, "italic") == 0 || strcmp (v, "oblique") == 0;
      if ((v = attr (names, values, "style:text-underline-style")))
        s->underline = strcmp (v, "none") != 0;
      if ((v = attr (names, values, "style:text-line-through-style")))
        s->strike = strcmp (v, "none") != 0;
      if ((v = attr (names, values, "style:text-position")))
        s->position = g_str_has_prefix (v, "super") ? 1 : g_str_has_prefix (v, "sub") ? 2
                      : g_ascii_strtod (v, NULL) > 0 ? 1 : g_ascii_strtod (v, NULL) < 0 ? 2 : 0;
      if ((v = attr (names, values, "fo:font-size")))
        {
          if (strchr (v, '%'))
            s->size_percent = g_ascii_strtod (v, NULL);
          else if (!isnan (length_pt (v)))
            s->size_pt = length_pt (v);
        }
      if ((v = attr (names, values, "text:display")))
        s->hidden = strcmp (v, "none") == 0;
      if ((v = attr (names, values, "fo:language")))
        {
          const char *country = attr (names, values, "fo:country");

          g_free (s->language);
          s->language = country && strcmp (country, "none") != 0 ? g_strdup_printf ("%s-%s", v, country)
                                                                  : g_strdup (v);
        }
    }
  else if (strcmp (element, "style:paragraph-properties") == 0)
    {
      if ((v = attr (names, values, "fo:text-align")))
        {
          g_free (s->align);
          s->align = g_strdup (v);
        }
      if ((v = attr (names, values, "fo:margin-left")))
        s->margin_left = length_pt (v);
      if ((v = attr (names, values, "fo:text-indent")))
        s->indent = length_pt (v);
      if ((v = attr (names, values, "fo:break-before")))
        s->break_before = strcmp (v, "page") == 0;
      if ((v = attr (names, values, "fo:break-after")))
        s->break_after = strcmp (v, "page") == 0;
      if ((v = attr (names, values, "style:writing-mode")))
        s->rtl = g_str_has_prefix (v, "rl");
    }
}

static void
read_style (Odf *o, const char *element, const char **names, const char **values)
{
  if (strcmp (element, "style:style") == 0 || strcmp (element, "style:default-style") == 0)
    {
      const char *family = attr (names, values, "style:family"), *name = attr (names, values, "style:name");
      Style *s;

      if (!family)
        return;
      s = g_new0 (Style, 1);
      *s = (Style) STYLE_UNSET;
      s->name = g_strdup (name);
      s->parent = g_strdup (attr (names, values, "style:parent-style-name"));
      s->list_style = g_strdup (attr (names, values, "style:list-style-name"));
      if (element[6] == 'd')
        g_hash_table_replace (o->defaults, g_strdup (family), s);
      else if (name)
        g_hash_table_replace (o->styles, g_strconcat (family, ":", name, NULL), s);
      else
        {
          style_free (s);
          return;
        }
      o->style = s;
    }
  else if (o->style)
    read_properties (o, element, names, values);
  else if (strcmp (element, "text:list-style") == 0)
    {
      g_free (o->list_style);
      o->list_style = g_strdup (attr (names, values, "style:name"));
      if (o->list_style)
        g_hash_table_replace (o->numbered, g_strdup (o->list_style), GUINT_TO_POINTER (0));
    }
  else if (o->list_style && strcmp (element, "text:list-level-style-number") == 0)
    {
      guint levels = GPOINTER_TO_UINT (g_hash_table_lookup (o->numbered, o->list_style));
      int level = attr_int (names, values, "text:level", 1, 30);

      g_hash_table_replace (o->numbered, g_strdup (o->list_style), GUINT_TO_POINTER (levels | (1u << level)));
    }
  else if (strcmp (element, "style:page-layout-properties") == 0 && !o->text_width_known)
    {
      double width = length_pt (attr (names, values, "fo:page-width"));
      double left = length_pt (attr (names, values, "fo:margin-left"));
      double right = length_pt (attr (names, values, "fo:margin-right"));

      if (!isnan (width) && width > 72)
        {
          o->text_width = width - (isnan (left) ? 0 : left) - (isnan (right) ? 0 : right);
          o->text_width = MAX (o->text_width, 72);
          o->text_width_known = TRUE;
        }
    }
}

static void
merge (Style *into, const Style *from)
{
#define TAKE(f) if (into->f < 0) into->f = from->f
  TAKE (bold);
  TAKE (italic);
  TAKE (underline);
  TAKE (strike);
  TAKE (position);
  TAKE (break_before);
  TAKE (break_after);
  TAKE (rtl);
  TAKE (hidden);
#undef TAKE
  if (into->size_pt == 0)
    {
      if (from->size_pt > 0)
        {
          into->size_pt = from->size_pt * (into->size_percent > 0 ? into->size_percent / 100 : 1);
          into->size_percent = 0;
        }
      else if (from->size_percent > 0)
        into->size_percent = (into->size_percent > 0 ? into->size_percent : 100) * from->size_percent / 100;
    }
  if (!into->align && from->align)
    into->align = from->align;
  if (!into->language && from->language)
    into->language = from->language;
  if (isnan (into->margin_left))
    into->margin_left = from->margin_left;
  if (isnan (into->indent))
    into->indent = from->indent;
}

/* `name` of `family` with its parents' (and, but for a span's, the family's defaults): what the page shows of it */
static const Look *
look_of (Odf *o, const char *family, const char *name, gboolean span)
{
  g_autofree char *key = g_strdup_printf ("%d|%s:%s", span, family, name ? name : "");
  Look *look = g_hash_table_lookup (o->looks, key);
  Style r = STYLE_UNSET;
  const char *at = name;
  /* a spreadsheet's cells and a presentation's text: the reader's size (a slide's 32 points are no size for a phone) */
  gboolean sizes = !o->presentation && strcmp (family, "table-cell") != 0;
  GString *css;

  if (look)
    return look;
  /* the paragraphs' size, from the defaults (read by now: they come before the body, in a flat file too) */
  if (o->default_size == 0)
    {
      const Style *d = g_hash_table_lookup (o->defaults, "paragraph");

      o->default_size = d && d->size_pt > 0 ? d->size_pt : 12;
      /* and the page's language, when meta.xml says none: a paragraph in it needs no lang of its own */
      if (!o->language && d && d->language)
        o->language = g_strdup (d->language);
    }
  look = g_new0 (Look, 1);
  /* r's strings are the styles' own, not copies */
  for (int i = 0; at && i < 20; i++)
    {
      g_autofree char *k = g_strconcat (family, ":", at, NULL);
      Style *s = g_hash_table_lookup (o->styles, k);

      if (!s)
        break;
      if (s->name && (strcmp (s->name, "Title") == 0))
        look->title = TRUE;
      merge (&r, s);
      at = s->parent;
    }
  if (!span && g_hash_table_lookup (o->defaults, family))
    merge (&r, g_hash_table_lookup (o->defaults, family));
  css = g_string_new (NULL);
  if (r.bold >= 0 && (span || r.bold))
    g_string_append (css, r.bold ? "font-weight:bold;" : "font-weight:normal;");
  if (r.italic >= 0 && (span || r.italic))
    g_string_append (css, r.italic ? "font-style:italic;" : "font-style:normal;");
  if (r.underline > 0 || r.strike > 0)
    g_string_append_printf (css, "text-decoration:%s%s;", r.underline > 0 ? "underline " : "",
                            r.strike > 0 ? "line-through" : "");
  if (r.position > 0)
    g_string_append (css, r.position == 1 ? "vertical-align:super;font-size:0.7em;"
                                          : "vertical-align:sub;font-size:0.7em;");
  else if (!sizes)
    ;
  else if (r.size_pt > 0)
    {
      double em = r.size_pt / o->default_size;

      if (fabs (em - 1) > (span ? 0.15 : 0.05))
        g_string_append_printf (css, "font-size:%.2fem;", CLAMP (em, 0.5, 4));
    }
  else if (r.size_percent > 0 && fabs (r.size_percent - 100) > 5)
    g_string_append_printf (css, "font-size:%.0f%%;", CLAMP (r.size_percent, 50, 400));
  if (!span && r.align)
    {
      /* centred and to the end: the document's, over the reader's justified or ragged (its sheet's !important) */
      if (strcmp (r.align, "center") == 0)
        g_string_append (css, "text-align:center !important;");
      else if (strcmp (r.align, "end") == 0 || strcmp (r.align, "right") == 0)
        /* MuPDF swaps left and right in a right-to-left paragraph: "right" is its end, as "end" is */
        g_string_append (css, "text-align:right !important;");
    }
  if (!span)
    {
      if (!isnan (r.margin_left) && r.margin_left / o->default_size > 0.2)
        g_string_append_printf (css, "margin-left:%.1fem;", MIN (r.margin_left / o->default_size, 12));
      if (!isnan (r.indent) && fabs (r.indent / o->default_size) > 0.2)
        g_string_append_printf (css, "text-indent:%.1fem;", CLAMP (r.indent / o->default_size, -6, 6));
    }
  if (!span && r.break_after > 0)
    g_string_append (css, "page-break-after:always;");
  look->css = g_string_free (css, FALSE);
  look->language = r.language;
  look->rtl = r.rtl > 0;
  look->hidden = r.hidden > 0;
  look->break_before = !span && r.break_before > 0;
  g_hash_table_insert (o->looks, g_steal_pointer (&key), look);
  return look;
}

/* ` style="…" lang="…" dir="rtl"`, as the look says */
static void
append_look (Odf *o, GString *out, const Look *look)
{
  g_autofree char *language = primary_language (look->language), *page = primary_language (o->language);

  if (*look->css)
    {
      g_string_append (out, " style=\"");
      escape (out, look->css, -1);
      g_string_append_c (out, '"');
    }
  if (language && g_strcmp0 (language, page) != 0)
    g_string_append_printf (out, " lang=\"%s\"", language);
  if (look->rtl)
    g_string_append (out, " dir=\"rtl\"");
}

/* ---- the body ------------------------------------------------------------------------------------------------------ */

static gboolean
skipped (const char *element)
{
  static const char *const names[] = {
    "office:annotation", "office:annotation-end", "office:forms", "office:scripts", "office:event-listeners",
    "text:tracked-changes", "text:hidden-text", "text:hidden-paragraph", "text:number", "text:sequence-decls",
    "text:variable-decls", "text:user-field-decls", "text:dde-connection-decls", "text:index-title-template",
    "draw:object", "draw:object-ole", "draw:applet", "draw:plugin", "draw:floating-frame", "svg:title", "svg:desc",
    "presentation:notes", "table:table-column", "table:table-columns", "table:table-column-group",
    "table:covered-table-cell", "table:named-expressions", "table:database-ranges", "table:calculation-settings",
    "table:content-validations", "table:label-ranges", "table:dde-links", "table:table-source", "table:scenario",
    "table:shapes", "table:tracked-changes", NULL
  };

  for (const char *const *n = names; *n; n++)
    if (strcmp (element, *n) == 0)
      return TRUE;
  /* a table of contents' or an index's template (their body is text:index-body) */
  return g_str_has_prefix (element, "text:") && g_str_has_suffix (element, "-source");
}

static Frame *
top (Odf *o)
{
  return &g_array_index (o->frames, Frame, o->frames->len - 1);
}

/* the page goes on in `out` until the element ends */
static void
divert (Odf *o, Frame *f, GString *out)
{
  f->out = o->out;
  f->para_depth = o->para_depth;
  o->out = out;
  o->para_depth = 0;
}

static gboolean
displayable (GBytes *bytes)
{
  gsize n;
  const guint8 *d = bytes ? g_bytes_get_data (bytes, &n) : NULL;

  if (!d || n < 8)
    return FALSE;
  return memcmp (d, "\x89PNG", 4) == 0 || memcmp (d, "\xff\xd8\xff", 3) == 0 || memcmp (d, "GIF8", 4) == 0
         || memcmp (d, "BM", 2) == 0 || memcmp (d, "II*\0", 4) == 0 || memcmp (d, "MM\0*", 4) == 0;
}

static void
picture (Odf *o, Frame *f)
{
  Frame *frame = NULL;
  g_autofree char *name = NULL;
  GBytes *bytes = NULL;

  for (guint i = o->frames->len - 1; i > 0 && !frame; i--)
    if (g_array_index (o->frames, Frame, i - 1).kind == E_FRAME)
      frame = &g_array_index (o->frames, Frame, i - 1);
  if (frame && frame->image_done)
    return;
  if (o->binary && o->binary->len > 0)
    {
      gsize n = 0;
      guchar *data = g_base64_decode (o->binary->str, &n);

      bytes = g_bytes_new_take (data, n);
      name = g_strdup_printf ("odf-picture-%d", ++o->pictures);
      if (displayable (bytes))
        g_hash_table_replace (o->files, g_strdup (name), g_bytes_ref (bytes));
      g_bytes_unref (bytes);
      bytes = g_hash_table_lookup (o->files, name);
    }
  else if (f->href)
    {
      const char *href = g_str_has_prefix (f->href, "./") ? f->href + 2 : f->href;

      name = g_strdup (href);
      bytes = g_hash_table_lookup (o->files, name);
    }
  if (o->binary)
    g_string_free (g_steal_pointer (&o->binary), TRUE);
  if (!displayable (bytes))
    return;
  g_string_append (o->out, "<img src=\"");
  escape (o->out, name, -1);
  g_string_append_c (o->out, '"');
  if (frame && frame->width > 0)
    g_string_append_printf (o->out, " style=\"width:%.0f%%\"", CLAMP (frame->width / o->text_width * 100, 5, 100));
  g_string_append (o->out, "/>");
  o->content++;
  if (frame)
    frame->image_done = TRUE;
}

static void
cell_end (Odf *o, Table *t)
{
  g_string_append (t->cell, "</td>");
  if (o->content == t->mark)
    t->empty_cells = MIN (t->empty_cells + t->cells_repeat, CELLS_MAX);
  else
    {
      for (; t->empty_cells > 0 && t->cells < CELLS_MAX; t->empty_cells--, t->cells++)
        g_string_append (t->row, "<td></td>");
      t->empty_cells = 0;
      for (int i = 0; i < t->cells_repeat && t->cells < CELLS_MAX; i++, t->cells++)
        g_string_append_len (t->row, t->cell->str, t->cell->len);
      t->row_used = TRUE;
    }
}

static void
row_end (Odf *o, Table *t)
{
  if (!t->row_used)
    {
      t->empty_rows = MIN (t->empty_rows + t->rows_repeat, ROWS_MAX);
      return;
    }
  for (int i = 0; i < MIN (t->empty_rows, EMPTY_ROWS_MAX) && t->rows < ROWS_MAX; i++, t->rows++)
    g_string_append (t->html, "<tr><td></td></tr>");
  t->empty_rows = 0;
  for (int i = 0; i < t->rows_repeat && t->rows < ROWS_MAX; i++, t->rows++)
    {
      g_string_append (t->html, "<tr>");
      g_string_append_len (t->html, t->row->str, t->row->len);
      g_string_append (t->html, "</tr>");
    }
}

static void
table_free (gpointer data)
{
  Table *t = data;

  g_string_free (t->html, TRUE);
  g_string_free (t->row, TRUE);
  g_string_free (t->cell, TRUE);
  g_free (t->name);
  g_free (t);
}

static void
body_start (Odf *o, const char *e, const char **names, const char **values, Frame *f)
{
  GString *out = o->out;

  if (strcmp (e, "office:spreadsheet") == 0)
    o->spreadsheet = TRUE;
  else if (strcmp (e, "office:presentation") == 0 || strcmp (e, "office:drawing") == 0)
    o->presentation = TRUE;
  else if (strcmp (e, "text:p") == 0 || strcmp (e, "text:h") == 0)
    {
      gboolean heading = e[5] == 'h';
      const Look *look = look_of (o, "paragraph", attr (names, values, "text:style-name"), FALSE);
      Frame *frame = NULL;
      int level;

      for (guint i = o->frames->len - 1; i > 0 && !frame; i--)
        if (g_array_index (o->frames, Frame, i - 1).kind == E_FRAME)
          frame = &g_array_index (o->frames, Frame, i - 1);
      if (look->hidden)
        {
          o->skip_depth = o->depth;
          return;
        }
      f->kind = E_PARAGRAPH;
      o->para_depth++;
      /* a paragraph in one (a text box's in a paragraph): a line of it */
      if (o->para_depth > 1)
        {
          g_string_append (out, "<br/>");
          return;
        }
      /* a page break before it, in the text itself (not in a table, a list, a note) and not before the first page */
      if (look->break_before && o->out == o->body && o->lists->len == 0 && o->content > 0)
        g_string_append (out, PAGE_BREAK);
      level = heading ? attr_int (names, values, "text:outline-level", 1, 6)
              : look->title ? 1 : frame && frame->title ? 2 : 0;
      if (level)
        {
          g_string_append_printf (out, "<h%d", level);
          f->close = g_strdup_printf ("</h%d>\n", level);
        }
      /* a cell's paragraphs: divs, so that the cell's alignment holds (the reader's sheet aligns every p) */
      else if (o->tables->len && out == ((Table *) o->tables->pdata[o->tables->len - 1])->cell)
        {
          g_string_append (out, "<div");
          f->close = g_strdup ("</div>\n");
        }
      else
        {
          g_string_append (out, "<p");
          f->close = g_strdup ("</p>\n");
        }
      append_look (o, out, look);
      g_string_append_c (out, '>');
      if (o->pending_mark && o->out == o->notes)
        {
          g_string_append_printf (out, "<sup>%d</sup>&#160;", o->pending_mark);
          o->pending_mark = 0;
        }
    }
  else if (strcmp (e, "text:span") == 0)
    {
      const Look *look = look_of (o, "text", attr (names, values, "text:style-name"), TRUE);

      if (look->hidden)
        {
          o->skip_depth = o->depth;
          return;
        }
      if (*look->css || look->language || look->rtl)
        {
          g_string_append (out, "<span");
          append_look (o, out, look);
          g_string_append_c (out, '>');
          f->close = g_strdup ("</span>");
        }
    }
  else if (strcmp (e, "text:a") == 0)
    {
      const char *href = attr (names, values, "xlink:href");

      if (href)
        {
          g_string_append (out, "<a href=\"");
          escape (out, href, -1);
          g_string_append (out, "\">");
          f->close = g_strdup ("</a>");
        }
    }
  else if (strcmp (e, "text:bookmark") == 0 || strcmp (e, "text:bookmark-start") == 0)
    {
      const char *name = attr (names, values, "text:name");

      if (name)
        {
          g_string_append (out, "<a id=\"");
          escape (out, name, -1);
          g_string_append (out, "\"></a>");
        }
    }
  else if (strcmp (e, "text:s") == 0)
    {
      int n = attr_int (names, values, "text:c", 1, 200);

      for (int i = 0; i < n; i++)
        g_string_append (out, "&#160;");
    }
  else if (strcmp (e, "text:tab") == 0)
    g_string_append (out, "&#8195;");
  else if (strcmp (e, "text:line-break") == 0)
    g_string_append (out, "<br/>");
  else if (strcmp (e, "text:list") == 0)
    {
      const char *style = attr (names, values, "text:style-name");
      guint levels;

      if (!style && o->lists->len)
        style = o->lists->pdata[o->lists->len - 1];
      g_ptr_array_add (o->lists, (gpointer) g_intern_string (style ? style : ""));
      levels = style ? GPOINTER_TO_UINT (g_hash_table_lookup (o->numbered, style)) : 0;
      f->kind = E_LIST;
      if (levels & (1u << MIN (o->lists->len, 30)))
        {
          g_string_append (out, "<ol>");
          f->close = g_strdup ("</ol>\n");
        }
      else
        {
          g_string_append (out, "<ul>");
          f->close = g_strdup ("</ul>\n");
        }
    }
  else if (strcmp (e, "text:list-item") == 0)
    {
      g_string_append (out, "<li>");
      f->close = g_strdup ("</li>\n");
    }
  else if (strcmp (e, "text:list-header") == 0)
    {
      g_string_append (out, "<li style=\"list-style-type:none\">");
      f->close = g_strdup ("</li>\n");
    }
  else if (strcmp (e, "text:section") == 0)
    {
      const char *display = attr (names, values, "text:display");

      if (display && strcmp (display, "none") == 0)
        {
          o->skip_depth = o->depth;
          return;
        }
      g_string_append (out, "<div>");
      f->close = g_strdup ("</div>\n");
    }
  else if (strcmp (e, "text:note") == 0)
    {
      f->kind = E_NOTE;
      f->note = ++o->notes_n;
    }
  else if (strcmp (e, "text:note-citation") == 0)
    {
      int n = o->frames->len >= 2 ? g_array_index (o->frames, Frame, o->frames->len - 2).note : 0;

      g_string_append_printf (out, "<sup><a href=\"#odf-note-%d\">", n);
      f->close = g_strdup ("</a></sup>");
    }
  else if (strcmp (e, "text:note-body") == 0)
    {
      int n = o->frames->len >= 2 ? g_array_index (o->frames, Frame, o->frames->len - 2).note : 0;

      f->kind = E_NOTE_BODY;
      divert (o, f, o->notes);
      g_string_append_printf (o->out, "<div class=\"note\" id=\"odf-note-%d\">", n);
      f->close = g_strdup ("</div>\n");
      o->pending_mark = n;
    }
  else if (strcmp (e, "table:table") == 0)
    {
      Table *t = g_new0 (Table, 1);

      t->html = g_string_new ("<table>");
      t->row = g_string_new (NULL);
      t->cell = g_string_new (NULL);
      t->name = g_strdup (attr (names, values, "table:name"));
      g_ptr_array_add (o->tables, t);
      f->kind = E_TABLE;
      divert (o, f, t->html);
    }
  else if (strcmp (e, "table:table-row") == 0 && o->tables->len)
    {
      Table *t = o->tables->pdata[o->tables->len - 1];

      t->rows_repeat = attr_int (names, values, "table:number-rows-repeated", 1, ROWS_MAX);
      g_string_truncate (t->row, 0);
      t->cells = t->empty_cells = 0;
      t->row_used = FALSE;
      f->kind = E_ROW;
      divert (o, f, t->row);
    }
  else if (strcmp (e, "table:table-cell") == 0 && o->tables->len)
    {
      Table *t = o->tables->pdata[o->tables->len - 1];
      const char *type = attr (names, values, "office:value-type");
      const char *style = attr (names, values, "table:style-name");
      int columns = attr_int (names, values, "table:number-columns-spanned", 1, CELLS_MAX);
      int rows = attr_int (names, values, "table:number-rows-spanned", 1, ROWS_MAX);
      const Look *look = style ? look_of (o, "table-cell", style, FALSE) : NULL;

      t->cells_repeat = attr_int (names, values, "table:number-columns-repeated", 1, CELLS_MAX);
      g_string_assign (t->cell, "<td");
      if (columns > 1)
        g_string_append_printf (t->cell, " colspan=\"%d\"", columns);
      if (rows > 1)
        g_string_append_printf (t->cell, " rowspan=\"%d\"", rows);
      /* a number, a date, a sum of money: to the right, as a spreadsheet shows them */
      if ((look && *look->css) || (type && strcmp (type, "string") != 0 && strcmp (type, "boolean") != 0))
        {
          g_string_append (t->cell, " style=\"");
          if (look)
            escape (t->cell, look->css, -1);
          if (type && strcmp (type, "string") != 0 && strcmp (type, "boolean") != 0
              && !(look && strstr (look->css, "text-align")))
            g_string_append (t->cell, "text-align:right;");
          g_string_append_c (t->cell, '"');
        }
      g_string_append_c (t->cell, '>');
      t->mark = o->content;
      f->kind = E_CELL;
      divert (o, f, t->cell);
    }
  else if (strcmp (e, "draw:page") == 0)
    {
      /* a page each slide */
      if (++o->slides > 1)
        g_string_append (out, PAGE_BREAK);
      g_string_append (out, "<div class=\"slide\">");
      f->close = g_strdup ("</div>\n");
    }
  else if (strcmp (e, "draw:frame") == 0)
    {
      const char *class = attr (names, values, "presentation:class");

      f->kind = E_FRAME;
      f->width = length_pt (attr (names, values, "svg:width"));
      f->title = class && strcmp (class, "title") == 0;
    }
  else if (strcmp (e, "draw:image") == 0)
    {
      f->kind = E_IMAGE;
      f->href = g_strdup (attr (names, values, "xlink:href"));
    }
  else if (strcmp (e, "office:binary-data") == 0)
    {
      f->kind = E_BINARY;
      if (!o->binary)
        o->binary = g_string_new (NULL);
    }
}

static void
body_end (Odf *o, Frame *f)
{
  if (f->kind == E_IMAGE)
    picture (o, f);
  if (f->close)
    g_string_append (o->out, f->close);
  switch (f->kind)
    {
    case E_PARAGRAPH:
      o->para_depth--;
      break;
    case E_LIST:
      g_ptr_array_set_size (o->lists, o->lists->len - 1);
      break;
    case E_CELL:
      o->out = f->out;
      o->para_depth = f->para_depth;
      cell_end (o, o->tables->pdata[o->tables->len - 1]);
      return;
    case E_ROW:
      o->out = f->out;
      o->para_depth = f->para_depth;
      row_end (o, o->tables->pdata[o->tables->len - 1]);
      return;
    case E_TABLE:
      {
        Table *t = o->tables->pdata[o->tables->len - 1];

        o->out = f->out;
        o->para_depth = f->para_depth;
        /* a sheet, a table with nothing in it: left out */
        if (t->rows > 0)
          {
            if (o->spreadsheet && t->name && o->tables->len == 1)
              {
                g_string_append (o->out, "<h2>");
                escape (o->out, t->name, -1);
                g_string_append (o->out, "</h2>\n");
              }
            g_string_append_len (o->out, t->html->str, t->html->len);
            g_string_append (o->out, "</table>\n");
          }
        g_ptr_array_set_size (o->tables, o->tables->len - 1);
        return;
      }
    case E_NOTE_BODY:
      o->out = f->out;
      o->para_depth = f->para_depth;
      o->pending_mark = 0;
      break;
    default:
      break;
    }
}

/* ---- GMarkup's calls ---------------------------------------------------------------------------------------------- */

static void
on_start (GMarkupParseContext *context, const char *element, const char **names, const char **values, gpointer data,
          GError **error)
{
  Odf *o = data;
  Frame f = { 0 };

  o->depth++;
  if (o->skip_depth)
    return;
  if (o->depth > DEPTH_MAX)
    {
      g_set_error (error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT, "elements too deep");
      return;
    }
  if (!o->in_body)
    {
      if (strcmp (element, "office:body") == 0)
        o->in_body = TRUE;
      else if (strcmp (element, "dc:title") == 0)
        o->meta_field = 1;
      else if (strcmp (element, "dc:creator") == 0)
        o->meta_field = 2;
      else if (strcmp (element, "meta:initial-creator") == 0)
        o->meta_field = 3;
      else if (strcmp (element, "dc:language") == 0)
        o->meta_field = 4;
      else
        read_style (o, element, names, values);
      if (o->meta_field)
        g_string_truncate (o->meta, 0);
      return;
    }
  if (skipped (element))
    {
      o->skip_depth = o->depth;
      return;
    }
  g_array_append_val (o->frames, f);
  body_start (o, element, names, values, top (o));
  /* skipped after all (hidden): no frame */
  if (o->skip_depth == o->depth)
    {
      g_free (top (o)->close);
      g_free (top (o)->href);
      g_array_set_size (o->frames, o->frames->len - 1);
    }
}

static void
on_end (GMarkupParseContext *context, const char *element, gpointer data, GError **error)
{
  Odf *o = data;

  if (o->skip_depth)
    {
      if (o->depth == o->skip_depth)
        o->skip_depth = 0;
      o->depth--;
      return;
    }
  o->depth--;
  if (!o->in_body)
    {
      char **field[] = { NULL, &o->title, &o->creator, &o->initial_creator, &o->language };

      if (o->meta_field)
        {
          g_autofree char *text = g_strstrip (g_strdup (o->meta->str));

          if (*text && !*field[o->meta_field])
            *field[o->meta_field] = g_steal_pointer (&text);
          o->meta_field = 0;
        }
      if (strcmp (element, "style:style") == 0 || strcmp (element, "style:default-style") == 0)
        o->style = NULL;
      else if (strcmp (element, "text:list-style") == 0)
        g_clear_pointer (&o->list_style, g_free);
      return;
    }
  if (o->frames->len == 0)
    {
      if (strcmp (element, "office:body") == 0)
        o->in_body = FALSE;
      return;
    }
  /* still on the stack: picture() looks for the frame around it */
  body_end (o, top (o));
  g_free (top (o)->close);
  g_free (top (o)->href);
  g_array_set_size (o->frames, o->frames->len - 1);
}

static void
on_text (GMarkupParseContext *context, const char *text, gsize length, gpointer data, GError **error)
{
  Odf *o = data;

  if (o->skip_depth)
    return;
  if (!o->in_body)
    {
      if (o->meta_field)
        g_string_append_len (o->meta, text, length);
      return;
    }
  if (o->frames->len && top (o)->kind == E_BINARY && o->binary)
    {
      g_string_append_len (o->binary, text, length);
      return;
    }
  if (o->para_depth == 0)
    return;
  escape (o->out, text, length);
  for (gsize i = 0; i < length; i++)
    if (!g_ascii_isspace (text[i]))
      o->content++;
}

static const GMarkupParser parser = { on_start, on_end, on_text, NULL, NULL };

static gboolean
parse (Odf *o, GBytes *part, GError **error)
{
  GMarkupParseContext *context;
  gsize length;
  const char *text = part ? g_bytes_get_data (part, &length) : NULL;
  gboolean ok;

  if (!text)
    return TRUE;
  o->depth = o->skip_depth = 0;
  o->in_body = FALSE;
  context = g_markup_parse_context_new (&parser, G_MARKUP_TREAT_CDATA_AS_TEXT, o, NULL);
  ok = g_markup_parse_context_parse (context, text, length, error) && g_markup_parse_context_end_parse (context, error);
  g_markup_parse_context_free (context);
  /* what an unfinished element began, left as it is */
  for (guint i = 0; i < o->frames->len; i++)
    {
      g_free (g_array_index (o->frames, Frame, i).close);
      g_free (g_array_index (o->frames, Frame, i).href);
    }
  g_array_set_size (o->frames, 0);
  g_ptr_array_set_size (o->tables, 0);
  g_ptr_array_set_size (o->lists, 0);
  o->style = NULL;
  o->out = o->body;
  o->para_depth = 0;
  return ok;
}

/* ---- the page ------------------------------------------------------------------------------------------------------ */

PdfOdf *
pdf_odf_convert (GBytes *content, GBytes *styles, GBytes *meta, GHashTable *files, GError **error)
{
  Odf o = { 0 };
  g_autoptr (GError) failure = NULL;
  g_autofree char *language = NULL;
  const Style *defaults;
  PdfOdf *odf;
  GString *html;
  gboolean ok;

  o.styles = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, style_free);
  o.defaults = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, style_free);
  o.numbered = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  o.looks = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, look_free);
  o.files = files ? g_hash_table_ref (files)
                  : g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_bytes_unref);
  o.body = g_string_new (NULL);
  o.notes = g_string_new (NULL);
  o.out = o.body;
  o.meta = g_string_new (NULL);
  o.frames = g_array_new (FALSE, TRUE, sizeof (Frame));
  o.tables = g_ptr_array_new_with_free_func (table_free);
  o.lists = g_ptr_array_new ();
  o.text_width = TEXT_WIDTH;
  ok = parse (&o, styles, &failure) && parse (&o, meta, &failure) && parse (&o, content, &failure);
  defaults = g_hash_table_lookup (o.defaults, "paragraph");
  /* damaged after some of it: what was read */
  if (!ok && o.content == 0)
    {
      g_propagate_prefixed_error (error, g_steal_pointer (&failure), "not an OpenDocument file: ");
      odf = NULL;
      goto out;
    }
  if (!ok)
    g_debug ("odf: read in part: %s", failure->message);
  if (!o.language && defaults && defaults->language)
    o.language = g_strdup (defaults->language);
  language = primary_language (o.language);
  html = g_string_sized_new (o.body->len + o.notes->len + 1024);
  g_string_append (html, "<!DOCTYPE html>\n<html");
  if (language)
    g_string_append_printf (html, " lang=\"%s\"", language);
  if (defaults && defaults->rtl > 0)
    g_string_append (html, " dir=\"rtl\"");
  g_string_append (html, "><head><meta charset=\"utf-8\"/>");
  if (o.title)
    {
      g_string_append (html, "<title>");
      escape (html, o.title, -1);
      g_string_append (html, "</title>");
    }
  g_string_append (html, "<style>"
                         "p{margin:0 0 0.4em 0}"
                         "h1,h2,h3,h4,h5,h6{margin:0.8em 0 0.4em 0}"
                         "table{border-collapse:collapse;margin:0.4em 0}"
                         "td{border:1px solid #888;padding:0.1em 0.3em;vertical-align:top}"
                         "li p{margin:0}li ul,li ol{margin-top:0;margin-bottom:0}"
                         ".note{font-size:0.85em}"
                         "</style></head><body>\n");
  g_string_append_len (html, o.body->str, o.body->len);
  if (o.notes->len)
    {
      g_string_append (html, "<hr/>\n");
      g_string_append_len (html, o.notes->str, o.notes->len);
    }
  g_string_append (html, "</body></html>\n");
  odf = g_new0 (PdfOdf, 1);
  odf->html = g_string_free_to_bytes (html);
  odf->files = g_hash_table_ref (o.files);
  odf->title = g_steal_pointer (&o.title);
  odf->author = o.creator ? g_steal_pointer (&o.creator) : g_steal_pointer (&o.initial_creator);
  odf->language = g_steal_pointer (&language);
out:
  g_hash_table_unref (o.styles);
  g_hash_table_unref (o.defaults);
  g_hash_table_unref (o.numbered);
  g_hash_table_unref (o.looks);
  g_hash_table_unref (o.files);
  g_string_free (o.body, TRUE);
  g_string_free (o.notes, TRUE);
  g_string_free (o.meta, TRUE);
  if (o.binary)
    g_string_free (o.binary, TRUE);
  g_array_unref (o.frames);
  g_ptr_array_unref (o.tables);
  g_ptr_array_unref (o.lists);
  g_free (o.list_style);
  g_free (o.title);
  g_free (o.creator);
  g_free (o.initial_creator);
  g_free (o.language);
  return odf;
}

void
pdf_odf_free (PdfOdf *odf)
{
  if (!odf)
    return;
  g_bytes_unref (odf->html);
  g_hash_table_unref (odf->files);
  g_free (odf->title);
  g_free (odf->author);
  g_free (odf->language);
  g_free (odf);
}

/* ---- the file ------------------------------------------------------------------------------------------------------ */

gboolean
pdf_odf_is_flat (const guint8 *head, gsize length)
{
  return g_strstr_len ((const char *) head, MIN (length, 1024), "<office:document") != NULL;
}

gboolean
pdf_odf_is_readable_type (const char *mimetype)
{
  static const char *const kinds[] = { "text", "text-template", "text-master", "text-master-template", "text-web",
                                       "spreadsheet", "spreadsheet-template", "presentation", "presentation-template",
                                       NULL };
  const char *prefix = "application/vnd.oasis.opendocument.";

  if (!mimetype || !g_str_has_prefix (mimetype, prefix))
    return FALSE;
  return g_strv_contains (kinds, mimetype + strlen (prefix));
}

PdfOdf *
pdf_odf_read (const char *path, GError **error)
{
  g_autoptr (GMappedFile) map = g_mapped_file_new (path, FALSE, error);
  g_autoptr (GHashTable) files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free,
                                                        (GDestroyNotify) g_bytes_unref);
  g_autoptr (GBytes) content = NULL, styles = NULL, meta = NULL;
  struct archive *a;
  struct archive_entry *entry;
  gsize length, total = 0;
  const char *data;

  if (!map)
    return NULL;
  length = g_mapped_file_get_length (map);
  data = g_mapped_file_get_contents (map);
  if (length > PDF_ODF_MAX)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "the file is too long");
      return NULL;
    }
  if (pdf_odf_is_flat ((const guint8 *) data, length))
    {
      g_autoptr (GBytes) whole = g_mapped_file_get_bytes (map);

      return pdf_odf_convert (whole, NULL, NULL, files, error);
    }
  a = archive_read_new ();
  archive_read_support_format_zip (a);
  if (archive_read_open_memory (a, data, length) != ARCHIVE_OK)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "not a zip file");
      archive_read_free (a);
      return NULL;
    }
  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *name = archive_entry_pathname (entry);
      gboolean part = name && (strcmp (name, "content.xml") == 0 || strcmp (name, "styles.xml") == 0
                               || strcmp (name, "meta.xml") == 0);
      GByteArray *bytes;
      guint8 chunk[64 * 1024];
      la_ssize_t n;

      /* the parts, and the pictures (not the thumbnail, not the settings, not another part's XML) */
      if (!name || (!part && (g_str_has_prefix (name, "Thumbnails/") || g_str_has_prefix (name, "META-INF/")
                              || g_str_has_prefix (name, "Configurations2/") || g_str_has_suffix (name, ".xml")
                              || g_str_has_suffix (name, "/") || strcmp (name, "mimetype") == 0)))
        continue;
      bytes = g_byte_array_new ();
      while ((n = archive_read_data (a, chunk, sizeof chunk)) > 0 && total + n <= PDF_ODF_MAX)
        {
          g_byte_array_append (bytes, chunk, n);
          total += n;
        }
      if (strcmp (name, "content.xml") == 0)
        content = g_byte_array_free_to_bytes (bytes);
      else if (strcmp (name, "styles.xml") == 0)
        styles = g_byte_array_free_to_bytes (bytes);
      else if (strcmp (name, "meta.xml") == 0)
        meta = g_byte_array_free_to_bytes (bytes);
      else
        g_hash_table_replace (files, g_strdup (name), g_byte_array_free_to_bytes (bytes));
    }
  archive_read_free (a);
  if (!content)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "no content.xml");
      return NULL;
    }
  return pdf_odf_convert (content, styles, meta, files, error);
}
