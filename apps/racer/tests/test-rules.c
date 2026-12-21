/* test-rules: the race's rules, one by one, on the map of one seed: the countdown holds the cars; a car on a road
 * reaches the road's top speed, slower on a meadow; pins count in order only; the boost's drops are spent a press at
 * a time, a second each, three seconds at most; holding reset puts a car back on a road; the finish ends a car's race
 * and the race ends after everyone (or after the player and a wait). */
#include "vr-race.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int failures;

#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) {                                                                                                \
            printf ("FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf (__VA_ARGS__);                                                                                     \
            printf ("\n");                                                                                            \
            failures++;                                                                                               \
        }                                                                                                             \
    } while (0)

#define SEED 7

static bool
had (const VrRace *r, VrEventType type, int car)
{
    for (int i = 0; i < r->n_events; i++)
        if (r->events[i].type == type && (car < 0 || r->events[i].car == car))
            return true;
    return false;
}

static void
steps (VrRace *r, const VrCarInput *in, int n)
{
    for (int i = 0; i < n; i++)
        vr_race_step (r, in);
}

static void
countdown (const VrMap *map)
{
    VrRace *r = vr_race_new (map, SEED, VR_SKILL_STEADY, true);
    VrCarInput gas = { .throttle = 1.0f };
    float x = r->cars[0].x, z = r->cars[0].z;
    int counts = 0;
    for (int i = 0; i < VR_COUNTDOWN_STEPS - 1; i++) {
        vr_race_step (r, &gas);
        counts += had (r, VR_EV_COUNT, -1);
    }
    CHECK (r->phase == VR_PHASE_COUNTDOWN, "the countdown ended early");
    CHECK (counts == 3, "%d counts, not 3", counts);
    CHECK (r->cars[0].x == x && r->cars[0].z == z, "a car moved in the countdown");
    CHECK (vr_race_time (r) < 0.0f, "the clock ran in the countdown");
    vr_race_step (r, &gas);
    CHECK (r->phase == VR_PHASE_RACE && had (r, VR_EV_GO, -1), "no go after three seconds");
    steps (r, &gas, VR_HZ);
    CHECK (fabsf (r->cars[0].x - x) + fabsf (r->cars[0].z - z) > 2.0f, "the player's car did not move on the gas");
    vr_race_free (r);
}

/* the longest straight stretch of road: where a car can run up to speed */
static bool
long_road (const VrMap *map, VrVec2 *at, float *heading)
{
    float best = 0.0f;
    for (int ri = 0; ri < map->n_roads; ri++) {
        const VrRoad *road = &map->roads[ri];
        for (int i = 0; i + 40 < road->n; i++) {
            VrVec2 a = road->pts[i], b = road->pts[i + 40];
            float len = vr_v2_len (vr_v2_sub (b, a));
            /* straight (the chord nearly the length) and level */
            float ya = vr_map_ground (map, a.x, a.z), yb = vr_map_ground (map, b.x, b.z);
            if (len > 40.0f * VR_ROAD_SPACING * 0.97f && fabsf (ya - yb) < 0.01f && len > best) {
                bool level = true;
                for (int k = i; k <= i + 40 && level; k++)
                    level = fabsf (vr_map_ground (map, road->pts[k].x, road->pts[k].z) - ya) < 0.01f;
                if (!level)
                    continue;
                best = len;
                *at = a;
                *heading = vr_atan2 (b.z - a.z, b.x - a.x);
            }
        }
    }
    return best > 0.0f;
}

static void
speeds (const VrMap *map)
{
    VrVec2 at = { 0, 0 };
    float heading = 0.0f;
    if (!long_road (map, &at, &heading)) {
        printf ("no straight level road on this map: the speed check is skipped\n");
        return;
    }
    VrCar car = { 0 };
    vr_car_place (&car, at.x, at.z, heading, map);
    car.speed_scale = 1.0f;
    VrCarInput gas = { .throttle = 1.0f };
    float top = 0.0f;
    for (int i = 0; i < VR_HZ * 2; i++) {
        vr_car_step (&car, &gas, map);
        if (car.surface == VR_SURF_ROAD)
            top = vr_maxf (top, vr_car_speed (&car));
    }
    float road_top = vr_surface_top_speed (VR_SURF_ROAD);
    printf ("on the road: %.1f units/s after 2 s (top %.1f)\n", top, road_top);
    CHECK (top > road_top * 0.75f && top <= road_top * 1.01f, "on the road the car reached %.1f, its top is %.1f", top,
           road_top);
    CHECK (vr_surface_top_speed (VR_SURF_MEADOW) < road_top, "a meadow is as fast as a road");
    CHECK (vr_surface_top_speed (VR_SURF_SAND) < vr_surface_top_speed (VR_SURF_MEADOW), "sand is no slower");

    /* the same inputs from the same state: the same car */
    VrCar a = { 0 }, b = { 0 };
    vr_car_place (&a, at.x, at.z, heading, map);
    vr_car_place (&b, at.x, at.z, heading, map);
    a.speed_scale = b.speed_scale = 1.0f;
    for (int i = 0; i < VR_HZ * 3; i++) {
        VrCarInput in = { .throttle = 1.0f, .steer = (i / 60) % 2 ? 0.7f : -0.4f, .drift = (i / 90) % 3 == 0 };
        vr_car_step (&a, &in, map);
        vr_car_step (&b, &in, map);
    }
    CHECK (a.x == b.x && a.z == b.z && a.heading == b.heading, "two cars driven alike ended apart");
}

static VrRace *
started (const VrMap *map)
{
    VrRace *r = vr_race_new (map, SEED, VR_SKILL_STEADY, true);
    steps (r, NULL, VR_COUNTDOWN_STEPS);
    CHECK (r->phase == VR_PHASE_RACE, "not racing after the countdown");
    return r;
}

static void
pins (const VrMap *map)
{
    VrRace *r = started (map);
    VrCarInput none = { 0 };
    /* the second pin first: it does not count */
    vr_race_respawn (r, 0, map->pins[2].x, map->pins[2].z, 0.0f);
    vr_race_step (r, &none);
    CHECK (r->next_pin[0] == 1, "pin 2 counted before pin 1");
    /* the first: it does */
    vr_race_respawn (r, 0, map->pins[1].x, map->pins[1].z, 0.0f);
    vr_race_step (r, &none);
    CHECK (r->next_pin[0] == 2 && had (r, VR_EV_PIN, 0), "pin 1 did not count");
    /* each in turn to the last: the car finishes */
    for (int k = 2; k < map->n_pins; k++) {
        vr_race_respawn (r, 0, map->pins[k].x, map->pins[k].z, 0.0f);
        vr_race_step (r, &none);
        CHECK (r->next_pin[0] == k + 1, "pin %d did not count", k);
    }
    CHECK (r->finish_step[0] >= 0 && had (r, VR_EV_FINISH, 0), "no finish after the last pin");
    CHECK (r->place[0] == 1, "first over the line but placed %d", r->place[0]);
    float t = r->finish_time[0];
    CHECK (fabsf (t - vr_race_time (r)) < 1e-4f, "the finish time is not the clock's");
    /* the race goes on for the others, then ends VR_AFTER_FINISH later at most */
    int n = 0;
    while (r->phase != VR_PHASE_DONE && n < (int) (VR_AFTER_FINISH * VR_HZ) + 2) {
        vr_race_step (r, NULL);
        n++;
    }
    CHECK (r->phase == VR_PHASE_DONE, "the race did not end %.0f s after the player finished", VR_AFTER_FINISH);
    CHECK (r->place[0] == 1 && r->order[0] == 0, "the winner lost the place");
    for (int k = 1; k < VR_CARS; k++)
        CHECK (r->finish_time[k] > t, "car %d was timed ahead of the winner", k);
    vr_race_free (r);
}

static void
boost (const VrMap *map)
{
    VrRace *r = started (map);
    VrCarInput gas = { .throttle = 1.0f }, press = { .throttle = 1.0f, .boost = true };
    r->drops[0] = 0.0f;
    vr_race_step (r, &press);
    CHECK (r->cars[0].boost_left <= 0.0f, "a boost without a drop");
    vr_race_step (r, &gas);
    r->drops[0] = 3.0f;
    vr_race_step (r, &press);
    CHECK (fabsf (r->drops[0] - 2.0f) < 0.05f && had (r, VR_EV_BOOST, 0), "a press did not spend one drop");
    CHECK (r->cars[0].boost_left > 0.95f, "a drop gave %.2f s of boost", r->cars[0].boost_left);
    vr_race_step (r, &press);
    CHECK (fabsf (r->drops[0] - 2.0f) < 0.05f, "holding the button spent another drop");
    vr_race_step (r, &gas);
    vr_race_step (r, &press);
    vr_race_step (r, &gas);
    vr_race_step (r, &press);
    CHECK (r->drops[0] < 0.1f, "three presses left %.2f drops", r->drops[0]);
    CHECK (r->cars[0].boost_left <= 3.0f + 1e-4f && r->cars[0].boost_left > 2.5f, "%.2f s of boost from three drops",
           r->cars[0].boost_left);
    vr_race_free (r);
}

static void
reset (const VrMap *map)
{
    VrRace *r = started (map);
    VrCarInput hold = { .reset = true }, none = { 0 };
    /* away from the roads: the start pin's way, then off into the country */
    int resets = 0;
    for (int i = 0; i < VR_HZ / 4; i++) {
        vr_race_step (r, &hold);
        resets += had (r, VR_EV_RESET, 0);
    }
    vr_race_step (r, &none);
    CHECK (resets == 0, "a quarter of a second's hold reset the car");
    for (int i = 0; i < VR_HZ; i++) {
        vr_race_step (r, &hold);
        resets += had (r, VR_EV_RESET, 0);
    }
    CHECK (resets == 1, "a second's hold reset the car %d times", resets);
    VrVec2 dir;
    VrVec2 road = vr_map_nearest_road (map, r->cars[0].x, r->cars[0].z, &dir);
    CHECK (vr_v2_len (vr_v2_sub (road, vr_v2 (r->cars[0].x, r->cars[0].z))) < 8.0f, "the reset car is off the road");
    vr_race_free (r);
}

int
main (void)
{
    VrMap *map = vr_map_new (SEED);
    countdown (map);
    speeds (map);
    pins (map);
    boost (map);
    reset (map);
    vr_map_free (map);
    printf (failures ? "%d failures\n" : "all good\n", failures);
    return failures ? 1 : 0;
}
