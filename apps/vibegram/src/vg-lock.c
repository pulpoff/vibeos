/* VgLock: chats behind a PIN (vg-lock.h). */
#include "vg-lock.h"

#include <glib/gstdio.h>
#include <string.h>

/* a 4-digit PIN is no secret to a determined machine whatever the count: this keeps a check under ~0.2 s on a phone */
#define ITERATIONS 20000
#define SALT_LEN   16
#define MAX_TRIES  5
#define WAIT_US    (30 * G_USEC_PER_SEC)

struct _VgLock {
  GObject     parent;
  char       *path;
  char       *hash;           /* hex, or NULL: no PIN */
  guint8      salt[SALT_LEN];
  guint       iterations;
  GHashTable *locked;         /* gint64 chat ids */
  gboolean    open;           /* the PIN was given, and the chats not closed since */
  gint64      open_until;     /* monotonic µs; 0: until relocked */
  int         wrong;
  gint64      wait_until;
};

G_DEFINE_FINAL_TYPE (VgLock, vg_lock, G_TYPE_OBJECT)

static guint changed_signal;

static void
vg_lock_finalize (GObject *object)
{
  VgLock *self = VG_LOCK (object);

  g_free (self->path);
  g_free (self->hash);
  g_hash_table_unref (self->locked);
  G_OBJECT_CLASS (vg_lock_parent_class)->finalize (object);
}

static void
vg_lock_class_init (VgLockClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_lock_finalize;
  changed_signal = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                 G_TYPE_NONE, 0);
}

static void
vg_lock_init (VgLock *self)
{
  self->locked = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->iterations = ITERATIONS;
}

/* PBKDF2 with HMAC-SHA256, one block (32 bytes) */
char *
vg_lock_hash (const char *pin, const guint8 *salt, gsize salt_len, guint iterations)
{
  guint8 u[32], t[32], block[4] = { 0, 0, 0, 1 };
  gsize len = sizeof u;
  GHmac *keyed = g_hmac_new (G_CHECKSUM_SHA256, (const guchar *) pin, strlen (pin)), *hmac;
  GString *hex = g_string_new (NULL);

  hmac = g_hmac_copy (keyed);
  g_hmac_update (hmac, salt, salt_len);
  g_hmac_update (hmac, block, sizeof block);
  g_hmac_get_digest (hmac, u, &len);
  g_hmac_unref (hmac);
  memcpy (t, u, sizeof t);
  for (guint i = 1; i < iterations; i++)
    {
      hmac = g_hmac_copy (keyed);
      g_hmac_update (hmac, u, sizeof u);
      len = sizeof u;
      g_hmac_get_digest (hmac, u, &len);
      g_hmac_unref (hmac);
      for (guint k = 0; k < sizeof t; k++)
        t[k] ^= u[k];
    }
  g_hmac_unref (keyed);
  for (guint k = 0; k < sizeof t; k++)
    g_string_append_printf (hex, "%02x", t[k]);
  return g_string_free (hex, FALSE);
}

static void
save (VgLock *self)
{
  g_autoptr (GKeyFile) file = g_key_file_new ();
  g_autoptr (GString) ids = g_string_new (NULL);
  g_autofree char *dir = g_path_get_dirname (self->path), *salt = NULL;
  g_autoptr (GError) error = NULL;
  GHashTableIter iter;
  gpointer key;

  if (self->hash)
    {
      salt = g_base64_encode (self->salt, sizeof self->salt);
      g_key_file_set_string (file, "pin", "hash", self->hash);
      g_key_file_set_string (file, "pin", "salt", salt);
      g_key_file_set_integer (file, "pin", "iterations", self->iterations);
    }
  g_hash_table_iter_init (&iter, self->locked);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    g_string_append_printf (ids, "%s%" G_GINT64_FORMAT, ids->len ? ";" : "", *(gint64 *) key);
  g_key_file_set_string (file, "chats", "locked", ids->str);
  g_mkdir_with_parents (dir, 0700);
  /* readable by the user alone: written so first, then moved in place */
  if (!g_key_file_save_to_file (file, self->path, &error))
    g_warning ("Could not save the chat lock: %s", error->message);
  g_chmod (self->path, 0600);
}

