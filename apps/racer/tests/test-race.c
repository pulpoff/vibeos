/* test-race: a race is deterministic. Two races on the same map with the same seed, every car driven by the AI, end
 * the same, step for step; their hashes are the golden ones (made on amd64, the same on arm64); every car finishes or
 * is timed, in a sensible time. On maps where cars used to get stuck for good (a hollow with no way out, a climb
 * missed again and again), no car stands still for long and the race ends in time. A car put back (a reset, the
 * AI's or the player's) is never in the water nor off the map: after every reset in these races, and put back on
 * purpose into the sea, a lake, a ford and past the map's edge. */
#include "vr-race.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

static int failures, resets_checked;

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

/* in the water: in it (shallow or deep), or under its face (a road or the sand going under it); or off the map */
static bool
wet (const VrMap *map, float x, float z, float y)
{
    if (x < 3.0f || z < 3.0f || x > VR_MAP_SIZE - 3.0f || z > VR_MAP_SIZE - 3.0f)
        return true;
    VrSurface s = vr_map_surface (map, x, z);
    return s == VR_SURF_SHALLOW || s == VR_SURF_DEEP || (vr_map_field (map, x, z) < VR_WATER_F && y < VR_WATER_Y);
}

/* the cars the last step put back */
static void
check_resets (const VrRace *r, const char *what)
{
    for (int e = 0; e < r->n_events; e++) {
        if (r->events[e].type != VR_EV_RESET)
            continue;
        const VrCar *c = &r->cars[r->events[e].car];
        resets_checked++;
        CHECK (!wet (r->map, c->x, c->z, c->y), "%s, %.1f s: car %d put back at (%.1f, %.1f), in the water or off the map",
               what, vr_race_time (r), r->events[e].car, c->x, c->z);
    }
}

