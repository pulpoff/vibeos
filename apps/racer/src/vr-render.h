/* vr-render: draws a race on its paper map with OpenGL ES 3.0.
 *
 * The scene goes into a multisampled framebuffer of its own, at a fraction of the screen's pixels when the device
 * is slow (the view lowers it, vr-view.c), and is then stretched onto the GtkGLArea's; the heads-up display
 * (vr-hud.c) is drawn over it at the screen's own resolution.
 *
 * The camera looks down at about 58 degrees and turns course-up: the screen's up follows the way to the next pin,
 * slowly, not the car's every twitch. It pulls back a little with speed. All of this is the view's, not the race's:
 * nothing drawn feeds back into the simulation.
 *
 * The ground's detail comes from a texture made with the map (how deep the water, how near a road, how wooded, light
 * and dark patches) and one of the wheels' marks, drawn into as cars slide; the water moves, rings spread where cars
 * go through it, trees and grass tufts sway. Tufts are drawn per tile in view, fewer when the scene is drawn at fewer
 * pixels or seen from further off. */
#pragma once

#include "vr-gl.h"
#include "vr-race.h"

typedef struct VrRender VrRender;

/* a car where it is drawn: between two steps of the race, its body leaning on its springs */
typedef struct {
    float x, z, y, heading;
    float pitch, roll;
    float steer;                        /* the front wheels' angle, radians, + to the right */
    float spin;                         /* the wheels' turn, radians, growing going forward */
    float dust;                         /* 0 .. 1: how thick the puffs behind it */
    int dust_kind;                      /* VrDust */
} VrPose;

typedef enum {
    VR_DUST_ROAD,                       /* a drift's paper dust */
    VR_DUST_MEADOW,
    VR_DUST_SAND,
    VR_DUST_INK,                        /* boosting: ink from the exhaust */
    VR_DUST_WATER,                      /* spray */
} VrDust;

typedef struct {
    float tx, tz, ty;                   /* what the camera looks at */
    float yaw;                          /* the screen's up, a heading */
    float span;                         /* how many units the screen's shorter side shows round the target */
    float speed;                        /* the followed car's speed, smoothed */
    float place;                        /* where the car sits: 1 low on the screen (racing), -1 high (over a card) */
    bool ready;
    /* the whole map: how far the view has gone out to the course (0 .. 1, the game's), and where that is */
    float peek;
    float ox, oz, ospan;
} VrCamera;

typedef struct {
    const VrRace *race;
    VrPose poses[VR_CARS];
    int focus;                          /* the car followed, whose pins are shown */
    float clock;                        /* seconds, for what moves on its own (the pin's ring) */
} VrFrame;

VrRender *vr_render_new        (void);
void      vr_render_free       (VrRender *r);
/* builds and uploads a map's meshes (some 50-150 ms) */
void      vr_render_set_map    (VrRender *r, const VrMap *map);
/* the wheels' marks on the ground and the rings on the water wiped: a new race */
void      vr_render_clear_marks (VrRender *r);
/* the share of the screen's pixels the scene is drawn at, 0.4 .. 1 */
void      vr_render_set_scale  (VrRender *r, float scale);
float     vr_render_get_scale  (VrRender *r);
/* for the frame rate's log (RACER_FPS=3): the scene and its way onto the screen (its resolve and its upscale) each
 * waited for (glFinish) and timed, CPU and GPU, in milliseconds: the last frame's */
void      vr_render_time_passes (VrRender *r, bool on);
void      vr_render_pass_times (const VrRender *r, double *scene_ms, double *onto_ms);

void      vr_camera_update     (VrCamera *cam, const VrFrame *f, int width, int height, float dt);
/* draws the scene into `target` (the GtkGLArea's framebuffer), width × height pixels */
void      vr_render_draw       (VrRender *r, const VrFrame *f, const VrCamera *cam, int width, int height,
                                GLuint target);
/* cars on bare paper (the garage): up to eight, where their poses put them, seen from `yaw` and `pitch` down */
typedef struct {
    int n;
    VrPose poses[8];
    int body[8], colour[8], pattern[8];
    float tx, tz;                       /* what the camera looks at */
    float yaw, pitch;
    float span;                         /* units across the screen's shorter side */
} VrShowroom;
void      vr_render_draw_showroom (VrRender *r, const VrShowroom *showroom, int width, int height, GLuint target);
/* the last frame's view-projection, for the display's marks over things */
VrMat4    vr_render_view_proj  (VrRender *r);
