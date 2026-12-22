/* vr-mapgen: a paper map from a seed (vr-map.h), and the map's queries.
 *
 * In order, each step from its own random stream:
 *   the land     value noise in octaves, an island's falloff toward the edges, its sea level set so that about four
 *                fifths of the middle is land
 *   villages     flat places far apart
 *   roads        a minimum spanning tree of the villages and a loop or two, each road an A* way across the cells
 *                (climbing a terrace costs as much as a long detour), smoothed into curves
 *   ramps        each road's heights: up and down a terrace's edge an incline (its stretches over the land the
 *                ramps a road has), and a few ramps alone off the roads
 *   houses       along the roads in the villages, a few farms
 *   pins         the start line on a road, then the course: pins 75 to 125 units apart, mixed road and meadow
 *   trees        woods where a noise is high, and a few alone; never on a road, a ramp, a pin or an edge
 * and last a check that a car can drive from each pin to the next (a pin no car can reach moves to the nearest
 * road).
 *
 * A region (vr-map.h) weighs the same steps its own way: the land's scale and height, how much of it is dry, sand and
 * woods, and adds channels, lakes or a coast, each from a stream of its own. The open country draws exactly what it
 * always drew, so its maps (the map of the day, the codes already sent) stay the same. */
#include "vr-map.h"

#include "vr-rng.h"
#include "vr-route.h"

#include <stdlib.h>
#include <string.h>

#define N VR_MAP_N
#define V (VR_MAP_N + 1)
#define COURSE_PINS 8

static bool clear_of_houses (const VrMap *map, VrVec2 p, float margin);

/* ---- the regions' weights ---- */

typedef struct {
    float scale_lo, scale_hi;           /* the land's noise: its size, */
    float amp_lo, amp_hi;               /* its height (terraces), */
    float land_lo, land_hi;             /* how much of the middle is dry */
    float sand_shift;                   /* added to the sand's threshold: less than 0, more sand */
    float wood_shift;                   /* added to the woods' threshold: less than 0, more trees */
    int channels;                       /* shallow channels across the land */
    int lakes;                          /* how lake-ful (0 none) */
    bool coast;                         /* the sea along one side */
    int ramps_extra;                    /* lone ramps beyond the usual */
} Shape;

static const Shape shapes[VR_N_REGIONS] = {
    [VR_REGION_OPEN] = { 95.0f, 130.0f, 8.0f, 10.5f, 0.74f, 0.86f, 0.0f, 0.0f, 0, 0, false, 0 },
    [VR_REGION_MEADOW] = { 120.0f, 150.0f, 6.5f, 8.0f, 0.86f, 0.92f, 0.07f, 0.02f, 0, 0, false, 0 },
    [VR_REGION_DELTA] = { 110.0f, 140.0f, 5.0f, 6.5f, 0.84f, 0.9f, 0.02f, 0.04f, 2, 0, false, 2 },
    [VR_REGION_DUNES] = { 100.0f, 130.0f, 7.0f, 8.5f, 0.84f, 0.9f, -0.16f, 0.07f, 0, 0, true, 2 },
    [VR_REGION_LAKES] = { 100.0f, 130.0f, 7.0f, 9.0f, 0.86f, 0.92f, 0.04f, -0.05f, 0, 1, false, 0 },
    [VR_REGION_HIGHLAND] = { 85.0f, 110.0f, 10.0f, 11.5f, 0.88f, 0.93f, 0.06f, 0.0f, 0, 0, false, 8 },
};

/* ---- the queries ---- */

static float
corner (const VrMap *map, int i, int j)
{
    return map->field[vr_clampi (j, 0, N) * V + vr_clampi (i, 0, N)];
}

float
vr_map_field (const VrMap *map, float x, float z)
{
    if (x < 0.0f || z < 0.0f || x >= VR_MAP_SIZE || z >= VR_MAP_SIZE)
        return -1.0f;
    float gx = x / VR_CELL, gz = z / VR_CELL;
    int i = (int) gx, j = (int) gz;
    float u = gx - (float) i, v = gz - (float) j;
    float f00 = corner (map, i, j), f10 = corner (map, i + 1, j);
    float f01 = corner (map, i, j + 1), f11 = corner (map, i + 1, j + 1);
    if (u >= v)
        return f00 + u * (f10 - f00) + v * (f11 - f10);
    return f00 + u * (f11 - f01) + v * (f01 - f00);
}

VrVec2
vr_map_gradient (const VrMap *map, float x, float z)
{
    x = vr_clampf (x, 0.0f, VR_MAP_SIZE - 0.01f);
    z = vr_clampf (z, 0.0f, VR_MAP_SIZE - 0.01f);
    float gx = x / VR_CELL, gz = z / VR_CELL;
    int i = (int) gx, j = (int) gz;
    float u = gx - (float) i, v = gz - (float) j;
    float f00 = corner (map, i, j), f10 = corner (map, i + 1, j);
    float f01 = corner (map, i, j + 1), f11 = corner (map, i + 1, j + 1);
    if (u >= v)
        return vr_v2 ((f10 - f00) / VR_CELL, (f11 - f10) / VR_CELL);
    return vr_v2 ((f11 - f01) / VR_CELL, (f01 - f00) / VR_CELL);
}

int
vr_map_level (float f)
{
    if (f < 1.0f)
        return 0;
    int l = (int) f;
    return l > VR_LEVELS - 1 ? VR_LEVELS - 1 : l;
}

/* where (x, z) is in the triangle p0 p1 p2: false if outside it, else p1's and p2's weights */
static bool
barycentric (float x, float z, VrVec2 p0, VrVec2 p1, VrVec2 p2, float *w1, float *w2)
{
    float ax = p1.x - p0.x, az = p1.z - p0.z, bx = p2.x - p0.x, bz = p2.z - p0.z, dx = x - p0.x, dz = z - p0.z;
    float d = ax * bz - bx * az;
    if (vr_absf (d) < 1e-9f)
        return false;
    float u = (dx * bz - bx * dz) / d, v = (ax * dz - dx * az) / d;
    const float e = 1e-5f;
    if (u < -e || v < -e || u + v > 1.0f + e)
        return false;
    *w1 = u;
    *w2 = v;
    return true;
}

/* a road's surface over its points i0 .. i1 at (x, z), as vr-mesh.c's vr_mesh_roads draws it (vr-map.h): the highest
 * of its triangles there (two overlap on a sharp bend's inside, where the quads fold over), -1 off them */
static float
stretch_y (const VrRoad *road, int i0, int i1, float x, float z)
{
    const float reach = VR_ROAD_SPACING + VR_ROAD_HALF + VR_ROAD_SHOULDER + 0.5f;
    float best = -1.0f;
    for (int i = i0; i < i1; i++) {
        VrVec2 m = road->pts[i];
        if (vr_absf (x - m.x) > reach || vr_absf (z - m.z) > reach)
            continue;
        for (int c = road->ramp[i] ? 0 : 1; c < (road->ramp[i] ? VR_ROAD_CORNERS - 1 : VR_ROAD_COLS + 1); c++) {
            VrVec2 a = vr_road_corner (road, i, c), b = vr_road_corner (road, i, c + 1);
            VrVec2 e = vr_road_corner (road, i + 1, c + 1), d = vr_road_corner (road, i + 1, c);
            float ha = vr_road_corner_y (road, i, c), hb = vr_road_corner_y (road, i, c + 1);
            float he = vr_road_corner_y (road, i + 1, c + 1), hd = vr_road_corner_y (road, i + 1, c), u, v;
            if (barycentric (x, z, a, b, e, &u, &v))
                best = vr_maxf (best, ha + (hb - ha) * u + (he - ha) * v);
            if (barycentric (x, z, a, e, d, &u, &v))
                best = vr_maxf (best, ha + (he - ha) * u + (hd - ha) * v);
        }
    }
    return best;
}

float
vr_road_y (const VrMap *map, int road, float x, float z)
{
    const VrRoad *r = &map->roads[road];
    return r->h ? stretch_y (r, 0, r->n - 1, x, z) : -1.0f;
}

float
vr_ramp_y (const VrMap *map, const VrRamp *r, float x, float z)
{
    if (r->road >= 0)
        return stretch_y (&map->roads[r->road], r->i0, r->i1, x, z);
    VrVec2 d = vr_v2_sub (vr_v2 (x, z), r->low);
    float along = vr_v2_dot (d, r->dir);
    float side = vr_v2_cross (r->dir, d);
    if (along < 0.0f || along > r->len + r->flat || side < -r->half_w || side > r->half_w)
        return -1.0f;
    float t = along >= r->len ? 1.0f : along / r->len;
    return r->y0 + (r->y1 - r->y0) * t;
}

float
vr_land_y (float f)
{
    if (f >= 1.0f)
        return vr_level_y (vr_map_level (f));
    if (f <= VR_WATER_F)
        return 0.0f;
    return (f - VR_WATER_F) * (VR_STEP / (1.0f - VR_WATER_F));
}

float
vr_map_ground (const VrMap *map, float x, float z)
{
    float y = vr_land_y (vr_map_field (map, x, z));
    if (x < 0.0f || z < 0.0f || x >= VR_MAP_SIZE || z >= VR_MAP_SIZE)
        return y;
    int c = (int) (z / VR_CELL) * N + (int) (x / VR_CELL);
    for (int k = 0; k < VR_RAMPS_A_CELL; k++) {
        int r = map->ramp_cell[c][k];
        if (!r)
            break;
        float ry = vr_ramp_y (map, &map->ramps[r - 1], x, z);
        if (ry > y)
            y = ry;
    }
    return y;
}

VrSurface
vr_map_surface (const VrMap *map, float x, float z)
{
    if (x < 0.0f || z < 0.0f || x >= VR_MAP_SIZE || z >= VR_MAP_SIZE)
        return VR_SURF_DEEP;
    return (VrSurface) map->surface[(int) z * VR_RASTER + (int) x];
}

void
vr_map_obstacles_near (const VrMap *map, float x, float z, VrObstacleFn fn, void *user)
{
    int bi = (int) floorf (x / VR_BUCKET), bj = (int) floorf (z / VR_BUCKET);
    for (int j = bj - 1; j <= bj + 1; j++)
        for (int i = bi - 1; i <= bi + 1; i++) {
            if (i < 0 || j < 0 || i >= VR_BUCKETS || j >= VR_BUCKETS)
                continue;
            int b = j * VR_BUCKETS + i;
            for (int k = map->bucket_start[b]; k < map->bucket_start[b + 1]; k++)
                if (!fn (map, map->bucket_items[k], user))
                    return;
        }
}

