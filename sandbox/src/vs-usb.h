/* USB devices in the sandbox: with the usb permission, the nodes (/dev/bus/usb/BBB/DDD) of the USB devices whose vendor
 * and product the app declares (its desktop file's X-VibeOS-USB-Devices, from the manifest's usb), those plugged in
 * while it runs too (vs-follow.h); nothing else of /dev/bus/usb. libusb finds them through /sys, which the sandbox
 * has read-only, and opens only what is there. */
#pragma once

#include "vs-follow.h"

G_BEGIN_DECLS

#define VS_USB_DIR         "/dev/bus/usb"
/* where the devices plugged in after the start are, in the sandbox */
#define VS_USB_HOTPLUG_DIR "/dev/.usb"
#define VS_USB_MAX_IDS     32

/* "1d50:6089" or "1d50:*" (every product of the vendor): four hex digits, a colon, four hex digits or *; any case */
gboolean  vs_usb_id_valid   (const char *id);
/* the valid ones of `ids`, in lower case, each once, at most VS_USB_MAX_IDS; NULL when there are none */
char    **vs_usb_ids_clean  (const char *const *ids);
/* the vendor and product (as /sys has them: "1d50", "6089") are one of `ids` (clean ones) */
gboolean  vs_usb_ids_match  (const char *const *ids, const char *vendor, const char *product);
/* /dev/bus/usb/NNN/NNN */
gboolean  vs_usb_is_node    (const char *devnode);

/* for vs_follow_new; data: the ids (clean ones) */
extern const VsFollowKind vs_usb_devices;

G_END_DECLS
