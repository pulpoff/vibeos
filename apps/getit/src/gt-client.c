/* gt-client: the app's line to the daemon (gt-client.h). */
#include "gt-client.h"

#include <glib/gi18n.h>
#include <string.h>

#define BUS_NAME    "vibeos.Getit.Daemon"
#define OBJECT_PATH "/vibeos/Getit/Daemon"
#define INTERFACE   "vibeos.Getit.Daemon1"

struct _GtClient {
  GObject          parent;
  GDBusConnection *bus;
  guint            signal_id;
};

G_DEFINE_FINAL_TYPE (GtClient, gt_client, G_TYPE_OBJECT)

enum { CHANGED, FINISHED, ERROR, METADATA, CREATE_PROGRESS, CREATE_DONE, N_SIGNALS };
static guint signals[N_SIGNALS];

static void
on_signal (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *name,
           GVariant *params, gpointer data)
{
  GtClient *self = data;
  const char *a = "", *b = "", *c = "", *d = "";
  double fraction = 0;

  if (g_str_equal (name, "Changed"))
    g_signal_emit (self, signals[CHANGED], 0);
  else if (g_str_equal (name, "Finished") && g_variant_is_of_type (params, G_VARIANT_TYPE ("(ss)")))
    {
      g_variant_get (params, "(&s&s)", &a, &b);
      g_signal_emit (self, signals[FINISHED], 0, a, b);
    }
  else if (g_str_equal (name, "Error") && g_variant_is_of_type (params, G_VARIANT_TYPE ("(ss)")))
    {
      g_variant_get (params, "(&s&s)", &a, &b);
      g_signal_emit (self, signals[ERROR], 0, a, b);
    }
  else if (g_str_equal (name, "Metadata") && g_variant_is_of_type (params, G_VARIANT_TYPE ("(s)")))
    {
      g_variant_get (params, "(&s)", &a);
      g_signal_emit (self, signals[METADATA], 0, a);
    }
  else if (g_str_equal (name, "CreateProgress") && g_variant_is_of_type (params, G_VARIANT_TYPE ("(sd)")))
    {
      g_variant_get (params, "(&sd)", &a, &fraction);
      g_signal_emit (self, signals[CREATE_PROGRESS], 0, a, fraction);
    }
  else if (g_str_equal (name, "CreateDone") && g_variant_is_of_type (params, G_VARIANT_TYPE ("(ssss)")))
    {
      g_variant_get (params, "(&s&s&s&s)", &a, &b, &c, &d);
      g_signal_emit (self, signals[CREATE_DONE], 0, a, b, c, d);
    }
}

static void
gt_client_init (GtClient *self)
{
  g_autoptr (GError) error = NULL;

  self->bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!self->bus)
    {
      g_warning ("no session bus: %s", error->message);
      return;
    }
  self->signal_id = g_dbus_connection_signal_subscribe (self->bus, NULL, INTERFACE, NULL, OBJECT_PATH, NULL,
                                                        G_DBUS_SIGNAL_FLAGS_NONE, on_signal, self, NULL);
}

static void
gt_client_class_init (GtClientClass *klass)
{
  signals[CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 0);
  signals[FINISHED] = g_signal_new ("finished", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_STRING);
  signals[ERROR] = g_signal_new ("error", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                 G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_STRING);
  signals[METADATA] = g_signal_new ("metadata", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[CREATE_PROGRESS] = g_signal_new ("create-progress", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                           NULL, NULL, G_TYPE_NONE, 2, G_TYPE_STRING, G_TYPE_DOUBLE);
  signals[CREATE_DONE] = g_signal_new ("create-done", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                       NULL, G_TYPE_NONE, 4, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING,
                                       G_TYPE_STRING);
}

GtClient *
gt_client_get_default (void)
{
  static GtClient *client;

  if (!client)
    client = g_object_new (GT_TYPE_CLIENT, NULL);
  return client;
}

typedef struct {
  GtClientDone done;
  gpointer     data;
  GObject     *ref;
} Call;

static void
on_reply (GObject *source, GAsyncResult *res, gpointer data)
{
  Call *call = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), res, &error);
  g_autoptr (GVariant) value = NULL;

  if (error)
    g_dbus_error_strip_remote_error (error);
  if (reply && g_variant_n_children (reply) > 0)
    value = g_variant_get_child_value (reply, 0);
  if (call->done)
    call->done (value, error, call->ref ? (gpointer) call->ref : call->data);
  else if (error)
    g_message ("%s", error->message);
  g_clear_object (&call->ref);
  g_free (call);
}

static void
call_full (GObject *ref, const char *method, GVariant *params, GtClientDone done, gpointer data)
{
  GtClient *self = gt_client_get_default ();
  Call *call = g_new0 (Call, 1);

  call->done = done;
  call->data = data;
  call->ref = ref ? g_object_ref (ref) : NULL;
  if (!self->bus)
    {
      g_autoptr (GError) error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, _("Getit's service is not running"));
      if (params)
        g_variant_unref (g_variant_ref_sink (params));
      if (done)
        done (NULL, error, ref ? (gpointer) ref : data);
      g_clear_object (&call->ref);
      g_free (call);
      return;
    }
  /* a creation's hashing or a big magnet's metadata can take a while; nothing else does */
  g_dbus_connection_call (self->bus, BUS_NAME, OBJECT_PATH, INTERFACE, method, params, NULL, G_DBUS_CALL_FLAGS_NONE,
                          60000, NULL, on_reply, call);
}

void
gt_client_call (const char *method, GVariant *params, GtClientDone done, gpointer data)
{
  call_full (NULL, method, params, done, data);
}

void
gt_client_call_for (GObject *ref, const char *method, GVariant *params, GtClientDone done)
{
  call_full (ref, method, params, done, NULL);
}

char *
gt_client_error_text (const GError *error)
{
  if (!error)
    return g_strdup ("");
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_EXISTS) || strstr (error->message, "in the list already"))
    return g_strdup (_("This torrent is in the list already"));
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA) || strstr (error->message, "InvalidData"))
    return g_strdup (_("This is not a torrent file"));
  if (g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)
      || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_NO_REPLY)
      || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_TIMED_OUT))
    return g_strdup (_("Getit's service is not answering"));
  return g_strdup (error->message);
}
