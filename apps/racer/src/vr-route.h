/* vr-route: ways across the map's grid of cells.
 *
 * VrSearch is a plain A* and Dijkstra over a W×H grid of nodes with eight neighbours, its edges' costs given by a
 * callback in whole numbers (so ties, and so the paths, are the same everywhere). The map generator lays its roads
 * with it; VrRoutes is the race's graph on top of the map: where a car can go (not into deep water, a tree or a
 * house, never up a terrace's edge but on a ramp, down any edge: a jump), what each surface costs, and for each pin
 * how far every cell is from it. The AI drives its A* paths; the standings and the camera read the distances. */
#pragma once

#include "vr-map.h"

#include <stdint.h>

/* the eight neighbours: 0..3 straight (E, S, W, N), 4..7 diagonal */
extern const int vr_dir_dx[8], vr_dir_dz[8];

/* the cost of the edge from node `from` to its neighbour `to` (direction `dir`), or < 0 where there is none */
typedef int (*VrEdgeCost) (int from, int to, int dir, void *user);

typedef struct VrSearch VrSearch;

VrSearch *vr_search_new   (int w, int h);
void      vr_search_free  (VrSearch *s);
/* A* from start to goal; `h_scale` × the octile distance (10 straight, 14 diagonal) must not overestimate. The path,
 * start to goal, into out (at most max nodes); returns its length, or 0 when there is no way */
int       vr_search_path  (VrSearch *s, int start, int goal, VrEdgeCost cost, void *user, int h_scale,
                           int *out, int max);
/* each node's cost to reach goal into dist (INT32_MAX where it cannot) */
void      vr_search_field (VrSearch *s, int goal, VrEdgeCost cost, void *user, int32_t *dist);

/* ---- the race's graph ---- */

#define VR_UNREACHABLE INT32_MAX

/* how a driver weighs the way: off-road surfaces' extra cost, in percent of the plain one, and a jump's */
typedef struct {
    int offroad;                        /* 100: as it is; more keeps to the road */
    int jump;                           /* the cost of a drop, in tenths of a cell */
} VrRouteStyle;

typedef struct VrRoutes VrRoutes;

VrRoutes *vr_routes_new    (const VrMap *map);
/* the graph alone, without the pins' distances: for the generator's checks */
VrRoutes *vr_routes_new_graph (const VrMap *map);
/* marks in `mask` (N² bytes) every node from which a car can drive to `node` */
void      vr_routes_reaching (const VrRoutes *routes, int node, uint8_t *mask);
/* whether a car at node `from` can go straight to its neighbour in direction `dir` */
bool      vr_routes_edge   (const VrRoutes *routes, int from, int dir);
void      vr_routes_free   (VrRoutes *routes);
/* a way from (x, z) to pin `pin`, as points (cell middles, the pin last); returns how many, 0 for none */
int       vr_routes_path   (VrRoutes *routes, float x, float z, int pin, const VrRouteStyle *style,
                            VrVec2 *out, int max);
/* how far (x, z) is from pin `pin` on the neutral graph: tenths of a cell at road speed; VR_UNREACHABLE if not */
int32_t   vr_routes_dist   (const VrRoutes *routes, int pin, float x, float z);
/* the same for the node (x, z) is in, exactly: VR_UNREACHABLE where no car can drive from it to the pin */
int32_t   vr_routes_dist_exact (const VrRoutes *routes, int pin, float x, float z);
/* the middle of the open node nearest (x, z), within `reach` nodes, from which a car can drive to pin `pin`: false
 * if there is none */
bool      vr_routes_nearest_reaching (const VrRoutes *routes, int pin, float x, float z, int reach, VrVec2 *out);
/* the point `distance` units along the best way from (x, z) toward pin `pin` (the pin, or (x, z), when nearer) */
VrVec2    vr_routes_ahead  (const VrRoutes *routes, int pin, float x, float z, float distance);
/* the node of a point, and whether a car can be there */
int       vr_routes_node   (float x, float z);
bool      vr_routes_open   (const VrRoutes *routes, int node);
