/* test-mapgen: a seed is always the same map, on every device (the golden hashes were made on amd64 and hold on
 * arm64), different seeds make different maps, and every map can be raced: each pin can be driven to from the start
 * and from the pin before it; maps whose first try left too little room for the course (one with a pin or two) are
 * made again until it has every pin. */
#include "vr-map.h"
#include "vr-route.h"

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
    uint64_t hash;
} golden[] = {
    { 1, 0xecf843920b825543ull },
    { 2, 0xa7214f70c034b8d8ull },
    { 20261221, 0x9a2bc01b464880d3ull },
};

/* seeds whose land first came out with too short a course, each region's */
static const struct {
    VrRegion region;
    uint32_t seed;
} short_first[] = {
    { VR_REGION_OPEN, 71272 },    { VR_REGION_OPEN, 554331 },  { VR_REGION_MEADOW, 182138 },
    { VR_REGION_DELTA, 31677 },   { VR_REGION_DELTA, 56433 },  { VR_REGION_DUNES, 483060 },
    { VR_REGION_LAKES, 1 },       { VR_REGION_LAKES, 39596 },  { VR_REGION_HIGHLAND, 71272 },
};

static void
full_courses (void)
{
    for (size_t i = 0; i < sizeof short_first / sizeof short_first[0]; i++) {
        VrMap *a = vr_map_new_in (short_first[i].seed, short_first[i].region);
        VrMap *b = vr_map_new_in (short_first[i].seed, short_first[i].region);
        printf ("region %d seed %u: %d pins\n", short_first[i].region, short_first[i].seed, a->n_pins);
        CHECK (a->n_pins == 9, "region %d seed %u: %d pins", short_first[i].region, short_first[i].seed, a->n_pins);
        CHECK (vr_map_hash (a) == vr_map_hash (b), "region %d seed %u made two different maps", short_first[i].region,
               short_first[i].seed);
        vr_map_free (a);
        vr_map_free (b);
    }
}

int
main (void)
{
    full_courses ();
    uint64_t seen[16];
    int n_seen = 0;
    for (size_t i = 0; i < sizeof golden / sizeof golden[0]; i++) {
        uint64_t seed = golden[i].seed;
        VrMap *a = vr_map_new (seed), *b = vr_map_new (seed);
        uint64_t ha = vr_map_hash (a), hb = vr_map_hash (b);
        printf ("seed %" PRIu64 ": hash 0x%016" PRIx64 ", %d pins, %d roads, %d ramps, %d trees, %d houses\n", seed, ha,
                a->n_pins, a->n_roads, a->n_ramps, a->n_trees, a->n_houses);
        CHECK (ha == hb, "seed %" PRIu64 " made two different maps", seed);
        CHECK (ha == golden[i].hash, "seed %" PRIu64 ": hash 0x%016" PRIx64 ", not the golden 0x%016" PRIx64, seed, ha,
               golden[i].hash);
        for (int k = 0; k < n_seen; k++)
            CHECK (seen[k] != ha, "two seeds made the same map");
        seen[n_seen++] = ha;

        CHECK (a->n_pins >= 6, "only %d pins", a->n_pins);
        CHECK (a->n_roads >= 3, "only %d roads", a->n_roads);
        CHECK (a->n_trees >= 200, "only %d trees", a->n_trees);
        CHECK (a->n_houses >= 8, "only %d houses", a->n_houses);

        /* every pin can be reached: from the start, and from the pin before it */
        VrRoutes *r = vr_routes_new (a);
        for (int k = 1; k < a->n_pins; k++) {
            int32_t from_start = vr_routes_dist_exact (r, k, a->grid[0].x, a->grid[0].z);
            int32_t from_last = vr_routes_dist_exact (r, k, a->pins[k - 1].x, a->pins[k - 1].z);
            CHECK (from_start != VR_UNREACHABLE, "seed %" PRIu64 ": pin %d cannot be reached from the start", seed, k);
            CHECK (from_last != VR_UNREACHABLE, "seed %" PRIu64 ": pin %d cannot be reached from pin %d", seed, k,
                   k - 1);
        }
        /* the start grid is on the road, level */
        float pole = vr_map_ground (a, a->grid[0].x, a->grid[0].z);
        for (int s = 0; s < VR_GRID_SLOTS; s++) {
            CHECK (vr_map_surface (a, a->grid[s].x, a->grid[s].z) == VR_SURF_ROAD,
                   "seed %" PRIu64 ": grid slot %d is off the road", seed, s);
            CHECK (vr_absf (vr_map_ground (a, a->grid[s].x, a->grid[s].z) - pole) < 0.01f,
                   "seed %" PRIu64 ": grid slot %d is not level with the pole", seed, s);
        }
        vr_routes_free (r);
        vr_map_free (a);
        vr_map_free (b);
    }
    printf (failures ? "%d failures\n" : "all good\n", failures);
    return failures ? 1 : 0;
}
