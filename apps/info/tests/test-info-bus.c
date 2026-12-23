/* Info's claims of the sensors (info-bus.h) against a stand-in iio-sensor-proxy on a bus of the test's own, whose
 * claims are answered ANSWER_MS late, as an SSC sensor's (the sensor hub's) are once it has opened: one call at a time,
 * each answered before the next goes; no release before a claim is answered; a swipe past the tab and back claims
 * nothing twice; a window that goes releases what it had and keeps the application until the releases are answered; a
 * new iio-sensor-proxy (one that crashed and started again) is claimed again; a refused compass is not asked again.
 * 3.9-1+vibeos1 crashed or read forever when a release or a claim came in while a claim waited for the hub (the Xiaomi
 * Pad 5, 2026-12-19); "overlaps" counts the calls that came so. */
#include "info-bus.h"

#define RELEASE_MS 400        /* INFO_RELEASE_DELAY_MS, as meson.build sets it for this test */
#define ANSWER_MS  250

enum { ACCEL, LIGHT, PROXIMITY, COMPASS, N_SENSORS };
static const char *const NAMES[N_SENSORS] = { "accel", "light", "prox", "compass" };
static const char *const METHODS[N_SENSORS] = { "Accelerometer", "Light", "Proximity", "Compass" };

static const char XML[] =
  "<node>"
  " <interface name='net.hadess.SensorProxy'>"
  "  <method name='ClaimAccelerometer'/><method name='ReleaseAccelerometer'/>"
  "  <method name='ClaimLight'/><method name='ReleaseLight'/>"
  "  <method name='ClaimProximity'/><method name='ReleaseProximity'/>"
  "  <property name='HasAccelerometer' type='b' access='read'/>"
  "  <property name='AccelerometerOrientation' type='s' access='read'/>"
  "  <property name='HasAmbientLight' type='b' access='read'/>"
  "  <property name='LightLevelUnit' type='s' access='read'/>"
  "  <property name='LightLevel' type='d' access='read'/>"
  "  <property name='HasProximity' type='b' access='read'/>"
  "  <property name='ProximityNear' type='b' access='read'/>"
  " </interface>"
  " <interface name='net.hadess.SensorProxy.Compass'>"
  "  <method name='ClaimCompass'/><method name='ReleaseCompass'/>"
  "  <property name='HasCompass' type='b' access='read'/>"
  "  <property name='CompassHeading' type='d' access='read'/>"
  " </interface>"
  "</node>";

static GDBusNodeInfo *node;
static const char *address;

/* the stand-in iio-sensor-proxy, on a connection of its own */
typedef struct {
  GDBusConnection *connection;
  GString         *log;          /* "+accel -accel ...": the calls as they came */
  int              unanswered;   /* calls not answered yet */
  int              overlaps;     /* calls that came while another was not answered */
  int              claims[N_SENSORS];
  gboolean         deny_compass; /* as polkit does for some callers */
} Proxy;

typedef struct {
  Proxy                 *proxy;
  GDBusMethodInvocation *invocation;
  gboolean               denied;
} Answer;

static gboolean
answer (gpointer data)
{
  Answer *a = data;

  a->proxy->unanswered--;
  if (a->denied)
    g_dbus_method_invocation_return_dbus_error (a->invocation, "org.freedesktop.DBus.Error.AccessDenied",
                                                "Not Authorized: Sensor claim not allowed");
  else
    g_dbus_method_invocation_return_value (a->invocation, NULL);
  g_free (a);
  return G_SOURCE_REMOVE;
}

static void
on_method (GDBusConnection *connection, const char *sender, const char *path, const char *iface, const char *method,
           GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  Proxy *p = data;
  gboolean claim = g_str_has_prefix (method, "Claim");
  const char *what = method + (claim ? strlen ("Claim") : strlen ("Release"));
  Answer *a = g_new0 (Answer, 1);
  int s = 0;

  while (s < N_SENSORS && strcmp (what, METHODS[s]) != 0)
    s++;
  g_assert_cmpint (s, <, N_SENSORS);
  if (p->unanswered)
    p->overlaps++;
  p->unanswered++;
  g_string_append_printf (p->log, "%s%c%s", p->log->len ? " " : "", claim ? '+' : '-', NAMES[s]);
  a->proxy = p;
  a->invocation = invocation;
  a->denied = claim && s == COMPASS && p->deny_compass;
  if (!a->denied)
    p->claims[s] += claim ? 1 : -1;
  g_timeout_add (claim ? ANSWER_MS : 5, answer, a);
}

