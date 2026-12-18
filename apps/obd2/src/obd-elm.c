/* Talking to an ELM327-type adapter (obd-elm.h) */
#include "obd-elm.h"

#include <string.h>

#define DRAIN_MS 1500     /* how long to wait for the prompt after stopping a command that ran out of time */

typedef enum {
  IDLE,
  BUSY,                   /* a command sent, its prompt not yet back */
  DRAINING,               /* a command ran out of time: waiting for the prompt its stop brings */
} State;

struct _ObdElm {
  GObject        parent;
  GIOStream     *stream;
  GCancellable  *cancel;          /* the read loop and the writes */
  GQueue         queue;           /* GTask *, waiting */
  GTask         *current;
  State          state;
  GString       *buf;             /* what came since the last prompt */
  guint          timer;
  guint          grace;           /* times the current command's time was stretched: its reply was there to read */
  guint8         chunk[512];
  gboolean       closed;
};

G_DEFINE_FINAL_TYPE (ObdElm, obd_elm, G_TYPE_OBJECT)

enum { SIGNAL_CLOSED, SIGNAL_TRAFFIC, N_SIGNALS };
static guint signals[N_SIGNALS];

typedef struct {
  char  *command;
  guint  timeout;
} Command;

static void
command_free (Command *c)
{
  g_free (c->command);
  g_free (c);
}

static void next (ObdElm *self);
static void read_more (ObdElm *self);

static void
fail_all (ObdElm *self, const GError *error)
{
  GTask *task;

  g_clear_handle_id (&self->timer, g_source_remove);
  if ((task = g_steal_pointer (&self->current))) {
    g_task_return_error (task, g_error_copy (error));
    g_object_unref (task);
  }
  while ((task = g_queue_pop_head (&self->queue))) {
    g_task_return_error (task, g_error_copy (error));
    g_object_unref (task);
  }
  self->state = IDLE;
}

static void
shut (ObdElm *self, const GError *reason)
{
  g_autoptr (GError) closed = NULL;

  if (self->closed)
    return;
  self->closed = TRUE;
  g_cancellable_cancel (self->cancel);
  closed = reason ? g_error_copy (reason) : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CLOSED, "closed");
  g_object_ref (self);
  fail_all (self, closed);
  g_io_stream_close_async (self->stream, G_PRIORITY_DEFAULT, NULL, NULL, NULL);
  g_signal_emit (self, signals[SIGNAL_CLOSED], 0, reason);
  g_object_unref (self);
}

static void
dispose (GObject *object)
{
  ObdElm *self = OBD_ELM (object);

  if (self->stream && !self->closed) {
    self->closed = TRUE;
    g_cancellable_cancel (self->cancel);
    g_autoptr (GError) e = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CLOSED, "closed");
    fail_all (self, e);
    g_io_stream_close (self->stream, NULL, NULL);
  }
  g_clear_handle_id (&self->timer, g_source_remove);
  g_clear_object (&self->stream);
  g_clear_object (&self->cancel);
  G_OBJECT_CLASS (obd_elm_parent_class)->dispose (object);
}

static void
finalize (GObject *object)
{
  ObdElm *self = OBD_ELM (object);
  g_string_free (self->buf, TRUE);
  G_OBJECT_CLASS (obd_elm_parent_class)->finalize (object);
}

static void
obd_elm_class_init (ObdElmClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = dispose;
  G_OBJECT_CLASS (klass)->finalize = finalize;
  signals[SIGNAL_CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 1, G_TYPE_ERROR);
  signals[SIGNAL_TRAFFIC] = g_signal_new ("traffic", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                          NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_STRING);
}

static void
obd_elm_init (ObdElm *self)
{
  self->buf = g_string_new (NULL);
  self->cancel = g_cancellable_new ();
}

ObdElm *
obd_elm_new (GIOStream *stream)
{
  ObdElm *self = g_object_new (OBD_TYPE_ELM, NULL);

  self->stream = g_object_ref (stream);
  read_more (self);
  return self;
}

gboolean
obd_elm_is_open (ObdElm *self)
{
  return !self->closed;
}

guint
obd_elm_pending (ObdElm *self)
{
  return g_queue_get_length (&self->queue) + (self->current != NULL);
}

void
obd_elm_close (ObdElm *self)
{
  shut (self, NULL);
}

/* ---- replies ---- */

static void
finish_current (ObdElm *self, char *text)
{
  GTask *task = g_steal_pointer (&self->current);

  g_clear_handle_id (&self->timer, g_source_remove);
  self->state = IDLE;
  g_debug ("« %s", text);
  g_signal_emit (self, signals[SIGNAL_TRAFFIC], 0, FALSE, text);
  if (!g_task_return_error_if_cancelled (task))
    g_task_return_pointer (task, text, g_free);
  else
    g_free (text);
  g_object_unref (task);
}

/* what came: up to each prompt, a reply (or the rest of a command that ran out of time, dropped) */
static void
take (ObdElm *self, const guint8 *data, gsize n)
{
  char *prompt;

  for (gsize i = 0; i < n; i++)
    if (data[i])
      g_string_append_c (self->buf, (char) data[i]);
  while ((prompt = memchr (self->buf->str, '>', self->buf->len))) {
    gsize at = prompt - self->buf->str;
    char *text = g_strndup (self->buf->str, at);
    g_string_erase (self->buf, 0, at + 1);
    if (self->state == BUSY && self->current) {
      finish_current (self, text);
    } else {
      g_free (text);
      if (self->state == DRAINING) {
        g_clear_handle_id (&self->timer, g_source_remove);
        self->state = IDLE;
      }
    }
  }
  if (self->state == IDLE)
    next (self);
}

