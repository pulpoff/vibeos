/* pdf-search: see pdf-search.h */
#include "pdf-search.h"

#include <string.h>

#define SPACE ' '

struct _PdfQuery {
  gunichar *chars;
  gsize length;
};

/* PDFium's mark for a hyphen that ends a line (a word broken in two), and the soft hyphen */
static gboolean
is_break_hyphen (gunichar c)
{
  return c == 0x02 || c == 0x00AD;
}

static gboolean
is_space (gunichar c)
{
  return g_unichar_isspace (c) || c == 0x00A0 || c == 0x202F || c == 0x2007 || c == 0xFEFF;
}

/* `text` folded into `out`: each character as its letters without accents, case folded; runs of space as one space.
 * `map`, when given, gets the index in `text` each folded character came from. */
static void
fold (const gunichar *text, gsize length, GArray *out, GArray *map)
{
  gboolean join = FALSE;

  for (gsize i = 0; i < length; i++)
    {
      gunichar c = text[i], parts[18];
      gsize n;

      if (c == 0)
        continue;
      if (is_break_hyphen (c))
        {
          /* "astro-" at a line's end and "nomy" on the next are one word */
          join = TRUE;
          continue;
        }
      if (is_space (c))
        {
          if (join || out->len == 0 || g_array_index (out, gunichar, out->len - 1) == SPACE)
            continue;
          gunichar space = SPACE;
          int at = (int) i;
          g_array_append_val (out, space);
          if (map)
            g_array_append_val (map, at);
          continue;
        }
      join = FALSE;
      n = g_unichar_fully_decompose (c, TRUE, parts, G_N_ELEMENTS (parts));
      for (gsize k = 0; k < n; k++)
        {
          char utf8[8];
          int len;
          g_autofree char *folded = NULL;

          if (g_unichar_ismark (parts[k]))
            continue;
          len = g_unichar_to_utf8 (parts[k], utf8);
          folded = g_utf8_casefold (utf8, len);
          for (const char *p = folded; *p; p = g_utf8_next_char (p))
            {
              gunichar f = g_utf8_get_char (p);
              int at = (int) i;

              if (is_space (f))
                f = SPACE;
              g_array_append_val (out, f);
              if (map)
                g_array_append_val (map, at);
            }
        }
    }
}

PdfQuery *
pdf_query_new (const char *text)
{
  g_autofree gunichar *chars = NULL;
  glong n = 0;
  GArray *folded;
  PdfQuery *query;

  if (!text || !g_utf8_validate (text, -1, NULL))
    return NULL;
  chars = g_utf8_to_ucs4_fast (text, -1, &n);
  folded = g_array_new (TRUE, FALSE, sizeof (gunichar));
  fold (chars, n, folded, NULL);
  /* no space at either end: "star " finds "star" at a line's end too */
  while (folded->len > 0 && g_array_index (folded, gunichar, folded->len - 1) == SPACE)
    g_array_set_size (folded, folded->len - 1);
  if (folded->len == 0)
    {
      g_array_free (folded, TRUE);
      return NULL;
    }
  query = g_new0 (PdfQuery, 1);
  query->length = folded->len;
  query->chars = (gunichar *) g_array_free (folded, FALSE);
  return query;
}

void
pdf_query_free (PdfQuery *query)
{
  if (!query)
    return;
  g_free (query->chars);
  g_free (query);
}

GArray *
pdf_search_find (const PdfQuery *query, const gunichar *chars, gsize length)
{
  GArray *found = g_array_new (FALSE, FALSE, sizeof (PdfMatch));
  g_autoptr (GArray) text = g_array_new (FALSE, FALSE, sizeof (gunichar));
  g_autoptr (GArray) map = g_array_new (FALSE, FALSE, sizeof (int));
  const gunichar *t;
  const int *m;

  if (!query || !chars)
    return found;
  fold (chars, length, text, map);
  t = (const gunichar *) text->data;
  m = (const int *) map->data;
  for (gsize i = 0; text->len >= query->length && i <= text->len - query->length;)
    {
      if (t[i] == query->chars[0] && !memcmp (t + i, query->chars, query->length * sizeof (gunichar)))
        {
          PdfMatch match;
          int last = m[i + query->length - 1];

          gsize end = last + 1;

          match.start = m[i];
          /* to the end of the last character: a surrogate pair's second element, and accents after it */
          while (end < length && (chars[end] == 0 || g_unichar_ismark (chars[end])))
            end++;
          match.length = end - match.start;
          g_array_append_val (found, match);
          i += query->length;
        }
      else
        i++;
    }
  return found;
}