static GVariant *
on_get (GDBusConnection *connection, const char *sender, const char *path, const char *iface, const char *property,
        GError **error, gpointer data)
{
  if (g_str_has_prefix (property, "Has"))
    return g_variant_new_boolean (TRUE);
  if (!strcmp (property, "AccelerometerOrientation"))
    return g_variant_new_string ("normal");
  if (!strcmp (property, "LightLevelUnit"))
    return g_variant_new_string ("lux");
  if (!strcmp (property, "LightLevel"))
    return g_variant_new_double (120);
  if (!strcmp (property, "ProximityNear"))
    return g_variant_new_boolean (FALSE);
  if (!strcmp (property, "CompassHeading"))
    return g_variant_new_double (90);
  return NULL;
}

static const GDBusInterfaceVTable vtable = { on_method, on_get, NULL };

static gboolean
tick (gpointer data)
{
  return G_SOURCE_CONTINUE;
}

/* the main context run until `cond` holds or `ms` pass */
#define UNTIL(cond, ms)                                                                 \
  G_STMT_START {                                                                        \
    gint64 end_ = g_get_monotonic_time () + (gint64) (ms) * 1000;                       \
    guint tick_ = g_timeout_add (10, tick, NULL);                                       \
    while (!(cond) && g_get_monotonic_time () < end_)                                   \
      g_main_context_iteration (NULL, TRUE);                                            \
    g_source_remove (tick_);                                                            \
  } G_STMT_END
#define SPIN(ms) UNTIL (FALSE, ms)

static Proxy *
proxy_start (gboolean deny_compass)
{
  Proxy *p = g_new0 (Proxy, 1);
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) named = NULL;
  guint32 reply;

  p->log = g_string_new (NULL);
  p->deny_compass = deny_compass;
  p->connection = g_dbus_connection_new_for_address_sync (address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
                                                          | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                          NULL, NULL, &error);
  g_assert_no_error (error);
  g_dbus_connection_register_object (p->connection, "/net/hadess/SensorProxy", node->interfaces[0], &vtable, p, NULL,
                                     &error);
  g_assert_no_error (error);
  g_dbus_connection_register_object (p->connection, "/net/hadess/SensorProxy/Compass", node->interfaces[1], &vtable,
                                     p, NULL, &error);
  g_assert_no_error (error);
  /* (asked of the bus itself, not with g_bus_own_name: a crash gives up no name, its connection just goes) */
  named = g_dbus_connection_call_sync (p->connection, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                       "org.freedesktop.DBus", "RequestName",
                                       g_variant_new ("(su)", "net.hadess.SensorProxy", 4 /* DO_NOT_QUEUE */),
                                       G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
  g_assert_no_error (error);
  g_variant_get (named, "(u)", &reply);
  g_assert_cmpuint (reply, ==, 1 /* PRIMARY_OWNER */);
  return p;
}

/* the stand-in crashes: its connection goes, with its name and whatever was not answered */
static void
proxy_stop (Proxy *p)
{
  g_dbus_connection_close_sync (p->connection, NULL, NULL);
  g_clear_object (&p->connection);
}

/* (one whose calls are all answered; the answers of one that crashed still hold it) */
static void
proxy_free (Proxy *p)
{
  if (p->connection)
    proxy_stop (p);
  if (p->unanswered)
    return;
  g_string_free (p->log, TRUE);
  g_free (p);
}

static gboolean
logged (Proxy *p, const char *log)
{
  return !strcmp (p->log->str, log) && !p->unanswered;
}

/* the log is claims, then the releases of the same sensors in the same order: of at least `least` sensors and, with
 * `most` > 0, at most that many */
static void
assert_claimed_then_released (Proxy *p, int least, int most)
{
  g_auto(GStrv) calls = g_strsplit (p->log->str, " ", -1);
  int n = g_strv_length (calls), claims = 0;

  while (claims < n && calls[claims][0] == '+')
    claims++;
  g_assert_cmpint (claims, >=, least);
  if (most)
    g_assert_cmpint (claims, <=, most);
  g_assert_cmpint (n, ==, 2 * claims);
  for (int i = 0; i < claims; i++)
    {
      g_assert_cmpint (calls[claims + i][0], ==, '-');
      g_assert_cmpstr (calls[claims + i] + 1, ==, calls[i] + 1);
    }
}

static void
assert_none_claimed (Proxy *p)
{
  for (int s = 0; s < N_SENSORS; s++)
    g_assert_cmpint (p->claims[s], ==, 0);
}

static void
on_changed (gpointer data)
{
  (*(int *) data)++;
}

