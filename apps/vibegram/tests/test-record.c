/* Voice and round video messages recorded (vg-recorder.h, vg-record-ui.h, owner decision D9), in the app on a
 * headless weston (run-ui.sh) on the fake backend, the microphone and the camera a tone and a test picture
 * (VIBEGRAM_RECORD_TEST=1):
 *   the waveform: levels as Telegram's 100 samples of 0..31, packed in 5 bits as vg-model.c reads them back;
 *   a private chat's island: the mic in Send's place, the paperclip beside it;
 *   a voice message held and let go: the strip in the field's place while it records, then a voice note sent (Opus
 *   in Ogg, its length, a waveform of 100 samples);
 *   one shorter than a second: nothing sent; one slid away (cancelled): nothing sent;
 *   one locked: Cancel in the strip, then sent from the circle;
 *   a round video, when GStreamer here has an H.264 and an AAC encoder: a video note of 384 sent;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of a voice message and a round video being recorded in DIR. */
#include "vg-app.h"
#include "vg-pages.h"
#include "vg-record-ui.h"
#include "vg-recorder.h"
#include "vg-window.h"

#include <glib/gstdio.h>
#include <gst/gst.h>
#include <string.h>
#include <vibeos.h>

#define PRIVATE_CHAT "2000002"

static GtkWidget *window;
static guint warnings, recordings;

static GLogWriterOutput
log_writer (GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
  const char *message = "";

  for (gsize i = 0; i < n_fields; i++)
    if (g_str_equal (fields[i].key, "MESSAGE") && fields[i].length < 0)
      message = fields[i].value;
  if ((level & G_LOG_LEVEL_WARNING) && gtk_get_minor_version () < 20 && strstr (message, "Unknown @ rule"))
    return G_LOG_WRITER_HANDLED;
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    warnings++;
  /* the recorder's pipeline running: a slow machine's encoders take seconds to start */
  if (g_str_equal (message, "[record] recording"))
    recordings++;
  return g_log_writer_default (level, fields, n_fields, data);
}

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
step (const char *what)
{
  gint64 end = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;

  while (vg_window_step (window, what, NULL, NULL) == 0)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (50);
    }
  pump (150);
}

