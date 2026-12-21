/* vr-mesh: the map's geometry and the things on it (vr-mesh.h). */
#include "vr-mesh.h"

#include "vr-palette.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define V (VR_MAP_N + 1)

static const float LIGHT[3] = { -0.4198f, 0.8199f, -0.3893f };

void
vr_verts_free (VrVerts *v)
{
    free (v->v);
    *v = (VrVerts) { 0 };
}

void
vr_obj_free (VrObjMesh *m)
{
    free (m->v);
    *m = (VrObjMesh) { 0 };
}

static uint8_t
byte (float v)
{
    v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    return (uint8_t) (v * 255.0f + 0.5f);
}

static VrRgb
shade (VrRgb c, float t)
{
    return (VrRgb) { c.r * t, c.g * t, c.b * t };
}

static VrRgb
mix (VrRgb a, VrRgb b, float t)
{
    return (VrRgb) { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

static void
put (VrVerts *b, float x, float y, float z, VrRgb c, uint8_t mat)
{
    if (b->n == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 4096;
        b->v = realloc (b->v, sizeof (VrVert) * b->cap);
    }
    b->v[b->n++] = (VrVert) { x, y, z, { byte (c.r), byte (c.g), byte (c.b), mat } };
}

static void
quad (VrVerts *b, const float p[4][3], VrRgb c, uint8_t mat)
{
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++)
        put (b, p[idx[i]][0], p[idx[i]][1], p[idx[i]][2], c, mat);
}

/* ---- marching triangles ---- */

typedef struct {
    float x, z, f, s;
} PV;

/* the part of polygon `in` where sign × (attribute − thr) ≥ 0; attribute 0 the field, 1 the sand */
static int
clip (const PV *in, int n, PV *out, int attr, float thr, float sign)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        PV a = in[i], b = in[(i + 1) % n];
        float va = sign * ((attr ? a.s : a.f) - thr), vb = sign * ((attr ? b.s : b.f) - thr);
        if (va >= 0.0f)
            out[m++] = a;
        if ((va >= 0.0f) != (vb >= 0.0f)) {
            float t = va / (va - vb);
            out[m++] = (PV) { a.x + (b.x - a.x) * t, a.z + (b.z - a.z) * t, a.f + (b.f - a.f) * t,
                              a.s + (b.s - a.s) * t };
        }
    }
    return m;
}

static void
fan_flat (VrVerts *b, const PV *p, int n, float y, VrRgb c, uint8_t mat)
{
    for (int i = 1; i + 1 < n; i++) {
        put (b, p[0].x, y, p[0].z, c, mat);
        put (b, p[i].x, y, p[i].z, c, mat);
        put (b, p[i + 1].x, y, p[i + 1].z, c, mat);
    }
}

static float
tone_of (float nx, float ny, float nz)
{
    float l = sqrtf (nx * nx + ny * ny + nz * nz);
    if (l < 1e-6f)
        return 1.0f;
    float ndl = (nx * LIGHT[0] + ny * LIGHT[1] + nz * LIGHT[2]) / l;
    return ndl > 0.78f ? 1.0f : ndl > 0.45f ? 0.93f : 0.84f;
}

/* the beach: heights from the field, each triangle shaded by its slope */
static void
fan_beach (VrVerts *b, const PV *p, int n, VrRgb c)
{
    for (int i = 1; i + 1 < n; i++) {
        const PV *q[3] = { &p[0], &p[i], &p[i + 1] };
        float y[3];
        for (int k = 0; k < 3; k++)
            y[k] = vr_land_y (q[k]->f);
        float ux = q[1]->x - q[0]->x, uy = y[1] - y[0], uz = q[1]->z - q[0]->z;
        float vx = q[2]->x - q[0]->x, vy = y[2] - y[0], vz = q[2]->z - q[0]->z;
        float nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        if (ny < 0.0f) {
            nx = -nx;
            ny = -ny;
            nz = -nz;
        }
        VrRgb t = shade (c, tone_of (nx, ny, nz));
        for (int k = 0; k < 3; k++)
            put (b, q[k]->x, y[k], q[k]->z, t, VR_MAT_LAND);
    }
}

/* where the field crosses thr in the triangle: false if it does not */
static bool
crossing (const PV t[3], float thr, float a[2], float b[2])
{
    float pts[2][2];
    int m = 0;
    for (int e = 0; e < 3 && m < 2; e++) {
        const PV *p = &t[e], *q = &t[(e + 1) % 3];
        float dp = p->f - thr, dq = q->f - thr;
        if ((dp < 0.0f) != (dq < 0.0f)) {
            float s = dp / (dp - dq);
            pts[m][0] = p->x + (q->x - p->x) * s;
            pts[m][1] = p->z + (q->z - p->z) * s;
            m++;
        }
    }
    if (m < 2)
        return false;
    a[0] = pts[0][0];
    a[1] = pts[0][1];
    b[0] = pts[1][0];
    b[1] = pts[1][1];
    return true;
}

