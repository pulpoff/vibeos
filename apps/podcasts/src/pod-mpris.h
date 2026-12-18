/* pod-mpris: the player on the session bus as an MPRIS one, org.mpris.MediaPlayer2.vibeos.Podcasts, as an Android
 * podcast app has a media session: the shell's media controls, the lock screen and a headset's buttons (through
 * GNOME's media keys) play, pause, skip and seek it, and see the episode, its podcast and its cover. WirePlumber
 * pauses it when the headphones or the car it plays on go. Next and Previous are a headset's buttons: they skip
 * forward and back by the seconds set (or, as Settings chooses, go to the next episode in the queue and back to the
 * episode's start). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define POD_MPRIS_NAME "org.mpris.MediaPlayer2.vibeos.Podcasts"

/* exports it on `bus` (the app's own connection) and owns the name; `raise` brings the app's window up */
void pod_mpris_start (GDBusConnection *bus, void (*raise) (gpointer data), gpointer data);
void pod_mpris_stop  (void);

G_END_DECLS