VgLock *
vg_lock_new (const char *path)
{
  VgLock *self = g_object_new (VG_TYPE_LOCK, NULL);
  g_autoptr (GKeyFile) file = g_key_file_new ();

  self->path = g_strdup (path);
  if (g_key_file_load_from_file (file, path, G_KEY_FILE_NONE, NULL))
    {
      g_autofree char *hash = g_key_file_get_string (file, "pin", "hash", NULL);
      g_autofree char *salt = g_key_file_get_string (file, "pin", "salt", NULL);
      g_autofree char *ids = g_key_file_get_string (file, "chats", "locked", NULL);
      gsize len = 0;
      g_autofree guint8 *raw = salt ? g_base64_decode (salt, &len) : NULL;

      if (hash && raw && len == SALT_LEN)
        {
          self->hash = g_steal_pointer (&hash);
          memcpy (self->salt, raw, SALT_LEN);
          self->iterations = MAX (1, g_key_file_get_integer (file, "pin", "iterations", NULL));
        }
      if (ids && *ids)
        {
          g_auto (GStrv) parts = g_strsplit (ids, ";", -1);

          for (char **p = parts; *p; p++)
            {
              gint64 id = g_ascii_strtoll (*p, NULL, 10);

              if (id)
                g_hash_table_add (self->locked, g_memdup2 (&id, sizeof id));
            }
        }
    }
  return self;
}

gboolean
vg_lock_has_pin (VgLock *self)
{
  return self->hash != NULL;
}

void
vg_lock_set_pin (VgLock *self, const char *pin)
{
  for (guint i = 0; i < SALT_LEN; i += 4)
    {
      guint32 r = g_random_int ();
      memcpy (self->salt + i, &r, 4);
    }
  self->iterations = ITERATIONS;
  g_free (self->hash);
  self->hash = vg_lock_hash (pin, self->salt, SALT_LEN, self->iterations);
  self->open = TRUE;
  self->open_until = 0;
  save (self);
  g_signal_emit (self, changed_signal, 0);
}

void
vg_lock_remove (VgLock *self)
{
  g_clear_pointer (&self->hash, g_free);
  g_hash_table_remove_all (self->locked);
  save (self);
  g_signal_emit (self, changed_signal, 0);
}

/* the hash of a try compared, on the main thread */
static gboolean
check_hash (VgLock *self, const char *hash, int *wait)
{
  gint64 now = g_get_monotonic_time ();

  if (wait)
    *wait = 0;
  if (!self->hash)
    return TRUE;
  if (now < self->wait_until)
    {
      if (wait)
        *wait = (self->wait_until - now + G_USEC_PER_SEC - 1) / G_USEC_PER_SEC;
      return FALSE;
    }
  if (g_str_equal (hash, self->hash))
    {
      self->wrong = 0;
      self->open = TRUE;
      self->open_until = 0;
      g_signal_emit (self, changed_signal, 0);
      return TRUE;
    }
  if (++self->wrong >= MAX_TRIES)
    {
      self->wrong = 0;
      self->wait_until = now + WAIT_US;
      if (wait)
        *wait = WAIT_US / G_USEC_PER_SEC;
    }
  return FALSE;
}

gboolean
vg_lock_check (VgLock *self, const char *pin, int *wait)
{
  g_autofree char *hash = NULL;

  if (!self->hash)
    return check_hash (self, "", wait);
  if (g_get_monotonic_time () < self->wait_until)
    return check_hash (self, "", wait);
  hash = vg_lock_hash (pin, self->salt, SALT_LEN, self->iterations);
  return check_hash (self, hash, wait);
}

/* ---- the hashing on a worker: a phone takes a moment over it ---- */