/* the field's gradient over a triangle, as a unit vector uphill */
static void
uphill (const PV t[3], float g[2])
{
    float e1x = t[1].x - t[0].x, e1z = t[1].z - t[0].z, e2x = t[2].x - t[0].x, e2z = t[2].z - t[0].z;
    float d1 = t[1].f - t[0].f, d2 = t[2].f - t[0].f;
    float det = e1x * e2z - e1z * e2x;
    float a = (d1 * e2z - d2 * e1z) / det, c = (e1x * d2 - e2x * d1) / det;
    float l = sqrtf (a * a + c * c);
    g[0] = l > 1e-9f ? a / l : 1.0f;
    g[1] = l > 1e-9f ? c / l : 0.0f;
}

/* a strip of `w` along a..b, off it by `dir` (unit), at height y */
static void
strip (VrVerts *b, const float a[2], const float e[2], const float dir[2], float w, float y, VrRgb c, uint8_t mat)
{
    float p[4][3] = {
        { a[0], y, a[1] },
        { e[0], y, e[1] },
        { e[0] + dir[0] * w, y, e[1] + dir[1] * w },
        { a[0] + dir[0] * w, y, a[1] + dir[1] * w },
    };
    quad (b, p, c, mat);
}

static VrRgb
level_colour (int k)
{
    return VR_RGB (vr_level_hex[k]);
}

static void
land_triangle (VrVerts *b, const PV t[3])
{
    PV p[12], q[12], r[12];
    int n;

    /* the beach, above the water */
    n = clip (t, 3, p, 0, 1.0f, -1.0f);
    if (n >= 3) {
        int m = clip (p, n, q, 0, VR_WATER_F, 1.0f);
        if (m >= 3)
            fan_beach (b, q, m, VR_RGB (0xecdcaa));
    }
    /* the terraces' tops, each split into sand and meadow */
    for (int k = 1; k < VR_LEVELS; k++) {
        n = clip (t, 3, p, 0, (float) k, 1.0f);
        if (n < 3)
            continue;
        if (k < VR_LEVELS - 1) {
            int m = clip (p, n, q, 0, (float) (k + 1), -1.0f);
            memcpy (p, q, sizeof (PV) * (size_t) m);
            n = m;
            if (n < 3)
                continue;
        }
        float y = vr_level_y (k);
        int m = clip (p, n, q, 1, 0.5f, 1.0f);
        if (m >= 3 && k <= 3)
            fan_flat (b, q, m, y, mix (VR_SAND, level_colour (k), 0.25f), VR_MAT_LAND);
        else if (m >= 3)
            fan_flat (b, q, m, y, level_colour (k), VR_MAT_LAND);
        m = clip (p, n, r, 1, 0.5f, -1.0f);
        if (m >= 3)
            fan_flat (b, r, m, y, level_colour (k), VR_MAT_LAND);
    }
    /* the edges: a wall down from each terrace (the beach has none), an inked line along its top */
    float g[2];
    uphill (t, g);
    for (int k = 1; k < VR_LEVELS; k++) {
        float a[2], e[2];
        if (!crossing (t, (float) k, a, e))
            continue;
        float yt = vr_level_y (k);
        if (k >= 2) {
            float yb = vr_level_y (k - 1);
            float wall[4][3] = { { a[0], yb, a[1] }, { e[0], yb, e[1] }, { e[0], yt, e[1] }, { a[0], yt, a[1] } };
            float facing = -(g[0] * LIGHT[0] + g[1] * LIGHT[2]);
            VrRgb wc = mix (shade (level_colour (k), 0.74f), VR_INK, 0.08f);
            quad (b, wall, shade (wc, facing > 0.05f ? 1.0f : 0.8f), VR_MAT_LAND);
            strip (b, a, e, g, 0.3f, yt + 0.012f, VR_INK, VR_MAT_INK);
            /* and a fine line at its foot */
            float out[2] = { -g[0], -g[1] };
            strip (b, a, e, out, 0.1f, yb + 0.012f, mix (VR_INK, level_colour (k - 1), 0.45f), VR_MAT_INK);
        } else {
            strip (b, a, e, g, 0.16f, yt + 0.012f, mix (VR_INK, level_colour (1), 0.5f), VR_MAT_INK);
        }
    }
    /* the water, shallow and deep, and two coastlines on it */
    n = clip (t, 3, p, 0, VR_WATER_F, -1.0f);
    if (n >= 3) {
        int m = clip (p, n, q, 0, VR_DEEP_F, -1.0f);
        if (m >= 3)
            fan_flat (b, q, m, VR_WATER_Y, VR_SEA_DEEP, VR_MAT_WATER);
        m = clip (p, n, r, 0, VR_DEEP_F, 1.0f);
        if (m >= 3)
            fan_flat (b, r, m, VR_WATER_Y, VR_SEA, VR_MAT_WATER);
    }
    float a[2], e[2], down[2] = { -g[0], -g[1] };
    if (crossing (t, VR_WATER_F, a, e))
        strip (b, a, e, down, 0.38f, VR_WATER_Y + 0.012f, mix (VR_INK, VR_SEA_LINE, 0.45f), VR_MAT_INK);
    if (crossing (t, VR_WATER_F - 0.17f, a, e))
        strip (b, a, e, down, 0.16f, VR_WATER_Y + 0.012f, VR_SEA_LINE, VR_MAT_INK);
}

