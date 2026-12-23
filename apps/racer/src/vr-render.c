/* vr-render: the scene (vr-render.h). */
#include "vr-render.h"

#include "vr-mesh.h"
#include "vr-palette.h"
#include "vr-rng.h"

#include <glib.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PITCH 0.995f                    /* the camera's look down, radians (57 degrees) */
#define FOV_SHORT 0.62f                 /* the field of view across the screen's shorter side */

static const float LIGHT[3] = { -0.4198f, 0.8199f, -0.3893f };

typedef struct {
    float off[3], rot[3], scale[3];
    float ca[4], cb[4];
} Inst;

typedef struct {
    float c[3];
    float size[3];
} Blob;

typedef struct {
    GLuint vao, vbo, ibo;
    GLsizei count;
    size_t icap;
} ObjMesh;

/* the land in tiles, so that only what the camera sees is drawn; the last tile is the open sea round the map */
#define TILE 32.0f
#define TILES 12                        /* VR_MAP_SIZE / TILE */
#define N_TILES (TILES * TILES + 1)

typedef struct {
    GLint first;
    GLsizei count;
    float lo[3], hi[3];
} Tile;

enum {
    MESH_TREE,                          /* VR_N_TREES of them, one a kind */
    MESH_TUFT = MESH_TREE + VR_N_TREES,
    MESH_HOUSE,
    MESH_PIN,
    MESH_FLAG,
    MESH_RING,
    MESH_WHEEL,
    MESH_PUFF,
    MESH_CAR0,                          /* 16: body × 4 + pattern */
    N_MESHES = MESH_CAR0 + 16,
};

#define MAX_PUFFS 192

typedef struct {
    float x, y, z, vx, vy, vz;
    float age, life, size;
    int kind;
} Puff;

#define N_RIPPLES 12
#define WEAR 768                        /* the wheels' marks: two texels a unit */

struct VrRender {
    GLuint world, object, blob;
    GLint w_vp, w_grain, w_paper, w_eye, w_haze, w_ink;
    GLint w_detail, w_wear, w_time, w_sea_shallow, w_sea, w_sea_deep, w_foam, w_dirt, w_flower, w_amount, w_ripple;
    GLint w_ripples;
    GLint o_vp, o_outline, o_light, o_ink, o_grain, o_paper, o_eye, o_haze, o_time, o_sway;
    GLint b_vp, b_ink;
    GLuint grain;

    const VrMap *map;
    /* the map's detail for the ground (world.frag) and the wheels' marks on it */
    GLuint detail_tex, wear_tex;
    uint8_t *wear;
    int wear_z0, wear_z1;               /* the rows changed since the last upload */
    /* the grass tufts and the woods' undergrowth: instances, by tile, each tile's in no order (any first part of
     * it is a fair sample: fewer when the pixels are few) */
    GLuint tuft_vao, tuft_ibo;
    GLint tuft_first[N_TILES];
    GLsizei tuft_count[N_TILES];
    uint8_t *tree_kind;
    /* rings on the water where the cars went through it */
    float ripple[N_RIPPLES][4];
    int ripple_next;
    float ripple_due[VR_CARS];
    float last_x[VR_CARS], last_z[VR_CARS], last_t;
    GLuint land_vao, land_vbo;
    GLsizei land_count;
    Tile tiles[N_TILES];
    GLuint ink_vao, ink_vbo;
    size_t ink_cap;
    VrVerts ink;

    ObjMesh meshes[N_MESHES];
    Inst *inst;
    size_t inst_cap;

    GLuint blob_vao, blob_quad, blob_static, blob_dyn;
    GLsizei blob_static_count;

    /* the scene's framebuffers: multisampled, and (when scaled) its resolve */
    GLuint msaa_fb, msaa_color, msaa_depth;
    GLuint res_fb, res_tex;
    int fb_w, fb_h, samples;
    float scale;
    bool time_passes;
    double scene_ms, onto_ms;

    VrMat4 vp;

    /* puffs behind the cars: the view's only, not the race's */
    Puff puffs[MAX_PUFFS];
    int n_puffs;
    float emit[VR_CARS];
    float last_clock;
    uint32_t seed;
};

/* ---- set up ---- */

static GLuint
make_grain (void)
{
    enum { S = 256 };
    uint8_t *px = malloc (S * S * 2);
    for (int j = 0; j < S; j++)
        for (int i = 0; i < S; i++) {
            /* fibres: noise stretched along one way, tiled by wrapping the lattice */
            float x = (float) i, z = (float) j;
            float a = vr_noise2 (7, x / 16.0f, z / 3.0f) * 0.55f + vr_noise2 (8, x / 5.0f, z / 23.0f) * 0.45f;
            float fade = 1.0f;
            /* blend the far edges so that it repeats without a seam */
            float ex = (float) i / S, ez = (float) j / S;
            float a2 = vr_noise2 (7, (x - S) / 16.0f, z / 3.0f) * 0.55f + vr_noise2 (8, (x - S) / 5.0f, z / 23.0f) * 0.45f;
            float a3 = vr_noise2 (7, x / 16.0f, (z - S) / 3.0f) * 0.55f + vr_noise2 (8, x / 5.0f, (z - S) / 23.0f) * 0.45f;
            float a4 = vr_noise2 (7, (x - S) / 16.0f, (z - S) / 3.0f) * 0.55f
                       + vr_noise2 (8, (x - S) / 5.0f, (z - S) / 23.0f) * 0.45f;
            float top = a * (1.0f - ex) + a2 * ex, bottom = a3 * (1.0f - ex) + a4 * ex;
            float fibre = (top * (1.0f - ez) + bottom * ez) * fade;
            uint64_t h = vr_mix64 ((uint64_t) (j * S + i) + 0x9e37u);
            px[(j * S + i) * 2] = (uint8_t) vr_clampf (fibre * 255.0f, 0.0f, 255.0f);
            px[(j * S + i) * 2 + 1] = (uint8_t) (h >> 56);
        }
    GLuint t;
    glGenTextures (1, &t);
    glBindTexture (GL_TEXTURE_2D, t);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D (GL_TEXTURE_2D, 0, GL_RG8, S, S, 0, GL_RG, GL_UNSIGNED_BYTE, px);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
    glGenerateMipmap (GL_TEXTURE_2D);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    free (px);
    return t;
}

static void
vert_layout (void)
{
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, sizeof (VrVert), (void *) offsetof (VrVert, x));
    glEnableVertexAttribArray (1);
    glVertexAttribPointer (1, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof (VrVert), (void *) offsetof (VrVert, c));
}

/* flips each triangle that faces away from its own normal: the meshes are built without minding their winding */
static void
fix_winding (VrObjMesh *m)
{
    for (size_t t = 0; t + 2 < m->n; t += 3) {
        VrObjVert *a = &m->v[t], *b = &m->v[t + 1], *c = &m->v[t + 2];
        float u[3], v[3], g[3], n[3] = { 0, 0, 0 };
        for (int i = 0; i < 3; i++) {
            u[i] = b->pos[i] - a->pos[i];
            v[i] = c->pos[i] - a->pos[i];
            n[i] = a->normal[i] + b->normal[i] + c->normal[i];
        }
        g[0] = u[1] * v[2] - u[2] * v[1];
        g[1] = u[2] * v[0] - u[0] * v[2];
        g[2] = u[0] * v[1] - u[1] * v[0];
        if (g[0] * n[0] + g[1] * n[1] + g[2] * n[2] < 0.0f) {
            VrObjVert tmp = *b;
            *b = *c;
            *c = tmp;
        }
    }
}

static void
upload_obj (ObjMesh *o, VrObjMesh *m)
{
    fix_winding (m);
    glGenVertexArrays (1, &o->vao);
    glBindVertexArray (o->vao);
    o->vbo = vr_gl_buffer (GL_ARRAY_BUFFER, m->v, (GLsizeiptr) (sizeof (VrObjVert) * m->n), GL_STATIC_DRAW);
    o->count = (GLsizei) m->n;
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, pos));
    glEnableVertexAttribArray (1);
    glVertexAttribPointer (1, 3, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, normal));
    glEnableVertexAttribArray (2);
    glVertexAttribPointer (2, 3, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, ext));
    glEnableVertexAttribArray (3);
    glVertexAttribPointer (3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, color));
    glEnableVertexAttribArray (4);
    glVertexAttribPointer (4, 1, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, part));

    glGenBuffers (1, &o->ibo);
    glBindBuffer (GL_ARRAY_BUFFER, o->ibo);
    const struct {
        int loc, size;
        size_t off;
    } attrs[] = {
        { 5, 3, offsetof (Inst, off) }, { 6, 3, offsetof (Inst, rot) }, { 7, 3, offsetof (Inst, scale) },
        { 8, 4, offsetof (Inst, ca) },  { 9, 4, offsetof (Inst, cb) },
    };
    for (size_t i = 0; i < sizeof attrs / sizeof attrs[0]; i++) {
        glEnableVertexAttribArray ((GLuint) attrs[i].loc);
        glVertexAttribPointer ((GLuint) attrs[i].loc, attrs[i].size, GL_FLOAT, GL_FALSE, sizeof (Inst),
                               (void *) attrs[i].off);
        glVertexAttribDivisor ((GLuint) attrs[i].loc, 1);
    }
    glBindVertexArray (0);
    vr_obj_free (m);
}

