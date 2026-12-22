/* vr-race: a race on a map (vr-race.h). */
#include "vr-race.h"

#include "vr-rng.h"

#include <stdlib.h>
#include <string.h>

static void
event (VrRace *race, VrEventType type, int car, float value)
{
    if (race->n_events < (int) (sizeof race->events / sizeof race->events[0]))
        race->events[race->n_events++] = (VrEvent) { type, car, value };
}

VrRace *
vr_race_new (const VrMap *map, uint64_t seed, VrSkill skill, bool with_player)
{
    VrRace *race = calloc (1, sizeof *race);
    race->map = map;
    race->seed = seed;
    race->routes = vr_routes_new (map);
    race->player = with_player ? 0 : -1;
    race->player_done_step = -1;
    VrRng rng;
    vr_rng_init (&rng, seed, "race");
    /* the grid: the player in its slot, the others filling the rest from pole */
    int slot[VR_CARS], s = 0;
    for (int k = 0; k < VR_CARS; k++) {
        if (k == 0 && with_player) {
            slot[k] = VR_PLAYER_SLOT;
            continue;
        }
        if (with_player && s == VR_PLAYER_SLOT)
            s++;
        slot[k] = s++;
    }
    /* a field around the chosen skill: one a step easier, one a step harder */
    static const int spread[VR_CARS] = { 0, 0, -1, 0, 1, 0 };
    for (int k = 0; k < VR_CARS; k++) {
        VrCar *car = &race->cars[k];
        car->speed_scale = 1.0f;
        int sk = vr_clampi ((int) skill + spread[k], VR_SKILL_RELAXED, VR_SKILL_SHARP);
        bool ai = !(with_player && k == 0);
        race->ai[k] = ai;
        vr_driver_init (&race->drivers[k], (VrSkill) sk, vr_rng_next (&rng));
        if (ai) {
            static const float scale[3] = { 0.9f, 0.95f, 0.99f };
            car->speed_scale = scale[sk] + vr_rng_range (&rng, -0.015f, 0.015f);
        }
        vr_car_place (car, map->grid[slot[k]].x, map->grid[slot[k]].z, map->start_angle, map);
        race->next_pin[k] = 1;
        race->finish_step[k] = -1;
        race->colour[k] = k;
        race->body[k] = k % 4;
        race->pattern[k] = (k + 1) % 4;
        race->order[k] = k;
        race->place[k] = k + 1;
    }
    return race;
}

void
vr_race_set_look (VrRace *race, int body, int colour, int pattern)
{
    if (race->player < 0)
        return;
    int p = race->player;
    race->body[p] = body & 3;
    race->colour[p] = colour % 6;
    race->pattern[p] = pattern & 3;
    /* the rivals: the five colours left, in order, each its own body and pattern as before */
    int c = 0;
    for (int k = 0; k < VR_CARS; k++) {
        if (k == p)
            continue;
        if (c == race->colour[p])
            c++;
        race->colour[k] = c++;
    }
}

void
vr_race_free (VrRace *race)
{
    if (!race)
        return;
    for (int k = 0; k < VR_CARS; k++)
        vr_driver_free (&race->drivers[k]);
    vr_routes_free (race->routes);
    free (race);
}

void
vr_race_autopilot (VrRace *race, bool on)
{
    if (race->player >= 0)
        race->ai[race->player] = on;
}

float
vr_race_time (const VrRace *race)
{
    return (float) (race->step - VR_COUNTDOWN_STEPS) * VR_DT;
}

/* ---- ink ---- */

static void
ink_add (VrRace *race, int k)
{
    VrInk *ink = &race->ink[k];
    const VrCar *car = &race->cars[k];
    if (car->airborne) {
        ink->gap = true;
        return;
    }
    float sp = vr_car_speed (car);
    if (sp < 2.0f)
        return;
    ink->travel += sp * VR_DT;
    if (ink->travel < VR_INK_SPACING)
        return;
    ink->travel = 0.0f;
    if (ink->gap) {
        ink->stroke_now++;
        ink->gap = false;
    }
    ink->pts[ink->head] = (VrInkPoint) { car->x, car->z, car->y, car->vx / sp, car->vz / sp, race->step };
    ink->stroke[ink->head] = ink->stroke_now;
    ink->head = (ink->head + 1) % VR_INK_POINTS;
    if (ink->count < VR_INK_POINTS)
        ink->count++;
    /* the oldest fade out */
    while (ink->count > 0) {
        int oldest = (ink->head - ink->count + VR_INK_POINTS) % VR_INK_POINTS;
        if ((float) (race->step - ink->pts[oldest].step) * VR_DT <= VR_INK_LIFE)
            break;
        ink->count--;
    }
}

