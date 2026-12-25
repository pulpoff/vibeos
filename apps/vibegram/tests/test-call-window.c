/* The call screen (vg-call-window.h) on a headless weston, over the made-up TDLib of call-fake.h: its states as
 * they come in a real call between two of its accounts, on test media. With VIBEGRAM_TEST_SHOTS=DIR, a picture of
 * each in DIR/call-NAME.png.
 *
 * What is looked at, Telegram Android's screen (the design spec's A5 §C): the buttons there are in each state
 * (Accept at the left and Decline at the right while it rings, with Speaker, Video and Mute under them for a video
 * call; the row with End Call once answered, Flip in Speaker's place in a video call); the buttons drive the call
 * (Accept, Mute, Video, Back, End Call); the notes (our microphone off, theirs, our call on hold); the key's emojis
 * and their panel, which Back closes; the moving gradient, gone under a video; our camera's picture, the whole
 * screen alone and 23 % at the bottom right beside theirs; a chat behind a PIN, its name kept out; the end. */
#include "call-fake.h"
#include "call/vg-call-background.h"
#include "call/vg-call-window.h"

#include <math.h>
#include <vibeos.h>

static GtkWidget *win_a, *win_b;
static guint warnings;

/* test-ui.c's: libvibeos's @media rule, which GTK reads from 4.20 on, is said harmlessly by older ones */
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
  return g_log_writer_default (level, fields, n_fields, data);
}

static gboolean
pump_done (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

static void
pump (guint ms)
{
  gboolean done = FALSE;

  g_timeout_add (ms, pump_done, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
}

/* the window as drawn, at the screen's scale: once it has been laid out and drawn (a window just presented has not
 * yet) */
static void
shot (GtkWidget *window, const char *name)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  gint64 end = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;
  GskRenderNode *node = NULL;
  int w = 0, h = 0;
  double scale = 1;
  g_autoptr (GdkTexture) texture = NULL;
  g_autofree char *file = NULL, *path = NULL;

  /* the one window on the screen: weston's kiosk shell draws the first window mapped, and no other */
  for (GtkWidget **w = (GtkWidget *[]) { win_a, win_b, NULL }; *w; w++)
    if (*w != window)
      gtk_widget_set_visible (*w, FALSE);
  pump (100);
  gtk_window_present (GTK_WINDOW (window));
  pump (600);
  g_assert_cmpuint (warnings, ==, 0);
  if (!dir || !*dir)
    return;
  /* a widget's paintable has a picture once the widget has been drawn since the paintable was made */
  {
    g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (window);

    while (!node)
      {
        GtkSnapshot *snapshot;

        g_assert_cmpint (g_get_monotonic_time (), <, end);
        gtk_widget_queue_draw (window);
        pump (100);
        w = gtk_widget_get_width (window);
        h = gtk_widget_get_height (window);
        scale = gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (window)));
        snapshot = gtk_snapshot_new ();
        gtk_snapshot_scale (snapshot, scale, scale);
        gdk_paintable_snapshot (paintable, snapshot, w, h);
        node = gtk_snapshot_free_to_node (snapshot);
      }
  }
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (window)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, round (w * scale), round (h * scale)));
  gsk_render_node_unref (node);
  g_assert_nonnull (texture);
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("call-%s.png", name);
  path = g_build_filename (dir, file, NULL);
  g_assert_true (gdk_texture_save_to_png (texture, path));
  g_print ("call-window: %s\n", path);
}

/* visible in its window, shown or not */
static gboolean
shown (GtkWidget *w)
{
  for (; w && !GTK_IS_WINDOW (w); w = gtk_widget_get_parent (w))
    if (!gtk_widget_get_visible (w))
      return FALSE;
  return TRUE;
}

/* the first visible label of `w`'s that reads `label` */
static GtkWidget *
find_labelled (GtkWidget *w, const char *label)
{
  if (GTK_IS_LABEL (w) && g_strcmp0 (gtk_label_get_text (GTK_LABEL (w)), label) == 0 && shown (w))
    return w;
  for (GtkWidget *c = gtk_widget_get_first_child (w); c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_labelled (c, label);

      if (found)
        return found;
    }
  return NULL;
}

/* the visible widget named `name` (the buttons, the emojis) */
static GtkWidget *
named (GtkWidget *w, const char *name)
{
  if (g_strcmp0 (gtk_widget_get_name (w), name) == 0 && shown (w))
    return w;
  for (GtkWidget *c = gtk_widget_get_first_child (w); c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = named (c, name);

      if (found)
        return found;
    }
  return NULL;
}

static void
click (GtkWidget *widget)
{
  g_assert_nonnull (widget);
  g_signal_emit_by_name (widget, "clicked");
}

