/* The launcher's apps (apps.c's apps_installed) and an entry shown only beside the apps it leads to: LibreOffice's
 * Start Center, which libreoffice-common brings (GNOME's file previewer pulls it in through LibreOfficeKit), is not
 * one of the apps while no LibreOffice app is installed; once Writer is, it is, as the launcher finds it after the
 * app monitor's change (an install from Software while the launcher runs). With Writer installed from Software
 * (sandboxed: its entry under its own id NoDisplay, the one shown vibeos.app.libreoffice-writer.desktop) too, and the
 * Start Center under the sandbox's name is held back alike. In the test's own data home (no system directory). */
#include "apps.h"

#define STARTCENTER "libreoffice-startcenter.desktop"
#define WRITER      "libreoffice-writer.desktop"

static char *
apps_dir (void)
{
  char *dir = g_build_filename (g_get_user_data_dir (), "applications", NULL);

  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  return dir;
}

static void
write_app (const char *id, const char *name, gboolean shown)
{
  g_autofree char *dir = apps_dir ();
  g_autofree char *path = g_build_filename (dir, id, NULL);
  g_autofree char *text = g_strdup_printf ("[Desktop Entry]\nType=Application\nName=%s\nExec=true\nNoDisplay=%s\n", name,
                                           shown ? "false" : "true");

  g_assert_true (g_file_set_contents (path, text, -1, NULL));
}

static void
changed (GAppInfoMonitor *monitor, gpointer data)
{
  *(gboolean *) data = TRUE;
}

/* an app installed while the launcher runs: the entry written, then the main loop run until the monitor says the
 * apps changed (the launcher's apps_changed), at most 10 s */
static void
install_while_running (const char *id, const char *name, gboolean shown)
{
  g_autoptr (GAppInfoMonitor) monitor = g_app_info_monitor_get ();
  gboolean seen = FALSE;
  gint64 until = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
  gulong h = g_signal_connect (monitor, "changed", G_CALLBACK (changed), &seen);

  write_app (id, name, shown);
  while (!seen && g_get_monotonic_time () < until)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (10000);
  g_signal_handler_disconnect (monitor, h);
  g_assert_true (seen);
}

/* libreoffice-common alone: its Start Center and its hidden XSLT entry, and an app of another kind */
static void
write_common (void)
{
  write_app (STARTCENTER, "LibreOffice", TRUE);
  write_app ("libreoffice-xsltfilter.desktop", "XSLT based filters", FALSE);
  write_app ("vibeos.Files.desktop", "Files", TRUE);
}

static void
test_alone_then_writer (void)
{
  g_autoptr (GHashTable) before = NULL;
  g_autoptr (GHashTable) after = NULL;

  write_common ();
  before = apps_installed ();
  g_assert_false (g_hash_table_contains (before, STARTCENTER));
  g_assert_false (g_hash_table_contains (before, "libreoffice-xsltfilter.desktop"));
  g_assert_true (g_hash_table_contains (before, "vibeos.Files.desktop"));

  install_while_running (WRITER, "LibreOffice Writer", TRUE);
  after = apps_installed ();
  g_assert_true (g_hash_table_contains (after, STARTCENTER));
  g_assert_true (g_hash_table_contains (after, WRITER));
  g_assert_true (g_hash_table_contains (after, "vibeos.Files.desktop"));
}

/* any one of LibreOffice's apps will do: Calc alone */
static void
test_calc (void)
{
  g_autoptr (GHashTable) apps = NULL;

  write_common ();
  write_app ("libreoffice-calc.desktop", "LibreOffice Calc", TRUE);
  apps = apps_installed ();
  g_assert_true (g_hash_table_contains (apps, STARTCENTER));
}

/* Writer from Software, sandboxed: its own id NoDisplay, shown as vibeos.app.libreoffice-writer.desktop */
static void
test_sandboxed_writer (void)
{
  g_autoptr (GHashTable) apps = NULL;

  write_common ();
  write_app (WRITER, "LibreOffice Writer", FALSE);
  write_app ("vibeos.app.libreoffice-writer.desktop", "LibreOffice Writer", TRUE);
  apps = apps_installed ();
  g_assert_true (g_hash_table_contains (apps, STARTCENTER));
  g_assert_true (g_hash_table_contains (apps, "vibeos.app.libreoffice-writer.desktop"));
  g_assert_false (g_hash_table_contains (apps, WRITER));
}

/* the Start Center under the sandbox's name, no LibreOffice app: held back as under its own */
static void
test_sandboxed_startcenter (void)
{
  g_autoptr (GHashTable) apps = NULL;

  write_app ("vibeos.app.libreoffice-startcenter.desktop", "LibreOffice", TRUE);
  write_app (STARTCENTER, "LibreOffice", FALSE);
  write_app ("vibeos.Files.desktop", "Files", TRUE);
  apps = apps_installed ();
  g_assert_false (g_hash_table_contains (apps, "vibeos.app.libreoffice-startcenter.desktop"));
  g_assert_false (g_hash_table_contains (apps, STARTCENTER));
  g_assert_true (g_hash_table_contains (apps, "vibeos.Files.desktop"));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/apps/startcenter/alone-then-writer", test_alone_then_writer);
  g_test_add_func ("/apps/startcenter/calc", test_calc);
  g_test_add_func ("/apps/startcenter/sandboxed-writer", test_sandboxed_writer);
  g_test_add_func ("/apps/startcenter/sandboxed-startcenter", test_sandboxed_startcenter);
  return g_test_run ();
}
