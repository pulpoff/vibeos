/* What an app needs to run on VibeOS (vibeos-sandbox companions, companions.conf): an install as Software asks for
 * it (sandboxed), against the demo's stand-in PackageKit (depends= is what the package depends on) and the
 * vibeos-sandbox being built (VIBEOS_SANDBOX) with the rules from the source tree (VIBEOS_SANDBOX_COMPANIONS), each
 * case in a process of its own with its own settings (installed=no: nothing installed, whatever the machine has):
 *   - LibreOffice (libreoffice-core): libreoffice-gtk3 in the same transaction, the sheet listing it;
 *   - a Qt 6 app: qt6-wayland;
 *   - a GTK 3 app: nothing besides it;
 *   - a GTK 2 app: refused before anything is installed, in plain words naming GTK 2 and X11;
 *   - an app made with GTK 3 that also links GTK 2: installed;
 *   - a GTK 2 app's .deb file: refused as well, by its control's Depends.
 * Skipped without VIBEOS_SANDBOX (the top-level project not built). */
#include "inst-demo.h"
#include "inst-job.h"

#include <locale.h>
#include <string.h>

typedef struct {
  GMainLoop *loop;
  gboolean   ready_seen;
} Run;

static void
on_changed (InstJob *job, Run *run)
{
  if (inst_job_get_phase (job) == INST_PHASE_READY && !run->ready_seen)
    {
      run->ready_seen = TRUE;
      if (inst_job_can_start (job))
        inst_job_start (job);
      else
        g_main_loop_quit (run->loop);
    }
}

static void
on_finished (InstJob *job, Run *run)
{
  g_main_loop_quit (run->loop);
}

/* an install of `name` as Software asks for it, until it ends or waits at READY for the user */
static InstJob *
run_install (const char *name, Run *run)
{
  InstJob *job = inst_job_new_package (name);

  run->loop = g_main_loop_new (NULL, FALSE);
  inst_job_set_sandbox (job, TRUE);
  g_signal_connect (job, "changed", G_CALLBACK (on_changed), run);
  g_signal_connect (job, "finished", G_CALLBACK (on_finished), run);
  inst_job_prepare (job);
  g_main_loop_run (run->loop);
  g_main_loop_unref (run->loop);
  return job;
}

static gboolean
also_installs (InstJob *job, const char *name)
{
  GPtrArray *also = inst_job_get_plan (job)->also_install;

  return g_ptr_array_find_with_equal_func (also, name, g_str_equal, NULL);
}

static gboolean
in_subprocess (const char *path, const char *demo)
{
  g_auto (GStrv) envp = NULL;

  if (!g_getenv ("VIBEOS_SANDBOX"))
    {
      g_test_skip ("no VIBEOS_SANDBOX: the vibeos-sandbox being built");
      return TRUE;
    }
  envp = g_environ_setenv (g_get_environ (), "VIBEOS_INSTALLER_DEMO", demo, TRUE);
  g_test_trap_subprocess_with_envp (path, (const char *const *) envp, 60 * G_USEC_PER_SEC,
                                    G_TEST_SUBPROCESS_INHERIT_STDERR);
  g_test_trap_assert_passed ();
  return TRUE;
}

static void
test_libreoffice (void)
{
  g_autoptr (InstJob) job = NULL;
  Run run = { 0 };

  if (!g_test_subprocess () && in_subprocess ("/companions/libreoffice", "depends=libreoffice-core+libc6,installed=no,delay=1"))
    return;
  job = run_install ("libreoffice-writer", &run);
  /* asked first (it installs another package), then installed with it */
  g_assert_true (run.ready_seen);
  g_assert_true (also_installs (job, "libreoffice-gtk3"));
  g_assert_cmpstr (inst_job_get_result (job), ==, "done");
}

static void
test_qt6 (void)
{
  g_autoptr (InstJob) job = NULL;
  Run run = { 0 };

  if (!g_test_subprocess () && in_subprocess ("/companions/qt6", "depends=libqt6gui6+libqt6core6t64,installed=no,delay=1"))
    return;
  job = run_install ("kcalc", &run);
  g_assert_true (also_installs (job, "qt6-wayland"));
  g_assert_cmpstr (inst_job_get_result (job), ==, "done");
}

static void
test_gtk3 (void)
{
  g_autoptr (InstJob) job = NULL;
  Run run = { 0 };

  if (!g_test_subprocess () && in_subprocess ("/companions/gtk3", "depends=libgtk-3-0t64+libc6,installed=no,delay=1"))
    return;
  job = run_install ("mousepad", &run);
  g_assert_cmpuint (inst_job_get_plan (job)->also_install->len, ==, 0);
  g_assert_cmpstr (inst_job_get_result (job), ==, "done");
}