/* whether car k is in a rival's fresh line, going its way */
static bool
riding (const VrRace *race, int k)
{
    const VrCar *car = &race->cars[k];
    float sp = vr_car_speed (car);
    if (sp < 8.0f || car->airborne)
        return false;
    float dx = car->vx / sp, dz = car->vz / sp;
    for (int o = 0; o < VR_CARS; o++) {
        if (o == k)
            continue;
        const VrInk *ink = &race->ink[o];
        for (int i = 0; i < ink->count; i++) {
            const VrInkPoint *p = &ink->pts[(ink->head - 1 - i + VR_INK_POINTS) % VR_INK_POINTS];
            float age = (float) (race->step - p->step) * VR_DT;
            if (age < 0.25f)
                continue;
            if (age > 3.5f)
                break;
            float ex = car->x - p->x, ez = car->z - p->z;
            if (ex * ex + ez * ez < 1.7f * 1.7f && dx * p->dx + dz * p->dz > 0.6f && vr_absf (car->y - p->y) < 1.0f)
                return true;
        }
    }
    return false;
}

/* ---- the standings ---- */

static int64_t
progress (const VrRace *race, int k)
{
    if (race->finish_step[k] >= 0)
        return INT64_MAX - race->finish_step[k];
    int32_t d = vr_routes_dist (race->routes, race->next_pin[k], race->cars[k].x, race->cars[k].z);
    if (d == VR_UNREACHABLE)
        d = 50000000;
    return (int64_t) race->next_pin[k] * 100000000 - d;
}

static void
standings (VrRace *race)
{
    int64_t p[VR_CARS];
    for (int k = 0; k < VR_CARS; k++) {
        p[k] = progress (race, k);
        race->order[k] = k;
    }
    for (int i = 1; i < VR_CARS; i++)
        for (int j = i; j > 0; j--) {
            int a = race->order[j - 1], b = race->order[j];
            if (p[b] > p[a] || (p[b] == p[a] && b < a)) {
                race->order[j - 1] = b;
                race->order[j] = a;
            }
        }
    for (int i = 0; i < VR_CARS; i++)
        race->place[race->order[i]] = i + 1;
}

/* the time a car still on the course would have taken, from how far it has still to go */
static float
estimate (const VrRace *race, int k)
{
    const VrMap *map = race->map;
    float units = 0.0f;
    int32_t d = vr_routes_dist (race->routes, race->next_pin[k], race->cars[k].x, race->cars[k].z);
    units += d == VR_UNREACHABLE ? 200.0f : (float) d / 500.0f;
    for (int p = race->next_pin[k] + 1; p < map->n_pins; p++) {
        int32_t leg = vr_routes_dist (race->routes, p, map->pins[p - 1].x, map->pins[p - 1].z);
        units += leg == VR_UNREACHABLE ? 100.0f : (float) leg / 500.0f;
    }
    return vr_race_time (race) + units / 19.0f;
}

/* ---- a step ---- */

/* where car k may be put back: on the map, clear of its edge, out of the water (shallow too: a ford, a shore's
 * pocket the beach walls in), and where a way goes on from it to its next pin */
static bool
spot_ok (const VrRace *race, int k, VrVec2 p)
{
    const VrMap *map = race->map;
    const float margin = 4.0f;
    if (p.x < margin || p.z < margin || p.x > VR_MAP_SIZE - margin || p.z > VR_MAP_SIZE - margin)
        return false;
    VrSurface s = vr_map_surface (map, p.x, p.z);
    if (s == VR_SURF_SHALLOW || s == VR_SURF_DEEP)
        return false;
    /* (nor on a road or the sand where they go under the water's face) */
    if (vr_map_field (map, p.x, p.z) < VR_WATER_F && vr_map_ground (map, p.x, p.z) < VR_WATER_Y + 0.05f)
        return false;
    int pin = race->next_pin[k];
    return pin < 1 || pin >= map->n_pins || vr_routes_dist_exact (race->routes, pin, p.x, p.z) != VR_UNREACHABLE;
}

/* the nearest spot car k may be put back at from p: back the way it would face (dir) first, half a unit at a time,
 * then the nearest middle of a cell round p; p itself (kept on the map) if there is none */
