/* test-format: the words Getit puts on its numbers (gt-format.c), in English */
#include "gt-format.h"

#include <glib.h>
#include <locale.h>

/* GLib puts a no-break space between a number and its unit (g_format_size): compared as a space */
static void
check (char *got, const char *want)
{
  g_autoptr (GString) s = g_string_new (got);

  g_string_replace (s, "\u00a0", " ", 0);
  g_assert_cmpstr (s->str, ==, want);
  g_free (got);
}

static void
test_size (void)
{
  check (gt_format_size (0), "0 bytes");
  check (gt_format_size (1000), "1.0 kB");
  check (gt_format_size (1500000), "1.5 MB");
  check (gt_format_speed (2000), "2.0 kB/s");
  check (gt_format_speed (0), "0 B/s");
  check (gt_format_speed (512), "512 B/s");
  check (gt_format_progress (500000, 1000000), "500.0 kB of 1.0 MB");
}

static void
test_eta (void)
{
  check (gt_format_eta (-1), "∞");
  check (gt_format_duration (45), "45 s");
  check (gt_format_duration (12 * 60), "12 min");
  check (gt_format_duration (2 * 3600 + 5 * 60), "2 h 5 min");
  check (gt_format_duration (3 * 86400 + 4 * 3600), "3 d 4 h");
}

static void
test_ratio_percent (void)
{
  check (gt_format_ratio (1.5), "1.50");
  check (gt_format_ratio (-1), "∞");
  /* never a 100 % before the last byte */
  check (gt_format_percent (0.9999), "99%");
  check (gt_format_percent (1.0), "100%");
  check (gt_format_percent (0), "0%");
}

static void
test_limit (void)
{
  check (gt_format_limit (0), "Unlimited");
  check (gt_format_limit (500), "512.0 kB/s");   /* KiB/s, said in kB/s */
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "");
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/format/size", test_size);
  g_test_add_func ("/format/eta", test_eta);
  g_test_add_func ("/format/ratio-percent", test_ratio_percent);
  g_test_add_func ("/format/limit", test_limit);
  return g_test_run ();
}
