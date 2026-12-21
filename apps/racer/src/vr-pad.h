/* vr-pad: game pads through libmanette, with the SDL mapping database it carries: a DualShock 4 or a DualSense, an
 * Xbox pad (Bluetooth or USB), an 8BitDo or a Switch Pro pad, or any other it knows; one it has no mapping for gives
 * the kernel's own codes, which for most pads are the same standard ones.
 *
 *   left stick   steer                       south (Cross, A)      drift; in menus, choose
 *   R2 / RT      gas                         west (Square, X)      boost
 *   L2 / LT      brake, reverse              north (Triangle, Y)   held: back on the road
 *   R1 / RB      boost                       east (Circle, B)      in menus, back
 *   L1 / LB      drift                       Options, Menu, +      pause
 *                                            Share, View, -        held: the whole map
 *   d-pad        steer; in menus, move (the stick too)
 *
 * A pad with no L2 and R2 (an SNES-style one) has R1 for the gas and L1 for the brake instead. The triggers come as
 * buttons or as axes, whichever the mapping gives. Home (PS, Xbox) is the shell's: Racer leaves it alone. */
#pragma once

#include <stdbool.h>

typedef enum {
    VR_PAD_CHOOSE,                      /* south */
    VR_PAD_BACK,                        /* east */
    VR_PAD_PAUSE,                       /* Options, Menu, + */
    VR_PAD_PEEK,                        /* Share, View, -: pressed (held: VrPadState's peek) */
    VR_PAD_UP,                          /* the d-pad or the stick, again while held */
    VR_PAD_DOWN,
    VR_PAD_LEFT,
    VR_PAD_RIGHT,
    VR_PAD_OTHER,                       /* another button */
    VR_PAD_ACTIVE,                      /* a stick or a trigger moved: the pad is being played */
    VR_PAD_CONNECTED,                   /* one turned on or plugged in */
    VR_PAD_DISCONNECTED,                /* the last one went */
} VrPadButton;

/* how the pad's buttons are marked, for the prompts */
typedef enum {
    VR_FAMILY_XBOX,                     /* A B X Y, RT LT: Xbox pads, and the generic ones */
    VR_FAMILY_PLAYSTATION,              /* Cross Circle Square Triangle, R2 L2 */
    VR_FAMILY_NINTENDO,                 /* B A Y X at the same places, ZR ZL */
} VrPadFamily;

typedef struct {
    bool connected;
    float steer, gas, brake;
    bool drift, boost, reset;
    bool peek;                          /* Share, View or - held */
    VrPadFamily family;                 /* the pad played last */
    bool triggers;                      /* it has L2 and R2 (without: L1 and R1 brake and gas) */
} VrPadState;

typedef struct VrPad VrPad;
/* `pressed` is called for each button pressed (for the menus) and for the pads coming and going */
typedef void (*VrPadPressed) (VrPadButton button, void *user);

VrPad *vr_pad_new    (VrPadPressed pressed, void *user);
void   vr_pad_free   (VrPad *pad);
void   vr_pad_state  (VrPad *pad, VrPadState *out);
/* a bump or a landing felt: 0 .. 1 */
void   vr_pad_rumble (VrPad *pad, float strong, float weak, int ms);

/* a pad's family from its SDL GUID (its vendor) and its name; NULLs are allowed */
VrPadFamily vr_pad_family_of (const char *guid, const char *name);
