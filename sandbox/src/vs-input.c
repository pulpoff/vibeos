/* Game controllers in the sandbox (vs-input.h) */
#include "vs-input.h"

#include <string.h>

gboolean
vs_input_is_controller (const char *devnode, const char *id_input_joystick)
{
  if (g_strcmp0 (id_input_joystick, "1") || !devnode || !g_str_has_prefix (devnode, "/dev/input/"))
    return FALSE;
  const char *name = devnode + strlen ("/dev/input/");
  const char *number = g_str_has_prefix (name, "event") ? name + strlen ("event")
                       : g_str_has_prefix (name, "js")  ? name + strlen ("js")
                                                         : NULL;
  if (!number || !*number)
    return FALSE;
  for (const char *p = number; *p; p++)
    if (!g_ascii_isdigit (*p))
      return FALSE;
  return TRUE;
}

static gboolean
wanted (struct udev_device *d, gconstpointer data)
{
  return vs_input_is_controller (udev_device_get_devnode (d), udev_device_get_property_value (d, "ID_INPUT_JOYSTICK"));
}

/* input device numbers are never given again, so a controller's place in /sys names it */
const VsFollowKind vs_input_controllers = {
  .what = "game controller",
  .whats = "game controllers",
  .subsystem = "input",
  .property = "ID_INPUT_JOYSTICK",
  .property_value = "1",
  .major = 13,   /* the input subsystem's character devices (evdev, joydev) */
  .dir = "/dev/input",
  .hotplug_dir = VS_INPUT_HOTPLUG_DIR,
  .wanted = wanted,
};
