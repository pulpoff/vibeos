/* A test picture for the car's screen, drawn with cairo: the prototype's stand-in for the car shell. It shows where
 * the last touch landed, a button that plays a sound, the car's driving and night states, a clock and a frame
 * counter, inside the part of the picture the head unit shows (the margins cropped). */
#pragma once

#include "car-session.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct _CarTestUi CarTestUi;

CarTestUi *car_testui_new (const CarVideoSetup *setup);
void car_testui_free (CarTestUi *ui);

/* a touch in the head unit's touch coordinates; true if it pressed the button */
bool car_testui_touch (CarTestUi *ui, int action, int x, int y);
void car_testui_set_driving (CarTestUi *ui, int driving_status, int night);
void car_testui_set_note (CarTestUi *ui, const char *note);

/* something changed since the last picture (a touch, the clock's second) */
bool car_testui_dirty (CarTestUi *ui);
/* draw the picture: BGRx, setup's width x height */
void car_testui_render (CarTestUi *ui, const uint8_t **pixels, int *stride);
