/* The looks' tables: every colour parses, the ids are found, and a wrong id is the first one. */
#include "term-appearance.h"

#include <string.h>

static gboolean
is_hex (const char *s)
{
  if (!s || strlen (s) != 7 || s[0] != '#')
    return FALSE;
  for (int i = 1; i < 7; i++)
    if (!g_ascii_isxdigit (s[i]))
      return FALSE;
  return TRUE;
}

static void
test_colours (void)
{
  for (guint i = 0; i < term_n_colour_schemes; i++)
    for (int c = 0; c < 16; c++)
      g_assert_true (is_hex (term_colour_schemes[i].palette[c]));
  for (guint i = 0; i < term_n_backgrounds; i++)
    g_assert_true (!term_backgrounds[i].colour || is_hex (term_backgrounds[i].colour));
}

static void
test_find (void)
{
  g_assert_cmpstr (term_background_find ("black")->id, ==, "black");
  g_assert_cmpstr (term_background_find ("theme")->id, ==, "theme");
  g_assert_cmpstr (term_background_find ("nonsense")->id, ==, "black");
  g_assert_cmpstr (term_background_find (NULL)->id, ==, "black");
  g_assert_cmpstr (term_colors_find ("nord")->id, ==, "nord");
  g_assert_cmpstr (term_colors_find ("")->id, ==, "gnome");
  /* the default background is the OLED black */
  g_assert_cmpstr (term_backgrounds[0].colour, ==, "#000000");
}

static void
test_unique (void)
{
  for (guint i = 0; i < term_n_colour_schemes; i++)
    for (guint j = i + 1; j < term_n_colour_schemes; j++)
      g_assert_cmpstr (term_colour_schemes[i].id, !=, term_colour_schemes[j].id);
  for (guint i = 1; i < term_n_font_sizes; i++)
    g_assert_cmpint (term_font_sizes[i], >, term_font_sizes[i - 1]);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/appearance/colours", test_colours);
  g_test_add_func ("/appearance/find", test_find);
  g_test_add_func ("/appearance/unique", test_unique);
  return g_test_run ();
}
