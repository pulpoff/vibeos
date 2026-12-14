/* The phone held awake after a wake-up (wakeup-hold.h).
 *
 * The timer that wakes the phone often fires the moment it resumes, while logind is still finishing the sleep: it
 * refuses an inhibitor for an action that is still running (OperationInProgress) and clears that when the sleep job is
 * done, announcing it with PrepareForSleep (false). So the wish to stay up outlives that refusal: the hold's timeout
 * keeps running, and the inhibitor is taken when logind says the phone is up, if the hold is still wanted. */
#include "wakeup-hold.h"

#include <unistd.h>

#include <gio/gunixfdlist.h>

#define LOGIN1_NAME     "org.freedesktop.login1"
#define LOGIN1_PATH     "/org/freedesktop/login1"
#define LOGIN1_MANAGER  "org.freedesktop.login1.Manager"

static GDBusConnection *bus;
static guint hold_seconds;
static guint subscription;

/* the logind inhibitor: its file descriptor, the timeout that closes it, and why it was asked for */
static int hold_fd = -1;
static guint hold_id;
static char *hold_why;
static gboolean inhibit_pending;        /* logind has been asked and has not answered */

static void inhibit (void);

static gboolean
release_hold (gpointer data)
{
  if (hold_fd >= 0)
    close (hold_fd);
  hold_fd = -1;
  hold_id = 0;
  g_clear_pointer (&hold_why, g_free);
  return G_SOURCE_REMOVE;
}

static void
on_inhibit_reply (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GUnixFDList) fds = NULL;
  g_autoptr(GVariant) reply = NULL;
  int fd;

  reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), &fds, result, &error);
  inhibit_pending = FALSE;
  if (!reply)
    {
      /* not a failure: the hold is still wanted, and PrepareForSleep (false) takes it */
      g_autofree char *remote = g_dbus_error_is_remote_error (error) ? g_dbus_error_get_remote_error (error) : NULL;

      if (g_strcmp0 (remote, "org.freedesktop.login1.OperationInProgress") == 0)
        g_message ("the phone is still waking, holding it awake once logind is done: %s", error->message);
      else
        g_warning ("could not hold the phone awake: %s", error->message);
      return;
    }

  fd = g_unix_fd_list_get (fds, 0, NULL);
  /* the hold ran out while logind was answering */
  if (!hold_id || hold_fd >= 0)
    {
      if (fd >= 0)
        close (fd);
      return;
    }
  hold_fd = fd;
}

static void
inhibit (void)
{
  if (inhibit_pending)
    return;
  inhibit_pending = TRUE;
  g_dbus_connection_call_with_unix_fd_list (bus, LOGIN1_NAME, LOGIN1_PATH, LOGIN1_MANAGER, "Inhibit",
                                            g_variant_new ("(ssss)", "sleep", "vibeos-wakeup",
                                                           hold_why ? hold_why : "", "block"),
                                            G_VARIANT_TYPE ("(h)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                                            on_inhibit_reply, NULL);
}

static void
on_prepare_for_sleep (GDBusConnection *connection, const char *sender, const char *object_path,
                      const char *interface_name, const char *signal_name, GVariant *parameters, gpointer data)
{
  gboolean sleeping;

  g_variant_get (parameters, "(b)", &sleeping);
  if (!sleeping && hold_id && hold_fd < 0)
    inhibit ();
}

void
wakeup_hold_init (GDBusConnection *connection, guint seconds)
{
  if (hold_id)
    {
      g_source_remove (hold_id);
      release_hold (NULL);
    }
  if (bus && subscription)
    g_dbus_connection_signal_unsubscribe (bus, subscription);
  bus = connection;
  hold_seconds = seconds;
  subscription = g_dbus_connection_signal_subscribe (bus, LOGIN1_NAME, LOGIN1_MANAGER, "PrepareForSleep",
                                                     LOGIN1_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                     on_prepare_for_sleep, NULL, NULL);
}

void
wakeup_hold (const char *why)
{
  if (!bus)
    return;
  if (hold_id)
    g_source_remove (hold_id);
  hold_id = g_timeout_add_seconds (hold_seconds, release_hold, NULL);
  g_free (hold_why);
  hold_why = g_strdup (why);
  if (hold_fd >= 0)
    return;
  inhibit ();
}

gboolean
wakeup_hold_held (void)
{
  return hold_fd >= 0;
}

gboolean
wakeup_hold_wanted (void)
{
  return hold_id != 0;
}
