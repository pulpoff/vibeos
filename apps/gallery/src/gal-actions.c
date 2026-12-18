/* gal-actions (gal-actions.h). */
#include "gal-actions.h"

#include <fcntl.h>
#include <gio/gdesktopappinfo.h>
#include <gio/gunixfdlist.h>
#include <glib/gi18n.h>
#include <unistd.h>
#include <vibeos.h>

#define PORTAL_NAME  "org.freedesktop.portal.Desktop"
#define PORTAL_PATH  "/org/freedesktop/portal/desktop"
#define EMAIL_IFACE  "org.freedesktop.portal.Email"
#define VIDEO_APP    "vibeos.Video.desktop"

static GalToast toast_fn;

static void
toast (GtkWidget *from, const char *text)
{
  if (toast_fn && from)
    toast_fn (from, text);
}

/* ---- Share ----------------------------------------------------------------------------------------------------- */

void
gal_actions_init (GalToast toast)
{
  toast_fn = toast;
}

static void
on_composed (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *window = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), NULL,
                                                                                 result, &error);

  /* (the portal is started by the call; without a backend for the Email interface it has no such method) */
  if (!reply && (g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD)
                 || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_INTERFACE)
                 || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)))
    toast (window, _("Sharing is not available"));
  else if (!reply)
    {
      g_warning ("The Email portal did not take the files: %s", error->message);
      toast (window, _("Could not share"));
    }
  g_object_unref (window);
}

void
gal_share (GtkWidget *parent, GPtrArray *media)
{
  GtkWidget *window = GTK_WIDGET (gtk_widget_get_root (parent));
  g_autoptr(GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_autoptr(GUnixFDList) fds = g_unix_fd_list_new ();
  GVariantBuilder handles, options;

  if (!bus || !window || !media->len)
    return;
  g_variant_builder_init (&handles, G_VARIANT_TYPE ("ah"));
  for (guint i = 0; i < media->len; i++)
    {
      const char *path = ((GalMedia *) media->pdata[i])->path;
      g_autoptr(GError) error = NULL;
      int fd = open (path, O_RDONLY | O_CLOEXEC), handle;

      if (fd < 0)
        {
          g_warning ("Could not open %s to share it", path);
          toast (window, _("Could not share"));
          g_variant_builder_clear (&handles);
          return;
        }
      handle = g_unix_fd_list_append (fds, fd, &error);
      close (fd);
      if (handle < 0)
        {
          g_warning ("Could not pass %s to the portal: %s", path, error->message);
          g_variant_builder_clear (&handles);
          return;
        }
      g_variant_builder_add (&handles, "h", handle);
    }
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&options, "{sv}", "attachment_fds", g_variant_builder_end (&handles));
  g_dbus_connection_call_with_unix_fd_list (bus, PORTAL_NAME, PORTAL_PATH, EMAIL_IFACE, "ComposeEmail",
                                            g_variant_new ("(sa{sv})", "", &options), G_VARIANT_TYPE ("(o)"),
                                            G_DBUS_CALL_FLAGS_NONE, -1, fds, NULL, on_composed,
                                            g_object_ref (window));
}

/* ---- the wallpaper ------------------------------------------------------------------------------------------- */

static GSettings *
settings_if (const char *schema, const char *key)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr(GSettingsSchema) found = source ? g_settings_schema_source_lookup (source, schema, TRUE) : NULL;

  if (!found || (key && !g_settings_schema_has_key (found, key)))
    return NULL;
  return g_settings_new (schema);
}

