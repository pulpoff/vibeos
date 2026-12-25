/* vg-tg-lottie: Lottie animations through rlottie (Debian's librlottie): Telegram's animated stickers and emoji
 * (.tgs, gzipped Lottie JSON) and its animated UI icons (res/raw, tg/lottie).
 *
 * A GdkPaintable that draws one frame, rendered by rlottie at the paintable's size times the screen's scale and kept
 * as a texture. As a GtkSymbolicPaintable it draws the frame as a mask in the foreground colour when set symbolic:
 * Telegram tints its UI Lotties (the tab icons) the same way. vg_tg_lottie_play () runs frames on a widget's frame
 * clock. Frames are rendered on the main thread as they are first drawn, and kept: all of them for small animations
 * (icons), only the last for big ones (stickers). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_TG_LOTTIE (vg_tg_lottie_get_type ())
G_DECLARE_FINAL_TYPE (VgTgLottie, vg_tg_lottie, VG, TG_LOTTIE, GObject)

/* `bytes`: Lottie JSON or .tgs (gzip, told by its magic). `key` names it for rlottie's cache (a path, a file id);
 * `size` is the paintable's size in dp. NULL when rlottie cannot read it. */
VgTgLottie *vg_tg_lottie_new_from_bytes    (GBytes *bytes, const char *key, double size);
VgTgLottie *vg_tg_lottie_new_from_resource (const char *path, double size);

void     vg_tg_lottie_set_symbolic (VgTgLottie *self, gboolean symbolic);
/* the screen scale frames are rendered at (default 3, VibeOS's phones); vg_tg_lottie_play takes its widget's */
void     vg_tg_lottie_set_scale    (VgTgLottie *self, int scale);

guint    vg_tg_lottie_get_n_frames (VgTgLottie *self);
double   vg_tg_lottie_get_fps      (VgTgLottie *self);
guint    vg_tg_lottie_get_frame    (VgTgLottie *self);
void     vg_tg_lottie_set_frame    (VgTgLottie *self, guint frame);
/* the frame as rlottie drew it, at the size times the scale (premultiplied; the paintable's own, do not change) */
GdkTexture *vg_tg_lottie_get_texture (VgTgLottie *self);

/* frames `from` to `to` (either way round; -1 is the last) at the animation's rate on `widget`'s frame clock, again
 * and again when `loop`. Stops by itself when the widget is unmapped or goes away. */
void     vg_tg_lottie_play         (VgTgLottie *self, GtkWidget *widget, int from, int to, gboolean loop);
void     vg_tg_lottie_stop         (VgTgLottie *self);
gboolean vg_tg_lottie_is_playing   (VgTgLottie *self);

G_END_DECLS
