/* gt-client: the app's line to the daemon (vibeos.Getit.Daemon, gt-daemon.c), which the bus starts on the first call.
 *
 * Calls are asynchronous; a reply comes to `done` with the method's result (the tuple's first value, or NULL for a
 * method without one) or the error. GtClient's signals are the daemon's: "changed" (), "finished" (id, name), "error"
 * (id, message), "metadata" (id), "create-progress" (job, fraction), "create-done" (job, path, magnet, error). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define GT_TYPE_CLIENT (gt_client_get_type ())
G_DECLARE_FINAL_TYPE (GtClient, gt_client, GT, CLIENT, GObject)

typedef void (*GtClientDone) (GVariant *result, const GError *error, gpointer data);

GtClient *gt_client_get_default (void);
/* `params` a tuple (floating is fine) or NULL; `done` may be NULL; `ref` (may be NULL) is a GObject kept alive till
 * the reply and passed on as `data` (when `ref` is given, `data` is ignored) */
void      gt_client_call (const char *method, GVariant *params, GtClientDone done, gpointer data);
void      gt_client_call_for (GObject *ref, const char *method, GVariant *params, GtClientDone done);
/* a short message for an error from the daemon ("No torrent …", "The torrent is in the list already") */
char     *gt_client_error_text (const GError *error);

G_END_DECLS