/* an InfoBus with its three proxies made */
static InfoBus *
bus_new (int *changes)
{
  InfoBus *bus = info_bus_new (G_CALLBACK (on_changed), changes);

  UNTIL (*changes >= 3, 5000);
  g_assert_cmpint (*changes, >=, 3);
  return bus;
}

#define ALL_CLAIMED  "+accel +light +prox +compass"
#define ALL_RELEASED "-accel -light -prox -compass"

/* the tab shown and left before the first claim is answered: the claims go one at a time, each answered before the
 * next, until the tab has been away RELEASE_MS; then what was claimed is released, once the claim on its way is
 * answered */
static void
test_quick (void)
{
  Proxy *p = proxy_start (FALSE);
  int changes = 0;
  InfoBus *bus = bus_new (&changes);
  gint64 left;

  info_bus_set_claimed (bus, TRUE);
  UNTIL (p->log->len, 5000);
  g_assert_cmpstr (p->log->str, ==, "+accel");
  info_bus_set_claimed (bus, FALSE);
  left = g_get_monotonic_time ();
  UNTIL (strstr (p->log->str, "-"), 5000);
  g_assert_cmpint (g_get_monotonic_time () - left, >=, RELEASE_MS * 1000 - 20000);
  /* (RELEASE_MS falls while the light's claim waits, here: "+accel +light -accel -light", the proximity and the
   * compass not claimed; a slower machine, an emulator, may get the next claim out before it) */
  UNTIL (!p->unanswered && p->log->len && strstr (p->log->str, "-") && p->claims[ACCEL] == 0, 5000);
  SPIN (100);
  g_test_message ("%s", p->log->str);
  assert_claimed_then_released (p, 2, 3);
  g_assert_cmpint (p->overlaps, ==, 0);
  assert_none_claimed (p);
  info_bus_free (bus);
  SPIN (50);
  assert_claimed_then_released (p, 2, 3);
  proxy_free (p);
}

/* a swipe past the tab and back, twice, then away for good: claimed once, released once */
static void
test_swipe (void)
{
  Proxy *p = proxy_start (FALSE);
  int changes = 0;
  InfoBus *bus = bus_new (&changes);

  info_bus_set_claimed (bus, TRUE);
  UNTIL (logged (p, ALL_CLAIMED), 5000);
  g_assert_cmpstr (p->log->str, ==, ALL_CLAIMED);
  for (int i = 0; i < 2; i++)
    {
      info_bus_set_claimed (bus, FALSE);
      SPIN (RELEASE_MS / 4);
      info_bus_set_claimed (bus, TRUE);
      SPIN (RELEASE_MS / 4);
    }
  SPIN (RELEASE_MS * 2);
  g_assert_cmpstr (p->log->str, ==, ALL_CLAIMED);
  info_bus_set_claimed (bus, FALSE);
  SPIN (RELEASE_MS / 2);
  g_assert_cmpstr (p->log->str, ==, ALL_CLAIMED);
  UNTIL (logged (p, ALL_CLAIMED " " ALL_RELEASED), 5000);
  g_assert_cmpstr (p->log->str, ==, ALL_CLAIMED " " ALL_RELEASED);
  g_assert_cmpint (p->overlaps, ==, 0);
  assert_none_claimed (p);
  info_bus_free (bus);
  proxy_free (p);
}

/* iio-sensor-proxy crashes and systemd starts it again, with the tab showing: the new one is claimed again; and the
 * same when the old one crashed while a claim waited for its answer */
static void
test_restart (void)
{
  for (int mid_claim = 0; mid_claim < 2; mid_claim++)
    {
      Proxy *p = proxy_start (FALSE), *again;
      int changes = 0;
      InfoBus *bus = bus_new (&changes);

      g_test_message ("crash %s", mid_claim ? "with the accelerometer's claim not answered" : "with all claimed");
      info_bus_set_claimed (bus, TRUE);
      if (mid_claim)
        UNTIL (p->log->len, 5000);
      else
        UNTIL (logged (p, ALL_CLAIMED), 5000);
      proxy_stop (p);
      again = proxy_start (FALSE);
      UNTIL (logged (again, ALL_CLAIMED), 5000);
      g_assert_cmpstr (again->log->str, ==, ALL_CLAIMED);
      g_assert_cmpint (again->overlaps, ==, 0);
      info_bus_set_claimed (bus, FALSE);
      UNTIL (logged (again, ALL_CLAIMED " " ALL_RELEASED), 5000);
      g_assert_cmpstr (again->log->str, ==, ALL_CLAIMED " " ALL_RELEASED);
      g_assert_cmpint (again->overlaps, ==, 0);
      info_bus_free (bus);
      proxy_free (again);
      proxy_free (p);
    }
}

