/* VgCallBackground: the call screen's moving gradient, as Telegram Android's (VoIpGradientLayout; the design spec's
 * A5 §C.6). Four 4-colour layers (blue-violet, blue-green, green, orange-red) turn once in 12 s; while the call
 * connects, blue-green with blue-violet pulsing over it; once connected, a green circle grows out of the picture's
 * centre and green carries blue-green and blue-violet in turn over 24 s; on a bad connection, orange-red over all.
 *
 * It stops moving 10 s after the call connects, as Telegram's does, until the screen is touched again
 * (vg_call_background_poke), and it never moves with GTK's animations off. While it moves it draws at most 30 times a
 * second: a call's screen may be up for an hour. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_CALL_BACKGROUND (vg_call_background_get_type ())
G_DECLARE_FINAL_TYPE (VgCallBackground, vg_call_background, VG, CALL_BACKGROUND, GtkWidget)

typedef enum {
  VG_CALL_BACKGROUND_CALLING,     /* until the call connects */
  VG_CALL_BACKGROUND_CONNECTED,
  VG_CALL_BACKGROUND_BAD,         /* connected, and the connection is bad (reconnecting) */
} VgCallBackgroundState;

GtkWidget *vg_call_background_new (void);
void       vg_call_background_set_state (VgCallBackground *self, VgCallBackgroundState state);
/* where the connected green grows out of (the picture's centre), in the widget's coordinates */
void       vg_call_background_set_reveal_center (VgCallBackground *self, double x, double y);
/* the screen was touched: moving again */
void       vg_call_background_poke (VgCallBackground *self);
/* moving now (for the tests) */
gboolean   vg_call_background_moving (VgCallBackground *self);

G_END_DECLS
