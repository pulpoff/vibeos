/* Pictures from the Gallery: see nt-gallery.h. */
#include "nt-gallery.h"

static void
on_picked (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GTask) task = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  g_autoptr(GVariant) results = NULL;
  g_autofree const char **uris = NULL;
  GPtrArray *paths;
  guint32 response;

  if (!reply)
    {
      g_task_return_error (task, g_steal_pointer (&error));
      return;
    }
  paths = g_ptr_array_new_with_free_func (g_free);
  g_variant_get (reply, "(u@a{sv})", &response, &results);
  /* 0: picked; 1 (cancelled) and 2 (ended otherwise) bring nothing */
  if (response == 0 && g_variant_lookup (results, "uris", "^a&s", &uris))
    for (guint i = 0; uris[i]; i++)
      {
        char *path = g_filename_from_uri (uris[i], NULL, NULL);

        /* local files only, which the Gallery's are */
        if (path)
          g_ptr_array_add (paths, path);
      }
  g_task_return_pointer (task, paths, (GDestroyNotify) g_ptr_array_unref);
}

void
nt_gallery_pick (GDBusConnection *bus, gboolean multiple, const char *activation_token, GCancellable *cancellable,
                 GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  static const char *const pictures[] = { "image/*", NULL };
  GVariantBuilder options;

  g_task_set_source_tag (task, nt_gallery_pick);
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&options, "{sv}", "multiple", g_variant_new_boolean (multiple));
  g_variant_builder_add (&options, "{sv}", "mime-types", g_variant_new_strv (pictures, -1));
  if (activation_token && *activation_token)
    g_variant_builder_add (&options, "{sv}", "activation-token", g_variant_new_string (activation_token));
  g_dbus_connection_call (bus, "vibeos.Gallery", "/vibeos/Gallery", "vibeos.Gallery.Picker1", "Pick",
                          g_variant_new ("(a{sv})", &options), G_VARIANT_TYPE ("(ua{sv})"), G_DBUS_CALL_FLAGS_NONE,
                          G_MAXINT, cancellable, on_picked, task);
}

GPtrArray *
nt_gallery_pick_finish (GAsyncResult *result, GError **error)
{
  g_return_val_if_fail (g_task_is_valid (result, NULL), NULL);
  return g_task_propagate_pointer (G_TASK (result), error);
}
