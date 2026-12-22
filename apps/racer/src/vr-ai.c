/* vr-ai: the rivals' driving (vr-race.h).
 *
 * Each AI car keeps an A* way to its next pin (vr_routes_path, weighed by its skill) and drives it by pure pursuit:
 * it steers for a point a little way along the way, further the faster it goes, and slows where a point further
 * still says the way bends. It plans again at each pin, when it has been knocked off the way, and every few seconds.
 * Stuck against something, it backs off with the wheels turned the other way; making no progress for long, it is
 * put on again a little way along its way, as a player's reset would, further each time it stalls on the same leg;
 * with no way to the pin at all from where it is (a hollow it fell into), at the nearest place a way starts from.
 * It spends a drop when the way ahead runs straight. No rubber band: a rival is never faster for being behind. */
#include "vr-race.h"

#include "vr-rng.h"

#include <stdlib.h>

#define MAX_PATH 2048
#define REPLAN_S 4.0f

void
vr_driver_init (VrDriver *d, VrSkill skill, uint64_t seed)
{
    free (d->path);
    *d = (VrDriver) { 0 };
    d->skill = skill;
    d->rng = seed;
    VrRng rng = { seed };
    switch (skill) {
    case VR_SKILL_RELAXED:
        d->style = (VrRouteStyle) { 175, 40 };
        d->throttle = 0.9f;
        d->care = 1.3f;
        d->boost_will = 0.3f;
        d->drifts = false;
        break;
    case VR_SKILL_STEADY:
        d->style = (VrRouteStyle) { 130, 14 };
        d->throttle = 0.96f;
        d->care = 1.0f;
        d->boost_will = 0.7f;
        d->drifts = false;
        break;
    case VR_SKILL_SHARP:
        d->style = (VrRouteStyle) { 100, 4 };
        d->throttle = 1.0f;
        d->care = 0.8f;
        d->boost_will = 1.2f;
        d->drifts = true;
        break;
    }
    d->style.offroad += (int) vr_rng_range (&rng, -12.0f, 12.0f);
    d->care *= vr_rng_range (&rng, 0.9f, 1.1f);
    d->path = malloc (sizeof (VrVec2) * MAX_PATH);
    d->path_pin = -1;
    d->best_dist = VR_UNREACHABLE;
}

void
vr_driver_free (VrDriver *d)
{
    free (d->path);
    d->path = NULL;
}

static float
rand01 (VrDriver *d)
{
    VrRng rng = { d->rng };
    float v = vr_rng_float (&rng);
    d->rng = rng.state;
    return v;
}

static void
plan (VrRace *race, int k)
{
    VrDriver *d = &race->drivers[k];
    const VrCar *car = &race->cars[k];
    if (d->path_pin != race->next_pin[k]) {
        d->best_dist = VR_UNREACHABLE;
        d->best_step = race->step;
        d->stalls = 0;
    }
    d->path_pin = race->next_pin[k];
    d->n_path = vr_routes_path (race->routes, car->x, car->z, d->path_pin, &d->style, d->path, MAX_PATH);
    d->path_i = 0;
    d->replan_step = race->step + (int32_t) (REPLAN_S * VR_HZ);
}

/* the point `ahead` units along the path from the car's place on it */
static VrVec2
along (const VrDriver *d, VrVec2 from, float ahead)
{
    VrVec2 at = from;
    for (int i = d->path_i; i < d->n_path; i++) {
        VrVec2 next = d->path[i];
        float l = vr_v2_len (vr_v2_sub (next, at));
        if (l >= ahead)
            return vr_v2_add (at, vr_v2_scale (vr_v2_sub (next, at), ahead / l));
        ahead -= l;
        at = next;
    }
    return d->n_path ? d->path[d->n_path - 1] : from;
}

/* whether a car could drive straight from a to b: no ground on the way it cannot climb, no deep water */
static bool
drivable (const VrMap *map, VrVec2 a, VrVec2 b, float y)
{
    float l = vr_v2_len (vr_v2_sub (b, a));
    int n = (int) (l / 0.6f) + 1;
    float prev = y;
    for (int i = 1; i <= n; i++) {
        float t = (float) i / (float) n;
        float x = vr_lerpf (a.x, b.x, t), z = vr_lerpf (a.z, b.z, t);
        float g = vr_map_ground (map, x, z);
        if (g > prev + VR_STEP_UP || vr_map_surface (map, x, z) == VR_SURF_DEEP)
            return false;
        prev = g;
    }
    return true;
}

static float
angle_to (const VrCar *car, VrVec2 p)
{
    return vr_wrap (vr_atan2 (p.z - car->z, p.x - car->x) - car->heading);
}

