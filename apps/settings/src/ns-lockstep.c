/* ns-lockstep: a change of the screen lock, as Lock screen makes it (ns-pattern.c), in two steps:
 *
 *   1. the root side: the account password and root's state for Swipe, through pkexec. vibeos-set-screen-lock swipe
 *      puts the user in vibeos-swipe after the current PIN or pattern; vibeos-set-own-password takes the user out of
 *      it and then sets the new PIN or pattern as the password;
 *   2. then, and only once step 1 said yes, the login keyring is given the same password: none for Swipe, the new
 *      PIN or pattern otherwise (vibeos-keyring-rekey, run as the user).
 *
 * A step 1 that said no leaves the keyring alone, so it keeps a password the owner knows: the PIN or pattern it had,
 * or none under Swipe. A rekey that fails keeps the keyring's password as it was (vibeos-keyring-rekey), again one the
 * owner knows: the current PIN or pattern, just entered, or none after Swipe. The change made in step 1 stands, and
 * done() says what happened to the keyring.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#include "ns-lockstep.h"

#include <string.h>

typedef struct {
  char         **keyring_argv;
  GBytes        *keyring_input;
  NsLockStepNext next;
  NsLockStepDone done;
  gpointer       data;
  int            lock_status;
} Step;

static void
step_free (Step *s)
{
  g_strfreev (s->keyring_argv);
  g_clear_pointer (&s->keyring_input, g_bytes_unref);
  g_free (s);
}

static int
exit_status (GSubprocess *proc)
{
  return g_subprocess_get_if_exited (proc) ? g_subprocess_get_exit_status (proc) : NS_LOCKSTEP_FAILED;
}

/* a copy of @input that is wiped when its last reference goes */
static void
wipe_free (gpointer mem)
{
  gsize *size = (gsize *) mem - 1;
  explicit_bzero (mem, *size);
  g_free (size);
}

static GBytes *
wiped_copy (GBytes *input)
{
  gsize n = 0;
  const guint8 *src = input ? g_bytes_get_data (input, &n) : NULL;
  gsize *mem = g_malloc (sizeof (gsize) + n + 1);
  *mem = n + 1;
  if (n)
    memcpy (mem + 1, src, n);
  ((guint8 *) (mem + 1))[n] = 0;
  return g_bytes_new_with_free_func (mem + 1, n, wipe_free, mem + 1);
}

static void
on_keyring_done (GObject *source, GAsyncResult *res, gpointer data)
{
  Step *s = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) err_out = NULL;
  int status = NS_LOCKSTEP_FAILED;

  if (g_subprocess_communicate_finish (G_SUBPROCESS (source), res, NULL, &err_out, &error))
    status = exit_status (G_SUBPROCESS (source));
  else
    g_warning ("%s: %s", s->keyring_argv[0], error->message);
  if (status != 0 && err_out && g_bytes_get_size (err_out))
    g_warning ("%s: %.*s", s->keyring_argv[0], (int) g_bytes_get_size (err_out),
               (const char *) g_bytes_get_data (err_out, NULL));
  s->done (s->lock_status, status, s->data);
  step_free (s);
}

static void
on_lock_done (GObject *source, GAsyncResult *res, gpointer data)
{
  Step *s = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GBytes) err_out = NULL;
  g_autoptr (GSubprocess) keyring = NULL;

  s->lock_status = NS_LOCKSTEP_FAILED;
  if (g_subprocess_communicate_finish (G_SUBPROCESS (source), res, NULL, &err_out, &error))
    s->lock_status = exit_status (G_SUBPROCESS (source));
  else
    g_warning ("%s", error->message);
  if (s->lock_status != 0) {
    if (err_out && g_bytes_get_size (err_out))
      g_warning ("%.*s", (int) g_bytes_get_size (err_out), (const char *) g_bytes_get_data (err_out, NULL));
    /* step 1 said no: the keyring keeps the password it has */
    s->done (s->lock_status, NS_LOCKSTEP_NOT_RUN, s->data);
    step_free (s);
    return;
  }
  if (s->next)
    s->next (s->data);
  keyring = g_subprocess_newv ((const char *const *) s->keyring_argv,
                               G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                               G_SUBPROCESS_FLAGS_STDERR_PIPE, &error);
  if (!keyring) {
    g_warning ("%s: %s", s->keyring_argv[0], error->message);
    s->done (s->lock_status, NS_LOCKSTEP_FAILED, s->data);
    step_free (s);
    return;
  }
  g_subprocess_communicate_async (keyring, s->keyring_input, NULL, on_keyring_done, s);
}

void
ns_lockstep_run (const char *const *lock_argv, GBytes *lock_input, const char *const *keyring_argv,
                 GBytes *keyring_input, NsLockStepNext next, NsLockStepDone done, gpointer data)
{
  Step *s = g_new0 (Step, 1);
  g_autoptr (GError) error = NULL;
  g_autoptr (GSubprocess) lock = NULL;
  g_autoptr (GBytes) input = wiped_copy (lock_input);

  s->keyring_argv = g_strdupv ((char **) keyring_argv);
  s->keyring_input = wiped_copy (keyring_input);
  s->next = next;
  s->done = done;
  s->data = data;
  lock = g_subprocess_newv (lock_argv, G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                            G_SUBPROCESS_FLAGS_STDERR_PIPE, &error);
  if (!lock) {
    g_warning ("%s: %s", lock_argv[0], error->message);
    done (NS_LOCKSTEP_FAILED, NS_LOCKSTEP_NOT_RUN, data);
    step_free (s);
    return;
  }
  g_subprocess_communicate_async (lock, input, NULL, on_lock_done, s);
}
