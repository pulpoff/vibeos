/* test-ramps: on many maps of every region (and the maps a tablet showed broken ramps on), roads and ramps are drawn
 * as they are driven, and drawn where they can be seen:
 *   - a road's surface, as vr-mesh.c's triangles have it, is where a car's wheels are (vr_map_ground) all over the road,
 *     and no land is over it: a road goes on up a terrace's edge as one incline, never cut, never under the ground
 *     (outside the water, which goes over a ford); so are the shoulders beside an incline;
 *   - a ramp alone is above the land all over it (its slope ends before the terrace's edge, the edge is under its
 *     top), its slope's triangles are where a car's wheels are, and a car never goes through it;
 *   - no ramp alone overlaps another ramp, and no cell has more ramps than it has room for (each would be lost to the
 *     wheels). */
#include "vr-map.h"
#include "vr-mesh.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, reported;

#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) {                                                                                                \
            failures++;                                                                                               \
            if (reported++ < 40) {                                                                                    \
                printf ("FAIL %s:%d: ", __FILE__, __LINE__);                                                          \
                printf (__VA_ARGS__);                                                                                 \
                printf ("\n");                                                                                        \
            }                                                                                                         \
        }                                                                                                             \
    } while (0)

/* the triangles of one material by the cells they cover, to find the highest over a point */
#define GRID 8.0f
#define GN ((int) (VR_MAP_SIZE / GRID) + 1)
typedef struct {
    const VrVert *v;
    int *start, *items;
} Tris;

static void
tris_index (Tris *t, const VrVerts *verts, uint8_t mat)
{
    int *count = calloc (GN * GN + 1, sizeof (int));
    t->v = verts->v;
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i + 2 < verts->n; i += 3) {
            const VrVert *p = &verts->v[i];
            if (p[0].c[3] != mat)
                continue;
            float lx = fminf (p[0].x, fminf (p[1].x, p[2].x)), hx = fmaxf (p[0].x, fmaxf (p[1].x, p[2].x));
            float lz = fminf (p[0].z, fminf (p[1].z, p[2].z)), hz = fmaxf (p[0].z, fmaxf (p[1].z, p[2].z));
            int i0 = (int) fmaxf (lx / GRID, 0), i1 = (int) fminf (hx / GRID, GN - 1);
            int j0 = (int) fmaxf (lz / GRID, 0), j1 = (int) fminf (hz / GRID, GN - 1);
            for (int j = j0; j <= j1; j++)
                for (int k = i0; k <= i1; k++) {
                    int c = j * GN + k;
                    if (pass == 0)
                        count[c + 1]++;
                    else
                        t->items[count[c]++] = (int) i;
                }
        }
        if (pass == 0) {
            for (int c = 0; c < GN * GN; c++)
                count[c + 1] += count[c];
            t->start = malloc (sizeof (int) * (GN * GN + 1));
            memcpy (t->start, count, sizeof (int) * (GN * GN + 1));
            t->items = malloc (sizeof (int) * (size_t) (count[GN * GN] + 1));
        }
    }
    free (count);
}

static void
tris_free (Tris *t)
{
    free (t->start);
    free (t->items);
}

/* the highest of the triangles over (x, z), or -1e9 (on their edges as vr-mapgen.c's barycentric has them) */
static float
tris_y (const Tris *t, float x, float z)
{
    int c = (int) (z / GRID) * GN + (int) (x / GRID);
    float best = -1e9f;
    for (int k = t->start[c]; k < t->start[c + 1]; k++) {
        const VrVert *p = &t->v[t->items[k]];
        float ax = p[1].x - p[0].x, az = p[1].z - p[0].z, bx = p[2].x - p[0].x, bz = p[2].z - p[0].z;
        float d = ax * bz - bx * az;
        if (fabsf (d) < 1e-9f)
            continue;
        float dx = x - p[0].x, dz = z - p[0].z;
        float u = (dx * bz - bx * dz) / d, v = (ax * dz - dx * az) / d;
        if (u < -1e-5f || v < -1e-5f || u + v > 1.0f + 1e-5f)
            continue;
        best = fmaxf (best, p[0].y + (p[1].y - p[0].y) * u + (p[2].y - p[0].y) * v);
    }
    return best;
}

static float
land_y (const VrMap *map, float x, float z)
{
    return vr_land_y (vr_map_field (map, x, z));
}

static long checked_road, checked_ramp, checked_shoulder, beside;

