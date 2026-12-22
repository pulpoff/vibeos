/* vr-map: the paper map a race is run on, made from a seed (vr-mapgen.c), and what the car asks of it.
 *
 * The land is a smooth field f over a square of VR_MAP_SIZE units (about metres: a car is 2.6 long). Where f is
 * at least k (k = 1 .. VR_LEVELS - 1) the land is terrace k, a flat slab VR_STEP high per level with a vertical,
 * inked edge: the contour line. Under 1 it is the shore at height 0, under VR_WATER_F water over it, and under
 * VR_DEEP_F the water is too deep to drive: a wall. f is linear on each half of a grid cell (the cell split along its
 * diagonal), so the contours the renderer draws and the edges the car meets are the very same lines.
 *
 * Roads join a handful of villages (houses along them) and climb a terrace on a ramp: a straight paper wedge from the
 * lower terrace to the upper, its top flat for a few units more. A few ramps stand alone, off the roads: shortcuts.
 * Trees stand in woods and alone. Pins are the course: pins[0] is the start line, pins[1 .. n_pins - 1] are
 * collected in order, the last one is the finish.
 *
 * Nothing here draws or allocates after vr_map_new (), and every query is a pure function of the map: a race reads
 * it from the simulation as the renderer does. */
#pragma once

#include "vr-math.h"

#include <stdbool.h>
#include <stdint.h>

#define VR_MAP_N 192                    /* grid cells a side */
#define VR_CELL 2.0f                    /* units a cell */
#define VR_MAP_SIZE (VR_MAP_N * VR_CELL)
#define VR_LEVELS 6                     /* the shore (0) and five terraces */
#define VR_STEP 1.25f                   /* a terrace's height */
#define VR_WATER_F 0.72f                /* water where the field is under this */
#define VR_DEEP_F 0.40f                 /* and too deep to drive under this */
#define VR_WATER_Y 0.16f                /* the water's surface, over the shore at 0 */
#define VR_RASTER 384                   /* the surface raster: one unit a texel */
#define VR_ROAD_HALF 3.25f              /* half a road's width */
#define VR_STEP_UP 0.5f                 /* the most a car climbs in one go: more is a wall */
#define VR_MAX_PINS 12
#define VR_GRID_SLOTS 6                 /* places on the start grid */

/* the kinds of land a map is made in: the open country of quick races, the map of the day and most codes, and the
 * Atlas's five regions, each the same generator with its own weights (vr-mapgen.c) */
typedef enum {
    VR_REGION_OPEN,
    VR_REGION_MEADOW,                   /* Meadow Hills: gentle, green, long roads */
    VR_REGION_DELTA,                    /* River Delta: low land cut by shallow channels */
    VR_REGION_DUNES,                    /* Dune Coast: the sea along one side, sand everywhere */
    VR_REGION_LAKES,                    /* Lake Country: lakes inland, deep woods */
    VR_REGION_HIGHLAND,                 /* Highland Steps: many terraces, steep, ramps */
    VR_N_REGIONS
} VrRegion;

typedef enum {
    VR_SURF_ROAD,
    VR_SURF_MEADOW,
    VR_SURF_SAND,
    VR_SURF_SHALLOW,
    VR_SURF_DEEP,
    VR_N_SURFACES
} VrSurface;

typedef struct {
    int n;
    VrVec2 *pts;                        /* the centre line, a point every VR_ROAD_SPACING units */
} VrRoad;
#define VR_ROAD_SPACING 1.5f

typedef struct {
    VrVec2 low, high;                   /* the middle of its low end and of its top end (on the contour) */
    VrVec2 dir;                         /* from low to high, unit */
    float len;                          /* low to high */
    float flat;                         /* the top goes on this much past `high`, level */
    float half_w;
    float y0, y1;                       /* the heights of the low and the high end */
    bool on_road;
} VrRamp;

typedef struct {
    float x, z;
    float r;                            /* the trunk's circle a car meets */
    float canopy;                       /* the crown's radius */
    float height;
    uint8_t shade;                      /* which green */
} VrTree;

