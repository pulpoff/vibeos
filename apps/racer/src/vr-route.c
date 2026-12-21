/* vr-route: A* and Dijkstra on a grid, and the race's graph on the map (vr-route.h). */
#include "vr-route.h"

#include <stdlib.h>
#include <string.h>

const int vr_dir_dx[8] = { 1, 0, -1, 0, 1, -1, -1, 1 };
const int vr_dir_dz[8] = { 0, 1, 0, -1, 1, 1, -1, -1 };
static const int dir_len[8] = { 10, 10, 10, 10, 14, 14, 14, 14 };

typedef struct {
    int32_t key;
    int32_t node;
} HeapItem;

struct VrSearch {
    int w, h;
    int32_t *g;
    int32_t *parent;
    uint32_t *stamp;                    /* g and parent are this search's where stamp is */
    uint32_t now;
    HeapItem *heap;
    int heap_n, heap_cap;
};

VrSearch *
vr_search_new (int w, int h)
{
    VrSearch *s = calloc (1, sizeof *s);
    s->w = w;
    s->h = h;
    s->g = malloc (sizeof (int32_t) * (size_t) (w * h));
    s->parent = malloc (sizeof (int32_t) * (size_t) (w * h));
    s->stamp = calloc ((size_t) (w * h), sizeof (uint32_t));
    s->heap_cap = 4096;
    s->heap = malloc (sizeof (HeapItem) * (size_t) s->heap_cap);
    return s;
}

void
vr_search_free (VrSearch *s)
{
    if (!s)
        return;
    free (s->g);
    free (s->parent);
    free (s->stamp);
    free (s->heap);
    free (s);
}

/* the heap orders by key, then by node: the same pops in the same order everywhere */
static bool
heap_less (HeapItem a, HeapItem b)
{
    return a.key < b.key || (a.key == b.key && a.node < b.node);
}

static void
heap_push (VrSearch *s, int32_t key, int32_t node)
{
    if (s->heap_n == s->heap_cap) {
        s->heap_cap *= 2;
        s->heap = realloc (s->heap, sizeof (HeapItem) * (size_t) s->heap_cap);
    }
    int i = s->heap_n++;
    HeapItem it = { key, node };
    while (i > 0) {
        int p = (i - 1) / 2;
        if (!heap_less (it, s->heap[p]))
            break;
        s->heap[i] = s->heap[p];
        i = p;
    }
    s->heap[i] = it;
}

static HeapItem
heap_pop (VrSearch *s)
{
    HeapItem top = s->heap[0], last = s->heap[--s->heap_n];
    int i = 0;
    for (;;) {
        int c = 2 * i + 1;
        if (c >= s->heap_n)
            break;
        if (c + 1 < s->heap_n && heap_less (s->heap[c + 1], s->heap[c]))
            c++;
        if (!heap_less (s->heap[c], last))
            break;
        s->heap[i] = s->heap[c];
        i = c;
    }
    if (s->heap_n)
        s->heap[i] = last;
    return top;
}

static void
begin (VrSearch *s)
{
    s->heap_n = 0;
    if (++s->now == 0) {
        memset (s->stamp, 0, sizeof (uint32_t) * (size_t) (s->w * s->h));
        s->now = 1;
    }
}

static int32_t
g_of (VrSearch *s, int n)
{
    return s->stamp[n] == s->now ? s->g[n] : INT32_MAX;
}

static int32_t
octile (VrSearch *s, int a, int b)
{
    int dx = abs (a % s->w - b % s->w), dz = abs (a / s->w - b / s->w);
    int lo = dx < dz ? dx : dz, hi = dx < dz ? dz : dx;
    return 14 * lo + 10 * (hi - lo);
}

