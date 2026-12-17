/* dictate-lock: whether the phone is locked, for Vibe (plan 2.1): logind's LockedHint for this session, which the lock
 * screen sets (extension/keyguard.js), and a lock with a secret. A swipe lock protects nothing: on it Vibe does what
 * it does on an unlocked phone, as anyone who swipes it could. Read on each turn and each confirmation, from logind's
 * own signal: the window's own idea of it went stale when the phone was unlocked with Vibe out of sight. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the lock has a PIN, a password or a pattern; TRUE when that cannot be told (it fails closed) */
gboolean dictate_lock_has_secret (void);
/* logind's LockedHint for this session, kept from its PropertiesChanged (call it first on the main thread). FALSE
 * where there is no system bus (the tests); when logind does not answer, the last value read, or TRUE */
gboolean dictate_lock_hint       (void);
/* locked, for Vibe: the hint, and a lock with a secret */
gboolean dictate_lock_locked     (void);

G_END_DECLS
