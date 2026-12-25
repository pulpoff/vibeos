/* A chat's info (vg-chat-info.c: ProfileActivity's layout), opened from its header, in the app on a headless weston
 * (run-ui.sh) on the fake backend:
 *   a channel's: its name, its subscribers, its action row (Mute, Share, Leave), its long description folded to three
 *   lines and "more" then opened by a tap, its link (t.me/news_8); Mute and Unmute (the store's chat muted and not,
 *   the button's label following); its photos and videos, files and links loaded page by page, a photo of the grid
 *   full screen in the viewer; the link copied; the header folded away (the bar opaque over the text) and back; the
 *   channel left (out of the chat list; Join, Mute, Share) and joined again from the action row;
 *   a supergroup's (its members, its link; Message, Mute, Leave), a basic group's (no rows at all) and a private
 *   chat's (the user's bio, unfolded, its username; Message, Mute; no Leave; the bio's menu);
 *   Leave's alert, cancelled; the channel's and the private chat's right to left;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of the pages. */
#include "vg-app.h"
#include "vg-pages.h"
#include "vg-viewer.h"
#include "vg-window.h"

#include <string.h>
#include <vibeos.h>

#define MEDIA_CHAT   "-1000000000508"   /* the fake backend's 9th chat: a channel (news_8), with the samples */
#define SUPERGROUP   "-1000000000506"   /* the 7th: a supergroup (group_6) */
#define BASIC_GROUP  "-409"             /* the 10th: a basic group */
#define PRIVATE_CHAT "2000002"          /* Clara Novak */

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
  file = g_strdup_printf ("info-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("info: %s\n", path);
}

static VgChat *
chat (const char *id)
{
  VgChat *c = vg_store_get_chat (vg_app ()->store, g_ascii_strtoll (id, NULL, 10));

  g_assert_nonnull (c);
  return c;
}

/* the info page on top, its state now (clear it) */
static gboolean
info_state (VgChatInfoState *state)
{
  return vg_chat_info_get_state (vg_window_get_top_page (window), state);
}

/* the info page open on top, for `id`, its first tab loaded */
static void
open_info (const char *id, VgChatInfoState *state)
{
  g_autofree char *open = g_strdup_printf ("chat:id=%s", id);

  step (open);
  WAIT_FOR (vg_window_get_chat_page (window) && vg_chat_page_get_chat (vg_window_get_chat_page (window)) ==
            g_ascii_strtoll (id, NULL, 10), 10);
  pump (300);
  step ("chatpage:info");
  WAIT_FOR (info_state (state) && state->chat_id == g_ascii_strtoll (id, NULL, 10), 10);
  vg_chat_info_state_clear (state);
  /* the user's or the group's full info, and the first page of the photos and videos */
  WAIT_FOR (info_state (state) && !state->loading && (state->shared[0] > 0 || state->complete[0]) &&
            (state->member < 0 || *state->status), 10);
  g_assert_cmpstr (state->title, ==, chat (id)->title);
}

static void
close_info (void)
{
  GtkWidget *page = vg_window_get_top_page (window);

  step ("back");
  WAIT_FOR (vg_window_get_top_page (window) != page, 5);
}

static GtkWidget *
label_is (GtkWidget *widget, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) &&
      g_str_equal (gtk_label_get_text (GTK_LABEL (widget)), text))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = label_is (child, text);

      if (found)
        return found;
    }
  return NULL;
}

/* the alert open now (the last), or NULL */
static GtkWidget *
dialog (void)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = gtk_widget_get_last_child (GTK_WIDGET (overlay)); child;
       child = gtk_widget_get_prev_sibling (child))
    if (VIBEOS_IS_DIALOG (child) && gtk_widget_get_mapped (child) &&
        !g_object_get_data (G_OBJECT (child), "vg-backed") && !g_object_get_data (G_OBJECT (child), "test-answered"))
      return child;
  return NULL;
}