char *
gal_wallpaper_set (const char *path, GError **error)
{
  g_autofree char *dir = g_build_filename (g_get_user_data_dir (), "backgrounds", NULL);
  g_autofree char *base = g_path_get_basename (path);
  g_autofree char *name = g_strconcat ("gallery-", base, NULL);
  g_autofree char *copy = g_build_filename (dir, name, NULL);
  g_autofree char *uri = NULL;
  g_autoptr(GFile) from = g_file_new_for_path (path);
  g_autoptr(GFile) to = g_file_new_for_path (copy);
  g_autoptr(GSettings) bg = NULL, shell = NULL;

  /* a copy of its own, as GNOME's image viewer makes one: the photo can go, the wallpaper stays */
  if (g_mkdir_with_parents (dir, 0755) != 0
      || !g_file_copy (from, to, G_FILE_COPY_OVERWRITE | G_FILE_COPY_TARGET_DEFAULT_PERMS, NULL, NULL, NULL, error))
    return NULL;
  uri = g_file_get_uri (to);
  bg = settings_if ("org.gnome.desktop.background", "picture-uri");
  if (!bg)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "No org.gnome.desktop.background");
      return NULL;
    }
  /* one picture for both screens, light and dark (Settings' way) */
  g_settings_set_string (bg, "picture-uri", uri);
  {
    g_autoptr(GSettingsSchema) schema = NULL;

    g_object_get (bg, "settings-schema", &schema, NULL);
    if (schema && g_settings_schema_has_key (schema, "picture-uri-dark"))
      g_settings_set_string (bg, "picture-uri-dark", uri);
  }
  /* a picture chosen replaces the moving (parallax) one, which would hide it */
  shell = settings_if ("vibeos.Shell", "wallpaper-parallax");
  if (shell)
    g_settings_set_string (shell, "wallpaper-parallax", "");
  return g_steal_pointer (&copy);
}

typedef struct {
  GtkWidget *window;
  char      *path;
} Ask;

static void
on_wallpaper_response (VibeosDialog *dialog, int response, gpointer data)
{
  Ask *ask = data;
  g_autoptr(GError) error = NULL;

  if (response == VIBEOS_RESPONSE_OK)
    {
      g_autofree char *copy = gal_wallpaper_set (ask->path, &error);

      if (copy)
        toast (ask->window, _("Wallpaper set"));
      else
        {
          g_warning ("Could not set the wallpaper: %s", error->message);
          toast (ask->window, _("Could not set the wallpaper"));
        }
    }
  g_object_unref (ask->window);
  g_free (ask->path);
  g_free (ask);
}

void
gal_wallpaper_ask (GtkWidget *parent, GalMedia *media)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Set as wallpaper"));
  Ask *ask = g_new0 (Ask, 1);

  ask->window = g_object_ref (GTK_WIDGET (gtk_widget_get_root (parent)));
  ask->path = g_strdup (media->path);
  vibeos_dialog_set_message (dialog, _("On the home screen and the lock screen"));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Set"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_wallpaper_response), ask);
  vibeos_dialog_present (dialog, parent);
}

/* ---- videos ---------------------------------------------------------------------------------------------------- */

void
gal_play (GtkWidget *parent, GalMedia *media)
{
  g_autoptr(GAppInfo) app = G_APP_INFO (g_desktop_app_info_new (VIDEO_APP));
  g_autoptr(GFile) file = g_file_new_for_path (media->path);
  g_autoptr(GError) error = NULL;
  g_autoptr(GdkAppLaunchContext) context = NULL;
  GList files = { file, NULL, NULL };

  /* the Video Player, or whatever plays the type here */
  if (!app)
    {
      g_autofree char *type = g_content_type_guess (media->path, NULL, 0, NULL);

      app = type ? g_app_info_get_default_for_type (type, FALSE) : NULL;
    }
  if (!app)
    {
      toast (parent, _("No app here plays this video"));
      return;
    }
  context = gdk_display_get_app_launch_context (gtk_widget_get_display (parent));
  if (!g_app_info_launch (app, &files, G_APP_LAUNCH_CONTEXT (context), &error))
    {
      g_warning ("Could not start %s: %s", g_app_info_get_id (app), error->message);
      toast (parent, _("Could not play the video"));
    }
}
