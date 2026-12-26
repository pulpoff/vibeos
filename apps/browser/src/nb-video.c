/* nb-video: web video decodes in software. A phone's V4L2 video decoders (stateful, or stateless from v4l2codecs) rank
 * above FFmpeg's and libvpx's, so WebKit picked them, and their frames failed in WebKit's GL video sink. On the S10e
 * (Exynos MFC, Mali on Panfrost) a frame whose rows are not aligned as Panfrost wants, a 540 px wide video's, is not
 * imported into GL ("WSI pitch not properly aligned"): the video played black, the poster gone. And after a loop or
 * a seek the decoder only ended the stream again, so a looping video stopped at 0. The web processes read
 * GST_PLUGIN_FEATURE_RANK at their start: every V4L2 video decoder in the registry (one per codec and device) goes in
 * as NAME:NONE, ahead of what the environment already says, which then still wins.
 *
 * Listing the decoders takes GStreamer's start, which loads the registry (and with no cache scans every plugin, the
 * V4L2 ones open every /dev/video*) and may wait on a driver for ever. It runs in a child process
 * (`vibeos-browser --probe-decoders`, which prints one decoder per line) with a time limit, while the window comes up.
 * The first web view waits for the answer (nb_tab_ensure_view); a child that does not answer in time is taken as a
 * broken video stack, and the decoders every V4L2 driver registers under their usual names go in as NONE: software
 * decoding is the safe answer, and the worst it costs is a phone's hardware decoder not used.
 *
 * A device whose decoder gives the GL sink frames it can take says so in its device layer: in
 * /usr/share/vibeos-device/video.conf, [Video] web-codecs=h264,hevc (mpv's names, as hwdec-codecs for Video Player).
 * The V4L2 decoders of those codecs keep their rank, and web video of them decodes in hardware; the others go in as
 * NONE still. It is a key of its own, not hwdec-codecs: Video Player copies the frames out (v4l2m2m-copy), the
 * Browser hands them to the GPU as they are, which needs rows Panfrost imports (a multiple of 64 bytes, which the
 * Samsung MFC's are once its kernel pads them) and a decoder that starts again after a loop or a seek, so a device
 * names a codec here only once its kernel does both. With no answer from the child, every V4L2 decoder is NONE, whatever it says. */
#include "nb.h"

#include <gst/gst.h>
#include <string.h>

#define PROBE_TIMEOUT_S 8
#define DEVICE_VIDEO_CONF "/usr/share/vibeos-device/video.conf"

/* what the V4L2 plugins register without a device number (v4l2codecs' stateless ones start v4l2sl) */
static const char *const usual_decoders[] = {
  "v4l2h264dec", "v4l2h265dec", "v4l2h263dec", "v4l2mpeg2dec", "v4l2mpeg4dec", "v4l2vp8dec", "v4l2vp9dec",
  "v4l2av1dec", "v4l2slh264dec", "v4l2slh265dec", "v4l2slmpeg2dec", "v4l2slvp8dec", "v4l2slvp9dec", "v4l2slav1dec",
  NULL,
};

/* mpv's codec names (video.conf's lists) and how the V4L2 plugins' decoder names end for them */
static const struct {
  const char *mpv, *gst;
} codec_names[] = {
  { "h264", "h264dec" }, { "hevc", "h265dec" }, { "vp8", "vp8dec" },         { "vp9", "vp9dec" },
  { "av1", "av1dec" },   { "h263", "h263dec" }, { "mpeg2video", "mpeg2dec" }, { "mpeg4", "mpeg4dec" },
};

static gboolean answered;
static GSubprocess *child;
static guint timeout_id;

gboolean
nb_video_ready (void)
{
  return answered;
}

/* ---- the child's side ---- */

int
nb_video_probe_main (void)
{
  if (!gst_init_check (NULL, NULL, NULL))
    return 1;
  static const char *const plugins[] = { "video4linux2", "v4l2codecs" };
  for (guint i = 0; i < G_N_ELEMENTS (plugins); i++) {
    GList *features = gst_registry_get_feature_list_by_plugin (gst_registry_get (), plugins[i]);
    for (GList *l = features; l; l = l->next)
      if (GST_IS_ELEMENT_FACTORY (l->data) &&
          gst_element_factory_list_is_type (GST_ELEMENT_FACTORY (l->data),
                                            GST_ELEMENT_FACTORY_TYPE_DECODER | GST_ELEMENT_FACTORY_TYPE_MEDIA_VIDEO))
        g_print ("%s\n", gst_plugin_feature_get_name (GST_PLUGIN_FEATURE (l->data)));
    gst_plugin_feature_list_free (features);
  }
  return 0;
}

