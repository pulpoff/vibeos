/* VgCallPhone against a made-up Phone service on a bus of the test's own: no service (idle), a call ringing, up,
 * held, ending; the service gone and back. The Phone's states as the service gives them (apps/dialer's
 * call-types.h). */
#include "call/vg-call-phone.h"

#define DIALER_NAME "vibeos.Dialer.Calls"
#define DIALER_PATH "/vibeos/Dialer/Calls"

static const char introspection[] =
  "<node><interface name='vibeos.Dialer.Calls'><property name='Calls' type='aa{sv}' access='read'/></interface>"
  "</node>";

static GDBusConnection *bus;
static GVariant *calls;           /* what the service says */
static guint registration, owner_id;
static VgCallPhoneState seen = VG_CALL_PHONE_IDLE;
static guint changes;

static GVariant *
calls_of (const guint32 *states, guint n)
{
  GVariantBuilder b;

  g_variant_builder_init (&b, G_VARIANT_TYPE ("aa{sv}"));
  for (guint i = 0; i < n; i++)
    {
      g_variant_builder_open (&b, G_VARIANT_TYPE_VARDICT);
      g_variant_builder_add (&b, "{sv}", "id", g_variant_new_uint32 (i + 1));
      g_variant_builder_add (&b, "{sv}", "number", g_variant_new_string ("+0000"));
      g_variant_builder_add (&b, "{sv}", "state", g_variant_new_uint32 (states[i]));
      g_variant_builder_close (&b);
    }
  return g_variant_ref_sink (g_variant_builder_end (&b));
}

static GVariant *
get_property (GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *name,
              GError **error, gpointer data)
{
  return g_variant_ref (calls);
}

static void
set_calls (const guint32 *states, guint n)
{
  GVariantBuilder changed;

  g_clear_pointer (&calls, g_variant_unref);
  calls = calls_of (states, n);
  if (!registration)
    return;
  g_variant_builder_init (&changed, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&changed, "{sv}", "Calls", calls);
  g_dbus_connection_emit_signal (bus, NULL, DIALER_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                 g_variant_new ("(sa{sv}as)", DIALER_NAME, &changed, NULL), NULL);
}

static void
service_up (void)
{
  static const GDBusInterfaceVTable vtable = { NULL, get_property, NULL, { 0 } };
  g_autoptr (GDBusNodeInfo) node = g_dbus_node_info_new_for_xml (introspection, NULL);

  registration = g_dbus_connection_register_object (bus, DIALER_PATH, node->interfaces[0], &vtable, NULL, NULL,
                                                    NULL);
  owner_id = g_bus_own_name_on_connection (bus, DIALER_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, NULL, NULL, NULL);
}

static void
service_down (void)
{
  g_clear_handle_id (&owner_id, g_bus_unown_name);
  if (registration)
    g_dbus_connection_unregister_object (bus, registration);
  registration = 0;
}

static void
on_changed (VgCallPhoneState state, gpointer user)
{
  seen = state;
  changes++;
}

static gboolean
tick (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

static gboolean
wait_state (VgCallPhone *phone, VgCallPhoneState want)
{
  gint64 end = g_get_monotonic_time () + 3 * G_USEC_PER_SEC;

  while (vg_call_phone_state (phone) != want)
    {
      gboolean done = FALSE;

      if (g_get_monotonic_time () > end)
        return FALSE;
      g_timeout_add (10, tick, &done);
      while (!done)
        g_main_context_iteration (NULL, TRUE);
    }
  return seen == want;
}

/* the Phone's CallState: CONNECTING 0, DIALING 1, INCOMING 2, CALL_WAITING 3, ACTIVE 4, ONHOLD 5,
 * DISCONNECTING 6, DISCONNECTED 7 */
static void
test_states (void)
{
  static const guint32 ringing[] = { 2 }, waiting[] = { 3 }, up[] = { 4 }, held_and_ringing[] = { 5, 3 },
                       dialling[] = { 0 }, over[] = { 7 }, hanging_up[] = { 6 };
  struct { const guint32 *s; guint n; VgCallPhoneState want; } cases[] = {
    { NULL, 0, VG_CALL_PHONE_IDLE }, { ringing, 1, VG_CALL_PHONE_RINGING }, { waiting, 1, VG_CALL_PHONE_RINGING },
    { up, 1, VG_CALL_PHONE_IN_CALL }, { held_and_ringing, 2, VG_CALL_PHONE_IN_CALL },
    { dialling, 1, VG_CALL_PHONE_IN_CALL }, { over, 1, VG_CALL_PHONE_IDLE },
    { hanging_up, 1, VG_CALL_PHONE_IN_CALL },
  };

  for (guint i = 0; i < G_N_ELEMENTS (cases); i++)
    {
      g_autoptr (GVariant) v = calls_of (cases[i].s, cases[i].n);

      g_assert_cmpint (vg_call_phone_state_from_dialer (v), ==, cases[i].want);
    }
  g_assert_cmpint (vg_call_phone_state_from_dialer (NULL), ==, VG_CALL_PHONE_IDLE);
}

static void
test_service (void)
{
  static const guint32 ringing[] = { 2 }, up[] = { 4 }, over[] = { 7 };
  VgCallPhone *phone;

  /* no service: idle, and nothing started for it */
  set_calls (NULL, 0);
  phone = vg_call_phone_new (on_changed, NULL);
  g_assert_true (wait_state (phone, VG_CALL_PHONE_IDLE));

  service_up ();
  set_calls (ringing, 1);
  g_assert_true (wait_state (phone, VG_CALL_PHONE_RINGING));
  set_calls (up, 1);
  g_assert_true (wait_state (phone, VG_CALL_PHONE_IN_CALL));
  /* the service goes in a call (it crashed): no call is known of then */
  service_down ();
  g_assert_true (wait_state (phone, VG_CALL_PHONE_IDLE));
  /* back, with the call it still has */
  service_up ();
  g_assert_true (wait_state (phone, VG_CALL_PHONE_IN_CALL));
  set_calls (over, 1);
  g_assert_true (wait_state (phone, VG_CALL_PHONE_IDLE));
  set_calls (NULL, 0);
  vg_call_phone_free (phone);
  service_down ();

  /* freed before its D-Bus steps answered: they land on nothing */
  phone = vg_call_phone_new (on_changed, NULL);
  vg_call_phone_free (phone);
  {
    gboolean done = FALSE;

    g_timeout_add (200, tick, &done);
    while (!done)
      g_main_context_iteration (NULL, TRUE);
  }
}

int
main (int argc, char **argv)
{
  g_autoptr (GTestDBus) dbus = NULL;
  int result;

  g_test_init (&argc, &argv, NULL);
  dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (dbus);
  bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_test_add_func ("/call/phone/states", test_states);
  g_test_add_func ("/call/phone/service", test_service);
  result = g_test_run ();
  g_clear_object (&bus);
  g_clear_pointer (&calls, g_variant_unref);
  g_test_dbus_down (dbus);
  return result;
}