static PV
corner_pv (const VrMap *map, int i, int j)
{
    return (PV) { (float) i * VR_CELL, (float) j * VR_CELL, map->field[j * V + i], map->sand[j * V + i] };
}

/* a cell wholly on one terrace (and one side of the sand), or wholly under water: its code, else -100 */
static int
uniform_code (const VrMap *map, int i, int j)
{
    float f[4] = { map->field[j * V + i], map->field[j * V + i + 1], map->field[(j + 1) * V + i],
                   map->field[(j + 1) * V + i + 1] };
    float s[4] = { map->sand[j * V + i], map->sand[j * V + i + 1], map->sand[(j + 1) * V + i],
                   map->sand[(j + 1) * V + i + 1] };
    bool deep = true, water = true;
    for (int k = 0; k < 4; k++) {
        deep &= f[k] <= VR_DEEP_F - 0.17f;
        water &= f[k] <= VR_DEEP_F;
    }
    if (deep)
        return -2;
    if (water)
        return -3;
    int level = vr_map_level (f[0]);
    if (f[0] < 1.0f)
        return -100;
    bool sand = s[0] >= 0.5f;
    for (int k = 1; k < 4; k++)
        if (f[k] < 1.0f || vr_map_level (f[k]) != level || (s[k] >= 0.5f) != sand)
            return -100;
    return level * 2 + (sand && level <= 3 ? 1 : 0);
}

void
vr_mesh_land (const VrMap *map, VrVerts *out)
{
    for (int j = 0; j < VR_MAP_N; j++) {
        int i = 0;
        while (i < VR_MAP_N) {
            int code = uniform_code (map, i, j);
            if (code == -100) {
                PV c00 = corner_pv (map, i, j), c10 = corner_pv (map, i + 1, j);
                PV c01 = corner_pv (map, i, j + 1), c11 = corner_pv (map, i + 1, j + 1);
                PV t1[3] = { c00, c10, c11 }, t2[3] = { c00, c11, c01 };
                land_triangle (out, t1);
                land_triangle (out, t2);
                i++;
                continue;
            }
            int end = i + 1;
            while (end < VR_MAP_N && uniform_code (map, end, j) == code)
                end++;
            float x0 = (float) i * VR_CELL, x1 = (float) end * VR_CELL;
            float z0 = (float) j * VR_CELL, z1 = (float) (j + 1) * VR_CELL;
            if (code == -2 || code == -3) {
                float p[4][3] = { { x0, VR_WATER_Y, z0 }, { x1, VR_WATER_Y, z0 }, { x1, VR_WATER_Y, z1 },
                                  { x0, VR_WATER_Y, z1 } };
                quad (out, p, VR_SEA_DEEP, VR_MAT_WATER);
            } else {
                int level = code / 2;
                float y = vr_level_y (level);
                VrRgb c = (code & 1) ? mix (VR_SAND, level_colour (level), 0.25f) : level_colour (level);
                float p[4][3] = { { x0, y, z0 }, { x1, y, z0 }, { x1, y, z1 }, { x0, y, z1 } };
                quad (out, p, c, VR_MAT_LAND);
            }
            i = end;
        }
    }
    /* the open sea round the map */
    const float far = 400.0f, s = VR_MAP_SIZE, y = VR_WATER_Y;
    float rings[4][4][3] = {
        { { -far, y, -far }, { s + far, y, -far }, { s + far, y, 0 }, { -far, y, 0 } },
        { { -far, y, s }, { s + far, y, s }, { s + far, y, s + far }, { -far, y, s + far } },
        { { -far, y, 0 }, { 0, y, 0 }, { 0, y, s }, { -far, y, s } },
        { { s, y, 0 }, { s + far, y, 0 }, { s + far, y, s }, { s, y, s } },
    };
    for (int k = 0; k < 4; k++)
        quad (out, rings[k], VR_SEA_DEEP, VR_MAT_WATER);
}

/* ---- roads and ramps ---- */

static float
ground_at (const VrMap *map, float x, float z)
{
    return vr_map_ground (map, x, z);
}