typedef struct {
    float x, z, angle;                  /* the middle; angle of its long side */
    float hw, hd;                       /* half its width (along `angle`) and depth */
    float wall, roof;                   /* heights of the eaves and the ridge */
    uint8_t roof_colour;
} VrHouse;

typedef struct {
    float x, z;
} VrPin;

/* the obstacles near a point: index i < n_trees is a tree, the rest houses */
#define VR_BUCKET 16.0f
#define VR_BUCKETS ((int) (VR_MAP_SIZE / VR_BUCKET))

typedef struct {
    uint64_t seed;
    VrRegion region;
    float field[(VR_MAP_N + 1) * (VR_MAP_N + 1)];       /* at the cells' corners */
    uint8_t surface[VR_RASTER * VR_RASTER];             /* VrSurface, at each unit square's middle */
    uint8_t road_id[VR_RASTER * VR_RASTER];             /* 0 none, road + 1, 255 two roads meet */
    float sand[(VR_MAP_N + 1) * (VR_MAP_N + 1)];        /* over 0.5: a sand patch (meadow otherwise) */

    int n_roads;
    VrRoad roads[16];
    int n_ramps;
    VrRamp ramps[96];
    int n_trees;
    VrTree *trees;
    int n_houses;
    VrHouse *houses;

    int n_pins;                         /* the start line included */
    VrPin pins[VR_MAX_PINS];
    float start_angle;                  /* the way the grid faces */
    VrVec2 grid[VR_GRID_SLOTS];         /* the start grid, pole position first */

    int n_villages;
    VrVec2 villages[8];

    /* obstacles by bucket */
    int *bucket_start;                  /* VR_BUCKETS² + 1 offsets into bucket_items */
    int *bucket_items;
    /* the ramps over each cell (ramp + 1; 0 none), at most two a cell */
    uint8_t ramp_cell[VR_MAP_N * VR_MAP_N][2];
} VrMap;

/* a map from a seed (vr-mapgen.c), in the open country or a region; never fails */
VrMap     *vr_map_new          (uint64_t seed);
VrMap     *vr_map_new_in       (uint64_t seed, VrRegion region);
void       vr_map_free         (VrMap *map);
/* a hash of everything the generator made, for the tests: the same seed gives the same hash on every device */
uint64_t   vr_map_hash         (const VrMap *map);

/* the height of the land for a field value: the shore rises from the water's edge to the first terrace as a beach,
 * with no edge; above it the terraces are flat */
float      vr_land_y           (float f);
/* the field at a point (outside the map: deep sea) */
float      vr_map_field        (const VrMap *map, float x, float z);
/* the terrace a field value is on, and its height */
int        vr_map_level        (float f);
static inline float vr_level_y (int level) { return (float) level * VR_STEP; }
/* the ground's height: the terrace, or a ramp where one is higher */
float      vr_map_ground       (const VrMap *map, float x, float z);
/* the surface under a point */
VrSurface  vr_map_surface      (const VrMap *map, float x, float z);
/* the field's gradient (uphill), from the corners of the cell around the point */
VrVec2     vr_map_gradient     (const VrMap *map, float x, float z);
/* the ramp's height at a point, or -1 off it */
float      vr_ramp_y           (const VrRamp *ramp, float x, float z);

/* the obstacles whose bucket is next to (x, z): calls fn for each index (see above) until it returns false */
typedef bool (*VrObstacleFn) (const VrMap *map, int index, void *user);
void       vr_map_obstacles_near (const VrMap *map, float x, float z, VrObstacleFn fn, void *user);
/* pushes the circle (x, z, r) out of an obstacle: true with the push and the outward normal if they overlap */
bool       vr_map_obstacle_push (const VrMap *map, int index, float x, float z, float r, VrVec2 *push, VrVec2 *normal);

/* the nearest point on any road, and the road's direction there (either way along it) */
VrVec2     vr_map_nearest_road (const VrMap *map, float x, float z, VrVec2 *dir);