int
vr_search_path (VrSearch *s, int start, int goal, VrEdgeCost cost, void *user, int h_scale, int *out, int max)
{
    begin (s);
    s->g[start] = 0;
    s->parent[start] = -1;
    s->stamp[start] = s->now;
    heap_push (s, octile (s, start, goal) * h_scale, start);
    bool found = false;
    while (s->heap_n) {
        HeapItem it = heap_pop (s);
        int n = it.node;
        int32_t gn = s->g[n];
        if (it.key != gn + octile (s, n, goal) * h_scale)
            continue;   /* a stale entry */
        if (n == goal) {
            found = true;
            break;
        }
        int x = n % s->w, z = n / s->w;
        for (int d = 0; d < 8; d++) {
            int nx = x + vr_dir_dx[d], nz = z + vr_dir_dz[d];
            if (nx < 0 || nz < 0 || nx >= s->w || nz >= s->h)
                continue;
            int m = nz * s->w + nx;
            int c = cost (n, m, d, user);
            if (c < 0)
                continue;
            int32_t gm = gn + c;
            if (gm < g_of (s, m)) {
                s->g[m] = gm;
                s->parent[m] = n;
                s->stamp[m] = s->now;
                heap_push (s, gm + octile (s, m, goal) * h_scale, m);
            }
        }
    }
    if (!found)
        return 0;
    int len = 0;
    for (int n = goal; n >= 0; n = s->parent[n])
        len++;
    if (len > max)
        return 0;
    int i = len;
    for (int n = goal; n >= 0; n = s->parent[n])
        out[--i] = n;
    return len;
}

void
vr_search_field (VrSearch *s, int goal, VrEdgeCost cost, void *user, int32_t *dist)
{
    int total = s->w * s->h;
    for (int i = 0; i < total; i++)
        dist[i] = INT32_MAX;
    begin (s);
    dist[goal] = 0;
    heap_push (s, 0, goal);
    while (s->heap_n) {
        HeapItem it = heap_pop (s);
        int m = it.node;
        if (it.key != dist[m])
            continue;
        int x = m % s->w, z = m / s->w;
        for (int d = 0; d < 8; d++) {
            int nx = x + vr_dir_dx[d], nz = z + vr_dir_dz[d];
            if (nx < 0 || nz < 0 || nx >= s->w || nz >= s->h)
                continue;
            int n = nz * s->w + nx;
            /* the edge into m from its neighbour n goes the other way: direction (d + 2) % 4 within its group */
            int back = d < 4 ? (d + 2) % 4 : 4 + (d - 4 + 2) % 4;
            int c = cost (n, m, back, user);
            if (c < 0)
                continue;
            int32_t dn = dist[m] + c;
            if (dn < dist[n]) {
                dist[n] = dn;
                heap_push (s, dn, n);
            }
        }
    }
}

/* ---- the race's graph ---- */

#define N VR_MAP_N
#define CAR_CLEAR 1.6f                  /* a car's radius and a little: how far a node keeps from an obstacle */

struct VrRoutes {
    const VrMap *map;
    uint8_t open[N * N];
    uint8_t edges[N * N];               /* a bit per direction: a car can go that way */
    uint8_t jumps[N * N];               /* a bit per direction: and it drops off an edge doing it */
    uint16_t factor[N * N];             /* the surface's cost, percent of a road's */
    int n_fields;
    int32_t *fields;                    /* per pin, N² each */
    VrSearch *search;
    const VrRouteStyle *style;          /* the path being searched for */
};

static VrVec2
node_middle (int n)
{
    return vr_v2 (((float) (n % N) + 0.5f) * VR_CELL, ((float) (n / N) + 0.5f) * VR_CELL);
}

int
vr_routes_node (float x, float z)
{
    int i = vr_clampi ((int) floorf (x / VR_CELL), 0, N - 1), j = vr_clampi ((int) floorf (z / VR_CELL), 0, N - 1);
    return j * N + i;
}

bool
vr_routes_open (const VrRoutes *routes, int node)
{
    return node >= 0 && node < N * N && routes->open[node];
}

typedef struct {
    float x, z;
    bool hit;
    float near;                         /* nearest obstacle's clearance */
} ClearQuery;

static bool
clear_check (const VrMap *map, int index, void *user)
{
    ClearQuery *q = user;
    VrVec2 push, normal;
    if (vr_map_obstacle_push (map, index, q->x, q->z, CAR_CLEAR, &push, &normal)) {
        q->hit = true;
        return false;
    }
    if (vr_map_obstacle_push (map, index, q->x, q->z, CAR_CLEAR + 1.8f, &push, &normal))
        q->near = 1.0f;
    return true;
}

