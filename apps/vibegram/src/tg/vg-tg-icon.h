/* vg-tg-icon: Telegram Android's icons in VibeGram (tg/icons, tg/README).
 *
 * Telegram's vector drawables are converted to symbolic SVGs, in the icon theme as "tg-NAME-symbolic". Its xxhdpi
 * bitmaps (most of its common icons exist only so) are alpha masks at 3 px per dp, the scale of VibeOS's phones:
 * VgTgIcon is a GdkPaintable and GtkSymbolicPaintable that draws one in the foreground colour, so a GtkImage colours
 * it from CSS like any symbolic icon. NAME is Telegram's drawable name ("list_mute", "msg_pin_mini"). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_TG_ICON (vg_tg_icon_get_type ())
G_DECLARE_FINAL_TYPE (VgTgIcon, vg_tg_icon, VG, TG_ICON, GObject)

/* Telegram's bitmap icon NAME, NULL when there is none (a vector: use its icon name, vg_tg_icon_name ()) */
VgTgIcon   *vg_tg_icon_new       (const char *name);
/* TRUE for a bitmap icon, FALSE for a vector (or none) */
gboolean    vg_tg_icon_is_bitmap (const char *name);
/* "tg-NAME-symbolic": a vector icon's name in the icon theme */
char       *vg_tg_icon_name      (const char *name);

/* A GtkImage of icon NAME (bitmap or vector) at `size` dp (Telegram draws bitmaps at their own size: 0 keeps it) */
GtkWidget  *vg_tg_icon_image     (const char *name, int size);

/* Icon NAME drawn at (x, y) dp, `size` dp square (0: a bitmap's own size, vectors 24), in `color`: for widgets that
 * draw themselves. A bitmap smaller than the square is centred in it, as Android's ImageView CENTER does. */
void        vg_tg_icon_snapshot  (GtkSnapshot *snapshot, GtkWidget *widget, const char *name, double x, double y,
                                  double size, const GdkRGBA *color);

G_END_DECLS
