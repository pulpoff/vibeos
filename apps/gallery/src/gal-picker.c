/* vibeos.Gallery.Picker1: see gal-picker.h and data/vibeos.Gallery.Picker1.xml.
 *
 * A Pick is a request: the call, held until the answer, who made it (its unique name, watched so the window closes
 * when the caller goes, and a sandboxed caller's app id), and its pick window. One request per caller at a time. */
/* O_PATH */
#define _GNU_SOURCE
#include "gal-picker.h"

#include "gal-media.h"
#include "gal-window.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gunixfdlist.h>
#include <string.h>
#include <unistd.h>

enum { RESPONSE_PICKED = 0, RESPONSE_CANCELLED = 1, RESPONSE_ENDED = 2 };

/* the options' bounds: a caller cannot make the window or the Gallery's memory what it likes */
#define MAX_TYPES      32
#define MAX_TYPE_LEN   255
#define MAX_TITLE      120
#define MAX_TOKEN_LEN  255

typedef struct {
  GDBusMethodInvocation *invocation;  /* NULL once answered */
  char         *sender;
  char         *handle_token;
  char         *activation_token;
  char         *title;
  char        **types;
  gboolean      multiple;
  char         *app_id;               /* a sandboxed caller's: its pictures go through the document portal */
  gboolean      sandboxed;
  guint         watch;
  GtkWidget    *window;               /* weak */
  GPtrArray    *names;                /* the export's files' names, in the order of their documents */
  gboolean      held;                 /* the Gallery stays while a request is open, a sandboxed caller's export too */
  GCancellable *cancellable;          /* the caller's identity, the export */
} Request;

static GtkApplication *app;
static GDBusConnection *bus;
static guint registration;
static GList *requests;

static void
request_free (Request *req)
{
  if (req->held)
    g_application_release (G_APPLICATION (app));
  requests = g_list_remove (requests, req);
  g_cancellable_cancel (req->cancellable);
  g_clear_object (&req->cancellable);
  if (req->watch)
    g_bus_unwatch_name (req->watch);
  if (req->window)
    {
      g_object_remove_weak_pointer (G_OBJECT (req->window), (gpointer *) &req->window);
      gal_window_abandon_pick (req->window);
    }
  g_free (req->sender);
  g_free (req->handle_token);
  g_free (req->activation_token);
  g_free (req->title);
  g_strfreev (req->types);
  g_free (req->app_id);
  g_clear_pointer (&req->names, g_ptr_array_unref);
  g_free (req);
}

/* the answer, once; the request ends with it */
static void
request_answer (Request *req, guint response, const char *const *uris)
{
  GVariantBuilder results;

  g_variant_builder_init (&results, G_VARIANT_TYPE_VARDICT);
  if (uris)
    g_variant_builder_add (&results, "{sv}", "uris", g_variant_new_strv (uris, -1));
  if (req->invocation)
    g_dbus_method_invocation_return_value (g_steal_pointer (&req->invocation),
                                           g_variant_new ("(u@a{sv})", response, g_variant_builder_end (&results)));
  else
    g_variant_builder_clear (&results);
  request_free (req);
}

static void
request_fail (Request *req, GQuark domain, int code, const char *message)
{
  if (req->invocation)
    g_dbus_method_invocation_return_error_literal (g_steal_pointer (&req->invocation), domain, code, message);
  request_free (req);
}

/* ---- the answer for a sandboxed caller: the document portal ---- */

/* the document portal's flags: the same document for the same file */
enum { DOC_REUSE_EXISTING = 1 << 0 };

static void
on_exported (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), NULL,
                                                                              result, &error);
  g_autoptr(GVariant) extra = NULL, mount = NULL;
  g_autofree const char **ids = NULL;
  g_autoptr(GStrvBuilder) uris = NULL;
  g_auto(GStrv) out = NULL;
  Request *req;

  /* the request ended meanwhile (the caller went, or the Gallery quit): it is gone */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  req = data;
  if (!reply)
    {
      g_warning ("pick: the document portal: %s", error->message);
      request_fail (req, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "The pictures could not be shared with the app");
      return;
    }
  g_variant_get (reply, "(^a&s@a{sv})", &ids, &extra);
  mount = g_variant_lookup_value (extra, "mountpoint", G_VARIANT_TYPE_BYTESTRING);
  uris = g_strv_builder_new ();
  for (guint i = 0; ids && ids[i] && i < req->names->len; i++)
    {
      g_autofree char *dir = mount ? g_strdup (g_variant_get_bytestring (mount))
                                   : g_build_filename (g_get_user_runtime_dir (), "doc", NULL);
      g_autofree char *path = g_build_filename (dir, ids[i], req->names->pdata[i], NULL);

      g_strv_builder_take (uris, g_filename_to_uri (path, NULL, NULL));
    }
  out = g_strv_builder_end (uris);
  if (!out[0])
    {
      request_fail (req, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "The pictures could not be shared with the app");
      return;
    }
  request_answer (req, RESPONSE_PICKED, (const char *const *) out);
}

