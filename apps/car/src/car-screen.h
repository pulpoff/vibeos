/* The car's screen as a monitor of the phone's: a virtual monitor of mutter's (its ScreenCast API's RecordVirtual) at
 * the size the head unit shows, recorded through PipeWire, with the car's touches put back into it as touch events
 * (mutter's RemoteDesktop API). For the shell it is a monitor like any other, a platform one (no screen-sharing
 * indicator): Car's car-screen window and the apps opened from it are on it, and what is drawn on it goes to the
 * car.
 *
 * The monitor is at scale 1: stream, monitor and touch coordinates are its pixels. */
#pragma once

#include "car-msg.h"
#include "car-session.h"

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct _CarScreen CarScreen;

typedef struct {
    /* recording: the monitor is there; connector is its name (Meta-0, ...), NULL if it could not be found */
    void (*ready) (void *user, const char *connector);
    /* a new picture */
    void (*frame) (void *user);
    /* it failed or mutter closed it; error says why (English, for the log) */
    void (*closed) (void *user, const char *error);
} CarScreenCallbacks;

/* The monitor for the head unit's picture (setup): the visible part's size, the margins left black. */
CarScreen *car_screen_new (const CarVideoSetup *setup, CarLog *log, const CarScreenCallbacks *callbacks, void *user);
/* the monitor goes; no more callbacks */
void car_screen_free (CarScreen *screen);
/* no more callbacks: the monitor kept a moment after the car went (car-main.c, stop_video) */
void car_screen_mute (CarScreen *screen);

/* a picture came since the last car_screen_take */
bool car_screen_dirty (CarScreen *screen);
/* The latest picture, BGRx at the setup's full size (the margins black); false before the first. Valid until the
 * next call or car_screen_free. */
bool car_screen_take (CarScreen *screen, const uint8_t **pixels, int *stride);

/* the car's touches (an input report's), in the head unit's touch coordinates */
void car_screen_touch (CarScreen *screen, const CarInput *input);
/* a key as an X keysym (XK_Escape for Back...) */
void car_screen_keysym (CarScreen *screen, uint32_t keysym, bool down);
