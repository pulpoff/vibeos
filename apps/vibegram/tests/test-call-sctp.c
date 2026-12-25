/* The calls' signaling SCTP (src/call/vg-sctp.c): two of ours over a pipe that loses, reorders and repeats packets,
 * started from one end and from both at once; then ours against usrsctp, the SCTP of GStreamer's sctpenc and
 * sctpdec (what webrtcbin's data channels use), when GStreamer has them. Messages of 1 byte to 40 kB, both ways,
 * each delivered once, whole and in order. */
#include "call/vg-sctp.h"

#include <gst/gst.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <string.h>

#define N_MESSAGES 60

/* ---- a pipe between two of ours ---- */

typedef struct _End End;

typedef struct {
  double   loss, dup, reorder;
  GRand   *rand;
  guint    packets;
  guint    refs;
  gboolean closed;             /* the test is over: what is still in flight lands nowhere */
} Pipe;

struct _End {
  const char *name;
  VgSctp     *sctp;
  End        *peer;
  Pipe       *pipe;
  GPtrArray  *got;             /* GBytes, in arrival order */
  gboolean    up;
};

typedef struct {
  Pipe   *pipe;
  End    *to;
  GBytes *packet;
} Flight;

static void
pipe_unref (Pipe *pipe)
{
  if (--pipe->refs)
    return;
  g_rand_free (pipe->rand);
  g_free (pipe);
}

static gboolean
land (gpointer data)
{
  Flight *f = data;
  gsize n = 0;
  const guint8 *p = g_bytes_get_data (f->packet, &n);
  if (!f->pipe->closed)
    vg_sctp_receive (f->to->sctp, p, n);
  pipe_unref (f->pipe);
  g_bytes_unref (f->packet);
  g_free (f);
  return G_SOURCE_REMOVE;
}

static void
fly (End *to, const guint8 *packet, gsize len, guint delay_ms)
{
  Flight *f = g_new0 (Flight, 1);
  f->pipe = to->pipe;
  f->pipe->refs++;
  f->to = to;
  f->packet = g_bytes_new (packet, len);
  g_timeout_add (delay_ms, land, f);
}

static void
on_output (const guint8 *packet, gsize len, gpointer data)
{
  End *self = data;
  Pipe *pipe = self->pipe;
  pipe->packets++;
  if (g_rand_double (pipe->rand) < pipe->loss)
    return;
  guint delay = 5 + (g_rand_double (pipe->rand) < pipe->reorder ? g_rand_int_range (pipe->rand, 10, 120) : 0);
  fly (self->peer, packet, len, delay);
  if (g_rand_double (pipe->rand) < pipe->dup)
    fly (self->peer, packet, len, delay + g_rand_int_range (pipe->rand, 1, 60));
}

static void
on_message (guint16 stream, guint32 ppid, const guint8 *message, gsize len, gpointer data)
{
  End *self = data;
  g_assert_cmpuint (stream, ==, 0);
  g_assert_cmpuint (ppid, ==, 53);
  g_ptr_array_add (self->got, g_bytes_new (message, len));
}

static void
on_state (gboolean up, gpointer data)
{
  End *self = data;
  self->up = up;
}

/* message i: its size and content come from i */
static GBytes *
make_message (guint i, guint salt)
{
  static const gsize sizes[] = { 1, 5, 100, 1100, 1163, 1164, 2400, 5000, 13000, 40000 };
  gsize n = sizes[(i + salt) % G_N_ELEMENTS (sizes)] + i;
  guint8 *d = g_malloc (n);
  for (gsize k = 0; k < n; k++)
    d[k] = (guint8) (k * 31 + i * 7 + salt);
  return g_bytes_new_take (d, n);
}

static gboolean
timeout_fail (gpointer data)
{
  g_error ("%s: timed out", (const char *) data);
  return G_SOURCE_REMOVE;
}

static gboolean
all_in (End *a, End *b)
{
  return a->got->len == N_MESSAGES && b->got->len == N_MESSAGES && !vg_sctp_unacked (a->sctp)
         && !vg_sctp_unacked (b->sctp);
}