bool
vr_map_obstacle_push (const VrMap *map, int index, float x, float z, float r, VrVec2 *push, VrVec2 *normal)
{
    if (index < map->n_trees) {
        const VrTree *t = &map->trees[index];
        VrVec2 d = vr_v2 (x - t->x, z - t->z);
        float l2 = vr_v2_len2 (d), rr = r + t->r;
        if (l2 >= rr * rr)
            return false;
        float l = sqrtf (l2);
        *normal = l > 1e-4f ? vr_v2_scale (d, 1.0f / l) : vr_v2 (1.0f, 0.0f);
        *push = vr_v2_scale (*normal, rr - l);
        return true;
    }
    const VrHouse *h = &map->houses[index - map->n_trees];
    VrVec2 ax = vr_dir (h->angle), az = vr_v2 (-ax.z, ax.x);
    VrVec2 d = vr_v2 (x - h->x, z - h->z);
    float lx = vr_v2_dot (d, ax), lz = vr_v2_dot (d, az);
    float cx = vr_clampf (lx, -h->hw, h->hw), cz = vr_clampf (lz, -h->hd, h->hd);
    float ex = lx - cx, ez = lz - cz, e2 = ex * ex + ez * ez;
    if (e2 >= r * r)
        return false;
    if (e2 > 1e-8f) {
        float l = sqrtf (e2);
        VrVec2 n = vr_v2_add (vr_v2_scale (ax, ex / l), vr_v2_scale (az, ez / l));
        *normal = n;
        *push = vr_v2_scale (n, r - l);
    } else {
        /* the middle inside the box: out through the nearest side */
        float px = h->hw - vr_absf (lx), pz = h->hd - vr_absf (lz);
        if (px < pz) {
            *normal = vr_v2_scale (ax, lx < 0.0f ? -1.0f : 1.0f);
            *push = vr_v2_scale (*normal, px + r);
        } else {
            *normal = vr_v2_scale (az, lz < 0.0f ? -1.0f : 1.0f);
            *push = vr_v2_scale (*normal, pz + r);
        }
    }
    return true;
}

VrVec2
vr_map_nearest_road (const VrMap *map, float x, float z, VrVec2 *dir)
{
    VrVec2 best = vr_v2 (x, z), best_dir = vr_v2 (1.0f, 0.0f);
    float best_d = 1e30f;
    for (int r = 0; r < map->n_roads; r++) {
        const VrRoad *road = &map->roads[r];
        for (int i = 0; i + 1 < road->n; i++) {
            VrVec2 a = road->pts[i], b = road->pts[i + 1], ab = vr_v2_sub (b, a);
            float t = vr_clampf (vr_v2_dot (vr_v2_sub (vr_v2 (x, z), a), ab) / vr_maxf (vr_v2_len2 (ab), 1e-6f),
                                 0.0f, 1.0f);
            VrVec2 p = vr_v2_add (a, vr_v2_scale (ab, t));
            float d = vr_v2_len2 (vr_v2_sub (p, vr_v2 (x, z)));
            if (d < best_d) {
                best_d = d;
                best = p;
                best_dir = vr_v2_norm (ab);
            }
        }
    }
    if (dir)
        *dir = best_dir;
    return best;
}

/* ---- the land ---- */

/* the delta's channels and the lake country's lakes: the field lowered to shallow water (a channel's bed), or under
 * it (a lake's middle, too deep to drive) */
static void
carve_water (VrMap *map, const Shape *sh)
{
    if (sh->channels > 0) {
        VrRng rng;
        vr_rng_init (&rng, map->seed, "channels");
        for (int c = 0; c < sh->channels; c++) {
            uint64_t cs = vr_rng_next (&rng);
            float width = vr_rng_range (&rng, 0.016f, 0.024f);
            float size = vr_rng_range (&rng, 80.0f, 120.0f);
            for (int j = 0; j < V; j++)
                for (int i = 0; i < V; i++) {
                    float x = (float) i * VR_CELL, z = (float) j * VR_CELL;
                    float n = vr_fbm2 (cs, x / size, z / size, 3, 0.5f);
                    float d = vr_absf (n - 0.5f);
                    if (d >= width * 2.2f)
                        continue;
                    float t = 1.0f - vr_smooth (vr_clampf ((d - width) / (width * 1.2f), 0.0f, 1.0f));
                    float *f = &map->field[j * V + i];
                    if (*f > 0.55f)
                        *f = *f + (0.55f - *f) * t;
                }
        }
    }
    if (sh->lakes > 0) {
        VrRng rng;
        vr_rng_init (&rng, map->seed, "lakes");
        uint64_t ls = vr_rng_next (&rng);
        float thr = vr_rng_range (&rng, 0.645f, 0.675f);
        float half = VR_MAP_SIZE * 0.5f;
        for (int j = 0; j < V; j++)
            for (int i = 0; i < V; i++) {
                float x = (float) i * VR_CELL, z = (float) j * VR_CELL;
                float l = vr_fbm2 (ls, x / 60.0f, z / 60.0f, 3, 0.5f);
                /* none at the start's likely middle, none at the island's rim */
                float rim = vr_maxf (vr_absf (x - half), vr_absf (z - half)) / half;
                if (l <= thr || rim > 0.8f)
                    continue;
                float *f = &map->field[j * V + i];
                float floor_f = vr_minf (*f, 1.0f);
                float t = vr_smooth (vr_clampf ((l - thr) / 0.08f, 0.0f, 1.0f));
                float want = 0.75f - (l - thr) * 9.0f;
                *f = *f + (vr_minf (want, floor_f) - *f) * t;
            }
    }
}

static void
make_land (VrMap *map)
{
    VrRng rng;
    vr_rng_init (&rng, map->seed, "land");
    uint64_t noise_seed = vr_rng_next (&rng), wobble_seed = vr_rng_next (&rng);
    const Shape *sh = &shapes[map->region];
    float scale = vr_rng_range (&rng, sh->scale_lo, sh->scale_hi);
    float amp = vr_rng_range (&rng, sh->amp_lo, sh->amp_hi);
    float land = vr_rng_range (&rng, sh->land_lo, sh->land_hi);
    /* the coast: the sea beyond a line across one side */
    float coast_a = 0.0f;
    if (sh->coast) {
        VrRng crng;
        vr_rng_init (&crng, map->seed, "coast");
        coast_a = vr_rng_range (&crng, 0.0f, VR_TAU);
    }
    float coast_x = vr_cos (coast_a), coast_z = vr_sin (coast_a);
    float *base = malloc (sizeof (float) * V * V), *island = malloc (sizeof (float) * V * V);
    float half = VR_MAP_SIZE * 0.5f;
    for (int j = 0; j < V; j++)
        for (int i = 0; i < V; i++) {
            float x = (float) i * VR_CELL, z = (float) j * VR_CELL;
            float dx = (x - half) / half, dz = (z - half) / half;
            /* a rounded square, its shore wobbling */
            float r = sqrtf (dx * dx * dx * dx + dz * dz * dz * dz);
            r = sqrtf (r) + (vr_noise2 (wobble_seed, x / 55.0f, z / 55.0f) - 0.5f) * 0.22f;
            float t = vr_clampf ((r - 0.66f) / 0.28f, 0.0f, 1.0f);
            island[j * V + i] = 1.0f - vr_smooth (t);
            if (sh->coast) {
                float along = dx * coast_x + dz * coast_z
                              + (vr_noise2 (wobble_seed, x / 40.0f + 17.0f, z / 40.0f) - 0.5f) * 0.3f;
                island[j * V + i] *= 1.0f - vr_smooth (vr_clampf ((along - 0.12f) / 0.3f, 0.0f, 1.0f));
            }
            base[j * V + i] = (vr_fbm2 (noise_seed, x / scale, z / scale, 4, 0.5f) - 0.5f) * amp;
        }
    /* the sea level: so much of the middle is land */
    float lo = -2.0f, hi = 5.0f, offset = 1.5f;
    for (int it = 0; it < 16; it++) {
        offset = 0.5f * (lo + hi);
        int in = 0, dry = 0;
        for (int j = 0; j < V; j += 2)
            for (int i = 0; i < V; i += 2)
                if (island[j * V + i] > 0.999f) {
                    in++;
                    dry += base[j * V + i] + offset >= 1.0f;
                }
        if ((float) dry < land * (float) in)
            lo = offset;
        else
            hi = offset;
    }
    for (int k = 0; k < V * V; k++) {
        float f = (base[k] + offset) * island[k] + (1.0f - island[k]) * -0.6f;
        map->field[k] = vr_minf (f, (float) VR_LEVELS - 0.35f);
    }
    free (base);
    free (island);
    carve_water (map, sh);

    VrRng srng;
    vr_rng_init (&srng, map->seed, "sand");
    uint64_t sand_seed = vr_rng_next (&srng);
    float thr = vr_rng_range (&srng, 0.6f, 0.68f) + sh->sand_shift;
    for (int j = 0; j < V; j++)
        for (int i = 0; i < V; i++) {
            float x = (float) i * VR_CELL, z = (float) j * VR_CELL;
            float s = (vr_fbm2 (sand_seed, x / 42.0f, z / 42.0f, 3, 0.5f) - thr) * 8.0f + 0.5f;
            /* none high up: the highlands are ochre already */
            float f = map->field[j * V + i];
            if (f > 3.0f)
                s -= (f - 3.0f) * 2.0f;
            map->sand[j * V + i] = s;
        }
}

/* ---- villages and roads ---- */

static bool
flat_around (const VrMap *map, float x, float z, float radius)
{
    int l = vr_map_level (vr_map_field (map, x, z));
    for (int k = 0; k < 12; k++) {
        float a = (float) k * (VR_TAU / 12.0f);
        if (vr_map_level (vr_map_field (map, x + radius * vr_cos (a), z + radius * vr_sin (a))) != l)
            return false;
    }
    return true;
}

static void
place_villages (VrMap *map)
{
    VrRng rng;
    vr_rng_init (&rng, map->seed, "villages");
    VrVec2 cand[1200];
    int n = 0;
    for (int pass = 0; pass < 2 && n < 6; pass++) {
        n = 0;
        float radius = pass == 0 ? 14.0f : 8.0f;
        for (float z = 40.0f; z < VR_MAP_SIZE - 40.0f; z += 12.0f)
            for (float x = 40.0f; x < VR_MAP_SIZE - 40.0f; x += 12.0f) {
                float f = vr_map_field (map, x, z);
                float fr = f - floorf (f);
                if (f < 1.15f || f > 3.85f || fr < 0.2f || fr > 0.8f || !flat_around (map, x, z, radius))
                    continue;
                if (n < 1200)
                    cand[n++] = vr_v2 (x, z);
            }
    }
    int want = 4 + vr_rng_int (&rng, 3);
    map->n_villages = 0;
    if (n == 0)
        return;
    /* the first near the middle, the rest each as far as can be from those before */
    float half = VR_MAP_SIZE * 0.5f, best = 1e30f;
    int pick = 0;
    for (int k = 0; k < n; k++) {
        float d = vr_v2_len (vr_v2_sub (cand[k], vr_v2 (half, half))) * vr_rng_range (&rng, 0.7f, 1.3f);
        if (d < best) {
            best = d;
            pick = k;
        }
    }
    map->villages[map->n_villages++] = cand[pick];
    while (map->n_villages < want) {
        float best_score = 0.0f;
        pick = -1;
        for (int k = 0; k < n; k++) {
            float dmin = 1e30f;
            for (int v = 0; v < map->n_villages; v++)
                dmin = vr_minf (dmin, vr_v2_len (vr_v2_sub (cand[k], map->villages[v])));
            if (dmin < 70.0f)
                continue;
            float score = vr_minf (dmin, 150.0f) * vr_rng_range (&rng, 0.75f, 1.25f);
            if (score > best_score) {
                best_score = score;
                pick = k;
            }
        }
        if (pick < 0)
            break;
        map->villages[map->n_villages++] = cand[pick];
    }
}

typedef struct {
    const VrMap *map;
    uint8_t *road;                      /* cells already on a road */
} RoadCost;

static float
cell_field (const VrMap *map, int n)
{
    return vr_map_field (map, ((float) (n % N) + 0.5f) * VR_CELL, ((float) (n / N) + 0.5f) * VR_CELL);
}