static void
on_read (GObject *source, GAsyncResult *result, gpointer data)
{
  ObdElm *self = data;
  g_autoptr (GError) error = NULL;
  gssize n = g_input_stream_read_finish (G_INPUT_STREAM (source), result, &error);

  if (n < 0 && g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_object_unref (self);
    return;
  }
  if (n <= 0) {
    if (!error)
      error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED, "the adapter closed the connection");
    shut (self, error);
    g_object_unref (self);
    return;
  }
  take (self, self->chunk, n);
  if (!self->closed)
    read_more (self);
  g_object_unref (self);
}

static void
read_more (ObdElm *self)
{
  g_input_stream_read_async (g_io_stream_get_input_stream (self->stream), self->chunk, sizeof self->chunk,
                             G_PRIORITY_DEFAULT, self->cancel, on_read, g_object_ref (self));
}

/* ---- commands ---- */

static void
on_written (GObject *source, GAsyncResult *result, gpointer data)
{
  ObdElm *self = data;
  g_autoptr (GError) error = NULL;

  if (!g_output_stream_write_all_finish (G_OUTPUT_STREAM (source), result, NULL, &error)
      && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    shut (self, error);
  g_object_unref (self);
}

static void
write_text (ObdElm *self, const char *text)
{
  /* the stream copies nothing: the bytes have to live until written */
  GBytes *bytes = g_bytes_new (text, strlen (text));
  gsize size;
  const void *d = g_bytes_get_data (bytes, &size);

  g_object_set_data_full (G_OBJECT (self), "obd-elm-writing", bytes, (GDestroyNotify) g_bytes_unref);
  g_output_stream_write_all_async (g_io_stream_get_output_stream (self->stream), d, size, G_PRIORITY_DEFAULT,
                                   self->cancel, on_written, g_object_ref (self));
}

static gboolean
on_drained (gpointer data)
{
  ObdElm *self = data;

  self->timer = 0;
  /* no prompt after the stop either: carry on, whatever comes now is for the next command */
  g_string_truncate (self->buf, 0);
  self->state = IDLE;
  next (self);
  return G_SOURCE_REMOVE;
}

/* the reply has come and waits to be read: the app was too busy to read it in time (a slow phone, a long frame) */
static gboolean
reply_waiting (ObdElm *self)
{
  GInputStream *in = g_io_stream_get_input_stream (self->stream);

  return G_IS_POLLABLE_INPUT_STREAM (in) && g_pollable_input_stream_can_poll (G_POLLABLE_INPUT_STREAM (in))
         && g_pollable_input_stream_is_readable (G_POLLABLE_INPUT_STREAM (in));
}

static gboolean
on_timeout (gpointer data)
{
  ObdElm *self = data;
  GTask *task;

  /* not out of time if it answered: a moment more for the reading, at most a second */
  if (reply_waiting (self) && self->grace < 20) {
    self->grace++;
    self->timer = g_timeout_add (50, on_timeout, self);
    return G_SOURCE_REMOVE;
  }
  task = g_steal_pointer (&self->current);
  self->timer = 0;
  g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, "the adapter did not answer");
  g_object_unref (task);
  /* stop what the adapter is doing, and drop the rest of its reply */
  self->state = DRAINING;
  write_text (self, "\r");
  self->timer = g_timeout_add (DRAIN_MS, on_drained, self);
  return G_SOURCE_REMOVE;
}

static void
next (ObdElm *self)
{
  GTask *task;
  Command *c;
  g_autofree char *line = NULL;

  if (self->closed || self->state != IDLE || self->current)
    return;
  while ((task = g_queue_pop_head (&self->queue))) {
    if (!g_task_return_error_if_cancelled (task))
      break;
    g_object_unref (task);
  }
  if (!task)
    return;
  c = g_task_get_task_data (task);
  self->current = task;
  self->state = BUSY;
  self->grace = 0;
  /* anything left from before is not this command's */
  g_string_truncate (self->buf, 0);
  g_debug ("» %s", c->command);
  g_signal_emit (self, signals[SIGNAL_TRAFFIC], 0, TRUE, c->command);
  line = g_strconcat (c->command, "\r", NULL);
  write_text (self, line);
  self->timer = g_timeout_add (c->timeout, on_timeout, self);
}

void
obd_elm_send (ObdElm *self, const char *command, guint timeout_ms, GCancellable *cancellable,
              GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (self, cancellable, callback, data);
  Command *c = g_new0 (Command, 1);

  c->command = g_strdup (command);
  c->timeout = timeout_ms ? timeout_ms : 5000;
  g_task_set_task_data (task, c, (GDestroyNotify) command_free);
  if (self->closed) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_CLOSED, "the connection is closed");
    g_object_unref (task);
    return;
  }
  g_queue_push_tail (&self->queue, task);
  next (self);
}

char *
obd_elm_send_finish (ObdElm *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}
