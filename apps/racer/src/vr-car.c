/* vr-car: one car's arcade physics (vr-car.h). */
#include "vr-car.h"

#include <string.h>

typedef struct {
    float top;                          /* units a second */
    float accel;
    float grip;                         /* how fast a slide dies, relative to a road's */
} Feel;

static const Feel feel[VR_N_SURFACES] = {
    [VR_SURF_ROAD] = { 28.0f, 20.0f, 1.0f },
    [VR_SURF_MEADOW] = { 21.0f, 16.0f, 0.8f },
    [VR_SURF_SAND] = { 15.5f, 12.0f, 0.5f },
    [VR_SURF_SHALLOW] = { 10.0f, 9.0f, 0.55f },
    [VR_SURF_DEEP] = { 6.0f, 6.0f, 0.4f },
};

#define TURN_RATE 2.5f                  /* radians a second at full lock, at speed */
#define BOOST_TOP 1.4f
#define BOOST_ACCEL 1.9f
#define STICK 0.35f                     /* the ground falling away more than this in a step: the car flies */

float
vr_surface_top_speed (VrSurface s)
{
    return feel[s].top;
}

float
vr_car_forward_speed (const VrCar *car)
{
    return car->vx * vr_cos (car->heading) + car->vz * vr_sin (car->heading);
}

float
vr_car_speed (const VrCar *car)
{
    return sqrtf (car->vx * car->vx + car->vz * car->vz);
}

void
vr_car_place (VrCar *car, float x, float z, float heading, const VrMap *map)
{
    float scale = car->speed_scale > 0.0f ? car->speed_scale : 1.0f;
    memset (car, 0, sizeof *car);
    car->speed_scale = scale;
    car->x = x;
    car->z = z;
    car->heading = heading;
    car->y = vr_map_ground (map, x, z);
    car->surface = vr_map_surface (map, x, z);
}

/* whether the car may stand at (x, z): not in deep water, not off the map, not against ground it cannot climb */
/* `base`: the height the ground there is climbed from */
static bool
blocked_at (const VrMap *map, float x, float z, float base, int *why)
{
    if (x < 3.0f || z < 3.0f || x > VR_MAP_SIZE - 3.0f || z > VR_MAP_SIZE - 3.0f) {
        *why = 2;
        return true;
    }
    if (vr_map_surface (map, x, z) == VR_SURF_DEEP) {
        *why = 1;
        return true;
    }
    if (vr_map_ground (map, x, z) > base + VR_STEP_UP) {
        *why = 0;
        return true;
    }
    return false;
}

static bool
blocked (const VrCar *car, const VrMap *map, float x, float z, VrVec2 dir, VrVec2 *where, int *why)
{
    /* the middle, halfway to the nose, and the car's nose the way it goes. The nose climbs from halfway (when that
     * is higher than the car), so a step is a wall wherever it is but a beach's slope (up to 1 a unit, what the
     * routes take a car up) is not: compared with the car itself, a beach steeper than about half a unit a unit was
     * a wall up from the water, though drawn as a slope, and a car that slid in from a road by it was stuck */
    VrVec2 probe[3] = { vr_v2 (x, z), vr_v2 (x + dir.x * 0.45f, z + dir.z * 0.45f),
                        vr_v2 (x + dir.x * 0.95f, z + dir.z * 0.95f) };
    float base = car->y;
    for (int k = 0; k < 3; k++) {
        if (blocked_at (map, probe[k].x, probe[k].z, base, why)) {
            *where = probe[k];
            return true;
        }
        if (k == 1)
            base = vr_maxf (car->y, vr_map_ground (map, probe[1].x, probe[1].z));
    }
    return false;
}

