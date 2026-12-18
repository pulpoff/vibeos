/* ObdElm: talking to an ELM327-type adapter over any link (a Bluetooth or Wi-Fi socket, a serial port, the Demo):
 * one command at a time, each answered when the adapter's '>' prompt comes.
 *
 * Commands wait in a queue and go one by one: a command sent while the adapter still works on the one before would
 * stop it. One that gets no prompt in its time fails with G_IO_ERROR_TIMED_OUT; a lone CR then stops whatever the
 * adapter is doing, and what it still sends is dropped up to its next prompt, so that the next command's reply is its
 * own. The adapter's NUL bytes (some clones send them) are dropped. When the link closes (its end, a read or write
 * error) every command waiting fails with the reason and "closed" is emitted once. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define OBD_TYPE_ELM (obd_elm_get_type ())
G_DECLARE_FINAL_TYPE (ObdElm, obd_elm, OBD, ELM, GObject)

ObdElm   *obd_elm_new         (GIOStream *stream);
/* sends `command` (without its CR); the reply is everything the adapter sent before its prompt */
void      obd_elm_send        (ObdElm *self, const char *command, guint timeout_ms, GCancellable *cancellable,
                               GAsyncReadyCallback callback, gpointer data);
char     *obd_elm_send_finish (ObdElm *self, GAsyncResult *result, GError **error);
/* closes the link; the commands waiting fail with G_IO_ERROR_CLOSED */
void      obd_elm_close       (ObdElm *self);
gboolean  obd_elm_is_open     (ObdElm *self);
/* how many commands are sent or waiting */
guint     obd_elm_pending     (ObdElm *self);

/* Signals: "closed" (GError *reason, or NULL when closed on purpose), "traffic" (gboolean sent, const char *text):
 * each command as it goes and each reply as it comes, for the adapter's log */

G_END_DECLS