VrRender *
vr_render_new (void)
{
    VrRender *r = calloc (1, sizeof *r);
    r->scale = 1.0f;
    r->world = vr_gl_program ("world");
    r->object = vr_gl_program ("object");
    r->blob = vr_gl_program ("blob");
    r->w_vp = glGetUniformLocation (r->world, "u_vp");
    r->w_grain = glGetUniformLocation (r->world, "u_grain");
    r->w_paper = glGetUniformLocation (r->world, "u_paper");
    r->w_eye = glGetUniformLocation (r->world, "u_eye");
    r->w_haze = glGetUniformLocation (r->world, "u_haze");
    r->w_ink = glGetUniformLocation (r->world, "u_ink");
    r->w_detail = glGetUniformLocation (r->world, "u_detail");
    r->w_wear = glGetUniformLocation (r->world, "u_wear");
    r->w_time = glGetUniformLocation (r->world, "u_time");
    r->w_sea_shallow = glGetUniformLocation (r->world, "u_sea_shallow");
    r->w_sea = glGetUniformLocation (r->world, "u_sea");
    r->w_sea_deep = glGetUniformLocation (r->world, "u_sea_deep");
    r->w_foam = glGetUniformLocation (r->world, "u_foam");
    r->w_dirt = glGetUniformLocation (r->world, "u_dirt");
    r->w_flower = glGetUniformLocation (r->world, "u_flower");
    r->w_amount = glGetUniformLocation (r->world, "u_amount");
    r->w_ripple = glGetUniformLocation (r->world, "u_ripple");
    r->w_ripples = glGetUniformLocation (r->world, "u_ripples");
    r->o_time = glGetUniformLocation (r->object, "u_time");
    r->o_sway = glGetUniformLocation (r->object, "u_sway");
    r->o_vp = glGetUniformLocation (r->object, "u_vp");
    r->o_outline = glGetUniformLocation (r->object, "u_outline");
    r->o_light = glGetUniformLocation (r->object, "u_light");
    r->o_ink = glGetUniformLocation (r->object, "u_ink_color");
    r->o_grain = glGetUniformLocation (r->object, "u_grain");
    r->o_paper = glGetUniformLocation (r->object, "u_paper");
    r->o_eye = glGetUniformLocation (r->object, "u_eye");
    r->o_haze = glGetUniformLocation (r->object, "u_haze");
    r->b_vp = glGetUniformLocation (r->blob, "u_vp");
    r->b_ink = glGetUniformLocation (r->blob, "u_ink_color");
    r->grain = make_grain ();

    VrObjMesh m = { 0 };
    for (int k = 0; k < VR_N_TREES; k++) {
        vr_mesh_tree (&m, (VrTreeKind) k);
        upload_obj (&r->meshes[MESH_TREE + k], &m);
    }
    vr_mesh_tuft (&m);
    upload_obj (&r->meshes[MESH_TUFT], &m);
    vr_mesh_house (&m);
    upload_obj (&r->meshes[MESH_HOUSE], &m);
    vr_mesh_pin (&m, false);
    upload_obj (&r->meshes[MESH_PIN], &m);
    vr_mesh_pin (&m, true);
    upload_obj (&r->meshes[MESH_FLAG], &m);
    vr_mesh_ring (&m);
    upload_obj (&r->meshes[MESH_RING], &m);
    for (int k = 0; k < 16; k++) {
        vr_mesh_car (&m, k / 4, k % 4);
        upload_obj (&r->meshes[MESH_CAR0 + k], &m);
    }
    vr_mesh_wheel (&m);
    upload_obj (&r->meshes[MESH_WHEEL], &m);
    vr_mesh_puff (&m);
    upload_obj (&r->meshes[MESH_PUFF], &m);

    glGenVertexArrays (1, &r->ink_vao);
    glBindVertexArray (r->ink_vao);
    glGenBuffers (1, &r->ink_vbo);
    glBindBuffer (GL_ARRAY_BUFFER, r->ink_vbo);
    vert_layout ();

    static const float corners[8] = { -1, -1, 1, -1, -1, 1, 1, 1 };
    glGenVertexArrays (1, &r->blob_vao);
    r->blob_quad = vr_gl_buffer (GL_ARRAY_BUFFER, corners, sizeof corners, GL_STATIC_DRAW);
    glGenBuffers (1, &r->blob_static);
    glGenBuffers (1, &r->blob_dyn);
    glBindVertexArray (0);

    GLint samples = 0;
    glGetIntegerv (GL_MAX_SAMPLES, &samples);
    r->samples = samples >= 4 ? 4 : samples;
    return r;
}

static void
free_targets (VrRender *r)
{
    if (r->msaa_fb) {
        glDeleteFramebuffers (1, &r->msaa_fb);
        glDeleteRenderbuffers (1, &r->msaa_color);
        glDeleteRenderbuffers (1, &r->msaa_depth);
    }
    if (r->res_fb) {
        glDeleteFramebuffers (1, &r->res_fb);
        glDeleteTextures (1, &r->res_tex);
    }
    r->msaa_fb = r->res_fb = 0;
    r->fb_w = r->fb_h = 0;
}

void
vr_render_free (VrRender *r)
{
    if (!r)
        return;
    free_targets (r);
    for (int i = 0; i < N_MESHES; i++) {
        glDeleteVertexArrays (1, &r->meshes[i].vao);
        glDeleteBuffers (1, &r->meshes[i].vbo);
        glDeleteBuffers (1, &r->meshes[i].ibo);
    }
    glDeleteVertexArrays (1, &r->land_vao);
    glDeleteBuffers (1, &r->land_vbo);
    glDeleteVertexArrays (1, &r->ink_vao);
    glDeleteBuffers (1, &r->ink_vbo);
    glDeleteVertexArrays (1, &r->blob_vao);
    glDeleteBuffers (1, &r->blob_quad);
    glDeleteBuffers (1, &r->blob_static);
    glDeleteBuffers (1, &r->blob_dyn);
    glDeleteTextures (1, &r->grain);
    glDeleteTextures (1, &r->detail_tex);
    glDeleteTextures (1, &r->wear_tex);
    glDeleteVertexArrays (1, &r->tuft_vao);
    glDeleteBuffers (1, &r->tuft_ibo);
    free (r->wear);
    free (r->tree_kind);
    glDeleteProgram (r->world);
    glDeleteProgram (r->object);
    glDeleteProgram (r->blob);
    vr_verts_free (&r->ink);
    free (r->inst);
    free (r);
}

/* ---- the ground's detail ---- */

/* a tree's kind: by the region's mix, the same each time for the same map */
static VrTreeKind
tree_kind_of (const VrMap *map, int i)
{
    /* round, conifer, birch, bush: out of 100 */
    static const uint8_t mix[VR_N_REGIONS][VR_N_TREES] = {
        [VR_REGION_OPEN] = { 55, 15, 10, 20 },   [VR_REGION_MEADOW] = { 55, 5, 15, 25 },
        [VR_REGION_DELTA] = { 50, 0, 15, 35 },   [VR_REGION_DUNES] = { 5, 50, 0, 45 },
        [VR_REGION_LAKES] = { 20, 45, 30, 5 },   [VR_REGION_HIGHLAND] = { 5, 65, 10, 20 },
    };
    const uint8_t *m = mix[(unsigned) map->region < VR_N_REGIONS ? map->region : 0];
    int roll = (int) (vr_mix64 ((uint64_t) i * 0x9e3779b97f4a7c15ull ^ (map->seed + 77)) % 100);
    for (int k = 0; k < VR_N_TREES; k++) {
        if (roll < m[k])
            return (VrTreeKind) k;
        roll -= m[k];
    }
    return VR_TREE_ROUND;
}

/* the distance (units, to 24) from each raster square to the nearest road's: two chamfer passes */
static float *
road_distance (const VrMap *map)
{
    enum { S = VR_RASTER };
    float *d = malloc (sizeof (float) * S * S);
    for (int i = 0; i < S * S; i++)
        d[i] = map->surface[i] == VR_SURF_ROAD ? 0.0f : 1e6f;
    const float D = 1.41421f;
    for (int z = 0; z < S; z++)
        for (int x = 0; x < S; x++) {
            float v = d[z * S + x];
            if (x > 0)
                v = fminf (v, d[z * S + x - 1] + 1.0f);
            if (z > 0) {
                v = fminf (v, d[(z - 1) * S + x] + 1.0f);
                if (x > 0)
                    v = fminf (v, d[(z - 1) * S + x - 1] + D);
                if (x + 1 < S)
                    v = fminf (v, d[(z - 1) * S + x + 1] + D);
            }
            d[z * S + x] = v;
        }
    for (int z = S - 1; z >= 0; z--)
        for (int x = S - 1; x >= 0; x--) {
            float v = d[z * S + x];
            if (x + 1 < S)
                v = fminf (v, d[z * S + x + 1] + 1.0f);
            if (z + 1 < S) {
                v = fminf (v, d[(z + 1) * S + x] + 1.0f);
                if (x + 1 < S)
                    v = fminf (v, d[(z + 1) * S + x + 1] + D);
                if (x > 0)
                    v = fminf (v, d[(z + 1) * S + x - 1] + D);
            }
            d[z * S + x] = fminf (v, 24.0f);
        }
    return d;
}

/* how wooded each raster square is, 0 .. 1: each crown's ground and a little round it */
static float *
woods_density (const VrMap *map)
{
    enum { S = VR_RASTER };
    float *w = calloc ((size_t) S * S, sizeof (float));
    for (int i = 0; i < map->n_trees; i++) {
        const VrTree *t = &map->trees[i];
        float rad = t->canopy * 1.9f + 1.0f;
        int x0 = vr_clampi ((int) (t->x - rad), 0, S - 1), x1 = vr_clampi ((int) (t->x + rad), 0, S - 1);
        int z0 = vr_clampi ((int) (t->z - rad), 0, S - 1), z1 = vr_clampi ((int) (t->z + rad), 0, S - 1);
        for (int z = z0; z <= z1; z++)
            for (int x = x0; x <= x1; x++) {
                float dx = (float) x + 0.5f - t->x, dz = (float) z + 0.5f - t->z;
                float q = 1.0f - sqrtf (dx * dx + dz * dz) / rad;
                if (q > 0.0f)
                    w[z * S + x] += q * q * 0.75f;
            }
    }
    for (int i = 0; i < S * S; i++)
        w[i] = fminf (w[i], 1.0f);
    return w;
}