/* the way out of what blocked the car at p: downhill of the ground's step, toward shallower water, or inward */
static VrVec2
wall_normal (const VrCar *car, const VrMap *map, VrVec2 p, int why, VrVec2 v)
{
    VrVec2 n;
    if (why == 2) {
        n = vr_v2 (VR_MAP_SIZE * 0.5f - p.x, VR_MAP_SIZE * 0.5f - p.z);
    } else if (why == 1) {
        n = vr_map_gradient (map, p.x, p.z);
    } else {
        const float e = 0.7f;
        n = vr_v2 (vr_map_ground (map, p.x - e, p.z) - vr_map_ground (map, p.x + e, p.z),
                   vr_map_ground (map, p.x, p.z - e) - vr_map_ground (map, p.x, p.z + e));
    }
    if (vr_v2_len2 (n) < 1e-8f)
        n = vr_v2_scale (v, -1.0f);
    return vr_v2_norm (n);
}

typedef struct {
    VrCar *car;
} PushQuery;

static bool
push_out (const VrMap *map, int index, void *user)
{
    PushQuery *q = user;
    VrCar *car = q->car;
    VrVec2 push, n;
    if (!vr_map_obstacle_push (map, index, car->x, car->z, VR_CAR_RADIUS, &push, &n))
        return true;
    car->x += push.x;
    car->z += push.z;
    float vn = car->vx * n.x + car->vz * n.z;
    if (vn < 0.0f) {
        car->vx -= 1.3f * vn * n.x;
        car->vz -= 1.3f * vn * n.z;
        car->hit = VR_HIT_OBSTACLE;
        car->hit_speed = vr_maxf (car->hit_speed, -vn);
        car->vx *= 0.9f;
        car->vz *= 0.9f;
    }
    return true;
}

static void
move (VrCar *car, const VrMap *map)
{
    for (int attempt = 0; attempt < 2; attempt++) {
        float nx = car->x + car->vx * VR_DT, nz = car->z + car->vz * VR_DT;
        VrVec2 v = vr_v2 (car->vx, car->vz);
        VrVec2 where;
        int why;
        if (!blocked (car, map, nx, nz, vr_v2_norm (v), &where, &why)) {
            car->x = nx;
            car->z = nz;
            break;
        }
        VrVec2 n = wall_normal (car, map, where, why, v);
        float vn = vr_v2_dot (v, n);
        if (vn < 0.0f) {
            car->vx -= 1.25f * vn * n.x;
            car->vz -= 1.25f * vn * n.z;
            if (attempt == 0) {
                car->hit = VR_HIT_WALL;
                car->hit_speed = vr_maxf (car->hit_speed, -vn);
            }
        } else {
            /* moving away already, and still blocked: let it out */
            car->vx += n.x * 2.0f;
            car->vz += n.z * 2.0f;
        }
        car->vx *= 0.97f;
        car->vz *= 0.97f;
    }
    PushQuery q = { car };
    vr_map_obstacles_near (map, car->x, car->z, push_out, &q);
}