static int
road_cost (int from, int to, int dir, void *user)
{
    RoadCost *rc = user;
    float ft = cell_field (rc->map, to), ff = cell_field (rc->map, from);
    /* the delta's roads ford its channels, the shortest way across */
    bool fords = shapes[rc->map->region].channels > 0;
    if (ft < (fords ? 0.5f : 1.05f))
        return -1;
    int i = to % N, j = to / N;
    if (i < 6 || j < 6 || i >= N - 6 || j >= N - 6)
        return -1;
    int len = dir < 4 ? 10 : 14;
    int c = len * (rc->road[to] ? 55 : 100);
    if (ft < 1.05f)
        c += len * 400;
    int dl = abs (vr_map_level (ft) - vr_map_level (ff));
    c += dl * 2600;
    /* keep off the very edges of terraces: a ramp needs room */
    float fr = ft - floorf (ft);
    if (fr < 0.1f || fr > 0.9f)
        c += len * 40;
    return c;
}

/* every `keep`th point, then Chaikin's corner cutting, then a point every VR_ROAD_SPACING */
static int
smooth_road (const VrVec2 *in, int n, VrVec2 **out)
{
    int cap = n * 8 + 16, m = 0;
    VrVec2 *a = malloc (sizeof (VrVec2) * (size_t) cap), *b = malloc (sizeof (VrVec2) * (size_t) cap);
    for (int i = 0; i < n; i += 3)
        a[m++] = in[i];
    if (!(m > 0 && a[m - 1].x == in[n - 1].x && a[m - 1].z == in[n - 1].z))
        a[m++] = in[n - 1];
    for (int it = 0; it < 3; it++) {
        int k = 0;
        b[k++] = a[0];
        for (int i = 0; i + 1 < m; i++) {
            VrVec2 p = a[i], q = a[i + 1];
            b[k++] = vr_v2 (0.75f * p.x + 0.25f * q.x, 0.75f * p.z + 0.25f * q.z);
            b[k++] = vr_v2 (0.25f * p.x + 0.75f * q.x, 0.25f * p.z + 0.75f * q.z);
        }
        b[k++] = a[m - 1];
        VrVec2 *t = a;
        a = b;
        b = t;
        m = k;
    }
    /* resample */
    float total = 0.0f;
    for (int i = 0; i + 1 < m; i++)
        total += vr_v2_len (vr_v2_sub (a[i + 1], a[i]));
    int count = (int) (total / VR_ROAD_SPACING) + 2;
    VrVec2 *r = malloc (sizeof (VrVec2) * (size_t) count);
    int seg = 0, k = 0;
    float seg_start = 0.0f;
    for (int s = 0; s < count; s++) {
        float at = vr_minf ((float) s * VR_ROAD_SPACING, total);
        while (seg + 1 < m - 1 && seg_start + vr_v2_len (vr_v2_sub (a[seg + 1], a[seg])) < at) {
            seg_start += vr_v2_len (vr_v2_sub (a[seg + 1], a[seg]));
            seg++;
        }
        float sl = vr_v2_len (vr_v2_sub (a[seg + 1], a[seg]));
        float t = sl > 1e-6f ? vr_clampf ((at - seg_start) / sl, 0.0f, 1.0f) : 0.0f;
        r[k++] = vr_v2 (vr_lerpf (a[seg].x, a[seg + 1].x, t), vr_lerpf (a[seg].z, a[seg + 1].z, t));
        if (at >= total)
            break;
    }
    free (a);
    free (b);
    *out = r;
    return k;
}

static void
lay_roads (VrMap *map)
{
    int nv = map->n_villages;
    if (nv < 2)
        return;
    /* Prim's tree over straight distances, then the shortest pairs not yet joined, two at most */
    int pa[16], pb[16], np = 0;
    bool in[8] = { true };
    for (int e = 0; e < nv - 1; e++) {
        float best = 1e30f;
        int ba = -1, bb = -1;
        for (int a = 0; a < nv; a++)
            for (int b = 0; b < nv; b++)
                if (in[a] && !in[b]) {
                    float d = vr_v2_len (vr_v2_sub (map->villages[a], map->villages[b]));
                    if (d < best) {
                        best = d;
                        ba = a;
                        bb = b;
                    }
                }
        in[bb] = true;
        pa[np] = ba;
        pb[np++] = bb;
    }
    for (int extra = 0; extra < 2 && nv > 2; extra++) {
        float best = 1e30f;
        int ba = -1, bb = -1;
        for (int a = 0; a < nv; a++)
            for (int b = a + 1; b < nv; b++) {
                bool joined = false;
                for (int k = 0; k < np; k++)
                    joined |= (pa[k] == a && pb[k] == b) || (pa[k] == b && pb[k] == a);
                float d = vr_v2_len (vr_v2_sub (map->villages[a], map->villages[b]));
                if (!joined && d < best && d < 220.0f) {
                    best = d;
                    ba = a;
                    bb = b;
                }
            }
        if (ba < 0)
            break;
        pa[np] = ba;
        pb[np++] = bb;
    }

    uint8_t *road = calloc (N * N, 1);
    RoadCost rc = { map, road };
    VrSearch *s = vr_search_new (N, N);
    int *path = malloc (sizeof (int) * N * N);
    VrVec2 *pts = malloc (sizeof (VrVec2) * N * N);
    for (int k = 0; k < np && map->n_roads < 16; k++) {
        int a = vr_routes_node (map->villages[pa[k]].x, map->villages[pa[k]].z);
        int b = vr_routes_node (map->villages[pb[k]].x, map->villages[pb[k]].z);
        int len = vr_search_path (s, a, b, road_cost, &rc, 55, path, N * N);
        if (len < 4)
            continue;
        for (int i = 0; i < len; i++) {
            road[path[i]] = 1;
            pts[i] = vr_v2 (((float) (path[i] % N) + 0.5f) * VR_CELL, ((float) (path[i] / N) + 0.5f) * VR_CELL);
        }
        VrRoad *r = &map->roads[map->n_roads++];
        r->n = smooth_road (pts, len, &r->pts);
    }
    free (pts);
    free (path);
    vr_search_free (s);
    free (road);
}

static void
raster_roads (VrMap *map)
{
    for (int r = 0; r < map->n_roads; r++) {
        const VrRoad *road = &map->roads[r];
        for (int i = 0; i + 1 < road->n; i++) {
            VrVec2 a = road->pts[i], b = road->pts[i + 1], ab = vr_v2_sub (b, a);
            float l2 = vr_maxf (vr_v2_len2 (ab), 1e-6f), m = VR_ROAD_HALF + 1.0f;
            int x0 = vr_clampi ((int) (vr_minf (a.x, b.x) - m), 0, VR_RASTER - 1);
            int x1 = vr_clampi ((int) (vr_maxf (a.x, b.x) + m), 0, VR_RASTER - 1);
            int z0 = vr_clampi ((int) (vr_minf (a.z, b.z) - m), 0, VR_RASTER - 1);
            int z1 = vr_clampi ((int) (vr_maxf (a.z, b.z) + m), 0, VR_RASTER - 1);
            for (int z = z0; z <= z1; z++)
                for (int x = x0; x <= x1; x++) {
                    VrVec2 p = vr_v2 ((float) x + 0.5f, (float) z + 0.5f);
                    float t = vr_clampf (vr_v2_dot (vr_v2_sub (p, a), ab) / l2, 0.0f, 1.0f);
                    float d = vr_v2_len2 (vr_v2_sub (p, vr_v2_add (a, vr_v2_scale (ab, t))));
                    if (d > VR_ROAD_HALF * VR_ROAD_HALF)
                        continue;
                    uint8_t *id = &map->road_id[z * VR_RASTER + x];
                    *id = *id == 0 || *id == r + 1 ? (uint8_t) (r + 1) : 255;
                }
        }
    }
}

/* ---- ramps ---- */

/* the box round a ramp: its four corners, or a road's stretch's edges */
static void
ramp_box (const VrMap *map, const VrRamp *r, int from, int to, VrVec2 *lo, VrVec2 *hi)
{
    *lo = vr_v2 (1e30f, 1e30f);
    *hi = vr_v2 (-1e30f, -1e30f);
    if (r->road >= 0) {
        const VrRoad *road = &map->roads[r->road];
        for (int i = from; i <= to; i++)
            for (int c = 0; c < VR_ROAD_CORNERS; c += VR_ROAD_CORNERS - 1) {
                VrVec2 p = vr_road_corner (road, i, c);
                *lo = vr_v2 (vr_minf (lo->x, p.x), vr_minf (lo->z, p.z));
                *hi = vr_v2 (vr_maxf (hi->x, p.x), vr_maxf (hi->z, p.z));
            }
        return;
    }
    VrVec2 side = vr_v2 (-r->dir.z, r->dir.x);
    for (int k = 0; k < 4; k++) {
        float a = k < 2 ? 0.0f : r->len + r->flat, s = (k & 1) ? r->half_w : -r->half_w;
        VrVec2 p = vr_v2_add (r->low, vr_v2_add (vr_v2_scale (r->dir, a), vr_v2_scale (side, s)));
        *lo = vr_v2 (vr_minf (lo->x, p.x), vr_minf (lo->z, p.z));
        *hi = vr_v2 (vr_maxf (hi->x, p.x), vr_maxf (hi->z, p.z));
    }
}

static void
cells_add (VrMap *map, int index, VrVec2 lo, VrVec2 hi, int margin)
{
    int i0 = vr_clampi ((int) (lo.x / VR_CELL) - margin, 0, N - 1), i1 = vr_clampi ((int) (hi.x / VR_CELL) + margin, 0, N - 1);
    int j0 = vr_clampi ((int) (lo.z / VR_CELL) - margin, 0, N - 1), j1 = vr_clampi ((int) (hi.z / VR_CELL) + margin, 0, N - 1);
    for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
            uint8_t *c = map->ramp_cell[j * N + i];
            int k = 0;
            while (k < VR_RAMPS_A_CELL && c[k] && c[k] != index + 1)
                k++;
            if (k < VR_RAMPS_A_CELL)
                c[k] = (uint8_t) (index + 1);
            else
                map->ramp_cell_full++;
        }
}

static void
ramp_cells (VrMap *map, int index)
{
    const VrRamp *r = &map->ramps[index];
    VrVec2 lo, hi;
    if (r->road < 0) {
        ramp_box (map, r, 0, 0, &lo, &hi);
        cells_add (map, index, lo, hi, 1);
        return;
    }
    /* a stretch of road a point at a time, its triangles' boxes */
    for (int i = r->i0; i < r->i1; i++) {
        ramp_box (map, r, i, i + 1, &lo, &hi);
        cells_add (map, index, lo, hi, 0);
    }
}

/* the point `at` units along a road (clamped to it), and its direction */
static VrVec2
road_at (const VrRoad *road, float at, VrVec2 *dir)
{
    float f = vr_clampf (at / VR_ROAD_SPACING, 0.0f, (float) (road->n - 1) - 0.001f);
    int i = (int) f;
    float t = f - (float) i;
    VrVec2 a = road->pts[i], b = road->pts[i + 1];
    if (dir)
        *dir = vr_v2_norm (vr_v2_sub (b, a));
    return vr_v2 (vr_lerpf (a.x, b.x, t), vr_lerpf (a.z, b.z, t));
}

static void
add_ramp (VrMap *map, VrVec2 low, VrVec2 high, float flat, float half_w, int l0, int l1)
{
    if (map->n_ramps >= VR_MAX_RAMPS)
        return;
    VrRamp *r = &map->ramps[map->n_ramps];
    *r = (VrRamp) { .road = -1 };
    r->low = low;
    r->high = high;
    r->dir = vr_v2_norm (vr_v2_sub (high, low));
    r->len = vr_v2_len (vr_v2_sub (high, low));
    if (r->len < 1.5f)
        return;
    r->flat = flat;
    r->half_w = half_w;
    r->y0 = vr_level_y (l0);
    r->y1 = vr_level_y (l1);
    ramp_cells (map, map->n_ramps);
    map->n_ramps++;
}

