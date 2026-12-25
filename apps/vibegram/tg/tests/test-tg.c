/* The Telegram design layer's pieces that need no display: the colours by mode, the peer colours, the motion curves,
 * the icon masks and the Lotties through rlottie (plain and as .tgs). The tab bar itself: tg-demo on weston. */
#include "vg-tg-icon.h"
#include "vg-tg-lottie.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"

#include <math.h>
#include <string.h>

static guint32
argb (GdkRGBA c)
{
  return ((guint32) round (c.alpha * 255) << 24) | ((guint32) round (c.red * 255) << 16) |
         ((guint32) round (c.green * 255) << 8) | (guint32) round (c.blue * 255);
}

static void
test_palette (void)
{
  /* Telegram's own values (tg-palette.json): Blue and Dark Blue */
  g_setenv ("VIBEGRAM_TG_MODE", "day", TRUE);
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHATS_NAME)), ==, 0xFF1A1D21);
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHAT_OUT_BUBBLE)), ==, 0xFFE6F2FC);
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_GLASS_TAB_SELECTED)), ==, 0xFF1A91E6);
  /* computed in Telegram (from the wallpaper): the ini's own day value, the default wallpaper's (ref-render.py's) */
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHAT_SERVICE_BACKGROUND)), ==, 0x2D000000);
  g_setenv ("VIBEGRAM_TG_MODE", "night", TRUE);
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHATS_NAME)), ==, 0xFFE9EEF4);
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHAT_OUT_BUBBLE)), ==, 0xFF3E618A);
  /* the fallback Telegram applies (glass_tabUnselected has none in Dark Blue: windowBackgroundWhiteBlackText's) */
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_GLASS_TAB_UNSELECTED)), ==, 0xFFFFFFFF);
  g_assert_cmpuint (argb (vg_tg_color_alpha (VG_TG_CHATS_NAME, 0.5f)), ==, 0x80E9EEF4);

  /* names both ways, and every key named once */
  g_assert_cmpstr (vg_tg_key_name (VG_TG_CHATS_NAME), ==, "chats_name");
  g_assert_cmpint (vg_tg_key_find ("chat_outBubble"), ==, VG_TG_CHAT_OUT_BUBBLE);
  g_assert_cmpint (vg_tg_key_find ("no_suchKey"), ==, -1);
  for (int i = 0; i < VG_TG_N_KEYS; i++)
    g_assert_cmpint (vg_tg_key_find (vg_tg_key_name (i)), ==, i);

  /* a computed colour holds until set again */
  vg_tg_set_computed (VG_TG_CHAT_SERVICE_BACKGROUND, &(GdkRGBA) { 0, 0, 1, 0.5 });
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHAT_SERVICE_BACKGROUND)), ==, 0x800000FF);
  vg_tg_set_computed (VG_TG_CHAT_SERVICE_BACKGROUND, NULL);
  g_assert_cmpuint (argb (vg_tg_color (VG_TG_CHAT_SERVICE_BACKGROUND)), ==, 0x82354251);
  g_unsetenv ("VIBEGRAM_TG_MODE");
}

static void
test_peer_colors (void)
{
  /* AvatarDrawable.getColorIndex: 0..6 themselves, the rest |id mod 7| */
  g_assert_cmpint (vg_tg_avatar_key (0, FALSE), ==, VG_TG_AVATAR_BACKGROUND_RED);
  g_assert_cmpint (vg_tg_avatar_key (5, FALSE), ==, VG_TG_AVATAR_BACKGROUND_BLUE);
  g_assert_cmpint (vg_tg_avatar_key (5, TRUE), ==, VG_TG_AVATAR_BACKGROUND2_BLUE);
  g_assert_cmpint (vg_tg_avatar_key (13, FALSE), ==, VG_TG_AVATAR_BACKGROUND_PINK);
  g_assert_cmpint (vg_tg_avatar_key (-1001234567890, FALSE), ==, vg_tg_avatar_key (1001234567890 % 7, FALSE));
  g_assert_cmpint (vg_tg_name_key (8), ==, VG_TG_AVATAR_NAME_IN_MESSAGE_ORANGE);
}

static void
test_curves (void)
{
  for (int c = 0; c < VG_TG_N_CURVES; c++)
    {
      g_assert_cmpfloat_with_epsilon (vg_tg_curve (c, 0), c == VG_TG_BOUNCE ? 1 : 0, 1e-6);
      g_assert_cmpfloat_with_epsilon (vg_tg_curve (c, 1), 1, 1e-6);
    }
  /* CSS's "ease" is Telegram's DEFAULT (0.25, 0.1, 0.25, 1): 0.8024 at the middle */
  g_assert_cmpfloat_with_epsilon (vg_tg_curve (VG_TG_DEFAULT, 0.5), 0.802403, 1e-4);
  /* ease-in-out is symmetric */
  g_assert_cmpfloat_with_epsilon (vg_tg_curve (VG_TG_EASE_BOTH, 0.3) + vg_tg_curve (VG_TG_EASE_BOTH, 0.7), 1, 1e-4);
  g_assert_cmpfloat_with_epsilon (vg_tg_curve (VG_TG_DECELERATE, 0.5), 0.75, 1e-9);
  g_assert_cmpfloat_with_epsilon (vg_tg_curve (VG_TG_ACCELERATE_DECELERATE, 0.5), 0.5, 1e-9);
  /* EASE_OUT_QUINT is most of the way there early: Telegram's quick-then-settle */
  g_assert_cmpfloat_with_epsilon (vg_tg_curve (VG_TG_EASE_OUT_QUINT, 0.25), 0.775382, 1e-4);
  /* the ones that go past the end */
  g_assert_cmpfloat (vg_tg_curve (VG_TG_OVERSHOOT, 0.7), >, 1.0);
  g_assert_cmpfloat (vg_tg_curve (VG_TG_EASE_OUT_BACK, 0.6), >, 1.0);
  /* the cubic ones rise all the way */
  for (int c = VG_TG_DEFAULT; c <= VG_TG_LIST_ITEM; c++)
    {
      double last = -1;
      if (c == VG_TG_EASE_OUT_BACK)
        continue;
      for (int i = 0; i <= 100; i++)
        {
          double v = vg_tg_curve (c, i / 100.0);
          g_assert_cmpfloat (v, >=, last - 1e-9);
          last = v;
        }
    }
}