static void
ramp_mesh (const VrMap *map, const VrRamp *r, VrVerts *out)
{
    VrVec2 side = vr_v2 (-r->dir.z, r->dir.x);
    VrVec2 far = vr_v2_add (r->high, vr_v2_scale (r->dir, r->flat));
    float hw = r->half_w;
    VrVec2 ll = vr_v2_sub (r->low, vr_v2_scale (side, hw)), lr = vr_v2_add (r->low, vr_v2_scale (side, hw));
    VrVec2 hl = vr_v2_sub (r->high, vr_v2_scale (side, hw)), hr = vr_v2_add (r->high, vr_v2_scale (side, hw));
    VrVec2 fl = vr_v2_sub (far, vr_v2_scale (side, hw)), fr = vr_v2_add (far, vr_v2_scale (side, hw));
    float y0 = r->y0 + 0.02f, y1 = r->y1 + 0.02f, base = r->y0 - 0.05f;
    float slope[4][3] = { { ll.x, y0, ll.z }, { lr.x, y0, lr.z }, { hr.x, y1, hr.z }, { hl.x, y1, hl.z } };
    quad (out, slope, VR_RAMP, VR_MAT_RAMP);
    float top[4][3] = { { hl.x, y1, hl.z }, { hr.x, y1, hr.z }, { fr.x, y1, fr.z }, { fl.x, y1, fl.z } };
    quad (out, top, VR_RAMP, VR_MAT_LAND);
    for (int s = 0; s < 2; s++) {
        VrVec2 a = s ? lr : ll, h = s ? hr : hl, f = s ? fr : fl;
        float facing = (s ? 1.0f : -1.0f) * (side.x * LIGHT[0] + side.z * LIGHT[2]);
        VrRgb c = shade (VR_RAMP_SIDE, facing > 0.0f ? 1.0f : 0.82f);
        put (out, a.x, base, a.z, c, VR_MAT_LAND);
        put (out, h.x, y1, h.z, c, VR_MAT_LAND);
        put (out, h.x, base, h.z, c, VR_MAT_LAND);
        float wall[4][3] = { { h.x, base, h.z }, { h.x, y1, h.z }, { f.x, y1, f.z }, { f.x, base, f.z } };
        quad (out, wall, c, VR_MAT_LAND);
        /* the inked top edge */
        VrVec2 in = vr_v2_scale (side, s ? -1.0f : 1.0f);
        float e0[2] = { a.x, a.z }, e1[2] = { h.x, h.z }, e2[2] = { f.x, f.z }, d[2] = { in.x, in.z };
        float p[4][3] = { { e0[0], y0 + 0.01f, e0[1] }, { e1[0], y1 + 0.01f, e1[1] },
                          { e1[0] + d[0] * 0.16f, y1 + 0.01f, e1[1] + d[1] * 0.16f },
                          { e0[0] + d[0] * 0.16f, y0 + 0.01f, e0[1] + d[1] * 0.16f } };
        quad (out, p, VR_INK, VR_MAT_INK);
        strip (out, e1, e2, d, 0.16f, y1 + 0.01f, VR_INK, VR_MAT_INK);
    }
    (void) map;
}

