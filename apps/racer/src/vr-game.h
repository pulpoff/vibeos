/* vr-game: the game in a window: the map drawn in a GtkGLArea, the race stepped at VR_HZ from its frame clock, the
 * cards over it (vr-screens.c), the sounds (vr-audio.c) and the three ways to drive: keys, touch and a pad.
 *
 * Behind the menu a race of six rivals runs on the map of the day, the camera on its leader. The menu's Demo is a
 * race in which the player's car drives itself too, the camera on it, map after map (the regions in turn) until a
 * touch, a key or a button (or the pause, or back) goes back to the menu; its races are not counted, its times not
 * kept. A race's map is made on a thread (some hundreds of milliseconds on a phone), the rest on the main thread.
 *
 * Touch, as the concept has it: the left thumb slides to steer, wherever it went down; the gas is on by itself; the
 * right thumb held drifts, pulled down brakes (and reverses), flicked up spends a drop of boost. The corner button
 * pauses; held, it puts the car back on the road. The touch controls are drawn, faint, while the race is played by
 * touch: the input used last (a touch, a key, a pad), or before any, a pad that is on, else the touch screen.
 *
 * A pad (vr-pad.h) drives the race and the cards; turned on it takes over, turned off mid-race it pauses it. On a
 * television (a display plugged in, not the phone's panel) the game goes full screen there, keeps to the safe area
 * and lays the menu out as a row of big cards; plugged in or out mid-race, the race waits. The window losing the
 * focus (the shell's Home) pauses it too.
 *
 * For tests and for trying it on a device without touching it, from the environment:
 *   RACER_START=quick|daily|demo|<code>|<seed>  straight into a race (or the demo)
 *   RACER_CARD=atlas|region<n>|map<n>.<m>|garage|code|options   that card at the start, over the menu
 *   RACER_STAMPS=<n>                  opens what n stamps open (the records untouched)
 *   RACER_STYLE=<0..3>                the map style, whatever is chosen
 *   RACER_AUTOPILOT=1                 the player's car drives itself
 *   RACER_FPS=1                       the frame rate and times, every five seconds, in the log
 *   RACER_QUIT=<seconds>              quits after that long
 *   RACER_INPUT=touch|keys|pad        played with that, for the pictures (RACER_PAD_FAMILY=playstation|xbox|
 *                                     nintendo: the prompts' marks with no pad)
 *   RACER_TV=1|0                      on a television, or not, wherever the window is
 *   RACER_HINTS=1                     the controls explained in words in every race
 *   RACER_NO_MUSIC=1                  no music
 *   RACER_LOG_INPUT=1                 the input and the speed each second in the log (tests/pad-test.sh)
 *   RACER_SCALE=<0.4..1>              the scene's resolution, fixed
 *   RACER_PAUSE=<seconds>             the pause card after that long in the race
 *   RACER_SPEED=<n>                   the race run n times as fast (to reach the results)
 *   RACER_CLOSEUP=<units>             the camera that close (the cars' looks)
 *   RACER_SHOWROOM=<yaw>              the four bodies in a row, nothing else (RACER_SHOWROOM_PATTERN=<n>: their
 *                                     patterns shifted by n) */
#pragma once

#include <gtk/gtk.h>

GtkWidget *vr_game_new (GtkWindow *window);