static void
export (Request *req, GPtrArray *picked)
{
  g_autoptr(GUnixFDList) fds = g_unix_fd_list_new ();
  GVariantBuilder handles;
  static const char *const read_only[] = { "read", NULL };

  req->names = g_ptr_array_new_with_free_func (g_free);
  g_variant_builder_init (&handles, G_VARIANT_TYPE ("ah"));
  for (guint i = 0; i < picked->len; i++)
    {
      const char *path = ((GalMedia *) picked->pdata[i])->path;
      int fd = open (path, O_PATH | O_CLOEXEC), index;

      if (fd < 0)
        {
          g_warning ("pick: %s: %s", path, g_strerror (errno));
          continue;
        }
      index = g_unix_fd_list_append (fds, fd, NULL);
      close (fd);
      if (index < 0)
        continue;
      g_variant_builder_add (&handles, "h", index);
      g_ptr_array_add (req->names, g_path_get_basename (path));
    }
  g_dbus_connection_call_with_unix_fd_list (bus, "org.freedesktop.portal.Documents",
                                            "/org/freedesktop/portal/documents", "org.freedesktop.portal.Documents",
                                            "AddFull",
                                            g_variant_new ("(@ahus^as)", g_variant_builder_end (&handles),
                                                           (guint32) DOC_REUSE_EXISTING, req->app_id, read_only),
                                            G_VARIANT_TYPE ("(asa{sv})"), G_DBUS_CALL_FLAGS_NONE, 30000, fds,
                                            req->cancellable, on_exported, req);
}

/* ---- the pick window ---- */

static void
on_picked (GPtrArray *picked, gpointer data)
{
  Request *req = data;
  g_autoptr(GStrvBuilder) uris = NULL;
  g_auto(GStrv) out = NULL;

  /* the window answers once and closes: the request no longer has it */
  if (req->window)
    {
      g_object_remove_weak_pointer (G_OBJECT (req->window), (gpointer *) &req->window);
      req->window = NULL;
    }
  if (!picked)
    {
      request_answer (req, RESPONSE_CANCELLED, NULL);
      return;
    }
  if (req->sandboxed)
    {
      export (req, picked);
      return;
    }
  uris = g_strv_builder_new ();
  for (guint i = 0; i < picked->len; i++)
    g_strv_builder_take (uris, g_filename_to_uri (((GalMedia *) picked->pdata[i])->path, NULL, NULL));
  out = g_strv_builder_end (uris);
  request_answer (req, RESPONSE_PICKED, (const char *const *) out);
}

static void
on_caller_vanished (GDBusConnection *connection, const char *name, gpointer data)
{
  Request *req = data;

  g_debug ("pick: %s left the bus, its pick is closed", name);
  /* nobody to answer: the window closes, the request ends */
  request_fail (req, G_DBUS_ERROR, G_DBUS_ERROR_FAILED, "The caller has gone");
}

static void
open_window (Request *req)
{
  req->window = gal_window_new_pick (app, req->multiple, (const char *const *) req->types, req->title, on_picked, req);
  g_object_add_weak_pointer (G_OBJECT (req->window), (gpointer *) &req->window);
  if (req->activation_token)
    gtk_window_set_startup_id (GTK_WINDOW (req->window), req->activation_token);
  gtk_window_present (GTK_WINDOW (req->window));
  g_debug ("pick: opened for %s%s%s (%s)", req->sender, req->app_id ? ", " : "", req->app_id ? req->app_id : "",
           req->multiple ? "several" : "one");
}

/* ---- who asks ---- */