void
vr_mesh_roads (const VrMap *map, VrVerts *out)
{
    for (int k = 0; k < map->n_ramps; k++)
        ramp_mesh (map, &map->ramps[k], out);
    for (int ri = 0; ri < map->n_roads; ri++) {
        const VrRoad *road = &map->roads[ri];
        int n = road->n;
        if (n < 2)
            continue;
        VrVec2 *left = malloc (sizeof (VrVec2) * (size_t) n), *right = malloc (sizeof (VrVec2) * (size_t) n);
        VrVec2 *nl = malloc (sizeof (VrVec2) * (size_t) n);
        float hw = VR_ROAD_HALF;
        for (int i = 0; i < n; i++) {
            VrVec2 a = road->pts[i > 0 ? i - 1 : 0], b = road->pts[i + 1 < n ? i + 1 : n - 1];
            VrVec2 t = vr_v2_norm (vr_v2_sub (b, a));
            nl[i] = vr_v2 (-t.z, t.x);
            left[i] = vr_v2_add (road->pts[i], vr_v2_scale (nl[i], hw));
            right[i] = vr_v2_sub (road->pts[i], vr_v2_scale (nl[i], hw));
        }
        for (int i = 0; i + 1 < n; i++) {
            float p[4][3] = {
                { left[i].x, ground_at (map, left[i].x, left[i].z) + 0.05f, left[i].z },
                { right[i].x, ground_at (map, right[i].x, right[i].z) + 0.05f, right[i].z },
                { right[i + 1].x, ground_at (map, right[i + 1].x, right[i + 1].z) + 0.05f, right[i + 1].z },
                { left[i + 1].x, ground_at (map, left[i + 1].x, left[i + 1].z) + 0.05f, left[i + 1].z },
            };
            float slope = vr_absf (p[3][1] - p[0][1]) + vr_absf (p[2][1] - p[1][1]);
            quad (out, p, shade (VR_ROAD, slope > 0.05f ? 0.95f : 1.0f), VR_MAT_LAND);
        }
        /* round ends */
        for (int end = 0; end < 2; end++) {
            VrVec2 c = road->pts[end ? n - 1 : 0];
            float y = ground_at (map, c.x, c.z) + 0.05f;
            for (int s = 0; s < 16; s++) {
                float a0 = (float) s * VR_TAU / 16.0f, a1 = (float) (s + 1) * VR_TAU / 16.0f;
                put (out, c.x, y, c.z, VR_ROAD, VR_MAT_LAND);
                put (out, c.x + hw * cosf (a0), y, c.z + hw * sinf (a0), VR_ROAD, VR_MAT_LAND);
                put (out, c.x + hw * cosf (a1), y, c.z + hw * sinf (a1), VR_ROAD, VR_MAT_LAND);
            }
        }
        /* dashed edges, none where another road joins */
        for (int i = 0; i + 1 < n; i += 2) {
            for (int s = 0; s < 2; s++) {
                float sign = s ? -1.0f : 1.0f, off = hw - 0.42f;
                VrVec2 a = vr_v2_add (road->pts[i], vr_v2_scale (nl[i], off * sign));
                VrVec2 e = vr_v2_add (road->pts[i + 1], vr_v2_scale (nl[i + 1], off * sign));
                VrVec2 probe = vr_v2_add (vr_v2_scale (vr_v2_add (a, e), 0.5f), vr_v2_scale (nl[i], 1.0f * sign));
                int px = vr_clampi ((int) probe.x, 0, VR_RASTER - 1), pz = vr_clampi ((int) probe.z, 0, VR_RASTER - 1);
                uint8_t id = map->road_id[pz * VR_RASTER + px];
                if (id != ri + 1)
                    continue;
                float ya = ground_at (map, a.x, a.z) + 0.09f, ye = ground_at (map, e.x, e.z) + 0.09f;
                VrVec2 w = vr_v2_scale (nl[i], 0.11f), w2 = vr_v2_scale (nl[i + 1], 0.11f);
                float p[4][3] = {
                    { a.x + w.x, ya, a.z + w.z }, { e.x + w2.x, ye, e.z + w2.z },
                    { e.x - w2.x, ye, e.z - w2.z }, { a.x - w.x, ya, a.z - w.z },
                };
                quad (out, p, VR_INK_SOFT, VR_MAT_INK);
            }
        }
        free (left);
        free (right);
        free (nl);
    }
}

void
vr_mesh_start (const VrMap *map, VrVerts *out)
{
    VrVec2 c = vr_v2 (map->pins[0].x, map->pins[0].z), d = vr_dir (map->start_angle), s = vr_v2 (-d.z, d.x);
    float y = ground_at (map, c.x, c.z) + 0.1f;
    /* two inked lines across the road, the nearer dashed */
    for (int line = 0; line < 2; line++) {
        VrVec2 o = vr_v2_add (c, vr_v2_scale (d, line ? -0.9f : 0.0f));
        for (int k = 0; k < 8; k++) {
            if (line && (k & 1))
                continue;
            float t0 = -VR_ROAD_HALF + (float) k * (2.0f * VR_ROAD_HALF / 8.0f);
            float t1 = t0 + 2.0f * VR_ROAD_HALF / 8.0f;
            VrVec2 a = vr_v2_add (o, vr_v2_scale (s, t0)), b = vr_v2_add (o, vr_v2_scale (s, t1));
            float p[4][3] = {
                { a.x, y, a.z }, { b.x, y, b.z },
                { b.x + d.x * 0.32f, y, b.z + d.z * 0.32f }, { a.x + d.x * 0.32f, y, a.z + d.z * 0.32f },
            };
            quad (out, p, VR_INK, VR_MAT_INK);
        }
    }
}

/* ---- the meshes drawn per instance ---- */

static void
opush (VrObjMesh *m, const float p[3], const float n[3], const float e[3], VrRgb c, float part)
{
    if (m->n == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 512;
        m->v = realloc (m->v, sizeof (VrObjVert) * m->cap);
    }
    VrObjVert *v = &m->v[m->n++];
    memcpy (v->pos, p, sizeof v->pos);
    memcpy (v->normal, n, sizeof v->normal);
    /* not normalised: a box's corner goes out by the outline's width on each of its three faces */
    float l = e[0] * e[0] + e[1] * e[1] + e[2] * e[2];
    for (int i = 0; i < 3; i++)
        v->ext[i] = l > 1e-12f ? e[i] : n[i];
    v->color[0] = byte (c.r);
    v->color[1] = byte (c.g);
    v->color[2] = byte (c.b);
    v->color[3] = 255;
    v->part = part;
}

