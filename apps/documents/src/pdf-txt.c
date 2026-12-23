/* pdf-txt: see pdf-txt.h */
#include "pdf-txt.h"

#include <gio/gio.h>
#include <string.h>
#include <uchardet.h>

#define WRAPPED      0.6    /* a line this share of the text's long lines, or longer, was wrapped where it ends */
#define INDENTED     0.5    /* more lines than this indented: the indent is the text's own (code, a table) */
#define SAMPLE       (256 * 1024)

/* the kinds of file that are text by their names; the second list's are monospaced (logs, tables, code) */
static const char *const prose_names[] = { ".txt", ".text", ".me", ".1st", NULL };
static const char *const mono_names[] = {
  ".log", ".csv", ".tsv", ".ini", ".conf", ".cfg", ".json", ".yaml", ".yml", ".toml", ".xml", ".nfo", ".diz", ".srt",
  ".vtt", ".sh", ".py", ".c", ".h", ".cpp", ".js", ".css", ".sql", ".diff", ".patch", NULL
};

gboolean
pdf_txt_is_text_name (const char *name, gboolean *monospaced)
{
  g_autofree char *lower = g_ascii_strdown (name ? name : "", -1);

  if (monospaced)
    *monospaced = FALSE;
  for (const char *const *e = prose_names; *e; e++)
    if (g_str_has_suffix (lower, *e))
      return TRUE;
  for (const char *const *e = mono_names; *e; e++)
    if (g_str_has_suffix (lower, *e))
      {
        if (monospaced)
          *monospaced = TRUE;
        return TRUE;
      }
  return FALSE;
}

gboolean
pdf_txt_looks_like_text (const guint8 *head, gsize length)
{
  gsize control = 0;

  if (length == 0)
    return FALSE;
  /* UTF-16 with its mark */
  if (length >= 2 && ((head[0] == 0xff && head[1] == 0xfe) || (head[0] == 0xfe && head[1] == 0xff)))
    return TRUE;
  for (gsize i = 0; i < length; i++)
    {
      if (head[i] == 0)
        return FALSE;
      if (head[i] < 0x20 && head[i] != '\n' && head[i] != '\r' && head[i] != '\t' && head[i] != '\f')
        control++;
    }
  return control * 50 < length;
}

static char *
convert (const guint8 *data, gsize length, const char *from)
{
  g_autoptr (GError) error = NULL;
  gsize written = 0;
  char *text = g_convert_with_fallback ((const char *) data, length, "UTF-8", from, "\xef\xbf\xbd", NULL, &written,
                                        &error);

  if (!text)
    return NULL;
  /* a NUL in the text ends it for MuPDF's parser: a space instead */
  for (gsize i = 0; i < written; i++)
    if (text[i] == 0)
      text[i] = ' ';
  return text;
}

char *
pdf_txt_decode (const guint8 *data, gsize length, const char **encoding)
{
  char guess[64] = "UTF-8";
  char *text = NULL;

  if (length >= 3 && data[0] == 0xef && data[1] == 0xbb && data[2] == 0xbf)
    {
      data += 3;
      length -= 3;
    }
  else if (length >= 2 && (data[0] == 0xff || data[0] == 0xfe) && (data[1] == 0xff || data[1] == 0xfe)
           && data[0] != data[1])
    {
      g_strlcpy (guess, data[0] == 0xff ? "UTF-16LE" : "UTF-16BE", sizeof guess);
      data += 2;
      length -= 2;
    }
  else if (!g_utf8_validate_len ((const char *) data, length, NULL))
    {
      uchardet_t detector = uchardet_new ();
      const char *charset;

      uchardet_handle_data (detector, (const char *) data, MIN (length, SAMPLE));
      uchardet_data_end (detector);
      charset = uchardet_get_charset (detector);
      /* no guess (or one iconv does not know): Windows' Western European, which takes any byte */
      g_strlcpy (guess, charset && *charset && g_ascii_strcasecmp (charset, "ASCII") != 0
                        && g_ascii_strcasecmp (charset, "UTF-8") != 0 ? charset : "WINDOWS-1252", sizeof guess);
      uchardet_delete (detector);
    }
  if (!g_str_equal (guess, "UTF-8"))
    {
      text = convert (data, length, guess);
      if (!text)
        {
          g_strlcpy (guess, "WINDOWS-1252", sizeof guess);
          text = convert (data, length, guess);
        }
    }
  if (!text)
    text = g_utf8_make_valid ((const char *) data, length);
  if (encoding)
    *encoding = g_intern_string (guess);
  return text;
}

/* ---- the text's look ---------------------------------------------------------------------------------------------- */

typedef struct {
  gsize latin, cyrillic, ukrainian, russian, hebrew, arabic, letters;
} Letters;