static GLuint
texture_new (GLenum internal, int size, GLenum format, const void *px, bool linear)
{
    GLuint t;
    glGenTextures (1, &t);
    glBindTexture (GL_TEXTURE_2D, t);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D (GL_TEXTURE_2D, 0, (GLint) internal, size, size, 0, format, GL_UNSIGNED_BYTE, px);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

/* the detail texture: r the field from the water's line, g near a road, b the woods, a light and dark patches */
static void
build_detail (VrRender *r, const VrMap *map, const float *road, const float *woods)
{
    enum { S = VR_RASTER };
    uint8_t *px = malloc ((size_t) S * S * 4);
    uint64_t salt = map->seed * 31u + (uint64_t) map->region;
    /* the patches' noise on a lattice every 4 units, in between bilinear: smooth anyway, and 16 times cheaper */
    enum { Q = 4, PN = S / Q + 2 };
    float *pat = malloc (sizeof (float) * PN * PN);
    for (int j = 0; j < PN; j++)
        for (int i = 0; i < PN; i++) {
            float fx = (float) (i * Q), fz = (float) (j * Q);
            pat[j * PN + i] = vr_noise2 (salt + 1, fx / 34.0f, fz / 34.0f) * 0.6f
                              + vr_noise2 (salt + 2, fx / 12.0f, fz / 12.0f) * 0.4f;
        }
    for (int z = 0; z < S; z++)
        for (int x = 0; x < S; x++) {
            float fx = (float) x + 0.5f, fz = (float) z + 0.5f;
            float f = vr_map_field (map, fx, fz);
            int i = (int) (fx / Q), j = (int) (fz / Q);
            float u = fx / Q - (float) i, v = fz / Q - (float) j;
            float patches = (pat[j * PN + i] * (1.0f - u) + pat[j * PN + i + 1] * u) * (1.0f - v)
                            + (pat[(j + 1) * PN + i] * (1.0f - u) + pat[(j + 1) * PN + i + 1] * u) * v;
            uint8_t *o = &px[(z * S + x) * 4];
            o[0] = (uint8_t) vr_clampf (128.0f + (VR_WATER_F - f) * 244.0f, 0.0f, 255.0f);
            o[1] = (uint8_t) vr_clampf (255.0f * (1.0f - road[z * S + x] / 24.0f), 0.0f, 255.0f);
            o[2] = (uint8_t) vr_clampf (255.0f * woods[z * S + x], 0.0f, 255.0f);
            o[3] = (uint8_t) vr_clampf (255.0f * vr_smooth (vr_clampf ((patches - 0.2f) / 0.6f, 0.0f, 1.0f)), 0.0f, 255.0f);
        }
    free (pat);
    if (r->detail_tex)
        glDeleteTextures (1, &r->detail_tex);
    r->detail_tex = texture_new (GL_RGBA8, S, GL_RGBA, px, true);
    free (px);
}

void
vr_render_clear_marks (VrRender *r)
{
    if (!r->wear)
        r->wear = malloc ((size_t) WEAR * WEAR);
    memset (r->wear, 0, (size_t) WEAR * WEAR);
    if (!r->wear_tex)
        r->wear_tex = texture_new (GL_R8, WEAR, GL_RED, r->wear, true);
    else {
        glBindTexture (GL_TEXTURE_2D, r->wear_tex);
        glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D (GL_TEXTURE_2D, 0, 0, 0, WEAR, WEAR, GL_RED, GL_UNSIGNED_BYTE, r->wear);
        glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
    }
    r->wear_z0 = WEAR;
    r->wear_z1 = 0;
    memset (r->ripple, 0, sizeof r->ripple);
    for (int k = 0; k < VR_CARS; k++)
        r->ripple_due[k] = 0.0f;
}

/* a wheel's mark: a soft round dab, added to what is there */
static void
wear_dab (VrRender *r, float x, float z, float amount)
{
    float cx = x * (WEAR / VR_MAP_SIZE), cz = z * (WEAR / VR_MAP_SIZE);
    int x0 = (int) floorf (cx - 1.0f), z0 = (int) floorf (cz - 1.0f);
    for (int j = z0; j <= z0 + 2; j++)
        for (int i = x0; i <= x0 + 2; i++) {
            if (i < 0 || j < 0 || i >= WEAR || j >= WEAR)
                continue;
            float dx = (float) i + 0.5f - cx, dz = (float) j + 0.5f - cz;
            float q = 1.0f - (dx * dx + dz * dz) / 1.1f;
            if (q <= 0.0f)
                continue;
            uint8_t *w = &r->wear[j * WEAR + i];
            *w = (uint8_t) vr_minf (255.0f, (float) *w + q * amount * 255.0f);
            r->wear_z0 = j < r->wear_z0 ? j : r->wear_z0;
            r->wear_z1 = j + 1 > r->wear_z1 ? j + 1 : r->wear_z1;
        }
}

typedef struct {
    uint64_t key;                       /* the tile, then a random order */
    Inst in;
} Tuft;

static int
tuft_cmp (const void *a, const void *b)
{
    uint64_t x = ((const Tuft *) a)->key, y = ((const Tuft *) b)->key;
    return x < y ? -1 : x > y;
}

static void
tuft_add (Tuft **list, size_t *n, size_t *cap, float x, float y, float z, float yaw, float sx, float sy, VrRgb c,
          uint64_t h)
{
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 4096;
        *list = realloc (*list, sizeof (Tuft) * *cap);
    }
    int tx = vr_clampi ((int) (x / TILE), 0, TILES - 1), tz = vr_clampi ((int) (z / TILE), 0, TILES - 1);
    Tuft *t = &(*list)[(*n)++];
    t->key = ((uint64_t) (tz * TILES + tx) << 32) | (h >> 32);
    t->in = (Inst) { { x, y, z }, { yaw, 0, 0 }, { sx, sy, sx }, { c.r, c.g, c.b, 1 }, { 0, 0, 0, 1 } };
}

static int
level_at (const VrMap *map, float x, float z)
{
    return vr_map_level (vr_map_field (map, x, z));
}

/* tufts along the roads' edges, at the terraces' feet and edges and the woods' edges, a few scattered; ferns under
 * the woods; dune grass on the dunes */
static void
build_tufts (VrRender *r, const VrMap *map, const float *road, const float *woods)
{
    enum { S = VR_RASTER };
    Tuft *list = NULL;
    size_t n = 0, cap = 0;
    const float step = 1.6f;
    const int cells = (int) (VR_MAP_SIZE / step);
    uint64_t salt = vr_mix64 (map->seed * 0x2545f4914f6cdd1dull + (uint64_t) map->region + 5);
    VrRgb mul = vr_pal->tuft;
    for (int gz = 0; gz < cells; gz++)
        for (int gx = 0; gx < cells; gx++) {
            uint64_t h = vr_mix64 (salt ^ ((uint64_t) gz << 20 | (uint64_t) gx));
            float x = ((float) gx + (float) (h & 0xffff) / 65536.0f) * step;
            float z = ((float) gz + (float) (h >> 16 & 0xffff) / 65536.0f) * step;
            float roll = (float) (h >> 32 & 0xffff) / 65536.0f, roll2 = (float) (h >> 48) / 65536.0f;
            int ix = vr_clampi ((int) x, 0, S - 1), iz = vr_clampi ((int) z, 0, S - 1);
            VrSurface surf = (VrSurface) map->surface[iz * S + ix];
            if (surf != VR_SURF_MEADOW && surf != VR_SURF_SAND)
                continue;
            float f = vr_map_field (map, x, z);
            int level = vr_map_level (f);
            float ground = vr_map_ground (map, x, z);
            /* not on a ramp, nor on the beach's slope */
            if (f < 1.0f || ground > vr_level_y (level) + 0.02f)
                continue;
            float p = 0.035f;
            float rd = road[iz * S + ix];
            if (rd > 0.5f && rd < 2.8f)
                p += 0.55f;
            /* a terrace's edge near: its foot (a higher one next to it), or its brink */
            bool foot = false, brink = false;
            static const float probe[4][2] = { { 1.6f, 0 }, { -1.6f, 0 }, { 0, 1.6f }, { 0, -1.6f } };
            for (int k = 0; k < 4; k++) {
                int l = level_at (map, x + probe[k][0], z + probe[k][1]);
                foot |= l > level;
                brink |= l < level;
            }
            p += foot ? 0.5f : brink ? 0.22f : 0.0f;
            float w = woods[iz * S + ix];
            if (w > 0.12f && w < 0.6f)
                p += 0.3f;
            if (surf == VR_SURF_SAND)
                p = map->region == VR_REGION_DUNES ? 0.16f : 0.04f;
            if (roll >= p * vr_pal->detail)
                continue;
            VrRgb base = surf == VR_SURF_SAND ? vr_pal->sand : vr_pal->level[vr_clampi (level, 0, VR_LEVELS - 1)];
            float shadev = 0.9f + 0.2f * roll2;
            VrRgb c = { base.r * mul.r * shadev, base.g * mul.g * shadev, base.b * mul.b * shadev };
            if (surf == VR_SURF_SAND)
                c = (VrRgb) { c.r * 0.92f, c.g * 0.95f, c.b * 0.7f };
            float s = 0.75f + 0.6f * roll2;
            tuft_add (&list, &n, &cap, x, ground, z, roll2 * VR_TAU * 7.0f, s, s * (0.85f + 0.4f * roll), c, h);
        }
    /* ferns under the woods: low, wide, dark */
    for (int i = 0; i < map->n_trees; i++) {
        const VrTree *t = &map->trees[i];
        int ix = vr_clampi ((int) t->x, 0, S - 1), iz = vr_clampi ((int) t->z, 0, S - 1);
        if (woods[iz * S + ix] < 0.45f || vr_pal->detail < 0.5f)
            continue;
        for (int k = 0; k < 2; k++) {
            uint64_t h = vr_mix64 (salt ^ (uint64_t) (i * 2 + k + 1) * 0x9e3779b97f4a7c15ull);
            float a = (float) (h & 0xffff) / 65536.0f * VR_TAU, d = t->canopy * (0.9f + 0.8f * (float) (h >> 16 & 0xffff) / 65536.0f);
            float x = t->x + cosf (a) * d, z = t->z + sinf (a) * d;
            int jx = vr_clampi ((int) x, 0, S - 1), jz = vr_clampi ((int) z, 0, S - 1);
            if (map->surface[jz * S + jx] != VR_SURF_MEADOW)
                continue;
            float f = vr_map_field (map, x, z), ground = vr_map_ground (map, x, z);
            if (f < 1.0f || ground > vr_level_y (vr_map_level (f)) + 0.02f)
                continue;
            VrRgb g = vr_pal->canopy[t->shade % 4];
            VrRgb c = { g.r * 0.8f, g.g * 0.86f, g.b * 0.78f };
            tuft_add (&list, &n, &cap, x, ground, z, a * 3.0f, 2.1f, 0.55f, c, h);
        }
    }
    qsort (list, n, sizeof (Tuft), tuft_cmp);
    Inst *inst = malloc (sizeof (Inst) * (n ? n : 1));
    memset (r->tuft_count, 0, sizeof r->tuft_count);
    for (size_t i = 0; i < n; i++) {
        inst[i] = list[i].in;
        int t = (int) (list[i].key >> 32);
        if (r->tuft_count[t] == 0)
            r->tuft_first[t] = (GLint) i;
        r->tuft_count[t]++;
    }
    if (!r->tuft_vao) {
        glGenVertexArrays (1, &r->tuft_vao);
        glGenBuffers (1, &r->tuft_ibo);
    }
    glBindVertexArray (r->tuft_vao);
    glBindBuffer (GL_ARRAY_BUFFER, r->meshes[MESH_TUFT].vbo);
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 3, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, pos));
    glEnableVertexAttribArray (1);
    glVertexAttribPointer (1, 3, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, normal));
    glEnableVertexAttribArray (2);
    glVertexAttribPointer (2, 3, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, ext));
    glEnableVertexAttribArray (3);
    glVertexAttribPointer (3, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, color));
    glEnableVertexAttribArray (4);
    glVertexAttribPointer (4, 1, GL_FLOAT, GL_FALSE, sizeof (VrObjVert), (void *) offsetof (VrObjVert, part));
    glBindBuffer (GL_ARRAY_BUFFER, r->tuft_ibo);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof (Inst) * (n ? n : 1)), inst, GL_STATIC_DRAW);
    for (int loc = 5; loc <= 9; loc++) {
        glEnableVertexAttribArray ((GLuint) loc);
        glVertexAttribDivisor ((GLuint) loc, 1);
    }
    glBindVertexArray (0);
    free (inst);
    free (list);
}