static void
check_got (End *e, guint salt)
{
  g_assert_cmpuint (e->got->len, ==, N_MESSAGES);
  for (guint i = 0; i < N_MESSAGES; i++) {
    g_autoptr (GBytes) want = make_message (i, salt);
    g_assert_true (g_bytes_equal (want, e->got->pdata[i]));
  }
}

static void
run_pair (double loss, double dup, double reorder, gboolean both_connect, guint32 seed)
{
  Pipe *pipe = g_new0 (Pipe, 1);
  *pipe = (Pipe) { loss, dup, reorder, g_rand_new_with_seed (seed), 0, 1 };
  End a = { "a", NULL, NULL, pipe, g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref) };
  End b = { "b", NULL, NULL, pipe, g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref) };
  a.peer = &b;
  b.peer = &a;
  VgSctpCallbacks cb = { on_output, on_message, on_state };
  VgSctpOptions oa = { .seed = seed * 2 + 1 }, ob = { .seed = seed * 2 + 2 };
  a.sctp = vg_sctp_new (&oa, &cb, &a);
  b.sctp = vg_sctp_new (&ob, &cb, &b);
  for (guint i = 0; i < N_MESSAGES; i++) {
    g_autoptr (GBytes) m = make_message (i, 1);
    vg_sctp_send (a.sctp, 0, 53, g_bytes_get_data (m, NULL), g_bytes_get_size (m));
    g_autoptr (GBytes) n = make_message (i, 2);
    vg_sctp_send (b.sctp, 0, 53, g_bytes_get_data (n, NULL), g_bytes_get_size (n));
  }
  vg_sctp_connect (a.sctp);
  if (both_connect)
    vg_sctp_connect (b.sctp);
  guint guard = g_timeout_add_seconds (120, timeout_fail, (gpointer) "the pair");
  gint64 start = g_get_monotonic_time ();
  while (!all_in (&a, &b))
    g_main_context_iteration (NULL, TRUE);
  g_source_remove (guard);
  g_assert_true (a.up && b.up);
  check_got (&b, 1);
  check_got (&a, 2);
  g_test_message ("loss %.0f%% dup %.0f%% reorder %.0f%%%s: %u packets, %.1f s", loss * 100, dup * 100, reorder * 100,
                  both_connect ? ", both connect" : "", pipe->packets,
                  (g_get_monotonic_time () - start) / 1e6);
  pipe->closed = TRUE;
  vg_sctp_free (a.sctp);
  vg_sctp_free (b.sctp);
  g_ptr_array_unref (a.got);
  g_ptr_array_unref (b.got);
  pipe_unref (pipe);
}

static void
test_clean (void)
{
  run_pair (0, 0, 0, FALSE, 1);
}

static void
test_both_connect (void)
{
  run_pair (0, 0, 0, TRUE, 2);
}

static void
test_lossy (void)
{
  run_pair (0.2, 0.1, 0.3, FALSE, 3);
}

static void
test_lossy_both (void)
{
  run_pair (0.25, 0.15, 0.4, TRUE, 4);
}

/* ---- against usrsctp ---- */

typedef struct {
  VgSctp     *sctp;
  GstElement *pipe, *in, *data_src;
  GPtrArray  *ours;            /* what ours received */
  GPtrArray  *theirs;          /* what usrsctp received */
  GAsyncQueue *to_ours;        /* GBytes: usrsctp's packets, for the main thread */
  GAsyncQueue *their_q;        /* GBytes: the messages usrsctp received, for the main thread */
  gboolean    up;
  double      loss;            /* packets lost (and as many repeated) each way */
  GRand      *rand;
} Usr;

static GstFlowReturn
on_usr_packet (GstAppSink *sink, gpointer data)
{
  Usr *u = data;
  g_autoptr (GstSample) s = gst_app_sink_pull_sample (sink);
  GstBuffer *b = gst_sample_get_buffer (s);
  GstMapInfo map;
  if (gst_buffer_map (b, &map, GST_MAP_READ)) {
    g_async_queue_push (u->to_ours, g_bytes_new (map.data, map.size));
    gst_buffer_unmap (b, &map);
  }
  g_main_context_wakeup (NULL);
  return GST_FLOW_OK;
}