typedef struct {
  char         *pin;
  guint8        salt[SALT_LEN];
  guint         iterations;
  char         *hash;
  gboolean      set;
  VgLockChecked done;
  gpointer      data;
} Hashing;

static void
hashing_free (gpointer data)
{
  Hashing *h = data;

  g_free (h->pin);
  g_free (h->hash);
  g_free (h);
}

static void
hash_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Hashing *h = data;

  h->hash = vg_lock_hash (h->pin, h->salt, SALT_LEN, h->iterations);
  g_task_return_boolean (task, TRUE);
}

static void
hash_done (GObject *source, GAsyncResult *result, gpointer unused)
{
  VgLock *self = VG_LOCK (source);
  Hashing *h = g_task_get_task_data (G_TASK (result));
  int wait = 0;
  gboolean ok;

  if (h->set)
    {
      memcpy (self->salt, h->salt, SALT_LEN);
      self->iterations = h->iterations;
      g_free (self->hash);
      self->hash = g_strdup (h->hash);
      self->open = TRUE;
      self->open_until = 0;
      save (self);
      g_signal_emit (self, changed_signal, 0);
      ok = TRUE;
    }
  else
    ok = check_hash (self, h->hash, &wait);
  if (h->done)
    h->done (ok, wait, h->data);
}

static void
hash_async (VgLock *self, const char *pin, gboolean set, VgLockChecked done, gpointer data)
{
  g_autoptr (GTask) task = g_task_new (self, NULL, hash_done, NULL);
  Hashing *h = g_new0 (Hashing, 1);

  h->pin = g_strdup (pin);
  h->set = set;
  h->done = done;
  h->data = data;
  if (set)
    {
      for (guint i = 0; i < SALT_LEN; i += 4)
        {
          guint32 r = g_random_int ();
          memcpy (h->salt + i, &r, 4);
        }
      h->iterations = ITERATIONS;
    }
  else
    {
      int wait = 0;

      memcpy (h->salt, self->salt, SALT_LEN);
      h->iterations = self->iterations;
      if (!self->hash || g_get_monotonic_time () < self->wait_until)
        {
          gboolean ok = check_hash (self, "", &wait);

          hashing_free (h);
          if (done)
            done (ok, wait, data);
          return;
        }
    }
  g_task_set_task_data (task, h, hashing_free);
  g_task_run_in_thread (task, hash_thread);
}

void
vg_lock_check_async (VgLock *self, const char *pin, VgLockChecked done, gpointer data)
{
  hash_async (self, pin, FALSE, done, data);
}

void
vg_lock_set_pin_async (VgLock *self, const char *pin, VgLockChecked done, gpointer data)
{
  hash_async (self, pin, TRUE, done, data);
}

gboolean
vg_lock_is_locked (VgLock *self, gint64 chat)
{
  return g_hash_table_contains (self->locked, &chat);
}

void
vg_lock_set_locked (VgLock *self, gint64 chat, gboolean locked)
{
  if (locked == vg_lock_is_locked (self, chat))
    return;
  if (locked)
    g_hash_table_add (self->locked, g_memdup2 (&chat, sizeof chat));
  else
    g_hash_table_remove (self->locked, &chat);
  save (self);
  g_signal_emit (self, changed_signal, 0);
}

gboolean
vg_lock_needs_pin (VgLock *self, gint64 chat)
{
  if (!self->hash || !vg_lock_is_locked (self, chat))
    return FALSE;
  if (self->open && self->open_until && g_get_monotonic_time () >= self->open_until)
    self->open = FALSE;
  return !self->open;
}

void
vg_lock_relock (VgLock *self, int seconds)
{
  if (!self->open)
    return;
  if (seconds <= 0)
    {
      self->open = FALSE;
      g_signal_emit (self, changed_signal, 0);
    }
  else
    self->open_until = g_get_monotonic_time () + (gint64) seconds * G_USEC_PER_SEC;
}
