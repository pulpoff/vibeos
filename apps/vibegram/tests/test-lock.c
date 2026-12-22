/* The chat lock (vg-lock.c): the PIN's hash (PBKDF2-HMAC-SHA256, checked against a vector made with
 * Python's hashlib), the right and wrong PINs, the wait after five wrong ones, locked chats kept across a restart,
 * and the file the user's alone. */
#include "vg-lock.h"

#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>

static void
test_hash (void)
{
  /* hashlib.pbkdf2_hmac('sha256', b'1234', bytes(range(16)), 1000).hex() */
  guint8 salt[16];
  g_autofree char *hash = NULL, *again = NULL, *other = NULL;

  for (int i = 0; i < 16; i++)
    salt[i] = i;
  hash = vg_lock_hash ("1234", salt, sizeof salt, 1000);
  g_assert_cmpstr (hash, ==, "2240ea2a22754a3c4610356ef8e4d7acf25af2ac3d2d11866de97a8b7812c52c");
  again = vg_lock_hash ("1234", salt, sizeof salt, 1000);
  g_assert_cmpstr (hash, ==, again);
  other = vg_lock_hash ("1235", salt, sizeof salt, 1000);
  g_assert_cmpstr (hash, !=, other);
}

static void
on_changed (VgLock *lock, int *count)
{
  (*count)++;
}

static void
test_lock (void)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *dir = g_dir_make_tmp ("vg-lock-XXXXXX", &error);
  g_autofree char *path = g_build_filename (dir, "lock.ini", NULL);
  VgLock *lock = vg_lock_new (path);
  int changes = 0, wait = 0;
  GStatBuf st;

  g_signal_connect (lock, "changed", G_CALLBACK (on_changed), &changes);
  g_assert_false (vg_lock_has_pin (lock));
  g_assert_false (vg_lock_needs_pin (lock, 7));
  vg_lock_set_pin (lock, "2580");
  g_assert_true (vg_lock_has_pin (lock));
  g_assert_cmpint (changes, >, 0);
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);

  vg_lock_set_locked (lock, 7, TRUE);
  g_assert_true (vg_lock_is_locked (lock, 7));
  g_assert_false (vg_lock_is_locked (lock, 8));
  /* just set: open until it locks again */
  vg_lock_relock (lock, 0);
  g_assert_true (vg_lock_needs_pin (lock, 7));
  g_assert_false (vg_lock_needs_pin (lock, 8));

  g_assert_false (vg_lock_check (lock, "0000", &wait));
  g_assert_cmpint (wait, ==, 0);
  g_assert_true (vg_lock_check (lock, "2580", &wait));
  g_assert_false (vg_lock_needs_pin (lock, 7));
  vg_lock_relock (lock, 0);
  g_assert_true (vg_lock_needs_pin (lock, 7));

  /* five wrong: a wait, and the right one refused during it */
  for (int i = 0; i < 4; i++)
    {
      g_assert_false (vg_lock_check (lock, "1111", &wait));
      g_assert_cmpint (wait, ==, 0);
    }
  g_assert_false (vg_lock_check (lock, "1111", &wait));
  g_assert_cmpint (wait, >, 0);
  g_assert_false (vg_lock_check (lock, "2580", &wait));
  g_assert_cmpint (wait, >, 0);
  g_object_unref (lock);

  /* the PIN and the locked chats across a restart; the wait is not kept */
  lock = vg_lock_new (path);
  g_assert_true (vg_lock_has_pin (lock));
  g_assert_true (vg_lock_is_locked (lock, 7));
  g_assert_true (vg_lock_needs_pin (lock, 7));
  g_assert_true (vg_lock_check (lock, "2580", &wait));
  vg_lock_remove (lock);
  g_assert_false (vg_lock_has_pin (lock));
  g_assert_false (vg_lock_is_locked (lock, 7));
  g_object_unref (lock);
  g_unlink (path);
  g_rmdir (dir);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/lock/hash", test_hash);
  g_test_add_func ("/lock/lock", test_lock);
  return g_test_run ();
}
