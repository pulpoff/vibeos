/* A button of the call screen, as Telegram Android's call screen draws its own (the design spec's A5 §C.2 and §C.4):
 * a 52 dp circle at the top of a 68 dp wide button, and an 11 sp label 58 dp down.
 *
 * A switch (Speaker, Video, Mute, Flip; VoIpSwitchLayout): off, a translucent white circle with a white icon; on,
 * a solid white circle with the icon cut out of it, the background showing through, dimmed a little. A change grows
 * the new look's circle out of the centre in 200 ms. A round button (End Call, Accept, Decline; VoIPToggleButton and
 * AcceptDeclineView) is a solid circle of its colour with a white icon. Pressed, a button shrinks to 0.8 in 150 ms;
 * insensitive, it shows at half strength.
 *
 * First written as the Phone's in-call button (apps/dialer/src/incall-button.c). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_CALL_BUTTON (vg_call_button_get_type ())
G_DECLARE_FINAL_TYPE (VgCallButton, vg_call_button, VG, CALL_BUTTON, GtkWidget)

/* a switch */
GtkWidget *vg_call_button_new (const char *icon_name, const char *label);
/* a round button of `fill` */
GtkWidget *vg_call_button_new_round (const char *icon_name, const char *label, const GdkRGBA *fill);
void       vg_call_button_set_checked (VgCallButton *self, gboolean checked);
gboolean   vg_call_button_get_checked (VgCallButton *self);
void       vg_call_button_set_icon (VgCallButton *self, const char *icon_name);
void       vg_call_button_set_label (VgCallButton *self, const char *label);
/* the off circle's white: 0.2 over the gradient, 0.14 over a video (Telegram's) */
void       vg_call_button_set_glass (VgCallButton *self, double alpha);
/* Accept and Decline: 60 dp around the circle, the label 4 dp under that, all 1.15 times as large */
void       vg_call_button_set_answer_style (VgCallButton *self);
/* the icon turned by `degrees` (the handset put down: 135) */
void       vg_call_button_set_icon_turn (VgCallButton *self, double degrees);
/* the icon's size in dp (24 by default) */
void       vg_call_button_set_icon_size (VgCallButton *self, double size);
/* rings that pulse round the circle twice in each 1.5 s (Accept, while a call rings) */
void       vg_call_button_set_pulse (VgCallButton *self, gboolean pulse);
/* the circle's centre, in the button's coordinates */
void       vg_call_button_get_center (VgCallButton *self, double *x, double *y);

/* Signals: "clicked" () */

G_END_DECLS
