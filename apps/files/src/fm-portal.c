/* The file chooser backend: see fm-portal.h.
 *
 * The portal calls OpenFile, SaveFile or SaveFiles with a request's object path (the handle), who asks, a title and
 * the options. The reply comes once the user has chosen or cancelled (response 0 and the uris, or 1). While it is
 * open the request has an object of its own at the handle, whose Close the portal calls when the app gives up. */
#include "fm-portal.h"

#include "fm-picker.h"
#include "fm-window.h"

#include <glib/gi18n.h>

#define PORTAL_PATH "/org/freedesktop/portal/desktop"

static const char introspection[] =
  "<node>"
  " <interface name='org.freedesktop.impl.portal.FileChooser'>"
  "  <method name='OpenFile'>"
  "   <arg type='o' name='handle' direction='in'/><arg type='s' name='app_id' direction='in'/>"
  "   <arg type='s' name='parent_window' direction='in'/><arg type='s' name='title' direction='in'/>"
  "   <arg type='a{sv}' name='options' direction='in'/>"
  "   <arg type='u' name='response' direction='out'/><arg type='a{sv}' name='results' direction='out'/>"
  "  </method>"
  "  <method name='SaveFile'>"
  "   <arg type='o' name='handle' direction='in'/><arg type='s' name='app_id' direction='in'/>"
  "   <arg type='s' name='parent_window' direction='in'/><arg type='s' name='title' direction='in'/>"
  "   <arg type='a{sv}' name='options' direction='in'/>"
  "   <arg type='u' name='response' direction='out'/><arg type='a{sv}' name='results' direction='out'/>"
  "  </method>"
  "  <method name='SaveFiles'>"
  "   <arg type='o' name='handle' direction='in'/><arg type='s' name='app_id' direction='in'/>"
  "   <arg type='s' name='parent_window' direction='in'/><arg type='s' name='title' direction='in'/>"
  "   <arg type='a{sv}' name='options' direction='in'/>"
  "   <arg type='u' name='response' direction='out'/><arg type='a{sv}' name='results' direction='out'/>"
  "  </method>"
  " </interface>"
  "</node>";

static const char request_introspection[] =
  "<node>"
  " <interface name='org.freedesktop.impl.portal.Request'>"
  "  <method name='Close'/>"
  " </interface>"
  "</node>";

static GtkApplication *portal_app;
static GSettings *portal_settings;

typedef struct {
  GDBusConnection *connection;
  GDBusMethodInvocation *invocation;
  char *handle;
  guint registration;           /* the Request object at the handle */
  FmPicker *picker;
  FmPickRequest *request;       /* the picker's, for the filter that goes back: alive until the answer */
} Pending;

static void
pending_free (Pending *p)
{
  if (p->registration)
    g_dbus_connection_unregister_object (p->connection, p->registration);
  g_object_unref (p->connection);
  g_free (p->handle);
  g_free (p);
}

/* a file as the portal wants it: a file:// URI of its path where it has one (a share GVfs mounted too), else its URI */
static char *
file_uri (GFile *file)
{
  g_autofree char *path = g_file_get_path (file);

  return path ? g_filename_to_uri (path, NULL, NULL) : g_file_get_uri (file);
}