/* a box, its faces flat, its corners pushed out along their diagonal for the outline */
static void
obox (VrObjMesh *m, float cx, float cy, float cz, float hx, float hy, float hz, VrRgb c, float part)
{
    static const int faces[6][4][3] = {
        { { 1, -1, -1 }, { 1, 1, -1 }, { 1, 1, 1 }, { 1, -1, 1 } },
        { { -1, -1, 1 }, { -1, 1, 1 }, { -1, 1, -1 }, { -1, -1, -1 } },
        { { -1, 1, -1 }, { -1, 1, 1 }, { 1, 1, 1 }, { 1, 1, -1 } },
        { { -1, -1, 1 }, { -1, -1, -1 }, { 1, -1, -1 }, { 1, -1, 1 } },
        { { -1, -1, 1 }, { 1, -1, 1 }, { 1, 1, 1 }, { -1, 1, 1 } },
        { { 1, -1, -1 }, { -1, -1, -1 }, { -1, 1, -1 }, { 1, 1, -1 } },
    };
    static const float normals[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    for (int f = 0; f < 6; f++)
        for (int i = 0; i < 6; i++) {
            const int *s = faces[f][idx[i]];
            float p[3] = { cx + hx * (float) s[0], cy + hy * (float) s[1], cz + hz * (float) s[2] };
            float e[3] = { (float) s[0], (float) s[1], (float) s[2] };
            opush (m, p, normals[f], e, c, part);
        }
}

/* an ellipsoid, its faces flat (low poly) */
static void
oball (VrObjMesh *m, float cx, float cy, float cz, float rx, float ry, float rz, int seg, int rings, VrRgb c,
       float part)
{
    for (int r = 0; r < rings; r++) {
        float t0 = VR_PI * (float) r / (float) rings, t1 = VR_PI * (float) (r + 1) / (float) rings;
        for (int s = 0; s < seg; s++) {
            float p0 = VR_TAU * (float) s / (float) seg, p1 = VR_TAU * (float) (s + 1) / (float) seg;
            float u[4][3] = {
                { sinf (t0) * cosf (p0), cosf (t0), sinf (t0) * sinf (p0) },
                { sinf (t1) * cosf (p0), cosf (t1), sinf (t1) * sinf (p0) },
                { sinf (t1) * cosf (p1), cosf (t1), sinf (t1) * sinf (p1) },
                { sinf (t0) * cosf (p1), cosf (t0), sinf (t0) * sinf (p1) },
            };
            float n[3] = { 0, 0, 0 };
            for (int k = 0; k < 4; k++)
                for (int i = 0; i < 3; i++)
                    n[i] += u[k][i];
            static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
            for (int i = 0; i < 6; i++) {
                const float *q = u[idx[i]];
                float p[3] = { cx + rx * q[0], cy + ry * q[1], cz + rz * q[2] };
                opush (m, p, n, q, c, part);
            }
        }
    }
}

/* a cylinder along y (axis 1) or z (axis 2) */
static void
ocyl (VrObjMesh *m, int axis, float cx, float cy, float cz, float r, float half, int seg, VrRgb c, float part)
{
    for (int s = 0; s < seg; s++) {
        float a0 = VR_TAU * (float) s / (float) seg, a1 = VR_TAU * (float) (s + 1) / (float) seg;
        float c0 = cosf (a0), s0 = sinf (a0), c1 = cosf (a1), s1 = sinf (a1);
        float cm = cosf ((a0 + a1) * 0.5f), sm = sinf ((a0 + a1) * 0.5f);
        /* in the cylinder's frame: (u, v) round it, w along it */
        float ring[4][3] = { { c0, s0, -1 }, { c1, s1, -1 }, { c1, s1, 1 }, { c0, s0, 1 } };
        float side_n[3] = { cm, sm, 0 };
        static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int pass = 0; pass < 3; pass++)
            for (int i = 0; i < (pass == 0 ? 6 : 3); i++) {
                float u, v, w, nu, nv, nw;
                if (pass == 0) {
                    const float *q = ring[idx[i]];
                    u = q[0]; v = q[1]; w = q[2];
                    nu = side_n[0]; nv = side_n[1]; nw = 0;
                } else {
                    float cap = pass == 1 ? 1.0f : -1.0f;
                    const float tri[3][2] = { { 0, 0 }, { c0, s0 }, { c1, s1 } };
                    u = tri[i][0]; v = tri[i][1]; w = cap;
                    nu = 0; nv = 0; nw = cap;
                }
                float p[3], n[3], e[3];
                float eu = u, ev = v, ew = w * 0.7f;
                if (axis == 1) {
                    p[0] = cx + r * u; p[1] = cy + half * w; p[2] = cz + r * v;
                    n[0] = nu; n[1] = nw; n[2] = nv;
                    e[0] = eu; e[1] = ew; e[2] = ev;
                } else {
                    p[0] = cx + r * u; p[1] = cy + r * v; p[2] = cz + half * w;
                    n[0] = nu; n[1] = nv; n[2] = nw;
                    e[0] = eu; e[1] = ev; e[2] = ew;
                }
                opush (m, p, n, e, c, part);
            }
    }
}

