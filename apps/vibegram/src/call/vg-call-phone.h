/* VgCallPhone: the phone's own (cellular) calls, as VibeGram's calls must know them: the Phone's service
 * (vibeos.Dialer.Calls, its Calls property), or, with no Phone app, ModemManager's calls (each modem's Voice
 * interface). It only watches: it never answers, holds or ends a phone call, and reads no numbers.
 *
 * A VibeGram call that comes during a phone call gets "busy", one that is placed is refused; a phone call that is
 * answered during a VibeGram call puts it on hold until it is over (vg-call-manager.h). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  VG_CALL_PHONE_IDLE,       /* no phone call */
  VG_CALL_PHONE_RINGING,    /* one rings (incoming, or waiting), none is up */
  VG_CALL_PHONE_IN_CALL,    /* one is dialling, up, held or hanging up */
} VgCallPhoneState;

typedef struct _VgCallPhone VgCallPhone;

typedef void (*VgCallPhoneChanged) (VgCallPhoneState state, gpointer user);

/* watches from now on (the session bus for the Phone's service, the system bus for ModemManager); `changed` on
 * the main context's thread at each change */
VgCallPhone      *vg_call_phone_new   (VgCallPhoneChanged changed, gpointer user);
void              vg_call_phone_free  (VgCallPhone *self);
VgCallPhoneState  vg_call_phone_state (VgCallPhone *self);

/* the Phone's Calls property (aa{sv}, each with "state" u, the Phone's CallState) as a state (tests) */
VgCallPhoneState  vg_call_phone_state_from_dialer (GVariant *calls);

G_END_DECLS
