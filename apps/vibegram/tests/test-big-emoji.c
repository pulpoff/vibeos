/* Emoji in a chat as Telegram Android draws them (MessageObject's emojiOnlyCount, TYPE_EMOJIS and
 * TYPE_ANIMATED_STICKER in ChatMessageCell), in the app on a headless weston (run-ui.sh) on the fake backend's emoji
 * chat (VIBEGRAM_FAKE_EMOJI):
 *   emoji alone counted as Telegram's Emoji.parseEmojis counts them: keycaps, flags, skin tones, joined families and
 *   subdivision flags each one, spaces and line breaks between them, any other character none;
 *   one emoji with no animation: big (.34 of 120 dp), with no bubble; three: smaller (.28), with no bubble; an
 *   emoji with words: a bubble;
 *   an animated emoji (messageAnimatedEmoji): its sticker's TGS downloaded through TDLib and played once as it comes
 *   (half the screen's narrower side times 0.625: 112.5 dp on a phone), and again on a tap; one whose sticker does
 *   not come: the emoji big in its place meanwhile; one with no sticker: an emoji alone, big;
 *   a dice and a game, as text in a bubble: the dice's emoji and its number, the game's title in bold over its
 *   description;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, a picture of the chat in DIR. */
#include "vg-app.h"
#include "vg-bubble.h"
#include "vg-format.h"
#include "vg-window.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <string.h>
#include <vibeos.h>

#define EMOJI_CHAT "2000003"   /* the fake backend's 4th chat */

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
  pump (600);
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("big-emoji-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("big-emoji: %s\n", path);
}

/* ---- the bubbles ---- */

/* the mapped bubble whose message's text is `text` */
static VgBubble *
find_bubble (GtkWidget *widget, const char *text)
{
  if (VG_IS_BUBBLE (widget) && gtk_widget_get_mapped (widget))
    {
      VgMessage *m = vg_bubble_get_message (VG_BUBBLE (widget));

      if (m && g_strcmp0 (m->text.text, text) == 0)
        return VG_BUBBLE (widget);
    }
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      VgBubble *found = find_bubble (child, text);

      if (found)
        return found;
    }
  return NULL;
}

static VgBubbleLook
look_of (const char *text)
{
  VgBubbleLook look;
  VgBubble *bubble;

  WAIT_FOR ((bubble = find_bubble (window, text)), 10);
  vg_bubble_get_look (bubble, &look);
  return look;
}

/* ---- the checks ---- */

static void
check_count (void)
{
  /* Emoji.parseEmojis's emojiOnly */
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F44D"), ==, 1);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F44D \U0001F44D\n\U0001F44D"), ==, 3);
  g_assert_cmpuint (vg_format_emoji_count ("❤️"), ==, 1);
  g_assert_cmpuint (vg_format_emoji_count ("1️⃣#️⃣"), ==, 2);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F1E9\U0001F1EA\U0001F1FA\U0001F1E6"), ==, 2);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F44B\U0001F3FD"), ==, 1);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F468\u200D\U0001F469\u200D\U0001F467"), ==, 1);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F469\u200D\u2695\uFE0F"), ==, 1);
  /* Scotland's flag: a black flag, its subdivision's tags, the cancel tag */
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F3F4\U000E0067\U000E0062\U000E0073\U000E0063\U000E0074"
                                           "\U000E007F"), ==, 1);
  g_assert_cmpuint (vg_format_emoji_count ("©️"), ==, 1);
  /* anything else: none */
  g_assert_cmpuint (vg_format_emoji_count (""), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("   "), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("ok \U0001F44D"), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F3B2 4"), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("1"), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F3FD"), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("\U0001F1E9"), ==, 0);
  g_assert_cmpuint (vg_format_emoji_count ("→"), ==, 0);
}