void
vr_mesh_tree (VrObjMesh *out)
{
    ocyl (out, 1, 0.0f, 0.6f, 0.0f, 0.13f, 0.6f, 6, VR_TRUNK, 0.0f);
    oball (out, 0.0f, 1.62f, 0.0f, 1.0f, 0.8f, 1.0f, 10, 6, VR_RGB (0x6fae5b), 1.0f);
}

void
vr_mesh_house (VrObjMesh *out)
{
    obox (out, 0.0f, 0.5f, 0.0f, 1.0f, 0.5f, 1.0f, VR_RGB (0xf7f2e5), 1.0f);
    /* the roof: two slopes along x, gables of wall under it */
    const float eave = 1.0f, ridge = 1.62f, ox = 1.1f, oz = 1.16f;
    for (int s = 0; s < 2; s++) {
        float z = s ? oz : -oz;
        float n[3] = { 0.0f, oz, s ? (ridge - eave) : -(ridge - eave) };
        float p[4][3] = { { -ox, eave - 0.03f, z }, { ox, eave - 0.03f, z }, { ox, ridge, 0.0f }, { -ox, ridge, 0.0f } };
        static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++) {
            float e[3] = { p[idx[i]][0], p[idx[i]][1] - 1.2f, p[idx[i]][2] };
            opush (out, p[idx[i]], n, e, VR_RGB (0xc8674f), 2.0f);
        }
        float gx = s ? 1.0f : -1.0f;
        float gn[3] = { gx, 0.0f, 0.0f };
        float g[3][3] = { { gx, eave, -1.0f }, { gx, eave, 1.0f }, { gx, ridge - 0.04f, 0.0f } };
        for (int i = 0; i < 3; i++) {
            float e[3] = { gx, g[i][1] - 1.0f, g[i][2] };
            opush (out, g[s ? i : 2 - i], gn, e, VR_RGB (0xf7f2e5), 1.0f);
        }
    }
    /* a door and two windows front and back */
    for (int s = 0; s < 2; s++) {
        float z = s ? 1.0f : -1.0f;
        obox (out, 0.42f, 0.3f, z, 0.17f, 0.3f, 0.035f, VR_RGB (0x5a4636), 0.0f);
        obox (out, -0.45f, 0.62f, z, 0.17f, 0.13f, 0.035f, VR_RGB (0x8fb2c8), 0.0f);
    }
    obox (out, -0.5f, 1.55f, -0.35f, 0.12f, 0.25f, 0.12f, VR_RGB (0x9a7b66), 0.0f);
}

void
vr_mesh_pin (VrObjMesh *out, bool finish)
{
    ocyl (out, 1, 0.0f, 2.2f, 0.0f, 0.09f, 2.2f, 6, VR_INK, 0.0f);
    if (finish) {
        /* a pennant on the pole */
        float n[3] = { 0, 0, 1 }, nb[3] = { 0, 0, -1 };
        float p[3][3] = { { 0.0f, 4.35f, 0.0f }, { 0.0f, 3.25f, 0.0f }, { 1.9f, 3.8f, 0.0f } };
        for (int s = 0; s < 2; s++)
            for (int i = 0; i < 3; i++) {
                float q[3] = { p[s ? 2 - i : i][0], p[s ? 2 - i : i][1], s ? -0.04f : 0.04f };
                float e[3] = { q[0] - 0.6f, q[1] - 3.8f, q[2] * 10.0f };
                opush (out, q, s ? nb : n, e, VR_PIN_FINISH, 1.0f);
            }
        oball (out, 0.0f, 4.5f, 0.0f, 0.18f, 0.18f, 0.18f, 6, 3, VR_INK, 0.0f);
    } else {
        oball (out, 0.0f, 4.75f, 0.0f, 0.72f, 0.72f, 0.72f, 10, 6, VR_PIN_NEXT, 1.0f);
    }
}

void
vr_mesh_ring (VrObjMesh *out)
{
    const int dashes = 28;
    float n[3] = { 0, 1, 0 };
    for (int k = 0; k < dashes; k++) {
        float a0 = VR_TAU * (float) k / (float) dashes, a1 = a0 + VR_TAU / (float) dashes * 0.6f;
        float p[4][3] = {
            { 0.86f * cosf (a0), 0.0f, 0.86f * sinf (a0) }, { 1.0f * cosf (a0), 0.0f, 1.0f * sinf (a0) },
            { 1.0f * cosf (a1), 0.0f, 1.0f * sinf (a1) }, { 0.86f * cosf (a1), 0.0f, 0.86f * sinf (a1) },
        };
        static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++)
            opush (out, p[idx[i]], n, n, VR_PIN_NEXT, 1.0f);
    }
}

/* ---- kit cars: four bodies, four patterns ---- */

typedef struct {
    float x0, x1, top;                  /* where the pattern goes */
} PatternArea;

