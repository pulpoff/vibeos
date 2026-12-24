/* What the device has, for the rows that only make sense with it: a modem (SIMs, the ring volume, the ringtone, the
 * dial pad tones), a battery (Battery), a side button (Gestures), an NFC reader (NFC), and whether it is a phone or a
 * tablet (About phone, About tablet). Nothing here asks for a device by name: a modem is one ModemManager has, a
 * battery one UPower reports, a side button a key an input device reports as KEY_APPSELECT, an NFC reader an adapter
 * the kernel has (/sys/class/nfc/nfc*), a tablet a screen whose smallest side is 600 dp or more.
 *
 * For screenshots on a machine without them: NS_CAPABILITIES=modem,battery,side-key,nfc (or "none") says what the
 * device has and asks no service. */
#pragma once

#include <gtk/gtk.h>

typedef enum {
  NS_CAP_MODEM   = 1 << 0,
  NS_CAP_BATTERY = 1 << 1,
  /* a key of its own that opens an app or recents (keys.js AppSwitchKey in the shell); looked for once, at start */
  NS_CAP_SIDE_KEY = 1 << 2,
  /* an NFC reader the kernel drives (the shell's nfc.js reads tags with it through neard); looked for once, at start */
  NS_CAP_NFC = 1 << 3,
} NsCap;

/* starts following ModemManager and UPower; once, at startup */
void        ns_caps_init         (void);
gboolean    ns_caps_has          (NsCap cap);
/* `widget` shown only while the device has `cap` (a modem can come and go); a modem or a battery */
void        ns_caps_bind_visible (GtkWidget *widget, NsCap cap);
/* `cb` runs whenever what the device has changes, as long as `object` lives */
void        ns_caps_on_changed   (GCallback cb, gpointer object);

/* whether the app's window is on a tablet (a phone before there is one) */
gboolean    ns_is_tablet         (void);
/* whether the device itself is a tablet: its built-in panel (ns_connector_is_builtin) by the same rule, whichever
 * display the window is on, as the shell's units.js deviceIsTablet(), so a phone docked to a TV stays a phone; without
 * a built-in panel on, ns_is_tablet(). For what belongs to the device (the lock screen's sounds), not to the layout. */
gboolean    ns_is_tablet_device  (void);
/* `phone` or `tablet` by the device class: a sentence that names the device, in its two whole versions (so that a
 * translation never puts a noun into a sentence), ns_device_text (_("This phone ..."), _("This tablet ...")); either
 * may be a printf format, which the compiler then checks like the one it is */
const char *ns_device_text       (const char *phone, const char *tablet) G_GNUC_FORMAT (1) G_GNUC_FORMAT (2);
/* "About phone" or "About tablet" */
const char *ns_about_title       (void);