/* the open alert, its title, its text and button `label` pressed */
static void
press (const char *title, const char *text, const char *label)
{
  GtkWidget *d, *button;

  WAIT_FOR ((d = dialog ()) != NULL, 5);
  g_assert_nonnull (label_is (d, title));
  g_assert_nonnull (label_is (d, text));
  button = label_is (d, label);
  g_assert_nonnull (button);
  button = gtk_widget_get_ancestor (button, VIBEOS_TYPE_PRESSABLE);
  g_assert_nonnull (button);
  g_object_set_data (G_OBJECT (d), "test-answered", GINT_TO_POINTER (1));
  g_signal_emit_by_name (button, "clicked");
  /* its fade out */
  pump (400);
}

/* the page as it is drawn now, its pixels (BGRA, premultiplied, its width and height in dp); free with g_free */
static guchar *
page_pixels (GtkWidget *page, int *w, int *h)
{
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (page);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  g_autoptr (GskRenderNode) node = NULL;
  g_autoptr (GdkTexture) texture = NULL;
  guchar *data;

  *w = gtk_widget_get_width (page);
  *h = gtk_widget_get_height (page);
  gdk_paintable_snapshot (paintable, snapshot, *w, *h);
  node = gtk_snapshot_free_to_node (snapshot);
  g_assert_nonnull (node);
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (gtk_widget_get_native (page)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, *w, *h));
  *w = gdk_texture_get_width (texture);
  *h = gdk_texture_get_height (texture);
  data = g_malloc ((gsize) *w * *h * 4);
  gdk_texture_download (texture, data, (gsize) *w * 4);
  return data;
}

/* folded, the bar (56 dp) is one colour where its back arrow, its title and its ⋮ are not: no list under it showing
 * through; strips from 60 dp to 100 dp short of the middle and from 100 dp past it to 60 dp short of the end */
static void
assert_bar_opaque (GtkWidget *page)
{
  int w, h;
  g_autofree guchar *px = page_pixels (page, &w, &h);
  const guchar *first = NULL;
  guint checked = 0;

  for (int y = 4; y < 52; y++)
    for (int x = 60; x < w - 60; x++)
      {
        const guchar *p = px + ((gsize) y * w + x) * 4;

        if (x >= w / 2 - 100 && x < w / 2 + 100)
          continue;
        if (!first)
          first = p;
        for (int c = 0; c < 4; c++)
          if (ABS ((int) p[c] - (int) first[c]) > 2)
            g_error ("the bar at (%d, %d) is %02x%02x%02x%02x, at the strip's start %02x%02x%02x%02x", x, y, p[2], p[1],
                     p[0], p[3], first[2], first[1], first[0], first[3]);
        checked++;
      }
  g_assert_cmpuint (checked, >, 1000);
  /* opaque */
  g_assert_cmpint (first[3], ==, 255);
}

static char *clipboard_text;

static void
on_clipboard (GObject *source, GAsyncResult *result, gpointer data)
{
  clipboard_text = gdk_clipboard_read_text_finish (GDK_CLIPBOARD (source), result, NULL);
  if (!clipboard_text)
    clipboard_text = g_strdup ("");
}

