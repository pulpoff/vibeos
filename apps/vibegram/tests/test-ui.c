/* The app on a headless weston (run-ui.sh) of one size, VIBEGRAM_TEST_NAME's, on the fake backend: the start
 * screen, its ⋮ menu, Settings and About before signing in; signed in with the phone number and the code, then each
 * screen in turn as VIBEGRAM_START would walk to it (vg_window_step): the chat list, a chat, a reply, the archive, the
 * search, the settings, the PIN pad, the theme dark, the ⋮ menu. With VIBEGRAM_FAKE_MEDIA_DIR (run-ui.sh makes the
 * media), the media chat: every photo and video in the viewer (photos of every size, an album, videos streamed as
 * they download, a seek ahead of the download), then its voice messages played one after the other. Each is checked
 * to show without a warning; with VIBEGRAM_TEST_SHOTS=DIR, a picture of each: DIR/NAME-SCREEN.png. */
#include "vg-app.h"
#include "vg-player.h"
#include "vg-viewer.h"
#include "vg-voice.h"
#include "vg-window.h"
#include "vg-tg-wallpaper.h"

#include <string.h>
#include <vibeos.h>

static GtkWidget *window;
static guint warnings;

static GLogWriterOutput
log_writer (GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
  const char *message = "";

  for (gsize i = 0; i < n_fields; i++)
    if (g_str_equal (fields[i].key, "MESSAGE") && fields[i].length < 0)
      message = fields[i].value;
  /* libvibeos's stylesheet has an @media rule GTK reads from 4.20 on: older ones (a desk's) say so, harmlessly */
  if ((level & G_LOG_LEVEL_WARNING) && gtk_get_minor_version () < 20 && strstr (message, "Unknown @ rule"))
    return G_LOG_WRITER_HANDLED;
  /* GDK's note on a video's frames as YUV dmabufs (a hardware decoder's, the desk's VA-API): shown all the same */
  if ((level & G_LOG_LEVEL_WARNING) && strstr (message, "colorstate for YUV dmabufs"))
    return G_LOG_WRITER_HANDLED;
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    warnings++;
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

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  /* the pictures decoded on the workers, and the frames after them */
  pump (900);
  g_assert_cmpuint (warnings, ==, 0);
  if (!dir || !*dir)
    return;
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("%s-%s.png", g_getenv ("VIBEGRAM_TEST_NAME"), screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("ui: %s\n", path);
}

static void
on_activate (GApplication *app, gpointer data)
{
}

/* waits (pumping) until `done`, for at most `seconds` */
#define WAIT_FOR(done, seconds)                                                     \
  G_STMT_START {                                                                    \
    gint64 end_ = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;             \
    while (!(done))                                                                 \
      {                                                                             \
        g_assert_cmpint (g_get_monotonic_time (), <, end_);                         \
        pump (50);                                                                  \
      }                                                                             \
  } G_STMT_END

#define MEDIA_CHAT "-1000000000508"   /* the fake backend's 9th chat, its first channel */

static gboolean
viewer_shown (guint want, int *state)
{
  guint index;
  gboolean shown;
  double position;

  g_assert_true (vg_viewer_get_state (window, &index, &shown, state, &position));
  g_assert_cmpuint (index, ==, want);
  g_assert_cmpint (*state, !=, VG_PLAYER_FAILED);
  /* a photo: its full picture; a video: playing, past its start, or played to its end */
  return *state < 0 ? shown : shown && ((*state == VG_PLAYER_PLAYING && position > 0.3) || *state == VG_PLAYER_ENDED);
}

/* viewer_shown within a minute (a video in software, beside the other tests), or what the viewer is at */
static void
wait_shown (guint want, int *state)
{
  gint64 end = g_get_monotonic_time () + 60 * G_USEC_PER_SEC;

  while (!viewer_shown (want, state))
    {
      if (g_get_monotonic_time () > end)
        {
          guint index;
          gboolean shown;
          double position;

          vg_viewer_get_state (window, &index, &shown, state, &position);
          g_error ("The viewer's item %u is not shown: shown %d, player state %d, position %.2f s", index, shown,
                   *state, position);
        }
      pump (50);
    }
}

/* the long 1080p video (make-samples.sh), streamed from where the walk found it to its end: a download slower than
 * the video waits, then goes on, rather than ending the video where the download was (a demuxer's short read) */
static void
stream_to_end (guint want)
{
  gint64 end = g_get_monotonic_time () + 120 * G_USEC_PER_SEC;
  double furthest = 0;
  guint index;
  gboolean shown;
  int state = -1;
  double position;

  for (;;)
    {
      g_assert_true (vg_viewer_get_state (window, &index, &shown, &state, &position));
      g_assert_cmpuint (index, ==, want);
      g_assert_cmpint (state, !=, VG_PLAYER_FAILED);
      if (state == VG_PLAYER_ENDED)
        break;
      furthest = MAX (furthest, position);
      if (g_get_monotonic_time () > end)
        g_error ("The long video is not at its end after 2 minutes: state %d, at %.2f s", state, position);
      pump (50);
    }
  g_print ("ui: the long video streamed to %.2f s of 20\n", furthest);
  g_assert_cmpfloat (furthest, >, 19);
}

/* the media chat's photos and videos in the viewer, from the newest back to the oldest, and its voice messages */
static void
media (void)
{
  guint index, first;
  int state = -1;
  gint64 chat, message, first_voice;
  double progress;
  const char *dir = g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR");
  g_autofree char *h264 = g_build_filename (dir, "video-h264.mp4", NULL);
  g_autofree char *moov_end = g_build_filename (dir, "video-h264-moov-end.mp4", NULL);
  g_autofree char *long_video = g_build_filename (dir, "video-1080.mp4", NULL);
  /* the long video is the viewer's 9th, after the six photos and the two short H.264 videos; on the phone only */
  gboolean stream_long = g_str_equal (g_getenv ("VIBEGRAM_TEST_NAME"), "phone") &&
                         g_file_test (h264, G_FILE_TEST_EXISTS) && g_file_test (moov_end, G_FILE_TEST_EXISTS) &&
                         g_file_test (long_video, G_FILE_TEST_EXISTS);

  step ("chat:id=" MEDIA_CHAT);
  shot ("media-chat");

  /* the newest photo or video, then each older one swiped to */
  step ("chatpage:media:0");
  g_assert_true (vg_viewer_get_state (window, &first, NULL, NULL, NULL));
  for (index = first;; index--)
    {
      if (stream_long && index == 8)
        stream_to_end (index);
      wait_shown (index, &state);
      /* the samples, oldest first: three photos, an album of three, then the videos (make-samples.sh) */
      if (state >= 0 && index == 6)
        {
          /* the first video: from the start again, then past what is downloaded so far, and on from there */
          step ("viewer:seek:0");
          step ("viewer:play");
          wait_shown (index, &state);
          shot ("viewer-video");
          step ("viewer:seek:3");
          step ("viewer:play");
          wait_shown (index, &state);
        }
      if (index == 1)
        shot ("viewer-photo-large");
      if (index == 2)
        shot ("viewer-photo-tall");
      if (index == 3)
        {
          shot ("viewer-album");
          step ("viewer:zoom");
          pump (400);
          shot ("viewer-zoom");
          step ("viewer:zoom");
        }
      if (index == 0)
        break;
      step ("viewer:prev");
    }
  step ("back");

  /* the voice messages: the older one played, then the next one by itself, then nothing */
  step ("chatpage:voice:2");
  WAIT_FOR (vg_voice_current (vg_app ()->voice, &chat, &first_voice, &progress) == 1 && progress > 0, 30);
  g_assert_cmpint (chat, ==, g_ascii_strtoll (MEDIA_CHAT, NULL, 10));
  shot ("voice");
  WAIT_FOR (vg_voice_current (vg_app ()->voice, NULL, &message, NULL) == 1 && message > first_voice, 30);
  WAIT_FOR (vg_voice_current (vg_app ()->voice, NULL, NULL, NULL) == 0, 30);
  g_assert_null (vg_voice_take_error (vg_app ()->voice, chat));
  /* the song: played in the app, to its end */
  step ("chatpage:voice:0");
  WAIT_FOR (vg_voice_current (vg_app ()->voice, NULL, NULL, &progress) == 1 && progress > 0, 30);
  step ("chatpage:voice:0");
  g_assert_cmpint (vg_voice_current (vg_app ()->voice, NULL, NULL, NULL), ==, 2);
  vg_voice_stop (vg_app ()->voice);
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  gboolean tablet;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  /* the steps run outside the main loop's dispatch, as its owner nonetheless: GStreamer's GTK sink, started from a
   * step, runs on the main thread at once when it is the owner, and would wait for it forever otherwise */
  g_main_context_acquire (g_main_context_default ());
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  app = gtk_application_new ("vibeos.VibeGramTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);
  tablet = gtk_widget_get_width (window) >= 840;

  /* signing in, light first (the system's scheme is VibeOS's dark by default), dark after */
  step ("theme:light");
  step ("login:");
  shot ("login-phone");
  /* before signing in: the ⋮ menu, Settings (with nothing of the account in it) and About */
  step ("loginmenu");
  shot ("login-menu");
  step ("dismiss");
  step ("settings");
  shot ("settings-signed-out");
  step ("back");
  step ("about");
  shot ("about");
  step ("dismiss");
  pump (600);
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  shot ("login-code");
  step ("login:code:12345");
  step ("ready");
  shot ("chats");

  /* a chat (the first after the three pinned; the long one, of 5000 messages, is the first of all), a reply */
  step ("chat:3");
  /* the wallpaper's pattern is made on a worker: slow under an emulator */
  WAIT_FOR (vg_tg_wallpaper_ready (), 20);
  pump (300);
  shot ("chat");
  /* its info page (Telegram's Profile) */
  step ("chatpage:info");
  pump (600);
  shot ("profile");
  step ("back");
  step ("chatpage:reply");
  step ("chatpage:text:Hello there");
  shot ("reply");
  step ("chatpage:top");
  shot ("chat-older");
  if (!tablet)
    step ("back");

  /* a group's chat: senders and their pictures */
  step ("chat:5");
  shot ("group");
  if (!tablet)
    step ("back");

  /* the archive's list, not the How does it work? it opens with the first time (test-archive's) */
  g_settings_set_boolean (vg_app ()->settings, "archive-hint-shown", TRUE);
  step ("archive");
  shot ("archive");
  step ("back");

  step ("list:search:Novak");
  pump (1200);
  shot ("search");
  step ("back");

  step ("settings");
  shot ("settings");
  step ("back");
  step ("settings:pin");
  shot ("pin");
  step ("back");
  step ("back");

  step ("theme:dark");
  step ("chat:4");
  shot ("chat-dark");
  if (!tablet)
    step ("back");
  shot ("chats-dark");

  step ("list:menu");
  shot ("menu");
  step ("dismiss");

  if (g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR"))
    {
      step ("theme:light");
      media ();
      if (!tablet)
        step ("back");
    }

  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