/* the places of the ramps as the maps had them up to Racer 1:0.2.5+1 (straight boxes, a road's at each change of
 * terrace): what the villages' houses, the start, the pins, the trees and the other ramps keep away from, and road
 * underfoot, so that each seed's map (its code, the map of the day, the Atlas's) keeps its course, woods and houses.
 * Not drawn, not driven on */
static void
keep_out (VrMap *map, VrVec2 low, VrVec2 high, float flat, float half_w)
{
    if (map->n_keep >= (int) (sizeof map->keep / sizeof map->keep[0]))
        return;
    VrRamp *r = &map->keep[map->n_keep];
    *r = (VrRamp) { .road = -1 };
    r->low = low;
    r->high = high;
    r->dir = vr_v2_norm (vr_v2_sub (high, low));
    r->len = vr_v2_len (vr_v2_sub (high, low));
    if (r->len < 1.5f)
        return;
    r->flat = flat;
    r->half_w = half_w;
    map->n_keep++;
}

static void
road_crossings (VrMap *map)
{
    for (int r = 0; r < map->n_roads; r++) {
        const VrRoad *road = &map->roads[r];
        float total = (float) (road->n - 1) * VR_ROAD_SPACING;
        float cross[64];
        int from[64], to[64], nc = 0;
        int prev = vr_map_level (vr_map_field (map, road->pts[0].x, road->pts[0].z));
        for (float s = 0.5f; s <= total && nc < 64; s += 0.5f) {
            VrVec2 p = road_at (road, s, NULL);
            int l = vr_map_level (vr_map_field (map, p.x, p.z));
            if (l != prev) {
                cross[nc] = s - 0.25f;
                from[nc] = prev;
                to[nc++] = l;
                prev = l;
            }
        }
        for (int c = 0; c < nc; c++) {
            bool up = to[c] > from[c];
            int steps = abs (to[c] - from[c]);
            float room = up ? cross[c] - (c > 0 ? cross[c - 1] : 0.0f) : (c + 1 < nc ? cross[c + 1] : total) - cross[c];
            float len = vr_clampf (vr_minf (6.0f * (float) steps, room - 1.0f), 3.0f, 6.0f * (float) steps);
            VrVec2 high = road_at (road, cross[c], NULL);
            VrVec2 low = road_at (road, up ? cross[c] - len : cross[c] + len, NULL);
            keep_out (map, low, high, 3.5f, VR_ROAD_HALF + 0.9f);
        }
    }
}

/* a ramp alone up a terrace's edge, from level k to up: c the edge at its middle, g uphill. Its slope ends before the
 * edge all across its width, so that the edge (and its inked line) is under its level top, never over its slope, and
 * the top goes on just past the edge everywhere: no more than a lip of it on the terrace above */
static bool
add_edge_ramp (VrMap *map, VrVec2 c, VrVec2 g, float len, float half_w, int k, int up)
{
    VrVec2 side = vr_v2 (-g.z, g.x), start = vr_v2_sub (c, vr_v2_scale (g, 2.0f));
    float first = 1e30f, last = 0.0f;
    for (int w = -6; w <= 6; w++) {
        VrVec2 q0 = vr_v2_add (start, vr_v2_scale (side, half_w * (float) w / 6.0f));
        float a = 0.0f;
        while (a < 8.0f && vr_map_level (vr_map_field (map, q0.x + g.x * a, q0.z + g.z * a)) == k)
            a += 0.05f;
        first = vr_minf (first, a);
        last = vr_maxf (last, a);
    }
    VrVec2 high = vr_v2_add (start, vr_v2_scale (g, first - 0.3f)), low = vr_v2_sub (high, vr_v2_scale (g, len));
    float flat = last - first + 0.3f + 0.6f;
    /* none over another ramp, or a road's: its footprint and a little more clear of them */
    VrRamp it = { .low = low, .dir = g, .len = len, .flat = flat, .half_w = half_w + 0.5f, .road = -1 };
    it.low = vr_v2_sub (low, vr_v2_scale (g, 0.5f));
    it.len += 1.0f;
    for (float a = 0.0f; a <= it.len + it.flat; a += 0.5f)
        for (float w = -it.half_w; w <= it.half_w; w += 0.5f) {
            VrVec2 p = vr_v2_add (it.low, vr_v2_add (vr_v2_scale (g, a), vr_v2_scale (side, w)));
            for (int r = 0; r < map->n_ramps; r++)
                if (vr_ramp_y (map, &map->ramps[r], p.x, p.z) >= 0.0f)
                    return false;
        }
    int before = map->n_ramps;
    add_ramp (map, low, high, flat, half_w, k, up);
    return map->n_ramps > before;
}

/* a road's stretch i0 .. i1 over the land: a ramp of the road's */
static void
add_stretch (VrMap *map, int ri, int i0, int i1)
{
    if (map->n_ramps >= VR_MAX_RAMPS || i1 <= i0)
        return;
    const VrRoad *road = &map->roads[ri];
    VrRamp *r = &map->ramps[map->n_ramps];
    *r = (VrRamp) { .road = ri, .i0 = i0, .i1 = i1, .half_w = VR_ROAD_HALF };
    r->low = road->pts[i0];
    r->high = road->pts[i1];
    r->dir = vr_v2_norm (vr_v2_sub (r->high, r->low));
    r->len = (float) (i1 - i0) * VR_ROAD_SPACING;
    for (int i = i0; i < i1; i++)
        if (road->ramp[i])
            r->half_w = VR_ROAD_HALF + VR_ROAD_SHOULDER;
    r->y0 = r->y1 = vr_road_corner_y (road, i0, 1);
    for (int i = i0; i <= i1; i++)
        for (int c = 1; c <= VR_ROAD_COLS + 1; c++) {
            r->y0 = vr_minf (r->y0, vr_road_corner_y (road, i, c));
            r->y1 = vr_maxf (r->y1, vr_road_corner_y (road, i, c));
        }
    ramp_cells (map, map->n_ramps);
    map->n_ramps++;
}

/* the land round a road's point, from the point before to the point after, across from wlo to whi units left of its
 * middle (right: less than 0): its lowest, the highest and lowest terrace on it (0 none) and the highest under the
 * middle line; a cell wholly on one terrace at a glance, else a quarter unit at a time */
typedef struct {
    float bottom, middle;
    int lo_level, hi_level;
} Round;

static Round
land_round (const VrMap *map, const VrRoad *road, int i, float wlo, float whi)
{
    Round o = { 1e30f, -1e30f, 99, 0 };
    VrVec2 p = road->pts[i];
    float reach = VR_ROAD_SPACING + VR_ROAD_HALF + VR_ROAD_SHOULDER + 1.0f;
    int ci0 = vr_clampi ((int) ((p.x - reach) / VR_CELL), 0, N), ci1 = vr_clampi ((int) ((p.x + reach) / VR_CELL) + 1, 0, N);
    int cj0 = vr_clampi ((int) ((p.z - reach) / VR_CELL), 0, N), cj1 = vr_clampi ((int) ((p.z + reach) / VR_CELL) + 1, 0, N);
    float fmin = 1e30f, fmax = -1e30f;
    for (int j = cj0; j <= cj1; j++)
        for (int k = ci0; k <= ci1; k++) {
            fmin = vr_minf (fmin, map->field[j * V + k]);
            fmax = vr_maxf (fmax, map->field[j * V + k]);
        }
    bool inside = p.x - reach > 0.0f && p.z - reach > 0.0f && p.x + reach < VR_MAP_SIZE && p.z + reach < VR_MAP_SIZE;
    if (inside && fmin >= 1.0f && vr_map_level (fmin) == vr_map_level (fmax)) {
        int l = vr_map_level (fmin);
        float y = vr_level_y (l);
        return (Round) { y, y, l, l };
    }
    float s = (float) i * VR_ROAD_SPACING;
    for (float a = -VR_ROAD_SPACING; a <= VR_ROAD_SPACING + 1e-3f; a += 0.25f) {
        VrVec2 d;
        VrVec2 c = road_at (road, s + a, &d);
        VrVec2 side = vr_v2 (-d.z, d.x);
        for (float w = wlo; w <= whi + 1e-4f; w += 0.25f) {
            float f = vr_map_field (map, c.x + side.x * w, c.z + side.z * w);
            o.bottom = vr_minf (o.bottom, vr_land_y (f));
            if (f >= 1.0f) {
                o.lo_level = vr_mini (o.lo_level, vr_map_level (f));
                o.hi_level = vr_maxi (o.hi_level, vr_map_level (f));
            }
        }
        o.middle = vr_maxf (o.middle, vr_land_y (vr_map_field (map, c.x, c.z)));
    }
    return o;
}

/* how far the land comes over a triangle of a road's surface (corners p, heights y), the land no higher than cap. The
 * field is a plane on each of the land's triangles (vr_map_field), so the land is one too (the beach), or flat (a
 * terrace, the water) where it is between the field's thresholds: the land's highest over the triangle is at a corner
 * of where those pieces and the triangle overlap, all of them on the triangle's edges or the cells' lines (x, z and
 * x - z on them), each at an end, a crossing of two of them or a threshold crossed along one (where a terrace steps
 * up, its top) */
typedef struct {
    const VrMap *map;
    VrVec2 p0;
    float ax, az, bx, bz, d, y[3], cap, thr[VR_LEVELS + 2], best, u, v;
    int n_thr;
} Over;

static void
over_at (Over *o, float x, float z, float land)
{
    float dx = x - o->p0.x, dz = z - o->p0.z;
    float u = (dx * o->bz - o->bx * dz) / o->d, v = (o->ax * dz - dx * o->az) / o->d;
    float over = vr_minf (land, o->cap) - (o->y[0] + (o->y[1] - o->y[0]) * u + (o->y[2] - o->y[0]) * v);
    if (over > o->best) {
        o->best = over;
        o->u = vr_clampf (u, 0.0f, 1.0f);
        o->v = vr_clampf (v, 0.0f, 1.0f);
    }
}

static int
cmp_float (const void *a, const void *b)
{
    float x = *(const float *) a, y = *(const float *) b;
    return (x > y) - (x < y);
}

/* along a to b, the field a plane between the cells' lines it crosses (kinds: 1 x, 2 z, 4 x - z) */
static void
over_line (Over *o, VrVec2 a, VrVec2 b, int kinds)
{
    float t[64];
    int n = 0;
    t[n++] = 0.0f;
    t[n++] = 1.0f;
    for (int kind = 0; kind < 3; kind++) {
        if (!(kinds & (1 << kind)))
            continue;
        float fa = kind == 0 ? a.x : kind == 1 ? a.z : a.x - a.z, fb = kind == 0 ? b.x : kind == 1 ? b.z : b.x - b.z;
        if (vr_absf (fb - fa) < 1e-6f)
            continue;
        float lo = vr_minf (fa, fb), hi = vr_maxf (fa, fb);
        for (int g = (int) ceilf (lo / VR_CELL); (float) g * VR_CELL <= hi && n < 64; g++)
            t[n++] = vr_clampf (((float) g * VR_CELL - fa) / (fb - fa), 0.0f, 1.0f);
    }
    qsort (t, (size_t) n, sizeof (float), cmp_float);
    float fprev = 0.0f;
    VrVec2 prev = a;
    for (int k = 0; k < n; k++) {
        VrVec2 q = vr_v2_add (a, vr_v2_scale (vr_v2_sub (b, a), t[k]));
        float f = vr_map_field (o->map, q.x, q.z);
        over_at (o, q.x, q.z, vr_land_y (f));
        if (k > 0)
            for (int m = 0; m < o->n_thr; m++) {
                float th = o->thr[m];
                if ((fprev - th) * (f - th) < 0.0f) {
                    float s = (th - fprev) / (f - fprev);
                    over_at (o, prev.x + (q.x - prev.x) * s, prev.z + (q.z - prev.z) * s, vr_land_y (th + 1e-4f));
                }
            }
        fprev = f;
        prev = q;
    }
}

