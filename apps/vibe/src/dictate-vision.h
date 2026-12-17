/* dictate-vision: Vision help, the phone-wide switch for blind and low-vision users: vibeos.Interface vision-help,
 * libvibeos's schema, which System Settings › Accessibility and Vibe's Settings both show and Vibe turns on by voice.
 *
 * While it is on, Vibe speaks its replies (typed ones too), listens again after them, plays its sounds and
 * vibrations, announces calls (and so stays running), and sends nothing on a countdown: whatever their own switches
 * say. Nothing is written to those keys, so the user's own choices are back as soon as it is off. Where libvibeos is
 * older and has no such key, it is off and cannot be turned on. */
#pragma once

#include <gio/gio.h>

#include "dictate-offline.h"

G_BEGIN_DECLS

/* whether the key is there, so the switch can be shown */
gboolean dictate_vision_available (void);
/* whether Vision help is on */
gboolean dictate_vision_help      (void);
void     dictate_vision_set_help  (gboolean on);
/* it was turned on by this process less than 30 s ago: "undo" may turn it off again without asking (arch-a11y-b2) */
gboolean    dictate_vision_just_turned_on (void);
/* whether Vision help decides `key` of vibeos.Dictate while it is on */
gboolean dictate_vision_forces    (const char *key);
/* `key`, a boolean of vibeos.Dictate (`settings`), as it is in effect: on while Vision help forces it */
gboolean dictate_setting_on       (GSettings *settings, const char *key);
/* `func` (a GSettings "changed" handler: settings, key, data) each time Vision help is turned on or off; the id to
 * pass to dictate_vision_unwatch, 0 where there is no key */
gulong   dictate_vision_watch     (GCallback func, gpointer data);
void     dictate_vision_unwatch   (gulong id);
/* the line that says, once it is off, how Vibe is reached again (power twice, the hold, or someone sighted): for
 * dictate_offline_vision_line (); Vibe's window and its Settings both say it */
DictateVisionLine dictate_vision_way_back (void);

G_END_DECLS
