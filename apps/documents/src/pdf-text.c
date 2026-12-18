/* pdf-text: see pdf-text.h */
#include "pdf-text.h"

#include <string.h>

#define SHORT_LINE 0.7     /* a line under this share of the page's long lines can end a paragraph */

/* the length of `line` in characters, without what ends it */
static glong
length_of (const char *line)
{
  return g_utf8_strlen (line, -1);
}

static gunichar
last_char (const char *line)
{
  const char *end = line + strlen (line);

  return end > line ? g_utf8_get_char (g_utf8_prev_char (end)) : 0;
}

/* a line that starts a list item: a bullet, a dash and a space, "1." or "a)" */
static gboolean
starts_item (const char *line)
{
  gunichar c = g_utf8_get_char (line);
  const char *p = line;

  if (c == 0x2022 || c == 0x25E6 || c == 0x25AA || c == 0x2023 || c == 0x2043 || c == 0x25CF || c == 0x00B7)
    return TRUE;
  if ((c == '-' || c == '*' || c == 0x2013 || c == 0x2014) && (line[1] == ' ' || g_unichar_isspace (g_utf8_get_char (g_utf8_next_char (line)))))
    return TRUE;
  while (g_ascii_isdigit (*p) && p - line < 3)
    p++;
  if (p == line && g_ascii_isalpha (*p) && p[1] == ')')
    p++;
  return p > line && (*p == '.' || *p == ')') && p[1] == ' ';
}

/* TeX's T1 (Cork) encoding from 0x10 to 0x1F, where a font without a Unicode map leaves its codes as they are: C0
 * control characters, which no font draws (each a box). Quotes, dashes and ligatures; 0 for nothing (0x17, the
 * compound word mark) or a code with no meaning here */
static const char *const cork[16] = {
  "\xe2\x80\x9c", "\xe2\x80\x9d", "\xe2\x80\x9e", "\xc2\xab", "\xc2\xbb", "\xe2\x80\x93", "\xe2\x80\x94", "",
  NULL, NULL, NULL, "ff", "fi", "fl", "ffi", "ffl",
};

/* `line` (stripped) without the characters no font draws. U+FFFE, newer PDFium's mark for a word broken at a line's
 * end, becomes its older mark U+0002 (handled with it below). A control character that opens a line before a space is
 * a list's bullet from a font without a Unicode map: "•". TeX's T1 codes become what they stand for; any other
 * control character is nothing. */
static char *
clean_line (const char *line)
{
  GString *s = g_string_sized_new (strlen (line));

  for (const char *p = line; *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (c == 0xFFFE || c == 0x02)
        g_string_append_c (s, 0x02);
      else if (c == '\t' || !(c < 0x20 || (c >= 0x7F && c <= 0x9F)))
        g_string_append_unichar (s, c);
      else if (c >= 0x10 && c <= 0x1F && cork[c - 0x10])
        g_string_append (s, cork[c - 0x10]);
      else if (s->len == 0 && *g_utf8_next_char (p) == ' ')
        g_string_append (s, "\xe2\x80\xa2");
    }
  return g_string_free (s, FALSE);
}

static gboolean
ends_sentence (gunichar c)
{
  return c == '.' || c == '!' || c == '?' || c == ':' || c == ';' || c == 0x2026 || c == '"' || c == 0x201D
         || c == 0x00BB || c == ')' || c == 0x3002 || c == 0xFF01 || c == 0xFF1F;
}

char *
pdf_text_reflow (const char *text)
{
  g_auto (GStrv) raw = NULL;
  g_autoptr (GPtrArray) lines = g_ptr_array_new_with_free_func (g_free);
  GString *out = g_string_new (NULL);
  glong longest = 0;
  gboolean open = FALSE;   /* a paragraph is open: the next line may join it */
  gboolean glue = FALSE;   /* the last line ended in a broken word: the next one joins without a space */

  if (!text)
    return g_string_free (out, FALSE);
  raw = g_strsplit (text, "\n", -1);
  for (guint i = 0; raw[i]; i++)
    {
      g_autofree char *stripped = g_strdup (raw[i]);
      char *line;

      /* "\r", spaces and tabs at either end */
      g_strstrip (stripped);
      line = clean_line (stripped);
      g_ptr_array_add (lines, line);
      longest = MAX (longest, length_of (line));
    }
  for (guint i = 0; i < lines->len; i++)
    {
      char *line = lines->pdata[i];
      gsize n = strlen (line);
      gunichar last;
      gboolean broken = FALSE;

      if (n == 0)
        {
          open = glue = FALSE;
          continue;
        }
      /* PDFium's mark (U+0002) or a soft hyphen at the end: a word broken in two, joined again without them */
      while (n > 0 && (line[n - 1] == 0x02 || (n >= 2 && !strcmp (line + n - 2, "\xc2\xad"))))
        {
          n -= line[n - 1] == 0x02 ? 1 : 2;
          line[n] = '\0';
          broken = TRUE;
        }
      /* PDFium's mark anywhere else is nothing */
      for (char *p = strchr (line, 0x02); p; p = strchr (p, 0x02))
        memmove (p, p + 1, strlen (p));
      if (open && starts_item (line))
        open = FALSE;
      if (open)
        g_string_append (out, glue ? "" : " ");
      else if (out->len > 0)
        g_string_append_c (out, '\n');
      g_string_append (out, line);
      last = last_char (line);
      glue = broken || (last == '-' && n >= 2 && g_unichar_isalpha (g_utf8_get_char (g_utf8_prev_char (line + n - 1))));
      /* a short line that ends a sentence (or a heading) closes the paragraph */
      open = !(length_of (line) < longest * SHORT_LINE && (ends_sentence (last) || !g_unichar_isalnum (last)
                                                            || i + 1 >= lines->len
                                                            || g_unichar_isupper (g_utf8_get_char (lines->pdata[i + 1]))));
      if (glue)
        open = TRUE;
    }
  return g_string_free (out, FALSE);
}