static GstFlowReturn
on_usr_message (GstAppSink *sink, gpointer data)
{
  Usr *u = data;
  g_autoptr (GstSample) s = gst_app_sink_pull_sample (sink);
  GstBuffer *b = gst_sample_get_buffer (s);
  GstMapInfo map;
  if (gst_buffer_map (b, &map, GST_MAP_READ)) {
    g_async_queue_push (u->their_q, g_bytes_new (map.data, map.size));
    gst_buffer_unmap (b, &map);
  }
  g_main_context_wakeup (NULL);
  return GST_FLOW_OK;
}

static void
on_dec_pad (GstElement *dec, GstPad *pad, gpointer data)
{
  Usr *u = data;
  GstElement *sink = gst_element_factory_make ("appsink", NULL);
  g_object_set (sink, "emit-signals", FALSE, "sync", FALSE, "async", FALSE, NULL);
  GstAppSinkCallbacks cbs = { .new_sample = on_usr_message };
  gst_app_sink_set_callbacks (GST_APP_SINK (sink), &cbs, u, NULL);
  gst_bin_add (GST_BIN (u->pipe), sink);
  gst_element_sync_state_with_parent (sink);
  g_autoptr (GstPad) sp = gst_element_get_static_pad (sink, "sink");
  gst_pad_link (pad, sp);
}

static void
usr_output (const guint8 *packet, gsize len, gpointer data)
{
  Usr *u = data;
  if (g_rand_double (u->rand) < u->loss)
    return;
  gst_app_src_push_buffer (GST_APP_SRC (u->in), gst_buffer_new_memdup (packet, len));
  if (g_rand_double (u->rand) < u->loss)
    gst_app_src_push_buffer (GST_APP_SRC (u->in), gst_buffer_new_memdup (packet, len));
}

static void
usr_message (guint16 stream, guint32 ppid, const guint8 *message, gsize len, gpointer data)
{
  Usr *u = data;
  g_ptr_array_add (u->ours, g_bytes_new (message, len));
}

static void
usr_state (gboolean up, gpointer data)
{
  ((Usr *) data)->up = up;
}

