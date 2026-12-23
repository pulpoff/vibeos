/* test-music: the music from a seed (vr-music.h): the same seed the same music, sample for sample; tempos in 84 ..
 * 110; no sample out of bounds, none silent for long while it plays; the pieces differ from seed to seed; and it
 * costs little. */
#include "vr-music.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RATE 48000
#define SECONDS 20

static int failures;

static void
check (int ok, const char *what, double value)
{
    if (!ok) {
        printf ("FAIL %s (%g)\n", what, value);
        failures++;
    }
}

/* renders `seconds` at `level`, returns the samples' hash; peak and RMS out */
static unsigned long long
render (uint64_t seed, int level, int seconds, float *peak, float *rms, float *bpm, int *root, float *quiet)
{
    VrMusic m;
    vr_music_init (&m, RATE);
    vr_music_want (&m, seed, level, false);
    unsigned long long h = 1469598103934665603ull;
    double sum = 0;
    float p = 0;
    int run = 0, longest = 0;
    long n = (long) seconds * RATE;
    for (long i = 0; i < n; i++) {
        float s = vr_music_sample (&m);
        if (!isfinite (s)) {
            check (0, "a sample that is not a number", i);
            break;
        }
        uint32_t bits;
        memcpy (&bits, &s, 4);
        h = (h ^ bits) * 1099511628211ull;
        sum += (double) s * s;
        p = fmaxf (p, fabsf (s));
        /* after the fade in: silence (under -60 dB) for long? */
        if (i > RATE && fabsf (s) < 0.001f)
            run++;
        else {
            longest = run > longest ? run : longest;
            run = 0;
        }
    }
    *peak = p;
    *rms = (float) sqrt (sum / (double) n);
    *bpm = vr_music_bpm (&m);
    *root = vr_music_root (&m);
    *quiet = (float) (run > longest ? run : longest) / RATE;
    return h;
}

int
main (void)
{
    int bpms[12], roots[12];
    clock_t t0 = clock ();
    for (int k = 0; k < 12; k++) {
        uint64_t seed = 1000003ull * (uint64_t) (k + 1) + 20261221ull;
        float peak, rms, bpm, quiet;
        int root;
        unsigned long long a = render (seed, 1, SECONDS, &peak, &rms, &bpm, &root, &quiet);
        float peak2, rms2, bpm2, quiet2;
        int root2;
        unsigned long long b = render (seed, 1, SECONDS, &peak2, &rms2, &bpm2, &root2, &quiet2);
        printf ("seed %llu: %.0f bpm, root %d, peak %.3f, rms %.4f, longest quiet %.2f s\n", (unsigned long long) seed,
                bpm, root, peak, rms, quiet);
        check (a == b, "the same seed, other samples", k);
        check (bpm >= 84 && bpm <= 110, "a tempo out of 84 .. 110", bpm);
        check (peak < 0.9f, "too loud", peak);
        check (rms > 0.01f && rms < 0.3f, "the level", rms);
        check (quiet < 0.6f, "silent too long while playing", quiet);
        bpms[k] = (int) bpm;
        roots[k] = root;
    }
    double cpu = (double) (clock () - t0) / CLOCKS_PER_SEC;
    int distinct = 0;
    for (int i = 0; i < 12; i++) {
        int seen = 0;
        for (int j = 0; j < i; j++)
            seen |= bpms[j] == bpms[i] && roots[j] == roots[i];
        distinct += !seen;
    }
    check (distinct >= 8, "too few different pieces", distinct);
    /* 24 renders of 20 s: well under real time */
    double per_second = cpu / (24.0 * SECONDS);
    printf ("%.2f ms of CPU a second of music\n", per_second * 1000.0);
    /* (under emulation, VIBEOS_TEST_EMULATED: the arm64 package build under qemu-user, the CPU time says nothing) */
    if (!getenv ("VIBEOS_TEST_EMULATED"))
        check (per_second < 0.05, "too slow", per_second);

    /* the menu, the last stretch, a pause: all within bounds */
    for (int level = 0; level <= 3; level++) {
        float peak, rms, bpm, quiet;
        int root;
        render (77, level, 8, &peak, &rms, &bpm, &root, &quiet);
        printf ("level %d: peak %.3f, rms %.4f\n", level, peak, rms);
        check (peak < 0.9f && rms > 0.002f, "a level's loudness", level);
    }
    if (failures)
        printf ("%d failed\n", failures);
    return failures ? 1 : 0;
}
