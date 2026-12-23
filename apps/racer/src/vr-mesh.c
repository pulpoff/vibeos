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

/* a quad with a colour at each corner */
static void
quad4 (VrVerts *b, const float p[4][3], const VrRgb c[4], uint8_t mat)
{
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++)
        put (b, p[idx[i]][0], p[idx[i]][1], p[idx[i]][2], c[idx[i]], mat);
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

/* the beach: heights from the field, shaded by its slope at each corner (the field's gradient there, so that the
 * shade runs on smoothly from one triangle to the next instead of stepping at their edges) */
static float
beach_tone (const VrMap *map, float x, float z)
{
    const float h = VR_CELL;
    float fx = (vr_map_field (map, x + h, z) - vr_map_field (map, x - h, z)) / (2.0f * h);
    float fz = (vr_map_field (map, x, z + h) - vr_map_field (map, x, z - h)) / (2.0f * h);
    /* the beach's height rises with the field: VR_STEP from the water's line to the first terrace */
    float k = VR_STEP / (1.0f - VR_WATER_F);
    float nx = -k * fx, ny = 1.0f, nz = -k * fz;
    float ndl = (nx * LIGHT[0] + ny * LIGHT[1] + nz * LIGHT[2]) / sqrtf (nx * nx + ny * ny + nz * nz);
    float t = vr_clampf ((ndl - 0.4f) / 0.45f, 0.0f, 1.0f);
    return 0.84f + 0.16f * t * t * (3.0f - 2.0f * t);
}

static void
fan_beach (VrVerts *b, const VrMap *map, const PV *p, int n, VrRgb c)
{
    for (int i = 1; i + 1 < n; i++) {
        const PV *q[3] = { &p[0], &p[i], &p[i + 1] };
        for (int k = 0; k < 3; k++)
            put (b, q[k]->x, vr_land_y (q[k]->f), q[k]->z, shade (c, beach_tone (map, q[k]->x, q[k]->z)), VR_MAT_SAND);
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
    return vr_pal->level[k];
}

static void
land_triangle (VrVerts *b, const VrMap *map, const PV t[3])
{
    PV p[12], q[12], r[12];
    int n;

    /* the beach, above the water */
    n = clip (t, 3, p, 0, 1.0f, -1.0f);
    if (n >= 3) {
        int m = clip (p, n, q, 0, VR_WATER_F, 1.0f);
        if (m >= 3)
            fan_beach (b, map, q, m, vr_pal->beach);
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
            fan_flat (b, q, m, y, mix (vr_pal->sand, level_colour (k), 0.25f), VR_MAT_SAND);
        else if (m >= 3)
            fan_flat (b, q, m, y, level_colour (k), VR_MAT_GRASS);
        m = clip (p, n, r, 1, 0.5f, -1.0f);
        if (m >= 3)
            fan_flat (b, r, m, y, level_colour (k), VR_MAT_GRASS);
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
            VrRgb wc = mix (shade (level_colour (k), 0.74f), vr_pal->ink, 0.08f);
            quad (b, wall, shade (wc, facing > 0.05f ? 1.0f : 0.8f), VR_MAT_LAND);
            strip (b, a, e, g, 0.3f, yt + 0.012f, vr_pal->ink, VR_MAT_INK);
            /* and a fine line at its foot */
            float out[2] = { -g[0], -g[1] };
            strip (b, a, e, out, 0.1f, yb + 0.012f, mix (vr_pal->ink, level_colour (k - 1), 0.45f), VR_MAT_INK);
        } else {
            strip (b, a, e, g, 0.16f, yt + 0.012f, mix (vr_pal->ink, level_colour (1), 0.5f), VR_MAT_INK);
        }
    }
    /* the water, shallow and deep, and two coastlines on it */
    n = clip (t, 3, p, 0, VR_WATER_F, -1.0f);
    if (n >= 3) {
        int m = clip (p, n, q, 0, VR_DEEP_F, -1.0f);
        if (m >= 3)
            fan_flat (b, q, m, VR_WATER_Y, vr_pal->sea_deep, VR_MAT_WATER);
        m = clip (p, n, r, 0, VR_DEEP_F, 1.0f);
        if (m >= 3)
            fan_flat (b, r, m, VR_WATER_Y, vr_pal->sea, VR_MAT_WATER);
    }
    float a[2], e[2], down[2] = { -g[0], -g[1] };
    if (crossing (t, VR_WATER_F, a, e))
        strip (b, a, e, down, 0.38f, VR_WATER_Y + 0.012f, mix (vr_pal->ink, vr_pal->sea_line, 0.45f), VR_MAT_INK);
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
                land_triangle (out, map, t1);
                land_triangle (out, map, t2);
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
                quad (out, p, vr_pal->sea_deep, VR_MAT_WATER);
            } else {
                int level = code / 2;
                float y = vr_level_y (level);
                VrRgb c = (code & 1) ? mix (vr_pal->sand, level_colour (level), 0.25f) : level_colour (level);
                float p[4][3] = { { x0, y, z0 }, { x1, y, z0 }, { x1, y, z1 }, { x0, y, z1 } };
                quad (out, p, c, (code & 1) ? VR_MAT_SAND : VR_MAT_GRASS);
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
        quad (out, rings[k], vr_pal->sea_deep, VR_MAT_WATER);
}

/* ---- roads and ramps ---- */

static float
ground_at (const VrMap *map, float x, float z)
{
    return vr_map_ground (map, x, z);
}

/* a slope's shade: lit as the light falls on it, its tilt made more of than it is, so that it reads as a slope from
 * above (a flat top 1) */
static float
slope_tone (VrVec2 dir, float grade)
{
    float nx = -grade * dir.x, nz = -grade * dir.z, l = sqrtf (nx * nx + 1.0f + nz * nz);
    float ndl = (nx * LIGHT[0] + LIGHT[1] + nz * LIGHT[2]) / l;
    return vr_clampf (1.0f + 2.2f * (ndl - LIGHT[1]), 0.74f, 1.1f);
}

/* a ramp of its own: its slope, shaded and boarded, its level top over the terrace's edge, its sides down to the land
 * below, and an inked outline: along both sides, across its foot and across the end of its top */
static void
ramp_mesh (const VrRamp *r, VrVerts *out)
{
    VrVec2 side = vr_v2 (-r->dir.z, r->dir.x);
    VrVec2 far = vr_v2_add (r->high, vr_v2_scale (r->dir, r->flat));
    float hw = r->half_w;
    VrVec2 ll = vr_v2_sub (r->low, vr_v2_scale (side, hw)), lr = vr_v2_add (r->low, vr_v2_scale (side, hw));
    VrVec2 hl = vr_v2_sub (r->high, vr_v2_scale (side, hw)), hr = vr_v2_add (r->high, vr_v2_scale (side, hw));
    VrVec2 fl = vr_v2_sub (far, vr_v2_scale (side, hw)), fr = vr_v2_add (far, vr_v2_scale (side, hw));
    float y0 = r->y0 + 0.02f, y1 = r->y1 + 0.02f, base = r->y0 - 0.05f;
    float slope[4][3] = { { ll.x, y0, ll.z }, { lr.x, y0, lr.z }, { hr.x, y1, hr.z }, { hl.x, y1, hl.z } };
    quad (out, slope, shade (vr_pal->ramp, slope_tone (r->dir, (r->y1 - r->y0) / r->len)), VR_MAT_RAMP);
    float top[4][3] = { { hl.x, y1, hl.z }, { hr.x, y1, hr.z }, { fr.x, y1, fr.z }, { fl.x, y1, fl.z } };
    quad (out, top, vr_pal->ramp, VR_MAT_LAND);
    for (int s = 0; s < 2; s++) {
        VrVec2 a = s ? lr : ll, h = s ? hr : hl, f = s ? fr : fl;
        float facing = (s ? 1.0f : -1.0f) * (side.x * LIGHT[0] + side.z * LIGHT[2]);
        VrRgb c = shade (vr_pal->ramp_side, facing > 0.0f ? 1.0f : 0.8f);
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
        quad (out, p, vr_pal->ink, VR_MAT_INK);
        strip (out, e1, e2, d, 0.16f, y1 + 0.01f, vr_pal->ink, VR_MAT_INK);
    }
    /* its foot, a fine line on the land before it, and the end of its top */
    float a[2] = { ll.x, ll.z }, b[2] = { lr.x, lr.z }, back[2] = { -r->dir.x, -r->dir.z };
    strip (out, a, b, back, 0.12f, r->y0 + 0.012f, mix (vr_pal->ink, vr_pal->ramp_side, 0.35f), VR_MAT_INK);
    float c[2] = { fl.x, fl.z }, e[2] = { fr.x, fr.z };
    strip (out, c, e, back, 0.16f, y1 + 0.01f, vr_pal->ink, VR_MAT_INK);
}

