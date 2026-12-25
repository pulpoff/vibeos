/* VgCallRinger: the sounds of a VibeGram call, as the Phone makes them for its own calls.
 *
 * A call that comes rings with the Phone's ringtone and vibrates, by the ringer mode the volume panel sets
 * (feedbackd's profile: full rings, and vibrates if "Also vibrate for calls" is on; quiet only vibrates; silent does
 * neither). Without the Phone's settings, the default ringtone, and the vibration. Our call, ringing at the far end,
 * has the ringback tone in the earpiece; a call that ends, three short beeps. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _VgCallRinger VgCallRinger;

VgCallRinger *vg_call_ringer_new      (void);
void          vg_call_ringer_free     (VgCallRinger *self);

/* the ringtone and the vibration, until FALSE */
void          vg_call_ringer_ring     (VgCallRinger *self, gboolean on);
/* the ringback tone (425 Hz, 1 s in 4), until FALSE */
void          vg_call_ringer_ringback (VgCallRinger *self, gboolean on);
/* three short beeps: the call ended (or the far end was busy) */
void          vg_call_ringer_ended    (VgCallRinger *self);
gboolean      vg_call_ringer_ringing  (VgCallRinger *self);

G_END_DECLS
