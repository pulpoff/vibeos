/* vibeos-info: Info, what the device is made of and how it is doing, live: the SoC (its cores, their clocks and the
 * GPU), the device (its model, screen, memory and storage), the system (VibeOS, Debian, the kernel), the battery,
 * every temperature the kernel reads and the sensors, each on a tab, and a plain-text report of it all to save or
 * share. Its tabs, their order and what they show follow a well-known Android system information app's, made anew
 * from what the kernel and the system's services say (info-tabs.h).
 *
 * `vibeos-info --report` writes the report to standard output instead of opening the window. INFO_ROOT in the
 * environment reads /proc and /sys under another directory (the tests' fixtures, for pictures of a phone taken on a
 * computer). */
#include "info-env.h"
#include "info-prefs.h"
#include "info-sysfs.h"
#include "info-tabs.h"
#include "info-window.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <stdio.h>
#include <vibeos.h>

#define INFO_APP_ID "vibeos.Info"

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer app)
{
  g_application_quit (app);
}

static void
on_startup (GApplication *app, gpointer data)
{
  static const GActionEntry actions[] = { { "quit", on_quit, NULL, NULL, NULL } };
  static const char *const quit_accels[] = { "<Control>q", NULL };

  g_action_map_add_action_entries (G_ACTION_MAP (app), actions, G_N_ELEMENTS (actions), app);
  gtk_application_set_accels_for_action (GTK_APPLICATION (app), "app.quit", quit_accels);
  /* the text follows Font size and Bold text; the stylesheet in sp and dp, over libvibeos's */
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Info/info.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

static void
on_activate (GApplication *app, gpointer data)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

  if (!window)
    window = GTK_WINDOW (info_window_new (GTK_APPLICATION (app)));
  gtk_window_present (window);
}

/* --report: the report on standard output, without a window (and so without OpenGL's names or the system bus) */
static int
on_local_options (GApplication *app, GVariantDict *options, gpointer data)
{
  g_autoptr(InfoState) state = NULL;
  g_autoptr(GDateTime) now = NULL;
  g_autofree char *path = NULL, *report = NULL;
  InfoPrefs prefs;
  InfoEnv env = { 0 };

  if (!g_variant_dict_contains (options, "report"))
    return -1;
  path = info_prefs_path ();
  info_prefs_load (&prefs, path);
  state = info_state_new ();
  info_env_read_versions (&env);
  /* a second sample of /proc/stat for the load */
  g_usleep (G_USEC_PER_SEC / 4);
  info_state_refresh (state, INFO_TAB_SOC);
  now = g_date_time_new_now_local ();
  report = info_report (state, &prefs, &env, now);
  fputs (report, stdout);
  info_env_clear (&env);
  return 0;
}

int
main (int argc, char **argv)
{
  static const GOptionEntry entries[] = {
    { "report", 0, 0, G_OPTION_ARG_NONE, NULL, N_("Write the report to standard output and quit"), NULL },
    { NULL }
  };
  g_autoptr(GtkApplication) app = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  info_root_set (g_getenv ("INFO_ROOT"));
  g_set_application_name (_("Info"));
  app = gtk_application_new (INFO_APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_application_add_main_option_entries (G_APPLICATION (app), entries);
  g_signal_connect (app, "handle-local-options", G_CALLBACK (on_local_options), NULL);
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