void
vr_driver_input (VrRace *race, int k, VrCarInput *in)
{
    VrDriver *d = &race->drivers[k];
    const VrCar *car = &race->cars[k];
    *in = (VrCarInput) { 0 };
    VrVec2 pos = vr_v2 (car->x, car->z);

    if (d->path_pin != race->next_pin[k] || race->step >= d->replan_step || d->n_path == 0)
        plan (race, k);
    if (d->n_path == 0) {
        /* no way to the pin from here (a hollow it fell into, cut off from the course): reset, held as a player
         * would (back on the nearest road), let go and held again while that does not help; then on again at the
         * nearest place a way starts from, facing along it */
        d->lost += VR_DT;
        if (d->lost < 2.0f) {
            in->reset = race->reset_hold[k] >= 0.0f;
            return;
        }
        if (!car->airborne) {
            d->lost = 0.0f;
            VrVec2 p;
            if (vr_routes_nearest_reaching (race->routes, race->next_pin[k], car->x, car->z, 40, &p)) {
                VrVec2 q = vr_routes_ahead (race->routes, race->next_pin[k], p.x, p.z, 4.0f);
                if (vr_v2_len2 (vr_v2_sub (q, p)) < 1e-4f)
                    q = vr_v2_add (p, vr_dir (car->heading));
                vr_race_respawn (race, k, p.x, p.z, vr_atan2 (q.z - p.z, q.x - p.x));
            }
        }
        return;
    }
    d->lost = 0.0f;
    /* where on the path the car is: the nearest point a little behind to well ahead of the last one */
    int best = d->path_i;
    float best_d = 1e30f;
    for (int i = d->path_i > 2 ? d->path_i - 2 : 0; i < d->n_path && i < d->path_i + 40; i++) {
        float dd = vr_v2_len2 (vr_v2_sub (d->path[i], pos));
        if (dd < best_d) {
            best_d = dd;
            best = i;
        }
    }
    d->path_i = best;
    if (best_d > 10.0f * 10.0f && !car->airborne)
        plan (race, k);

    float sp = vr_car_speed (car);
    /* the aim, nearer while the straight line to it would cut a corner over an edge */
    float reach = 5.5f + sp * 0.3f;
    VrVec2 aim = along (d, pos, reach);
    for (int tries = 0; tries < 4 && !car->airborne && !drivable (race->map, pos, aim, car->y); tries++) {
        reach *= 0.55f;
        aim = along (d, pos, reach);
    }
    VrVec2 far = along (d, pos, (11.0f + sp * 0.75f) * d->care);
    float a = angle_to (car, aim), fa = angle_to (car, far);
    in->steer = vr_clampf (a * 2.4f, -1.0f, 1.0f);
    in->throttle = d->throttle;
    float bend = vr_absf (fa);
    if (bend > 0.9f && sp > 12.0f) {
        if (d->drifts && sp > 16.0f) {
            in->drift = true;
            in->throttle = 0.7f;
        } else {
            in->throttle = 0.0f;
            in->brake = 0.5f;
        }
    } else if (bend > 0.5f && sp > 17.0f) {
        in->throttle = 0.5f;
    }
    if (vr_absf (a) > 1.7f) {
        /* the way is behind: round slowly */
        in->throttle = vr_minf (in->throttle, 0.5f);
        in->steer = a > 0.0f ? 1.0f : -1.0f;
    }

    /* a straight ahead and a drop to spend */
    bool straight = bend < 0.18f && vr_absf (a) < 0.15f && sp > 14.0f;
    in->boost = false;
    if (straight && race->drops[k] >= 1.0f && !d->boost_was && rand01 (d) < d->boost_will * VR_DT * 1.5f)
        in->boost = true;
    d->boost_was = in->boost;

    /* stuck: back off, the wheels the other way */
    if (d->reverse > 0.0f) {
        d->reverse -= VR_DT;
        in->throttle = 0.0f;
        in->brake = 1.0f;
        in->drift = false;
        in->boost = false;
        in->steer = d->reverse_steer;
        return;
    }
    if (sp < 1.5f && !car->airborne)
        d->stuck += VR_DT;
    else
        d->stuck = vr_maxf (0.0f, d->stuck - 2.0f * VR_DT);
    if (d->stuck > 1.0f) {
        d->stuck = 0.0f;
        d->reverse = 0.9f;
        d->reverse_steer = a > 0.0f ? -1.0f : 1.0f;
    }
    /* no progress for long: back on the road */
    int32_t dist = vr_routes_dist (race->routes, race->next_pin[k], car->x, car->z);
    if (dist < d->best_dist) {
        d->best_dist = dist;
        d->best_step = race->step;
    }
    if (race->step - d->best_step == 3 * VR_HZ && !car->airborne) {
        d->reverse = 1.0f;
        d->reverse_steer = a > 0.0f ? -1.0f : 1.0f;
    }
    if (race->step - d->best_step > 7 * VR_HZ) {
        /* stalled: on again a little way along its own way, as a reset would, past what held it; stalled again on
         * the same leg (a climb it keeps missing), further on each time */
        float ahead = vr_minf (9.0f + 14.0f * (float) d->stalls, 60.0f);
        d->stalls++;
        VrVec2 p = along (d, pos, ahead), q = along (d, p, 4.0f);
        if (vr_v2_len2 (vr_v2_sub (q, p)) < 1e-4f)
            q = vr_v2_add (p, vr_dir (car->heading));
        vr_race_respawn (race, k, p.x, p.z, vr_atan2 (q.z - p.z, q.x - p.x));
        *in = (VrCarInput) { 0 };
    }
}
