/* vr-rng: seeded random numbers, hashes and value noise, the same on every device (vr-math.h).
 *
 * Everything a map has comes from one 64-bit seed: each part of the generator takes its own stream
 * (vr_rng_init (&rng, seed, "trees")), so changing how one part draws never moves another. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t state;
} VrRng;

/* a stream of seed for the part named `stream` */
void     vr_rng_init  (VrRng *rng, uint64_t seed, const char *stream);
uint64_t vr_rng_next  (VrRng *rng);
/* in [0, 1), 24 bits: exact in a float */
float    vr_rng_float (VrRng *rng);
/* in [lo, hi) */
float    vr_rng_range (VrRng *rng, float lo, float hi);
/* in [0, n) */
int      vr_rng_int   (VrRng *rng, int n);

/* SplitMix64's finaliser: a 64-bit value scrambled */
uint64_t vr_mix64     (uint64_t x);
/* FNV-1a over bytes, continued from h (start with VR_HASH_START) */
#define VR_HASH_START 0xcbf29ce484222325ull
uint64_t vr_hash_bytes (uint64_t h, const void *data, size_t n);
uint64_t vr_hash_float (uint64_t h, float v);
uint64_t vr_hash_int   (uint64_t h, int64_t v);

/* value noise in [0, 1): smooth, period-free, on a lattice of 1, from the seed */
float    vr_noise2     (uint64_t seed, float x, float z);
/* octaves of it, each twice as fine at `gain` the weight, normalised back to [0, 1) */
float    vr_fbm2       (uint64_t seed, float x, float z, int octaves, float gain);