static void
test_gtk2 (void)
{
  g_autoptr (InstJob) job = NULL;
  Run run = { 0 };

  if (!g_test_subprocess () && in_subprocess ("/companions/gtk2", "depends=libgtk2.0-0t64+libc6,installed=no,delay=1"))
    return;
  job = run_install ("gtk2app", &run);
  g_assert_false (run.ready_seen);
  g_assert_cmpstr (inst_job_get_result (job), ==, "refused");
  g_assert_cmpstr (inst_job_get_title (job), ==, "Can’t run on VibeOS yet");
  /* Software shows the sentence alone */
  g_assert_nonnull (strstr (inst_job_get_text (job), "can’t run on VibeOS yet"));
  g_assert_nonnull (strstr (inst_job_get_text (job), "GTK 2"));
  g_assert_nonnull (strstr (inst_job_get_text (job), "X11"));
}

static void
test_gtk3_and_gtk2 (void)
{
  g_autoptr (InstJob) job = NULL;
  Run run = { 0 };

  if (!g_test_subprocess ()
      && in_subprocess ("/companions/gtk3-and-gtk2", "depends=libgtk-3-0t64+libgtk2.0-0t64,installed=no,delay=1"))
    return;
  job = run_install ("bothapp", &run);
  g_assert_cmpstr (inst_job_get_result (job), ==, "done");
}

/* a .deb file of a GTK 2 app, opened in App Installer: refused the same way, by its control's Depends */
static void
test_gtk2_file (void)
{
  g_autoptr (InstJob) job = NULL;
  g_autofree char *tmp = NULL, *root = NULL, *control = NULL, *path = NULL, *dpkg_deb = NULL;
  g_autoptr (GFile) file = NULL;
  int status = 0;
  Run run = { 0 };

  if (!g_test_subprocess () && in_subprocess ("/companions/gtk2-file", "installed=no,delay=1"))
    return;
  dpkg_deb = g_find_program_in_path ("dpkg-deb");
  if (!dpkg_deb)
    {
      g_test_skip ("no dpkg-deb");
      return;
    }
  tmp = g_dir_make_tmp ("inst-companions-XXXXXX", NULL);
  root = g_build_filename (tmp, "root", "DEBIAN", NULL);
  g_assert_cmpint (g_mkdir_with_parents (root, 0755), ==, 0);
  control = g_build_filename (root, "control", NULL);
  g_assert_true (g_file_set_contents (control, "Package: gtk2app\nVersion: 1.0-1\nArchitecture: all\n"
                                               "Maintainer: Someone <someone@example.org>\n"
                                               "Depends: libgtk2.0-0t64 (>= 2.24), libc6\n"
                                               "Description: An old app\n", -1, NULL));
  path = g_build_filename (tmp, "gtk2app_1.0-1_all.deb", NULL);
  {
    g_autofree char *top = g_path_get_dirname (root);
    const char *argv[] = { dpkg_deb, "--root-owner-group", "-Zgzip", "--build", top, path, NULL };

    g_assert_true (g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL, NULL, NULL, NULL, NULL,
                                 &status, NULL));
    g_assert_true (g_spawn_check_wait_status (status, NULL));
  }
  file = g_file_new_for_path (path);
  job = inst_job_new_file (file);
  run.loop = g_main_loop_new (NULL, FALSE);
  inst_job_set_sandbox (job, TRUE);
  g_signal_connect (job, "changed", G_CALLBACK (on_changed), &run);
  g_signal_connect (job, "finished", G_CALLBACK (on_finished), &run);
  inst_job_prepare (job);
  g_main_loop_run (run.loop);
  g_main_loop_unref (run.loop);
  g_assert_false (run.ready_seen);
  g_assert_cmpstr (inst_job_get_result (job), ==, "refused");
  g_assert_nonnull (strstr (inst_job_get_text (job), "GTK 2"));
}

int
main (int argc, char **argv)
{
  setlocale (LC_ALL, "C");
  g_setenv ("LANGUAGE", "C", TRUE);
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  g_test_add_func ("/companions/libreoffice", test_libreoffice);
  g_test_add_func ("/companions/qt6", test_qt6);
  g_test_add_func ("/companions/gtk3", test_gtk3);
  g_test_add_func ("/companions/gtk2", test_gtk2);
  g_test_add_func ("/companions/gtk3-and-gtk2", test_gtk3_and_gtk2);
  g_test_add_func ("/companions/gtk2-file", test_gtk2_file);
  return g_test_run ();
}