static void
check_map (const VrMap *map, const char *name)
{
    CHECK (map->ramp_cell_full == 0, "%s: %d times a cell had no room for a ramp", name, map->ramp_cell_full);
    CHECK (map->n_ramps < VR_MAX_RAMPS, "%s: as many ramps as there is room for (%d)", name, map->n_ramps);
    VrVerts verts = { 0 };
    vr_mesh_roads (map, &verts);
    Tris road, slope;
    tris_index (&road, &verts, VR_MAT_ROAD);
    tris_index (&slope, &verts, VR_MAT_RAMP);

    /* the roads: along every stretch between two points, across the road, a quarter unit apart */
    for (int ri = 0; ri < map->n_roads; ri++) {
        const VrRoad *r = &map->roads[ri];
        int worst_i = -1;
        float worst = 0.0f;
        for (int i = 0; i + 1 < r->n; i++)
            for (float t = 0.01f; t < 1.0f; t += 0.17f)
                for (float w = 0.02f; w <= 0.98f; w += 0.04f) {
                    /* in the quad between the two points, from its left edge to its right (not on its end, where a
                     * point may be in neither of its triangles by a rounding) */
                    VrVec2 a = vr_v2_add (vr_v2_scale (r->pts[i], 1.0f - t), vr_v2_scale (r->pts[i + 1], t));
                    VrVec2 sa = vr_v2_add (vr_v2_scale (r->side[i], 1.0f - t), vr_v2_scale (r->side[i + 1], t));
                    float x = a.x + sa.x * VR_ROAD_HALF * (1.0f - 2.0f * w), z = a.z + sa.z * VR_ROAD_HALF * (1.0f - 2.0f * w);
                    if (x < 1.0f || z < 1.0f || x > VR_MAP_SIZE - 1.0f || z > VR_MAP_SIZE - 1.0f)
                        continue;
                    float drawn = tris_y (&road, x, z) - 0.05f, wheels = vr_map_ground (map, x, z);
                    /* (an incline's shoulder, a road's ramp, over another road's edge where two meet) */
                    float shoulder = tris_y (&slope, x, z) - 0.02f;
                    float land = land_y (map, x, z);
                    bool water = vr_map_field (map, x, z) < VR_WATER_F;
                    checked_road++;
                    /* what is seen there, the road or the land over it, is what the wheels are on (where two roads
                     * meet, the higher is both) */
                    float off = fabsf (fmaxf (fmaxf (drawn, shoulder), land) - wheels);
                    if (off > worst) {
                        worst = off;
                        worst_i = i;
                    }
                    if (water || land <= drawn + 0.01f)
                        continue;
                    /* the land over the road: only a terrace beside it, that its middle does not go onto near here
                     * (the road runs along its foot and does not climb it), never one it goes up or down */
                    float middle = -1.0f;
                    for (int j = (i > 4 ? i - 4 : 0); j <= (i + 5 < r->n ? i + 5 : r->n - 1); j++)
                        middle = fmaxf (middle, land_y (map, r->pts[j].x, r->pts[j].z));
                    beside++;
                    CHECK (land > middle + 0.01f,
                           "%s: road %d at (%.1f, %.1f): the land (%.2f) over the road (%.2f) where it climbs", name,
                           ri, x, z, land, drawn);
                }
        if (worst > 0.02f) {
            const VrVec2 p = r->pts[worst_i];
            CHECK (false, "%s: road %d near (%.1f, %.1f): drawn and driven on %.3f apart", name, ri, p.x, p.z, worst);
        }
        /* an incline's shoulders, the ramp up onto it from the side: what is seen there is what is driven on too */
        worst = 0.0f;
        for (int i = 0; i + 1 < r->n; i++) {
            if (!r->ramp[i])
                continue;
            for (float t = 0.01f; t < 1.0f; t += 0.17f)
                for (float u = 0.02f; u <= 0.98f; u += 0.08f)
                    for (int side = -1; side <= 1; side += 2) {
                        VrVec2 a = vr_v2_add (vr_v2_scale (r->pts[i], 1.0f - t), vr_v2_scale (r->pts[i + 1], t));
                        VrVec2 sa = vr_v2_add (vr_v2_scale (r->side[i], 1.0f - t), vr_v2_scale (r->side[i + 1], t));
                        float w = (float) side * (VR_ROAD_HALF + VR_ROAD_SHOULDER * u);
                        float x = a.x + sa.x * w, z = a.z + sa.z * w;
                        if (x < 1.0f || z < 1.0f || x > VR_MAP_SIZE - 1.0f || z > VR_MAP_SIZE - 1.0f)
                            continue;
                        float seen = fmaxf (fmaxf (tris_y (&slope, x, z) - 0.02f, tris_y (&road, x, z) - 0.05f),
                                            land_y (map, x, z));
                        float off = fabsf (seen - vr_map_ground (map, x, z));
                        checked_shoulder++;
                        if (off > worst) {
                            worst = off;
                            worst_i = i;
                        }
                    }
        }
        if (worst > 0.02f) {
            const VrVec2 p = r->pts[worst_i];
            CHECK (false, "%s: road %d near (%.1f, %.1f): its shoulder drawn and driven on %.3f apart", name, ri, p.x,
                   p.z, worst);
        }
    }

    /* the ramps alone: their slope and top, a quarter unit apart */
    for (int k = 0; k < map->n_ramps; k++) {
        const VrRamp *r = &map->ramps[k];
        if (r->road >= 0)
            continue;
        VrVec2 side = vr_v2 (-r->dir.z, r->dir.x);
        float buried = 0.0f, lost = 0.0f, off = 0.0f;
        int overlaps = 0;
        for (float a = 0.1f; a < r->len + r->flat - 0.05f; a += 0.25f)
            for (float s = -r->half_w + 0.1f; s <= r->half_w - 0.1f; s += 0.25f) {
                VrVec2 p = vr_v2_add (r->low, vr_v2_add (vr_v2_scale (r->dir, a), vr_v2_scale (side, s)));
                float ry = vr_ramp_y (map, r, p.x, p.z);
                if (ry < 0.0f)
                    continue;
                checked_ramp++;
                buried = fmaxf (buried, land_y (map, p.x, p.z) - ry);
                lost = fmaxf (lost, ry - vr_map_ground (map, p.x, p.z));
                if (a < r->len - 0.1f)
                    off = fmaxf (off, fabsf (tris_y (&slope, p.x, p.z) - 0.02f - ry));
                for (int j = 0; j < map->n_ramps; j++)
                    overlaps += j != k && vr_ramp_y (map, &map->ramps[j], p.x, p.z) >= 0.0f;
            }
        CHECK (buried <= 0.001f, "%s: ramp %d at (%.1f, %.1f): the land %.2f over it", name, k, r->low.x, r->low.z,
               buried);
        CHECK (lost <= 0.001f, "%s: ramp %d at (%.1f, %.1f): the wheels %.2f under it", name, k, r->low.x, r->low.z,
               lost);
        CHECK (off <= 0.01f, "%s: ramp %d at (%.1f, %.1f): its slope drawn %.3f off where it is driven", name, k,
               r->low.x, r->low.z, off);
        CHECK (overlaps == 0, "%s: ramp %d at (%.1f, %.1f) overlaps another", name, k, r->low.x, r->low.z);
    }
    tris_free (&road);
    tris_free (&slope);
    vr_verts_free (&verts);
}

