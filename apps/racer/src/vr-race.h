/* vr-race: a race on a map: six cars, the pins in order, ink lines and boost drops, the standings.
 *
 * The rules:
 *   - three seconds of countdown, the cars held on the grid; then the clock runs
 *   - a car collects the next pin by driving through its circle (VR_PIN_RADIUS); any way there counts
 *   - every car draws an ink line behind it while its wheels are down; it fades in VR_INK_LIFE seconds
 *   - inside a rival's fresh line (a quarter of a second to three and a half seconds old), going its way, a car
 *     fills its boost fast; drifting fills it slowly; the boost holds three drops
 *   - a press of boost spends one drop for a second of boost (presses add up, three seconds at most)
 *   - bumps smudge both cars for a moment: a little less top speed, nothing broken
 *   - holding reset half a second puts the car back on the nearest road, facing the way to its next pin
 *   - the race is over when every car has finished, or VR_AFTER_FINISH seconds after the player has; the rest are
 *     timed from how far they still had to go
 * Everything is in fixed steps (vr-car.h) and deterministic: the same map, seed and inputs give the same race.
 *
 * The AI drivers (vr-ai.c) drive A* ways to their next pin, weighed by their skill: relaxed ones keep to the roads
 * and never jump if they can help it, sharp ones cut across meadows and off edges, brake later and drift. */
#pragma once

#include "vr-car.h"
#include "vr-map.h"
#include "vr-route.h"

#include <stdbool.h>
#include <stdint.h>

#define VR_CARS 6
#define VR_PIN_RADIUS 5.5f
#define VR_INK_POINTS 160
#define VR_INK_LIFE 6.0f
#define VR_INK_SPACING 0.6f
#define VR_DROPS 3
#define VR_COUNTDOWN_STEPS (3 * VR_HZ)
#define VR_AFTER_FINISH 12.0f
#define VR_PLAYER_SLOT 3

typedef enum {
    VR_SKILL_RELAXED,
    VR_SKILL_STEADY,
    VR_SKILL_SHARP,
} VrSkill;

typedef enum {
    VR_PHASE_COUNTDOWN,
    VR_PHASE_RACE,
    VR_PHASE_DONE,                      /* the results */
} VrPhase;

typedef enum {
    VR_EV_COUNT,                        /* value: 3, 2, 1 */
    VR_EV_GO,
    VR_EV_PIN,                          /* value: the pin collected */
    VR_EV_FINISH,                       /* value: the place */
    VR_EV_BOOST,
    VR_EV_DROP,                         /* a drop filled */
    VR_EV_BUMP,                         /* value: how hard */
    VR_EV_JUMP,
    VR_EV_LAND,                         /* value: how hard */
    VR_EV_SPLASH,
    VR_EV_RESET,
    VR_EV_DONE,
} VrEventType;

typedef struct {
    VrEventType type;
    int car;
    float value;
} VrEvent;

typedef struct {
    float x, z, y;
    float dx, dz;                       /* the way the car went */
    int32_t step;
} VrInkPoint;

typedef struct {
    VrInkPoint pts[VR_INK_POINTS];      /* a ring, oldest at (head - count) */
    int head, count;
    float travel;                       /* since the last point */
    bool gap;                           /* the next point starts a new stroke (after a jump or a reset) */
    uint8_t stroke[VR_INK_POINTS];      /* the stroke each point is in */
    uint8_t stroke_now;
} VrInk;

typedef struct {
    VrSkill skill;
    VrRouteStyle style;
    float throttle;                     /* its usual throttle */
    float care;                         /* how early it slows for a bend: 1 average */
    float boost_will;                   /* how readily it spends a drop on a straight */
    bool drifts;

    VrVec2 *path;
    int n_path, path_pin, path_i;
    int32_t replan_step;
    float stuck, reverse, reverse_steer;
    int32_t best_dist, best_step;
    int stalls;                         /* put on again along its way on this leg: further each time */
    float lost;                         /* seconds with no way to the pin from where it is */
    uint64_t rng;
    bool boost_was;
} VrDriver;

typedef struct {
    const VrMap *map;
    VrRoutes *routes;
    uint64_t seed;
    int player;                         /* the player's car, -1 in a demo */
    VrCar cars[VR_CARS];
    VrDriver drivers[VR_CARS];
    bool ai[VR_CARS];                   /* driven by vr-ai.c (the player's car too, on autopilot) */
    VrInk ink[VR_CARS];
    int next_pin[VR_CARS];              /* map->n_pins: finished */
    int32_t finish_step[VR_CARS];       /* -1 not yet */
    float finish_time[VR_CARS];         /* the results' times, also of those timed by distance */
    float drops[VR_CARS];
    bool boost_held[VR_CARS];
    float reset_hold[VR_CARS];
    bool riding[VR_CARS];
    int order[VR_CARS];                 /* the standings: cars, leader first */
    int place[VR_CARS];                 /* each car's place, 1 .. VR_CARS */
    int32_t step;                       /* since the countdown began */
    int32_t player_done_step;
    VrPhase phase;
    VrEvent events[64];                 /* the last step's */
    int n_events;
    /* the look of each car */
    int body[VR_CARS], colour[VR_CARS], pattern[VR_CARS];
    bool solo;                          /* car 0 alone: the rest stand still where nothing meets them (targets) */
} VrRace;

VrRace   *vr_race_new      (const VrMap *map, uint64_t seed, VrSkill skill, bool with_player);
void      vr_race_free     (VrRace *race);
/* one step; `input` is the player's (ignored in a demo or on autopilot) */
void      vr_race_step     (VrRace *race, const VrCarInput *input);
/* the race clock: seconds since the start (negative in the countdown) */
float     vr_race_time     (const VrRace *race);
/* a hash of the race's whole state, for the tests */
uint64_t  vr_race_hash     (const VrRace *race);
/* the player's car driven by the AI from now on (the demo behind the menus, the tests), or not */
void      vr_race_autopilot (VrRace *race, bool on);

/* the player's car in the garage's look; the rivals keep clear of its colour and pattern */
void      vr_race_set_look (VrRace *race, int body, int colour, int pattern);

/* the map's target time: the sharpest AI alone on it, from the player's place on the grid with the player's car, to
 * the finish (from how far it still had to go, if it never gets there in 400 s). Deterministic, some tenths of a
 * second of a phone's core. The stamps' times are made from it (vr-atlas.h). */
float     vr_race_target_time (const VrMap *map, uint64_t seed);

/* puts car k at (x, z) facing `heading`, stopped: a reset */
void      vr_race_respawn  (VrRace *race, int k, float x, float z, float heading);

/* vr-ai.c */
void      vr_driver_init   (VrDriver *d, VrSkill skill, uint64_t seed);
void      vr_driver_free   (VrDriver *d);
void      vr_driver_input  (VrRace *race, int car, VrCarInput *in);