#define WAIT_FOR(cond, seconds)                                                                                       \
  G_STMT_START {                                                                                                      \
    gint64 wait_end = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;                                           \
    while (!(cond))                                                                                                   \
      {                                                                                                               \
        if (g_get_monotonic_time () > wait_end)                                                                       \
          g_error ("%s:%d: still not so after %d s: %s", __FILE__, __LINE__, (int) (seconds), #cond);              \
        pump (20);                                                                                                    \
      }                                                                                                               \
  } G_STMT_END

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  if (!dir || !*dir)
    return;
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("record-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("record: %s\n", path);
}

/* ---- what the store is told ---- */

static GPtrArray *pending;    /* VgMessage: outgoing ones not sent yet, as they came */

static void
on_new_message (VgStore *store, VgMessage *m, gpointer data)
{
  if (m->outgoing && m->pending)
    g_ptr_array_add (pending, g_object_ref (m));
}

static VgMessage *
last_pending (void)
{
  return pending->len ? pending->pdata[pending->len - 1] : NULL;
}

/* ---- the widgets ---- */

static GtkWidget *
find_class (GtkWidget *widget, const char *name)
{
  if (gtk_widget_has_css_class (widget, name) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_class (child, name);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_type (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_type (child, type);

      if (found)
        return found;
    }
  return NULL;
}

/* ---- the checks ---- */

static void
check_waveform (void)
{
  double levels[250];
  guint8 samples[VG_WAVEFORM_SAMPLES], back[VG_WAVEFORM_SAMPLES];
  g_autoptr (GBytes) packed = NULL;
  const guint8 *data;
  gsize len;

  /* rising levels: the loudest 31, the quietest near 0, in order */
  for (guint i = 0; i < G_N_ELEMENTS (levels); i++)
    levels[i] = (i + 1) / 250.0;
  vg_waveform_from_levels (levels, G_N_ELEMENTS (levels), samples);
  g_assert_cmpuint (samples[VG_WAVEFORM_SAMPLES - 1], ==, 31);
  g_assert_cmpuint (samples[0], <=, 1);
  for (guint i = 1; i < VG_WAVEFORM_SAMPLES; i++)
    g_assert_cmpuint (samples[i], >=, samples[i - 1]);
  /* fewer levels than samples, and none */
  vg_waveform_from_levels (levels, 3, samples);
  g_assert_cmpuint (samples[VG_WAVEFORM_SAMPLES - 1], ==, 31);
  vg_waveform_from_levels (levels, 0, samples);
  g_assert_cmpuint (samples[50], ==, 0);
  /* 100 samples of 5 bits: 63 bytes, read back as vg-model.c reads TDLib's */
  for (guint i = 0; i < VG_WAVEFORM_SAMPLES; i++)
    samples[i] = (i * 7) % 32;
  packed = vg_waveform_pack (samples, VG_WAVEFORM_SAMPLES);
  data = g_bytes_get_data (packed, &len);
  g_assert_cmpuint (len, ==, 63);
  for (guint i = 0; i < VG_WAVEFORM_SAMPLES; i++)
    {
      guint bit = i * 5, byte = bit / 8;
      guint v = data[byte] | (byte + 1 < len ? data[byte + 1] << 8 : 0);

      back[i] = (v >> (bit % 8)) & 31;
    }
  g_assert_cmpmem (samples, sizeof samples, back, sizeof back);
}

static gint64
file_size (const char *path)
{
  GStatBuf st;

  return path && g_stat (path, &st) == 0 ? st.st_size : -1;
}

static void
check_voice (void)
{
  VgMessage *m;
  guint n;
  gint64 started, held;

  /* the island: the mic where Send comes, the paperclip beside it */
  step ("chat:id=" PRIVATE_CHAT);
  WAIT_FOR (find_type (window, VG_TYPE_RECORD_BUTTON), 10);
  g_assert_nonnull (find_class (window, "vg-attach"));
  g_assert_null (find_class (window, "tg-record-strip"));

  /* held two seconds or more (the picture takes its time on a slow machine) and let go: sent, as long as it was held */
  n = pending->len;
  started = g_get_monotonic_time ();
  step ("chatpage:record:voice");
  WAIT_FOR (find_class (window, "tg-record-strip"), 5);
  g_assert_nonnull (find_class (window, "tg-record-slide"));
  pump (2000);
  shot ("voice");
  step ("chatpage:record:send");
  held = (g_get_monotonic_time () - started) / G_USEC_PER_SEC;
  g_assert_null (find_class (window, "tg-record-strip"));
  WAIT_FOR (pending->len > n, 15);
  m = last_pending ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_VOICE);
  g_assert_cmpint (m->duration, >=, 2);
  g_assert_cmpint (m->duration, <=, held + 1);
  g_assert_cmpuint (m->n_waveform, ==, VG_WAVEFORM_SAMPLES);
  g_assert_true (g_str_has_suffix (m->file.path, ".ogg"));
  g_assert_cmpint (file_size (m->file.path), >, 1000);

  /* let go at once: too short, nothing sent */
  n = pending->len;
  step ("chatpage:record:voice");
  step ("chatpage:record:send");
  pump (1500);
  g_assert_cmpuint (pending->len, ==, n);

  /* slid away: nothing sent */
  step ("chatpage:record:voice");
  pump (1200);
  step ("chatpage:record:cancel");
  pump (1500);
  g_assert_cmpuint (pending->len, ==, n);
  g_assert_null (find_class (window, "tg-record-strip"));

  /* locked: Cancel in the strip's middle, then sent from the circle */
  step ("chatpage:record:voice");
  pump (1200);
  step ("chatpage:record:lock");
  g_assert_nonnull (find_class (window, "tg-record-cancel"));
  g_assert_null (find_class (window, "tg-record-slide"));
  pump (300);
  step ("chatpage:record:send");
  WAIT_FOR (pending->len > n, 15);
  g_assert_cmpint (last_pending ()->kind, ==, VG_CONTENT_VOICE);
}

static void
check_round (void)
{
  VgMessage *m;
  guint n = pending->len, started = recordings;

  if (!vg_recorder_can (VG_RECORD_ROUND))
    {
      g_print ("record: no H.264 or AAC encoder here: round videos not checked\n");
      return;
    }
  step ("chatpage:record:round");
  WAIT_FOR (find_class (window, "tg-record-strip"), 5);
  /* held 2 s from when the encoders run (an emulator's x264 takes seconds to start) */
  WAIT_FOR (recordings > started, 30);
  pump (2000);
  shot ("round");
  step ("chatpage:record:send");
  WAIT_FOR (pending->len > n, 20);
  m = last_pending ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_VIDEO_NOTE);
  g_assert_cmpint (m->width, ==, VG_RECORD_ROUND_SIZE);
  g_assert_cmpint (m->duration, >=, 1);
  g_assert_true (g_str_has_suffix (m->file.path, ".mp4"));
  g_assert_cmpint (file_size (m->file.path), >, 1000);
}

static void
on_activate (GApplication *app, gpointer data)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  g_log_set_writer_func (log_writer, NULL, NULL);
  g_setenv ("VIBEGRAM_RECORD_TEST", "1", TRUE);
  gtk_init ();
  gst_init (NULL, NULL);
  check_waveform ();
  if (!vg_recorder_can (VG_RECORD_VOICE))
    {
      g_print ("record: skipped: no Opus encoder or level element\n");
      return 77;
    }
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");

  app = gtk_application_new ("vibeos.VibeGramRecordTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  pending = g_ptr_array_new_with_free_func (g_object_unref);
  g_signal_connect (vg_app ()->store, "new-message", G_CALLBACK (on_new_message), NULL);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1000);

  check_voice ();
  check_round ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  g_ptr_array_unref (pending);
  return 0;
}