static float
over_triangle (const VrMap *map, const VrVec2 p[3], const float y[3], float cap, float w[3])
{
    Over o = { map, p[0], p[1].x - p[0].x, p[1].z - p[0].z, p[2].x - p[0].x, p[2].z - p[0].z, 0.0f, { y[0], y[1], y[2] },
               cap, { 0 }, -1e30f, 0.0f, 0.0f, 0 };
    o.d = o.ax * o.bz - o.bx * o.az;
    if (vr_absf (o.d) < 1e-9f)
        return o.best;
    o.thr[o.n_thr++] = VR_WATER_F;
    for (int l = 1; l < VR_LEVELS; l++)
        o.thr[o.n_thr++] = (float) l;
    if (cap > 0.0f && cap < VR_STEP)
        o.thr[o.n_thr++] = VR_WATER_F + cap / VR_STEP * (1.0f - VR_WATER_F);
    /* its edges */
    for (int e = 0; e < 3; e++)
        over_line (&o, p[e], p[(e + 1) % 3], 7);
    /* the cells' lines across it: x = c, z = c, x - z = c, from edge to edge */
    float lx = vr_minf (p[0].x, vr_minf (p[1].x, p[2].x)), hx = vr_maxf (p[0].x, vr_maxf (p[1].x, p[2].x));
    float lz = vr_minf (p[0].z, vr_minf (p[1].z, p[2].z)), hz = vr_maxf (p[0].z, vr_maxf (p[1].z, p[2].z));
    for (int kind = 0; kind < 3; kind++) {
        float lo = kind == 0 ? lx : kind == 1 ? lz : lx - hz, hi = kind == 0 ? hx : kind == 1 ? hz : hx - lz;
        for (int g = (int) ceilf (lo / VR_CELL); (float) g * VR_CELL <= hi; g++) {
            float c = (float) g * VR_CELL, pmin = 1e30f, pmax = -1e30f;
            for (int e = 0; e < 3; e++) {
                VrVec2 a = p[e], b = p[(e + 1) % 3];
                float ha = kind == 0 ? a.x - c : kind == 1 ? a.z - c : a.x - a.z - c;
                float hb = kind == 0 ? b.x - c : kind == 1 ? b.z - c : b.x - b.z - c;
                if (ha * hb > 0.0f || ha == hb)
                    continue;
                float s = ha / (ha - hb);
                /* along the line: z on x = c, else x */
                float along = kind == 0 ? a.z + (b.z - a.z) * s : a.x + (b.x - a.x) * s;
                pmin = vr_minf (pmin, along);
                pmax = vr_maxf (pmax, along);
            }
            if (pmax < pmin)
                continue;
            VrVec2 a = kind == 0 ? vr_v2 (c, pmin) : kind == 1 ? vr_v2 (pmin, c) : vr_v2 (pmin, pmin - c);
            VrVec2 b = kind == 0 ? vr_v2 (c, pmax) : kind == 1 ? vr_v2 (pmax, c) : vr_v2 (pmax, pmax - c);
            /* the field on a cell's line is a plane between the cells' corners on it */
            over_line (&o, a, b, kind == 0 ? 2 : 1);
        }
    }
    float u = o.u, v = vr_minf (o.v, 1.0f - o.u);
    w[0] = 1.0f - u - v;
    w[1] = u;
    w[2] = v;
    return o.best;
}

/* each road's surface (vr-map.h). It lies on the land: each corner on the land there, raised where the land between
 * them would come over its triangles, so that no land is over it anywhere, tilted where the land is (a beach). Where
 * the road goes over a terrace's edge, from one terrace onto another, it is level across and goes up or down no
 * steeper than a terrace in six units: an incline on the lower terrace, its top before the edge all across, however
 * slanting the road's way over it, with a shoulder down to the land on each side. Only an edge the road's middle goes
 * over: one beside it, along whose foot the road only runs, is not climbed (a long causeway would be a wall across the
 * land), and stands on the road's side. The beach has no edge (it rises to the first terrace smoothly) and nothing is
 * climbed there. The stretches where the road is over the land are its ramps */
#define DECK_SLOPE (VR_STEP / 6.0f)
#define DECK_EDGE (VR_ROAD_HALF + 0.15f)
#define DECK_NEAR 4                     /* points: how near the road's middle must go onto a terrace for it to climb */
static void
road_surface (VrMap *map)
{
    const int cols = VR_ROAD_CORNERS;
    for (int ri = 0; ri < map->n_roads; ri++) {
        VrRoad *road = &map->roads[ri];
        int n = road->n;
        road->side = malloc (sizeof (VrVec2) * (size_t) n);
        road->h = malloc (sizeof (float) * (size_t) (n * cols));
        road->ramp = calloc ((size_t) n, 1);
        float *deck = malloc (sizeof (float) * (size_t) n), *middle = malloc (sizeof (float) * (size_t) n);
        float *reach = malloc (sizeof (float) * (size_t) n), *bottom = malloc (sizeof (float) * (size_t) n);
        float *bottom_fill = malloc (sizeof (float) * (size_t) n);
        for (int i = 0; i < n; i++) {
            VrVec2 a = road->pts[i > 0 ? i - 1 : 0], b = road->pts[i + 1 < n ? i + 1 : n - 1];
            VrVec2 t = vr_v2_norm (vr_v2_sub (b, a));
            road->side[i] = vr_v2 (-t.z, t.x);
        }
        /* an edge between two terraces across the road: its top, as far as the road's middle goes onto it near here */
        for (int i = 0; i < n; i++) {
            Round o = land_round (map, road, i, -DECK_EDGE, DECK_EDGE);
            middle[i] = o.middle;
            bottom[i] = o.bottom;
            deck[i] = o.hi_level > o.lo_level ? vr_level_y (o.hi_level) : -1e30f;
        }
        for (int i = 0; i < n; i++) {
            reach[i] = middle[i];
            for (int j = vr_maxi (i - DECK_NEAR, 0); j <= vr_mini (i + DECK_NEAR, n - 1); j++)
                reach[i] = vr_maxf (reach[i], middle[j]);
            deck[i] = vr_minf (deck[i], reach[i]);
        }
        /* no dip between two such edges near each other (a road along an edge that comes and goes): level over it */
        for (int i = 0; i < n; i++) {
            float before = -1e30f, after = -1e30f;
            for (int j = vr_maxi (i - DECK_NEAR, 0); j <= i; j++)
                before = vr_maxf (before, deck[j]);
            for (int j = i; j <= vr_mini (i + DECK_NEAR, n - 1); j++)
                after = vr_maxf (after, deck[j]);
            bottom_fill[i] = vr_minf (before, after);
        }
        for (int i = 0; i < n; i++)
            deck[i] = vr_maxf (deck[i], bottom_fill[i]);
        /* up and down it no steeper than the incline */
        for (int i = 1; i < n; i++) {
            float d = vr_v2_len (vr_v2_sub (road->pts[i], road->pts[i - 1]));
            deck[i] = vr_maxf (deck[i], deck[i - 1] - DECK_SLOPE * d);
        }
        for (int i = n - 2; i >= 0; i--) {
            float d = vr_v2_len (vr_v2_sub (road->pts[i + 1], road->pts[i]));
            deck[i] = vr_maxf (deck[i], deck[i + 1] - DECK_SLOPE * d);
        }
        /* each corner: on the land (a terrace beside the road left out), or the incline */
        for (int i = 0; i < n; i++) {
            float cap = vr_maxf (deck[i], reach[i]);
            for (int c = 1; c < cols - 1; c++) {
                VrVec2 q = vr_road_corner (road, i, c);
                road->h[i * cols + c] = vr_maxf (deck[i], vr_minf (vr_land_y (vr_map_field (map, q.x, q.z)), cap));
            }
        }
        /* raised where the land comes over a triangle between them, each corner no higher than the land's highest on
         * the triangles round it (all at that, no land is over any of them): by their weights where the land is
         * highest over the triangle, those with room, again till none is under the land (a corner raised only lifts
         * the other triangles on it), the last time each straight to its highest */
        float *ceil_h = malloc (sizeof (float) * (size_t) (n * cols));
        for (int k = 0; k < n * cols; k++)
            ceil_h[k] = road->h[k];
        for (int i = 0; i + 1 < n; i++) {
            float cap = vr_maxf (vr_maxf (deck[i], reach[i]), vr_maxf (deck[i + 1], reach[i + 1]));
            for (int c = 1; c <= VR_ROAD_COLS; c++) {
                const int ci[4][2] = { { i, c }, { i, c + 1 }, { i + 1, c + 1 }, { i + 1, c } };
                for (int t = 0; t < 2; t++) {
                    const int k[3] = { 0, t ? 2 : 1, t ? 3 : 2 };
                    VrVec2 p[3];
                    float zero[3] = { 0.0f, 0.0f, 0.0f }, w[3];
                    for (int m = 0; m < 3; m++)
                        p[m] = vr_road_corner (road, ci[k[m]][0], ci[k[m]][1]);
                    float top = over_triangle (map, p, zero, cap, w);
                    for (int m = 0; m < 3; m++) {
                        float *ch = &ceil_h[ci[k[m]][0] * cols + ci[k[m]][1]];
                        *ch = vr_maxf (*ch, top + 0.002f);
                    }
                }
            }
        }
        for (int pass = 0; pass < 12; pass++) {
            bool raised = false;
            for (int i = 0; i + 1 < n; i++) {
                float cap = vr_maxf (vr_maxf (deck[i], reach[i]), vr_maxf (deck[i + 1], reach[i + 1]));
                for (int c = 1; c <= VR_ROAD_COLS; c++) {
                    const int ci[4][2] = { { i, c }, { i, c + 1 }, { i + 1, c + 1 }, { i + 1, c } };
                    for (int t = 0; t < 2; t++) {
                        const int k[3] = { 0, t ? 2 : 1, t ? 3 : 2 };
                        VrVec2 p[3];
                        float y[3], w[3], room[3];
                        int at[3];
                        for (int m = 0; m < 3; m++) {
                            at[m] = ci[k[m]][0] * cols + ci[k[m]][1];
                            p[m] = vr_road_corner (road, ci[k[m]][0], ci[k[m]][1]);
                            y[m] = road->h[at[m]];
                            room[m] = vr_maxf (ceil_h[at[m]] - y[m], 0.0f);
                        }
                        float over = over_triangle (map, p, y, cap, w);
                        if (over <= 0.0005f)
                            continue;
                        raised = true;
                        float ww = 0.0f;
                        for (int m = 0; m < 3; m++)
                            ww += room[m] > 1e-6f ? w[m] * w[m] : 0.0f;
                        for (int m = 0; m < 3; m++)
                            road->h[at[m]] += pass == 11 || ww < 1e-6f
                                                  ? room[m]
                                                  : vr_minf (room[m], (over + 0.002f) * w[m] / ww);
                    }
                }
            }
            if (!raised)
                break;
        }
        free (ceil_h);
        for (int i = 0; i < n; i++) {
            /* the shoulders' outer edges down on the land, its lowest under them (none flat over a dip) */
            for (int c = 0; c < cols; c += cols - 1) {
                int edge = c ? c - 1 : 1;
                float wa = vr_road_corner_w (c), wb = vr_road_corner_w (edge);
                Round o = land_round (map, road, i, vr_minf (wa, wb), vr_maxf (wa, wb));
                road->h[i * cols + c] = vr_minf (o.bottom, road->h[i * cols + edge]);
            }
        }
        /* the incline's stretches have shoulders: where it is over the land */
        for (int i = 0; i + 1 < n; i++)
            road->ramp[i] = deck[i] > -1e29f && deck[i + 1] > -1e29f &&
                            vr_maxf (deck[i], deck[i + 1]) > vr_minf (bottom[i], bottom[i + 1]) + 0.005f;
        /* the stretches over the land, a point more at each end */
        int i = 0;
        while (i + 1 < n) {
            bool over = road->ramp[i];
            for (int c = 1; c <= VR_ROAD_COLS + 1 && !over; c++)
                over = road->h[i * cols + c] > bottom[i] + 0.005f || road->h[(i + 1) * cols + c] > bottom[i + 1] + 0.005f;
            if (!over) {
                i++;
                continue;
            }
            int j = i + 1;
            for (;;) {
                bool more = j + 1 < n && road->ramp[j];
                for (int c = 1; c <= VR_ROAD_COLS + 1 && j + 1 < n && !more; c++)
                    more = road->h[j * cols + c] > bottom[j] + 0.005f || road->h[(j + 1) * cols + c] > bottom[j + 1] + 0.005f;
                if (!more)
                    break;
                j++;
            }
            add_stretch (map, ri, vr_maxi (i - 1, 0), vr_mini (j + 1, n - 1));
            i = j + 1;
        }
        free (deck);
        free (middle);
        free (reach);
        free (bottom);
        free (bottom_fill);
    }
}