static void
check_channel (void)
{
  VgChatInfoState state;
  VgChat *c = chat (MEDIA_CHAT);
  gboolean muted = vg_chat_is_muted (c);
  guint first;
  GdkClipboard *clipboard;

  open_info (MEDIA_CHAT, &state);
  g_assert_cmpstr (state.username, ==, "news_8");
  g_assert_cmpstr (state.about, !=, "");
  g_assert_cmpint (state.member, ==, 1);
  g_assert_nonnull (strstr (state.status, "subscriber"));
  g_assert_cmpint (state.notifications, ==, !muted);
  g_assert_cmpint (state.tab, ==, 0);
  g_assert_cmpuint (state.shared[0], >, 0);
  /* MODE_CHANNEL, joined: Mute, Share, Leave (no discussion group); the description (its blank lines run together)
   * and the link; four lines and more, folded */
  g_assert_cmpstr (state.actions, ==, "mute,share,leave");
  g_assert_null (strstr (state.rows, "\n\n\n"));
  g_assert_nonnull (strstr (state.rows, "\n\n"));
  g_assert_true (g_str_has_suffix (state.rows, "|t.me/news_8"));
  g_assert_true (state.folded);
  g_assert_cmpfloat (state.extra, ==, 226);
  first = state.shared[0];
  vg_chat_info_state_clear (&state);
  shot ("channel");

  /* "more": a tap on the folded text opens it (no menu yet) */
  step ("info:row:about");
  WAIT_FOR (info_state (&state) && !state.folded, 5);
  vg_chat_info_state_clear (&state);
  pump (700);
  shot ("channel-open");

  /* the header folded away by the list, and back */
  step ("info:scroll:400");
  WAIT_FOR (info_state (&state) && state.extra == 0, 5);
  vg_chat_info_state_clear (&state);
  pump (300);
  /* the description under the bar, not through it */
  assert_bar_opaque (vg_window_get_top_page (window));
  shot ("channel-scrolled");
  step ("info:scroll:0");
  WAIT_FOR (info_state (&state) && state.extra == 226, 5);
  vg_chat_info_state_clear (&state);

  /* Mute, then Unmute: the store's chat follows, and the button's label with it */
  step ("info:action:mute");
  WAIT_FOR (vg_chat_is_muted (c) != muted, 5);
  g_assert_true (info_state (&state));
  g_assert_cmpint (state.notifications, ==, muted);
  vg_chat_info_state_clear (&state);
  if (!muted)
    shot ("channel-muted");
  step ("info:mute");
  WAIT_FOR (vg_chat_is_muted (c) == muted, 5);

  /* the photos and videos: the next page, if there is one */
  g_assert_true (info_state (&state));
  if (!state.complete[0])
    {
      vg_chat_info_state_clear (&state);
      step ("info:more");
      WAIT_FOR (info_state (&state) && !state.loading && (state.shared[0] > first || state.complete[0]), 10);
    }
  vg_chat_info_state_clear (&state);

  /* one full screen, in the chat's order, then back to the info */
  step ("info:media:0");
  WAIT_FOR (vg_viewer_get_state (window, NULL, NULL, NULL, NULL), 5);
  shot ("viewer");
  step ("back");
  WAIT_FOR (!vg_viewer_get_state (window, NULL, NULL, NULL, NULL), 5);
  g_assert_true (info_state (&state));
  vg_chat_info_state_clear (&state);

  /* the files (its four documents, newest first) and the links */
  step ("info:tab:1");
  WAIT_FOR (info_state (&state) && state.tab == 1 && !state.loading && (state.shared[1] >= 4 || state.complete[1]),
            10);
  g_assert_cmpuint (state.shared[1], >=, 4);
  vg_chat_info_state_clear (&state);
  shot ("files");
  step ("info:tab:2");
  WAIT_FOR (info_state (&state) && state.tab == 2 && !state.loading && (state.shared[2] > 0 || state.complete[2]),
            10);
  vg_chat_info_state_clear (&state);
  shot ("links");
  step ("info:tab:0");

  /* the link, copied */
  step ("info:copy");
  clipboard = gtk_widget_get_clipboard (window);
  gdk_clipboard_read_text_async (clipboard, NULL, on_clipboard, NULL);
  WAIT_FOR (clipboard_text != NULL, 5);
  g_assert_cmpstr (clipboard_text, ==, "https://t.me/news_8");
  g_clear_pointer (&clipboard_text, g_free);

  /* Leave asks first: cancelled, still in it */
  step ("info:action:leave");
  WAIT_FOR (dialog () != NULL, 5);
  shot ("leave");
  {
    g_autofree char *text = g_strdup_printf ("Are you sure you want to leave %s?", c->title);

    press ("Leave Channel", text, "Cancel");
  }
  g_assert_true (info_state (&state));
  g_assert_cmpint (state.member, ==, 1);
  vg_chat_info_state_clear (&state);

  /* left: out of the chat list, Join, Mute, Share; joined again from the row: back in it */
  step ("info:leave");
  WAIT_FOR (info_state (&state) && state.member == 0, 5);
  g_assert_cmpstr (state.actions, ==, "join,mute,share");
  vg_chat_info_state_clear (&state);
  WAIT_FOR (vg_chat_get_position (c, VG_LIST_MAIN) == NULL, 5);
  shot ("left");
  step ("info:action:join");
  WAIT_FOR (info_state (&state) && state.member == 1, 5);
  g_assert_cmpstr (state.actions, ==, "mute,share,leave");
  vg_chat_info_state_clear (&state);
  WAIT_FOR (vg_chat_get_position (c, VG_LIST_MAIN) != NULL, 5);
  close_info ();
}