static gboolean b_ringing (void) { return vg_call_manager_phase (B.m) == VG_CALL_RINGING; }
static gboolean a_ringing_far (void) { return vg_call_manager_received (A.m); }
static gboolean
both_connected (void)
{
  return vg_call_manager_net (A.m) == VG_CALL_NET_CONNECTED && vg_call_manager_net (B.m) == VG_CALL_NET_CONNECTED &&
         vg_call_manager_emojis (A.m) != NULL;
}
static gboolean a_told_muted (void) { return vg_call_manager_remote_muted (A.m); }
static gboolean a_ended (void) { return vg_call_manager_phase (A.m) == VG_CALL_ENDED; }
static gboolean
both_see_video (void)
{
  VgCallMedia *ma = vg_call_manager_media (A.m), *mb = vg_call_manager_media (B.m);

  return ma && mb && vg_call_media_has_remote_video (ma) && vg_call_media_has_remote_video (mb) &&
         vg_call_manager_remote_video (A.m) == VG_CALL_VIDEO_ACTIVE &&
         vg_call_manager_remote_video (B.m) == VG_CALL_VIDEO_ACTIVE &&
         gdk_paintable_get_intrinsic_width (vg_call_media_remote_paintable (ma)) > 0 &&
         gdk_paintable_get_intrinsic_width (vg_call_media_remote_paintable (mb)) > 0;
}

/* the screen's moving gradient */
static GtkWidget *
background (GtkWidget *window)
{
  for (GtkWidget *c = gtk_widget_get_first_child (gtk_window_get_child (GTK_WINDOW (window))); c;
       c = gtk_widget_get_next_sibling (c))
    if (VG_IS_CALL_BACKGROUND (c))
      return c;
  g_assert_not_reached ();
}

/* `hidden`: B's window as for a chat behind a PIN (no name in its texts) */
static void
open_windows (gboolean hidden)
{
  /* shown one at a time, as each is shot */
  win_a = vg_call_window_new (A.m, "Bob Example", "Bob", NULL);
  win_b = vg_call_window_new (B.m, hidden ? "VibeGram" : "Alice Example", hidden ? NULL : "Alice", NULL);
}

/* the widget of `window`'s with the CSS class `name`, among the screen's own */
static GtkWidget *
part (GtkWidget *window, const char *css_class)
{
  for (GtkWidget *c = gtk_widget_get_first_child (gtk_window_get_child (GTK_WINDOW (window))); c;
       c = gtk_widget_get_next_sibling (c))
    if (gtk_widget_has_css_class (c, css_class))
      return c;
  return NULL;
}

static void
close_windows (void)
{
  if (win_a)
    gtk_window_destroy (GTK_WINDOW (win_a));
  if (win_b)
    gtk_window_destroy (GTK_WINDOW (win_b));
  win_a = win_b = NULL;
}

static void
test_voice (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  open_windows (FALSE);
  g_assert_true (wait_for (b_ringing, 3000));
  g_assert_true (wait_for (a_ringing_far, 3000));
  /* the caller: Ringing, the row with End Call, the gradient moving */
  g_assert_nonnull (find_labelled (win_a, "Ringing…"));
  g_assert_nonnull (named (win_a, "end"));
  g_assert_nonnull (named (win_a, "back"));
  shot (win_a, "outgoing-ringing");
  g_assert_true (vg_call_background_moving (VG_CALL_BACKGROUND (background (win_a))));
  /* the one that rings: Accept at the left, Decline at the right, no row for a voice call */
  g_assert_nonnull (named (win_b, "accept"));
  g_assert_nonnull (named (win_b, "decline"));
  g_assert_null (named (win_b, "end"));
  g_assert_null (named (win_b, "video"));
  g_assert_nonnull (find_labelled (win_b, "Telegram Call"));
  shot (win_b, "incoming-voice");
  {
    graphene_rect_t accept, decline;

    g_assert_true (gtk_widget_compute_bounds (named (win_b, "accept"), win_b, &accept));
    g_assert_true (gtk_widget_compute_bounds (named (win_b, "decline"), win_b, &decline));
    g_assert_cmpfloat (accept.origin.x + accept.size.width / 2, <, 180);
    g_assert_cmpfloat (decline.origin.x + decline.size.width / 2, >, 180);
  }
  click (named (win_b, "accept"));
  g_assert_true (wait_for (both_connected, 25000));
  pump (1200);
  g_assert_nonnull (named (win_b, "end"));
  g_assert_null (named (win_b, "accept"));
  g_assert_nonnull (named (win_b, "speaker"));
  g_assert_null (named (win_b, "flip"));
  shot (win_b, "voice-connected");
  /* B's Mute: B's own note; A is told; a phone call on B: on hold there */
  click (named (win_b, "mute"));
  g_assert_true (vg_call_manager_muted (B.m));
  g_assert_true (wait_for (a_told_muted, 5000));
  pump (300);
  g_assert_nonnull (find_labelled (win_b, "Your microphone is turned off"));
  g_assert_nonnull (find_labelled (win_a, "Bob's microphone is off"));
  shot (win_a, "voice-far-muted");
  vg_call_manager_set_phone (B.m, VG_CALL_PHONE_IN_CALL);
  pump (300);
  g_assert_nonnull (find_labelled (win_b, "On hold during a phone call"));
  shot (win_b, "voice-on-hold");
  vg_call_manager_set_phone (B.m, VG_CALL_PHONE_IDLE);
  /* the key's emojis, and their panel; Back closes it first */
  click (named (win_b, "emoji"));
  pump (200);
  g_assert_nonnull (find_labelled (win_b, "If emoji on Alice's screen are the same, this call is 100% secure."));
  g_assert_nonnull (named (win_b, "hide-emoji"));
  shot (win_b, "voice-key");
  click (named (win_b, "back"));
  g_assert_null (named (win_b, "hide-emoji"));
  g_assert_true (gtk_widget_get_visible (win_b));
  /* B hangs up: A shows the end */
  click (named (win_b, "end"));
  g_assert_true (wait_for (a_ended, 3000));
  g_assert_nonnull (find_labelled (win_a, "Call ended"));
  shot (win_a, "ended");
  close_windows ();
  teardown ();
}

