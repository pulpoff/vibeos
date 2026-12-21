/* test-race: a race is deterministic. Two races on the same map with the same seed, every car driven by the AI, end
 * the same, step for step; their hashes are the golden ones (made on amd64, the same on arm64); every car finishes or
 * is timed, in a sensible time. */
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
    { 2, VR_SKILL_STEADY, 0x96e3e262df8ef153ull },
    { 20261221, VR_SKILL_SHARP, 0x80f6ac4be10b91f6ull },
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

int
main (void)
{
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