static int
neutral_cost (int from, int to, int dir, void *user)
{
    VrRoutes *r = user;
    if (!(r->edges[from] & (1u << dir)))
        return -1;
    int c = dir_len[dir] * r->factor[to];
    if (r->jumps[from] & (1u << dir))
        c += 300;
    return c;
}

static int
style_cost (int from, int to, int dir, void *user)
{
    VrRoutes *r = user;
    if (!(r->edges[from] & (1u << dir)))
        return -1;
    int f = r->factor[to];
    f = 100 + (f - 100) * r->style->offroad / 100;
    int c = dir_len[dir] * f;
    if (r->jumps[from] & (1u << dir))
        c += r->style->jump * 100;
    return c;
}

static VrRoutes *
routes_new (const VrMap *map, bool fields)
{
    VrRoutes *r = calloc (1, sizeof *r);
    r->map = map;
    for (int n = 0; n < N * N; n++) {
        int i = n % N, j = n / N;
        if (i == 0 || j == 0 || i == N - 1 || j == N - 1)
            continue;
        VrVec2 p = node_middle (n);
        VrSurface s = vr_map_surface (map, p.x, p.z);
        if (s == VR_SURF_DEEP)
            continue;
        ClearQuery q = { p.x, p.z, false, 0.0f };
        vr_map_obstacles_near (map, p.x, p.z, clear_check, &q);
        if (q.hit)
            continue;
        /* room for a car's body: nothing it cannot climb within its radius */
        float y0 = vr_map_ground (map, p.x, p.z);
        bool room = true;
        for (int k = 0; k < 8 && room; k++) {
            float qx = p.x + 1.15f * (float) vr_dir_dx[k] * (k < 4 ? 1.0f : 0.7071f);
            float qz = p.z + 1.15f * (float) vr_dir_dz[k] * (k < 4 ? 1.0f : 0.7071f);
            room = vr_map_ground (map, qx, qz) <= y0 + VR_STEP_UP && vr_map_surface (map, qx, qz) != VR_SURF_DEEP;
        }
        if (!room)
            continue;
        r->open[n] = 1;
        static const uint16_t surface_factor[VR_N_SURFACES] = { 100, 135, 190, 300, 1000 };
        /* hugging an edge a car cannot climb, or deep water, costs: a car's body is wider than the node */
        float y = vr_map_ground (map, p.x, p.z);
        int wall = 0;
        for (int k = 0; k < 8 && !wall; k++) {
            float qx = p.x + 1.7f * (float) vr_dir_dx[k] * (k < 4 ? 1.0f : 0.7071f);
            float qz = p.z + 1.7f * (float) vr_dir_dz[k] * (k < 4 ? 1.0f : 0.7071f);
            wall = vr_map_ground (map, qx, qz) > y + VR_STEP_UP || vr_map_surface (map, qx, qz) == VR_SURF_DEEP;
        }
        r->factor[n] = (uint16_t) (surface_factor[s] + (q.near > 0.0f ? 40 : 0) + (wall ? 90 : 0));
    }
    /* an edge where the ground never rises more than a car climbs between samples a quarter of the way apart */
    for (int n = 0; n < N * N; n++) {
        if (!r->open[n])
            continue;
        VrVec2 a = node_middle (n);
        for (int d = 0; d < 8; d++) {
            int i = n % N + vr_dir_dx[d], j = n / N + vr_dir_dz[d];
            if (i < 0 || j < 0 || i >= N || j >= N || !r->open[j * N + i])
                continue;
            VrVec2 b = node_middle (j * N + i);
            float prev = vr_map_ground (map, a.x, a.z), drop = 0.0f;
            bool ok = true;
            for (int k = 1; k <= 4 && ok; k++) {
                float t = (float) k * 0.25f;
                float y = vr_map_ground (map, vr_lerpf (a.x, b.x, t), vr_lerpf (a.z, b.z, t));
                if (y > prev + VR_STEP_UP)
                    ok = false;
                if (prev - y > drop)
                    drop = prev - y;
                prev = y;
            }
            /* a diagonal must not cut the corner of a closed node */
            if (ok && d >= 4)
                ok = r->open[(n / N) * N + i] && r->open[j * N + n % N];
            if (ok) {
                r->edges[n] |= (uint8_t) (1u << d);
                if (drop > 0.6f)
                    r->jumps[n] |= (uint8_t) (1u << d);
            }
        }
    }
    r->search = vr_search_new (N, N);
    if (!fields)
        return r;
    r->n_fields = map->n_pins;
    r->fields = malloc (sizeof (int32_t) * (size_t) (N * N) * (size_t) map->n_pins);
    for (int p = 1; p < map->n_pins; p++)
        vr_search_field (r->search, vr_routes_node (map->pins[p].x, map->pins[p].z), neutral_cost, r,
                         r->fields + (size_t) p * N * N);
    for (int n = 0; n < N * N; n++)
        r->fields[n] = VR_UNREACHABLE;
    return r;
}