static VrVec2
spot_behind (const VrRace *race, int k, VrVec2 p, VrVec2 dir)
{
    for (float back = 0.5f; back <= 40.0f; back += 0.5f) {
        VrVec2 q = vr_v2_sub (p, vr_v2_scale (dir, back));
        if (spot_ok (race, k, q))
            return q;
    }
    int ci = (int) floorf (p.x / VR_CELL), cj = (int) floorf (p.z / VR_CELL);
    for (int ring = 1; ring <= VR_MAP_N; ring++) {
        VrVec2 best = p;
        float best_d = 1e30f;
        for (int dj = -ring; dj <= ring; dj++)
            for (int di = -ring; di <= ring; di++) {
                if (abs (di) != ring && abs (dj) != ring)
                    continue;
                VrVec2 c = vr_v2 (((float) (ci + di) + 0.5f) * VR_CELL, ((float) (cj + dj) + 0.5f) * VR_CELL);
                float d = vr_v2_len2 (vr_v2_sub (c, p));
                if (d < best_d && spot_ok (race, k, c)) {
                    best_d = d;
                    best = c;
                }
            }
        if (best_d < 1e29f)
            return best;
    }
    return vr_v2 (vr_clampf (p.x, 4.0f, VR_MAP_SIZE - 4.0f), vr_clampf (p.z, 4.0f, VR_MAP_SIZE - 4.0f));
}

void
vr_race_respawn (VrRace *race, int k, float x, float z, float heading)
{
    VrCar *car = &race->cars[k];
    VrVec2 p = vr_v2 (x, z), dir = vr_dir (heading);
    /* never in the water or off the map */
    if (!spot_ok (race, k, p))
        p = spot_behind (race, k, p, dir);
    /* not onto another car */
    for (int tries = 0; tries < 6; tries++) {
        bool clear = true;
        for (int o = 0; o < VR_CARS && clear; o++)
            if (o != k && vr_v2_len (vr_v2_sub (p, vr_v2 (race->cars[o].x, race->cars[o].z))) < 2.6f)
                clear = false;
        if (clear)
            break;
        VrVec2 q = vr_v2_sub (p, vr_v2_scale (dir, 3.0f));
        if (!spot_ok (race, k, q))
            break;
        p = q;
    }
    float scale = car->speed_scale;
    vr_car_place (car, p.x, p.z, heading, race->map);
    car->speed_scale = scale;
    race->ink[k].gap = true;
    race->drivers[k].replan_step = race->step;
    race->drivers[k].stuck = race->drivers[k].reverse = 0.0f;
    race->drivers[k].best_dist = VR_UNREACHABLE;
    race->drivers[k].best_step = race->step;
    event (race, VR_EV_RESET, k, 0.0f);
}

/* the player's reset: the nearest road, facing the way to the next pin along it; where the road is far, a little
 * way along the best way to the pin instead. Where that place on the road is in the water (a ford, a shore), back
 * along the road to where it is out of it */
static void
back_on_road (VrRace *race, int k)
{
    VrCar *car = &race->cars[k];
    VrVec2 dir;
    VrVec2 p = vr_map_nearest_road (race->map, car->x, car->z, &dir);
    bool far = vr_v2_len (vr_v2_sub (p, vr_v2 (car->x, car->z))) > 30.0f;
    if (!far && !spot_ok (race, k, p)) {
        VrVec2 ahead = vr_routes_ahead (race->routes, race->next_pin[k], p.x, p.z, 8.0f);
        VrVec2 back = vr_v2_dot (vr_v2_sub (ahead, p), dir) < 0.0f ? dir : vr_v2_scale (dir, -1.0f);
        VrVec2 q = p;
        for (float d = 0.75f; d <= 45.0f; d += 0.75f) {
            VrVec2 qdir;
            q = vr_map_nearest_road (race->map, q.x + back.x * 0.75f, q.z + back.z * 0.75f, &qdir);
            if (vr_v2_dot (qdir, back) < 0.0f)
                qdir = vr_v2_scale (qdir, -1.0f);
            back = qdir;
            if (spot_ok (race, k, q)) {
                p = q;
                dir = qdir;
                break;
            }
        }
    }
    if (far) {
        p = vr_routes_ahead (race->routes, race->next_pin[k], car->x, car->z, 3.0f);
        VrVec2 on = vr_routes_ahead (race->routes, race->next_pin[k], p.x, p.z, 6.0f);
        dir = vr_v2_norm (vr_v2_sub (on, p));
    } else {
        VrVec2 ahead = vr_routes_ahead (race->routes, race->next_pin[k], p.x, p.z, 8.0f);
        if (vr_v2_dot (vr_v2_sub (ahead, p), dir) < 0.0f)
            dir = vr_v2_scale (dir, -1.0f);
    }
    vr_race_respawn (race, k, p.x, p.z, vr_atan2 (dir.z, dir.x));
}

