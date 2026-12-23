/* vr-atlas: map codes, the Atlas's maps, stamps and what they open (vr-atlas.h). */
#include "vr-atlas.h"

#include <math.h>
#include <string.h>

/* 26⁶ codes; a map's number (region · 2²⁵ + seed) times A plus B modulo 26⁶ is its code's, A coprime to 26 */
#define CODES 308915776ull
#define MUL 97137761ull
#define MUL_INV 133461729ull
#define ADD 123456789ull

bool
vr_code_encode (VrMapId id, char out[VR_CODE_LEN + 1])
{
    out[0] = 0;
    if (id.seed >= VR_CODE_SEEDS || id.region >= VR_N_REGIONS)
        return false;
    uint64_t v = (uint64_t) id.region * VR_CODE_SEEDS + id.seed;
    uint64_t c = (v * MUL + ADD) % CODES;
    for (int i = VR_CODE_LEN - 1; i >= 0; i--) {
        out[i] = (char) ('A' + c % 26);
        c /= 26;
    }
    out[VR_CODE_LEN] = 0;
    return true;
}

bool
vr_code_decode (const char *text, VrMapId *id)
{
    uint64_t c = 0;
    int n = 0;
    for (const char *p = text; p && *p; p++) {
        char ch = *p;
        if (ch == ' ' || ch == '-')
            continue;
        if (ch >= 'a' && ch <= 'z')
            ch = (char) (ch - 'a' + 'A');
        if (ch < 'A' || ch > 'Z' || n == VR_CODE_LEN)
            return false;
        c = c * 26 + (uint64_t) (ch - 'A');
        n++;
    }
    if (n != VR_CODE_LEN)
        return false;
    uint64_t v = ((c + CODES - ADD) % CODES) * MUL_INV % CODES;
    if (v >= (uint64_t) VR_N_REGIONS * VR_CODE_SEEDS)
        return false;
    id->region = (VrRegion) (v / VR_CODE_SEEDS);
    id->seed = (uint32_t) (v % VR_CODE_SEEDS);
    return true;
}

/* the Atlas's seeds, picked from the generator's maps for a course of the full eight pins, roads to follow and
 * shortcuts to take, and a time that grows along each region (tools: dev/atlas-pick.c in the branch's work folder) */
static const uint32_t atlas[VR_ATLAS_REGIONS][VR_ATLAS_MAPS] = {
    { 3, 12, 15, 2, 20, 14 },           /* Meadow Hills */
    { 17, 22, 16, 13, 5, 20 },          /* River Delta */
    { 10, 2, 22, 20, 23, 18 },          /* Dune Coast */
    { 20, 18, 13, 14, 9, 22 },          /* Lake Country */
    { 3, 20, 22, 2, 8, 17 },            /* Highland Steps */
};

VrMapId
vr_atlas_map (VrRegion region, int index)
{
    int r = (int) region - (int) VR_REGION_MEADOW;
    if (r < 0 || r >= VR_ATLAS_REGIONS || index < 0 || index >= VR_ATLAS_MAPS)
        return (VrMapId) { VR_REGION_OPEN, 1 };
    return (VrMapId) { region, atlas[r][index] };
}

bool
vr_atlas_find (VrMapId id, VrRegion *region, int *index)
{
    int r = (int) id.region - (int) VR_REGION_MEADOW;
    if (r < 0 || r >= VR_ATLAS_REGIONS)
        return false;
    for (int i = 0; i < VR_ATLAS_MAPS; i++)
        if (atlas[r][i] == id.seed) {
            if (region)
                *region = id.region;
            if (index)
                *index = i;
            return true;
        }
    return false;
}

void
vr_stamp_times (float target, float times[3])
{
    static const float share[3] = { 1.35f, 1.15f, 1.0f };
    for (int i = 0; i < 3; i++)
        times[i] = ceilf (target * share[i] * 10.0f) / 10.0f;
}

int
vr_stamps_for (float time, const float times[3])
{
    if (!(time > 0.0f))
        return 0;
    int stamps = 0;
    for (int i = 0; i < 3; i++)
        if (time <= times[i] + 1e-4f)
            stamps = i + 1;
    return stamps;
}

int
vr_unlock_region (VrRegion region)
{
    static const int need[VR_ATLAS_REGIONS] = { 0, 6, 15, 27, 42 };
    int r = (int) region - (int) VR_REGION_MEADOW;
    return r >= 0 && r < VR_ATLAS_REGIONS ? need[r] : 0;
}

int
vr_unlock_style (int style)
{
    static const int need[4] = { 0, 8, 20, 36 };        /* Day atlas, Sepia, Winter, Blueprint */
    return style >= 0 && style < 4 ? need[style] : 0;
}

int
vr_unlock_body (int body)
{
    static const int need[4] = { 0, 10, 3, 24 };        /* buggy, van, roadster, bubble */
    return body >= 0 && body < 4 ? need[body] : 0;
}

int
vr_unlock_colour (int colour)
{
    static const int need[6] = { 0, 0, 5, 0, 12, 18 };  /* orange, blue, amber, green, violet, pink */
    return colour >= 0 && colour < 6 ? need[colour] : 0;
}

int
vr_unlock_pattern (int pattern)
{
    static const int need[4] = { 0, 0, 7, 16 };         /* plain, stripe, dots, zigzag */
    return pattern >= 0 && pattern < 4 ? need[pattern] : 0;
}
