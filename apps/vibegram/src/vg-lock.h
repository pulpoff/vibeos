/* VgLock: chats locked with a PIN. A locked chat opens only after the PIN, its messages are hidden in the chat list and
 * in notifications, and it locks again a while after it was left (or at once when VibeGram's window goes).
 *
 * One PIN for every locked chat, kept as a salted PBKDF2-HMAC-SHA256 hash, with the locked chats' ids, in the app's
 * data folder (lock.ini, readable by the user alone). After five wrong PINs in a row, the next try waits half a
 * minute. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define VG_TYPE_LOCK (vg_lock_get_type ())
G_DECLARE_FINAL_TYPE (VgLock, vg_lock, VG, LOCK, GObject)

#define VG_LOCK_PIN_LENGTH 4

/* the lock kept in `path` */
VgLock   *vg_lock_new          (const char *path);
gboolean  vg_lock_has_pin      (VgLock *self);
/* a new PIN (the locked chats stay locked) */
void      vg_lock_set_pin      (VgLock *self, const char *pin);
/* no PIN, and no chat locked */
void      vg_lock_remove       (VgLock *self);
/* TRUE for the right PIN: the locked chats are open until vg_lock_relock. `wait` is set to the seconds to wait before
 * another try (0: none) */
gboolean  vg_lock_check        (VgLock *self, const char *pin, int *wait);

/* the same with the hashing on a worker (it takes a phone a moment): `done` on the main thread */
typedef void (*VgLockChecked) (gboolean ok, int wait, gpointer data);
void      vg_lock_check_async  (VgLock *self, const char *pin, VgLockChecked done, gpointer data);
void      vg_lock_set_pin_async (VgLock *self, const char *pin, VgLockChecked done, gpointer data);

gboolean  vg_lock_is_locked    (VgLock *self, gint64 chat);
void      vg_lock_set_locked   (VgLock *self, gint64 chat, gboolean locked);
/* whether a locked chat needs the PIN now (FALSE for one that is not locked) */
gboolean  vg_lock_needs_pin    (VgLock *self, gint64 chat);
/* locked chats closed again: at once, or in `seconds` */
void      vg_lock_relock       (VgLock *self, int seconds);

/* for the tests: the hash of `pin` with `salt`, hex */
char     *vg_lock_hash         (const char *pin, const guint8 *salt, gsize salt_len, guint iterations);

/* Signals: "changed" (): a chat locked or unlocked, the PIN set or removed, or the chats opened or closed */

G_END_DECLS