static void
test_usrsctp (gconstpointer data)
{
  if (!gst_element_factory_find ("sctpenc") || !gst_element_factory_find ("sctpdec")) {
    g_test_skip ("GStreamer has no sctpenc/sctpdec");
    return;
  }
  Usr u = { 0 };
  u.loss = *(const double *) data;
  u.rand = g_rand_new_with_seed (5);
  u.ours = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  u.theirs = g_ptr_array_new_with_free_func ((GDestroyNotify) g_bytes_unref);
  u.to_ours = g_async_queue_new_full ((GDestroyNotify) g_bytes_unref);
  u.their_q = g_async_queue_new_full ((GDestroyNotify) g_bytes_unref);
  g_autoptr (GError) error = NULL;
  u.pipe = gst_parse_launch ("appsrc name=in is-live=true format=time do-timestamp=true"
                             " caps=application/x-sctp ! sctpdec name=dec sctp-association-id=7 local-sctp-port=5000"
                             " sctpenc name=enc sctp-association-id=7 remote-sctp-port=5000 ! appsink name=out sync=false"
                             " appsrc name=data is-live=true format=time do-timestamp=true caps=\"application/data,ordered=(boolean)true,ppid=(uint)53\"",
                             &error);
  g_assert_no_error (error);
  u.in = gst_bin_get_by_name (GST_BIN (u.pipe), "in");
  u.data_src = gst_bin_get_by_name (GST_BIN (u.pipe), "data");
  g_autoptr (GstElement) out = gst_bin_get_by_name (GST_BIN (u.pipe), "out");
  GstAppSinkCallbacks cbs = { .new_sample = on_usr_packet };
  gst_app_sink_set_callbacks (GST_APP_SINK (out), &cbs, &u, NULL);
  g_autoptr (GstElement) dec = gst_bin_get_by_name (GST_BIN (u.pipe), "dec");
  g_signal_connect (dec, "pad-added", G_CALLBACK (on_dec_pad), &u);
  g_autoptr (GstElement) enc = gst_bin_get_by_name (GST_BIN (u.pipe), "enc");
  VgSctpCallbacks cb = { usr_output, usr_message, usr_state };
  u.sctp = vg_sctp_new (NULL, &cb, &u);
  gst_element_set_state (u.pipe, GST_STATE_PLAYING);
  vg_sctp_connect (u.sctp);         /* both ends start: usrsctp connects as well */
  for (guint i = 0; i < N_MESSAGES; i++) {
    g_autoptr (GBytes) m = make_message (i, 3);
    vg_sctp_send (u.sctp, 0, 53, g_bytes_get_data (m, NULL), g_bytes_get_size (m));
  }
  guint guard = g_timeout_add_seconds (60, timeout_fail, (gpointer) "usrsctp");
  gboolean sent_theirs = FALSE;
  for (;;) {
    GBytes *p;
    while ((p = g_async_queue_try_pop (u.to_ours))) {
      gsize n = 0;
      const guint8 *d = g_bytes_get_data (p, &n);
      if (n && g_rand_double (u.rand) >= u.loss) {
        vg_sctp_receive (u.sctp, d, n);
        if (g_rand_double (u.rand) < u.loss)
          vg_sctp_receive (u.sctp, d, n);
      }
      g_bytes_unref (p);
    }
    if (u.up && !sent_theirs) {
      /* sctpenc takes a stream once its association is up */
      g_autoptr (GstPad) sink0 = gst_element_request_pad_simple (enc, "sink_0");
      if (!sink0) {
        g_main_context_iteration (NULL, FALSE);
        g_usleep (10000);
        continue;
      }
      g_autoptr (GstPad) data_out = gst_element_get_static_pad (u.data_src, "src");
      g_assert_cmpint (gst_pad_link (data_out, sink0), ==, GST_PAD_LINK_OK);
      sent_theirs = TRUE;
      for (guint i = 0; i < N_MESSAGES; i++) {
        g_autoptr (GBytes) m = make_message (i, 4);
        gst_app_src_push_buffer (GST_APP_SRC (u.data_src), gst_buffer_new_wrapped_bytes (m));
      }
    }
    while ((p = g_async_queue_try_pop (u.their_q)))
      g_ptr_array_add (u.theirs, p);
    gboolean done = u.ours->len == N_MESSAGES && u.theirs->len == N_MESSAGES && !vg_sctp_unacked (u.sctp);
    if (done)
      break;
    g_main_context_iteration (NULL, TRUE);
  }
  g_source_remove (guard);
  for (guint i = 0; i < N_MESSAGES; i++) {
    g_autoptr (GBytes) want = make_message (i, 3);
    g_assert_true (g_bytes_equal (want, u.theirs->pdata[i]));
    g_autoptr (GBytes) want2 = make_message (i, 4);
    g_assert_true (g_bytes_equal (want2, u.ours->pdata[i]));
  }
  gst_element_set_state (u.pipe, GST_STATE_NULL);
  vg_sctp_free (u.sctp);
  gst_object_unref (u.in);
  gst_object_unref (u.data_src);
  gst_object_unref (u.pipe);
  g_ptr_array_unref (u.ours);
  g_ptr_array_unref (u.theirs);
  g_async_queue_unref (u.to_ours);
  g_async_queue_unref (u.their_q);
  g_rand_free (u.rand);
}

static void
test_crc (void)
{
  /* RFC 3720 B.4: 32 bytes of zeros */
  guint8 zeros[32] = { 0 };
  g_assert_cmphex (vg_sctp_crc32c (zeros, 32), ==, 0x8a9136aa);
  guint8 ones[32];
  memset (ones, 0xff, 32);
  g_assert_cmphex (vg_sctp_crc32c (ones, 32), ==, 0x62a8ab43);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  gst_init (&argc, &argv);
  g_test_add_func ("/sctp/crc32c", test_crc);
  g_test_add_func ("/sctp/clean", test_clean);
  g_test_add_func ("/sctp/both-connect", test_both_connect);
  g_test_add_func ("/sctp/lossy", test_lossy);
  g_test_add_func ("/sctp/lossy-both-connect", test_lossy_both);
  static const double clean = 0, lossy = 0.15;
  g_test_add_data_func ("/sctp/usrsctp", &clean, test_usrsctp);
  g_test_add_data_func ("/sctp/usrsctp-lossy", &lossy, test_usrsctp);
  return g_test_run ();
}
