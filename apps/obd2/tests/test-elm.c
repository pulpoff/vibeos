/* Talking to the adapter: replies matched to their commands, in order, slow adapters, ones that never answer, ones
 * that go away */
#include "obd-elm.h"
#include "obd-link.h"

#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct {
  GMainLoop *loop;
  GPtrArray *replies;    /* char *, or "ERROR: ..." */
  int        expected;
  gboolean   closed;
} Wait;

static void
got (GObject *source, GAsyncResult *result, gpointer data)
{
  Wait *w = data;
  g_autoptr (GError) error = NULL;
  char *text = obd_elm_send_finish (OBD_ELM (source), result, &error);

  g_ptr_array_add (w->replies, text ? text : g_strdup_printf ("ERROR: %d", error->code));
  if ((int) w->replies->len >= w->expected)
    g_main_loop_quit (w->loop);
}

static gboolean
give_up (gpointer data)
{
  g_error ("the test took too long");
  return G_SOURCE_REMOVE;
}

static void
wait_for (Wait *w, int n)
{
  guint t = g_timeout_add_seconds (30, give_up, NULL);
  w->expected = n;
  if ((int) w->replies->len < n)
    g_main_loop_run (w->loop);
  g_source_remove (t);
}

static GIOStream *
pair (int *other)
{
  int fds[2];
  g_autoptr (GSocket) s = NULL;

  g_assert_cmpint (socketpair (AF_UNIX, SOCK_STREAM, 0, fds), ==, 0);
  s = g_socket_new_from_fd (fds[0], NULL);
  *other = fds[1];
  return G_IO_STREAM (g_socket_connection_factory_create_connection (s));
}

static GIOStream *
with_sim (const ObdSimOptions *options)
{
  int other;
  GIOStream *app = pair (&other);
  g_autoptr (GSocket) s = g_socket_new_from_fd (other, NULL);
  g_autoptr (GIOStream) car = G_IO_STREAM (g_socket_connection_factory_create_connection (s));
  obd_sim_serve (obd_sim_new (options), car);
  return app;
}

static void
test_in_order (void)
{
  g_autoptr (GIOStream) stream = with_sim (NULL);
  g_autoptr (ObdElm) elm = obd_elm_new (stream);
  Wait w = { g_main_loop_new (NULL, FALSE), g_ptr_array_new_with_free_func (g_free) };

  obd_elm_send (elm, "ATZ", 3000, NULL, got, &w);
  obd_elm_send (elm, "ATE0", 1000, NULL, got, &w);
  obd_elm_send (elm, "ATI", 1000, NULL, got, &w);
  obd_elm_send (elm, "ATRV", 1000, NULL, got, &w);
  g_assert_cmpuint (obd_elm_pending (elm), ==, 4);
  wait_for (&w, 4);
  g_assert_nonnull (strstr (w.replies->pdata[0], "ELM327"));
  g_assert_nonnull (strstr (w.replies->pdata[1], "OK"));
  g_assert_true (g_str_has_prefix (w.replies->pdata[2], "ELM327"));
  g_assert_true (g_str_has_prefix (w.replies->pdata[3], "14.1V"));
  g_ptr_array_unref (w.replies);
  g_main_loop_unref (w.loop);
}

static void
test_slow (void)
{
  /* each reply takes 1.5 s more than usual: a command given 0.5 s runs out of time, the adapter is stopped, and the
   * next command still gets its own reply */
  g_autoptr (GIOStream) stream = with_sim (&(ObdSimOptions) { .delay_ms = 1500 });
  g_autoptr (ObdElm) elm = obd_elm_new (stream);
  Wait w = { g_main_loop_new (NULL, FALSE), g_ptr_array_new_with_free_func (g_free) };
  g_autofree char *timed_out = g_strdup_printf ("ERROR: %d", G_IO_ERROR_TIMED_OUT);

  obd_elm_send (elm, "ATI", 500, NULL, got, &w);
  obd_elm_send (elm, "ATRV", 4000, NULL, got, &w);
  wait_for (&w, 2);
  g_assert_cmpstr (w.replies->pdata[0], ==, timed_out);
  g_assert_nonnull (strstr (w.replies->pdata[1], "14.1V"));
  g_assert_null (strstr (w.replies->pdata[1], "ELM327"));
  g_ptr_array_unref (w.replies);
  g_main_loop_unref (w.loop);
}

