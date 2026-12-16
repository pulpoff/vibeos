/* Game controllers in the sandbox: whatever the permissions, an app has the game controllers (the devices udev marks
 * ID_INPUT_JOYSTICK=1), their /dev/input/event* and /dev/input/js* nodes, and nothing else of /dev/input: keyboards,
 * touch screens, the power and volume keys stay out. Those plugged in while it runs too (vs-follow.h): SDL and the
 * like watch /dev/input with inotify. */
#pragma once

#include "vs-follow.h"

G_BEGIN_DECLS

/* where the controllers plugged in after the start are, in the sandbox */
#define VS_INPUT_HOTPLUG_DIR "/dev/.controllers"

/* whether a device udev reports, by its node and its ID_INPUT_JOYSTICK, is a game controller's node the sandbox may
 * have: /dev/input/eventN or /dev/input/jsN, marked "1" */
gboolean vs_input_is_controller (const char *devnode, const char *id_input_joystick);

/* for vs_follow_new (no data) */
extern const VsFollowKind vs_input_controllers;

G_END_DECLS
