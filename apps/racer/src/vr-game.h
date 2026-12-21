/* vr-game: the game in a window: the map drawn in a GtkGLArea, the race stepped at VR_HZ from its frame clock, the
 * cards over it (vr-screens.c), the sounds (vr-audio.c) and the three ways to drive: keys, touch and a pad.
 *
 * Behind the menu a race of six rivals runs on the map of the day, the camera on its leader. A race's map is made
 * on a thread (some hundreds of milliseconds on a phone), the rest on the main thread.
 *
 * Touch, as the concept has it: the left thumb slides to steer, wherever it went down; the gas is on by itself; the
 * right thumb held drifts, pulled down brakes (and reverses), flicked up spends a drop of boost. The corner button
 * pauses; held, it puts the car back on the road.
 *
 * For tests and for trying it on a device without touching it, from the environment:
 *   RACER_START=quick|daily|<seed>   straight into a race
 *   RACER_AUTOPILOT=1                 the player's car drives itself
 *   RACER_FPS=1                       the frame rate and times, every five seconds, in the log
 *   RACER_QUIT=<seconds>              quits after that long
 *   RACER_TOUCH=1                     the touch controls' guides shown from the start
 *   RACER_SCALE=<0.4..1>              the scene's resolution, fixed
 *   RACER_PAUSE=<seconds>             the pause card after that long in the race
 *   RACER_SPEED=<n>                   the race run n times as fast (to reach the results)
 *   RACER_CLOSEUP=<units>             the camera that close (the cars' looks) */
#pragma once

#include <gtk/gtk.h>

GtkWidget *vr_game_new (GtkWindow *window);