/* the window goes while the accelerometer's claim waits: its release is sent once the claim is answered, and nothing
 * else is claimed */
static void
test_close (void)
{
  Proxy *p = proxy_start (FALSE);
  int changes = 0;
  InfoBus *bus = bus_new (&changes);

  info_bus_set_claimed (bus, TRUE);
  UNTIL (p->log->len, 5000);
  info_bus_free (bus);
  UNTIL (logged (p, "+accel -accel"), 5000);
  SPIN (100);
  g_assert_cmpstr (p->log->str, ==, "+accel -accel");
  g_assert_cmpint (p->overlaps, ==, 0);
  assert_none_claimed (p);
  proxy_free (p);
}

/* the compass refused (polkit): the others claimed and released, the compass not asked again, and not shown */
static void
test_denied (void)
{
  Proxy *p = proxy_start (TRUE);
  int changes = 0;
  InfoBus *bus = bus_new (&changes);
  InfoEnv env = { 0 };

  info_bus_set_claimed (bus, TRUE);
  UNTIL (logged (p, ALL_CLAIMED), 5000);
  SPIN (RELEASE_MS);
  g_assert_cmpstr (p->log->str, ==, ALL_CLAIMED);
  info_bus_read (bus, &env);
  g_assert_true (env.proxy && env.has_accel && env.has_light && env.has_proximity);
  g_assert_false (env.has_compass);
  info_bus_set_claimed (bus, FALSE);
  UNTIL (logged (p, ALL_CLAIMED " -accel -light -prox"), 5000);
  SPIN (100);
  g_assert_cmpstr (p->log->str, ==, ALL_CLAIMED " -accel -light -prox");
  g_assert_cmpint (p->overlaps, ==, 0);
  assert_none_claimed (p);
  info_bus_free (bus);
  g_free (env.accel_orientation);
  g_free (env.accel_tilt);
  g_free (env.light_unit);
  proxy_free (p);
}

/* as Info's window goes: the application, let go by its window, runs on until the releases are answered */
typedef struct {
  Proxy   *proxy;
  InfoBus *bus;
  int      changes;
} Run;

static gboolean
on_window_gone (gpointer data)
{
  Run *run = data;

  info_bus_free (run->bus);
  g_application_release (g_application_get_default ());
  return G_SOURCE_REMOVE;
}

static void
on_activate (GApplication *app, Run *run)
{
  g_application_hold (app);
  run->bus = bus_new (&run->changes);
  info_bus_set_claimed (run->bus, TRUE);
  g_timeout_add (50, on_window_gone, run);
}

static void
test_application (void)
{
  Run run = { proxy_start (FALSE) };
  g_autoptr(GApplication) app = g_application_new ("top.vibeos.InfoBusTest", G_APPLICATION_NON_UNIQUE);

  g_signal_connect (app, "activate", G_CALLBACK (on_activate), &run);
  g_assert_cmpint (g_application_run (app, 0, NULL), ==, 0);
  /* ("+accel -accel" unless the machine is slow) */
  g_test_message ("%s", run.proxy->log->str);
  assert_claimed_then_released (run.proxy, 1, 0);
  g_assert_cmpint (run.proxy->unanswered, ==, 0);
  g_assert_cmpint (run.proxy->overlaps, ==, 0);
  proxy_free (run.proxy);
}

int
main (int argc, char **argv)
{
  g_autofree char *daemon = g_find_program_in_path ("dbus-daemon");
  g_autoptr(GTestDBus) dbus = NULL;
  int status;

  g_test_init (&argc, &argv, NULL);
  if (!daemon)
    {
      g_test_skip ("no dbus-daemon");
      return 77;
    }
  dbus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (dbus);
  address = g_test_dbus_get_bus_address (dbus);
  /* (Info's proxies are on the system bus) */
  g_setenv ("DBUS_SYSTEM_BUS_ADDRESS", address, TRUE);
  node = g_dbus_node_info_new_for_xml (XML, NULL);
  g_test_add_func ("/info-bus/quick", test_quick);
  g_test_add_func ("/info-bus/swipe", test_swipe);
  g_test_add_func ("/info-bus/restart", test_restart);
  g_test_add_func ("/info-bus/close", test_close);
  g_test_add_func ("/info-bus/denied", test_denied);
  g_test_add_func ("/info-bus/application", test_application);
  status = g_test_run ();
  g_dbus_node_info_unref (node);
  g_test_dbus_down (dbus);
  return status;
}
