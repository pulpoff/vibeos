/* vr-car: one car's arcade physics, a fixed step at a time.
 *
 * A car is a puck on the map's ground with a heading: it drives at the speed its surface allows, its sideways slide
 * damped by the surface's grip (by much less while the hand brake is held: a drift), and it turns faster the faster
 * it goes, up to a point. Off a terrace's edge it flies, with a little steering in the air; into an edge higher than
 * it climbs it stops as at a wall, sliding along it. Trees, houses and deep water stop it the same way. The body's
 * springs are the renderer's (vr-render.c): nothing here depends on them.
 *
 * The step is VR_DT; with the same inputs from the same state it ends in the same state on every device
 * (vr-math.h). */
#pragma once

#include "vr-map.h"

#include <stdbool.h>
#include <stdint.h>

#define VR_HZ 120
#define VR_DT (1.0f / VR_HZ)
#define VR_CAR_RADIUS 1.15f
#define VR_CAR_LENGTH 2.6f
#define VR_GRAVITY 32.0f

typedef struct {
    float steer;                        /* -1 left .. 1 right */
    float throttle;                     /* 0 .. 1 */
    float brake;                        /* 0 .. 1; at a standstill, reverse */
    bool drift;                         /* the hand brake */
    bool boost;                         /* held: the race spends a drop on its press */
    bool reset;                         /* held: back on the road (the race times the hold) */
} VrCarInput;

typedef enum {
    VR_HIT_NONE,
    VR_HIT_WALL,                        /* an edge, a ramp's side, the deep water */
    VR_HIT_OBSTACLE,                    /* a tree or a house */
} VrHit;

typedef struct {
    float x, z, y;                      /* y: the car's underside */
    float heading;                      /* radians; forward is (cos, sin) */
    float vx, vz, vy;
    float yaw_rate;
    bool airborne;
    float air_time;
    VrSurface surface;
    bool drifting;                      /* sliding with the hand brake on */
    float slip;                         /* the sideways speed */
    float boost_left;                   /* seconds of boost still to run */
    float speed_scale;                  /* the driver's top speed, 1 for the player */
    float smudge;                       /* seconds left of a bump's smudge */

    /* what happened in the last step, for the sounds and the race */
    VrHit hit;
    float hit_speed;
    bool jumped, landed, splashed;
    float land_speed;
} VrCar;

void  vr_car_place (VrCar *car, float x, float z, float heading, const VrMap *map);
void  vr_car_step  (VrCar *car, const VrCarInput *in, const VrMap *map);
/* the speed along the heading (negative backwards) and the whole speed */
float vr_car_forward_speed (const VrCar *car);
float vr_car_speed (const VrCar *car);
/* the top speed of a surface, unboosted */
float vr_surface_top_speed (VrSurface s);