/* a quad's shade by the light on it, its tilt made more of (slope_tone's) */
static float
quad_tone (const float p[4][3])
{
    float ax = p[2][0] - p[0][0], ay = p[2][1] - p[0][1], az = p[2][2] - p[0][2];
    float bx = p[3][0] - p[1][0], by = p[3][1] - p[1][1], bz = p[3][2] - p[1][2];
    float nx = ay * bz - az * by, ny = az * bx - ax * bz, nz = ax * by - ay * bx;
    if (ny < 0.0f) {
        nx = -nx;
        ny = -ny;
        nz = -nz;
    }
    float l = sqrtf (nx * nx + ny * ny + nz * nz);
    if (l < 1e-9f)
        return 1.0f;
    float ndl = (nx * LIGHT[0] + ny * LIGHT[1] + nz * LIGHT[2]) / l;
    return vr_clampf (1.0f + 2.2f * (ndl - LIGHT[1]), 0.74f, 1.1f);
}

/* the shade of a road's surface at its corner c of point i, by the light on it there (quad_tone's), its tilt from the
 * corners round it, from lo to hi across (the road's, or a shoulder's): smooth over the folds up a terrace's edge */
static float
corner_tone (const VrRoad *road, int i, int c, int lo, int hi)
{
    int i0 = vr_maxi (i - 1, 0), i1 = vr_mini (i + 1, road->n - 1);
    int c0 = vr_maxi (c - 1, lo), c1 = vr_mini (c + 1, hi);
    VrVec2 a0 = vr_road_corner (road, i0, c), a1 = vr_road_corner (road, i1, c);
    VrVec2 b0 = vr_road_corner (road, i, c0), b1 = vr_road_corner (road, i, c1);
    float p[4][3] = {
        { a0.x, vr_road_corner_y (road, i0, c), a0.z },
        { b1.x, vr_road_corner_y (road, i, c1), b1.z },
        { a1.x, vr_road_corner_y (road, i1, c), a1.z },
        { b0.x, vr_road_corner_y (road, i, c0), b0.z },
    };
    return quad_tone (p);
}

/* the roads (vr-map.h): their surfaces' quads as vr-mapgen.c made them, smoothly shaded, an incline's shoulders boarded
 * as a ramp is; where a road is over the land at its side, that side down to the land, inked along its top where it
 * is a drop, except where another road goes on beside it */
void
vr_mesh_roads (const VrMap *map, VrVerts *out)
{
    for (int k = 0; k < map->n_ramps; k++)
        if (map->ramps[k].road < 0)
            ramp_mesh (&map->ramps[k], out);
    const float lift = 0.05f;
    for (int ri = 0; ri < map->n_roads; ri++) {
        const VrRoad *road = &map->roads[ri];
        int n = road->n;
        if (n < 2)
            continue;
        const VrVec2 *nl = road->side;
        float hw = VR_ROAD_HALF;
        for (int i = 0; i + 1 < n; i++) {
            bool ramp = road->ramp[i];
            for (int c = ramp ? 0 : 1; c < (ramp ? VR_ROAD_CORNERS - 1 : VR_ROAD_COLS + 1); c++) {
                /* the road, and on an incline its shoulders: the ramp's boards, a little under the road, where they
                 * slope (where they are flat they are the land's height, and the land is drawn) */
                bool shoulder = c == 0 || c == VR_ROAD_COLS + 1;
                float up = shoulder ? 0.02f : lift;
                int ci[4][2] = { { i, c }, { i, c + 1 }, { i + 1, c + 1 }, { i + 1, c } };
                float p[4][3];
                for (int k = 0; k < 4; k++) {
                    VrVec2 q = vr_road_corner (road, ci[k][0], ci[k][1]);
                    p[k][0] = q.x;
                    p[k][1] = vr_road_corner_y (road, ci[k][0], ci[k][1]) + up;
                    p[k][2] = q.z;
                }
                if (shoulder) {
                    float rise = vr_maxf (fabsf (p[0][1] - p[1][1]), fabsf (p[3][1] - p[2][1]));
                    if (rise < 0.01f)
                        continue;
                    quad (out, p, shade (vr_pal->ramp, quad_tone (p)), VR_MAT_RAMP);
                    continue;
                }
                VrRgb col[4];
                for (int k = 0; k < 4; k++)
                    col[k] = shade (vr_pal->road, corner_tone (road, ci[k][0], ci[k][1], 1, VR_ROAD_COLS + 1));
                quad4 (out, p, col, VR_MAT_ROAD);
            }
            /* its sides where it is over the land */
            for (int s = 0; s < 2; s++) {
                int c = s ? (ramp ? VR_ROAD_CORNERS - 1 : VR_ROAD_COLS + 1) : (ramp ? 0 : 1);
                float top_lift = ramp ? 0.02f : lift;
                VrVec2 a = vr_road_corner (road, i, c), e = vr_road_corner (road, i + 1, c);
                float ya = vr_road_corner_y (road, i, c), ye = vr_road_corner_y (road, i + 1, c);
                VrVec2 out_dir = s ? vr_v2_scale (nl[i], -1.0f) : nl[i];
                float la = vr_land_y (vr_map_field (map, a.x, a.z)), le = vr_land_y (vr_map_field (map, e.x, e.z));
                VrVec2 m = vr_v2_scale (vr_v2_add (a, e), 0.5f);
                float lm = vr_land_y (vr_map_field (map, m.x, m.z));
                float over = vr_maxf (ya - la, ye - le);
                if (over < 0.03f)
                    continue;
                VrVec2 probe = vr_v2_add (m, vr_v2_scale (out_dir, 0.7f));
                int px = vr_clampi ((int) probe.x, 0, VR_RASTER - 1), pz = vr_clampi ((int) probe.z, 0, VR_RASTER - 1);
                uint8_t id = map->road_id[pz * VR_RASTER + px];
                if (id && id != ri + 1)
                    continue;
                float base = vr_minf (vr_minf (la, le), lm) - 0.1f;
                float wall[4][3] = { { a.x, ya + top_lift, a.z }, { e.x, ye + top_lift, e.z }, { e.x, base, e.z },
                                     { a.x, base, a.z } };
                float facing = out_dir.x * LIGHT[0] + out_dir.z * LIGHT[2];
                quad (out, wall, shade (vr_pal->ramp_side, facing > 0.0f ? 1.0f : 0.8f), VR_MAT_LAND);
                /* inked where it is a drop (not a kerb over a beach's slope) */
                if (over < 0.5f)
                    continue;
                VrVec2 ia = vr_v2_sub (a, vr_v2_scale (out_dir, 0.16f)), ie = vr_v2_sub (e, vr_v2_scale (out_dir, 0.16f));
                float ink[4][3] = { { a.x, ya + top_lift + 0.015f, a.z }, { e.x, ye + top_lift + 0.015f, e.z },
                                    { ie.x, ye + top_lift + 0.015f, ie.z }, { ia.x, ya + top_lift + 0.015f, ia.z } };
                quad (out, ink, vr_pal->ink, VR_MAT_INK);
            }
        }
        /* round ends: from the middle's height out to the land round it (not up a terrace beside it, which stands
         * over it), a little under the road's quads, which they go under where they meet */
        for (int end = 0; end < 2; end++) {
            int i = end ? n - 1 : 0;
            VrVec2 c = road->pts[i];
            float y = vr_road_corner_y (road, i, 1 + VR_ROAD_COLS / 2), rim[17][3];
            for (int s = 0; s <= 16; s++) {
                float a = (float) s * VR_TAU / 16.0f, x = c.x + hw * cosf (a), z = c.z + hw * sinf (a);
                float land = vr_land_y (vr_map_field (map, x, z));
                rim[s][0] = x;
                rim[s][1] = (land > y + 0.6f ? y : land) + 0.02f;
                rim[s][2] = z;
            }
            for (int s = 0; s < 16; s++) {
                put (out, c.x, y + 0.02f, c.z, vr_pal->road, VR_MAT_ROAD);
                put (out, rim[s][0], rim[s][1], rim[s][2], vr_pal->road, VR_MAT_ROAD);
                put (out, rim[s + 1][0], rim[s + 1][1], rim[s + 1][2], vr_pal->road, VR_MAT_ROAD);
            }
        }
        /* dashed edges, none where another road joins: in the edge columns, their height there */
        float k = 0.42f / (2.0f * hw / (float) VR_ROAD_COLS);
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
                int c0 = s ? VR_ROAD_COLS + 1 : 1, c1 = s ? VR_ROAD_COLS : 2;
                float ya = vr_road_corner_y (road, i, c0) * (1.0f - k) + vr_road_corner_y (road, i, c1) * k + 0.09f;
                float ye = vr_road_corner_y (road, i + 1, c0) * (1.0f - k) + vr_road_corner_y (road, i + 1, c1) * k + 0.09f;
                VrVec2 w = vr_v2_scale (nl[i], 0.11f), w2 = vr_v2_scale (nl[i + 1], 0.11f);
                float p[4][3] = {
                    { a.x + w.x, ya, a.z + w.z }, { e.x + w2.x, ye, e.z + w2.z },
                    { e.x - w2.x, ye, e.z - w2.z }, { a.x - w.x, ya, a.z - w.z },
                };
                quad (out, p, mix (vr_pal->road_line, vr_pal->road, 0.3f), VR_MAT_INK);
            }
        }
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
            quad (out, p, vr_pal->road_line, VR_MAT_INK);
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

