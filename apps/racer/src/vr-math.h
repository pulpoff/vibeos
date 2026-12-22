/* vr-math: the simulation's arithmetic, the same on every device.
 *
 * A map of the day and a race must come out bit for bit the same on an x86-64 desk, an Exynos phone and a Snapdragon
 * tablet. IEEE-754 single precision gives that for +, -, *, / and sqrt as long as nothing is fused or reordered: the
 * project builds with -ffp-contract=off and never with -ffast-math. libm's sinf, cosf and atan2f are not the same
 * code on every architecture, so the simulation uses the polynomials below instead; the renderer may use libm. And
 * the order a call's arguments are worked out in is the compiler's (gcc takes them right to left on amd64, left to
 * right on arm64): two random draws are never two arguments of one call, nor two terms of one expression. */
#pragma once

#include <math.h>
#include <stdint.h>

#define VR_PI 3.14159265358979f
#define VR_TAU 6.28318530717959f

typedef struct {
    float x, z;
} VrVec2;

static inline VrVec2 vr_v2 (float x, float z) { VrVec2 v = { x, z }; return v; }
static inline VrVec2 vr_v2_add (VrVec2 a, VrVec2 b) { return vr_v2 (a.x + b.x, a.z + b.z); }
static inline VrVec2 vr_v2_sub (VrVec2 a, VrVec2 b) { return vr_v2 (a.x - b.x, a.z - b.z); }
static inline VrVec2 vr_v2_scale (VrVec2 a, float s) { return vr_v2 (a.x * s, a.z * s); }
static inline float vr_v2_dot (VrVec2 a, VrVec2 b) { return a.x * b.x + a.z * b.z; }
static inline float vr_v2_cross (VrVec2 a, VrVec2 b) { return a.x * b.z - a.z * b.x; }
static inline float vr_v2_len2 (VrVec2 a) { return a.x * a.x + a.z * a.z; }
static inline float vr_v2_len (VrVec2 a) { return sqrtf (a.x * a.x + a.z * a.z); }
static inline VrVec2 vr_v2_norm (VrVec2 a)
{
    float l = vr_v2_len (a);
    return l > 1e-6f ? vr_v2_scale (a, 1.0f / l) : vr_v2 (1.0f, 0.0f);
}

static inline float vr_clampf (float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline float vr_lerpf (float a, float b, float t) { return a + (b - a) * t; }
static inline float vr_minf (float a, float b) { return a < b ? a : b; }
static inline float vr_maxf (float a, float b) { return a > b ? a : b; }
static inline float vr_absf (float a) { return a < 0.0f ? -a : a; }
static inline int vr_clampi (int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
static inline int vr_mini (int a, int b) { return a < b ? a : b; }
static inline int vr_maxi (int a, int b) { return a > b ? a : b; }
static inline float vr_smooth (float t) { return t * t * (3.0f - 2.0f * t); }

/* sin and cos on [-pi/4, pi/4] (Cephes' single-precision coefficients) */
static inline float
vr_sin_kernel (float x)
{
    float x2 = x * x;
    return x + x * x2 * (-1.6666654611e-1f + x2 * (8.3321608736e-3f + x2 * -1.9515295891e-4f));
}

static inline float
vr_cos_kernel (float x)
{
    float x2 = x * x;
    return 1.0f - 0.5f * x2 + x2 * x2 * (4.166664568298827e-2f + x2 * (-1.388731625493765e-3f +
                                                                       x2 * 2.443315711809948e-5f));
}

/* sin and cos of any angle: the nearest quarter turn off, then the kernel */
static inline float
vr_sin (float x)
{
    float q = floorf (x * 0.636619772367581f + 0.5f);
    float r = (x - q * 1.5703125f) - q * 4.8382679e-4f;
    switch ((int) q & 3) {
    case 0: return vr_sin_kernel (r);
    case 1: return vr_cos_kernel (r);
    case 2: return -vr_sin_kernel (r);
    default: return -vr_cos_kernel (r);
    }
}

static inline float vr_cos (float x) { return vr_sin (x + 1.5707963267949f); }

/* atan on [-1, 1] (a minimax polynomial in t², error under 1e-5) and atan2 by octant */
static inline float
vr_atan_unit (float t)
{
    float t2 = t * t;
    return t * (0.99997726f + t2 * (-0.33262347f + t2 * (0.19354346f + t2 * (-0.11643287f +
                                                                       t2 * (0.05265332f + t2 * -0.01172120f)))));
}

static inline float
vr_atan2 (float z, float x)
{
    float ax = vr_absf (x), az = vr_absf (z);
    if (ax == 0.0f && az == 0.0f)
        return 0.0f;
    float a = az <= ax ? vr_atan_unit (az / ax) : 1.5707963267949f - vr_atan_unit (ax / az);
    if (x < 0.0f)
        a = VR_PI - a;
    return z < 0.0f ? -a : a;
}

/* an angle brought into [-pi, pi) */
static inline float
vr_wrap (float a)
{
    return a - VR_TAU * floorf ((a + VR_PI) * (1.0f / VR_TAU));
}

static inline VrVec2 vr_dir (float a) { return vr_v2 (vr_cos (a), vr_sin (a)); }