/* near a ramp's place: what the map's other things keep away from (see keep_out) */
static bool
near_ramp (const VrMap *map, float x, float z, float margin)
{
    for (int k = 0; k < map->n_keep; k++) {
        const VrRamp *r = &map->keep[k];
        VrVec2 mid = vr_v2_add (r->low, vr_v2_scale (r->dir, (r->len + r->flat) * 0.5f));
        if (vr_v2_len (vr_v2_sub (vr_v2 (x, z), mid)) < (r->len + r->flat) * 0.5f + r->half_w + margin)
            return true;
    }
    return false;
}

static bool
road_near (const VrMap *map, float x, float z, float d)
{
    for (int k = 0; k < 9; k++) {
        int xi = (int) (x + (float) (k % 3 - 1) * d), zi = (int) (z + (float) (k / 3 - 1) * d);
        if (xi >= 0 && zi >= 0 && xi < VR_RASTER && zi < VR_RASTER && map->road_id[zi * VR_RASTER + xi])
            return true;
    }
    return false;
}

/* room for a ramp of `len` from level k up to level up, its top at contour point c, uphill g: the ramp's footprint on
 * level k, a run-up of RUN_UP units before it on level k too (a car must line up for it), its top on level up; no
 * house in the way, no road unless allowed */
#define RUN_UP 7.0f
static bool
ramp_room (const VrMap *map, VrVec2 c, VrVec2 g, float len, int k, int up, float half_w, bool roads_ok)
{
    VrVec2 side = vr_v2 (-g.z, g.x);
    for (float s = -(len + RUN_UP); s <= 3.0f; s += 1.0f)
        for (int w = -1; w <= 1; w++) {
            VrVec2 q = vr_v2_add (vr_v2_add (c, vr_v2_scale (g, s + (s < 0.0f ? 0.0f : 0.5f))),
                                  vr_v2_scale (side, half_w * (float) w));
            float f = vr_map_field (map, q.x, q.z);
            int l = vr_map_level (f);
            if ((s < 0.0f && (l != k || f < 1.0f)) || (s >= 0.0f && l != up) || !clear_of_houses (map, q, 1.0f))
                return false;
            if (!roads_ok && road_near (map, q.x, q.z, 3.0f))
                return false;
        }
    return true;
}

static void
lone_ramps (VrMap *map)
{
    VrRng rng;
    vr_rng_init (&rng, map->seed, "ramps");
    int want = 6 + vr_rng_int (&rng, 6) + shapes[map->region].ramps_extra, made = 0;
    for (int attempt = 0; attempt < 600 && made < want; attempt++) {
        /* one draw a statement: the order of a call's arguments is the compiler's (amd64's gcc and arm64's differ) */
        float px = vr_rng_range (&rng, 30.0f, VR_MAP_SIZE - 30.0f);
        float pz = vr_rng_range (&rng, 30.0f, VR_MAP_SIZE - 30.0f);
        VrVec2 p = vr_v2 (px, pz);
        float f = vr_map_field (map, p.x, p.z);
        int k = vr_map_level (f);
        if (k < 1 || k > VR_LEVELS - 2 || f - floorf (f) < 0.5f)
            continue;
        VrVec2 g = vr_v2_norm (vr_map_gradient (map, p.x, p.z));
        VrVec2 c = p;
        bool found = false;
        for (int s = 0; s < 40; s++) {
            c = vr_v2_add (c, vr_v2_scale (g, 0.25f));
            int l = vr_map_level (vr_map_field (map, c.x, c.z));
            if (l == k + 1) {
                found = true;
                break;
            }
            if (l != k)
                break;
        }
        if (!found)
            continue;
        g = vr_v2_norm (vr_map_gradient (map, c.x, c.z));
        bool ok = ramp_room (map, c, g, 6.0f, k, k + 1, 3.4f, false);
        if (!ok || near_ramp (map, c.x, c.z, 20.0f))
            continue;
        add_edge_ramp (map, c, g, 6.0f, 3.4f, k, k + 1);
        keep_out (map, vr_v2_sub (c, vr_v2_scale (g, 6.0f)), c, 3.5f, 3.4f);
        made++;
    }
}

/* ---- the surface ---- */

static void
raster_surface (VrMap *map)
{
    /* a ford stays water: slow, and a splash */
    bool fords = shapes[map->region].channels > 0;
    for (int z = 0; z < VR_RASTER; z++)
        for (int x = 0; x < VR_RASTER; x++) {
            float px = (float) x + 0.5f, pz = (float) z + 0.5f;
            float f = vr_map_field (map, px, pz);
            VrSurface s;
            if (map->road_id[z * VR_RASTER + x] && !(fords && f < VR_WATER_F))
                s = VR_SURF_ROAD;
            else if (f < VR_DEEP_F)
                s = VR_SURF_DEEP;
            else if (f < VR_WATER_F)
                s = VR_SURF_SHALLOW;
            else if (f < 1.0f)
                s = VR_SURF_SAND;
            else {
                int i = (int) (px / VR_CELL), j = (int) (pz / VR_CELL);
                float sd = map->sand[j * V + i] * 0.25f + map->sand[j * V + i + 1] * 0.25f +
                           map->sand[(j + 1) * V + i] * 0.25f + map->sand[(j + 1) * V + i + 1] * 0.25f;
                s = sd > 0.5f ? VR_SURF_SAND : VR_SURF_MEADOW;
            }
            map->surface[z * VR_RASTER + x] = (uint8_t) s;
        }
    for (int k = 0; k < map->n_keep; k++) {
        const VrRamp *r = &map->keep[k];
        float reach = r->len + r->flat + r->half_w;
        int x0 = vr_clampi ((int) (r->low.x - reach), 0, VR_RASTER - 1), x1 = vr_clampi ((int) (r->low.x + reach), 0, VR_RASTER - 1);
        int z0 = vr_clampi ((int) (r->low.z - reach), 0, VR_RASTER - 1), z1 = vr_clampi ((int) (r->low.z + reach), 0, VR_RASTER - 1);
        for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++)
                if (vr_ramp_y (map, r, (float) x + 0.5f, (float) z + 0.5f) >= 0.0f)
                    map->surface[z * VR_RASTER + x] = VR_SURF_ROAD;
    }
    for (int k = 0; k < map->n_ramps; k++) {
        const VrRamp *r = &map->ramps[k];
        VrVec2 lo, hi;
        ramp_box (map, r, r->i0, r->i1, &lo, &hi);
        int x0 = vr_clampi ((int) lo.x, 0, VR_RASTER - 1), x1 = vr_clampi ((int) hi.x, 0, VR_RASTER - 1);
        int z0 = vr_clampi ((int) lo.z, 0, VR_RASTER - 1), z1 = vr_clampi ((int) hi.z, 0, VR_RASTER - 1);
        for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++) {
                float y = vr_ramp_y (map, r, (float) x + 0.5f, (float) z + 0.5f);
                /* (a road's stretch through a ford stays water while it is under the water) */
                if (y >= 0.0f && (r->road < 0 || y > VR_WATER_Y))
                    map->surface[z * VR_RASTER + x] = VR_SURF_ROAD;
            }
    }
}

/* ---- houses ---- */

static bool
house_fits (const VrMap *map, const VrHouse *h, int level)
{
    VrVec2 ax = vr_dir (h->angle), az = vr_v2 (-ax.z, ax.x);
    for (int a = -2; a <= 2; a++)
        for (int b = -2; b <= 2; b++) {
            VrVec2 p = vr_v2_add (vr_v2 (h->x, h->z), vr_v2_add (vr_v2_scale (ax, h->hw * (float) a * 0.6f),
                                                                vr_v2_scale (az, h->hd * (float) b * 0.6f)));
            float f = vr_map_field (map, p.x, p.z);
            if (f < 1.05f || vr_map_level (f) != level)
                return false;
            int xi = (int) p.x, zi = (int) p.z;
            if (map->road_id[zi * VR_RASTER + xi])
                return false;
        }
    if (near_ramp (map, h->x, h->z, 1.5f))
        return false;
    for (int k = 0; k < map->n_houses; k++) {
        const VrHouse *o = &map->houses[k];
        float d = vr_v2_len (vr_v2_sub (vr_v2 (h->x, h->z), vr_v2 (o->x, o->z)));
        if (d < sqrtf (h->hw * h->hw + h->hd * h->hd) + sqrtf (o->hw * o->hw + o->hd * o->hd) + 0.8f)
            return false;
    }
    return true;
}

