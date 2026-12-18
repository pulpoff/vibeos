/* The app's one window: its pages, one over the other, the snackbar over them, and the connection's comings and
 * goings */
#include "obd-ui.h"

#include <glib/gi18n.h>

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  return vibeos_page_stack_pop (VIBEOS_PAGE_STACK (obd->stack));
}

static ObdState last_state;

static void
on_state (ObdSession *session, gpointer data)
{
  ObdState state = obd_session_get_state (session);

  if (state == OBD_STATE_DISCONNECTED && last_state == OBD_STATE_CONNECTED) {
    const char *why = obd_session_get_status (session);
    obd_save_trip ();
    if (why && *why)
      obd_toast (why);
  }
  last_state = state;
  obd_update_inhibit ();
}

static void
window_free (gpointer data)
{
  if (obd) {
    g_signal_handlers_disconnect_by_data (obd->session, obd);
    obd_session_disconnect (obd->session);
    g_clear_object (&obd->session);
    g_clear_pointer (&obd, g_free);
  }
}

GtkWidget *
obd_window_new (GtkApplication *app)
{
  GtkWidget *window = vibeos_window_new (app);
  GtkWidget *content = gtk_overlay_new ();
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkShortcutAction *action;
  ObdCarSpec spec;

  obd = g_new0 (ObdApp, 1);
  obd->app = app;
  obd->window = window;
  obd->session = obd_session_new ();
  obd->layout = vibeos_layout_get_for_window (GTK_WINDOW (window));
  g_object_set_data_full (G_OBJECT (window), "obd-app", obd, window_free);
  gtk_window_set_title (GTK_WINDOW (window), _("OBD2"));
  gtk_widget_add_css_class (window, "obd-window");

  obd_car_spec (obd_store_car (), &spec);
  obd_session_set_car (obd->session, &spec);
  obd_session_set_trip_always (obd->session, obd_store_get ()->stats_always);
  g_signal_connect (obd->session, "state-changed", G_CALLBACK (on_state), obd);

  obd->stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_backdrop (VIBEOS_PAGE_STACK (obd->stack), VIBEOS_SURFACE);
  gtk_overlay_set_child (GTK_OVERLAY (content), obd->stack);
  obd->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (content), obd->snackbar);
  vibeos_window_set_content (GTK_WINDOW (window), content);

  /* the first run: what it needs, then the home screen */
  if (obd_store_get ()->set_up || g_getenv ("OBD2_SKIP_WELCOME"))
    vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (obd->stack), obd_home_new ());
  else
    vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (obd->stack), obd_welcome_new ());

  action = gtk_callback_action_new (on_back_key, NULL, NULL);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), action));
  gtk_widget_add_controller (window, shortcuts);

  /* for the tests' pictures: OBD2_SHOT_PAGE opens a page, with the Demo connected first */
  if (g_getenv ("OBD2_DEMO"))
    obd_connect (TRUE);
  return window;
}
