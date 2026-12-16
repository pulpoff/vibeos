/* USB devices in the sandbox (vs-usb.h) */
#include "vs-usb.h"

#include <string.h>

static gboolean
hex4 (const char *s)
{
  for (int i = 0; i < 4; i++)
    if (!g_ascii_isxdigit (s[i]))
      return FALSE;
  return TRUE;
}

gboolean
vs_usb_id_valid (const char *id)
{
  if (!id || strlen (id) < 6 || !hex4 (id) || id[4] != ':')
    return FALSE;
  return !strcmp (id + 5, "*") || (strlen (id) == 9 && hex4 (id + 5));
}

char **
vs_usb_ids_clean (const char *const *ids)
{
  g_autoptr (GPtrArray) clean = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; ids && ids[i] && clean->len < VS_USB_MAX_IDS; i++) {
    g_autofree char *copy = g_strstrip (g_strdup (ids[i]));
    g_autofree char *id = g_ascii_strdown (copy, -1);
    gboolean seen = FALSE;
    for (guint j = 0; j < clean->len && !seen; j++)
      seen = !strcmp (clean->pdata[j], id);
    if (vs_usb_id_valid (id) && !seen)
      g_ptr_array_add (clean, g_steal_pointer (&id));
  }
  if (!clean->len)
    return NULL;
  g_ptr_array_add (clean, NULL);
  return (char **) g_ptr_array_free (g_steal_pointer (&clean), FALSE);
}

gboolean
vs_usb_ids_match (const char *const *ids, const char *vendor, const char *product)
{
  if (!vendor || !product || strlen (vendor) != 4 || strlen (product) != 4)
    return FALSE;
  for (guint i = 0; ids && ids[i]; i++)
    if (!g_ascii_strncasecmp (ids[i], vendor, 4) && (!strcmp (ids[i] + 5, "*") || !g_ascii_strcasecmp (ids[i] + 5, product)))
      return TRUE;
  return FALSE;
}

static gboolean
three_digits (const char *s)
{
  return g_ascii_isdigit (s[0]) && g_ascii_isdigit (s[1]) && g_ascii_isdigit (s[2]);
}

gboolean
vs_usb_is_node (const char *devnode)
{
  if (!devnode || !g_str_has_prefix (devnode, VS_USB_DIR "/"))
    return FALSE;
  const char *rel = devnode + strlen (VS_USB_DIR "/");
  return strlen (rel) == 7 && three_digits (rel) && rel[3] == '/' && three_digits (rel + 4);
}

static gboolean
wanted (struct udev_device *d, gconstpointer data)
{
  return vs_usb_is_node (udev_device_get_devnode (d))
         && vs_usb_ids_match (data, udev_device_get_sysattr_value (d, "idVendor"),
                              udev_device_get_sysattr_value (d, "idProduct"));
}

/* a device's place in /sys is its port's, which the next one plugged in there has too; that one gets the bus's next
 * device number, so another node */
const VsFollowKind vs_usb_devices = {
  .what = "USB device",
  .whats = "USB devices",
  .subsystem = "usb",
  .devtype = "usb_device",
  .major = 189,   /* USB_DEVICE_MAJOR: usbfs's device nodes */
  .dir = VS_USB_DIR,
  .hotplug_dir = VS_USB_HOTPLUG_DIR,
  .wanted = wanted,
};
