/* vg-tg-theme: Telegram Android's colours in VibeGram (the 1:1 design, tg/README).
 *
 * Day is Telegram's "Blue" theme, night its "Dark Blue", as VibeOS's light or dark says (or VibeGram's own Theme
 * setting, vibeos_theme_set_scheme). Under the Business UI theme every key is a libvibeos role instead
 * (tg/palette/tg-roles.ini), so Business restyles VibeGram as it restyles the other apps.
 *
 * Widgets that draw themselves ask vg_tg_color () as they draw. Stylesheets use @tg_<key> (Telegram's key name:
 * @tg_chats_name, @tg_chat_outBubble): vg_tg_theme_init () loads the colours of the mode in effect and swaps them
 * when it changes, before the windows redraw. It also loads tg.css, the Telegram metrics of the real widgets. */
#pragma once

#include <gtk/gtk.h>
#include "vg-tg-keys.h"

G_BEGIN_DECLS

typedef enum {
  VG_TG_DAY,
  VG_TG_NIGHT,
  VG_TG_BUSINESS,
} VgTgMode;

/* once, after vibeos_init_full (): the stylesheets, and the mode followed from then on */
void     vg_tg_theme_init   (void);
VgTgMode vg_tg_mode         (void);
gboolean vg_tg_dark         (void);  /* night or Business */

GdkRGBA  vg_tg_color        (VgTgKey key);
/* the colour with its alpha multiplied by `alpha` (Telegram's Theme.multAlpha) */
GdkRGBA  vg_tg_color_alpha  (VgTgKey key, float alpha);
/* Telegram's name of a key ("chats_name"), and a key by that name (-1 for none): for tests and the comparison tools */
const char *vg_tg_key_name  (VgTgKey key);
int         vg_tg_key_find  (const char *name);

/* A colour Telegram computes as it runs (chat_serviceBackground, from the wallpaper): set until the next mode change,
 * when it falls back to the palette's until set again. */
void     vg_tg_set_computed (VgTgKey key, const GdkRGBA *color);

/* VIBEGRAM_TG_MODE=day|night|business in the environment decides over everything (tests, the comparison rig) */

/* the peer colours Telegram gives names and avatars when the server sends none: id mod 7 */
VgTgKey  vg_tg_avatar_key   (gint64 peer_id, gboolean second);   /* avatar_background[2]Red ... Pink */
VgTgKey  vg_tg_name_key     (gint64 peer_id);                    /* avatar_nameInMessageRed ... Pink */

G_END_DECLS