/* the instance attributes of the tufts' buffer, from instance `first` on */
static void
tuft_pointers (GLint first)
{
    const struct {
        int loc, size;
        size_t off;
    } attrs[] = {
        { 5, 3, offsetof (Inst, off) }, { 6, 3, offsetof (Inst, rot) }, { 7, 3, offsetof (Inst, scale) },
        { 8, 4, offsetof (Inst, ca) },  { 9, 4, offsetof (Inst, cb) },
    };
    for (size_t i = 0; i < sizeof attrs / sizeof attrs[0]; i++)
        glVertexAttribPointer ((GLuint) attrs[i].loc, attrs[i].size, GL_FLOAT, GL_FALSE, sizeof (Inst),
                               (void *) (attrs[i].off + (size_t) first * sizeof (Inst)));
}

void
vr_render_set_map (VrRender *r, const VrMap *map)
{
    r->map = map;
    free (r->tree_kind);
    r->tree_kind = malloc ((size_t) (map->n_trees ? map->n_trees : 1));
    for (int i = 0; i < map->n_trees; i++)
        r->tree_kind[i] = (uint8_t) tree_kind_of (map, i);
    float *road = road_distance (map), *woods = woods_density (map);
    build_detail (r, map, road, woods);
    build_tufts (r, map, road, woods);
    free (road);
    free (woods);
    vr_render_clear_marks (r);
    VrVerts v = { 0 };
    vr_mesh_land (map, &v);
    vr_mesh_roads (map, &v);
    vr_mesh_start (map, &v);
    /* each triangle into the tile of its middle */
    size_t n_tri = v.n / 3;
    int *tile_of = malloc (sizeof (int) * (n_tri ? n_tri : 1));
    GLint counts[N_TILES] = { 0 };
    for (int t = 0; t < N_TILES; t++) {
        r->tiles[t].lo[0] = r->tiles[t].lo[1] = r->tiles[t].lo[2] = 1e9f;
        r->tiles[t].hi[0] = r->tiles[t].hi[1] = r->tiles[t].hi[2] = -1e9f;
    }
    for (size_t i = 0; i < n_tri; i++) {
        const VrVert *q = &v.v[i * 3];
        float cx = (q[0].x + q[1].x + q[2].x) / 3.0f, cz = (q[0].z + q[1].z + q[2].z) / 3.0f;
        int tx = (int) floorf (cx / TILE), tz = (int) floorf (cz / TILE);
        bool far = cx < 0 || cz < 0 || tx >= TILES || tz >= TILES;
        /* a triangle larger than a tile (the open sea's) is drawn always */
        for (int k = 0; k < 3 && !far; k++)
            far = vr_absf (q[k].x - cx) > TILE || vr_absf (q[k].z - cz) > TILE;
        int t = far ? N_TILES - 1 : tz * TILES + tx;
        tile_of[i] = t;
        counts[t] += 3;
        for (int k = 0; k < 3; k++) {
            const float p[3] = { q[k].x, q[k].y, q[k].z };
            for (int a = 0; a < 3; a++) {
                r->tiles[t].lo[a] = fminf (r->tiles[t].lo[a], p[a]);
                r->tiles[t].hi[a] = fmaxf (r->tiles[t].hi[a], p[a]);
            }
        }
    }
    GLint at = 0;
    for (int t = 0; t < N_TILES; t++) {
        r->tiles[t].first = at;
        r->tiles[t].count = counts[t];
        at += counts[t];
    }
    VrVert *sorted = malloc (sizeof (VrVert) * (v.n ? v.n : 1));
    GLint fill[N_TILES];
    for (int t = 0; t < N_TILES; t++)
        fill[t] = r->tiles[t].first;
    for (size_t i = 0; i < n_tri; i++) {
        memcpy (&sorted[fill[tile_of[i]]], &v.v[i * 3], sizeof (VrVert) * 3);
        fill[tile_of[i]] += 3;
    }
    if (!r->land_vao)
        glGenVertexArrays (1, &r->land_vao);
    glBindVertexArray (r->land_vao);
    if (r->land_vbo)
        glDeleteBuffers (1, &r->land_vbo);
    r->land_vbo = vr_gl_buffer (GL_ARRAY_BUFFER, sorted, (GLsizeiptr) (sizeof (VrVert) * v.n), GL_STATIC_DRAW);
    r->land_count = (GLsizei) v.n;
    vert_layout ();
    glBindVertexArray (0);
    free (sorted);
    free (tile_of);
    vr_verts_free (&v);

    /* the trees' and houses' shadows never move */
    size_t n = (size_t) map->n_trees + (size_t) map->n_houses;
    Blob *b = malloc (sizeof (Blob) * (n ? n : 1));
    size_t k = 0;
    for (int i = 0; i < map->n_trees; i++) {
        const VrTree *t = &map->trees[i];
        static const float size[VR_N_TREES] = { 1.1f, 0.9f, 0.85f, 1.0f }, off[VR_N_TREES] = { 1.0f, 1.15f, 1.0f, 0.5f };
        VrTreeKind kind = (VrTreeKind) r->tree_kind[i];
        float c = t->canopy * size[kind], o = t->canopy * off[kind];
        b[k++] = (Blob) { { t->x + 0.45f * o, vr_map_ground (map, t->x, t->z) + 0.03f, t->z + 0.42f * o },
                          { c, c, kind == VR_TREE_BUSH ? 0.24f : 0.2f } };
    }
    for (int i = 0; i < map->n_houses; i++) {
        const VrHouse *h = &map->houses[i];
        float s = vr_maxf (h->hw, h->hd) * 1.25f;
        b[k++] = (Blob) { { h->x + 0.5f, vr_map_ground (map, h->x, h->z) + 0.03f, h->z + 0.45f }, { s, s, 0.2f } };
    }
    glBindBuffer (GL_ARRAY_BUFFER, r->blob_static);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof (Blob) * k), b, GL_STATIC_DRAW);
    r->blob_static_count = (GLsizei) k;
    free (b);
}

void
vr_render_set_scale (VrRender *r, float scale)
{
    r->scale = vr_clampf (scale, 0.4f, 1.0f);
}

float
vr_render_get_scale (VrRender *r)
{
    return r->scale;
}

VrMat4
vr_render_view_proj (VrRender *r)
{
    return r->vp;
}