static void
count_letters (const char *text, Letters *l)
{
  memset (l, 0, sizeof *l);
  for (const char *p = text; *p && l->letters < 200000; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (!g_unichar_isalpha (c))
        continue;
      l->letters++;
      switch (g_unichar_get_script (c))
        {
        case G_UNICODE_SCRIPT_LATIN:
          l->latin++;
          break;
        case G_UNICODE_SCRIPT_CYRILLIC:
          l->cyrillic++;
          c = g_unichar_tolower (c);
          /* і ї є ґ are Ukrainian's own, ы э ъ ё Russian's */
          if (c == 0x0456 || c == 0x0457 || c == 0x0454 || c == 0x0491)
            l->ukrainian++;
          else if (c == 0x044B || c == 0x044D || c == 0x044A || c == 0x0451)
            l->russian++;
          break;
        case G_UNICODE_SCRIPT_HEBREW:
          l->hebrew++;
          break;
        case G_UNICODE_SCRIPT_ARABIC:
          l->arabic++;
          break;
        default:
          break;
        }
    }
}

static const char *
language_of (const Letters *l)
{
  static char user[16];
  const char *name = g_get_language_names ()[0];
  gsize n = strcspn (name, "_.@");

  if (l->cyrillic > l->latin)
    return l->ukrainian > l->russian ? "uk" : l->russian > 0 ? "ru" : NULL;
  if (l->hebrew > l->latin)
    return "he";
  if (l->arabic > l->latin)
    return "ar";
  /* Latin letters: the user's language, if it is written in them */
  if (n > 0 && n < sizeof user && strncmp (name, "C", n) != 0 && strncmp (name, "POSIX", n) != 0)
    {
      static const char *const cyrillic_or_other[] = { "uk", "ru", "be", "bg", "sr", "mk", "he", "ar", "fa", "el",
                                                       "zh", "ja", "ko", "th", "hi", "ka", "hy", NULL };

      memcpy (user, name, n);
      user[n] = 0;
      for (const char *const *c = cyrillic_or_other; *c; c++)
        if (g_str_equal (user, *c))
          return "en";
      return user;
    }
  return "en";
}

/* ---- prose and the rest -------------------------------------------------------------------------------------------- */

static gsize
line_length (const char *line)
{
  return g_utf8_strlen (line, -1);
}

static gboolean
is_blank (const char *line)
{
  for (const char *p = line; *p; p++)
    if (!g_ascii_isspace (*p))
      return FALSE;
  return TRUE;
}

static gboolean
is_indented (const char *line)
{
  return (line[0] == ' ' && line[1] == ' ') || line[0] == '\t' || g_str_has_prefix (line, "\xe3\x80\x80");
}

static int
by_size (gconstpointer a, gconstpointer b)
{
  gsize x = *(const gsize *) a, y = *(const gsize *) b;

  return x < y ? -1 : x > y;
}

/* the length most of the long lines have: where the text was wrapped, if it was */
static gsize
wrap_width (char **lines)
{
  g_autoptr (GArray) lengths = g_array_new (FALSE, FALSE, sizeof (gsize));

  for (char **l = lines; *l; l++)
    if (!is_blank (*l))
      {
        gsize n = line_length (*l);

        g_array_append_val (lengths, n);
      }
  if (lengths->len == 0)
    return 0;
  /* the 80th percentile: a few very long lines (a heading run together) do not count */
  g_array_sort (lengths, by_size);
  return g_array_index (lengths, gsize, (guint) (lengths->len * 0.8));
}

/* code, a log, a table: lines aligned with tabs and spaces, box drawings, few that end in a full stop (not lines
 * indented: a story's paragraphs may all start indented) */
static gboolean
looks_monospaced (char **lines)
{
  gsize n = 0, aligned = 0, boxes = 0, sentences = 0;

  for (char **l = lines; *l && n < 4000; l++)
    {
      const char *line = *l;
      gsize length = strlen (line);

      if (is_blank (line))
        continue;
      n++;
      if (strstr (line, "\t") || strstr (line, "    ") || strstr (line, " | "))
        aligned++;
      if (strstr (line, "\xe2\x94") || strstr (line, "\xe2\x95") || strstr (line, "+--") || strstr (line, "----"))
        boxes++;
      while (length > 0 && g_ascii_isspace (line[length - 1]))
        length--;
      if (length > 0 && strchr (".!?\"'\xbb\x9d:;,", line[length - 1]))
        sentences++;
    }
  if (n == 0)
    return FALSE;
  if (boxes * 10 > n)
    return TRUE;
  return aligned * 3 > n && sentences * 4 < n;
}