/* a sandboxed caller's app id from its /.flatpak-info, as the portals find it; FALSE: not sandboxed. A caller whose
 * root cannot be read is refused. */
static gboolean
sandbox_app_id (guint32 pid, char **app_id, GError **error)
{
  g_autofree char *root = g_strdup_printf ("/proc/%u/root", pid);
  g_autofree char *info_path = g_build_filename (root, ".flatpak-info", NULL);
  g_autoptr(GKeyFile) info = g_key_file_new ();
  g_autoptr(GError) local = NULL;

  *app_id = NULL;
  if (!g_key_file_load_from_file (info, info_path, G_KEY_FILE_NONE, &local))
    {
      /* no /.flatpak-info where its root is readable: an app outside a sandbox */
      if (g_error_matches (local, G_FILE_ERROR, G_FILE_ERROR_NOENT) && access (root, R_OK | X_OK) == 0)
        return FALSE;
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED, "Could not tell which app is asking: %s",
                   local->message);
      return FALSE;
    }
  *app_id = g_key_file_get_string (info, "Application", "name", NULL);
  if (!*app_id || !g_application_id_is_valid (*app_id))
    {
      g_clear_pointer (app_id, g_free);
      g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED, "Could not tell which app is asking");
      return FALSE;
    }
  return TRUE;
}

static void
on_caller_pid (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  Request *req;
  guint32 pid;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  req = data;
  if (!reply)
    {
      request_fail (req, G_DBUS_ERROR, G_DBUS_ERROR_ACCESS_DENIED, "Could not tell which app is asking");
      return;
    }
  g_variant_get (reply, "(u)", &pid);
  req->sandboxed = sandbox_app_id (pid, &req->app_id, &error);
  if (error)
    {
      g_dbus_method_invocation_return_gerror (g_steal_pointer (&req->invocation), error);
      request_free (req);
      return;
    }
  open_window (req);
}

/* ---- the calls ---- */

static Request *
find_request (const char *sender, const char *handle_token)
{
  for (GList *l = requests; l; l = l->next)
    {
      Request *req = l->data;

      if (!g_strcmp0 (req->sender, sender) && (!handle_token || !g_strcmp0 (req->handle_token, handle_token)))
        return req;
    }
  return NULL;
}

/* `key` of `options`, if there, of `type`; FALSE (and InvalidArgs) when it is of another type */
static gboolean
option (GVariant *options, const char *key, const GVariantType *type, GVariant **value, GError **error)
{
  *value = g_variant_lookup_value (options, key, NULL);
  if (*value && !g_variant_is_of_type (*value, type))
    {
      g_clear_pointer (value, g_variant_unref);
      g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "\"%s\" must be of type %s", key,
                   g_variant_type_peek_string (type));
      return FALSE;
    }
  return TRUE;
}

static gboolean
valid_type (const char *type)
{
  size_t n = strlen (type);

  if (!n || n > MAX_TYPE_LEN || !g_utf8_validate (type, -1, NULL))
    return FALSE;
  return !strcmp (type, "*") || (strchr (type, '/') && type[0] != '/' && type[n - 1] != '/');
}

static gboolean
read_options (Request *req, GVariant *options, GError **error)
{
  g_autoptr(GVariant) multiple = NULL, types = NULL, title = NULL, activation = NULL, handle = NULL;

  if (!option (options, "multiple", G_VARIANT_TYPE_BOOLEAN, &multiple, error)
      || !option (options, "mime-types", G_VARIANT_TYPE_STRING_ARRAY, &types, error)
      || !option (options, "title", G_VARIANT_TYPE_STRING, &title, error)
      || !option (options, "activation-token", G_VARIANT_TYPE_STRING, &activation, error)
      || !option (options, "handle_token", G_VARIANT_TYPE_STRING, &handle, error))
    return FALSE;
  req->multiple = multiple && g_variant_get_boolean (multiple);
  if (types)
    {
      req->types = g_variant_dup_strv (types, NULL);
      if (!req->types[0] || g_strv_length (req->types) > MAX_TYPES)
        {
          g_set_error_literal (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS,
                               "\"mime-types\" must have one to 32 types");
          return FALSE;
        }
      for (char **t = req->types; *t; t++)
        if (!valid_type (*t))
          {
            g_set_error (error, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "\"%s\" is not a MIME type", *t);
            return FALSE;
          }
    }
  if (title)
    {
      const char *text = g_variant_get_string (title, NULL);

      /* one line, not too long for the bar */
      if (g_utf8_validate (text, -1, NULL) && *text)
        {
          g_autofree char *line = g_strdelimit (g_strdup (text), "\n\r\t", ' ');

          req->title = g_utf8_strlen (line, -1) > MAX_TITLE ? g_utf8_substring (line, 0, MAX_TITLE)
                                                             : g_steal_pointer (&line);
        }
    }
  if (activation && g_variant_get_size (activation) <= MAX_TOKEN_LEN && *g_variant_get_string (activation, NULL))
    req->activation_token = g_variant_dup_string (activation, NULL);
  if (handle)
    req->handle_token = g_variant_dup_string (handle, NULL);
  return TRUE;
}

