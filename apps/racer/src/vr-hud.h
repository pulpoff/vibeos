/* vr-hud: what is drawn over the race: the place and the pins, the clock, the boost's three drops, the numbers over
 * the pins and an arrow at the screen's edge to the next one when it is out of sight, the countdown; played by touch,
 * the touch controls, always there and faint (clearer under a thumb); played with a pad, its buttons explained in the
 * first races; in the demo, its tag. Paper cards with inked edges, Roboto, sentence case, as the rest of VibeOS.
 *
 * Each piece is drawn once with cairo and Pango into a texture and kept while it is used (the clock's every tenth of
 * a second is a new one, the old ones go), so a frame costs a few quads. */
#pragma once

#include "vr-gl.h"
#include "vr-pad.h"
#include "vr-race.h"

typedef struct VrHud VrHud;

typedef struct {
    bool active;                        /* a thumb is down */
    float x0, y0;                       /* where it went down, pixels */
    float x, y;                         /* where it is now */
} VrThumb;

typedef struct {
    const VrRace *race;
    int focus;                          /* whose race it shows */
    float scale;                        /* pixels per dp */
    float tv;                           /* 1 on a television (large type, the edges kept clear), 0 otherwise */
    VrMat4 vp;                          /* the scene's, to put the numbers over the pins */
    float clock;
    bool touch;                         /* played by touch: the touch controls are drawn */
    float rest, active;                 /* their opacity at rest and under a thumb */
    bool pad;                           /* played with a pad: its buttons are explained (with `guide`) */
    VrPadFamily family;
    bool triggers;
    float guide;                        /* 0 .. 1: the words explaining the controls, in the first races' start */
    VrThumb left, right;
    float steer;                        /* what the left thumb steers, for its knob */
    float top_inset;                    /* pixels kept clear at the top (the pause button's row) */
    const char *demo;                   /* the demo's: its tag says this under "Demo" (NULL: a race) */
} VrHudFrame;

VrHud *vr_hud_new  (void);
void   vr_hud_free (VrHud *hud);
void   vr_hud_draw (VrHud *hud, const VrHudFrame *f, int width, int height);
/* whether a point (pixels) is on the place and pin count's cards, the last frame drawn: a tap there shows the whole map */
bool   vr_hud_on_badge (VrHud *hud, float x, float y);