static void
test_icons (void)
{
  g_autoptr (VgTgIcon) mute = vg_tg_icon_new ("list_mute");
  g_autoptr (VgTgIcon) pin = vg_tg_icon_new ("msg_pin");
  g_autofree char *name = vg_tg_icon_name ("send_plane_24");

  /* xxhdpi: 36×36 px is 12×12 dp, 72×72 px 24×24 dp */
  g_assert_nonnull (mute);
  g_assert_cmpint (gdk_paintable_get_intrinsic_width (GDK_PAINTABLE (mute)), ==, 12);
  g_assert_cmpint (gdk_paintable_get_intrinsic_height (GDK_PAINTABLE (pin)), ==, 24);
  g_assert_true (vg_tg_icon_is_bitmap ("msg_pin_mini"));
  /* vectors are icon-theme icons */
  g_assert_false (vg_tg_icon_is_bitmap ("send_plane_24"));
  g_assert_null (vg_tg_icon_new ("send_plane_24"));
  g_assert_cmpstr (name, ==, "tg-send_plane_24-symbolic");
  g_assert_true (g_resources_get_info ("/vibeos/VibeGram/icons/scalable/actions/tg-send_plane_24-symbolic.svg", 0,
                                       NULL, NULL, NULL));
}

/* the share of a frame's pixels that are drawn */
static double
coverage (VgTgLottie *lottie)
{
  GdkTexture *texture = vg_tg_lottie_get_texture (lottie);
  int w = gdk_texture_get_width (texture), h = gdk_texture_get_height (texture);
  g_autofree guchar *data = g_malloc (w * h * 4);
  guint64 sum = 0;
  gdk_texture_download (texture, data, w * 4);
  for (int i = 0; i < w * h; i++)
    sum += data[i * 4 + 3];   /* CAIRO_FORMAT_ARGB32: alpha last in memory on little-endian */
  return sum / (255.0 * w * h);
}

static void
test_lottie (void)
{
  g_autoptr (VgTgLottie) tab = vg_tg_lottie_new_from_resource ("/vibeos/VibeGram/tg/lottie/tab_chats.json", 24);
  g_autoptr (GBytes) json = g_resources_lookup_data ("/vibeos/VibeGram/tg/lottie/tab_chats.json", 0, NULL);
  g_autoptr (GZlibCompressor) z = g_zlib_compressor_new (G_ZLIB_COMPRESSOR_FORMAT_GZIP, 6);
  g_autoptr (GInputStream) raw = NULL, in = NULL;
  g_autoptr (GOutputStream) out = g_memory_output_stream_new_resizable ();
  g_autoptr (GBytes) tgs = NULL;
  g_autoptr (VgTgLottie) sticker = NULL;
  double outline, filled;

  g_assert_nonnull (tab);
  /* Telegram's tab icons: 60 fps, 100 ms from the outline to the filled shape */
  g_assert_cmpfloat_with_epsilon (vg_tg_lottie_get_fps (tab), 60, 1e-6);
  g_assert_cmpuint (vg_tg_lottie_get_n_frames (tab), >=, 6);
  g_assert_cmpint (gdk_paintable_get_intrinsic_width (GDK_PAINTABLE (tab)), ==, 24);
  /* 24 dp at 3 px per dp */
  g_assert_cmpint (gdk_texture_get_width (vg_tg_lottie_get_texture (tab)), ==, 72);
  outline = coverage (tab);
  vg_tg_lottie_set_frame (tab, vg_tg_lottie_get_n_frames (tab) - 1);
  filled = coverage (tab);
  g_test_message ("tab_chats: %.3f of the box drawn at frame 0, %.3f at the last", outline, filled);
  g_assert_cmpfloat (outline, >, 0.05);
  g_assert_cmpfloat (filled, >, outline * 1.3);

  /* the same as a sticker file: gzipped */
  raw = g_memory_input_stream_new_from_bytes (json);
  in = g_converter_input_stream_new (raw, G_CONVERTER (z));
  g_assert_cmpint (g_output_stream_splice (out, in, G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE |
                                                     G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET, NULL, NULL), >, 0);
  tgs = g_memory_output_stream_steal_as_bytes (G_MEMORY_OUTPUT_STREAM (out));
  sticker = vg_tg_lottie_new_from_bytes (tgs, "test.tgs", 24);
  g_assert_nonnull (sticker);
  g_assert_cmpuint (vg_tg_lottie_get_n_frames (sticker), ==, vg_tg_lottie_get_n_frames (tab));

  /* not a Lottie */
  {
    g_autoptr (GBytes) junk = g_bytes_new_static ("not json", 8);
    g_autoptr (VgTgLottie) none = vg_tg_lottie_new_from_bytes (junk, "junk", 24);
    g_assert_null (none);
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/tg/palette", test_palette);
  g_test_add_func ("/tg/peer-colors", test_peer_colors);
  g_test_add_func ("/tg/curves", test_curves);
  g_test_add_func ("/tg/icons", test_icons);
  g_test_add_func ("/tg/lottie", test_lottie);
  return g_test_run ();
}
