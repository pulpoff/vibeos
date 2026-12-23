/* vr-atlas: which map is which, and what a player has earned on them. No GTK: the tests use it as the game does.
 *
 * A map is a region and a seed (vr-map.h): the open country with the date for the map of the day, with a random seed
 * for a quick race, or one of the Atlas's thirty maps, six in each of its five regions. Any map has a code of six
 * letters to send a friend: the region and the seed, scrambled so that maps next to each other have codes nothing
 * alike, and about a third of all six-letter words are no map at all (a typo is caught more often than not).
 *
 * The stamps: when a race's map is made, the sharpest AI drives it alone (vr_race_target_time); one stamp for
 * finishing within 35% more than its time, two within 15% more, three for matching it. Stamps on the
 * Atlas's maps open its next regions, the map styles, and the garage's bodies, colours and patterns. */
#pragma once

#include "vr-map.h"

#include <stdbool.h>
#include <stdint.h>

#define VR_CODE_LEN 6
#define VR_CODE_SEEDS (1u << 25)        /* a code's seed is under this */
#define VR_ATLAS_REGIONS 5              /* VR_REGION_MEADOW .. VR_REGION_HIGHLAND */
#define VR_ATLAS_MAPS 6                 /* in each */
#define VR_ATLAS_STAMPS (VR_ATLAS_REGIONS * VR_ATLAS_MAPS * 3)

typedef struct {
    VrRegion region;
    uint32_t seed;
} VrMapId;

/* the code, six capitals and a NUL; false (and no code) for a seed of VR_CODE_SEEDS or more */
bool     vr_code_encode   (VrMapId id, char out[VR_CODE_LEN + 1]);
/* the map of a code: its letters in either case, spaces and dashes between them ignored; false if it is not six
 * letters or no map's */
bool     vr_code_decode   (const char *text, VrMapId *id);

/* the Atlas's map `index` (0 .. 5) in `region` (VR_REGION_MEADOW .. VR_REGION_HIGHLAND) */
VrMapId  vr_atlas_map     (VrRegion region, int index);
/* whether a map is one of the Atlas's, and which */
bool     vr_atlas_find    (VrMapId id, VrRegion *region, int *index);

/* the times for one, two and three stamps, from the target time: rounded up to a tenth */
void     vr_stamp_times   (float target, float times[3]);
/* the stamps a time earns (0 .. 3); a race not finished earns none */
int      vr_stamps_for    (float time, const float times[3]);

/* the stamps on the Atlas's maps it takes to open each thing (0: open from the start) */
int      vr_unlock_region  (VrRegion region);
int      vr_unlock_style   (int style);         /* VrStyle */
int      vr_unlock_body    (int body);
int      vr_unlock_colour  (int colour);
int      vr_unlock_pattern (int pattern);
