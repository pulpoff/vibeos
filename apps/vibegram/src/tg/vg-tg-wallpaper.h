/* vg-tg-wallpaper: a chat's background, as Telegram Android's default one (SPEC §4.2).
 *
 * Day: MotionBackgroundDrawable with the default colours #dbddbb, #6ba587, #d5d88d and #88b884 on four of its eight
 * places (each colour two places from the next), and default_pattern.svg over it, centre-cropped to cover the
 * window, soft light at 0.34. The gradient is drawn small and scaled up, as Telegram's is (a 60 px wide picture);
 * the pattern once per window size, on a worker. A message sent moves the colours one place on, over 500 ms
 * (vg_tg_wallpaper_step). Night: chat_wallpaper, plain (the spec's GUESS for Dark Blue).
 *
 * The service messages' colour over it is Telegram's for a motion background (AndroidUtilities.calcDrawableColor: a
 * fixed #2d000000), chat_serviceBackground's day value in tg/palette/tg-roles.ini. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_TG_WALLPAPER (vg_tg_wallpaper_get_type ())
G_DECLARE_FINAL_TYPE (VgTgWallpaper, vg_tg_wallpaper, VG, TG_WALLPAPER, GtkWidget)

GtkWidget *vg_tg_wallpaper_new  (void);
/* the colours one place on (a message sent), animated unless animations are off */
void       vg_tg_wallpaper_step (VgTgWallpaper *self);
/* the pattern made for `window`'s size once it has one, before a chat opens (a chat's wallpaper is the window's
 * size): the first chat then has it at once */
void       vg_tg_wallpaper_warm (GtkWidget *window);
/* the pattern made for the size last asked for (the tests: a picture of a chat waits for it) */
gboolean   vg_tg_wallpaper_ready (void);

G_END_DECLS
