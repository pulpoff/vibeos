/* test-atlas: map codes go there and back for every region and the seeds' range, a typo is mostly no map, and the
 * codes of neighbouring seeds look nothing alike; the Atlas's thirty maps are each found, have the full course and a
 * target time the AI reaches, longer along each region; stamps follow the times; what opens, opens in order. */
#include "vr-atlas.h"
#include "vr-race.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...)                                                                                              \
    do {                                                                                                              \
        if (!(cond)) {                                                                                                \
            printf ("FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf (__VA_ARGS__);                                                                                     \
            printf ("\n");                                                                                            \
            failures++;                                                                                               \
        }                                                                                                             \
    } while (0)

static void
codes (void)
{
    char code[VR_CODE_LEN + 1], prev[VR_CODE_LEN + 1] = "";
    int tried = 0;
    for (int r = 0; r < VR_N_REGIONS; r++)
        for (uint32_t seed = 0; seed < VR_CODE_SEEDS; seed += 4093 + (uint32_t) r) {
            VrMapId id = { (VrRegion) r, seed }, back;
            CHECK (vr_code_encode (id, code), "no code for %d/%u", r, seed);
            CHECK (strlen (code) == VR_CODE_LEN, "code %s", code);
            CHECK (vr_code_decode (code, &back) && back.region == id.region && back.seed == id.seed,
                   "%s is not %d/%u again", code, r, seed);
            tried++;
        }
    /* the map of the day's seeds, and neighbours unalike */
    VrMapId day = { VR_REGION_OPEN, 20261221 }, back;
    CHECK (vr_code_encode (day, code), "no code for the day");
    printf ("map of the day 20261221: %s\n", code);
    for (uint32_t seed = 100; seed < 110; seed++) {
        vr_code_encode ((VrMapId) { VR_REGION_OPEN, seed }, code);
        int same = 0;
        for (int i = 0; i < VR_CODE_LEN && prev[0]; i++)
            same += code[i] == prev[i];
        CHECK (same <= 3, "%s and %s alike", prev, code);
        memcpy (prev, code, sizeof code);
    }
    /* how it is typed: either case, spaces and dashes */
    vr_code_encode (day, code);
    char typed[32];
    snprintf (typed, sizeof typed, " %c%c%c-%c%c%c ", code[0] + 32, code[1] + 32, code[2], code[3], code[4] + 32, code[5]);
    CHECK (vr_code_decode (typed, &back) && back.seed == day.seed, "'%s' not read", typed);
    CHECK (!vr_code_decode ("ABCDE", &back), "five letters read");
    CHECK (!vr_code_decode ("ABCDEFG", &back), "seven letters read");
    CHECK (!vr_code_decode ("ABC1EF", &back), "a digit read");
    CHECK (!vr_code_encode ((VrMapId) { VR_REGION_OPEN, VR_CODE_SEEDS }, code), "a seed too big encoded");
    /* one letter wrong: how often still some map */
    int valid = 0, typos = 0;
    vr_code_encode ((VrMapId) { VR_REGION_MEADOW, 12345 }, code);
    for (int i = 0; i < VR_CODE_LEN; i++)
        for (char ch = 'A'; ch <= 'Z'; ch++) {
            if (ch == code[i])
                continue;
            char t[VR_CODE_LEN + 1];
            memcpy (t, code, sizeof t);
            t[i] = ch;
            valid += vr_code_decode (t, &back);
            typos++;
        }
    printf ("%d codes there and back; %d of %d one-letter typos still a map\n", tried, valid, typos);
    CHECK (valid < typos * 3 / 4, "typos too often a map");
}

static void
atlas (void)
{
    for (int r = VR_REGION_MEADOW; r <= VR_REGION_HIGHLAND; r++) {
        float last = 0.0f;
        for (int i = 0; i < VR_ATLAS_MAPS; i++) {
            VrMapId id = vr_atlas_map ((VrRegion) r, i);
            VrRegion fr;
            int fi;
            CHECK (vr_atlas_find (id, &fr, &fi) && (int) fr == r && fi == i, "region %d map %d not found", r, i);
            VrMap *map = vr_map_new_in (id.seed, id.region);
            float target = vr_race_target_time (map, id.seed);
            char code[VR_CODE_LEN + 1];
            vr_code_encode (id, code);
            printf ("region %d map %d (seed %u, %s): %d pins, target %.1f s\n", r, i + 1, id.seed, code, map->n_pins,
                    target);
            CHECK (map->n_pins == 9, "region %d map %d: %d pins", r, i + 1, map->n_pins);
            CHECK (target > 30.0f && target < 130.0f, "region %d map %d: target %.1f s", r, i + 1, target);
            /* each region's maps take longer and longer: a change to the cars or the AI that upsets it re-sorts the
             * Atlas's table (vr-atlas.c), a map's code and stamps go with its seed */
            CHECK (target >= last, "region %d map %d: %.1f s, shorter than the one before (%.1f s)", r, i + 1, target,
                   last);
            last = target;
            vr_map_free (map);
        }
    }
    CHECK (!vr_atlas_find ((VrMapId) { VR_REGION_OPEN, 3 }, NULL, NULL), "an open map in the Atlas");
}

static void
stamps (void)
{
    float t[3];
    vr_stamp_times (60.0f, t);
    CHECK (t[0] > t[1] && t[1] > t[2] && t[2] >= 60.0f, "stamp times %.1f %.1f %.1f", t[0], t[1], t[2]);
    CHECK (vr_stamps_for (t[2], t) == 3, "the third stamp's time");
    CHECK (vr_stamps_for (t[1] + 0.05f, t) == 1, "just over the second");
    CHECK (vr_stamps_for (t[0] + 1.0f, t) == 0, "over the first");
    CHECK (vr_stamps_for (0.0f, t) == 0, "no time");
    for (int r = VR_REGION_MEADOW + 1; r <= VR_REGION_HIGHLAND; r++)
        CHECK (vr_unlock_region ((VrRegion) r) > vr_unlock_region ((VrRegion) (r - 1)), "regions out of order");
    CHECK (vr_unlock_region (VR_REGION_MEADOW) == 0 && vr_unlock_style (0) == 0 && vr_unlock_body (0) == 0 &&
           vr_unlock_colour (0) == 0 && vr_unlock_pattern (1) == 0, "the player's first car or map not open");
    CHECK (vr_unlock_region (VR_REGION_HIGHLAND) <= VR_ATLAS_STAMPS, "the last region out of reach");
}

int
main (void)
{
    codes ();
    stamps ();
    atlas ();
    printf (failures ? "%d failures\n" : "all good\n", failures);
    return failures ? 1 : 0;
}