static void
append_escaped (GString *html, const char *text, gssize length)
{
  const char *end = length < 0 ? text + strlen (text) : text + length;

  for (const char *p = text; p < end; p++)
    switch (*p)
      {
      case '&':
        g_string_append (html, "&amp;");
        break;
      case '<':
        g_string_append (html, "&lt;");
        break;
      case '>':
        g_string_append (html, "&gt;");
        break;
      case '\f':
      case '\r':
        break;
      default:
        g_string_append_c (html, *p);
      }
}

static void
paragraph (GString *html, GPtrArray *lines, gsize wrap)
{
  gboolean joined = TRUE;

  if (lines->len == 0)
    return;
  /* lines wrapped at the text's width are one line again; shorter ones (verse, an address) stay lines */
  for (guint i = 0; i + 1 < lines->len; i++)
    if (line_length (lines->pdata[i]) < wrap * WRAPPED)
      joined = FALSE;
  g_string_append (html, "<p>");
  for (guint i = 0; i < lines->len; i++)
    {
      g_autofree char *line = g_strstrip (g_strdup (lines->pdata[i]));

      if (i > 0)
        g_string_append (html, joined ? " " : "<br/>");
      append_escaped (html, line, -1);
    }
  g_string_append (html, "</p>\n");
  g_ptr_array_set_size (lines, 0);
}

static void
prose (GString *html, char **lines)
{
  gsize wrap = wrap_width (lines), n = 0, blank = 0, indented = 0;
  g_autoptr (GPtrArray) para = g_ptr_array_new ();
  gboolean indents;

  for (char **l = lines; *l; l++)
    {
      n++;
      if (is_blank (*l))
        blank++;
      else if (is_indented (*l))
        indented++;
    }
  /* paragraphs start indented (no empty lines between them, or few), unless most lines are */
  indents = indented > 0 && indented < (n - blank) * INDENTED;
  /* no empty lines and no indents: each line a paragraph of its own (a text unwrapped) */
  if (blank == 0 && !indents)
    wrap = G_MAXSIZE / 4;
  for (char **l = lines; *l; l++)
    {
      if (is_blank (*l))
        {
          paragraph (html, para, wrap);
          continue;
        }
      if (indents && is_indented (*l))
        paragraph (html, para, wrap);
      g_ptr_array_add (para, *l);
      if (blank == 0 && !indents)
        paragraph (html, para, wrap);
    }
  paragraph (html, para, wrap);
}

GBytes *
pdf_txt_to_html (const guint8 *data, gsize length, const char *name, GError **error)
{
  g_autofree char *text = NULL, *title = NULL;
  g_auto (GStrv) lines = NULL;
  GString *html;
  gboolean mono = FALSE;
  Letters letters;
  const char *language;
  gsize size;

  if (length > PDF_TXT_MAX)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "the text is too long");
      return NULL;
    }
  /* a file named .txt that is something else (a zip, a picture) is not shown as text */
  if (length > 0 && !pdf_txt_looks_like_text (data, MIN (length, 4096)))
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "not text");
      return NULL;
    }
  text = pdf_txt_decode (data, length, NULL);
  pdf_txt_is_text_name (name, &mono);
  /* "\r\n" and a lone "\r" (an old Mac's) as "\n" */
  {
    char *w = text;

    for (const char *r = text; *r; r++)
      if (*r == '\r')
        *w++ = r[1] == '\n' ? (r++, '\n') : '\n';
      else
        *w++ = *r;
    *w = 0;
  }
  lines = g_strsplit (text, "\n", -1);
  if (!mono)
    mono = looks_monospaced (lines);
  count_letters (text, &letters);
  language = language_of (&letters);
  html = g_string_sized_new (length + length / 8 + 1024);
  g_string_append (html, "<!DOCTYPE html>\n<html");
  if (language)
    g_string_append_printf (html, " lang=\"%s\"", language);
  if (letters.hebrew + letters.arabic > letters.latin)
    g_string_append (html, " dir=\"rtl\"");
  g_string_append (html, "><head><meta charset=\"utf-8\"/><title>");
  title = g_path_get_basename (name ? name : "");
  append_escaped (html, title, -1);
  g_string_append (html, "</title><style>"
                         "p{margin:0 0 0.5em 0}"
                         "pre{white-space:pre-wrap;font-family:monospace;font-size:0.85em;margin:0}"
                         "</style></head><body>\n");
  if (mono)
    {
      g_string_append (html, "<pre>");
      for (char **l = lines; *l; l++)
        {
          append_escaped (html, *l, -1);
          if (l[1])
            g_string_append_c (html, '\n');
        }
      g_string_append (html, "</pre>\n");
    }
  else
    prose (html, lines);
  g_string_append (html, "</body></html>\n");
  size = html->len;
  return g_bytes_new_take (g_string_free (html, FALSE), size);
}
