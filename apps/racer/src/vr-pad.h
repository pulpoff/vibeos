/* vr-pad: game pads through libmanette: a DualShock 4 on the TV dock, or any pad SDL's mappings know.
 *
 *   left stick   steer                 Cross      drift (in menus: choose)
 *   R2           gas                   Square/R1  boost
 *   L2           brake, reverse        Triangle   reset (held)
 *   Options      pause                 Circle     back (in menus)
 *   d-pad        steer; in menus, move
 *
 * The triggers come as buttons from libmanette's mappings, or as axes from a pad it has none for; both work. */
#pragma once

#include <stdbool.h>

typedef enum {
    VR_PAD_CHOOSE,                      /* Cross */
    VR_PAD_BACK,                        /* Circle */
    VR_PAD_PAUSE,                       /* Options */
    VR_PAD_UP,
    VR_PAD_DOWN,
    VR_PAD_LEFT,
    VR_PAD_RIGHT,
    VR_PAD_OTHER,
} VrPadButton;

typedef struct {
    bool connected;
    float steer, gas, brake;
    bool drift, boost, reset;
} VrPadState;

typedef struct VrPad VrPad;
/* `pressed` is called for each button pressed, for the menus */
typedef void (*VrPadPressed) (VrPadButton button, void *user);

VrPad *vr_pad_new    (VrPadPressed pressed, void *user);
void   vr_pad_free   (VrPad *pad);
void   vr_pad_state  (VrPad *pad, VrPadState *out);
/* a bump or a landing felt: 0 .. 1 */
void   vr_pad_rumble (VrPad *pad, float strong, float weak, int ms);
