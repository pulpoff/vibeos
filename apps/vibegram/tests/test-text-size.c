/* Settings > Message text size and Message corners: the vibeos.VibeGram keys text-scale and message-corners (their
 * defaults, their ranges, kept as written), Telegram's 12..30 sizes as factors, and the sizes derived from them. */
#include "vg-text-size.h"

#include <gio/gio.h>

static void
test_key (void)
{
  g_autoptr (GSettings) settings = g_settings_new ("vibeos.VibeGram");
  g_autoptr (GSettingsSchema) schema = NULL;
  g_autoptr (GSettingsSchemaKey) key = NULL, corners = NULL;
  g_autoptr (GVariant) low = g_variant_new_double (0.74), high = g_variant_new_double (1.9);
  g_autoptr (GVariant) sharp = g_variant_new_int32 (-1), round = g_variant_new_int32 (18);

  g_assert_cmpfloat (g_settings_get_double (settings, "text-scale"), ==, 1.0);
  g_assert_cmpint (g_settings_get_int (settings, "message-corners"), ==, VG_CORNERS_MAX);
  g_object_get (settings, "settings-schema", &schema, NULL);
  key = g_settings_schema_get_key (schema, "text-scale");
  /* every size of Telegram's fits the key's range, and nothing beyond it does */
  for (int size = VG_TEXT_SIZE_MIN; size <= VG_TEXT_SIZE_MAX; size++)
    {
      g_autoptr (GVariant) v = g_variant_new_double (vg_text_size_scale (size));

      g_assert_true (g_settings_schema_key_range_check (key, v));
    }
  g_assert_false (g_settings_schema_key_range_check (key, low));
  g_assert_false (g_settings_schema_key_range_check (key, high));
  corners = g_settings_schema_get_key (schema, "message-corners");
  g_assert_false (g_settings_schema_key_range_check (corners, sharp));
  g_assert_false (g_settings_schema_key_range_check (corners, round));
  /* written, read back as written (it survives a restart in a real backend the same way) */
  g_assert_true (g_settings_set_double (settings, "text-scale", 1.3));
  g_assert_cmpfloat (g_settings_get_double (settings, "text-scale"), ==, 1.3);
  g_settings_reset (settings, "text-scale");
  g_assert_cmpfloat (g_settings_get_double (settings, "text-scale"), ==, 1.0);
  g_assert_true (g_settings_set_int (settings, "message-corners", 0));
  g_assert_cmpint (g_settings_get_int (settings, "message-corners"), ==, 0);
  g_settings_reset (settings, "message-corners");
}

static void
test_sizes (void)
{
  /* Telegram's sizes as factors of 16, and back */
  g_assert_cmpfloat (vg_text_size_scale (VG_TEXT_SIZE_DEFAULT), ==, 1.0);
  g_assert_cmpfloat (vg_text_size_scale (12), ==, 0.75);
  g_assert_cmpfloat (vg_text_size_scale (30), ==, 1.875);
  for (int size = VG_TEXT_SIZE_MIN; size <= VG_TEXT_SIZE_MAX; size++)
    g_assert_cmpint (vg_text_size_from_scale (vg_text_size_scale (size)), ==, size);
  /* held to the range */
  g_assert_cmpfloat (vg_text_size_scale (99), ==, 1.875);
  g_assert_cmpfloat (vg_text_size_scale (1), ==, 0.75);
  g_assert_cmpint (vg_text_size_from_scale (0.1), ==, VG_TEXT_SIZE_MIN);
  g_assert_cmpint (vg_text_size_from_scale (4.0), ==, VG_TEXT_SIZE_MAX);
  /* the five steps VibeGram had, written before: at the nearest size */
  g_assert_cmpint (vg_text_size_from_scale (0.85), ==, 14);
  g_assert_cmpint (vg_text_size_from_scale (1.15), ==, 18);
  g_assert_cmpint (vg_text_size_from_scale (1.3), ==, 21);
  g_assert_cmpint (vg_text_size_from_scale (1.5), ==, 24);

  /* the message text, 16 sp, at the system's size 1 (16 px) and at its Font size 1.3 (as libvibeos makes it, 19 px
   * here): the factor multiplies what the system made */
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 1.0), 16, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 0.75), 12, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 1.875), 30, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (19, 1.5), 28.5, 1e-9);
  /* a factor outside the range (written by hand) is held to it */
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 4.0), 30, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 0.1), 12, 1e-9);

  /* Telegram's derived sizes: the names and replies 14 at 16, 12 at 13, 22 at 28; a service line 14 up to 16, then
   * the size - 2 */
  g_assert_cmpfloat_with_epsilon (vg_text_size_smaller (16), 14, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_smaller (13), 12, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_smaller (28), 22, 1e-9);
  g_assert_cmpfloat (vg_text_size_action (12), ==, 14);
  g_assert_cmpfloat (vg_text_size_action (16), ==, 14);
  g_assert_cmpfloat (vg_text_size_action (24), ==, 22);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/text-size/key", test_key);
  g_test_add_func ("/text-size/sizes", test_sizes);
  return g_test_run ();
}
