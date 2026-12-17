/* pdf-search on made-up page text: capitals, accents, ligatures, spaces and line breaks, hyphens at a line's end,
 * several hits, a character outside the BMP, and queries with nothing to find. */
#include <string.h>

#include "../src/pdf-search.h"

/* the matches of `what` in `text` (UTF-8, turned into one element a character as the engine gives them) as
 * "start+length" pairs */
static char *
find (const char *what, const char *text)
{
  glong n = 0;
  g_autofree gunichar *chars = g_utf8_to_ucs4_fast (text, -1, &n);
  g_autoptr (PdfQuery) query = pdf_query_new (what);
  g_autoptr (GArray) found = NULL;
  GString *out = g_string_new (NULL);

  if (!query)
    return g_string_free (out, FALSE);
  found = pdf_search_find (query, chars, n);
  for (guint i = 0; i < found->len; i++)
    {
      PdfMatch *m = &g_array_index (found, PdfMatch, i);

      g_string_append_printf (out, "%s%d+%d", i ? " " : "", m->start, m->length);
    }
  return g_string_free (out, FALSE);
}

#define FIND(what, text, expected) G_STMT_START { \
    g_autofree char *got = find (what, text); \
    g_assert_cmpstr (got, ==, expected); \
  } G_STMT_END

static void
test_plain (void)
{
  FIND ("star", "a star, a starling and a Star", "2+4 10+4 25+4");
  FIND ("STAR", "Starry", "0+4");
  FIND ("Polaris", "polaris POLARIS", "0+7 8+7");
  FIND ("comet", "no such thing", "");
  /* not overlapping */
  FIND ("aa", "aaaa", "0+2 2+2");
}

static void
test_accents (void)
{
  FIND ("cafe", "the Café on the square", "4+4");
  FIND ("Café", "a cafe", "2+4");
  FIND ("über", "UBER Über uber", "0+4 5+4 10+4");
  /* a decomposed é (e and a combining acute) is one letter here too */
  FIND ("café", "cafe\xcc\x81!", "0+5");
  /* German's sharp s is "ss", and the ligature fi its letters */
  FIND ("strasse", "Straße", "0+6");
  FIND ("find", "\xef\xac\x81nd", "0+3");
}

static void
test_spaces (void)
{
  FIND ("north star", "to the north\r\nstar, five", "7+11");
  FIND ("north star", "north    star", "0+13");
  FIND ("north star", "north\tstar", "0+10");
  FIND ("  north  ", "north", "0+5");
  /* no-break and narrow no-break spaces are spaces */
  FIND ("10 km", "10\xc2\xa0km and 10\xe2\x80\xafkm", "0+5 10+5");
}

static void
test_hyphens (void)
{
  /* PDFium's mark for a hyphen that breaks a word at a line's end, and a soft hyphen: the word is found whole */
  FIND ("astronomy", "astro\x02\r\nnomy", "0+12");
  FIND ("astronomy", "astro\xc2\xad\r\nnomy", "0+12");
  /* a real hyphen stays one */
  FIND ("blue-white", "blue-white", "0+10");
}

static void
test_beyond_bmp (void)
{
  /* the engine gives a character outside the BMP as two elements, the second 0 */
  gunichar chars[] = { 'a', 0x1D400, 0, 'b', 'c', 0 };
  g_autoptr (PdfQuery) query = pdf_query_new ("\xf0\x9d\x90\x80" "b");
  g_autoptr (GArray) found = pdf_search_find (query, chars, 5);
  PdfMatch *m;

  g_assert_cmpuint (found->len, ==, 1);
  m = &g_array_index (found, PdfMatch, 0);
  g_assert_cmpint (m->start, ==, 1);
  g_assert_cmpint (m->length, ==, 3);
  /* a match ending on such a character takes its second element too */
  {
    g_autoptr (PdfQuery) q2 = pdf_query_new ("a\xf0\x9d\x90\x80");
    g_autoptr (GArray) f2 = pdf_search_find (q2, chars, 5);

    g_assert_cmpuint (f2->len, ==, 1);
    g_assert_cmpint (g_array_index (f2, PdfMatch, 0).length, ==, 3);
  }
}

static void
test_nothing (void)
{
  g_assert_null (pdf_query_new (""));
  g_assert_null (pdf_query_new ("   "));
  g_assert_null (pdf_query_new (NULL));
  g_assert_null (pdf_query_new ("\xff\xfe"));
  {
    g_autoptr (GArray) found = pdf_search_find (NULL, NULL, 0);

    g_assert_cmpuint (found->len, ==, 0);
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/search/plain", test_plain);
  g_test_add_func ("/search/accents", test_accents);
  g_test_add_func ("/search/spaces", test_spaces);
  g_test_add_func ("/search/hyphens", test_hyphens);
  g_test_add_func ("/search/beyond-bmp", test_beyond_bmp);
  g_test_add_func ("/search/nothing", test_nothing);
  return g_test_run ();
}