static void
bumps (VrRace *race)
{
    for (int a = 0; a < VR_CARS; a++)
        for (int b = a + 1; b < VR_CARS; b++) {
            VrCar *ca = &race->cars[a], *cb = &race->cars[b];
            if (vr_absf (ca->y - cb->y) > 1.2f)
                continue;
            float dx = cb->x - ca->x, dz = cb->z - ca->z, d2 = dx * dx + dz * dz, rr = 2.0f * VR_CAR_RADIUS;
            if (d2 >= rr * rr)
                continue;
            float d = sqrtf (d2);
            VrVec2 n = d > 1e-4f ? vr_v2 (dx / d, dz / d) : vr_v2 (1.0f, 0.0f);
            float push = (rr - d) * 0.5f;
            ca->x -= n.x * push;
            ca->z -= n.z * push;
            cb->x += n.x * push;
            cb->z += n.z * push;
            float va = ca->vx * n.x + ca->vz * n.z, vb = cb->vx * n.x + cb->vz * n.z;
            float closing = va - vb;
            if (closing <= 0.0f)
                continue;
            /* equal masses, a soft bounce */
            float j = closing * 0.65f;
            ca->vx -= j * n.x;
            ca->vz -= j * n.z;
            cb->vx += j * n.x;
            cb->vz += j * n.z;
            if (closing > 2.0f) {
                ca->smudge = cb->smudge = 0.6f;
                event (race, VR_EV_BUMP, a, closing);
                event (race, VR_EV_BUMP, b, closing);
            }
        }
}

