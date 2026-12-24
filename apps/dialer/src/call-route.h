/* Where a call's sound goes besides the loudspeaker: a Bluetooth headset or car, a wired headset, or the earpiece.
 * The shell turns the screen off at the ear (its proximity.js) only for the earpiece, as Android does.
 *
 * Read from the sound server's cards (PipeWire's pulse server), only while a call's audio is on:
 *  - Bluetooth: a Bluetooth device that can take a call (a hands-free or headset profile, available) is connected.
 *    The Galaxy S10 family's exynos-callaudio-bt gives it the call then, unless the loudspeaker is chosen;
 *  - a wired headset: a card's headphone or headset output is plugged in (its jack says so: a port whose plug is not
 *    detected does not count);
 *  - else the earpiece.
 * The loudspeaker is the call service's own (callaudiod's speaker), which comes before all of these (calls.h,
 * calls_get_audio_route). */
#pragma once

#include <glib.h>
#include <pulse/introspect.h>

typedef enum {
  CALL_ROUTE_UNKNOWN = 0,       /* not read yet, or the sound server is not there */
  CALL_ROUTE_EARPIECE,
  CALL_ROUTE_HEADSET,
  CALL_ROUTE_BLUETOOTH,
} CallRouteKind;

/* what @card says of the call's sound: CALL_ROUTE_BLUETOOTH, CALL_ROUTE_HEADSET, or CALL_ROUTE_EARPIECE (nothing of
 * its own takes the call) */
CallRouteKind call_route_of_card (const pa_card_info *card);
/* the route the cards give together: Bluetooth before a wired headset before the earpiece */
CallRouteKind call_route_combine (CallRouteKind a, CallRouteKind b);
/* "earpiece", "headset", "bluetooth"; "" for CALL_ROUTE_UNKNOWN */
const char   *call_route_name (CallRouteKind kind);

typedef struct _CallRoute CallRoute;

/* @changed is called each time call_route_get () changes, from the main loop */
CallRoute    *call_route_new (void (*changed) (gpointer data), gpointer data);
void          call_route_free (CallRoute *self);
/* the cards watched from now (a call's audio came on), and no longer (it went): the sound server is reached only
 * meanwhile, and the route is CALL_ROUTE_UNKNOWN again after a stop */
void          call_route_start (CallRoute *self);
void          call_route_stop (CallRoute *self);
CallRouteKind call_route_get (CallRoute *self);