void
vr_car_step (VrCar *car, const VrCarInput *in, const VrMap *map)
{
    car->hit = VR_HIT_NONE;
    car->hit_speed = 0.0f;
    car->jumped = car->landed = car->splashed = false;
    car->land_speed = 0.0f;
    if (car->smudge > 0.0f)
        car->smudge -= VR_DT;

    VrVec2 f = vr_dir (car->heading), r = vr_v2 (-f.z, f.x);
    VrVec2 v = vr_v2 (car->vx, car->vz);
    float vf = vr_v2_dot (v, f), vl = vr_v2_dot (v, r);
    VrSurface was = car->surface;
    car->surface = vr_map_surface (map, car->x, car->z);
    if (car->surface == VR_SURF_SHALLOW && was != VR_SURF_SHALLOW && vr_car_speed (car) > 6.0f)
        car->splashed = true;

    if (car->boost_left > 0.0f)
        car->boost_left = vr_maxf (0.0f, car->boost_left - VR_DT);

    if (!car->airborne) {
        const Feel *s = &feel[car->surface];
        float top = s->top * car->speed_scale, accel = s->accel;
        if (car->boost_left > 0.0f) {
            top *= BOOST_TOP;
            accel *= BOOST_ACCEL;
        }
        if (car->smudge > 0.0f)
            top *= 0.9f;
        float throttle = vr_clampf (in->throttle, 0.0f, 1.0f), brake = vr_clampf (in->brake, 0.0f, 1.0f);
        if (car->boost_left > 0.0f)
            throttle = 1.0f;

        if (brake > 0.0f && vf > 0.5f) {
            vf = vr_maxf (0.0f, vf - 34.0f * brake * VR_DT);
        } else if (brake > 0.0f && throttle < 0.1f) {
            vf = vr_maxf (vf - 13.0f * brake * VR_DT, -9.0f * car->speed_scale);
        } else if (throttle > 0.0f) {
            if (vf < 0.0f)
                vf = vr_minf (0.0f, vf + 26.0f * VR_DT);
            float target = top * throttle;
            if (vf < target)
                vf = vr_minf (target, vf + accel * throttle * VR_DT * (1.0f - 0.55f * vr_maxf (0.0f, vf) / top));
            else
                vf -= (vf - target) * 1.2f * VR_DT;
        } else {
            float drag = (2.5f + 0.03f * vf * vf) * VR_DT;
            vf = vf > 0.0f ? vr_maxf (0.0f, vf - drag) : vr_minf (0.0f, vf + drag);
        }
        if (vf > top)
            vf -= (vf - top) * 3.0f * VR_DT;

        /* steering: none at a standstill, full from 5 units a second, a little less at the top */
        float speed_factor = vr_clampf (vr_absf (vf) / 5.0f, 0.0f, 1.0f) *
                             (1.0f - 0.32f * vr_clampf (vr_absf (vf) / 28.0f, 0.0f, 1.0f));
        bool drift = in->drift && vf > 7.0f;
        float turn = TURN_RATE * (drift ? 1.45f : 1.0f);
        float target_yaw = vr_clampf (in->steer, -1.0f, 1.0f) * turn * speed_factor * (vf >= 0.0f ? 1.0f : -1.0f);
        car->yaw_rate += (target_yaw - car->yaw_rate) * vr_minf (1.0f, 12.0f * VR_DT);

        /* the slide: damped by the grip, much less with the hand brake */
        float k = s->grip * (drift ? 1.4f : 9.0f);
        vl = vl / (1.0f + k * VR_DT);
        if (drift)
            vf -= 1.5f * VR_DT;
        car->drifting = drift && vr_absf (vl) > 2.0f;
        car->slip = vl;
        car->heading = vr_wrap (car->heading + car->yaw_rate * VR_DT);
        car->vx = f.x * vf + r.x * vl;
        car->vz = f.z * vf + r.z * vl;
    } else {
        /* in the air: no grip, a little steering, gravity */
        car->drifting = false;
        car->yaw_rate += (vr_clampf (in->steer, -1.0f, 1.0f) * 1.1f - car->yaw_rate) * vr_minf (1.0f, 4.0f * VR_DT);
        car->heading = vr_wrap (car->heading + car->yaw_rate * VR_DT);
        car->vy -= VR_GRAVITY * VR_DT;
        car->air_time += VR_DT;
    }

    move (car, map);

    float g = vr_map_ground (map, car->x, car->z);
    if (!car->airborne) {
        if (g < car->y - STICK) {
            car->airborne = true;
            car->jumped = true;
            car->vy = 0.0f;
            car->air_time = 0.0f;
            car->y += car->vy * VR_DT;
        } else {
            car->y = g;
        }
    } else {
        car->y += car->vy * VR_DT;
        if (car->y <= g) {
            car->landed = true;
            car->land_speed = -car->vy;
            car->y = g;
            car->vy = 0.0f;
            car->airborne = false;
            car->vx *= 0.96f;
            car->vz *= 0.96f;
            if (vr_map_surface (map, car->x, car->z) == VR_SURF_SHALLOW)
                car->splashed = true;
        }
    }
}
