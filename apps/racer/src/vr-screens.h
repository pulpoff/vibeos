/* vr-screens: the paper cards over the map: the start menu, the Atlas (its regions, a region's maps, a map), the
 * garage, a map code, the options, the pause card, the results, and the note shown while a map is drawn. GTK widgets
 * (vr-game.c lays them over the GtkGLArea), so the keyboard, a screen reader and the shell's back gesture work on them
 * as on any app: the button the gesture presses is the one named "Back" (each card's arrow at its top left: resume on
 * the pause card, the card before on the others); on the menu there is none, so the gesture leaves the app. */
#pragma once

#include "vr-atlas.h"
#include "vr-pad.h"
#include "vr-race.h"

#include <gtk/gtk.h>

/* how the game is played, for what the cards say of the controls */
typedef enum {
    VR_INPUT_TOUCH,
    VR_INPUT_KEYS,
    VR_INPUT_PAD,
} VrInput;

/* where the cards are: a phone's or a tablet's screen, a television (the menu rows of big cards, the buttons side by
 * side), a television at its own scale (all of it larger too: .vr-tv) */
typedef enum {
    VR_LOOK_HANDHELD,
    VR_LOOK_TV,
    VR_LOOK_TV_LARGE,
} VrLook;

/* where a card's button goes (a and b as said) */
typedef enum {
    VR_GO_MENU,
    VR_GO_ATLAS,
    VR_GO_REGION,                       /* a: the region */
    VR_GO_MAP,                          /* a: the region, b: the map's index */
    VR_GO_RACE_MAP,                     /* race the map card's map */
    VR_GO_GARAGE,
    VR_GO_CODE,
    VR_GO_OPTIONS,
    VR_GO_NEXT_MAP,                     /* the results': the Atlas's next map */
    VR_GO_COPY_CODE,                    /* the map's code to the clipboard */
} VrGo;

/* a setting a card changes */
typedef enum {
    VR_SET_SKILL,                       /* VrSkill */
    VR_SET_STYLE,                       /* VrStyle */
    VR_SET_MUSIC,                       /* 0 off, 1 on */
    VR_SET_OPACITY,                     /* the touch controls': 0 faint, 1 medium, 2 clear */
    VR_SET_BODY,
    VR_SET_COLOUR,
    VR_SET_PATTERN,
} VrSet;

typedef struct {
    void (*quick) (void *user);
    void (*daily) (void *user);
    /* the cars race by themselves, map after map, until a touch, a key or a button */
    void (*demo) (void *user);
    void (*resume) (void *user);
    void (*restart) (void *user);
    void (*quit_race) (void *user);
    void (*again) (void *user);
    void (*new_map) (void *user);
    void (*menu) (void *user);
    void (*go) (void *user, VrGo where, int a, int b);
    void (*set) (void *user, VrSet what, int value);
    /* race the map of a code typed in: false if it is no map's */
    bool (*code) (void *user, const char *text);
} VrScreenActions;

/* the regions' names, and an Atlas map's ("Meadow Hills 3") */
const char *vr_region_name   (VrRegion region);
char       *vr_atlas_map_name (VrRegion region, int index);
/* 1:02.3 */
char       *vr_time_text     (float seconds);

typedef struct {
    const char *daily_date;
    float daily_best;                   /* today's best on the map of the day, 0 none */
    int stamps;                         /* on the Atlas's maps */
    bool compact;                       /* a short screen (a phone on its side): the buttons two by two, the
                                         * controls not explained */
} VrMenuInfo;
GtkWidget *vr_screen_menu    (const VrScreenActions *a, void *user, VrLook look, const VrMenuInfo *info);

typedef struct {
    int stamps;
    int region_stamps[VR_ATLAS_REGIONS];
} VrAtlasInfo;
GtkWidget *vr_screen_atlas   (const VrScreenActions *a, void *user, VrLook look, const VrAtlasInfo *info);

typedef struct {
    VrRegion region;
    int stamps[VR_ATLAS_MAPS];
    float best[VR_ATLAS_MAPS];          /* 0 none */
    int focus;                          /* the map to focus first */
} VrRegionInfo;
GtkWidget *vr_screen_region  (const VrScreenActions *a, void *user, VrLook look, const VrRegionInfo *info);

/* a map before its race: the Atlas's (its back goes to its region) or any other */
typedef struct {
    const char *title;
    const char *code;
    bool atlas;
    VrRegion region;
    int stamps;
    float best;                         /* 0 none */
    float times[3];                     /* the stamps' times; 0: still being worked out */
} VrMapInfo;
GtkWidget *vr_screen_map     (const VrScreenActions *a, void *user, VrLook look, const VrMapInfo *info);
/* the stamps' times, once the AI has driven the map */
void       vr_screen_map_set_times (GtkWidget *screen, const float times[3]);

typedef struct {
    int body, colour, pattern;
    int stamps;
} VrGarageInfo;
GtkWidget *vr_screen_garage  (const VrScreenActions *a, void *user, VrLook look, const VrGarageInfo *info);

GtkWidget *vr_screen_code    (const VrScreenActions *a, void *user, VrLook look);
/* a pad's direction on the code card: up and down turn the letter at the cursor, left and right move along the
 * letters; true if it was used so (false: the focus moves on, as on any card) */
bool       vr_screen_code_pad (GtkWidget *screen, VrPadButton button);

typedef struct {
    VrSkill skill;
    int style;
    bool music;
    int opacity;                        /* -1: no touch controls row */
    int stamps;
} VrOptionsInfo;
GtkWidget *vr_screen_options (const VrScreenActions *a, void *user, VrLook look, const VrOptionsInfo *info);

/* `title` "Paused" or another reason; `note` under it, or NULL; `code` the map's, or NULL; `opacity` the touch
 * controls' level with a row to change it, or -1 for none */
GtkWidget *vr_screen_pause   (const VrScreenActions *a, void *user, VrLook look, const char *title, const char *note,
                              const char *code, int opacity);

typedef struct {
    const char *map_label;              /* "Map of the day, 21 December" */
    const char *code;
    int stamps;                         /* earned in this race, 0 .. 3; -1 no stamps (no times) */
    float times[3];
    float best;                         /* the best before this race, 0 none */
    bool new_best;
    bool next_map;                      /* the Atlas's next map */
    bool new_map;                       /* another random map */
    const char *opened;                 /* what the stamps opened, or NULL */
} VrResultsInfo;
GtkWidget *vr_screen_results (const VrScreenActions *a, void *user, VrLook look, const VrRace *race,
                              const VrResultsInfo *info);
GtkWidget *vr_screen_note    (const char *text);
/* what a card shows of the controls: the menu how to drive, each card a pad's buttons for choose and back */
void       vr_screen_set_input (GtkWidget *screen, VrLook look, VrInput input, VrPadFamily family, bool triggers);

/* the cars' names in the results: the player is "You" */
const char *vr_car_name      (const VrRace *race, int k);
/* a small round swatch of a car's colour and pattern */
GtkWidget  *vr_car_swatch    (int colour, int pattern, int size);
/* a row of three stamps, `earned` of them inked */
GtkWidget  *vr_stamps_new    (int earned, int size);
