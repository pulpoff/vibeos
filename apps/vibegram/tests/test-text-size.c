/* Settings > Text size: the vibeos.VibeGram key text-scale (its default, its range, kept as written), the steps the
 * page shows for it, and the sizes they make. */
#include "vg-text-size.h"

#include <gio/gio.h>

static void
test_key (void)
{
  g_autoptr (GSettings) settings = g_settings_new ("vibeos.VibeGram");
  g_autoptr (GSettingsSchema) schema = NULL;
  g_autoptr (GSettingsSchemaKey) key = NULL;
  g_autoptr (GVariant) low = g_variant_new_double (0.8), high = g_variant_new_double (1.6);

  g_assert_cmpfloat (g_settings_get_double (settings, "text-scale"), ==, 1.0);
  g_object_get (settings, "settings-schema", &schema, NULL);
  key = g_settings_schema_get_key (schema, "text-scale");
  /* every step fits the key's range, and nothing beyond it does */
  for (guint i = 0; i < VG_TEXT_SIZE_STEPS; i++)
    {
      g_autoptr (GVariant) v = g_variant_new_double (vg_text_size_scale (i));

      g_assert_true (g_settings_schema_key_range_check (key, v));
    }
  g_assert_false (g_settings_schema_key_range_check (key, low));
  g_assert_false (g_settings_schema_key_range_check (key, high));
  /* written, read back as written (it survives a restart in a real backend the same way) */
  g_assert_true (g_settings_set_double (settings, "text-scale", 1.3));
  g_assert_cmpfloat (g_settings_get_double (settings, "text-scale"), ==, 1.3);
  g_settings_reset (settings, "text-scale");
  g_assert_cmpfloat (g_settings_get_double (settings, "text-scale"), ==, 1.0);
}

static void
test_steps (void)
{
  static const double expected[] = { 0.85, 1.0, 1.15, 1.3, 1.5 };

  g_assert_cmpuint (G_N_ELEMENTS (expected), ==, VG_TEXT_SIZE_STEPS);
  for (guint i = 0; i < VG_TEXT_SIZE_STEPS; i++)
    {
      g_assert_cmpfloat_with_epsilon (vg_text_size_scale (i), expected[i], 1e-9);
      g_assert_cmpuint (vg_text_size_step (expected[i]), ==, i);
      g_assert_nonnull (vg_text_size_name (i));
    }
  g_assert_cmpfloat (vg_text_size_scale (VG_TEXT_SIZE_DEFAULT), ==, 1.0);
  g_assert_cmpstr (vg_text_size_name (VG_TEXT_SIZE_DEFAULT), ==, "Default");
  /* a factor between steps is shown at the nearest; one outside the range at its end */
  g_assert_cmpuint (vg_text_size_step (1.2), ==, 2);
  g_assert_cmpuint (vg_text_size_step (1.24), ==, 3);
  g_assert_cmpuint (vg_text_size_step (0.5), ==, 0);
  g_assert_cmpuint (vg_text_size_step (3.0), ==, VG_TEXT_SIZE_STEPS - 1);
  /* a step past the last is the last */
  g_assert_cmpfloat (vg_text_size_scale (99), ==, 1.5);
}

static void
test_sizes (void)
{
  /* the message text, 16 sp, at the system's size 1 (16 px) and at its Font size 1.3 (as libvibeos makes it, 19 px
   * here): the step multiplies what the system made */
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 1.0), 16, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 0.85), 13.6, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 1.5), 24, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (19, 1.5), 28.5, 1e-9);
  /* the time stamp keeps its proportion to the text at every step */
  for (guint i = 0; i < VG_TEXT_SIZE_STEPS; i++)
    g_assert_cmpfloat_with_epsilon (vg_text_size_px (12, vg_text_size_scale (i)) /
                                    vg_text_size_px (16, vg_text_size_scale (i)), 0.75, 1e-9);
  /* a factor outside the steps' range (written by hand) is held to it */
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 4.0), 24, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_text_size_px (16, 0.1), 13.6, 1e-9);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/text-size/key", test_key);
  g_test_add_func ("/text-size/steps", test_steps);
  g_test_add_func ("/text-size/sizes", test_sizes);
  return g_test_run ();
}