static void
check_chat (void)
{
  VgBubbleLook look;
  VgBubble *heart;
  guint plays;

  step ("chat:id=" EMOJI_CHAT);
  pump (1500);

  /* one emoji Telegram has no animation for, and three: big, without a bubble */
  look = look_of ("\U0001F9FF");
  g_assert_false (look.bubble);
  g_assert_false (look.animated);
  g_assert_cmpuint (look.emoji, ==, 1);
  g_assert_cmpfloat_with_epsilon (look.emoji_size, 120 * 0.34, 0.01);
  look = look_of ("\U0001F600\U0001F603\U0001F604");
  g_assert_false (look.bubble);
  g_assert_cmpuint (look.emoji, ==, 3);
  g_assert_cmpfloat_with_epsilon (look.emoji_size, 120 * 0.28, 0.01);
  /* with words: a bubble */
  look = look_of ("See you soon \U0001F44B");
  g_assert_true (look.bubble);
  g_assert_cmpuint (look.emoji, ==, 0);

  /* an animated emoji: its sticker downloaded and played once, 112.5 dp on a phone 360 dp wide; again on a tap */
  WAIT_FOR ((look = look_of ("❤️")).loaded, 20);
  g_assert_true (look.animated);
  g_assert_false (look.bubble);
  g_assert_cmpfloat_with_epsilon (look.sticker_side, 360 * 0.5 * 0.625, 0.01);
  g_assert_cmpuint (look.plays, >=, 1);
  WAIT_FOR (!look_of ("❤️").playing, 20);
  plays = look_of ("❤️").plays;
  heart = find_bubble (window, "❤️");
  vg_bubble_tap (heart);
  look = look_of ("❤️");
  g_assert_cmpuint (look.plays, ==, plays + 1);
  g_assert_true (look.playing);
  shot ("chat");

  /* one whose sticker never comes: its stand-in, the emoji big */
  pump (1500);
  look = look_of ("\U0001F525");
  g_assert_true (look.animated);
  g_assert_false (look.loaded);
  g_assert_false (look.bubble);
  /* one with no sticker at all: an emoji alone */
  look = look_of ("\U0001F642");
  g_assert_false (look.animated);
  g_assert_false (look.bubble);
  g_assert_cmpuint (look.emoji, ==, 1);

  /* a dice and a game: text in a bubble */
  look = look_of ("\U0001F3B2 4");
  g_assert_true (look.bubble);
  look = look_of ("Falling Blocks\nStack the blocks before they reach the top.");
  g_assert_true (look.bubble);
  {
    VgMessage *game = vg_bubble_get_message (find_bubble (window, "Falling Blocks\nStack the blocks before they "
                                                                  "reach the top."));

    g_assert_cmpuint (game->text.n_entities, ==, 1);
    g_assert_cmpint (game->text.entities[0].kind, ==, VG_ENTITY_BOLD);
    g_assert_cmpuint (game->text.entities[0].end, ==, strlen ("Falling Blocks"));
  }
}

/* a TGS of one of Telegram's Lotties (the Chats tab's), for the fake's animated emoji */
static char *
make_tgs (void)
{
  g_autoptr (GBytes) json = g_resources_lookup_data ("/vibeos/VibeGram/tg/lottie/tab_chats.json", 0, NULL);
  g_autoptr (GZlibCompressor) gzip = g_zlib_compressor_new (G_ZLIB_COMPRESSOR_FORMAT_GZIP, -1);
  g_autoptr (GInputStream) plain = NULL;
  g_autoptr (GInputStream) packed = NULL;
  g_autoptr (GOutputStream) out = g_memory_output_stream_new_resizable ();
  g_autoptr (GBytes) tgs = NULL;
  char *path = g_build_filename (g_get_home_dir (), "heart.tgs", NULL);

  g_assert_nonnull (json);
  plain = g_memory_input_stream_new_from_bytes (json);
  packed = g_converter_input_stream_new (plain, G_CONVERTER (gzip));
  g_assert_cmpint (g_output_stream_splice (out, packed, G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE |
                                                        G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET, NULL, NULL), >, 0);
  tgs = g_memory_output_stream_steal_as_bytes (G_MEMORY_OUTPUT_STREAM (out));
  g_assert_true (g_file_set_contents (path, g_bytes_get_data (tgs, NULL), g_bytes_get_size (tgs), NULL));
  return path;
}

static void
on_activate (GApplication *app)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  g_autofree char *tgs = NULL;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  gst_init (NULL, NULL);
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  check_count ();
  tgs = make_tgs ();
  g_setenv ("VIBEGRAM_FAKE_EMOJI", tgs, TRUE);

  app = gtk_application_new ("vibeos.VibeGramBigEmojiTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1000);

  check_chat ();

  pump (500);
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