static void
on_pick_done (GPtrArray *files, int filter, gpointer data)
{
  Pending *p = data;
  GVariantBuilder results, uris;
  FmPickRequest *request = p->request;

  g_variant_builder_init (&results, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_init (&uris, G_VARIANT_TYPE ("as"));
  for (guint i = 0; files && i < files->len; i++)
    {
      g_autofree char *uri = file_uri (files->pdata[i]);

      g_variant_builder_add (&uris, "s", uri);
    }
  if (files)
    {
      g_variant_builder_add (&results, "{sv}", "uris", g_variant_builder_end (&uris));
      /* the filter in use goes back to the app: it knows what it asked for by it */
      if (request && filter >= 0 && (guint) filter < request->filters->len)
        g_variant_builder_add (&results, "{sv}", "current_filter",
                               fm_filter_to_variant (request->filters->pdata[filter]));
    }
  else
    g_variant_builder_clear (&uris);
  g_dbus_method_invocation_return_value (p->invocation, g_variant_new ("(ua{sv})", files ? 0 : 1, &results));
  pending_free (p);
}

/* the portal's Close: the app does not want the answer any more */
static void
on_request_call (GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                 const char *method, GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  Pending *p = data;

  g_dbus_method_invocation_return_value (invocation, NULL);
  if (p->picker)
    fm_picker_cancel (p->picker);
}

static const GDBusInterfaceVTable request_vtable = { .method_call = on_request_call };

/* ---- the options --------------------------------------------------------------------------------------------------- */

/* a path the portal sends as a byte string with its nul */
static char *
bytestring (GVariant *value)
{
  const char *s;

  if (!value || !g_variant_is_of_type (value, G_VARIANT_TYPE_BYTESTRING))
    return NULL;
  s = g_variant_get_bytestring (value);
  return *s ? g_strdup (s) : NULL;
}

static void
read_filters (FmPickRequest *request, GVariant *options)
{
  g_autoptr (GVariant) filters = g_variant_lookup_value (options, "filters", G_VARIANT_TYPE ("a(sa(us))"));
  g_autoptr (GVariant) current = g_variant_lookup_value (options, "current_filter", G_VARIANT_TYPE ("(sa(us))"));
  GVariantIter iter;
  GVariant *item;

  if (filters)
    {
      g_variant_iter_init (&iter, filters);
      while ((item = g_variant_iter_next_value (&iter)))
        {
          FmFilter *filter = fm_filter_from_variant (item);

          if (filter)
            g_ptr_array_add (request->filters, filter);
          g_variant_unref (item);
        }
    }
  if (current)
    {
      FmFilter *wanted = fm_filter_from_variant (current);

      /* the one in use is one of the list, by its name; one the list lacks is added to it */
      for (guint i = 0; wanted && i < request->filters->len; i++)
        if (!g_strcmp0 (((FmFilter *) request->filters->pdata[i])->name, wanted->name))
          request->filter = (int) i;
      if (wanted && request->filter < 0)
        {
          g_ptr_array_add (request->filters, wanted);
          request->filter = (int) request->filters->len - 1;
        }
      else if (wanted)
        fm_filter_free (wanted);
    }
  else if (request->filters->len > 0)
    request->filter = 0;
}

static FmPickRequest *
read_request (FmPickMode mode, GVariant *options)
{
  FmPickRequest *request = fm_pick_request_new (mode);
  g_autoptr (GVariant) folder = g_variant_lookup_value (options, "current_folder", G_VARIANT_TYPE_BYTESTRING);
  g_autoptr (GVariant) file = g_variant_lookup_value (options, "current_file", G_VARIANT_TYPE_BYTESTRING);
  g_autoptr (GVariant) files = g_variant_lookup_value (options, "files", G_VARIANT_TYPE ("aay"));
  gboolean flag = FALSE;

  if (g_variant_lookup (options, "multiple", "b", &flag))
    request->multiple = flag;
  if (g_variant_lookup (options, "directory", "b", &flag) && flag && mode == FM_PICK_OPEN)
    request->mode = FM_PICK_FOLDER;
  g_variant_lookup (options, "accept_label", "s", &request->accept_label);
  g_variant_lookup (options, "current_name", "s", &request->name);
  request->folder = bytestring (folder);
  if (file)
    {
      g_autofree char *path = bytestring (file);

      /* a file to save over: its folder, and its name unless the app gave another */
      if (path)
        {
          if (!request->folder)
            request->folder = g_path_get_dirname (path);
          if (!request->name)
            request->name = g_path_get_basename (path);
        }
    }
  if (files)
    {
      g_autofree const char **names = g_variant_get_bytestring_array (files, NULL);

      request->names = g_ptr_array_new_with_free_func (g_free);
      for (guint i = 0; names && names[i]; i++)
        g_ptr_array_add (request->names, g_path_get_basename (names[i]));
    }
  read_filters (request, options);
  return request;
}

/* ---- the calls ----------------------------------------------------------------------------------------------------- */

static void
on_method_call (GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                const char *method, GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  FmPickMode mode = !g_strcmp0 (method, "OpenFile") ? FM_PICK_OPEN
                    : !g_strcmp0 (method, "SaveFile") ? FM_PICK_SAVE : FM_PICK_SAVE_FILES;
  const char *handle, *app_id, *parent, *title;
  g_autoptr (GVariant) options = NULL;
  g_autoptr (GError) error = NULL;
  FmPickRequest *request;
  GtkWidget *window;
  FmShell *shell;
  Pending *p;
  GDBusNodeInfo *info;

  g_variant_get (parameters, "(&o&s&s&s@a{sv})", &handle, &app_id, &parent, &title, &options);
  p = g_new0 (Pending, 1);
  p->connection = g_object_ref (connection);
  p->invocation = invocation;
  p->handle = g_strdup (handle);
  info = g_dbus_node_info_new_for_xml (request_introspection, NULL);
  p->registration = g_dbus_connection_register_object (connection, handle, info->interfaces[0], &request_vtable, p,
                                                       NULL, &error);
  g_dbus_node_info_unref (info);
  if (!p->registration)
    g_debug ("Request %s: %s", handle, error->message);

  request = read_request (mode, options);
  window = fm_window_new (portal_app, portal_settings);
  shell = g_object_get_data (G_OBJECT (window), "fm-shell");
  p->request = request;
  p->picker = fm_picker_attach (shell, request, on_pick_done, p);
  if (title && *title)
    gtk_window_set_title (GTK_WINDOW (window), title);
  gtk_window_present (GTK_WINDOW (window));
}

static const GDBusInterfaceVTable portal_vtable = { .method_call = on_method_call };

void
fm_portal_init (GtkApplication *app, GSettings *settings)
{
  GDBusConnection *bus = g_application_get_dbus_connection (G_APPLICATION (app));
  GDBusNodeInfo *info;
  g_autoptr (GError) error = NULL;

  portal_app = app;
  portal_settings = settings;
  if (!bus)
    return;
  info = g_dbus_node_info_new_for_xml (introspection, NULL);
  if (!g_dbus_connection_register_object (bus, PORTAL_PATH, info->interfaces[0], &portal_vtable, NULL, NULL, &error))
    g_warning ("file chooser portal: %s", error->message);
  g_dbus_node_info_unref (info);
}