static void
build_houses (VrMap *map)
{
    VrRng rng;
    vr_rng_init (&rng, map->seed, "houses");
    map->houses = calloc (400, sizeof (VrHouse));
    for (int r = 0; r < map->n_roads; r++) {
        const VrRoad *road = &map->roads[r];
        float next = vr_rng_range (&rng, 0.0f, 4.0f);
        int side = 1;
        for (int i = 0; i + 1 < road->n && map->n_houses < 380; i++) {
            float at = (float) i * VR_ROAD_SPACING;
            if (at < next)
                continue;
            VrVec2 p = road->pts[i];
            bool in_village = false;
            for (int v = 0; v < map->n_villages; v++)
                in_village |= vr_v2_len (vr_v2_sub (p, map->villages[v])) < 34.0f;
            if (!in_village)
                continue;
            next = at + vr_rng_range (&rng, 3.5f, 6.5f);
            side = -side;
            VrVec2 d = vr_v2_norm (vr_v2_sub (road->pts[i + 1], p)), n = vr_v2 (-d.z, d.x);
            VrHouse h;
            h.hw = vr_rng_range (&rng, 1.5f, 2.2f);
            h.hd = vr_rng_range (&rng, 1.25f, 1.6f);
            h.wall = vr_rng_range (&rng, 1.3f, 1.8f);
            h.roof = h.wall + vr_rng_range (&rng, 0.8f, 1.2f);
            h.roof_colour = (uint8_t) vr_rng_int (&rng, 4);
            float off = VR_ROAD_HALF + h.hd + vr_rng_range (&rng, 1.0f, 2.2f);
            h.x = p.x + n.x * off * (float) side;
            h.z = p.z + n.z * off * (float) side;
            h.angle = vr_atan2 (d.z, d.x) + (vr_rng_float (&rng) < 0.15f ? VR_PI * 0.5f : 0.0f);
            if (house_fits (map, &h, vr_map_level (vr_map_field (map, p.x, p.z))))
                map->houses[map->n_houses++] = h;
        }
    }
    /* farms: alone in the meadows, near a road */
    int farms = 0;
    for (int attempt = 0; attempt < 300 && farms < 8 && map->n_houses < 400; attempt++) {
        VrHouse h;
        h.x = vr_rng_range (&rng, 30.0f, VR_MAP_SIZE - 30.0f);
        h.z = vr_rng_range (&rng, 30.0f, VR_MAP_SIZE - 30.0f);
        h.hw = vr_rng_range (&rng, 1.8f, 2.6f);
        h.hd = vr_rng_range (&rng, 1.3f, 1.7f);
        h.wall = vr_rng_range (&rng, 1.4f, 1.9f);
        h.roof = h.wall + vr_rng_range (&rng, 0.9f, 1.3f);
        h.roof_colour = (uint8_t) vr_rng_int (&rng, 4);
        h.angle = vr_rng_range (&rng, 0.0f, VR_PI);
        if (!road_near (map, h.x, h.z, 10.0f) || road_near (map, h.x, h.z, 4.5f))
            continue;
        float f = vr_map_field (map, h.x, h.z);
        if (vr_map_level (f) >= 1 && house_fits (map, &h, vr_map_level (f))) {
            map->houses[map->n_houses++] = h;
            farms++;
        }
    }
}

/* ---- the course ---- */

typedef struct {
    VrVec2 p;
    bool road;
} Candidate;

static bool
clear_of_houses (const VrMap *map, VrVec2 p, float margin)
{
    for (int k = 0; k < map->n_houses; k++) {
        const VrHouse *h = &map->houses[k];
        if (vr_v2_len (vr_v2_sub (p, vr_v2 (h->x, h->z))) < sqrtf (h->hw * h->hw + h->hd * h->hd) + margin)
            return false;
    }
    return true;
}

static void
place_start (VrMap *map, VrRng *rng)
{
    /* a road point with 30 units of road behind it on one terrace, the grid on them */
    int best_r = -1, best_i = -1;
    float best = -1.0f;
    for (int r = 0; r < map->n_roads; r++) {
        const VrRoad *road = &map->roads[r];
        for (int i = 22; i + 6 < road->n; i += 3) {
            int l = vr_map_level (vr_map_field (map, road->pts[i].x, road->pts[i].z));
            bool ok = l >= 1;
            for (int k = i - 22; k <= i + 6 && ok; k++)
                ok = vr_map_level (vr_map_field (map, road->pts[k].x, road->pts[k].z)) == l &&
                     !near_ramp (map, road->pts[k].x, road->pts[k].z, 1.0f);
            if (!ok)
                continue;
            float score = vr_rng_float (rng);
            if (score > best) {
                best = score;
                best_r = r;
                best_i = i;
            }
        }
    }
    if (best_r < 0) {
        /* no road long enough (a map of islets): the flattest dry point near the middle */
        VrVec2 c = vr_v2 (VR_MAP_SIZE * 0.5f, VR_MAP_SIZE * 0.5f);
        for (float rad = 0.0f; rad < 150.0f; rad += 4.0f) {
            VrVec2 p = vr_v2_add (c, vr_v2 (rad, rad * 0.5f));
            if (vr_map_field (map, p.x, p.z) >= 1.2f && flat_around (map, p.x, p.z, 18.0f)) {
                c = p;
                break;
            }
        }
        map->pins[0] = (VrPin) { c.x, c.z };
        map->start_angle = 0.0f;
        for (int k = 0; k < VR_GRID_SLOTS; k++)
            map->grid[k] = vr_v2 (c.x - 5.0f - 5.0f * (float) (k / 2), c.z + ((k & 1) ? 1.7f : -1.7f));
        return;
    }
    const VrRoad *road = &map->roads[best_r];
    float at = (float) best_i * VR_ROAD_SPACING;
    VrVec2 dir;
    VrVec2 p = road_at (road, at, &dir);
    map->pins[0] = (VrPin) { p.x, p.z };
    map->start_angle = vr_atan2 (dir.z, dir.x);
    for (int k = 0; k < VR_GRID_SLOTS; k++) {
        VrVec2 d;
        VrVec2 q = road_at (road, at - 5.0f - 5.0f * (float) (k / 2), &d);
        VrVec2 n = vr_v2 (-d.z, d.x);
        map->grid[k] = vr_v2_add (q, vr_v2_scale (n, (k & 1) ? 1.7f : -1.7f));
    }
}

static void
place_pins (VrMap *map)
{
    VrRng rng;
    vr_rng_init (&rng, map->seed, "pins");
    place_start (map, &rng);
    map->n_pins = 1;

    int cap = 4000, nc = 0;
    Candidate *cand = malloc (sizeof (Candidate) * (size_t) cap);
    for (int r = 0; r < map->n_roads; r++)
        for (int i = 2; i + 2 < map->roads[r].n && nc < cap; i += 4) {
            VrVec2 p = map->roads[r].pts[i];
            if (!near_ramp (map, p.x, p.z, 3.0f) && vr_map_level (vr_map_field (map, p.x, p.z)) >= 1)
                cand[nc++] = (Candidate) { p, true };
        }
    for (float z = 24.0f; z < VR_MAP_SIZE - 24.0f && nc < cap; z += 9.0f)
        for (float x = 24.0f; x < VR_MAP_SIZE - 24.0f && nc < cap; x += 9.0f) {
            float f = vr_map_field (map, x, z);
            float fr = f - floorf (f);
            if (f < 1.2f || fr < 0.15f || fr > 0.85f || road_near (map, x, z, 7.0f) || near_ramp (map, x, z, 4.0f) ||
                !flat_around (map, x, z, 4.0f))
                continue;
            cand[nc++] = (Candidate) { vr_v2 (x, z), false };
        }

    VrVec2 at = vr_v2 (map->pins[0].x, map->pins[0].z);
    float heading = map->start_angle;
    for (int k = 1; k <= COURSE_PINS; k++) {
        int pick = -1;
        for (int relax = 0; relax < 3 && pick < 0; relax++) {
            float dmin = relax == 0 ? 75.0f : relax == 1 ? 55.0f : 35.0f;
            float dmax = relax == 0 ? 125.0f : relax == 1 ? 150.0f : 200.0f;
            float sep = relax == 0 ? 45.0f : relax == 1 ? 30.0f : 15.0f;
            float best = -1.0f;
            for (int c = 0; c < nc; c++) {
                VrVec2 d = vr_v2_sub (cand[c].p, at);
                float dist = vr_v2_len (d);
                if (dist < dmin || dist > dmax)
                    continue;
                float turn = vr_absf (vr_wrap (vr_atan2 (d.z, d.x) - heading));
                if (turn > (k == 1 ? 0.9f : 2.0f) + 0.4f * (float) relax)
                    continue;
                bool apart = clear_of_houses (map, cand[c].p, 4.0f);
                for (int q = 0; q < map->n_pins && apart; q++)
                    apart = vr_v2_len (vr_v2_sub (cand[c].p, vr_v2 (map->pins[q].x, map->pins[q].z))) >= sep;
                for (int g = 0; g < VR_GRID_SLOTS && apart; g++)
                    apart = vr_v2_len (vr_v2_sub (cand[c].p, map->grid[g])) >= 20.0f;
                if (!apart)
                    continue;
                /* off the road every other pin or so: the shortcuts are the game */
                bool want_road = (k % 3) != 2;
                float score = vr_rng_float (&rng) + (cand[c].road == want_road ? 0.6f : 0.0f) - turn * 0.15f;
                if (score > best) {
                    best = score;
                    pick = c;
                }
            }
        }
        if (pick < 0)
            break;
        VrVec2 d = vr_v2_sub (cand[pick].p, at);
        heading = vr_atan2 (d.z, d.x);
        at = cand[pick].p;
        map->pins[map->n_pins++] = (VrPin) { at.x, at.z };
    }
    free (cand);
}

/* ---- trees ---- */

static bool
tree_spot (const VrMap *map, float x, float z, float canopy)
{
    float f = vr_map_field (map, x, z);
    if (f < 1.1f)
        return false;
    float g = vr_v2_len (vr_map_gradient (map, x, z));
    float fr = f - floorf (f);
    float edge = vr_minf (fr, 1.0f - fr) / vr_maxf (g, 1e-4f);
    if (edge < canopy * 0.8f || road_near (map, x, z, 3.6f) || near_ramp (map, x, z, 2.0f))
        return false;
    for (int k = 0; k < map->n_pins; k++)
        if (vr_v2_len (vr_v2_sub (vr_v2 (x, z), vr_v2 (map->pins[k].x, map->pins[k].z))) < 9.0f)
            return false;
    for (int k = 0; k < VR_GRID_SLOTS; k++)
        if (vr_v2_len (vr_v2_sub (vr_v2 (x, z), map->grid[k])) < 8.0f)
            return false;
    return clear_of_houses (map, vr_v2 (x, z), 2.0f);
}

static void
plant_trees (VrMap *map)
{
    VrRng rng;
    vr_rng_init (&rng, map->seed, "trees");
    uint64_t wood_seed = vr_rng_next (&rng);
    float thr = vr_rng_range (&rng, 0.55f, 0.61f) + shapes[map->region].wood_shift;
    int cap = 6000;
    map->trees = calloc ((size_t) cap, sizeof (VrTree));
    for (int j = 2; j < N - 2; j++)
        for (int i = 2; i < N - 2 && map->n_trees < cap; i++) {
            float x = ((float) i + 0.5f) * VR_CELL + vr_rng_range (&rng, -0.7f, 0.7f);
            float z = ((float) j + 0.5f) * VR_CELL + vr_rng_range (&rng, -0.7f, 0.7f);
            float wood = vr_fbm2 (wood_seed, x / 52.0f, z / 52.0f, 3, 0.55f);
            float p = vr_clampf ((wood - thr) * 7.0f, 0.0f, 0.8f);
            if (p <= 0.0f)
                p = 0.01f;
            if (vr_map_surface (map, x, z) == VR_SURF_SAND)
                p *= 0.15f;
            float roll = vr_rng_float (&rng);
            float canopy = vr_rng_range (&rng, 1.25f, 1.85f);
            float height = vr_rng_range (&rng, 2.5f, 3.5f);
            int shade = vr_rng_int (&rng, 4);
            if (roll >= p || !tree_spot (map, x, z, canopy))
                continue;
            map->trees[map->n_trees++] = (VrTree) { x, z, 0.75f, canopy, height, (uint8_t) shade };
        }
}

