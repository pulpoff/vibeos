/* vr-screens: the paper cards over the map: the start menu, the pause card, the results, and the note shown while a
 * map is drawn. GTK widgets (vr-game.c lays them over the GtkGLArea), so the keyboard, a screen reader and the shell's
 * back gesture work on them as on any app: the button the gesture presses is the one named "Back" (resume on the
 * pause card, to the menu from the results); on the menu there is none, so the gesture leaves the app. */
#pragma once

#include "vr-pad.h"
#include "vr-race.h"

#include <gtk/gtk.h>

/* how the game is played, for what the cards say of the controls */
typedef enum {
    VR_INPUT_TOUCH,
    VR_INPUT_KEYS,
    VR_INPUT_PAD,
} VrInput;

/* where the cards are: a phone's or a tablet's screen, a television (the menu a row of big cards, the buttons side by
 * side), a television at its own scale (all of it larger too: .vr-tv) */
typedef enum {
    VR_LOOK_HANDHELD,
    VR_LOOK_TV,
    VR_LOOK_TV_LARGE,
} VrLook;

typedef struct {
    void (*quick) (void *user);
    void (*daily) (void *user);
    void (*skill) (void *user, VrSkill skill);
    void (*resume) (void *user);
    void (*restart) (void *user);
    void (*quit_race) (void *user);
    void (*again) (void *user);
    void (*new_map) (void *user);
    void (*menu) (void *user);
    void (*opacity) (void *user, int level);    /* the touch controls': 0 low, 1 medium, 2 high */
} VrScreenActions;

GtkWidget *vr_screen_menu    (const VrScreenActions *a, void *user, VrLook look, const char *daily_date, VrSkill skill);
/* `title` "Paused" or another reason; `note` under it, or NULL; `opacity` the touch controls' level with a row to
 * change it, or -1 for none */
GtkWidget *vr_screen_pause   (const VrScreenActions *a, void *user, VrLook look, const char *title, const char *note,
                              int opacity);
/* `map_label` names the map ("Map of the day, 21 December"); `new_map` offers another */
GtkWidget *vr_screen_results (const VrScreenActions *a, void *user, VrLook look, const VrRace *race,
                              const char *map_label, bool new_map);
GtkWidget *vr_screen_note    (const char *text);
/* what a card shows of the controls: the menu how to drive, each card a pad's buttons for choose and back */
void       vr_screen_set_input (GtkWidget *screen, VrLook look, VrInput input, VrPadFamily family, bool triggers);

/* the cars' names in the results: the player is "You" */
const char *vr_car_name      (const VrRace *race, int k);
/* a small round swatch of a car's colour and pattern */
GtkWidget  *vr_car_swatch    (int colour, int pattern, int size);
