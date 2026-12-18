/* Notes: notes, lists, pictures, drawings and recordings, kept on the phone (nt-store.h), with reminders that ring
 * whether or not the app is open (nt-reminders-main.c). */
#include "nt-app.h"
#include "nt-window.h"

#include "dictate-gst.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <vibeos.h>

static NtApp app_state;

NtApp *
nt_app_get (void)
{
  return &app_state;
}

static void
apply_theme (void)
{
  g_autofree char *theme = g_settings_get_string (app_state.settings, NT_KEY_THEME);

  vibeos_theme_set_scheme (vibeos_theme_get_default (),
                           !g_strcmp0 (theme, "light") ? VIBEOS_SCHEME_LIGHT
                           : !g_strcmp0 (theme, "dark") ? VIBEOS_SCHEME_DARK : VIBEOS_SCHEME_SYSTEM);
}

static void
on_theme_changed (GSettings *settings, const char *key, gpointer data)
{
  apply_theme ();
}

/* the Trash's notes go after NT_TRASH_DAYS days: now, and at the next one's time while the app runs */
static guint expire_id;

static void
expire (gpointer data)
{
  gint64 now = g_get_real_time () / G_USEC_PER_SEC, next;

  expire_id = 0;
  nt_store_expire_trash (app_state.store, now);
  next = nt_store_next_expiry (app_state.store);
  if (next > 0)
    expire_id = g_timeout_add_seconds_once ((guint) CLAMP (next - now + 1, 1, 6 * 3600), expire, NULL);
}

static void
on_note_changed (NtStore *store, NtNote *note, gpointer data)
{
  /* a note just put in the Trash: its expiry may be the next one */
  if (note->trashed && !expire_id)
    expire_id = g_timeout_add_seconds_once (60, expire, NULL);
}

static GtkWidget *
window (void)
{
  if (!app_state.window)
    {
      app_state.window = nt_window_new (&app_state);
      g_object_add_weak_pointer (G_OBJECT (app_state.window), (gpointer *) &app_state.window);
    }
  return app_state.window;
}

static void
on_start (gpointer data)
{
  const char *start = g_getenv ("NT_START");

  if (start && app_state.window)
    nt_window_start (app_state.window, start);
}

static void
on_activate (GApplication *application, gpointer data)
{
  gboolean fresh = app_state.window == NULL;

  gtk_window_present (GTK_WINDOW (window ()));
  if (fresh && g_getenv ("NT_START"))
    g_timeout_add_once (300, on_start, NULL);
}

/* ---- actions (the reminders' notifications, the launcher's shortcuts) -------------------------------------------- */

static void
on_open_note (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  NtNote *note = nt_store_lookup (app_state.store, g_variant_get_string (parameter, NULL));

  gtk_window_present (GTK_WINDOW (window ()));
  if (note)
    nt_window_open_note (app_state.window, note);
}

/* the launcher's shortcuts (the desktop file's actions, which D-Bus activation runs as these) */
static void
new_note (NtNewKind kind)
{
  gtk_window_present (GTK_WINDOW (window ()));
  nt_window_new_note (app_state.window, kind);
}

static void
on_new_list (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  new_note (NT_NEW_LIST);
}

static void
on_new_drawing (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  new_note (NT_NEW_DRAWING);
}

static void
on_new_recording (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  new_note (NT_NEW_RECORDING);
}

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  if (app_state.window)
    gtk_window_close (GTK_WINDOW (app_state.window));
}

static const GActionEntry actions[] = {
  { "open-note", on_open_note, "s", NULL, NULL, { 0 } },
  { "new-list", on_new_list, NULL, NULL, NULL, { 0 } },
  { "new-drawing", on_new_drawing, NULL, NULL, NULL, { 0 } },
  { "new-recording", on_new_recording, NULL, NULL, NULL, { 0 } },
  { "quit", on_quit, NULL, NULL, NULL, { 0 } },
};

static void
on_startup (GApplication *application, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = g_getenv ("NT_DIR") ? g_strdup (g_getenv ("NT_DIR")) : nt_store_default_dir ();

  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Notes/notes.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/Notes/icons");
  app_state.settings = g_settings_new (NT_APP_ID);
  g_signal_connect (app_state.settings, "changed::" NT_KEY_THEME, G_CALLBACK (on_theme_changed), NULL);
  apply_theme ();
  app_state.store = nt_store_new (dir, &error);
  if (!app_state.store)
    g_error ("%s: %s", dir, error->message);
  if (nt_store_get_recovered (app_state.store) || nt_store_get_lost (app_state.store))
    g_message ("%u notes recovered from their backups, %u could not be read (kept in %s/damaged)",
               nt_store_get_recovered (app_state.store), nt_store_get_lost (app_state.store), dir);
  nt_store_watch (app_state.store);
  g_signal_connect (app_state.store, "note-changed", G_CALLBACK (on_note_changed), NULL);
  expire (NULL);
  g_action_map_add_action_entries (G_ACTION_MAP (application), actions, G_N_ELEMENTS (actions), NULL);
  {
    const char *quit[] = { "<Control>q", NULL };

    gtk_application_set_accels_for_action (GTK_APPLICATION (application), "app.quit", quit);
  }
  /* GStreamer (the recordings and their player) starts off the main thread */
  dictate_gst_start (NULL, NULL, NULL);
}

static void
on_shutdown (GApplication *application, gpointer data)
{
  if (app_state.store)
    nt_store_flush (app_state.store);
  g_clear_handle_id (&expire_id, g_source_remove);
}

int
main (int argc, char **argv)
{
  g_autoptr(GtkApplication) application = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  g_set_application_name (_ ("Notes"));

  application = gtk_application_new (NT_APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  app_state.app = application;
  g_signal_connect (application, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (application, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (application, "shutdown", G_CALLBACK (on_shutdown), NULL);
  return g_application_run (G_APPLICATION (application), argc, argv);
}
