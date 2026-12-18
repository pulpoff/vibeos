/* pod-focus: the episode makes way for a call, an alarm and a timer, as an Android app does when it loses the sound
 * ("audio focus"). VibeOS has no such arbiter, so this watches the ones that ring:
 *
 *  - the Phone's call service (vibeos.Dialer.Calls on the session bus, its Calls property): a call ringing, being
 *    dialled or up pauses the episode;
 *  - the Clock (vibeos.Clock.Alarms: the Alarms' Ringing property, the Timers' Changed signal): an alarm or a timer
 *    ringing pauses it.
 *
 * With pause-for-interruptions off it plays on. When the last of them is over, the episode paused for it plays again
 * (resume-after-call), a few seconds back so that nothing is missed; never one the user paused meanwhile. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

void     pod_focus_start (GDBusConnection *bus);
void     pod_focus_stop  (void);
/* a call, an alarm or a timer rings or is up now */
gboolean pod_focus_interrupted (void);

G_END_DECLS