static uint64_t
run (const VrMap *map, uint64_t seed, VrSkill skill, uint64_t *mid, float *winner)
{
    VrRace *r = vr_race_new (map, seed, skill, true);
    vr_race_autopilot (r, true);
    *mid = 0;
    while (r->phase != VR_PHASE_DONE) {
        vr_race_step (r, NULL);
        check_resets (r, "a golden race");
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

/* maps a car got stuck on: region, seed, and how many races (race seeds) to judge it by: one, or the median of
 * several where a single race is chance (one race of Highland 16838 took 182 s and the next version's 600 s, with
 * the same median) */
static const struct {
    VrRegion region;
    uint32_t seed;
    int races;
} hard[] = {
    { VR_REGION_OPEN, 16838, 1 },      /* a car in a hollow, no way out: still for two minutes */
    { VR_REGION_HIGHLAND, 16838, 12 }, /* a climb missed over and over: ten minutes; a car put back in the sea */
    { VR_REGION_DELTA, 24757, 1 },
    { VR_REGION_LAKES, 40595, 1 },
};

static int
cmp_float (const void *a, const void *b)
{
    float x = *(const float *) a, y = *(const float *) b;
    return (x > y) - (x < y);
}

static void
hard_maps (void)
{
    for (size_t i = 0; i < sizeof hard / sizeof hard[0]; i++) {
        VrMap *map = vr_map_new_in (hard[i].seed, hard[i].region);
        float times[16];
        int n = hard[i].races;
        for (int s = 0; s < n; s++) {
            /* the map's seed, then others */
            uint64_t seed = s == 0 ? hard[i].seed : (uint64_t) s * 7919u;
            VrRace *r = vr_race_new (map, seed, VR_SKILL_SHARP, true);
            vr_race_autopilot (r, true);
            float still[VR_CARS] = { 0 }, longest = 0.0f;
            while (r->phase != VR_PHASE_DONE) {
                vr_race_step (r, NULL);
                check_resets (r, "a hard map's race");
                for (int k = 0; k < VR_CARS && r->phase == VR_PHASE_RACE; k++) {
                    still[k] = r->finish_step[k] < 0 && vr_car_speed (&r->cars[k]) < 1.0f ? still[k] + VR_DT : 0.0f;
                    if (still[k] > longest)
                        longest = still[k];
                }
            }
            times[s] = vr_race_time (r);
            printf ("region %d seed %u race %" PRIu64 ": %.1f s, the longest a car stood still %.1f s\n", hard[i].region,
                    hard[i].seed, seed, times[s], longest);
            CHECK (longest < 15.0f, "region %d seed %u race %" PRIu64 ": a car stood still %.1f s", hard[i].region,
                   hard[i].seed, seed, longest);
            vr_race_free (r);
        }
        qsort (times, (size_t) n, sizeof (float), cmp_float);
        float median = n % 2 ? times[n / 2] : 0.5f * (times[n / 2 - 1] + times[n / 2]);
        /* one race in four minutes; of several, half in under seven */
        float most = n == 1 ? 240.0f : 400.0f;
        if (n > 1)
            printf ("region %d seed %u: the median of %d races %.1f s\n", hard[i].region, hard[i].seed, n, median);
        CHECK (median < most, "region %d seed %u: the race%s took %.1f s", hard[i].region, hard[i].seed,
               n == 1 ? "" : "s' median", median);
        vr_map_free (map);
    }
}

/* cars put back on purpose where no car may be put: the AI's way (vr_race_respawn, at a point in the water or past
 * the edge) and the player's (the reset held, from the water, onto the nearest road, which is in the water there:
 * Highland 16838's shore at (325.2, 337.7), a delta's fords) */
static void
put_back (VrRegion region, uint32_t seed)
{
    VrMap *map = vr_map_new_in (seed, region);
    VrRace *r = vr_race_new (map, seed, VR_SKILL_SHARP, true);
    while (r->phase != VR_PHASE_RACE)
        vr_race_step (r, NULL);
    char what[64];
    snprintf (what, sizeof what, "region %d seed %u, put back", region, seed);
    /* every 17th cell in the water, and past the edges */
    int tried = 0;
    for (int c = 0; c < VR_MAP_N * VR_MAP_N; c += 17) {
        float x = ((float) (c % VR_MAP_N) + 0.5f) * VR_CELL, z = ((float) (c / VR_MAP_N) + 0.5f) * VR_CELL;
        if (vr_map_field (map, x, z) >= VR_WATER_F)
            continue;
        vr_race_respawn (r, 1, x, z, (float) (c % 7));
        check_resets (r, what);
        r->n_events = 0;
        tried++;
    }
    const float edge[][2] = { { -5.0f, 100.0f }, { 100.0f, -5.0f }, { VR_MAP_SIZE + 5.0f, 200.0f }, { 200.0f, VR_MAP_SIZE },
                              { 1.0f, 1.0f } };
    for (size_t e = 0; e < sizeof edge / sizeof edge[0]; e++) {
        vr_race_respawn (r, 1, edge[e][0], edge[e][1], 0.0f);
        check_resets (r, what);
        r->n_events = 0;
    }
    /* the player's reset from the water near a road (where the road is in the water too: a ford, a shore), and from
     * the place on Highland 16838 a car was put back in the sea from, again and again */
    VrVec2 from[24];
    int n_from = 0;
    if (region == VR_REGION_HIGHLAND && seed == 16838)
        from[n_from++] = vr_v2 (326.0f, 336.9f);
    for (int c = 0; c < VR_MAP_N * VR_MAP_N && n_from < 24; c += 7) {
        VrVec2 p = vr_v2 (((float) (c % VR_MAP_N) + 0.5f) * VR_CELL, ((float) (c / VR_MAP_N) + 0.5f) * VR_CELL);
        VrVec2 q = vr_map_nearest_road (map, p.x, p.z, NULL);
        if (wet (map, p.x, p.z, vr_map_ground (map, p.x, p.z)) && vr_v2_len (vr_v2_sub (q, p)) < 6.0f &&
            (n_from == 0 || vr_v2_len (vr_v2_sub (from[n_from - 1], p)) > 20.0f))
            from[n_from++] = p;
    }
    for (int f = 0; f < n_from; f++) {
        vr_car_place (&r->cars[0], from[f].x, from[f].z, 0.0f, map);
        VrCarInput hold = { .reset = true };
        r->reset_hold[0] = 0.0f;
        for (int t = 0; t < VR_HZ * 6 / 10; t++) {
            vr_race_step (r, &hold);
            check_resets (r, what);
        }
        CHECK (r->reset_hold[0] < 0.0f, "%s: the player's reset from (%.1f, %.1f) did not happen", what, from[f].x,
               from[f].z);
    }
    printf ("region %d seed %u: put back from %d places in the water, 5 past the edge, the player from %d in the "
            "water by a road\n", region, seed, tried, n_from);
    vr_race_free (r);
    vr_map_free (map);
}

int
main (void)
{
    put_back (VR_REGION_HIGHLAND, 16838);
    put_back (VR_REGION_DELTA, 24757);
    put_back (VR_REGION_DUNES, 2);
    put_back (VR_REGION_LAKES, 40595);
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
    printf ("%d cars put back checked\n", resets_checked);
    printf (failures ? "%d failures\n" : "all good\n", failures);
    return failures ? 1 : 0;
}