/* a cylinder along x (axis 0), y (axis 1) or z (axis 2) */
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
                if (axis == 0) {
                    p[0] = cx + half * w; p[1] = cy + r * v; p[2] = cz + r * u;
                    n[0] = nw; n[1] = nv; n[2] = nu;
                    e[0] = ew; e[1] = ev; e[2] = eu;
                } else if (axis == 1) {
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

/* a cone (or a cut one) about the y axis, from radius r0 at y0 to r1 at y1, its faces flat */
static void
ocone (VrObjMesh *m, float y0, float r0, float y1, float r1, int seg, float twist, VrRgb c, float part)
{
    for (int s = 0; s < seg; s++) {
        float a0 = VR_TAU * (float) s / (float) seg + twist, a1 = VR_TAU * (float) (s + 1) / (float) seg + twist;
        float am = (a0 + a1) * 0.5f;
        float slope = (r0 - r1) / fmaxf (y1 - y0, 0.01f);
        float n[3] = { cosf (am), slope, sinf (am) };
        float p00[3] = { r0 * cosf (a0), y0, r0 * sinf (a0) }, p01[3] = { r0 * cosf (a1), y0, r0 * sinf (a1) };
        float p10[3] = { r1 * cosf (a0), y1, r1 * sinf (a0) }, p11[3] = { r1 * cosf (a1), y1, r1 * sinf (a1) };
        float e00[3] = { cosf (a0), -0.3f, sinf (a0) }, e01[3] = { cosf (a1), -0.3f, sinf (a1) };
        float e10[3] = { cosf (a0), r1 > 0.01f ? 0.3f : 1.0f, sinf (a0) }, e11[3] = { cosf (a1), r1 > 0.01f ? 0.3f : 1.0f, sinf (a1) };
        opush (m, p00, n, e00, c, part);
        opush (m, p01, n, e01, c, part);
        opush (m, p11, n, e11, c, part);
        if (r1 > 0.01f) {
            opush (m, p00, n, e00, c, part);
            opush (m, p11, n, e11, c, part);
            opush (m, p10, n, e10, c, part);
        }
        /* the underside */
        float down[3] = { 0, -1, 0 }, mid[3] = { 0, y0, 0 }, emid[3] = { 0, -1, 0 };
        opush (m, mid, down, emid, c, part);
        opush (m, p00, down, e00, c, part);
        opush (m, p01, down, e01, c, part);
    }
}

void
vr_mesh_tree (VrObjMesh *out, VrTreeKind kind)
{
    switch (kind) {
    case VR_TREE_CONIFER:
        /* a short trunk under three tiers, each a little turned, the lowest the widest; to 2.9 */
        ocyl (out, 1, 0.0f, 0.3f, 0.0f, 0.12f, 0.3f, 6, VR_TRUNK, 0.0f);
        ocone (out, 0.45f, 0.95f, 1.45f, 0.30f, 8, 0.0f, VR_RGB (0x4e8c4b), 3.0f);
        ocone (out, 1.05f, 0.75f, 2.05f, 0.22f, 8, 0.39f, VR_RGB (0x4e8c4b), 1.0f);
        ocone (out, 1.65f, 0.52f, 2.9f, 0.0f, 8, 0.2f, VR_RGB (0x4e8c4b), 5.0f);
        break;
    case VR_TREE_BIRCH:
        /* a slim pale trunk, two dark marks on it; a loose crown of three small lobes */
        ocyl (out, 1, 0.0f, 0.75f, 0.0f, 0.09f, 0.75f, 6, VR_RGB (0xeeebe2), 0.0f);
        obox (out, 0.0f, 0.55f, 0.0f, 0.095f, 0.035f, 0.095f, VR_RGB (0x3b3a36), 0.0f);
        obox (out, 0.0f, 0.98f, 0.0f, 0.095f, 0.03f, 0.095f, VR_RGB (0x3b3a36), 0.0f);
        oball (out, 0.05f, 1.75f, 0.0f, 0.62f, 0.62f, 0.62f, 8, 5, VR_RGB (0x82bd63), 1.0f);
        oball (out, -0.32f, 1.42f, 0.28f, 0.45f, 0.42f, 0.45f, 7, 4, VR_RGB (0x82bd63), 3.0f);
        oball (out, 0.3f, 2.12f, -0.2f, 0.4f, 0.38f, 0.4f, 7, 4, VR_RGB (0x82bd63), 5.0f);
        break;
    case VR_TREE_BUSH:
        /* three low lobes on the ground */
        oball (out, 0.0f, 0.45f, 0.0f, 0.85f, 0.5f, 0.85f, 9, 5, VR_RGB (0x6fae5b), 1.0f);
        oball (out, 0.45f, 0.35f, 0.35f, 0.55f, 0.38f, 0.55f, 7, 4, VR_RGB (0x6fae5b), 3.0f);
        oball (out, -0.35f, 0.62f, -0.25f, 0.5f, 0.4f, 0.5f, 7, 4, VR_RGB (0x6fae5b), 5.0f);
        break;
    default:
        /* the crown in lobes: the main one, one lower in its shade, one higher in the light */
        ocyl (out, 1, 0.0f, 0.6f, 0.0f, 0.13f, 0.6f, 6, VR_TRUNK, 0.0f);
        oball (out, 0.0f, 1.62f, 0.0f, 0.92f, 0.74f, 0.92f, 10, 6, VR_RGB (0x6fae5b), 1.0f);
        oball (out, 0.42f, 1.3f, 0.38f, 0.58f, 0.48f, 0.58f, 8, 5, VR_RGB (0x6fae5b), 3.0f);
        oball (out, -0.3f, 1.98f, -0.28f, 0.55f, 0.45f, 0.55f, 8, 5, VR_RGB (0x6fae5b), 5.0f);
        break;
    }
}

void
vr_mesh_tuft (VrObjMesh *out)
{
    static const float blades[5][4] = {
        /* the foot's angle round the tuft, the lean (its direction and amount), the height */
        { 0.0f, 0.3f, 0.22f, 0.55f }, { 1.3f, 1.9f, 0.18f, 0.42f }, { 2.5f, 2.9f, 0.25f, 0.5f },
        { 3.8f, 4.1f, 0.2f, 0.38f },  { 5.0f, 5.4f, 0.16f, 0.46f },
    };
    for (int i = 0; i < 5; i++) {
        float a = blades[i][0], l = blades[i][1], lean = blades[i][2], h = blades[i][3];
        float fx = 0.07f * cosf (a), fz = 0.07f * sinf (a);
        float sx = -sinf (l) * 0.045f, sz = cosf (l) * 0.045f;
        float base0[3] = { fx - sx, 0.0f, fz - sz }, base1[3] = { fx + sx, 0.0f, fz + sz };
        float tip[3] = { fx + cosf (l) * lean, h, fz + sinf (l) * lean };
        float n[3] = { cosf (l), 0.6f, sinf (l) }, nb[3] = { -cosf (l), 0.6f, -sinf (l) }, e[3] = { 0, 0, 0 };
        /* both faces: the meshes' winding follows their normals */
        opush (out, base0, n, e, VR_RGB (0x5d9d52), 3.0f);
        opush (out, base1, n, e, VR_RGB (0x5d9d52), 3.0f);
        opush (out, tip, n, e, VR_RGB (0x5d9d52), 1.0f);
        opush (out, base0, nb, e, VR_RGB (0x5d9d52), 3.0f);
        opush (out, base1, nb, e, VR_RGB (0x5d9d52), 3.0f);
        opush (out, tip, nb, e, VR_RGB (0x5d9d52), 1.0f);
    }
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

#define TYRE    VR_RGB (0x2b2d36)
#define TYRE2   VR_RGB (0x3b3f4c)
#define GLASS   VR_RGB (0x9fc3d6)
#define SEAT    VR_RGB (0x3d4a6b)
#define LAMP    VR_RGB (0xfff1b8)
#define TAIL    VR_RGB (0xd8433a)
#define TRIM    VR_RGB (0x4a4f5e)
#define CHROME  VR_RGB (0xc9cdd6)
#define HELMET  VR_RGB (0xf6f1e4)
#define KRAFT   VR_RGB (0xc9a46a)
/* the instance's colours: 1 the marker, 2 the pattern's ink, 3 the marker a shade darker (object.vert) */
#define MARK 1.0f
#define PAT 2.0f
#define MARK_DARK 3.0f

static const VrWheelSpec wheel_specs[4] = {
    /* front x, rear x, z, radius, half width */
    { 0.84f, -0.80f, 0.76f, 0.42f, 0.17f },     /* buggy: big wheels outside the tub */
    { 0.86f, -0.84f, 0.66f, 0.34f, 0.14f },     /* van */
    { 0.92f, -0.90f, 0.66f, 0.33f, 0.15f },     /* roadster */
    { 0.70f, -0.70f, 0.60f, 0.30f, 0.13f },     /* bubble */
};

void
vr_car_wheels (int body, VrWheelSpec *spec)
{
    *spec = wheel_specs[body & 3];
}

static void
v3_cross (const float a[3], const float b[3], float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static void
v3_norm (float v[3])
{
    float l = sqrtf (v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-9f)
        for (int i = 0; i < 3; i++)
            v[i] /= l;
}

/* a six-sided solid from its eight corners, corner (sx, sy, sz) at index (sx > 0) | (sy > 0) << 1 | (sz > 0) << 2:
 * a box leaned, tapered or wedged. Each face is flat-shaded; each corner's outline direction is the sum of its three
 * faces' normals, so the outline stands off every face by its width */
static void
ohex (VrObjMesh *m, const float c[8][3], VrRgb col, float part)
{
    static const int faces[6][4] = {
        { 1, 3, 7, 5 }, { 4, 6, 2, 0 }, { 2, 6, 7, 3 }, { 4, 0, 1, 5 }, { 5, 7, 6, 4 }, { 0, 2, 3, 1 },
    };
    static const float nominal[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    float fn[6][3], ext[8][3] = { { 0 } };
    for (int f = 0; f < 6; f++) {
        const float *a = c[faces[f][0]], *b = c[faces[f][1]], *cc = c[faces[f][2]], *d = c[faces[f][3]];
        float d1[3] = { cc[0] - a[0], cc[1] - a[1], cc[2] - a[2] }, d2[3] = { d[0] - b[0], d[1] - b[1], d[2] - b[2] };
        v3_cross (d1, d2, fn[f]);
        v3_norm (fn[f]);
        /* the corners' order makes it point out for a box; a solid squashed flat keeps its nominal side */
        if (fn[f][0] * nominal[f][0] + fn[f][1] * nominal[f][1] + fn[f][2] * nominal[f][2] < 0.0f)
            for (int i = 0; i < 3; i++)
                fn[f][i] = -fn[f][i];
        for (int k = 0; k < 4; k++)
            for (int i = 0; i < 3; i++)
                ext[faces[f][k]][i] += fn[f][i];
    }
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    for (int f = 0; f < 6; f++)
        for (int i = 0; i < 6; i++) {
            int k = faces[f][idx[i]];
            opush (m, c[k], fn[f], ext[k], col, part);
        }
}

/* a box from its middle and three half-axes (u, n, w: length, height, width), each a vector */
static void
oslab (VrObjMesh *m, const float p[3], const float u[3], const float n[3], const float w[3], VrRgb col, float part)
{
    float c[8][3];
    for (int k = 0; k < 8; k++) {
        float su = (k & 1) ? 1.0f : -1.0f, sn = (k & 2) ? 1.0f : -1.0f, sw = (k & 4) ? 1.0f : -1.0f;
        for (int i = 0; i < 3; i++)
            c[k][i] = p[i] + su * u[i] + sn * n[i] + sw * w[i];
    }
    ohex (m, c, col, part);
}

/* a box tapered along x: its back end (x0) and front end (x1) each with its own bottom, top and half width */
static void
otaper (VrObjMesh *m, float x0, float b0, float t0, float w0, float x1, float b1, float t1, float w1, VrRgb col, float part)
{
    float c[8][3];
    for (int k = 0; k < 8; k++) {
        bool front = k & 1, top = k & 2, right = k & 4;
        c[k][0] = front ? x1 : x0;
        c[k][1] = top ? (front ? t1 : t0) : (front ? b1 : b0);
        float w = front ? w1 : w0;
        c[k][2] = right ? w : -w;
    }
    ohex (m, c, col, part);
}

/* a square tube from a to b */
static void
otube (VrObjMesh *m, float ax, float ay, float az, float bx, float by, float bz, float r, VrRgb col, float part)
{
    float d[3] = { bx - ax, by - ay, bz - az }, p[3] = { (ax + bx) * 0.5f, (ay + by) * 0.5f, (az + bz) * 0.5f };
    float len = sqrtf (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1e-6f)
        return;
    float u[3] = { d[0] / len, d[1] / len, d[2] / len }, up[3] = { 0, 1, 0 };
    if (fabsf (u[1]) > 0.9f)
        up[0] = 1, up[1] = 0;
    float w[3], n[3];
    v3_cross (u, up, w);
    v3_norm (w);
    v3_cross (w, u, n);
    for (int i = 0; i < 3; i++) {
        u[i] *= len * 0.5f + r * 0.5f;
        n[i] *= r;
        w[i] *= r;
    }
    oslab (m, p, u, n, w, col, part);
}

/* a round disc facing n: a short cylinder of `seg` sides, `t` thick */
static void
odisc (VrObjMesh *m, const float p[3], const float nrm[3], float r, float t, int seg, VrRgb col, float part)
{
    float n[3] = { nrm[0], nrm[1], nrm[2] }, a[3], b[3], ref[3] = { 0, 1, 0 };
    v3_norm (n);
    if (fabsf (n[1]) > 0.9f)
        ref[0] = 1, ref[1] = 0;
    v3_cross (n, ref, a);
    v3_norm (a);
    v3_cross (n, a, b);
    for (int s = 0; s < seg; s++) {
        float a0 = VR_TAU * (float) s / (float) seg, a1 = VR_TAU * (float) (s + 1) / (float) seg, am = (a0 + a1) * 0.5f;
        float c0 = cosf (a0), s0 = sinf (a0), c1 = cosf (a1), s1 = sinf (a1);
        float q[4][3], side[3];
        for (int i = 0; i < 3; i++) {
            q[0][i] = p[i] + r * (c0 * a[i] + s0 * b[i]) - n[i] * t;
            q[1][i] = p[i] + r * (c1 * a[i] + s1 * b[i]) - n[i] * t;
            q[2][i] = p[i] + r * (c1 * a[i] + s1 * b[i]) + n[i] * t;
            q[3][i] = p[i] + r * (c0 * a[i] + s0 * b[i]) + n[i] * t;
            side[i] = cosf (am) * a[i] + sinf (am) * b[i];
        }
        static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++) {
            const float *v = q[idx[i]];
            float e[3];
            float sg = (idx[i] >= 2) ? 1.0f : -1.0f;
            float rad[3] = { v[0] - p[0], v[1] - p[1], v[2] - p[2] };
            v3_norm (rad);
            for (int k = 0; k < 3; k++)
                e[k] = rad[k] + n[k] * sg * 0.7f;
            opush (m, v, side, e, col, part);
        }
        for (int cap = 0; cap < 2; cap++) {
            float sg = cap ? 1.0f : -1.0f, cn[3] = { n[0] * sg, n[1] * sg, n[2] * sg };
            const float *tri[3] = { NULL, cap ? q[2] : q[1], cap ? q[3] : q[0] };
            float centre[3] = { p[0] + n[0] * t * sg, p[1] + n[1] * t * sg, p[2] + n[2] * t * sg };
            tri[0] = centre;
            for (int i = 0; i < 3; i++) {
                const float *v = tri[cap ? i : 2 - i];
                float e[3];
                for (int k = 0; k < 3; k++)
                    e[k] = (v[k] - p[k]) * (v == centre ? 0.0f : 1.0f / r) + cn[k] * 0.7f;
                opush (m, v, cn, e, col, part);
            }
        }
    }
}

/* where a car's pattern goes: a flat panel (its middle, the way along it and across it, half sizes) or a band of
 * an ellipsoid's surface (the bubble's), its points found on the surface */
typedef struct {
    bool round;
    float c[3], u[3], w[3];             /* flat: the middle, along (unit), across (unit) */
    float hl, hw;
    float e[3], ec[3];                  /* round: the ellipsoid's radii and middle; c and u, w as the panel's */
} Panel;

static void
panel_point (const Panel *pn, float s, float t, float p[3], float n[3])
{
    for (int i = 0; i < 3; i++)
        p[i] = pn->c[i] + pn->u[i] * s * pn->hl + pn->w[i] * t * pn->hw;
    if (!pn->round) {
        v3_cross (pn->w, pn->u, n);
        v3_norm (n);
        return;
    }
    /* onto the ellipsoid, along its own outward direction from the middle */
    float d[3] = { (p[0] - pn->ec[0]) / pn->e[0], (p[1] - pn->ec[1]) / pn->e[1], (p[2] - pn->ec[2]) / pn->e[2] };
    float l = sqrtf (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int i = 0; i < 3; i++)
        p[i] = pn->ec[i] + d[i] / l * pn->e[i];
    for (int i = 0; i < 3; i++)
        n[i] = (p[i] - pn->ec[i]) / (pn->e[i] * pn->e[i]);
    v3_norm (n);
}

/* one piece of a pattern: a flat strip on the panel's surface from (s0, t0) to (s1, t1), `width` wide */
static void
pattern_strip (VrObjMesh *m, const Panel *pn, float s0, float t0, float s1, float t1, float width)
{
    float a[3], b[3], n0[3], n1[3];
    panel_point (pn, s0, t0, a, n0);
    panel_point (pn, s1, t1, b, n1);
    float p[3], u[3], n[3], w[3];
    for (int i = 0; i < 3; i++) {
        n[i] = n0[i] + n1[i];
        u[i] = (b[i] - a[i]) * 0.5f;
    }
    v3_norm (n);
    float ul = sqrtf (u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
    float ud[3] = { u[0] / ul, u[1] / ul, u[2] / ul };
    v3_cross (n, ud, w);
    v3_norm (w);
    for (int i = 0; i < 3; i++) {
        p[i] = (a[i] + b[i]) * 0.5f + n[i] * 0.012f;
        u[i] = ud[i] * (ul + width * 0.35f);
        w[i] *= width * 0.5f;
        n[i] *= 0.016f;
    }
    oslab (m, p, u, n, w, VR_INK, PAT);
}

static void
pattern_on (VrObjMesh *m, const Panel *pn, int pattern)
{
    float size = fminf (pn->hw, pn->hl);
    switch (pattern & 3) {
    case 1: /* a stripe down its length */
        for (int k = 0; k < 4; k++)
            pattern_strip (m, pn, -1.0f + 0.5f * (float) k, 0.0f, -0.5f + 0.5f * (float) k, 0.0f,
                           fminf (pn->hw * 0.62f, 0.26f));
        break;
    case 2: { /* three dots along its longer side, apart */
        bool across = pn->hw > pn->hl;
        float along = across ? pn->hw : pn->hl, r = fminf (fminf (size * 0.6f, along * 0.62f * 0.42f), 0.16f);
        for (int k = -1; k <= 1; k++) {
            float p[3], n[3];
            panel_point (pn, across ? 0.0f : 0.62f * (float) k, across ? 0.62f * (float) k : 0.0f, p, n);
            for (int i = 0; i < 3; i++)
                p[i] += n[i] * 0.01f;
            odisc (m, p, n, r, 0.016f, 8, VR_INK, PAT);
        }
        break;
    }
    case 3: /* a zigzag */
        for (int k = 0; k < 4; k++) {
            float s0 = -0.92f + 0.46f * (float) k, s1 = s0 + 0.46f;
            pattern_strip (m, pn, s0, (k & 1) ? 0.55f : -0.55f, s1, (k & 1) ? -0.55f : 0.55f, fminf (size * 0.34f, 0.1f));
        }
        break;
    default: /* plain */
        break;
    }
}

static Panel
flat_top (float x0, float x1, float y, float hw)
{
    return (Panel) { false, { (x0 + x1) * 0.5f, y, 0.0f }, { 1, 0, 0 }, { 0, 0, 1 }, (x1 - x0) * 0.5f, hw, { 0 }, { 0 } };
}

/* a car's side, right (+z) or left */
static Panel
flat_side (float x0, float x1, float y0, float y1, float z, bool right)
{
    Panel p = { false, { (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, right ? z : -z }, { 1, 0, 0 }, { 0, 1, 0 },
                (x1 - x0) * 0.5f, (y1 - y0) * 0.5f, { 0 }, { 0 } };
    if (!right)
        p.u[0] = -1.0f;         /* along -x on the left, so its normal points out */
    return p;
}

/* a pair of headlights or tail lights: discs facing forward (+x) or back */
static void
lights (VrObjMesh *m, float x, float y, float z, float r, bool front)
{
    for (int s = -1; s <= 1; s += 2) {
        float p[3] = { x, y, z * (float) s }, n[3] = { front ? 1.0f : -1.0f, 0, 0 };
        odisc (m, p, n, r, 0.03f, 8, front ? LAMP : TAIL, 0.0f);
    }
}

/* a driver's helmet, its visor to the front, a stripe of the car's colour over the top */
static void
helmet (VrObjMesh *m, float x, float y, float z)
{
    oball (m, x, y, z, 0.2f, 0.19f, 0.19f, 8, 5, HELMET, 0.0f);
    obox (m, x + 0.14f, y - 0.01f, z, 0.07f, 0.06f, 0.14f, VR_INK, 0.0f);
    obox (m, x - 0.01f, y + 0.16f, z, 0.16f, 0.035f, 0.045f, VR_INK, MARK);
}

static void
buggy (VrObjMesh *m, int pattern)
{
    obox (m, 0.0f, 0.34f, 0.0f, 1.0f, 0.06f, 0.44f, TRIM, 0.0f);
    otaper (m, -0.92f, 0.36f, 0.72f, 0.56f, 0.7f, 0.36f, 0.72f, 0.5f, VR_INK, MARK);
    otaper (m, 0.7f, 0.36f, 0.72f, 0.5f, 1.22f, 0.4f, 0.52f, 0.36f, VR_INK, MARK);
    /* a nudge bar and its lamps, a grille slot */
    obox (m, 1.3f, 0.42f, 0.0f, 0.05f, 0.06f, 0.44f, TRIM, 0.0f);
    otube (m, 1.24f, 0.4f, -0.3f, 1.3f, 0.62f, -0.3f, 0.035f, TRIM, 0.0f);
    otube (m, 1.24f, 0.4f, 0.3f, 1.3f, 0.62f, 0.3f, 0.035f, TRIM, 0.0f);
    otube (m, 1.3f, 0.62f, -0.34f, 1.3f, 0.62f, 0.34f, 0.035f, TRIM, 0.0f);
    lights (m, 1.22f, 0.5f, 0.2f, 0.085f, true);
    /* the cockpit: a seat, a wheel, the driver */
    obox (m, -0.28f, 0.78f, 0.0f, 0.17f, 0.07f, 0.28f, SEAT, 0.0f);
    obox (m, -0.47f, 0.96f, 0.0f, 0.06f, 0.24f, 0.26f, SEAT, 0.0f);
    {
        float p[3] = { 0.12f, 0.98f, 0.0f }, n[3] = { -0.55f, 0.83f, 0.0f };
        odisc (m, p, n, 0.13f, 0.02f, 8, VR_INK, 0.0f);
    }
    helmet (m, -0.24f, 1.12f, 0.0f);
    /* the roll cage */
    for (int s = -1; s <= 1; s += 2) {
        float z = 0.42f * (float) s;
        otube (m, -0.55f, 0.72f, z, -0.55f, 1.44f, z, 0.04f, VR_INK, 0.0f);
        otube (m, -0.55f, 1.44f, z, 0.32f, 0.78f, z, 0.04f, VR_INK, 0.0f);
        otube (m, -0.55f, 1.44f, z, -0.92f, 0.74f, z, 0.04f, VR_INK, 0.0f);
    }
    otube (m, -0.55f, 1.44f, -0.42f, -0.55f, 1.44f, 0.42f, 0.04f, VR_INK, 0.0f);
    /* the engine at the back, its exhausts, the tail lights */
    obox (m, -0.97f, 0.66f, 0.0f, 0.15f, 0.12f, 0.3f, TRIM, 0.0f);
    obox (m, -0.97f, 0.8f, 0.0f, 0.1f, 0.03f, 0.2f, CHROME, 0.0f);
    ocyl (m, 0, -1.16f, 0.5f, 0.16f, 0.055f, 0.1f, 6, CHROME, 0.0f);
    ocyl (m, 0, -1.16f, 0.5f, -0.16f, 0.055f, 0.1f, 6, CHROME, 0.0f);
    obox (m, -0.93f, 0.6f, 0.5f, 0.02f, 0.05f, 0.05f, TAIL, 0.0f);
    obox (m, -0.93f, 0.6f, -0.5f, 0.02f, 0.05f, 0.05f, TAIL, 0.0f);
    /* the rear wing on two struts */
    otube (m, -0.92f, 0.72f, -0.3f, -1.02f, 1.06f, -0.3f, 0.035f, TRIM, 0.0f);
    otube (m, -0.92f, 0.72f, 0.3f, -1.02f, 1.06f, 0.3f, 0.035f, TRIM, 0.0f);
    otaper (m, -1.24f, 1.06f, 1.13f, 0.62f, -0.88f, 1.06f, 1.1f, 0.62f, VR_INK, MARK_DARK);
    /* short arms out to the wheels' hubs, the suspension */
    const VrWheelSpec *w = &wheel_specs[0];
    for (int k = 0; k < 4; k++) {
        float x = (k & 1) ? w->front : w->rear, z = (k & 2) ? 1.0f : -1.0f;
        otube (m, x, 0.4f, 0.4f * z, x, w->radius, (w->z - w->half_width) * z, 0.03f, TRIM, 0.0f);
    }
    /* the pattern: on the nose, the wing and both sides of the tub */
    Panel nose = { false, { 0.96f, 0.63f, 0.0f }, { 0.932f, -0.362f, 0.0f }, { 0, 0, 1 }, 0.24f, 0.3f, { 0 }, { 0 } };
    Panel wing = flat_top (-1.22f, -0.9f, 1.13f, 0.52f);
    wing.u[0] = 0.0f, wing.u[2] = 1.0f, wing.w[0] = -1.0f, wing.w[2] = 0.0f;
    wing.hl = 0.52f, wing.hw = 0.15f;
    pattern_on (m, &nose, pattern);
    pattern_on (m, &wing, pattern);
    for (int s = 0; s < 2; s++) {
        Panel side = flat_side (-0.8f, 0.6f, 0.4f, 0.68f, 0.545f, s);
        pattern_on (m, &side, pattern);
    }
}

static void
van (VrObjMesh *m, int pattern)
{
    otaper (m, -1.25f, 0.3f, 1.34f, 0.68f, 0.86f, 0.3f, 1.34f, 0.68f, VR_INK, MARK);
    /* the windscreen's slope and the short bonnet */
    otaper (m, 0.86f, 0.3f, 1.34f, 0.68f, 1.12f, 0.3f, 0.86f, 0.68f, VR_INK, MARK);
    otaper (m, 1.12f, 0.3f, 0.86f, 0.68f, 1.34f, 0.3f, 0.78f, 0.64f, VR_INK, MARK);
    {
        float p[3] = { 1.0f, 1.1f, 0.0f }, u[3] = { 0.108f, -0.2f, 0.0f }, n[3] = { 0.017f, 0.0092f, 0.0f },
              w[3] = { 0, 0, 0.58f };
        oslab (m, p, u, n, w, GLASS, 0.0f);
    }
    /* windows: the cab's sides and the back door */
    for (int s = -1; s <= 1; s += 2) {
        obox (m, 0.56f, 1.08f, 0.685f * (float) s, 0.26f, 0.16f, 0.012f, GLASS, 0.0f);
        /* the sliding door's seam and handle */
        obox (m, 0.22f, 0.8f, 0.684f * (float) s, 0.012f, 0.46f, 0.01f, VR_INK, 0.0f);
        obox (m, 0.12f, 0.82f, 0.69f * (float) s, 0.06f, 0.025f, 0.015f, TRIM, 0.0f);
    }
    obox (m, -1.255f, 1.08f, 0.0f, 0.012f, 0.16f, 0.5f, GLASS, 0.0f);
    /* the front: grille, lamps, bumper; the back: lamps, bumper, a spare wheel */
    obox (m, 1.345f, 0.56f, 0.0f, 0.015f, 0.12f, 0.34f, TRIM, 0.0f);
    obox (m, 1.36f, 0.6f, 0.0f, 0.015f, 0.02f, 0.3f, CHROME, 0.0f);
    obox (m, 1.36f, 0.5f, 0.0f, 0.015f, 0.02f, 0.3f, CHROME, 0.0f);
    lights (m, 1.34f, 0.62f, 0.5f, 0.09f, true);
    obox (m, 1.37f, 0.36f, 0.0f, 0.05f, 0.07f, 0.66f, TRIM, 0.0f);
    obox (m, -1.26f, 0.86f, 0.6f, 0.02f, 0.13f, 0.05f, TAIL, 0.0f);
    obox (m, -1.26f, 0.86f, -0.6f, 0.02f, 0.13f, 0.05f, TAIL, 0.0f);
    obox (m, -1.3f, 0.36f, 0.0f, 0.05f, 0.07f, 0.66f, TRIM, 0.0f);
    ocyl (m, 0, -1.33f, 0.72f, 0.0f, 0.24f, 0.06f, 10, TYRE, 0.0f);
    ocyl (m, 0, -1.37f, 0.72f, 0.0f, 0.12f, 0.04f, 8, VR_INK, MARK);
    /* the roof rack and a parcel on it */
    for (int s = -1; s <= 1; s += 2) {
        float z = 0.5f * (float) s;
        otube (m, -1.12f, 1.46f, z, 0.18f, 1.46f, z, 0.035f, VR_INK, 0.0f);
        for (int k = 0; k < 3; k++) {
            float x = -1.05f + 0.58f * (float) k;
            otube (m, x, 1.34f, z, x, 1.46f, z, 0.03f, VR_INK, 0.0f);
        }
    }
    for (int k = 0; k < 3; k++) {
        float x = -1.05f + 0.58f * (float) k;
        otube (m, x, 1.46f, -0.5f, x, 1.46f, 0.5f, 0.03f, VR_INK, 0.0f);
    }
    obox (m, -0.5f, 1.6f, 0.04f, 0.4f, 0.12f, 0.32f, KRAFT, 0.0f);
    obox (m, -0.5f, 1.6f, 0.04f, 0.05f, 0.125f, 0.325f, VR_INK, 0.0f);
    /* darker arches over the wheels */
    const VrWheelSpec *w = &wheel_specs[1];
    for (int k = 0; k < 4; k++) {
        float x = (k & 1) ? w->front : w->rear, z = (k & 2) ? 0.69f : -0.69f;
        obox (m, x, 0.74f, z, 0.42f, 0.05f, 0.012f, VR_INK, MARK_DARK);
    }
    /* the pattern: on the roof before the rack and on both sides behind the door */
    Panel roof = flat_top (0.26f, 0.84f, 1.34f, 0.56f);
    pattern_on (m, &roof, pattern);
    for (int s = 0; s < 2; s++) {
        Panel side = flat_side (-1.1f, 0.12f, 0.88f, 1.24f, 0.68f, s);
        pattern_on (m, &side, pattern);
    }
}

static void
roadster (VrObjMesh *m, int pattern)
{
    otaper (m, -1.36f, 0.22f, 0.56f, 0.66f, 0.96f, 0.22f, 0.56f, 0.66f, VR_INK, MARK);
    otaper (m, 0.96f, 0.22f, 0.56f, 0.66f, 1.48f, 0.25f, 0.42f, 0.5f, VR_INK, MARK);
    /* the bonnet's bulge, side vents, the doors' seams */
    otaper (m, 0.25f, 0.55f, 0.6f, 0.2f, 0.95f, 0.55f, 0.58f, 0.16f, VR_INK, MARK_DARK);
    for (int s = -1; s <= 1; s += 2) {
        obox (m, 0.55f, 0.42f, 0.665f * (float) s, 0.12f, 0.035f, 0.01f, VR_INK, 0.0f);
        obox (m, -0.02f, 0.4f, 0.664f * (float) s, 0.012f, 0.15f, 0.01f, VR_INK, 0.0f);
    }
    /* two seats, the windscreen in its frame, the driver on the left */
    for (int s = -1; s <= 1; s += 2) {
        obox (m, -0.32f, 0.6f, 0.27f * (float) s, 0.18f, 0.06f, 0.17f, SEAT, 0.0f);
        obox (m, -0.53f, 0.76f, 0.27f * (float) s, 0.05f, 0.18f, 0.16f, SEAT, 0.0f);
        /* the fairings behind the seats */
        otaper (m, -1.2f, 0.55f, 0.6f, 0.14f, -0.56f, 0.55f, 0.86f, 0.15f, VR_INK, MARK);
        for (size_t i = m->n - 36; i < m->n; i++)
            m->v[i].pos[2] += 0.27f * (float) s;
    }
    {
        float p[3] = { 0.14f, 0.71f, 0.0f }, u[3] = { -0.07f, 0.15f, 0.0f }, n[3] = { 0.009f, 0.004f, 0.0f },
              w[3] = { 0, 0, 0.56f };
        oslab (m, p, u, n, w, GLASS, 0.0f);
        otube (m, 0.21f, 0.56f, 0.57f, 0.07f, 0.86f, 0.57f, 0.03f, CHROME, 0.0f);
        otube (m, 0.21f, 0.56f, -0.57f, 0.07f, 0.86f, -0.57f, 0.03f, CHROME, 0.0f);
        otube (m, 0.07f, 0.86f, -0.57f, 0.07f, 0.86f, 0.57f, 0.03f, CHROME, 0.0f);
    }
    helmet (m, -0.3f, 0.9f, -0.27f);
    /* round lamps on the nose, a grille, chrome bumpers, round tail lights, twin exhausts, a ducktail */
    for (int s = -1; s <= 1; s += 2) {
        float p[3] = { 1.3f, 0.47f, 0.34f * (float) s }, n[3] = { 0.55f, 0.83f, 0.0f };
        odisc (m, p, n, 0.11f, 0.025f, 8, LAMP, 0.0f);
    }
    obox (m, 1.475f, 0.33f, 0.0f, 0.02f, 0.05f, 0.2f, VR_INK, 0.0f);
    obox (m, 1.5f, 0.26f, 0.0f, 0.03f, 0.035f, 0.44f, CHROME, 0.0f);
    obox (m, -1.39f, 0.3f, 0.0f, 0.03f, 0.035f, 0.54f, CHROME, 0.0f);
    lights (m, -1.36f, 0.45f, 0.46f, 0.08f, false);
    ocyl (m, 0, -1.44f, 0.26f, 0.3f, 0.045f, 0.09f, 6, CHROME, 0.0f);
    ocyl (m, 0, -1.44f, 0.26f, 0.4f, 0.045f, 0.09f, 6, CHROME, 0.0f);
    otaper (m, -1.4f, 0.5f, 0.66f, 0.6f, -1.12f, 0.5f, 0.58f, 0.62f, VR_INK, MARK_DARK);
    /* the pattern: down the bonnet and along both sides */
    Panel bonnet = flat_top (0.27f, 0.93f, 0.6f, 0.17f);
    bonnet.c[1] = 0.59f;
    pattern_on (m, &bonnet, pattern);
    for (int s = 0; s < 2; s++) {
        Panel side = flat_side (-1.2f, 0.9f, 0.28f, 0.52f, 0.66f, s);
        pattern_on (m, &side, pattern);
    }
}

static void
bubble (VrObjMesh *m, int pattern)
{
    const float rx = 1.18f, ry = 0.52f, rz = 0.7f, cy = 0.66f;
    oball (m, 0.0f, cy, 0.0f, rx, ry, rz, 14, 7, VR_INK, MARK);
    /* the glass dome under a painted roof */
    oball (m, 0.1f, 0.98f, 0.0f, 0.74f, 0.38f, 0.57f, 12, 5, GLASS, 0.0f);
    oball (m, -0.06f, 1.3f, 0.0f, 0.46f, 0.1f, 0.42f, 10, 3, VR_INK, MARK);
    /* the window pillars, the door's seam */
    for (int s = -1; s <= 1; s += 2) {
        otube (m, -0.42f, 1.0f, 0.46f * (float) s, -0.3f, 1.27f, 0.34f * (float) s, 0.035f, VR_INK, MARK);
        otube (m, 0.6f, 1.0f, 0.42f * (float) s, 0.28f, 1.27f, 0.32f * (float) s, 0.035f, VR_INK, MARK);
    }
    /* eyes for lamps, chrome bumpers, small tail lights, an aerial with a bobble */
    for (int s = -1; s <= 1; s += 2) {
        oball (m, 1.04f, 0.74f, 0.3f * (float) s, 0.08f, 0.11f, 0.11f, 6, 4, LAMP, 0.0f);
        oball (m, -1.12f, 0.7f, 0.34f * (float) s, 0.05f, 0.08f, 0.08f, 6, 3, TAIL, 0.0f);
    }
    obox (m, 1.13f, 0.4f, 0.0f, 0.05f, 0.05f, 0.48f, CHROME, 0.0f);
    obox (m, -1.13f, 0.4f, 0.0f, 0.05f, 0.05f, 0.48f, CHROME, 0.0f);
    otube (m, -0.62f, 1.02f, 0.36f, -0.74f, 1.62f, 0.36f, 0.022f, VR_INK, 0.0f);
    oball (m, -0.745f, 1.65f, 0.36f, 0.07f, 0.07f, 0.07f, 6, 3, VR_INK, MARK_DARK);
    /* the pattern, on the curved bonnet, the tail and round both sides */
    Panel bonnet = { true, { 0.86f, 1.2f, 0.0f }, { 1, 0, 0 }, { 0, 0, 1 }, 0.22f, 0.36f, { rx, ry, rz }, { 0, cy, 0 } };
    Panel tail = { true, { -0.86f, 1.2f, 0.0f }, { 0, 0, 1 }, { -1, 0, 0 }, 0.36f, 0.2f, { rx, ry, rz }, { 0, cy, 0 } };
    pattern_on (m, &bonnet, pattern);
    pattern_on (m, &tail, pattern);
    for (int s = 0; s < 2; s++) {
        Panel side = { true, { 0.0f, 0.58f, s ? 1.0f : -1.0f }, { s ? 1.0f : -1.0f, 0, 0 }, { 0, 1, 0 }, 0.7f, 0.13f,
                       { rx, ry, rz }, { 0, cy, 0 } };
        pattern_on (m, &side, pattern);
    }
}

void
vr_mesh_car (VrObjMesh *out, int body, int pattern)
{
    switch (body & 3) {
    case 0:
        buggy (out, pattern);
        break;
    case 1:
        van (out, pattern);
        break;
    case 2:
        roadster (out, pattern);
        break;
    default:
        bubble (out, pattern);
        break;
    }
}

/* a wheel: a tyre of radius 1 and half width 0.5 about the z axis, treads in two darks so that it is seen to roll,
 * a hub of the car's colour (part 1) on its outer side (+z) with three spokes and a cap */
void
vr_mesh_wheel (VrObjMesh *out)
{
    const int seg = 12;
    for (int s = 0; s < seg; s++) {
        float a0 = VR_TAU * (float) s / (float) seg, a1 = VR_TAU * (float) (s + 1) / (float) seg, am = (a0 + a1) * 0.5f;
        float c0 = cosf (a0), s0 = sinf (a0), c1 = cosf (a1), s1 = sinf (a1);
        VrRgb tread = (s & 1) ? TYRE2 : TYRE;
        float q[4][3] = { { c0, s0, -0.5f }, { c1, s1, -0.5f }, { c1, s1, 0.5f }, { c0, s0, 0.5f } };
        float n[3] = { cosf (am), sinf (am), 0.0f };
        static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
        for (int i = 0; i < 6; i++) {
            const float *v = q[idx[i]];
            float e[3] = { v[0], v[1], v[2] * 1.4f };
            opush (out, v, n, e, tread, 0.0f);
        }
        for (int cap = 0; cap < 2; cap++) {
            float z = cap ? 0.5f : -0.5f, cn[3] = { 0, 0, cap ? 1.0f : -1.0f };
            float t[3][3] = { { 0, 0, z }, { c0, s0, z }, { c1, s1, z } };
            for (int i = 0; i < 3; i++) {
                const float *v = t[cap ? i : (3 - i) % 3];
                float e[3] = { v[0], v[1], z * 1.4f };
                opush (out, v, cn, e, TYRE, 0.0f);
            }
        }
    }
    float hub[3] = { 0, 0, 0.52f }, hn[3] = { 0, 0, 1 };
    odisc (out, hub, hn, 0.6f, 0.05f, 10, VR_INK, MARK);
    for (int k = 0; k < 3; k++) {
        float a = VR_TAU * (float) k / 3.0f;
        float p[3] = { 0.3f * cosf (a), 0.3f * sinf (a), 0.58f }, u[3] = { 0.24f * cosf (a), 0.24f * sinf (a), 0 },
              w[3] = { -0.07f * sinf (a), 0.07f * cosf (a), 0 }, n[3] = { 0, 0, 0.025f };
        oslab (out, p, u, n, w, VR_INK, 0.0f);
    }
    float cap[3] = { 0, 0, 0.6f };
    odisc (out, cap, hn, 0.16f, 0.04f, 6, CHROME, 0.0f);
}

/* a puff of dust, spray or ink: a low ball, the instance's first colour */
void
vr_mesh_puff (VrObjMesh *out)
{
    /* part 4: the first colour, unshaded: a flat cartoon puff in its ink outline, not a pebble */
    oball (out, 0.0f, 0.0f, 0.0f, 1.0f, 0.85f, 1.0f, 8, 5, VR_PAPER, 4.0f);
}