VrRoutes *
vr_routes_new (const VrMap *map)
{
    return routes_new (map, true);
}

VrRoutes *
vr_routes_new_graph (const VrMap *map)
{
    return routes_new (map, false);
}

bool
vr_routes_edge (const VrRoutes *r, int from, int dir)
{
    return (r->edges[from] >> dir) & 1;
}

void
vr_routes_reaching (const VrRoutes *r, int node, uint8_t *mask)
{
    memset (mask, 0, N * N);
    int *queue = malloc (sizeof (int) * N * N), head = 0, tail = 0;
    queue[tail++] = node;
    mask[node] = 1;
    while (head < tail) {
        int m = queue[head++];
        for (int d = 0; d < 8; d++) {
            int i = m % N + vr_dir_dx[d], j = m / N + vr_dir_dz[d];
            if (i < 0 || j < 0 || i >= N || j >= N)
                continue;
            int n = j * N + i, back = d < 4 ? (d + 2) % 4 : 4 + (d - 4 + 2) % 4;
            if (!mask[n] && (r->edges[n] & (1u << back))) {
                mask[n] = 1;
                queue[tail++] = n;
            }
        }
    }
    free (queue);
}

void
vr_routes_free (VrRoutes *r)
{
    if (!r)
        return;
    vr_search_free (r->search);
    free (r->fields);
    free (r);
}

/* the open node nearest to (x, z), within a few cells, or -1 */
static int
nearest_open (const VrRoutes *r, float x, float z)
{
    int n0 = vr_routes_node (x, z);
    if (r->open[n0])
        return n0;
    int best = -1;
    float best_d = 1e9f;
    int i0 = n0 % N, j0 = n0 / N;
    for (int dj = -4; dj <= 4; dj++)
        for (int di = -4; di <= 4; di++) {
            int i = i0 + di, j = j0 + dj;
            if (i < 0 || j < 0 || i >= N || j >= N || !r->open[j * N + i])
                continue;
            VrVec2 m = node_middle (j * N + i);
            float d = vr_v2_len2 (vr_v2_sub (m, vr_v2 (x, z)));
            if (d < best_d) {
                best_d = d;
                best = j * N + i;
            }
        }
    return best;
}

int
vr_routes_path (VrRoutes *r, float x, float z, int pin, const VrRouteStyle *style, VrVec2 *out, int max)
{
    if (pin < 1 || pin >= r->map->n_pins)
        return 0;
    int start = nearest_open (r, x, z);
    int goal = nearest_open (r, r->map->pins[pin].x, r->map->pins[pin].z);
    if (start < 0 || goal < 0)
        return 0;
    int *nodes = malloc (sizeof (int) * (size_t) max);
    r->style = style;
    int n = vr_search_path (r->search, start, goal, style_cost, r, 100, nodes, max);
    for (int i = 0; i < n; i++)
        out[i] = node_middle (nodes[i]);
    if (n > 0)
        out[n - 1] = vr_v2 (r->map->pins[pin].x, r->map->pins[pin].z);
    free (nodes);
    return n;
}