static void
pick (GDBusMethodInvocation *invocation, GVariant *options)
{
  const char *sender = g_dbus_method_invocation_get_sender (invocation);
  Request *req;
  g_autoptr(GError) error = NULL;

  req = g_new0 (Request, 1);
  req->sender = g_strdup (sender);
  req->cancellable = g_cancellable_new ();
  /* wrong options, or a second pick: an error, and the Gallery as it was */
  if (!read_options (req, options, &error))
    {
      g_dbus_method_invocation_return_gerror (invocation, error);
      request_free (req);
      return;
    }
  if (find_request (sender, NULL))
    {
      g_dbus_method_invocation_return_error_literal (invocation, G_DBUS_ERROR, G_DBUS_ERROR_LIMITS_EXCEEDED,
                                                     "This app already has a pick open");
      request_free (req);
      return;
    }
  requests = g_list_prepend (requests, req);
  g_application_hold (G_APPLICATION (app));
  req->held = TRUE;
  req->invocation = invocation;
  /* the caller leaves: the window closes */
  req->watch = g_bus_watch_name_on_connection (bus, sender, G_BUS_NAME_WATCHER_FLAGS_NONE, NULL, on_caller_vanished,
                                               req, NULL);
  /* the window opens once the Gallery knows who asks (a sandboxed app gets documents, not paths) */
  g_dbus_connection_call (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                          "GetConnectionUnixProcessID", g_variant_new ("(s)", sender), G_VARIANT_TYPE ("(u)"),
                          G_DBUS_CALL_FLAGS_NONE, 10000, req->cancellable, on_caller_pid, req);
}

static void
on_method_call (GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                const char *method, GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  if (!strcmp (method, "Pick"))
    {
      g_autoptr(GVariant) options = g_variant_get_child_value (parameters, 0);

      pick (invocation, options);
    }
  else if (!strcmp (method, "Cancel"))
    {
      const char *token;
      Request *req;

      g_variant_get (parameters, "(&s)", &token);
      req = *token ? find_request (sender, token) : NULL;
      g_dbus_method_invocation_return_value (invocation, NULL);
      if (req)
        request_answer (req, RESPONSE_ENDED, NULL);
    }
  else
    g_dbus_method_invocation_return_error (invocation, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_METHOD,
                                           "No method %s", method);
}

static const GDBusInterfaceVTable vtable = { on_method_call, NULL, NULL, { 0 } };

gboolean
gal_picker_register (GtkApplication *application, GDBusConnection *connection, const char *path, GError **error)
{
  static GDBusNodeInfo *node;

  if (!node)
    {
      g_autoptr(GBytes) xml = g_resources_lookup_data ("/vibeos/Gallery/vibeos.Gallery.Picker1.xml",
                                                       G_RESOURCE_LOOKUP_FLAGS_NONE, error);

      if (!xml || !(node = g_dbus_node_info_new_for_xml (g_bytes_get_data (xml, NULL), error)))
        return FALSE;
    }
  registration = g_dbus_connection_register_object (connection, path, node->interfaces[0], &vtable, NULL, NULL,
                                                    error);
  if (!registration)
    return FALSE;
  app = application;
  bus = g_object_ref (connection);
  return TRUE;
}

void
gal_picker_unregister (void)
{
  while (requests)
    request_answer (requests->data, RESPONSE_ENDED, NULL);
  if (bus && registration)
    g_dbus_connection_unregister_object (bus, registration);
  registration = 0;
  g_clear_object (&bus);
}
