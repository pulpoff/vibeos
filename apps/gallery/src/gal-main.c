/* vibeos-gallery: the Gallery, VibeOS's photos and videos, after LineageOS's gallery app.
 *
 * Every photo and video in Pictures, Videos and Downloads (and a card's DCIM folder), newest first under their days,
 * and the same by folder as albums; one at a time full screen with the touch a phone's gallery has; Share, Delete
 * (to the Recycle Bin, with Undo), the details with what the camera wrote, and Set as wallpaper.
 *
 * vibeos.Gallery is D-Bus activatable and the system's app for pictures (vibeos-session's gnome-mimeapps.list). A file
 * opened with it (`vibeos-gallery FILE`, or Open over D-Bus from Files or the Camera) shows in the viewer, the other
 * photos of its folder a swipe away; closing the viewer goes back to the app that opened it. Other apps ask it for
 * pictures with vibeos.Gallery.Picker1 (gal-picker.h): a pick window of their own. */
#include "gal-actions.h"
#include "gal-library.h"
#include "gal-picker.h"
#include "gal-window.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <vibeos.h>

#define GAL_APP_ID "vibeos.Gallery"

gint64 gal_started;

/* the app: GtkApplication with the picker on its D-Bus connection */
#define GAL_TYPE_APP (gal_app_get_type ())
G_DECLARE_FINAL_TYPE (GalApp, gal_app, GAL, APP, GtkApplication)

struct _GalApp
{
  GtkApplication parent;
};

G_DEFINE_FINAL_TYPE (GalApp, gal_app, GTK_TYPE_APPLICATION)

static gboolean
gal_app_dbus_register (GApplication *app, GDBusConnection *connection, const char *path, GError **error)
{
  if (!G_APPLICATION_CLASS (gal_app_parent_class)->dbus_register (app, connection, path, error))
    return FALSE;
  return gal_picker_register (GTK_APPLICATION (app), connection, path, error);
}

static void
gal_app_dbus_unregister (GApplication *app, GDBusConnection *connection, const char *path)
{
  gal_picker_unregister ();
  G_APPLICATION_CLASS (gal_app_parent_class)->dbus_unregister (app, connection, path);
}

static void
gal_app_class_init (GalAppClass *klass)
{
  G_APPLICATION_CLASS (klass)->dbus_register = gal_app_dbus_register;
  G_APPLICATION_CLASS (klass)->dbus_unregister = gal_app_dbus_unregister;
}

static void
gal_app_init (GalApp *self)
{
}

static void
toast (GtkWidget *from, const char *text)
{
  GtkRoot *root = gtk_widget_get_root (from);
  GtkWidget *snackbar = root ? g_object_get_data (G_OBJECT (root), "gal-snackbar") : NULL;

  if (snackbar)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
}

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

  /* app.quit: Ctrl+Q, or over D-Bus (org.gtk.Actions) */
  g_action_map_add_action_entries (G_ACTION_MAP (app), actions, G_N_ELEMENTS (actions), app);
  gtk_application_set_accels_for_action (GTK_APPLICATION (app), "app.quit", quit_accels);
  /* the text follows Font size and Bold text; the stylesheet in sp and dp, over libvibeos's */
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Gallery/gallery.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gal_actions_init (toast);
  /* the scan starts at once, while the window is being made */
  gal_library_get_default ();
}

/* the Gallery's window (the most recently used one), never a pick window: that one is another app's */
static GtkWidget *
the_window (GApplication *app, gboolean *made)
{
  for (GList *l = gtk_application_get_windows (GTK_APPLICATION (app)); l; l = l->next)
    if (!gal_window_is_pick (l->data))
      {
        *made = FALSE;
        return l->data;
      }
  *made = TRUE;
  return gal_window_new (GTK_APPLICATION (app));
}

static void
on_activate (GApplication *app, gpointer data)
{
  gboolean made;
  GtkWidget *window = the_window (app, &made);

  gtk_window_present (GTK_WINDOW (window));
}

static void
on_open (GApplication *app, GFile **files, int n_files, const char *hint, gpointer data)
{
  gboolean made;
  GtkWidget *window = the_window (app, &made);

  /* one photo at a time: the last one asked for */
  if (n_files > 0)
    gal_window_open_file (window, files[n_files - 1], made);
  gtk_window_present (GTK_WINDOW (window));
}

int
main (int argc, char **argv)
{
  g_autoptr(GtkApplication) app = NULL;

  gal_started = g_get_monotonic_time ();
  setlocale (LC_ALL, "");
  bindtextdomain ("vibeos-gallery", LOCALEDIR);
  bind_textdomain_codeset ("vibeos-gallery", "UTF-8");
  textdomain ("vibeos-gallery");
  g_set_application_name (_("Gallery"));
  app = g_object_new (GAL_TYPE_APP, "application-id", GAL_APP_ID, "flags", G_APPLICATION_HANDLES_OPEN, NULL);
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "open", G_CALLBACK (on_open), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