/* ---- the answer ---- */

/* the codecs the device layer lets web video decode in hardware (video.conf [Video] web-codecs), or NULL */
static GStrv
web_codecs (void)
{
  g_autoptr (GKeyFile) conf = g_key_file_new ();
  if (!g_key_file_load_from_file (conf, DEVICE_VIDEO_CONF, G_KEY_FILE_NONE, NULL))
    return NULL;
  g_autofree char *list = g_key_file_get_string (conf, "Video", "web-codecs", NULL);
  return list && *list ? g_strsplit_set (list, ", ", -1) : NULL;
}

/* a V4L2 decoder (its name, any device number) of one of the codecs */
static gboolean
decoder_of (const char *name, const char *const *codecs)
{
  if (!codecs || !g_str_has_prefix (name, "v4l2"))
    return FALSE;
  for (guint i = 0; codecs[i]; i++)
    for (guint j = 0; j < G_N_ELEMENTS (codec_names); j++)
      if (!strcmp (codecs[i], codec_names[j].mpv) && g_str_has_suffix (name, codec_names[j].gst))
        return TRUE;
  return FALSE;
}

/* the decoders (names) but those of the codecs kept as NAME:NONE, ahead of what the environment already says */
static void
set_ranks (const char *const *names, const char *const *kept)
{
  GString *ranks = g_string_new (NULL);
  for (guint i = 0; names[i]; i++) {
    if (!*names[i])
      continue;
    if (decoder_of (names[i], kept))
      g_message ("web video: %s decodes in hardware (video.conf web-codecs)", names[i]);
    else
      g_string_append_printf (ranks, "%s%s:NONE", ranks->len ? "," : "", names[i]);
  }
  const char *env = g_getenv ("GST_PLUGIN_FEATURE_RANK");
  if (ranks->len && env && *env)
    g_string_append_printf (ranks, ",%s", env);
  if (ranks->len)
    g_setenv ("GST_PLUGIN_FEATURE_RANK", ranks->str, TRUE);
  g_string_free (ranks, TRUE);
}

static void
finish (const char *const *names, const char *const *kept)
{
  if (answered)
    return;
  set_ranks (names, kept);
  answered = TRUE;
  g_clear_handle_id (&timeout_id, g_source_remove);
  nb_app_video_ready ();
}

static gboolean
on_timeout (gpointer data)
{
  timeout_id = 0;
  g_warning ("the video decoder list did not come in %d s: V4L2 decoders off", PROBE_TIMEOUT_S);
  if (child)
    g_subprocess_force_exit (child);
  finish (usual_decoders, NULL);
  return G_SOURCE_REMOVE;
}

static void
on_child_done (GObject *object, GAsyncResult *result, gpointer data)
{
  GSubprocess *p = G_SUBPROCESS (object);
  g_autofree char *out = NULL;
  gboolean ok = g_subprocess_communicate_utf8_finish (p, result, &out, NULL, NULL);

  if (answered) {
    g_clear_object (&child);
    return;
  }
  /* a child that could not start GStreamer, or died, lists nothing, as GStreamer failing to start did before */
  g_auto (GStrv) names = ok && out && g_subprocess_get_if_exited (p) && g_subprocess_get_exit_status (p) == 0
                         ? g_strsplit (out, "\n", -1) : g_new0 (char *, 1);
  g_clear_object (&child);
  g_auto (GStrv) kept = web_codecs ();
  finish ((const char *const *) names, (const char *const *) kept);
}

void
nb_video_stop (void)
{
  /* the app goes before the list came: the child does not outlive it */
  if (child)
    g_subprocess_force_exit (child);
}

void
nb_video_start (void)
{
  g_autoptr (GError) error = NULL;

  child = g_subprocess_new (G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error,
                            "/proc/self/exe", "--probe-decoders", NULL);
  if (!child) {
    g_warning ("cannot list the video decoders: %s", error->message);
    finish (usual_decoders, NULL);
    return;
  }
  timeout_id = g_timeout_add_seconds (PROBE_TIMEOUT_S, on_timeout, NULL);
  g_subprocess_communicate_utf8_async (child, NULL, NULL, on_child_done, NULL);
}