void
vr_mesh_car (VrObjMesh *out, int body, int pattern)
{
    VrRgb dark = VR_RGB (0x2b2d36), glass = VR_RGB (0x9fc3d6), seat = VR_RGB (0x3d4a6b);
    PatternArea area = { -1.0f, 1.0f, 0.6f };
    float wr = 0.32f, wx = 0.82f, wz = 0.7f;
    switch (body & 3) {
    case 0: /* buggy: a low tub, a roll cage, big wheels */
        obox (out, 0.0f, 0.46f, 0.0f, 1.12f, 0.17f, 0.58f, VR_RGB (0xe4572e), 1.0f);
        obox (out, 1.0f, 0.4f, 0.0f, 0.24f, 0.12f, 0.5f, VR_RGB (0xe4572e), 1.0f);
        obox (out, -0.42f, 0.8f, 0.0f, 0.1f, 0.18f, 0.34f, seat, 0.0f);
        for (int s = -1; s <= 1; s += 2) {
            obox (out, -0.55f, 0.95f, 0.48f * (float) s, 0.045f, 0.32f, 0.045f, VR_INK, 0.0f);
            obox (out, 0.2f, 0.92f, 0.48f * (float) s, 0.045f, 0.29f, 0.045f, VR_INK, 0.0f);
            obox (out, -0.17f, 1.24f, 0.48f * (float) s, 0.42f, 0.045f, 0.045f, VR_INK, 0.0f);
        }
        obox (out, -0.55f, 1.24f, 0.0f, 0.045f, 0.045f, 0.5f, VR_INK, 0.0f);
        area = (PatternArea) { 0.05f, 1.05f, 0.63f };
        wr = 0.4f;
        wx = 0.8f;
        wz = 0.72f;
        break;
    case 1: /* van: a tall box with a windscreen */
        obox (out, -0.05f, 0.8f, 0.0f, 1.22f, 0.48f, 0.7f, VR_RGB (0xe4572e), 1.0f);
        obox (out, 1.18f, 0.98f, 0.0f, 0.03f, 0.2f, 0.58f, glass, 0.0f);
        obox (out, 0.62f, 1.0f, 0.705f, 0.33f, 0.16f, 0.01f, glass, 0.0f);
        obox (out, 0.62f, 1.0f, -0.705f, 0.33f, 0.16f, 0.01f, glass, 0.0f);
        area = (PatternArea) { -1.15f, 1.05f, 1.28f };
        wr = 0.32f;
        wz = 0.68f;
        break;
    case 2: /* roadster: long, low, a small cabin set back */
        obox (out, 0.0f, 0.42f, 0.0f, 1.3f, 0.17f, 0.66f, VR_RGB (0xe4572e), 1.0f);
        obox (out, 0.62f, 0.6f, 0.0f, 0.5f, 0.05f, 0.46f, VR_RGB (0xe4572e), 1.0f);
        obox (out, -0.42f, 0.7f, 0.0f, 0.34f, 0.12f, 0.54f, seat, 0.0f);
        obox (out, 0.0f, 0.74f, 0.0f, 0.03f, 0.15f, 0.55f, glass, 0.0f);
        area = (PatternArea) { 0.15f, 1.2f, 0.66f };
        wr = 0.32f;
        wx = 0.86f;
        wz = 0.66f;
        break;
    default: /* bubble: round, a band of windows */
        oball (out, 0.0f, 0.72f, 0.0f, 1.2f, 0.55f, 0.72f, 12, 6, VR_RGB (0xe4572e), 1.0f);
        oball (out, 0.12f, 0.95f, 0.0f, 0.78f, 0.34f, 0.6f, 10, 5, glass, 0.0f);
        area = (PatternArea) { -0.75f, 0.0f, 1.18f };
        wr = 0.3f;
        wx = 0.72f;
        wz = 0.62f;
        break;
    }
    for (int i = 0; i < 4; i++)
        ocyl (out, 2, (i & 1) ? wx : -wx, wr, (i & 2) ? wz : -wz, wr, 0.12f, 8, dark, 0.0f);

    float t = area.top + 0.012f, len = (area.x1 - area.x0) * 0.5f, mid = (area.x0 + area.x1) * 0.5f;
    switch (pattern & 3) {
    case 1: /* a stripe down the middle */
        obox (out, mid, t, 0.0f, len, 0.015f, 0.13f, VR_INK, 2.0f);
        break;
    case 2: /* dots */
        for (int k = -1; k <= 1; k++)
            obox (out, mid + (float) k * len * 0.6f, t, 0.0f, 0.11f, 0.015f, 0.11f, VR_INK, 2.0f);
        break;
    case 3: /* a zigzag */
        for (int k = 0; k < 5; k++) {
            float x = area.x0 + (float) k * (len * 2.0f / 4.0f);
            obox (out, x, t, (k & 1) ? 0.22f : -0.22f, 0.08f, 0.015f, 0.08f, VR_INK, 2.0f);
            if (k < 4)
                obox (out, x + len * 0.25f, t, 0.0f, 0.06f, 0.015f, 0.2f, VR_INK, 2.0f);
        }
        break;
    default:
        break;
    }
}
