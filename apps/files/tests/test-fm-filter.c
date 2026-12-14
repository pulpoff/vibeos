/* File type filters of a file chooser. */
#include "fm-filter.h"

static void
test_glob (void)
{
  FmFilter *filter = fm_filter_new ("Images");

  fm_filter_add (filter, FM_FILTER_GLOB, "*.png");
  fm_filter_add (filter, FM_FILTER_GLOB, "*.JPG");
  g_assert_true (fm_filter_accepts (filter, "a.png", NULL));
  g_assert_true (fm_filter_accepts (filter, "A.PNG", NULL));
  g_assert_true (fm_filter_accepts (filter, "photo.jpg", NULL));
  g_assert_false (fm_filter_accepts (filter, "photo.jpeg", NULL));
  g_assert_false (fm_filter_accepts (filter, "png", NULL));
  fm_filter_free (filter);
}

static void
test_mime (void)
{
  FmFilter *filter = fm_filter_new ("Pictures");

  fm_filter_add (filter, FM_FILTER_MIME, "image/png");
  g_assert_true (fm_filter_accepts (filter, "x", "image/png"));
  g_assert_false (fm_filter_accepts (filter, "x.png", "image/jpeg"));
  g_assert_false (fm_filter_accepts (filter, "x.png", NULL));
  fm_filter_free (filter);
}

static void
test_empty_takes_all (void)
{
  FmFilter *filter = fm_filter_new ("All files");

  g_assert_true (fm_filter_accepts (filter, "anything", NULL));
  g_assert_true (fm_filter_accepts (filter, NULL, NULL));
  fm_filter_free (filter);
}

/* the portal's own form, and back */
static void
test_variant (void)
{
  g_autoptr(GVariant) in = g_variant_ref_sink (g_variant_new_parsed ("('Text', [(uint32 0, '*.txt'), (uint32 1, 'text/plain')])"));
  g_autoptr(GVariant) bad = g_variant_ref_sink (g_variant_new_string ("no"));
  g_autoptr(GVariant) out = NULL;
  FmFilter *filter = fm_filter_from_variant (in);

  g_assert_nonnull (filter);
  g_assert_cmpstr (filter->name, ==, "Text");
  g_assert_cmpuint (filter->rules->len, ==, 2);
  g_assert_true (fm_filter_accepts (filter, "n.TXT", NULL));
  g_assert_true (fm_filter_accepts (filter, "n", "text/plain"));
  g_assert_false (fm_filter_accepts (filter, "n.bin", "application/octet-stream"));
  out = g_variant_ref_sink (fm_filter_to_variant (filter));
  g_assert_true (g_variant_equal (in, out));
  fm_filter_free (filter);
  g_assert_null (fm_filter_from_variant (bad));
  g_assert_null (fm_filter_from_variant (NULL));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/filter/glob", test_glob);
  g_test_add_func ("/filter/mime", test_mime);
  g_test_add_func ("/filter/empty-takes-all", test_empty_takes_all);
  g_test_add_func ("/filter/variant", test_variant);
  return g_test_run ();
}