static void
build_buckets (VrMap *map)
{
    int nb = VR_BUCKETS * VR_BUCKETS, total = map->n_trees + map->n_houses;
    free (map->bucket_start);
    free (map->bucket_items);
    map->bucket_start = calloc ((size_t) nb + 1, sizeof (int));
    map->bucket_items = malloc (sizeof (int) * (size_t) (total > 0 ? total : 1));
    int *count = calloc ((size_t) nb, sizeof (int));
    int *which = malloc (sizeof (int) * (size_t) (total > 0 ? total : 1));
    for (int k = 0; k < total; k++) {
        float x = k < map->n_trees ? map->trees[k].x : map->houses[k - map->n_trees].x;
        float z = k < map->n_trees ? map->trees[k].z : map->houses[k - map->n_trees].z;
        int b = vr_clampi ((int) (z / VR_BUCKET), 0, VR_BUCKETS - 1) * VR_BUCKETS +
                vr_clampi ((int) (x / VR_BUCKET), 0, VR_BUCKETS - 1);
        which[k] = b;
        count[b]++;
    }
    for (int b = 0; b < nb; b++)
        map->bucket_start[b + 1] = map->bucket_start[b] + count[b];
    memset (count, 0, sizeof (int) * (size_t) nb);
    for (int k = 0; k < total; k++)
        map->bucket_items[map->bucket_start[which[k]] + count[which[k]]++] = k;
    free (count);
    free (which);
}

/* a ramp up out of a pocket: from the trapped node n toward its higher neighbour, on the contour between them */
static bool
ramp_out (VrMap *map, int n, int m)
{
    VrVec2 a = vr_v2 (((float) (n % N) + 0.5f) * VR_CELL, ((float) (n / N) + 0.5f) * VR_CELL);
    int k = vr_map_level (vr_map_field (map, a.x, a.z));
    VrVec2 g = vr_v2_norm (vr_map_gradient (map, a.x, a.z));
    VrVec2 c = a;
    int up = -1;
    for (int s = 0; s < 40; s++) {
        c = vr_v2_add (c, vr_v2_scale (g, 0.25f));
        int l = vr_map_level (vr_map_field (map, c.x, c.z));
        if (l != k) {
            up = l;
            break;
        }
    }
    (void) m;
    if (up <= k || k < 1)
        return false;
    float len = 6.0f * (float) (up - k);
    if (!ramp_room (map, c, g, len, k, up, 3.4f, true))
        return false;
    /* (a pocket a ramp did not let out is not given the same ramp again) */
    for (int r = 0; r < map->n_ramps; r++)
        if (map->ramps[r].road < 0 && vr_v2_len (vr_v2_sub (map->ramps[r].low, vr_v2_sub (c, vr_v2_scale (g, len)))) < 3.0f)
            return false;
    if (!add_edge_ramp (map, c, g, len, 3.4f, k, up))
        return false;
    keep_out (map, vr_v2_sub (c, vr_v2_scale (g, len)), c, 3.5f, 3.4f);
    const VrRamp *r = &map->ramps[map->n_ramps - 1];
    int kept = 0;
    for (int t = 0; t < map->n_trees; t++) {
        VrRamp wide = *r;
        wide.half_w += 2.0f;
        wide.low = vr_v2_sub (wide.low, vr_v2_scale (wide.dir, 2.0f));
        wide.len += 2.0f;
        wide.flat += 2.0f;
        if (vr_ramp_y (map, &wide, map->trees[t].x, map->trees[t].z) < 0.0f)
            map->trees[kept++] = map->trees[t];
    }
    map->n_trees = kept;
    return true;
}

/* no pocket a car can drop into and never leave: each gets a ramp up, wherever one fits */
static void
fix_traps (VrMap *map)
{
    uint8_t *ok = malloc (N * N), *seen = malloc (N * N);
    int *stack = malloc (sizeof (int) * N * N);
    for (int round = 0; round < 6; round++) {
        VrRoutes *routes = vr_routes_new_graph (map);
        vr_routes_reaching (routes, vr_routes_node (map->pins[0].x, map->pins[0].z), ok);
        memset (seen, 0, N * N);
        int fixed = 0;
        for (int n0 = 0; n0 < N * N; n0++) {
            if (ok[n0] || seen[n0] || !vr_routes_open (routes, n0))
                continue;
            /* the pocket: trapped open nodes joined to n0 */
            int top = 0, size = 0;
            int border[64], nb = 0;
            stack[top++] = n0;
            seen[n0] = 1;
            while (top) {
                int n = stack[--top];
                size++;
                for (int d = 0; d < 8; d++) {
                    int i = n % N + vr_dir_dx[d], j = n / N + vr_dir_dz[d];
                    if (i < 0 || j < 0 || i >= N || j >= N)
                        continue;
                    int m = j * N + i;
                    if (!vr_routes_open (routes, m))
                        continue;
                    if (ok[m]) {
                        if (nb < 64 && d < 4)
                            border[nb++] = n * 4 + d;
                    } else if (!seen[m]) {
                        seen[m] = 1;
                        stack[top++] = m;
                    }
                }
            }
            if (size < 30)
                continue;
            for (int b = 0; b < nb; b++) {
                int n = border[(b * 7) % nb] / 4, d = border[(b * 7) % nb] % 4;
                int m = (n / N + vr_dir_dz[d]) * N + n % N + vr_dir_dx[d];
                if (ramp_out (map, n, m)) {
                    fixed++;
                    break;
                }
            }
        }
        vr_routes_free (routes);
        if (!fixed)
            break;
        raster_surface (map);
        build_buckets (map);
    }
    free (ok);
    free (seen);
    free (stack);
}

/* every leg drivable: a pin no car can reach (a plateau with no ramp up) moves to the nearest road */
static void
check_course (VrMap *map)
{
    for (int round = 0; round < 8; round++) {
        VrRoutes *routes = vr_routes_new (map);
        int bad = -1;
        for (int k = 1; k < map->n_pins && bad < 0; k++)
            if (vr_routes_dist_exact (routes, k, map->pins[k - 1].x, map->pins[k - 1].z) == VR_UNREACHABLE)
                bad = k;
        vr_routes_free (routes);
        if (bad < 0)
            return;
        VrVec2 p = vr_map_nearest_road (map, map->pins[bad].x, map->pins[bad].z, NULL);
        if (bad == 0 || (p.x == map->pins[bad].x && p.z == map->pins[bad].z)) {
            /* even the road is cut off: the course ends before it */
            map->n_pins = bad;
            return;
        }
        map->pins[bad] = (VrPin) { p.x, p.z };
        /* the trees round its new place go */
        int kept = 0;
        for (int t = 0; t < map->n_trees; t++)
            if (vr_v2_len (vr_v2_sub (vr_v2 (map->trees[t].x, map->trees[t].z), p)) >= 9.0f)
                map->trees[kept++] = map->trees[t];
        map->n_trees = kept;
        build_buckets (map);
    }
}

VrMap *
vr_map_new (uint64_t seed)
{
    return vr_map_new_in (seed, VR_REGION_OPEN);
}

static VrMap *
generate (uint64_t seed, VrRegion region)
{
    VrMap *map = calloc (1, sizeof *map);
    map->seed = seed;
    map->region = region;
    make_land (map);
    place_villages (map);
    lay_roads (map);
    raster_roads (map);
    road_surface (map);
    road_crossings (map);
    lone_ramps (map);
    raster_surface (map);
    build_houses (map);
    place_pins (map);
    plant_trees (map);
    build_buckets (map);
    fix_traps (map);
    check_course (map);
    return map;
}

/* a map whose land leaves too little room for the whole course (some in ten of the delta's, the lakes' and the
 * highland's, fewer of the others: a course of a pin or two, or none) is made again from a seed of its own seed's,
 * until it has every pin: the same seed always comes to the same map, and a map that had them is as it was */
VrMap *
vr_map_new_in (uint64_t seed, VrRegion region)
{
    region = region < VR_N_REGIONS ? region : VR_REGION_OPEN;
    VrMap *map = generate (seed, region);
    for (uint64_t again = 1; again <= 8 && map->n_pins < COURSE_PINS + 1; again++) {
        VrMap *other = generate (vr_mix64 (seed ^ (again * 0x9e3779b97f4a7c15ull)), region);
        if (other->n_pins > map->n_pins) {
            vr_map_free (map);
            map = other;
        } else {
            vr_map_free (other);
        }
    }
    return map;
}

void
vr_map_free (VrMap *map)
{
    if (!map)
        return;
    for (int r = 0; r < map->n_roads; r++) {
        free (map->roads[r].pts);
        free (map->roads[r].side);
        free (map->roads[r].h);
        free (map->roads[r].ramp);
    }
    free (map->trees);
    free (map->houses);
    free (map->bucket_start);
    free (map->bucket_items);
    free (map);
}

uint64_t
vr_map_hash (const VrMap *map)
{
    uint64_t h = VR_HASH_START;
    /* (the open country's hashes as they were) */
    if (map->region != VR_REGION_OPEN)
        h = vr_hash_int (h, map->region);
    for (int k = 0; k < V * V; k++) {
        h = vr_hash_float (h, map->field[k]);
        h = vr_hash_float (h, map->sand[k]);
    }
    h = vr_hash_bytes (h, map->surface, sizeof map->surface);
    h = vr_hash_bytes (h, map->road_id, sizeof map->road_id);
    for (int r = 0; r < map->n_roads; r++)
        for (int i = 0; i < map->roads[r].n; i++) {
            h = vr_hash_float (h, map->roads[r].pts[i].x);
            h = vr_hash_float (h, map->roads[r].pts[i].z);
            for (int c = 0; c < VR_ROAD_CORNERS; c++)
                h = vr_hash_float (h, vr_road_corner_y (&map->roads[r], i, c));
            h = vr_hash_int (h, i + 1 < map->roads[r].n ? map->roads[r].ramp[i] : 0);
        }
    for (int k = 0; k < map->n_ramps; k++) {
        const VrRamp *r = &map->ramps[k];
        float v[] = { r->low.x, r->low.z, r->high.x, r->high.z, r->len, r->flat, r->half_w, r->y0, r->y1 };
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
            h = vr_hash_float (h, v[i]);
        h = vr_hash_int (h, r->road);
        h = vr_hash_int (h, r->i0);
        h = vr_hash_int (h, r->i1);
    }
    for (int k = 0; k < map->n_trees; k++) {
        const VrTree *t = &map->trees[k];
        float v[] = { t->x, t->z, t->r, t->canopy, t->height };
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
            h = vr_hash_float (h, v[i]);
        h = vr_hash_int (h, t->shade);
    }
    for (int k = 0; k < map->n_houses; k++) {
        const VrHouse *o = &map->houses[k];
        float v[] = { o->x, o->z, o->angle, o->hw, o->hd, o->wall, o->roof };
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
            h = vr_hash_float (h, v[i]);
        h = vr_hash_int (h, o->roof_colour);
    }
    for (int k = 0; k < map->n_pins; k++) {
        h = vr_hash_float (h, map->pins[k].x);
        h = vr_hash_float (h, map->pins[k].z);
    }
    for (int k = 0; k < VR_GRID_SLOTS; k++) {
        h = vr_hash_float (h, map->grid[k].x);
        h = vr_hash_float (h, map->grid[k].z);
    }
    h = vr_hash_float (h, map->start_angle);
    h = vr_hash_int (h, map->n_roads);
    h = vr_hash_int (h, map->n_ramps);
    h = vr_hash_int (h, map->n_trees);
    h = vr_hash_int (h, map->n_houses);
    h = vr_hash_int (h, map->n_pins);
    return h;
}
