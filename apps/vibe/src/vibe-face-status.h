/* vibe-face-status: the phone's status as Vision help's face shows it under its time (vibe-face.c), in place of the
 * status bar the face's full screen hides: Wi-Fi, the mobile network, the battery, Bluetooth and the weather, each as
 * a symbolic icon and a short value ("Home", "No SIM", "80 %", "Buds", "12° Rain"), with the line a screen reader
 * says for it ("Wi-Fi: Home"). An item the phone has no way to show is hidden: Wi-Fi without NetworkManager or a Wi-Fi
 * device, the mobile network without a modem, the battery without one, Bluetooth without an adapter, the weather with
 * Vibe's "Location and maps" off (vibeos.Dictate's access-location) or no place known to the Weather app.
 *
 * Each comes from its service on the system bus, NetworkManager, ModemManager, UPower and BlueZ, and changes with
 * their signals (PropertiesChanged, objects added and removed, a service going away or coming back), never by asking
 * again on a timer. The radios are watched only while the face is shown (vibe_face_status_set_active): a phone with
 * Vision help off, or with Vibe's window hidden, is woken by none of them, and what they last said is kept for the
 * next time, so the face comes back with it at once. The battery is watched all along, as the face's own battery was:
 * the status Vibe speaks reads it (vibe_face_get_battery).
 *
 * The weather is the one thing asked for: Open-Meteo's temperature and sky now for the Weather app's place
 * (dictate-phone-info.h, the get_weather tool's), at most once in 30 minutes and only while the face is shown,
 * Location and maps is on and the network is up, or not at all where the Weather app's own forecast is fresh enough.
 * A failed request keeps what was shown, and the next is 30 minutes later. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* in the order the face shows them */
typedef enum {
  VIBE_FACE_STATUS_WIFI,
  VIBE_FACE_STATUS_MOBILE,
  VIBE_FACE_STATUS_BATTERY,
  VIBE_FACE_STATUS_BLUETOOTH,
  VIBE_FACE_STATUS_WEATHER,
  VIBE_FACE_STATUS_N,
} VibeFaceStatusItem;

#define VIBE_TYPE_FACE_STATUS (vibe_face_status_get_type ())
G_DECLARE_FINAL_TYPE (VibeFaceStatus, vibe_face_status, VIBE, FACE_STATUS, GObject)

VibeFaceStatus *vibe_face_status_new        (void);

/* watching the radios and asking for the weather, while the face is shown; off, nothing but the battery is watched */
void            vibe_face_status_set_active (VibeFaceStatus *self, gboolean active);

/* `item`'s icon name, its short value and its line for a screen reader ("Wi-Fi: Home"); FALSE while it is hidden.
 * The strings are the status's, valid until it next changes. */
gboolean        vibe_face_status_get_item   (VibeFaceStatus *self, VibeFaceStatusItem item, const char **icon,
                                             const char **value, const char **spoken);
/* UPower's DisplayDevice: the percentage rounded, and whether it charges; FALSE when UPower gave none (no UPower, no
 * battery) */
gboolean        vibe_face_status_get_battery (VibeFaceStatus *self, int *percent, gboolean *charging);

/* Signal: "changed" () an item was shown, hidden, or changed its icon, its value or its line. */

G_END_DECLS
