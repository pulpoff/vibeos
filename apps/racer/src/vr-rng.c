/* vr-rng: seeded random numbers, hashes and value noise (vr-rng.h). */
#include "vr-rng.h"

#include "vr-math.h"

#include <string.h>

uint64_t
vr_mix64 (uint64_t x)
{
    x ^= x >> 30;
    x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27;
    x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return x;
}

uint64_t
vr_hash_bytes (uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = data;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

uint64_t
vr_hash_float (uint64_t h, float v)
{
    uint32_t bits;
    if (v == 0.0f)
        v = 0.0f;   /* -0 and +0 alike */
    memcpy (&bits, &v, sizeof bits);
    uint8_t b[4] = { (uint8_t) bits, (uint8_t) (bits >> 8), (uint8_t) (bits >> 16), (uint8_t) (bits >> 24) };
    return vr_hash_bytes (h, b, 4);
}

uint64_t
vr_hash_int (uint64_t h, int64_t v)
{
    uint8_t b[8];
    for (int i = 0; i < 8; i++)
        b[i] = (uint8_t) ((uint64_t) v >> (8 * i));
    return vr_hash_bytes (h, b, 8);
}

void
vr_rng_init (VrRng *rng, uint64_t seed, const char *stream)
{
    rng->state = vr_mix64 (vr_hash_bytes (seed ^ 0x9e3779b97f4a7c15ull, stream, strlen (stream)));
}

uint64_t
vr_rng_next (VrRng *rng)
{
    rng->state += 0x9e3779b97f4a7c15ull;
    return vr_mix64 (rng->state);
}

float
vr_rng_float (VrRng *rng)
{
    return (float) (vr_rng_next (rng) >> 40) * (1.0f / 16777216.0f);
}

float
vr_rng_range (VrRng *rng, float lo, float hi)
{
    return lo + (hi - lo) * vr_rng_float (rng);
}

int
vr_rng_int (VrRng *rng, int n)
{
    return n <= 1 ? 0 : (int) ((vr_rng_next (rng) >> 33) % (uint64_t) n);
}

static float
lattice (uint64_t seed, int32_t i, int32_t j)
{
    uint64_t h = vr_mix64 (seed ^ ((uint64_t) (uint32_t) i * 0x9e3779b97f4a7c15ull) ^
                           ((uint64_t) (uint32_t) j * 0xc2b2ae3d27d4eb4full));
    return (float) (h >> 40) * (1.0f / 16777216.0f);
}

float
vr_noise2 (uint64_t seed, float x, float z)
{
    float fx = floorf (x), fz = floorf (z);
    int32_t i = (int32_t) fx, j = (int32_t) fz;
    float tx = vr_smooth (x - fx), tz = vr_smooth (z - fz);
    float a = lattice (seed, i, j), b = lattice (seed, i + 1, j);
    float c = lattice (seed, i, j + 1), d = lattice (seed, i + 1, j + 1);
    return vr_lerpf (vr_lerpf (a, b, tx), vr_lerpf (c, d, tx), tz);
}

float
vr_fbm2 (uint64_t seed, float x, float z, int octaves, float gain)
{
    float sum = 0.0f, weight = 1.0f, total = 0.0f;
    for (int o = 0; o < octaves; o++) {
        sum += weight * vr_noise2 (seed + (uint64_t) o * 0x632be59bd9b4e019ull, x, z);
        total += weight;
        weight *= gain;
        x = x * 2.0f + 17.31f;
        z = z * 2.0f - 9.73f;
    }
    return sum / total;
}
