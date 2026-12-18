/* vibeos-obd2: OBD2, a car's diagnostics through an ELM327 adapter.
 *
 * It talks to the adapter over Bluetooth, Bluetooth LE, Wi-Fi or USB (or to the one in software, the Demo), reads
 * the car's standard OBD-II data (SAE J1979) and shows it: a dashboard of gauges, the live data as numbers and
 * charts, the trouble codes (and clears them), the freeze frame, the vehicle's identifiers, the emission readiness
 * monitors and the noncontinuous monitors' tests; it adds up trips and their fuel, times acceleration runs and
 * records the data to CSV files. */
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <locale.h>

#define OBD2_APPLICATION_ID "vibeos.Obd2"

GtkWidget *obd_window_new (GtkApplication *app);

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
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Obd2/obd2.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

static void
on_activate (GApplication *app, gpointer data)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

  if (!window)
    window = GTK_WINDOW (obd_window_new (GTK_APPLICATION (app)));
  gtk_window_present (window);
}

static void
on_shutdown (GApplication *app, gpointer data)
{
  if (obd && obd->session) {
    obd_save_trip ();
    obd_session_disconnect (obd->session);
  }
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain ("vibeos-obd2", LOCALEDIR);
  bind_textdomain_codeset ("vibeos-obd2", "UTF-8");
  textdomain ("vibeos-obd2");
  g_set_application_name (_("OBD2"));
  app = gtk_application_new (OBD2_APPLICATION_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
