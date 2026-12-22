/* test-race: a race is deterministic. Two races on the same map with the same seed, every car driven by the AI, end
 * the same, step for step; their hashes are the golden ones (made on amd64, the same on arm64); every car finishes or
 * is timed, in a sensible time. On maps where cars used to get stuck for good (a hollow with no way out, a climb
 * missed again and again), no car stands still for long and the race ends in time. */
#include "vr-race.h"

#include <inttypes.h>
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

static const struct {
    uint64_t seed;
    VrSkill skill;
    uint64_t hash;
} golden[] = {
    { 2, VR_SKILL_STEADY, 0x7990a88d11eb4702ull },
    { 20261221, VR_SKILL_SHARP, 0x3e5a0b57c25027d7ull },
};

static uint64_t
run (const VrMap *map, uint64_t seed, VrSkill skill, uint64_t *mid, float *winner)
{
    VrRace *r = vr_race_new (map, seed, skill, true);
    vr_race_autopilot (r, true);
    *mid = 0;
    while (r->phase != VR_PHASE_DONE) {
        vr_race_step (r, NULL);
        if (r->step == VR_HZ * 30)
            *mid = vr_race_hash (r);
    }
    uint64_t h = vr_race_hash (r);
    *winner = r->finish_time[r->order[0]];
    printf ("seed %" PRIu64 ": %.1f s, winner car %d in %.1f s, hash 0x%016" PRIx64 "\n", seed, vr_race_time (r),
            r->order[0], *winner, h);
    for (int k = 0; k < VR_CARS; k++) {
        CHECK (r->finish_time[k] > 10.0f && r->finish_time[k] < 600.0f, "car %d timed %.1f s", k, r->finish_time[k]);
        CHECK (r->place[r->order[0]] == 1, "the order and the places disagree");
    }
    vr_race_free (r);
    return h;
}

/* maps a car got stuck on: region, seed */
static const struct {
    VrRegion region;
    uint32_t seed;
} hard[] = {
    { VR_REGION_OPEN, 16838 },     /* a car in a hollow, no way out: still for two minutes */
    { VR_REGION_HIGHLAND, 16838 }, /* a climb missed over and over: ten minutes */
    { VR_REGION_DELTA, 24757 },
    { VR_REGION_LAKES, 40595 },
};

static void
hard_maps (void)
{
    for (size_t i = 0; i < sizeof hard / sizeof hard[0]; i++) {
        VrMap *map = vr_map_new_in (hard[i].seed, hard[i].region);
        VrRace *r = vr_race_new (map, hard[i].seed, VR_SKILL_SHARP, true);
        vr_race_autopilot (r, true);
        float still[VR_CARS] = { 0 }, longest = 0.0f;
        while (r->phase != VR_PHASE_DONE) {
            vr_race_step (r, NULL);
            for (int k = 0; k < VR_CARS && r->phase == VR_PHASE_RACE; k++) {
                still[k] = r->finish_step[k] < 0 && vr_car_speed (&r->cars[k]) < 1.0f ? still[k] + VR_DT : 0.0f;
                if (still[k] > longest)
                    longest = still[k];
            }
        }
        printf ("region %d seed %u: %.1f s, the longest a car stood still %.1f s\n", hard[i].region, hard[i].seed,
                vr_race_time (r), longest);
        CHECK (longest < 15.0f, "region %d seed %u: a car stood still %.1f s", hard[i].region, hard[i].seed, longest);
        CHECK (vr_race_time (r) < 240.0f, "region %d seed %u: the race took %.1f s", hard[i].region, hard[i].seed,
               vr_race_time (r));
        vr_race_free (r);
        vr_map_free (map);
    }
}

int
main (void)
{
    hard_maps ();
    for (size_t i = 0; i < sizeof golden / sizeof golden[0]; i++) {
        VrMap *map = vr_map_new (golden[i].seed);
        uint64_t mid_a, mid_b;
        float win_a, win_b;
        uint64_t a = run (map, golden[i].seed, golden[i].skill, &mid_a, &win_a);
        uint64_t b = run (map, golden[i].seed, golden[i].skill, &mid_b, &win_b);
        CHECK (mid_a == mid_b, "the two races differ 30 s in");
        CHECK (a == b, "the two races ended differently");
        CHECK (win_a < 240.0f, "the winner took %.1f s", win_a);
        CHECK (a == golden[i].hash, "seed %" PRIu64 ": hash 0x%016" PRIx64 ", not the golden 0x%016" PRIx64,
               golden[i].seed, a, golden[i].hash);
        vr_map_free (map);
    }
    printf (failures ? "%d failures\n" : "all good\n", failures);
    return failures ? 1 : 0;
}
