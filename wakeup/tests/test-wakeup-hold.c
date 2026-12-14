/* The hold after a wake-up (wakeup-hold.h) against a logind of the test's own on a D-Bus of the test's own: logind
 * refuses the inhibitor while the sleep is still running (OperationInProgress), and the hold takes it once logind
 * announces PrepareForSleep (false). */
#include "../wakeup-hold.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <poll.h>
#include <unistd.h>

static const char LOGIN1_XML[] =
  "<node>"
  " <interface name='org.freedesktop.login1.Manager'>"
  "  <method name='Inhibit'>"
  "   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='in'/>"
  "   <arg type='s' direction='in'/><arg type='h' direction='out'/>"
  "  </method>"
  "  <signal name='PrepareForSleep'><arg type='b'/></signal>"
  " </interface>"
  "</node>";

static struct {
  GDBusConnection *conn;
  gboolean in_progress;         /* refuse Inhibit as logind does while a sleep job runs */
  guint inhibits;
  GArray *inhibitors;           /* the read ends of the inhibitors handed out */
} fake;

static void
login1_call (GDBusConnection *conn, const char *sender, const char *path, const char *iface, const char *method,
             GVariant *params, GDBusMethodInvocation *call, gpointer data)
{
  int ends[2];

  fake.inhibits++;
  if (fake.in_progress)
    {
      g_dbus_method_invocation_return_dbus_error (call, "org.freedesktop.login1.OperationInProgress",
                                                  "The operation inhibition has been requested for is already running");
      return;
    }
  g_assert_no_errno (pipe (ends));
  g_autoptr(GUnixFDList) fds = g_unix_fd_list_new_from_array (&ends[1], 1); /* takes the write end */
  g_array_append_val (fake.inhibitors, ends[0]);
  g_dbus_method_invocation_return_value_with_unix_fd_list (call, g_variant_new ("(h)", 0), fds);
}

static const GDBusInterfaceVTable login1_vtable = { login1_call, NULL, NULL };

static gboolean
inhibitor_closed (guint i)
{
  struct pollfd p = { g_array_index (fake.inhibitors, int, i), POLLIN, 0 };

  g_assert_cmpint (poll (&p, 1, 0), >=, 0);
  return p.revents & POLLHUP;
}

static void
fake_reset (void)
{
  for (guint i = 0; i < fake.inhibitors->len; i++)
    close (g_array_index (fake.inhibitors, int, i));
  g_array_set_size (fake.inhibitors, 0);
  fake.inhibits = 0;
  fake.in_progress = FALSE;
}

static void
spin_ms (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    if (!g_main_context_iteration (NULL, FALSE))
      g_usleep (2000);
}

#define SPIN_UNTIL(cond)                                                                                              \
  G_STMT_START                                                                                                        \
  {                                                                                                                   \
    gint64 end_ = g_get_monotonic_time () + 10 * G_USEC_PER_SEC;                                                      \
    while (!(cond) && g_get_monotonic_time () < end_)                                                                 \
      if (!g_main_context_iteration (NULL, FALSE))                                                                    \
        g_usleep (2000);                                                                                              \
  }                                                                                                                   \
  G_STMT_END

static void
prepare_for_sleep (gboolean sleeping)
{
  g_dbus_connection_emit_signal (fake.conn, NULL, "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                                 "PrepareForSleep", g_variant_new ("(b)", sleeping), NULL);
}

/* the timer fires as the phone resumes: logind refuses, the hold is still wanted and taken at PrepareForSleep (false) */
static void
test_refused_then_taken (void)
{
  fake_reset ();
  fake.in_progress = TRUE;
  wakeup_hold_init (g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL), 30);

  /* the refusal is no warning: the hold waits */
  wakeup_hold ("x");
  SPIN_UNTIL (fake.inhibits == 1);
  spin_ms (100);
  g_assert_cmpuint (fake.inhibits, ==, 1);
  g_assert_false (wakeup_hold_held ());
  g_assert_true (wakeup_hold_wanted ());

  fake.in_progress = FALSE;
  prepare_for_sleep (FALSE);
  SPIN_UNTIL (wakeup_hold_held ());
  g_assert_cmpuint (fake.inhibits, ==, 2);
  g_assert_true (wakeup_hold_held ());
  g_assert_false (inhibitor_closed (0));

  /* a PrepareForSleep (false) with the hold held asks nothing more */
  prepare_for_sleep (FALSE);
  spin_ms (200);
  g_assert_cmpuint (fake.inhibits, ==, 2);
}

/* logind answers at once: held; after the hold's seconds it is let go; a PrepareForSleep (false) then asks nothing */
static void
test_held_then_released (void)
{
  fake_reset ();
  wakeup_hold_init (g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL), 1);

  wakeup_hold ("x");
  SPIN_UNTIL (wakeup_hold_held ());
  g_assert_true (wakeup_hold_held ());
  g_assert_cmpuint (fake.inhibits, ==, 1);
  g_assert_false (inhibitor_closed (0));

  SPIN_UNTIL (!wakeup_hold_held ());
  g_assert_false (wakeup_hold_held ());
  g_assert_false (wakeup_hold_wanted ());
  SPIN_UNTIL (inhibitor_closed (0));
  g_assert_true (inhibitor_closed (0));

  prepare_for_sleep (FALSE);
  spin_ms (300);
  g_assert_cmpuint (fake.inhibits, ==, 1);
  g_assert_false (wakeup_hold_held ());
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_autoptr(GTestDBus) tbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (tbus);
  g_setenv ("DBUS_SYSTEM_BUS_ADDRESS", g_test_dbus_get_bus_address (tbus), TRUE);

  g_autoptr(GError) error = NULL;
  g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml (LOGIN1_XML, &error);
  g_assert_no_error (error);
  fake.conn = g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (tbus),
                                                      G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                                        G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                      NULL, NULL, &error);
  g_assert_no_error (error);
  fake.inhibitors = g_array_new (FALSE, FALSE, sizeof (int));
  g_dbus_connection_register_object (fake.conn, "/org/freedesktop/login1",
                                     g_dbus_node_info_lookup_interface (info, "org.freedesktop.login1.Manager"),
                                     &login1_vtable, NULL, NULL, &error);
  g_assert_no_error (error);
  g_autoptr(GVariant) owned = g_dbus_connection_call_sync (
    fake.conn, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
    g_variant_new ("(su)", "org.freedesktop.login1", 0), G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL,
    &error);
  g_assert_no_error (error);

  g_test_add_func ("/wakeup-hold/refused-then-taken", test_refused_then_taken);
  g_test_add_func ("/wakeup-hold/held-then-released", test_held_then_released);
  int status = g_test_run ();
  fake_reset ();
  g_test_dbus_down (tbus);
  return status;
}