static bool
ensure_targets (VrRender *r, int w, int h)
{
    if (w == r->fb_w && h == r->fb_h && r->msaa_fb)
        return true;
    free_targets (r);
    r->fb_w = w;
    r->fb_h = h;
    glGenFramebuffers (1, &r->msaa_fb);
    glBindFramebuffer (GL_FRAMEBUFFER, r->msaa_fb);
    glGenRenderbuffers (1, &r->msaa_color);
    glBindRenderbuffer (GL_RENDERBUFFER, r->msaa_color);
    glRenderbufferStorageMultisample (GL_RENDERBUFFER, r->samples, GL_RGBA8, w, h);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, r->msaa_color);
    glGenRenderbuffers (1, &r->msaa_depth);
    glBindRenderbuffer (GL_RENDERBUFFER, r->msaa_depth);
    glRenderbufferStorageMultisample (GL_RENDERBUFFER, r->samples, GL_DEPTH_COMPONENT24, w, h);
    glFramebufferRenderbuffer (GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, r->msaa_depth);
    if (glCheckFramebufferStatus (GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        return false;

    glGenTextures (1, &r->res_tex);
    glBindTexture (GL_TEXTURE_2D, r->res_tex);
    glTexStorage2D (GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glGenFramebuffers (1, &r->res_fb);
    glBindFramebuffer (GL_FRAMEBUFFER, r->res_fb);
    glFramebufferTexture2D (GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, r->res_tex, 0);
    return glCheckFramebufferStatus (GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

/* ---- the camera ---- */

static float
wrap (float a)
{
    while (a > VR_PI)
        a -= VR_TAU;
    while (a < -VR_PI)
        a += VR_TAU;
    return a;
}

void
vr_camera_update (VrCamera *cam, const VrFrame *f, int width, int height, float dt)
{
    const VrRace *race = f->race;
    const VrMap *map = race->map;
    const VrPose *p = &f->poses[f->focus];
    const VrCar *car = &race->cars[f->focus];

    /* the way on: towards the next pin along the best way there; before the start, down the grid */
    float want;
    int pin = race->next_pin[f->focus];
    if (race->phase == VR_PHASE_COUNTDOWN) {
        want = map->start_angle;
    } else if (pin < map->n_pins) {
        VrVec2 ahead = vr_routes_ahead (race->routes, pin, p->x, p->z, 26.0f);
        VrVec2 d = vr_v2_sub (ahead, vr_v2 (p->x, p->z));
        if (vr_v2_len (d) < 3.0f)
            d = vr_v2_sub (vr_v2 (map->pins[pin].x, map->pins[pin].z), vr_v2 (p->x, p->z));
        want = vr_v2_len (d) > 0.5f ? atan2f (d.z, d.x) : cam->yaw;
    } else {
        want = vr_car_speed (car) > 2.0f ? atan2f (car->vz, car->vx) : cam->yaw;
    }
    float speed = vr_car_speed (car);
    if (!cam->ready) {
        cam->yaw = want;
        cam->tx = p->x;
        cam->tz = p->z;
        cam->ty = p->y;
        cam->speed = speed;
        cam->ready = true;
    }
    /* slow: most of a second to come round, at most 2 radians a second */
    float turn = wrap (want - cam->yaw) * (1.0f - expf (-dt / 0.8f));
    turn = vr_clampf (turn, -2.0f * dt, 2.0f * dt);
    cam->yaw = wrap (cam->yaw + turn);
    cam->speed += (speed - cam->speed) * (1.0f - expf (-dt / 0.8f));

    bool portrait = height > width;
    float aspect = (float) width / (float) (height > 0 ? height : 1);
    /* close enough to see the cars' make, pulling back with speed */
    cam->span = (portrait ? 27.0f : 33.0f) + cam->speed * 0.6f;
    /* the car low on the screen, more of the way ahead in view */
    float lead = cam->span * (portrait ? 0.36f : 0.1f) * (cam->place == 0.0f ? 1.0f : cam->place);
    (void) aspect;
    VrVec2 fwd = vr_v2 (cosf (cam->yaw), sinf (cam->yaw));
    float k = 1.0f - expf (-dt / 0.12f);
    cam->tx += (p->x + fwd.x * lead - cam->tx) * k;
    cam->tz += (p->z + fwd.z * lead - cam->tz) * k;
    float ground = vr_map_ground (map, cam->tx, cam->tz);
    float ty = vr_maxf (ground, p->y * 0.5f + ground * 0.5f);
    cam->ty += (ty - cam->ty) * (1.0f - expf (-dt / 0.5f));

    /* the whole course in view: its pins and the car, framed the way the screen is turned */
    if (cam->peek > 0.0f) {
        VrVec2 right = vr_v2 (-fwd.z, fwd.x);
        float a0 = 1e9f, a1 = -1e9f, r0 = 1e9f, r1 = -1e9f;
        for (int k = 0; k <= map->n_pins; k++) {
            VrVec2 q = k < map->n_pins ? vr_v2 (map->pins[k].x, map->pins[k].z) : vr_v2 (p->x, p->z);
            float a = vr_v2_dot (q, fwd), r = vr_v2_dot (q, right);
            a0 = vr_minf (a0, a);
            a1 = vr_maxf (a1, a);
            r0 = vr_minf (r0, r);
            r1 = vr_maxf (r1, r);
        }
        float along = (a1 - a0) + 30.0f, across = (r1 - r0) + 30.0f;
        float tall = portrait ? (float) height / (float) width : (float) width / (float) height;
        /* the screen's short side spans `span`; seen at a slant, the ground along the view shows a little longer */
        float span = portrait ? vr_maxf (across, along / (tall * 1.15f)) : vr_maxf (across / tall, along / 1.15f);
        VrVec2 c = vr_v2_add (vr_v2_scale (fwd, (a0 + a1) * 0.5f), vr_v2_scale (right, (r0 + r1) * 0.5f));
        cam->ox = c.x;
        cam->oz = c.z;
        cam->ospan = span;
    }
}

/* ---- drawing ---- */

static void
grow_inst (VrRender *r, size_t n)
{
    if (n <= r->inst_cap)
        return;
    r->inst_cap = n * 2;
    r->inst = realloc (r->inst, sizeof (Inst) * r->inst_cap);
}

static VrRgb
mix_rgb (VrRgb a, VrRgb b, float t)
{
    return (VrRgb) { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
}

static void
set_rgb (float out[4], VrRgb c)
{
    out[0] = c.r;
    out[1] = c.g;
    out[2] = c.b;
    out[3] = 1.0f;
}

static void
draw_mesh (VrRender *r, int mesh, const Inst *inst, size_t n, float outline)
{
    if (n == 0)
        return;
    ObjMesh *o = &r->meshes[mesh];
    glBindVertexArray (o->vao);
    glBindBuffer (GL_ARRAY_BUFFER, o->ibo);
    if (n > o->icap) {
        o->icap = n + n / 2 + 8;
        glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof (Inst) * o->icap), NULL, GL_STREAM_DRAW);
    }
    glBufferSubData (GL_ARRAY_BUFFER, 0, (GLsizeiptr) (sizeof (Inst) * n), inst);
    glCullFace (GL_BACK);
    glUniform1f (r->o_outline, 0.0f);
    glDrawArraysInstanced (GL_TRIANGLES, 0, o->count, (GLsizei) n);
    if (outline > 0.0f) {
        glCullFace (GL_FRONT);
        glUniform1f (r->o_outline, outline);
        glDrawArraysInstanced (GL_TRIANGLES, 0, o->count, (GLsizei) n);
        glCullFace (GL_BACK);
    }
}

/* in view: the point, `margin` units round it, inside the clip box */
static bool
visible (VrMat4 vp, float x, float y, float z, float margin)
{
    float c[4];
    for (int row = 0; row < 4; row++)
        c[row] = vp.m[row] * x + vp.m[4 + row] * y + vp.m[8 + row] * z + vp.m[12 + row];
    float m = margin * 2.2f + c[3] * 0.08f;
    return c[3] > -margin && c[0] >= -c[3] - m && c[0] <= c[3] + m && c[1] >= -c[3] - m && c[1] <= c[3] + m;
}

/* cars: each body on its springs, then all the wheels at once, on the ground, the front ones steering */
static void
draw_cars (VrRender *r, const VrPose *poses, int count, const int *body, const int *colour, const int *pattern,
           float outline)
{
    Inst wheels[8 * 4];
    size_t nw = 0;
    count = count < 8 ? count : 8;
    for (int k = 0; k < count; k++) {
        const VrPose *p = &poses[k];
        VrRgb marker = VR_RGB (vr_car_hex[colour[k] % 6]);
        Inst in = { { p->x, p->y, p->z }, { p->heading, p->pitch, p->roll }, { 1, 1, 1 }, { 0 }, { 0 } };
        set_rgb (in.ca, marker);
        set_rgb (in.cb, VR_INK);
        if (!visible (r->vp, p->x, p->y + 0.8f, p->z, 2.5f))
            continue;
        draw_mesh (r, MESH_CAR0 + (body[k] % 4) * 4 + pattern[k] % 4, &in, 1, outline * 0.8f);
        VrWheelSpec ws;
        vr_car_wheels (body[k], &ws);
        float c = cosf (p->heading), s = sinf (p->heading);
        for (int w = 0; w < 4; w++) {
            bool front = w & 1, left = !(w & 2);
            float lx = front ? ws.front : ws.rear, lz = left ? -ws.z : ws.z;
            Inst *wi = &wheels[nw++];
            /* the hub is on the mesh's +z: turned half round on the left; its roll then runs the other way */
            *wi = (Inst) { { p->x + c * lx - s * lz, p->y + ws.radius, p->z + s * lx + c * lz },
                           { p->heading + (front ? p->steer : 0.0f) + (left ? VR_PI : 0.0f), left ? p->spin : -p->spin, 0 },
                           { ws.radius, ws.radius, ws.half_width * 2.0f }, { 0 }, { 0 } };
            set_rgb (wi->ca, marker);
            set_rgb (wi->cb, VR_INK);
        }
    }
    draw_mesh (r, MESH_WHEEL, wheels, nw, outline * 0.7f);
}

static float
puff_random (VrRender *r)
{
    r->seed = r->seed * 1664525u + 1013904223u;
    return (float) (r->seed >> 8) * (1.0f / 16777216.0f);
}

static const unsigned puff_hex[5] = { 0xf3eee2, 0xe4edcc, 0xf2e2b4, 0x5b6680, 0xeef7fa };

/* the puffs: each car breathes them out at its rear wheels (ink at its exhaust when boosting) as thick as its pose
 * says; they drift back, rise a little, swell and shrink away */
static void
draw_puffs (VrRender *r, const VrFrame *f, float outline)
{
    const VrRace *race = f->race;
    float dt = vr_clampf (f->clock - r->last_clock, 0.0f, 0.1f);
    r->last_clock = f->clock;
    int kept = 0;
    for (int i = 0; i < r->n_puffs; i++) {
        Puff *p = &r->puffs[i];
        p->age += dt;
        if (p->age >= p->life)
            continue;
        float drag = 1.0f - fminf (1.0f, 2.6f * dt);
        p->vx *= drag;
        p->vz *= drag;
        p->vy = p->vy * drag + 0.6f * dt;
        p->x += p->vx * dt;
        p->y += p->vy * dt;
        p->z += p->vz * dt;
        r->puffs[kept++] = *p;
    }
    r->n_puffs = kept;
    for (int k = 0; k < VR_CARS && dt > 0.0f; k++) {
        const VrPose *pose = &f->poses[k];
        if (pose->dust <= 0.01f) {
            r->emit[k] = 0.0f;
            continue;
        }
        bool ink = pose->dust_kind == VR_DUST_INK;
        r->emit[k] += pose->dust * (ink ? 26.0f : 34.0f) * dt;
        VrWheelSpec ws;
        vr_car_wheels (race->body[k], &ws);
        float c = cosf (pose->heading), s = sinf (pose->heading);
        while (r->emit[k] >= 1.0f && r->n_puffs < MAX_PUFFS) {
            r->emit[k] -= 1.0f;
            float lx = ink ? ws.rear - 0.55f : ws.rear, lz = ink ? 0.0f : (puff_random (r) < 0.5f ? -ws.z : ws.z);
            Puff *p = &r->puffs[r->n_puffs++];
            float back = 1.5f + puff_random (r) * 2.0f, side = (puff_random (r) - 0.5f) * 2.4f;
            *p = (Puff) { pose->x + c * lx - s * lz, pose->y + (ink ? 0.45f : 0.18f), pose->z + s * lx + c * lz,
                          -c * back - s * side, 0.6f + puff_random (r) * 0.8f, -s * back + c * side, 0.0f,
                          (ink ? 0.35f : 0.45f) + puff_random (r) * 0.25f,
                          (ink ? 0.13f : 0.17f) + puff_random (r) * 0.08f, pose->dust_kind };
            if (pose->dust_kind == VR_DUST_WATER)
                p->vy += 1.6f;
        }
        if (r->n_puffs >= MAX_PUFFS)
            r->emit[k] = 0.0f;
    }
    if (r->n_puffs == 0)
        return;
    grow_inst (r, (size_t) r->n_puffs);
    size_t n = 0;
    for (int i = 0; i < r->n_puffs; i++) {
        const Puff *p = &r->puffs[i];
        float t = p->age / p->life;
        /* swelling, then shrinking to nothing */
        float size = p->size * (0.6f + 0.9f * t) * (t > 0.6f ? (1.0f - t) / 0.4f : 1.0f);
        if (size < 0.02f)
            continue;
        Inst *in = &r->inst[n++];
        *in = (Inst) { { p->x, p->y, p->z }, { (float) i, 0, 0 }, { size, size, size }, { 0 }, { 0 } };
        set_rgb (in->ca, VR_RGB (puff_hex[p->kind % 5]));
        set_rgb (in->cb, VR_INK);
    }
    draw_mesh (r, MESH_PUFF, r->inst, n, outline * 0.4f);
}

/* a box in view: not wholly beyond any one side of the view */
static bool
box_visible (VrMat4 vp, const float lo[3], const float hi[3])
{
    int out[6] = { 0 };
    for (int i = 0; i < 8; i++) {
        float p[3] = { (i & 1) ? hi[0] : lo[0], (i & 2) ? hi[1] : lo[1], (i & 4) ? hi[2] : lo[2] }, c[4];
        for (int row = 0; row < 4; row++)
            c[row] = vp.m[row] * p[0] + vp.m[4 + row] * p[1] + vp.m[8 + row] * p[2] + vp.m[12 + row];
        out[0] += c[0] < -c[3];
        out[1] += c[0] > c[3];
        out[2] += c[1] < -c[3];
        out[3] += c[1] > c[3];
        out[4] += c[2] < -c[3];
        out[5] += c[2] > c[3];
    }
    for (int k = 0; k < 6; k++)
        if (out[k] == 8)
            return false;
    return true;
}

static void
ink_lines (VrRender *r, const VrRace *race)
{
    r->ink.n = 0;
    for (int k = 0; k < VR_CARS; k++) {
        const VrInk *ink = &race->ink[k];
        VrRgb col = mix_rgb (VR_RGB (vr_car_hex[race->colour[k] % 6]), VR_INK, 0.18f);
        for (int i = 1; i < ink->count; i++) {
            int a = (ink->head - ink->count + i - 1 + VR_INK_POINTS) % VR_INK_POINTS;
            int b = (a + 1) % VR_INK_POINTS;
            if (ink->stroke[a] != ink->stroke[b])
                continue;
            const VrInkPoint *pa = &ink->pts[a], *pb = &ink->pts[b];
            float age_a = (float) (race->step - pa->step) / VR_HZ, age_b = (float) (race->step - pb->step) / VR_HZ;
            if (age_a >= VR_INK_LIFE)
                continue;
            VrVec2 d = vr_v2_sub (vr_v2 (pb->x, pb->z), vr_v2 (pa->x, pa->z));
            float len = vr_v2_len (d);
            if (len < 1e-3f || len > 4.0f)
                continue;
            d = vr_v2_scale (d, 1.0f / len);
            float wa = 0.34f * (1.0f - 0.4f * age_a / VR_INK_LIFE), wb = 0.34f * (1.0f - 0.4f * age_b / VR_INK_LIFE);
            float aa = 0.8f * (1.0f - age_a / VR_INK_LIFE), ab = 0.8f * (1.0f - age_b / VR_INK_LIFE);
            float ya = pa->y + 0.07f, yb = pb->y + 0.07f;
            VrVert q[4] = {
                { pa->x - d.z * wa, ya, pa->z + d.x * wa, { 0 } }, { pa->x + d.z * wa, ya, pa->z - d.x * wa, { 0 } },
                { pb->x + d.z * wb, yb, pb->z - d.x * wb, { 0 } }, { pb->x - d.z * wb, yb, pb->z + d.x * wb, { 0 } },
            };
            float al[4] = { aa, aa, ab, ab };
            static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
            if (r->ink.n + 6 > r->ink.cap) {
                r->ink.cap = r->ink.cap ? r->ink.cap * 2 : 4096;
                r->ink.v = realloc (r->ink.v, sizeof (VrVert) * r->ink.cap);
            }
            for (int j = 0; j < 6; j++) {
                VrVert v = q[idx[j]];
                v.c[0] = (uint8_t) (col.r * 255.0f);
                v.c[1] = (uint8_t) (col.g * 255.0f);
                v.c[2] = (uint8_t) (col.b * 255.0f);
                v.c[3] = (uint8_t) (al[idx[j]] * 255.0f);
                r->ink.v[r->ink.n++] = v;
            }
        }
    }
}

void
vr_render_draw (VrRender *r, const VrFrame *f, const VrCamera *cam, int width, int height, GLuint target)
{
    gint64 t0 = 0;
    if (r->time_passes) {
        glFinish ();
        t0 = g_get_monotonic_time ();
    }
    const VrRace *race = f->race;
    const VrMap *map = race->map;
    int w = (int) lroundf ((float) width * r->scale), h = (int) lroundf ((float) height * r->scale);
    if (w < 16 || h < 16 || !ensure_targets (r, w, h)) {
        glBindFramebuffer (GL_FRAMEBUFFER, target);
        return;
    }

    /* the camera */
    bool portrait = height > width;
    float aspect = (float) width / (float) height;
    float half = tanf (FOV_SHORT * 0.5f);
    float fovy = portrait ? 2.0f * atanf (half / aspect) : FOV_SHORT;
    /* out to the whole course as far as the peek goes */
    float e = vr_smooth (vr_clampf (cam->peek, 0.0f, 1.0f));
    float span = cam->span + (cam->ospan - cam->span) * e;
    float tx = cam->tx + (cam->ox - cam->tx) * e, tz = cam->tz + (cam->oz - cam->tz) * e;
    float dist = span * 0.5f / half;
    VrVec2 fwd = vr_v2 (cosf (cam->yaw), sinf (cam->yaw));
    float eye[3] = { tx - fwd.x * dist * cosf (PITCH), cam->ty + dist * sinf (PITCH), tz - fwd.z * dist * cosf (PITCH) };
    float at[3] = { tx, cam->ty, tz }, up[3] = { 0, 1, 0 };
    VrMat4 proj = vr_mat4_perspective (fovy, aspect, dist * 0.25f, dist * 4.5f);
    r->vp = vr_mat4_mul (proj, vr_mat4_look_at (eye, at, up));
    float haze[2] = { dist * 1.25f, dist * 3.2f };
    VrRgb paper = vr_pal->paper;

    glBindFramebuffer (GL_FRAMEBUFFER, r->msaa_fb);
    glViewport (0, 0, w, h);
    VrRgb sea = vr_pal->sea_deep;
    glClearColor (sea.r * 0.5f + paper.r * 0.5f, sea.g * 0.5f + paper.g * 0.5f, sea.b * 0.5f + paper.b * 0.5f, 1.0f);
    glClearDepthf (1.0f);
    glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable (GL_DEPTH_TEST);
    glDepthFunc (GL_LEQUAL);
    glDepthMask (GL_TRUE);
    glDisable (GL_BLEND);
    glDisable (GL_CULL_FACE);
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, r->grain);

    /* the wheels' marks where they slid, the rings where they went through water */
    float dt = vr_clampf (f->clock - r->last_t, 0.0f, 0.1f);
    r->last_t = f->clock;
    for (int k = 0; k < VR_CARS && dt > 0.0f && r->wear; k++) {
        const VrPose *p = &f->poses[k];
        float speed = sqrtf ((p->x - r->last_x[k]) * (p->x - r->last_x[k]) + (p->z - r->last_z[k]) * (p->z - r->last_z[k])) / dt;
        r->last_x[k] = p->x;
        r->last_z[k] = p->z;
        float ground = vr_map_ground (map, p->x, p->z);
        bool down = p->y < ground + 0.25f;
        VrWheelSpec ws;
        vr_car_wheels (race->body[k], &ws);
        float c = cosf (p->heading), s = sinf (p->heading);
        if (down && p->dust > 0.15f && p->dust_kind != VR_DUST_WATER && p->dust_kind != VR_DUST_INK) {
            for (int side = -1; side <= 1; side += 2) {
                float lx = ws.rear, lz = (float) side * ws.z;
                wear_dab (r, p->x + c * lx - s * lz, p->z + s * lx + c * lz, 0.08f + 0.2f * p->dust);
            }
        }
        if (down && speed > 2.0f && speed < 80.0f && vr_map_field (map, p->x, p->z) < VR_WATER_F) {
            r->ripple_due[k] -= dt;
            if (r->ripple_due[k] <= 0.0f) {
                r->ripple_due[k] = 0.16f;
                float *rp = r->ripple[r->ripple_next];
                r->ripple_next = (r->ripple_next + 1) % N_RIPPLES;
                rp[0] = p->x + c * ws.rear;
                rp[1] = p->z + s * ws.rear;
                rp[2] = f->clock;
                rp[3] = vr_clampf (speed / 20.0f, 0.3f, 1.0f);
            }
        }
    }
    for (int i = 0; i < N_RIPPLES; i++)
        if (r->ripple[i][3] > 0.0f && f->clock - r->ripple[i][2] > 2.0f)
            r->ripple[i][3] = 0.0f;
    if (r->wear && r->wear_z1 > r->wear_z0) {
        glBindTexture (GL_TEXTURE_2D, r->wear_tex);
        glPixelStorei (GL_UNPACK_ALIGNMENT, 1);
        glTexSubImage2D (GL_TEXTURE_2D, 0, 0, r->wear_z0, WEAR, r->wear_z1 - r->wear_z0, GL_RED, GL_UNSIGNED_BYTE,
                         r->wear + (size_t) r->wear_z0 * WEAR);
        glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
        r->wear_z0 = WEAR;
        r->wear_z1 = 0;
    }
    glActiveTexture (GL_TEXTURE1);
    glBindTexture (GL_TEXTURE_2D, r->detail_tex);
    glActiveTexture (GL_TEXTURE2);
    glBindTexture (GL_TEXTURE_2D, r->wear_tex);
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, r->grain);

    /* the land, roads and ramps */
    glUseProgram (r->world);
    glUniformMatrix4fv (r->w_vp, 1, GL_FALSE, r->vp.m);
    glUniform1i (r->w_grain, 0);
    glUniform1i (r->w_detail, 1);
    glUniform1i (r->w_wear, 2);
    glUniform1f (r->w_time, f->clock);
    glUniform3f (r->w_sea_shallow, vr_pal->sea_shallow.r, vr_pal->sea_shallow.g, vr_pal->sea_shallow.b);
    glUniform3f (r->w_sea, vr_pal->sea.r, vr_pal->sea.g, vr_pal->sea.b);
    glUniform3f (r->w_sea_deep, vr_pal->sea_deep.r, vr_pal->sea_deep.g, vr_pal->sea_deep.b);
    glUniform3f (r->w_foam, vr_pal->foam.r, vr_pal->foam.g, vr_pal->foam.b);
    glUniform3f (r->w_dirt, vr_pal->dirt.r, vr_pal->dirt.g, vr_pal->dirt.b);
    glUniform3fv (r->w_flower, 3, &vr_pal->flower[0].r);
    glUniform2f (r->w_amount, vr_pal->detail, vr_pal->flowers);
    /* the live ones first: the water's loop stops at their count */
    float live[N_RIPPLES][4];
    int n_live = 0;
    for (int i = 0; i < N_RIPPLES; i++)
        if (r->ripple[i][3] > 0.0f && f->clock - r->ripple[i][2] < 1.8f)
            memcpy (live[n_live++], r->ripple[i], sizeof live[0]);
    if (n_live)
        glUniform4fv (r->w_ripple, n_live, &live[0][0]);
    glUniform1i (r->w_ripples, n_live);
    glUniform3f (r->w_paper, paper.r, paper.g, paper.b);
    glUniform3fv (r->w_eye, 1, eye);
    glUniform2fv (r->w_haze, 1, haze);
    glUniform1f (r->w_ink, 0.0f);
    glBindVertexArray (r->land_vao);
    /* the tiles in view, neighbours in one draw */
    GLint run_first = -1;
    GLsizei run_count = 0;
    for (int t = 0; t < N_TILES; t++) {
        const Tile *tile = &r->tiles[t];
        bool show = tile->count > 0 && box_visible (r->vp, tile->lo, tile->hi);
        if (show && run_first >= 0 && run_first + run_count == tile->first) {
            run_count += tile->count;
            continue;
        }
        if (run_first >= 0 && run_count)
            glDrawArrays (GL_TRIANGLES, run_first, run_count);
        run_first = show ? tile->first : -1;
        run_count = show ? tile->count : 0;
    }
    if (run_first >= 0 && run_count)
        glDrawArrays (GL_TRIANGLES, run_first, run_count);

    /* the ink lines, over the ground */
    glEnable (GL_BLEND);
    glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask (GL_FALSE);
    glEnable (GL_POLYGON_OFFSET_FILL);
    glPolygonOffset (-1.0f, -2.0f);
    ink_lines (r, race);
    if (r->ink.n) {
        glUniform1f (r->w_ink, 1.0f);
        glBindVertexArray (r->ink_vao);
        glBindBuffer (GL_ARRAY_BUFFER, r->ink_vbo);
        if (r->ink.n > r->ink_cap) {
            r->ink_cap = r->ink.cap;
            glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof (VrVert) * r->ink_cap), NULL, GL_STREAM_DRAW);
        }
        glBufferSubData (GL_ARRAY_BUFFER, 0, (GLsizeiptr) (sizeof (VrVert) * r->ink.n), r->ink.v);
        glDrawArrays (GL_TRIANGLES, 0, (GLsizei) r->ink.n);
    }

    /* soft shadows */
    VrRgb ink = vr_pal->ink, shadow = vr_pal->shadow;
    glUseProgram (r->blob);
    glUniformMatrix4fv (r->b_vp, 1, GL_FALSE, r->vp.m);
    glUniform3f (r->b_ink, shadow.r, shadow.g, shadow.b);
    glBindVertexArray (r->blob_vao);
    glBindBuffer (GL_ARRAY_BUFFER, r->blob_quad);
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    for (int pass = 0; pass < 2; pass++) {
        Blob dyn[VR_CARS];
        GLsizei n = r->blob_static_count;
        if (pass == 1) {
            for (int k = 0; k < VR_CARS; k++) {
                const VrPose *p = &f->poses[k];
                float g = vr_map_ground (map, p->x, p->z);
                float lift = vr_clampf ((p->y - g) / 4.0f, 0.0f, 0.7f);
                dyn[k] = (Blob) { { p->x + 0.3f, g + 0.04f, p->z + 0.3f },
                                  { 1.7f * (1.0f - lift * 0.3f), 1.7f * (1.0f - lift * 0.3f), 0.42f * (1.0f - lift) } };
            }
            glBindBuffer (GL_ARRAY_BUFFER, r->blob_dyn);
            glBufferData (GL_ARRAY_BUFFER, sizeof dyn, dyn, GL_STREAM_DRAW);
            n = VR_CARS;
        } else {
            glBindBuffer (GL_ARRAY_BUFFER, r->blob_static);
        }
        glEnableVertexAttribArray (1);
        glVertexAttribPointer (1, 3, GL_FLOAT, GL_FALSE, sizeof (Blob), (void *) offsetof (Blob, c));
        glVertexAttribDivisor (1, 1);
        glEnableVertexAttribArray (2);
        glVertexAttribPointer (2, 3, GL_FLOAT, GL_FALSE, sizeof (Blob), (void *) offsetof (Blob, size));
        glVertexAttribDivisor (2, 1);
        if (n)
            glDrawArraysInstanced (GL_TRIANGLE_STRIP, 0, 4, n);
    }
    glDisable (GL_POLYGON_OFFSET_FILL);

    /* the things on the map */
    glUseProgram (r->object);
    glUniformMatrix4fv (r->o_vp, 1, GL_FALSE, r->vp.m);
    glUniform3fv (r->o_light, 1, LIGHT);
    glUniform3f (r->o_ink, ink.r, ink.g, ink.b);
    glUniform1i (r->o_grain, 0);
    glUniform3f (r->o_paper, paper.r, paper.g, paper.b);
    glUniform3fv (r->o_eye, 1, eye);
    glUniform2fv (r->o_haze, 1, haze);
    glUniform1f (r->o_time, f->clock);
    glUniform1f (r->o_sway, 0.0f);
    float outline = 0.0021f * dist;

    /* the next pin's ring, on the ground */
    int next = race->next_pin[f->focus];
    grow_inst (r, (size_t) map->n_trees + (size_t) map->n_houses + 64);
    if (next < map->n_pins) {
        const VrPin *p = &map->pins[next];
        Inst *in = &r->inst[0];
        *in = (Inst) { { p->x, vr_map_ground (map, p->x, p->z) + 0.1f, p->z }, { f->clock * 0.25f, 0, 0 },
                       { VR_PIN_RADIUS, 1, VR_PIN_RADIUS }, { 0 }, { 0 } };
        set_rgb (in->ca, VR_PIN_NEXT);
        set_rgb (in->cb, VR_PIN_NEXT);
        draw_mesh (r, MESH_RING, in, 1, 0.0f);
    }
    glDisable (GL_BLEND);
    glDepthMask (GL_TRUE);
    glEnable (GL_CULL_FACE);

    /* trees, a kind at a time, swaying a little; each its own shade of its kind's green */
    size_t n = 0;
    glUniform1f (r->o_sway, 0.022f);
    for (int kind = 0; kind < VR_N_TREES; kind++) {
        static const float tint[VR_N_TREES][3] = {
            { 1.0f, 1.0f, 1.0f }, { 0.8f, 0.9f, 0.9f }, { 1.1f, 1.08f, 0.9f }, { 0.96f, 1.02f, 0.92f },
        };
        n = 0;
        for (int i = 0; i < map->n_trees; i++) {
            if (r->tree_kind[i] != kind)
                continue;
            const VrTree *t = &map->trees[i];
            float g = vr_map_ground (map, t->x, t->z);
            if (!visible (r->vp, t->x, g + 1.5f, t->z, t->canopy + 2.0f))
                continue;
            Inst *in = &r->inst[n++];
            float s = t->canopy, hgt = t->height / 2.42f;
            float var = 0.93f + 0.14f * (float) ((vr_mix64 ((uint64_t) i + 991u) >> 40) & 255) / 255.0f;
            if (kind == VR_TREE_CONIFER) {
                s *= 0.9f;
                hgt *= 1.15f;
            } else if (kind == VR_TREE_BIRCH) {
                s *= 0.8f;
                hgt *= 1.05f;
            } else if (kind == VR_TREE_BUSH) {
                hgt = 0.85f + 0.3f * (var - 0.93f) / 0.14f;
            }
            *in = (Inst) { { t->x, g, t->z }, { (float) (i % 7), 0, 0 }, { s, hgt, s }, { 0 }, { 0 } };
            VrRgb green = vr_pal->canopy[t->shade % 4];
            VrRgb c = { vr_minf (1.0f, green.r * tint[kind][0] * var), vr_minf (1.0f, green.g * tint[kind][1] * var),
                        vr_minf (1.0f, green.b * tint[kind][2] * var) };
            set_rgb (in->ca, c);
            set_rgb (in->cb, vr_pal->trunk);
        }
        draw_mesh (r, MESH_TREE + kind, r->inst, n, outline);
    }

    /* the grass tufts and ferns: the tiles in view, fewer when the scene is drawn small or seen from far */
    if (r->tuft_vao) {
        glUniform1f (r->o_sway, 0.16f);
        glUniform1f (r->o_outline, 0.0f);
        glCullFace (GL_BACK);
        glBindVertexArray (r->tuft_vao);
        glBindBuffer (GL_ARRAY_BUFFER, r->tuft_ibo);
        float share = vr_clampf (r->scale * 1.15f, 0.35f, 1.0f) * vr_clampf (48.0f / span, 0.15f, 1.0f);
        for (int t = 0; t < TILES * TILES; t++) {
            if (r->tuft_count[t] == 0 || !box_visible (r->vp, r->tiles[t].lo, r->tiles[t].hi))
                continue;
            GLsizei count = (GLsizei) ceilf ((float) r->tuft_count[t] * share);
            tuft_pointers (r->tuft_first[t]);
            glDrawArraysInstanced (GL_TRIANGLES, 0, r->meshes[MESH_TUFT].count, count);
        }
    }
    glUniform1f (r->o_sway, 0.0f);

    /* houses */
    n = 0;
    for (int i = 0; i < map->n_houses; i++) {
        const VrHouse *hs = &map->houses[i];
        float g = vr_map_ground (map, hs->x, hs->z);
        if (!visible (r->vp, hs->x, g + 1.5f, hs->z, hs->hw + 2.0f))
            continue;
        Inst *in = &r->inst[n++];
        *in = (Inst) { { hs->x, g, hs->z }, { hs->angle, 0, 0 }, { hs->hw, hs->wall, hs->hd }, { 0 }, { 0 } };
        set_rgb (in->ca, vr_pal->wall[i % 3]);
        set_rgb (in->cb, vr_pal->roof[hs->roof_colour % 4]);
    }
    draw_mesh (r, MESH_HOUSE, r->inst, n, outline);

    /* pins: the next one red and big, the later ones ink, the ones passed grey; the last a flag */
    n = 0;
    size_t nf = 0;
    Inst flags[2];
    for (int k = 1; k < map->n_pins; k++) {
        const VrPin *p = &map->pins[k];
        float g = vr_map_ground (map, p->x, p->z);
        bool last = k == map->n_pins - 1;
        VrRgb c = k < next ? VR_PIN_DONE : k == next ? VR_PIN_NEXT : VR_PIN_LATER;
        float s = k == next ? 1.25f : 0.95f;
        Inst in = { { p->x, g, p->z }, { 0, 0, 0 }, { s, s, s }, { 0 }, { 0 } };
        if (last) {
            in.rot[0] = cam->yaw + VR_PI * 0.5f;
            set_rgb (in.ca, k < next ? VR_PIN_DONE : VR_PIN_FINISH);
            set_rgb (in.cb, c);
            if (nf < 2)
                flags[nf++] = in;
        } else {
            set_rgb (in.ca, c);
            set_rgb (in.cb, c);
            r->inst[n++] = in;
        }
    }
    draw_mesh (r, MESH_PIN, r->inst, n, outline);
    draw_mesh (r, MESH_FLAG, flags, nf, outline);

    draw_cars (r, f->poses, VR_CARS, race->body, race->colour, race->pattern, outline);
    draw_puffs (r, f, outline);
    glDisable (GL_CULL_FACE);
    glBindVertexArray (0);

    /* onto the screen */
    gint64 t1 = 0;
    if (r->time_passes) {
        glFinish ();
        t1 = g_get_monotonic_time ();
        r->scene_ms = (t1 - t0) / 1000.0;
    }
    glBindFramebuffer (GL_READ_FRAMEBUFFER, r->msaa_fb);
    if (w == width && h == height) {
        glBindFramebuffer (GL_DRAW_FRAMEBUFFER, target);
        glBlitFramebuffer (0, 0, w, h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    } else {
        glBindFramebuffer (GL_DRAW_FRAMEBUFFER, r->res_fb);
        glBlitFramebuffer (0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer (GL_READ_FRAMEBUFFER, r->res_fb);
        glBindFramebuffer (GL_DRAW_FRAMEBUFFER, target);
        glBlitFramebuffer (0, 0, w, h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    glBindFramebuffer (GL_FRAMEBUFFER, target);
    glViewport (0, 0, width, height);
    glDisable (GL_DEPTH_TEST);
    if (r->time_passes) {
        glFinish ();
        r->onto_ms = (g_get_monotonic_time () - t1) / 1000.0;
    }
}

void
vr_render_time_passes (VrRender *r, bool on)
{
    r->time_passes = on;
}

void
vr_render_pass_times (const VrRender *r, double *scene_ms, double *onto_ms)
{
    *scene_ms = r->scene_ms;
    *onto_ms = r->onto_ms;
}

/* ---- the showroom: cars on bare paper, for the garage ---- */

void
vr_render_draw_showroom (VrRender *r, const VrShowroom *sh, int width, int height, GLuint target)
{
    int w = (int) lroundf ((float) width * r->scale), h = (int) lroundf ((float) height * r->scale);
    if (w < 16 || h < 16 || !ensure_targets (r, w, h)) {
        glBindFramebuffer (GL_FRAMEBUFFER, target);
        return;
    }
    bool portrait = height > width;
    float aspect = (float) width / (float) height;
    float half = tanf (FOV_SHORT * 0.5f);
    float fovy = portrait ? 2.0f * atanf (half / aspect) : FOV_SHORT;
    float dist = sh->span * 0.5f / half;
    float eye[3] = { sh->tx - cosf (sh->yaw) * dist * cosf (sh->pitch), dist * sinf (sh->pitch) + 0.5f,
                     sh->tz - sinf (sh->yaw) * dist * cosf (sh->pitch) };
    float at[3] = { sh->tx, 0.5f, sh->tz }, up[3] = { 0, 1, 0 };
    VrMat4 proj = vr_mat4_perspective (fovy, aspect, dist * 0.2f, dist * 4.0f);
    r->vp = vr_mat4_mul (proj, vr_mat4_look_at (eye, at, up));
    float haze[2] = { dist * 3.0f, dist * 6.0f };
    VrRgb paper = vr_pal->paper, ink = vr_pal->ink, shadow = vr_pal->shadow;

    glBindFramebuffer (GL_FRAMEBUFFER, r->msaa_fb);
    glViewport (0, 0, w, h);
    glClearColor (paper.r, paper.g, paper.b, 1.0f);
    glClearDepthf (1.0f);
    glClear (GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable (GL_DEPTH_TEST);
    glDepthFunc (GL_LEQUAL);
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, r->grain);

    /* their shadows */
    glEnable (GL_BLEND);
    glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask (GL_FALSE);
    glUseProgram (r->blob);
    glUniformMatrix4fv (r->b_vp, 1, GL_FALSE, r->vp.m);
    glUniform3f (r->b_ink, shadow.r, shadow.g, shadow.b);
    glBindVertexArray (r->blob_vao);
    glBindBuffer (GL_ARRAY_BUFFER, r->blob_quad);
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
    Blob blobs[8];
    int n = sh->n < 8 ? sh->n : 8;
    for (int k = 0; k < n; k++)
        blobs[k] = (Blob) { { sh->poses[k].x + 0.25f, 0.02f, sh->poses[k].z + 0.25f }, { 1.75f, 1.75f, 0.4f } };
    glBindBuffer (GL_ARRAY_BUFFER, r->blob_dyn);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof (Blob) * (size_t) n), blobs, GL_STREAM_DRAW);
    glEnableVertexAttribArray (1);
    glVertexAttribPointer (1, 3, GL_FLOAT, GL_FALSE, sizeof (Blob), (void *) offsetof (Blob, c));
    glVertexAttribDivisor (1, 1);
    glEnableVertexAttribArray (2);
    glVertexAttribPointer (2, 3, GL_FLOAT, GL_FALSE, sizeof (Blob), (void *) offsetof (Blob, size));
    glVertexAttribDivisor (2, 1);
    if (n)
        glDrawArraysInstanced (GL_TRIANGLE_STRIP, 0, 4, n);
    glDisable (GL_BLEND);
    glDepthMask (GL_TRUE);

    glUseProgram (r->object);
    glUniformMatrix4fv (r->o_vp, 1, GL_FALSE, r->vp.m);
    glUniform3fv (r->o_light, 1, LIGHT);
    glUniform3f (r->o_ink, ink.r, ink.g, ink.b);
    glUniform1i (r->o_grain, 0);
    glUniform3f (r->o_paper, paper.r, paper.g, paper.b);
    glUniform3fv (r->o_eye, 1, eye);
    glUniform2fv (r->o_haze, 1, haze);
    glUniform1f (r->o_sway, 0.0f);
    glEnable (GL_CULL_FACE);
    draw_cars (r, sh->poses, n, sh->body, sh->colour, sh->pattern, 0.0021f * dist);
    glDisable (GL_CULL_FACE);
    glBindVertexArray (0);

    glBindFramebuffer (GL_READ_FRAMEBUFFER, r->msaa_fb);
    if (w == width && h == height) {
        glBindFramebuffer (GL_DRAW_FRAMEBUFFER, target);
        glBlitFramebuffer (0, 0, w, h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    } else {
        glBindFramebuffer (GL_DRAW_FRAMEBUFFER, r->res_fb);
        glBlitFramebuffer (0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer (GL_READ_FRAMEBUFFER, r->res_fb);
        glBindFramebuffer (GL_DRAW_FRAMEBUFFER, target);
        glBlitFramebuffer (0, 0, w, h, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    glBindFramebuffer (GL_FRAMEBUFFER, target);
    glViewport (0, 0, width, height);
    glDisable (GL_DEPTH_TEST);
}
