/* test-watchdog: the main loop watched (vibe-watchdog.c), only while held (a Vibe window there): not held, it is not
 * watched at all. Held and turning, it is never said to be late; blocked for longer than the period, it is said once,
 * with its thread's state and every thread's, and then how long it stood still once it runs again; released, it is
 * not watched any more, and held again, it is. The messages are taken as they are logged, from the watchdog's own
 * thread. */
#include <string.h>

#include "vibe-watchdog.h"

#define PERIOD_MS 200

static GMutex lock;
static GString *said;

/* GTest's own default handler replaced (g_message () goes to it, not to a writer) */
static void
on_log (const char *domain, GLogLevelFlags level, const char *message, gpointer data)
{
  g_mutex_lock (&lock);
  g_string_append_printf (said, "%s\n", message);
  g_mutex_unlock (&lock);
}

static gboolean
on_over (gpointer data)
{
  g_main_loop_quit (data);
  return G_SOURCE_REMOVE;
}

/* the main loop turned for `ms` */
static void
turn (guint ms)
{
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);

  g_timeout_add (ms, on_over, loop);
  g_main_loop_run (loop);
}

static guint
count (const char *what)
{
  guint n = 0;

  g_mutex_lock (&lock);
  for (const char *at = said->str; (at = strstr (at, what)); at += strlen (what))
    n++;
  g_mutex_unlock (&lock);
  return n;
}

/* blocked for six periods, the watchdog given time to say all it would (the threads, its last line) */
static void
stand_still (void)
{
  guint before = count ("watchdog: the threads: ");

  g_usleep (6 * PERIOD_MS * 1000);
  for (guint waited = 0; count ("watchdog: the threads: ") == before && waited < 3000; waited += 20)
    g_usleep (20 * 1000);
}

static void
test_stall (void)
{
  vibe_watchdog_start (PERIOD_MS);
  /* not held (Vibe with no window): not watched, nothing said */
  turn (2 * PERIOD_MS);
  g_usleep (6 * PERIOD_MS * 1000);
  g_assert_cmpuint (count ("watchdog:"), ==, 0);
  /* held, turning: nothing said */
  vibe_watchdog_hold ();
  turn (8 * PERIOD_MS);
  g_assert_cmpuint (count ("watchdog:"), ==, 0);
  /* standing still for six periods: said once, not each period (its last line, the threads, given its time) */
  stand_still ();
  g_assert_cmpuint (count ("the main loop has not run for"), ==, 1);
  g_assert_cmpuint (count ("watchdog: the threads: "), ==, 1);
  g_assert_cmpuint (count ("; "), >=, 1);
  g_assert_cmpuint (count ("the main loop runs again"), ==, 0);
  /* turning again: said, once */
  turn (4 * PERIOD_MS);
  g_assert_cmpuint (count ("the main loop runs again, after "), ==, 1);
  turn (4 * PERIOD_MS);
  g_assert_cmpuint (count ("the main loop has not run for"), ==, 1);
  g_assert_cmpuint (count ("the main loop runs again"), ==, 1);
  /* released (the window gone): not watched any more */
  vibe_watchdog_release ();
  turn (2 * PERIOD_MS);
  g_usleep (6 * PERIOD_MS * 1000);
  g_assert_cmpuint (count ("the main loop has not run for"), ==, 1);
  /* held again (a new window): watched again, and a stall said again */
  vibe_watchdog_hold ();
  turn (4 * PERIOD_MS);
  g_assert_cmpuint (count ("the main loop has not run for"), ==, 1);
  stand_still ();
  g_assert_cmpuint (count ("the main loop has not run for"), ==, 2);
  turn (4 * PERIOD_MS);
  g_assert_cmpuint (count ("the main loop runs again"), ==, 2);
  vibe_watchdog_release ();
  g_test_message ("%s", said->str);
}

int
main (int argc, char **argv)
{
  said = g_string_new (NULL);
  g_test_init (&argc, &argv, NULL);
  g_log_set_default_handler (on_log, NULL);
  g_test_add_func ("/watchdog/stall", test_stall);
  return g_test_run ();
}
