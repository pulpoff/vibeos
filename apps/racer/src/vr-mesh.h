/* vr-mesh: the geometry of a map and of the things on it, built on the CPU once (vr-render.c uploads it).
 *
 * The land is cut from the map's field by marching triangles on the very halves of cells the physics uses
 * (vr-map.h), so an edge drawn is an edge met: each terrace's top at its height, a wall down to the one below with
 * an inked line along its top, the beach sloping into the water, sand patches cut out the same way, and the water
 * hatched with two coastlines. Cells wholly on one terrace are merged into long quads. Roads are ribbons with dashed
 * edges; ramps are paper wedges. Trees, houses, pins and cars are small meshes drawn per instance. */
#pragma once

#include "vr-map.h"

#include <stddef.h>
#include <stdint.h>

/* the static vertex: a position and a colour whose alpha is the material (world.vert) */
typedef struct {
    float x, y, z;
    uint8_t c[4];
} VrVert;

typedef struct {
    VrVert *v;
    size_t n, cap;
} VrVerts;

#define VR_MAT_LAND 255
#define VR_MAT_WATER 1
#define VR_MAT_INK 2
#define VR_MAT_RAMP 3

/* the per-instance mesh's vertex (object.vert) */
typedef struct {
    float pos[3];
    float normal[3];
    float ext[3];
    uint8_t color[4];
    float part;
} VrObjVert;

typedef struct {
    VrObjVert *v;
    size_t n, cap;
} VrObjMesh;

void vr_verts_free  (VrVerts *v);
void vr_obj_free    (VrObjMesh *m);

/* the land and water of a map, and its roads and ramps */
void vr_mesh_land   (const VrMap *map, VrVerts *out);
void vr_mesh_roads  (const VrMap *map, VrVerts *out);
/* the start line across the road */
void vr_mesh_start  (const VrMap *map, VrVerts *out);

/* the meshes drawn per instance, each about its own origin */
void vr_mesh_tree   (VrObjMesh *out);                  /* canopy radius 1, 2.4 tall: part 1 the crown */
void vr_mesh_house  (VrObjMesh *out);                  /* ±1 × 1 × ±1 walls (part 1), roof (part 2) */
void vr_mesh_pin    (VrObjMesh *out, bool finish);     /* head (part 1) 4.6 up, a pennant for the finish */
void vr_mesh_ring   (VrObjMesh *out);                  /* a dashed ring of radius 1 on the ground (part 1) */
/* a car without its wheels: the marker's colour (part 1, and part 3 a shade darker) with its pattern (part 2) on the
 * bonnet, the roof or a wing and both sides; lamps, glass, bumpers, a driver where the car is open. Length along +x,
 * right along +z, the wheels' bottoms on y = 0 */
void vr_mesh_car    (VrObjMesh *out, int body, int pattern);
/* where a body's wheels go */
typedef struct {
    float front, rear;                  /* the axles' x */
    float z;                            /* the wheels' middles, either side */
    float radius, half_width;
} VrWheelSpec;
void vr_car_wheels  (int body, VrWheelSpec *spec);
/* a wheel of radius 1 and half width 0.5 about the z axis, its hub (part 1, the car's colour) on the +z side */
void vr_mesh_wheel  (VrObjMesh *out);
/* a puff of dust, spray or ink, radius 1 (part 1) */
void vr_mesh_puff   (VrObjMesh *out);