void
vr_race_step (VrRace *race, const VrCarInput *input)
{
    race->n_events = 0;
    if (race->phase == VR_PHASE_DONE)
        return;
    const VrMap *map = race->map;
    race->step++;
    if (race->phase == VR_PHASE_COUNTDOWN) {
        int left = VR_COUNTDOWN_STEPS - race->step;
        if (left > 0 && left % VR_HZ == 0)
            event (race, VR_EV_COUNT, -1, (float) (left / VR_HZ));
        if (race->step == 1)
            event (race, VR_EV_COUNT, -1, 3.0f);
        if (left <= 0) {
            race->phase = VR_PHASE_RACE;
            event (race, VR_EV_GO, -1, 0.0f);
        }
        return;
    }

    /* alone: only car 0 runs */
    int cars = race->solo ? 1 : VR_CARS;
    VrCarInput in[VR_CARS];
    for (int k = 0; k < cars; k++) {
        if (race->finish_step[k] >= 0) {
            /* over the line: rolling to a stop */
            in[k] = (VrCarInput) { 0 };
            in[k].brake = 0.3f;
        } else if (race->ai[k]) {
            vr_driver_input (race, k, &in[k]);
        } else {
            in[k] = input ? *input : (VrCarInput) { 0 };
        }
    }
    for (int k = 0; k < cars; k++) {
        VrCar *car = &race->cars[k];
        /* boost: a press spends a drop */
        if (in[k].boost && !race->boost_held[k] && race->drops[k] >= 1.0f && race->finish_step[k] < 0) {
            race->drops[k] -= 1.0f;
            car->boost_left = vr_minf (3.0f, car->boost_left + 1.0f);
            event (race, VR_EV_BOOST, k, 0.0f);
        }
        race->boost_held[k] = in[k].boost;
        vr_car_step (car, &in[k], map);
        if (car->jumped)
            event (race, VR_EV_JUMP, k, 0.0f);
        if (car->landed && car->land_speed > 3.0f)
            event (race, VR_EV_LAND, k, car->land_speed);
        if (car->splashed)
            event (race, VR_EV_SPLASH, k, vr_car_speed (car));
        if (car->hit != VR_HIT_NONE && car->hit_speed > 3.0f)
            event (race, VR_EV_BUMP, k, car->hit_speed);
        /* reset, held */
        if (in[k].reset) {
            if (race->reset_hold[k] >= 0.0f) {
                race->reset_hold[k] += VR_DT;
                if (race->reset_hold[k] >= 0.5f) {
                    back_on_road (race, k);
                    race->reset_hold[k] = -1.0f;
                }
            }
        } else {
            race->reset_hold[k] = 0.0f;
        }
    }
    if (!race->solo)
        bumps (race);
    for (int k = 0; k < cars; k++) {
        VrCar *car = &race->cars[k];
        ink_add (race, k);
        if (race->finish_step[k] >= 0)
            continue;
        /* boost drops: riding a line, drifting */
        float before = race->drops[k];
        race->riding[k] = riding (race, k);
        if (race->riding[k])
            race->drops[k] += 0.9f * VR_DT;
        if (car->drifting && vr_car_speed (car) > 8.0f)
            race->drops[k] += 0.22f * VR_DT;
        race->drops[k] = vr_minf (race->drops[k], (float) VR_DROPS);
        if (floorf (race->drops[k]) > floorf (before))
            event (race, VR_EV_DROP, k, floorf (race->drops[k]));
        /* the next pin */
        int p = race->next_pin[k];
        float dx = car->x - map->pins[p].x, dz = car->z - map->pins[p].z;
        if (dx * dx + dz * dz < VR_PIN_RADIUS * VR_PIN_RADIUS &&
            vr_absf (car->y - vr_map_ground (map, map->pins[p].x, map->pins[p].z)) < 3.0f) {
            race->next_pin[k]++;
            event (race, VR_EV_PIN, k, (float) p);
            if (race->next_pin[k] >= map->n_pins) {
                race->finish_step[k] = race->step;
                race->finish_time[k] = vr_race_time (race);
                standings (race);
                event (race, VR_EV_FINISH, k, (float) race->place[k]);
                if (k == race->player)
                    race->player_done_step = race->step;
            }
        }
    }
    standings (race);

    bool all = true;
    for (int k = 0; k < VR_CARS; k++)
        all &= race->finish_step[k] >= 0;
    bool timeout = race->player_done_step >= 0 &&
                   (float) (race->step - race->player_done_step) * VR_DT >= VR_AFTER_FINISH;
    bool too_long = vr_race_time (race) > 600.0f;
    if (all || timeout || too_long) {
        for (int k = 0; k < VR_CARS; k++)
            if (race->finish_step[k] < 0)
                race->finish_time[k] = estimate (race, k);
        /* the places by time */
        for (int i = 0; i < VR_CARS; i++)
            race->order[i] = i;
        for (int i = 1; i < VR_CARS; i++)
            for (int j = i; j > 0; j--) {
                int a = race->order[j - 1], b = race->order[j];
                if (race->finish_time[b] < race->finish_time[a]) {
                    race->order[j - 1] = b;
                    race->order[j] = a;
                }
            }
        for (int i = 0; i < VR_CARS; i++)
            race->place[race->order[i]] = i + 1;
        race->phase = VR_PHASE_DONE;
        event (race, VR_EV_DONE, -1, 0.0f);
    }
}

float
vr_race_target_time (const VrMap *map, uint64_t seed)
{
    VrRace *race = vr_race_new (map, seed, VR_SKILL_SHARP, true);
    race->solo = true;
    vr_race_autopilot (race, true);
    while (race->finish_step[0] < 0 && vr_race_time (race) < 400.0f)
        vr_race_step (race, NULL);
    float t = race->finish_step[0] >= 0 ? race->finish_time[0] : estimate (race, 0);
    vr_race_free (race);
    return t;
}

uint64_t
vr_race_hash (const VrRace *race)
{
    uint64_t h = VR_HASH_START;
    h = vr_hash_int (h, race->step);
    h = vr_hash_int (h, race->phase);
    for (int k = 0; k < VR_CARS; k++) {
        const VrCar *c = &race->cars[k];
        float v[] = { c->x, c->z, c->y, c->heading, c->vx, c->vz, c->vy, c->yaw_rate, c->boost_left,
                      race->drops[k], race->finish_time[k] };
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
            h = vr_hash_float (h, v[i]);
        h = vr_hash_int (h, race->next_pin[k]);
        h = vr_hash_int (h, race->finish_step[k]);
        h = vr_hash_int (h, race->place[k]);
        h = vr_hash_int (h, race->ink[k].count);
    }
    return h;
}
