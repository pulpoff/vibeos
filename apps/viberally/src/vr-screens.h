/* vr-screens: the paper cards over the map: the start menu, the pause card, the results, and the note shown while a
 * map is drawn. GTK widgets (vr-game.c lays them over the GtkGLArea), so the keyboard, a screen reader and the shell's
 * back gesture work on them as on any app: the button the gesture presses is the one named "Back" (resume on the
 * pause card, to the menu from the results); on the menu there is none, so the gesture leaves the app. */
#pragma once

#include "vr-race.h"

#include <gtk/gtk.h>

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
} VrScreenActions;

GtkWidget *vr_screen_menu    (const VrScreenActions *a, void *user, const char *daily_date, VrSkill skill,
                              const char *controls);
GtkWidget *vr_screen_pause   (const VrScreenActions *a, void *user);
/* `map_label` names the map ("Map of the day, 21 December"); `new_map` offers another */
GtkWidget *vr_screen_results (const VrScreenActions *a, void *user, const VrRace *race, const char *map_label,
                              bool new_map);
GtkWidget *vr_screen_note    (const char *text);

/* the cars' names in the results: the player is "You" */
const char *vr_car_name      (const VrRace *race, int k);
/* a small round swatch of a car's colour and pattern */
GtkWidget  *vr_car_swatch    (int colour, int pattern, int size);