int
main (int argc, char **argv)
{
    int per = argc > 1 ? atoi (argv[1]) : 8;
    /* the maps the tablet showed: a race (0/159122), two demos (0/504845 "PMA RMG", 0/965519 "IRS QSQ"), the map of
     * 2026-12-22 */
    static const uint32_t shown[] = { 159122, 504845, 965519, 20261222 };
    char name[64];
    for (size_t i = 0; i < sizeof shown / sizeof shown[0]; i++) {
        VrMap *map = vr_map_new_in (shown[i], VR_REGION_OPEN);
        snprintf (name, sizeof name, "0/%u", shown[i]);
        check_map (map, name);
        vr_map_free (map);
    }
    int ramps = 0, stretches = 0;
    for (int region = 0; region < VR_N_REGIONS; region++)
        for (int k = 0; k < per; k++) {
            uint32_t seed = 1 + (uint32_t) k * 7919u;
            VrMap *map = vr_map_new_in (seed, (VrRegion) region);
            for (int j = 0; j < map->n_ramps; j++) {
                ramps += map->ramps[j].road < 0;
                stretches += map->ramps[j].road >= 0;
            }
            snprintf (name, sizeof name, "%d/%u", region, seed);
            check_map (map, name);
            vr_map_free (map);
        }
    printf ("%d maps: %d ramps alone, %d stretches of road over the land; %ld points of road (%ld under a terrace beside "
            "it), %ld of shoulders, %ld of ramps checked\n",
            (int) (sizeof shown / sizeof shown[0]) + per * VR_N_REGIONS, ramps, stretches, checked_road, beside,
            checked_shoulder, checked_ramp);
    if (failures)
        printf ("%d failures\n", failures);
    return failures ? 1 : 0;
}
