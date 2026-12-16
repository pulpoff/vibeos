/* @APP_NAME@: a VibeOS app on GTK 4 and libvibeos. */
#include <gtk/gtk.h>
#include <vibeos.h>

/* once, before any window: libvibeos's stylesheet and colours, which follow the system's theme */
static void
on_startup (GApplication *app, gpointer data)
{
  vibeos_init ();
}

static void
on_tap (GtkWidget *button, gpointer data)
{
  static int taps;
  g_autofree char *text = g_strdup_printf ("Tapped %d times", ++taps);

  gtk_label_set_text (GTK_LABEL (data), text);
}

/* the ⋮ menu: the app's own actions, then About, which every VibeOS app has last. Keep the About row with the app's
 * name, its icon (the app id) and a line about the app; add rows above it with vibeos_menu_append () */
static void
on_more (GtkWidget *button, gpointer data)
{
  /* About shows the name, the icon and the VibeOS release by itself; the one section here says in a line what the app
   * is and who made it: keep it short, change the line to fit the app */
  static const VibeosAboutSection credits[] = {
    { "@APP_NAME@", "@APP_NAME@ was made on this phone with Vibe." },
    { NULL }
  };
  static const VibeosAboutInfo about = { .name = "@APP_NAME@", .icon_name = APP_ID, .credits = credits };
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append_about (menu, &about);
  vibeos_menu_present (menu, button);
}

static void
on_activate (GApplication *app, gpointer data)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

  if (!window) {
    /* every screen: the top bar with the app's name and the ⋮ at its end, then the content */
    GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *bar = vibeos_top_bar_new ("@APP_NAME@");
    GtkWidget *more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "vibeos-more-symbolic");
    GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 24);
    GtkWidget *count = gtk_label_new ("Tap the button");
    GtkWidget *button = vibeos_text_button_new ("Tap me");

    gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, "More options", -1);
    g_signal_connect (more, "clicked", G_CALLBACK (on_more), NULL);

    gtk_widget_set_valign (column, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (column, TRUE);
    gtk_box_append (GTK_BOX (column), count);
    gtk_box_append (GTK_BOX (column), button);
    g_signal_connect (button, "clicked", G_CALLBACK (on_tap), count);
    gtk_box_append (GTK_BOX (page), bar);
    gtk_box_append (GTK_BOX (page), column);

    window = GTK_WINDOW (vibeos_window_new (GTK_APPLICATION (app)));
    gtk_window_set_title (window, "@APP_NAME@");
    vibeos_window_set_content (window, page);
  }
  gtk_window_present (window);
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = gtk_application_new (APP_ID, G_APPLICATION_DEFAULT_FLAGS);

  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