static void
check_groups (void)
{
  VgChatInfoState state;

  open_info (SUPERGROUP, &state);
  g_assert_cmpstr (state.username, ==, "group_6");
  g_assert_cmpstr (state.about, !=, "");
  g_assert_cmpint (state.member, ==, 1);
  g_assert_nonnull (strstr (state.status, "member"));
  /* MODE_GROUP, a member: Message, Mute, Leave; a short description, not folded */
  g_assert_cmpstr (state.actions, ==, "message,mute,leave");
  g_assert_true (g_str_has_suffix (state.rows, "|t.me/group_6"));
  g_assert_false (state.folded);
  vg_chat_info_state_clear (&state);
  shot ("supergroup");
  /* Message: back to the chat under the page */
  step ("info:action:message");
  WAIT_FOR (!info_state (&state), 5);
  g_assert_cmpint (vg_chat_page_get_chat (vg_window_get_chat_page (window)), ==,
                   g_ascii_strtoll (SUPERGROUP, NULL, 10));

  open_info (BASIC_GROUP, &state);
  g_assert_cmpstr (state.username, ==, "");
  g_assert_cmpstr (state.about, ==, "");
  g_assert_cmpint (state.member, ==, 1);
  g_assert_nonnull (strstr (state.status, "member"));
  /* nothing to say about itself: no rows, no card */
  g_assert_cmpstr (state.rows, ==, "");
  g_assert_cmpstr (state.actions, ==, "message,mute,leave");
  vg_chat_info_state_clear (&state);
  shot ("group");
  close_info ();
}

static void
check_private (void)
{
  VgChatInfoState state;

  open_info (PRIVATE_CHAT, &state);
  /* the bio comes with the user's full info */
  WAIT_FOR (info_state (&state) && *state.about, 5);
  g_assert_cmpint (state.member, ==, -1);
  /* MODE_USER: Message, Mute (no calls on the desk); the number, the bio, the username */
  g_assert_true (g_str_has_prefix (state.actions, "message,mute"));
  g_assert_false (state.folded);
  g_assert_nonnull (strstr (state.rows, state.about));
  vg_chat_info_state_clear (&state);
  shot ("private");
  /* the bio's menu (Copy), dismissed */
  step ("info:row:about");
  pump (500);
  shot ("private-menu");
  step ("dismiss");
  pump (300);
  /* a private chat cannot be left or joined from here */
  g_assert_false (vg_chat_info_page_start (vg_window_get_top_page (window), "leave"));
  g_assert_false (vg_chat_info_page_start (vg_window_get_top_page (window), "join"));
  close_info ();
}

/* right to left: the action row as it is (ProfileActionsView does not turn), the rows' texts on the right, "more" too
 * (AboutLinkCell's Gravity.RIGHT) */
static void
check_rtl (void)
{
  VgChatInfoState state;

  gtk_widget_set_default_direction (GTK_TEXT_DIR_RTL);
  pump (300);
  open_info (MEDIA_CHAT, &state);
  g_assert_true (state.folded);
  vg_chat_info_state_clear (&state);
  shot ("rtl-channel");
  close_info ();
  open_info (PRIVATE_CHAT, &state);
  WAIT_FOR (info_state (&state) && *state.about, 5);
  vg_chat_info_state_clear (&state);
  shot ("rtl-private");
  close_info ();
  gtk_widget_set_default_direction (GTK_TEXT_DIR_LTR);
  pump (300);
}

static void
on_activate (GApplication *app)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  app = gtk_application_new ("vibeos.VibeGramInfoTest", G_APPLICATION_NON_UNIQUE);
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
  pump (800);

  check_channel ();
  check_groups ();
  check_private ();
  check_rtl ();

  pump (500);
  g_assert_cmpuint (warnings, ==, 0);
  g_print ("info: a channel's, two groups' and a private chat's info\n");
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