static void
test_video (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  g_assert_true (vg_call_manager_call (A.m, USER_B, TRUE, &error));
  open_windows (FALSE);
  g_assert_true (wait_for (b_ringing, 3000));
  /* a video call: Telegram Video Call, and Speaker, Video and Mute under Accept and Decline, no End Call */
  g_assert_nonnull (find_labelled (win_b, "Telegram Video Call"));
  g_assert_nonnull (named (win_b, "video"));
  g_assert_nonnull (named (win_b, "speaker"));
  g_assert_null (named (win_b, "end"));
  shot (win_b, "incoming-video");
  click (named (win_b, "accept"));
  g_assert_true (wait_for (both_connected, 25000));
  g_assert_true (wait_for (both_see_video, 15000));
  pump (1500);
  /* the gradient gone; Flip where Speaker was, the speaker at the top right; ours small at the bottom right */
  g_assert_nonnull (named (win_b, "flip"));
  g_assert_null (named (win_b, "speaker"));
  g_assert_nonnull (named (win_b, "route"));
  g_assert_false (gtk_widget_get_visible (background (win_b)));
  g_assert_true (gtk_widget_get_visible (part (win_b, "vg-call-shadow-top")));
  {
    GtkWidget *local = part (win_b, "vg-call-local");
    graphene_rect_t r;

    g_assert_nonnull (local);
    g_assert_true (gtk_widget_get_visible (local));
    shot (win_b, "video-connected");
    g_assert_true (gtk_widget_compute_bounds (local, win_b, &r));
    g_assert_cmpfloat (fabs (r.size.width - gtk_widget_get_width (win_b) * 0.23), <, 1);
    g_assert_cmpfloat (fabs (r.size.height - gtk_widget_get_height (win_b) * 0.23), <, 1);
    g_assert_cmpfloat (r.origin.x + r.size.width, ==, gtk_widget_get_width (win_b) - 16);
  }
  /* A's camera off: B is told (its picture goes, the gradient back), A's own preview goes */
  click (named (win_a, "video"));
  g_assert_false (vg_call_manager_video (A.m));
  pump (1500);
  /* only B's own picture now: the whole screen */
  {
    graphene_rect_t r;

    g_assert_true (gtk_widget_compute_bounds (part (win_b, "vg-call-local"), win_b, &r));
    g_assert_cmpfloat (r.size.width, ==, gtk_widget_get_width (win_b));
  }
  shot (win_b, "video-far-camera-off");
  vg_call_manager_hang_up (A.m);
  g_assert_true (wait_for (a_ended, 3000));
  close_windows ();
  teardown ();
}

static void
test_declined (void)
{
  g_autoptr (GError) error = NULL;

  setup ();
  g_assert_true (vg_call_manager_call (A.m, USER_B, FALSE, &error));
  open_windows (TRUE);
  g_assert_true (wait_for (b_ringing, 3000));
  /* a chat behind a PIN: no name of theirs on B's screen */
  g_assert_nonnull (find_labelled (win_b, "VibeGram"));
  shot (win_b, "incoming-hidden");
  click (named (win_b, "decline"));
  g_assert_true (wait_for (a_ended, 3000));
  g_assert_nonnull (find_labelled (win_a, "Call declined"));
  shot (win_a, "declined");
  close_windows ();
  teardown ();
}

int
main (int argc, char **argv)
{
  g_setenv ("VIBEGRAM_CALL_TEST_MEDIA", "1", TRUE);
  vg_call_media_early_init ();
  g_log_set_writer_func (log_writer, NULL, NULL);
  g_test_init (&argc, &argv, NULL);
  if (!gtk_init_check ())
    {
      g_test_skip ("no display");
      return 77;
    }
  if (!vg_call_media_available ())
    {
      g_print ("test-call-window: skipped: GStreamer's WebRTC elements are not all here\n");
      return 77;
    }
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/call.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  for (guint i = 0; i < sizeof key; i++)
    key[i] = (guint8) (i * 13 + 1);
  g_test_add_func ("/call/window/voice", test_voice);
  g_test_add_func ("/call/window/video", test_video);
  g_test_add_func ("/call/window/declined", test_declined);
  return g_test_run ();
}