int32_t
vr_routes_dist (const VrRoutes *r, int pin, float x, float z)
{
    if (pin < 1 || pin >= r->n_fields)
        return VR_UNREACHABLE;
    const int32_t *f = r->fields + (size_t) pin * N * N;
    int n = vr_routes_node (x, z);
    if (f[n] != VR_UNREACHABLE)
        return f[n];
    /* off the graph (against a tree, in deep water): the best of the cells around */
    int32_t best = VR_UNREACHABLE;
    int i0 = n % N, j0 = n / N;
    for (int dj = -2; dj <= 2; dj++)
        for (int di = -2; di <= 2; di++) {
            int i = i0 + di, j = j0 + dj;
            if (i < 0 || j < 0 || i >= N || j >= N)
                continue;
            int32_t v = f[j * N + i];
            if (v != VR_UNREACHABLE && v + 20 * (abs (di) + abs (dj)) * 100 < best)
                best = v + 20 * (abs (di) + abs (dj)) * 100;
        }
    return best;
}

int32_t
vr_routes_dist_exact (const VrRoutes *r, int pin, float x, float z)
{
    if (pin < 1 || pin >= r->n_fields)
        return VR_UNREACHABLE;
    return r->fields[(size_t) pin * N * N + (size_t) vr_routes_node (x, z)];
}

bool
vr_routes_nearest_reaching (const VrRoutes *r, int pin, float x, float z, int reach, VrVec2 *out)
{
    if (pin < 1 || pin >= r->n_fields)
        return false;
    const int32_t *f = r->fields + (size_t) pin * N * N;
    int n = vr_routes_node (x, z), i0 = n % N, j0 = n / N;
    /* ring by ring outwards; in a ring the nearest to the point first */
    for (int ring = 0; ring <= reach; ring++) {
        int best = -1;
        float best_d = 1e30f;
        for (int dj = -ring; dj <= ring; dj++)
            for (int di = -ring; di <= ring; di++) {
                if (abs (di) != ring && abs (dj) != ring)
                    continue;
                int i = i0 + di, j = j0 + dj;
                if (i < 0 || j < 0 || i >= N || j >= N)
                    continue;
                int m = j * N + i;
                if (f[m] == VR_UNREACHABLE || !vr_routes_open (r, m))
                    continue;
                VrVec2 c = node_middle (m);
                float d = vr_v2_len2 (vr_v2_sub (c, vr_v2 (x, z)));
                if (d < best_d) {
                    best_d = d;
                    best = m;
                }
            }
        if (best >= 0) {
            *out = node_middle (best);
            return true;
        }
    }
    return false;
}

VrVec2
vr_routes_ahead (const VrRoutes *r, int pin, float x, float z, float distance)
{
    if (pin < 1 || pin >= r->n_fields)
        return vr_v2 (x, z);
    const int32_t *f = r->fields + (size_t) pin * N * N;
    int n = nearest_open (r, x, z);
    VrVec2 goal = vr_v2 (r->map->pins[pin].x, r->map->pins[pin].z);
    if (n < 0)
        return goal;
    VrVec2 at = vr_v2 (x, z);
    float left = distance;
    for (int steps = 0; steps < 200 && left > 0.0f; steps++) {
        if (f[n] == 0)
            return goal;
        int best = -1;
        int32_t best_v = f[n];
        for (int d = 0; d < 8; d++) {
            int i = n % N + vr_dir_dx[d], j = n / N + vr_dir_dz[d];
            if (i < 0 || j < 0 || i >= N || j >= N)
                continue;
            int m = j * N + i;
            if ((r->edges[n] & (1u << d)) && f[m] < best_v) {
                best_v = f[m];
                best = m;
            }
        }
        if (best < 0)
            break;
        VrVec2 next = node_middle (best);
        float step = vr_v2_len (vr_v2_sub (next, at));
        if (step >= left)
            return vr_v2_add (at, vr_v2_scale (vr_v2_sub (next, at), left / step));
        left -= step;
        at = next;
        n = best;
    }
    return at;
}
