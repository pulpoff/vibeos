/* dictate-codes: see dictate-codes.h. */
#include "dictate-codes.h"

#include <string.h>

/* casefolded; found anywhere in the text ("Bestätigungscode", "verification"): a word of these is enough */
static const char *const CODE_WORDS[] = {
  "code", "código", "codigo", "codice", "kod", "код", "קוד", "pin", "otp", "passcode", "password", "passwort",
  "contraseña", "mot de passe", "пароль", "verif", "bestätig", "confirm", "одноразов", "подтвержд", "підтвердж",
  "weryfik", "tan", NULL,
};

static gboolean
has_code_word (const char *text)
{
  g_autofree char *folded = g_utf8_casefold (text, -1);

  for (guint i = 0; CODE_WORDS[i]; i++)
    {
      const char *at = strstr (folded, CODE_WORDS[i]);

      /* "tan" and "pin" only as words (not "important", "shopping") */
      if (at && strlen (CODE_WORDS[i]) <= 3)
        {
          gsize n = strlen (CODE_WORDS[i]);

          for (; at; at = strstr (at + 1, CODE_WORDS[i]))
            if ((at == folded || !g_unichar_isalnum (g_utf8_get_char (g_utf8_prev_char (at))))
                && !g_unichar_isalnum (g_utf8_get_char (at + n)))
              return TRUE;
          continue;
        }
      if (at)
        return TRUE;
    }
  return FALSE;
}

/* what the model is told in its place, and what the offline answers read out (arch-a11y-b3): how the user hears it */
#define HIDDEN "say read me the code to hear it"

static gboolean
digit (const char *p)
{
  return *p >= '0' && *p <= '9';
}

/* a phone number's shape from `p`, a digit: after "+", or more than 8 digits in groups ("(555) 123-4567"); never a
 * code (arch-a11y-b4 P2-c). Where it ends in `end` */
static gboolean
phone_number (const char *text, const char *p, const char **end)
{
  const char *q = p;
  guint n = 0, first = 0;

  for (;;)
    {
      const char *r;
      guint seps = 0;

      while (digit (q))
        q++, n++;
      if (!first)
        first = n;
      for (r = q; seps < 2 && (*r == ' ' || *r == '-' || *r == '.' || *r == '(' || *r == ')'); r++)
        seps++;
      if (!seps || !digit (r))
        break;
      q = r;
    }
  *end = q;
  if (p > text && (p[-1] == '+' || (p - 1 > text && p[-1] == ' ' && p[-2] == '+')))
    return TRUE;
  /* a run that begins with a code's group is a code and what follows it ("Kod 482913 16.12.2026"): arch-a11y-b5 P2-f */
  return n > 8 && !(first >= 5 && first <= 8);
}

char *
dictate_codes_hide (const char *text)
{
  return dictate_codes_hide_near (text, NULL);
}

char *
dictate_codes_hide_near (const char *text, const char *near)
{
  GString *out;
  const char *p;

  if (!text)
    return NULL;
  if (!has_code_word (text) && !(near && has_code_word (near)))
    return g_strdup (text);
  out = g_string_new (NULL);
  for (p = text; *p;)
    {
      const char *start = p, *end;
      guint n = 0;

      if (!digit (p) || (p > text && (digit (p - 1) || g_ascii_isalpha (p[-1]))))
        {
          g_string_append_c (out, *p++);
          continue;
        }
      if (phone_number (text, p, &end))
        {
          g_string_append_len (out, p, end - p);
          p = end;
          continue;
        }
      while (digit (p))
        p++, n++;
      /* "123-456", "123 456": one code of 6 */
      if (n == 3 && (*p == '-' || *p == ' ') && digit (p + 1) && digit (p + 2) && digit (p + 3) && !digit (p + 4))
        p += 4, n = 6;
      if (n >= 4 && n <= 8 && !g_ascii_isalpha (*p))
        g_string_append_printf (out, "[a hidden %u-digit code: " HIDDEN "]", n);
      else
        g_string_append_len (out, start, p - start);
    }
  return g_string_free (out, FALSE);
}

char *
dictate_codes_find (const char *text)
{
  const char *p;

  if (!text || !has_code_word (text))
    return NULL;
  for (p = text; *p; p++)
    {
      const char *start = p, *end;
      guint n = 0;

      if (!digit (p) || (p > text && (digit (p - 1) || g_ascii_isalpha (p[-1]))))
        continue;
      if (phone_number (text, p, &end))
        {
          p = end - 1;
          continue;
        }
      while (digit (p))
        p++, n++;
      if (n == 3 && (*p == '-' || *p == ' ') && digit (p + 1) && digit (p + 2) && digit (p + 3) && !digit (p + 4))
        return g_strdup_printf ("%.3s%.3s", start, p + 1);
      if (n >= 4 && n <= 8 && !g_ascii_isalpha (*p))
        return g_strndup (start, n);
      if (!*p)
        break;
    }
  return NULL;
}