static void
on_closed (ObdElm *elm, GError *reason, Wait *w)
{
  w->closed = TRUE;
}

static void
test_gone (void)
{
  int other;
  g_autoptr (GIOStream) stream = pair (&other);
  g_autoptr (ObdElm) elm = obd_elm_new (stream);
  Wait w = { g_main_loop_new (NULL, FALSE), g_ptr_array_new_with_free_func (g_free) };
  g_autofree char *closed = g_strdup_printf ("ERROR: %d", G_IO_ERROR_CONNECTION_CLOSED);
  char buf[64];

  g_signal_connect (elm, "closed", G_CALLBACK (on_closed), &w);
  /* a peer that drops NULs in and answers in pieces */
  obd_elm_send (elm, "ATI", 2000, NULL, got, &w);
  while (g_main_context_iteration (NULL, FALSE));
  g_assert_cmpint (read (other, buf, sizeof buf), ==, 4);
  g_assert_cmpmem (buf, 4, "ATI\r", 4);
  g_assert_cmpint (write (other, "\0ELM3", 5), ==, 5);
  g_assert_cmpint (write (other, "27 v1.5\r\r>", 10), ==, 10);
  wait_for (&w, 1);
  g_assert_cmpstr (w.replies->pdata[0], ==, "ELM327 v1.5\r\r");
  /* the peer goes away with a command waiting */
  obd_elm_send (elm, "0100", 5000, NULL, got, &w);
  close (other);
  wait_for (&w, 2);
  g_assert_cmpstr (w.replies->pdata[1], ==, closed);
  g_assert_true (w.closed);
  g_assert_false (obd_elm_is_open (elm));
  /* and after */
  obd_elm_send (elm, "0100", 5000, NULL, got, &w);
  wait_for (&w, 3);
  g_assert_true (g_str_has_prefix (w.replies->pdata[2], "ERROR"));
  g_ptr_array_unref (w.replies);
  g_main_loop_unref (w.loop);
}

static void
test_cancel (void)
{
  g_autoptr (GIOStream) stream = with_sim (&(ObdSimOptions) { .delay_ms = 300 });
  g_autoptr (ObdElm) elm = obd_elm_new (stream);
  g_autoptr (GCancellable) cancel = g_cancellable_new ();
  Wait w = { g_main_loop_new (NULL, FALSE), g_ptr_array_new_with_free_func (g_free) };
  g_autofree char *cancelled = g_strdup_printf ("ERROR: %d", G_IO_ERROR_CANCELLED);

  obd_elm_send (elm, "ATI", 2000, NULL, got, &w);
  obd_elm_send (elm, "ATRV", 2000, cancel, got, &w);
  obd_elm_send (elm, "ATDPN", 2000, NULL, got, &w);
  g_cancellable_cancel (cancel);
  wait_for (&w, 3);
  g_assert_nonnull (strstr (w.replies->pdata[0], "ELM327"));     /* the echo before it: on after a reset */
  g_assert_cmpstr (w.replies->pdata[1], ==, cancelled);         /* never sent */
  g_assert_nonnull (strstr (w.replies->pdata[2], "A0"));
  g_ptr_array_unref (w.replies);
  g_main_loop_unref (w.loop);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/elm/in-order", test_in_order);
  g_test_add_func ("/elm/slow", test_slow);
  g_test_add_func ("/elm/gone", test_gone);
  g_test_add_func ("/elm/cancel", test_cancel);
  return g_test_run ();
}
