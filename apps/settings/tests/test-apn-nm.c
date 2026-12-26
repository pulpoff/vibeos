/* ns-apn against a stand-in NetworkManager (tests/standin.py nm, on the test's own bus: tests/wired.sh starts both and
 * names it as the system bus), the way the SIMs page's editor uses it: the profile in use ("Carrier", on the modem
 * cdc-wdm0) read, edited without its secrets (NetworkManager keeps them) and activated again, its password changed
 * with the SIM PIN kept, its authentication type and APN protocol changed, its password taken away; a new profile added
 * for the SIM, not activated, its password taken away where no other secret is left (ClearSecrets), and deleted; a
 * form with a problem sending nothing. What NetworkManager stored is read back from the stand-in (GetSettings,
 * GetSecrets), not from libnm's copy. The passwords are the test's own, compared and never printed. */
#include "../src/ns-apn.h"

#define CARRIER      "00000000-0000-4000-8000-000000000020"
#define PASSWORD     "carrier-test-password"
#define NEW_PASSWORD "carrier-test-password-2"
#define PIN          "0000"
#define SIM          "8900100000000000017"

static NMClient *client;
static GDBusConnection *bus;

/* ---- the stand-in ---- */

static GVariant *
test_call (const char *method, GVariant *args, const char *reply)
{
  g_autoptr (GError) err = NULL;
  GVariant *r = g_dbus_connection_call_sync (bus, NM_DBUS_SERVICE, "/org/vibeos/Test", "org.vibeos.Test", method, args,
                                             reply ? G_VARIANT_TYPE (reply) : NULL, G_DBUS_CALL_FLAGS_NONE, 30000,
                                             NULL, &err);
  g_assert_no_error (err);
  return r;
}

/* what was asked of the stand-in since the last check, one line (never a secret: the stand-in logs none) */
static char *
calls (void)
{
  g_autoptr (GVariant) r = test_call ("Calls", NULL, "(as)");
  g_autofree const char **list = NULL;
  g_variant_get (r, "(^a&s)", &list);
  char *text = g_strjoinv ("; ", (char **) list);
  g_variant_unref (test_call ("ClearCalls", NULL, NULL));
  return text;
}

static gboolean
woken (gpointer flag)
{
  *(gboolean *) flag = TRUE;
  return G_SOURCE_REMOVE;
}

/* the main context run until `done` (or 60 s: qemu is slow) */
static gboolean
wait_for (gboolean (*done) (gpointer), gpointer data)
{
  gint64 end = g_get_monotonic_time () + 60 * G_USEC_PER_SEC;
  while (!done (data) && g_get_monotonic_time () < end) {
    gboolean tick = FALSE;
    guint id = g_timeout_add (20, woken, &tick);
    g_main_context_iteration (NULL, TRUE);
    if (!tick)
      g_source_remove (id);
  }
  return done (data);
}

static NMRemoteConnection *
profile (const char *uuid)
{
  NMRemoteConnection *rc = nm_client_get_connection_by_uuid (client, uuid);
  g_assert_nonnull (rc);
  return rc;
}

static GVariant *
settings_call (const char *uuid, const char *method, GVariant *args)
{
  g_autoptr (GError) err = NULL;
  GVariant *r = g_dbus_connection_call_sync (bus, NM_DBUS_SERVICE, nm_connection_get_path (NM_CONNECTION (profile (uuid))),
                                             NM_DBUS_INTERFACE_SETTINGS_CONNECTION, method, args,
                                             G_VARIANT_TYPE ("(a{sa{sv}})"), G_DBUS_CALL_FLAGS_NONE, 30000, NULL, &err);
  g_assert_no_error (err);
  return r;
}

/* the profile as the stand-in stored it, without its secrets (GetSettings) */
static NMConnection *
stored (const char *uuid)
{
  g_autoptr (GVariant) r = settings_call (uuid, "GetSettings", NULL);
  g_autoptr (GVariant) dict = g_variant_get_child_value (r, 0);
  g_autoptr (GError) err = NULL;
  NMConnection *conn = nm_simple_connection_new_from_dbus (dict, &err);
  g_assert_no_error (err);
  return conn;
}

/* one of its stored gsm secrets (GetSecrets), or NULL; the caller compares it and never prints it */
static char *
stored_secret (const char *uuid, const char *key)
{
  g_autoptr (GVariant) r = settings_call (uuid, "GetSecrets", g_variant_new ("(s)", NM_SETTING_GSM_SETTING_NAME));
  g_autoptr (GVariant) all = g_variant_get_child_value (r, 0);
  g_autoptr (GVariant) gsm = g_variant_lookup_value (all, NM_SETTING_GSM_SETTING_NAME, G_VARIANT_TYPE_VARDICT);
  char *value = NULL;
  if (gsm)
    g_variant_lookup (gsm, key, "s", &value);
  return value;
}

/* the secret is `want` (NULL: none), and nothing of it is printed if it is not */
static void
assert_secret (const char *uuid, const char *key, const char *want)
{
  g_autofree char *have = stored_secret (uuid, key);
  if (g_strcmp0 (have, want))
    g_error ("%s: the stored %s is not the one expected", uuid, key);
}

static NMDevice *
modem (void)
{
  NMDevice *d = nm_client_get_device_by_iface (client, "cdc-wdm0");
  g_assert_nonnull (d);
  g_assert_true (NM_IS_DEVICE_MODEM (d));
  return d;
}

typedef struct {
  gboolean done, ok;
  char    *error;
} Saved;

static void
saved (GObject *src, GAsyncResult *res, gpointer data)
{
  Saved *s = data;
  g_autoptr (GError) err = NULL;
  s->ok = ns_apn_save_finish (res, &err);
  s->error = err ? g_strdup (err->message) : NULL;
  s->done = TRUE;
}

static gboolean
is_done (gpointer s)
{
  return ((Saved *) s)->done;
}

static void
check_saved (Saved *s)
{
  g_assert_true (wait_for (is_done, s));
  g_assert_cmpstr (s->error, ==, NULL);
  g_assert_true (s->ok);
}

/* `a` into `uuid`'s profile, through ns_apn_save_async with the modem */
static void
save (const NsApn *a, const char *uuid)
{
  Saved s = { 0 };
  ns_apn_save_async (client, profile (uuid), a, modem (), NULL, saved, &s);
  check_saved (&s);
}

typedef struct {
  const char *uuid, *id;
} Named;

/* libnm's copy has caught up with what NetworkManager stored */
static gboolean
has_id (gpointer data)
{
  Named *n = data;
  NMRemoteConnection *rc = nm_client_get_connection_by_uuid (client, n->uuid);
  return rc && !g_strcmp0 (nm_connection_get_id (NM_CONNECTION (rc)), n->id);
}

static gboolean
in_use (gpointer uuid)
{
  NMRemoteConnection *rc = nm_client_get_connection_by_uuid (client, uuid);
  NMActiveConnection *ac = rc ? ns_apn_active (NM_CONNECTION (rc), modem ()) : NULL;
  return ac && nm_active_connection_get_state (ac) == NM_ACTIVE_CONNECTION_STATE_ACTIVATED;
}

static void
set (char **field, const char *value)
{
  g_free (*field);
  *field = g_strdup (value);
}

/* ---- the cases, in order: each starts where the last one left the stand-in ---- */

static void
test_read (void)
{
  g_assert_true (wait_for (in_use, CARRIER));
  NMRemoteConnection *rc = profile (CARRIER);
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (rc));
  g_assert_cmpstr (a->name, ==, "Carrier");
  g_assert_cmpstr (a->apn, ==, "internet.example");
  g_assert_cmpstr (a->username, ==, "carrier");
  g_assert_cmpint (a->auth, ==, NS_APN_AUTH_PAP);
  g_assert_cmpint (a->ip, ==, NS_APN_IP_V4);
  /* NetworkManager gives no secrets with the settings, and the form reads none */
  g_assert_null (nm_setting_gsm_get_password (nm_connection_get_setting_gsm (NM_CONNECTION (rc))));
  g_assert_false (a->password_changed);
  g_assert_true (!*a->password);
  assert_secret (CARRIER, NM_SETTING_GSM_PASSWORD, PASSWORD);
  assert_secret (CARRIER, NM_SETTING_GSM_PIN, PIN);
  g_free (calls ());
}

static void
test_edit (void)
{
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (profile (CARRIER)));
  set (&a->name, "Carrier web");
  set (&a->apn, "web.example");
  save (a, CARRIER);
  /* no secrets asked for or sent; in use: activated again on the modem */
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "Update2 Carrier web; ActivateConnection Carrier web cdc-wdm0");
  Named n = { CARRIER, "Carrier web" };
  g_assert_true (wait_for (has_id, &n));
  g_assert_true (wait_for (in_use, CARRIER));

  g_autoptr (NMConnection) st = stored (CARRIER);
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (st);
  g_assert_cmpstr (nm_connection_get_id (st), ==, "Carrier web");
  g_assert_cmpstr (nm_setting_gsm_get_apn (gsm), ==, "web.example");
  g_assert_cmpstr (nm_setting_gsm_get_username (gsm), ==, "carrier");
  /* everything else as it was: the SIM, the roaming rule, the ppp setting, the priority, the route metric */
  g_assert_cmpstr (nm_setting_gsm_get_sim_id (gsm), ==, SIM);
  g_assert_cmpstr (nm_setting_gsm_get_sim_operator_id (gsm), ==, "00101");
  g_assert_true (nm_setting_gsm_get_home_only (gsm));
  NMSettingPpp *ppp = nm_connection_get_setting_ppp (st);
  g_assert_nonnull (ppp);
  g_assert_cmpuint (nm_setting_ppp_get_mru (ppp), ==, 1500);
  g_assert_false (nm_setting_ppp_get_refuse_pap (ppp));
  g_assert_true (nm_setting_ppp_get_refuse_chap (ppp));
  g_assert_cmpint (nm_setting_connection_get_autoconnect_priority (nm_connection_get_setting_connection (st)), ==, 5);
  g_assert_cmpint (nm_setting_ip_config_get_route_metric (nm_connection_get_setting_ip4_config (st)), ==, 50);
  g_assert_cmpstr (nm_setting_ip_config_get_method (nm_connection_get_setting_ip6_config (st)), ==, "ignore");
  /* and the stored password and PIN */
  assert_secret (CARRIER, NM_SETTING_GSM_PASSWORD, PASSWORD);
  assert_secret (CARRIER, NM_SETTING_GSM_PIN, PIN);
  g_free (calls ());
}

static void
test_password (void)
{
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (profile (CARRIER)));
  ns_apn_set_password (a, NEW_PASSWORD);
  save (a, CARRIER);
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "GetSecrets Carrier web gsm; Update2 Carrier web; ActivateConnection Carrier web cdc-wdm0");
  /* the new password, system-owned, and the PIN kept */
  assert_secret (CARRIER, NM_SETTING_GSM_PASSWORD, NEW_PASSWORD);
  assert_secret (CARRIER, NM_SETTING_GSM_PIN, PIN);
  g_autoptr (NMConnection) st = stored (CARRIER);
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (nm_connection_get_setting_gsm (st)), ==,
                    NM_SETTING_SECRET_FLAG_NONE);
  g_assert_true (wait_for (in_use, CARRIER));
  g_free (calls ());
}

static gboolean
has_ip6 (gpointer data)
{
  return nm_device_get_ip6_config (modem ()) != NULL && in_use (CARRIER);
}

static void
test_auth_ip (void)
{
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (profile (CARRIER)));
  a->auth = NS_APN_AUTH_CHAP;
  a->ip = NS_APN_IP_V4V6;
  save (a, CARRIER);
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "Update2 Carrier web; ActivateConnection Carrier web cdc-wdm0");
  g_autoptr (NMConnection) st = stored (CARRIER);
  NMSettingPpp *ppp = nm_connection_get_setting_ppp (st);
  g_assert_true (nm_setting_ppp_get_refuse_pap (ppp));
  g_assert_false (nm_setting_ppp_get_refuse_chap (ppp));
  g_assert_cmpuint (nm_setting_ppp_get_mru (ppp), ==, 1500);
  g_assert_cmpstr (nm_setting_ip_config_get_method (nm_connection_get_setting_ip4_config (st)), ==, "auto");
  g_assert_cmpstr (nm_setting_ip_config_get_method (nm_connection_get_setting_ip6_config (st)), ==, "auto");
  /* activated again with IPv6 too */
  g_assert_true (wait_for (has_ip6, NULL));
  assert_secret (CARRIER, NM_SETTING_GSM_PASSWORD, NEW_PASSWORD);

  /* back to IPv4 only: IPv6 "ignore" again */
  g_autoptr (NsApn) b = ns_apn_read (NM_CONNECTION (profile (CARRIER)));
  g_assert_cmpint (b->auth, ==, NS_APN_AUTH_CHAP);
  g_assert_cmpint (b->ip, ==, NS_APN_IP_V4V6);
  b->ip = NS_APN_IP_V4;
  save (b, CARRIER);
  g_autoptr (NMConnection) st2 = stored (CARRIER);
  g_assert_cmpstr (nm_setting_ip_config_get_method (nm_connection_get_setting_ip6_config (st2)), ==, "ignore");
  g_assert_true (wait_for (in_use, CARRIER));
  g_free (calls ());
}

static void
test_clear (void)
{
  /* the password taken away; the PIN is still there, so the update carries it and NetworkManager drops the rest */
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (profile (CARRIER)));
  ns_apn_set_password (a, "");
  save (a, CARRIER);
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "GetSecrets Carrier web gsm; Update2 Carrier web; ActivateConnection Carrier web cdc-wdm0");
  assert_secret (CARRIER, NM_SETTING_GSM_PASSWORD, NULL);
  assert_secret (CARRIER, NM_SETTING_GSM_PIN, PIN);
  g_autoptr (NMConnection) st = stored (CARRIER);
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (nm_connection_get_setting_gsm (st)), ==,
                    NM_SETTING_SECRET_FLAG_NOT_REQUIRED);
  g_assert_true (wait_for (in_use, CARRIER));
  g_free (calls ());
}

static void
test_refused (void)
{
  /* a form with a problem: nothing is sent */
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (profile (CARRIER)));
  set (&a->apn, "web example");
  Saved s = { 0 };
  ns_apn_save_async (client, profile (CARRIER), a, modem (), NULL, saved, &s);
  g_assert_true (wait_for (is_done, &s));
  g_assert_false (s.ok);
  g_assert_nonnull (s.error);
  g_free (s.error);
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "");
  g_autoptr (NMConnection) st = stored (CARRIER);
  g_assert_cmpstr (nm_setting_gsm_get_apn (nm_connection_get_setting_gsm (st)), ==, "web.example");
}

static char *added_uuid;

static gboolean
listed (gpointer uuid)
{
  return nm_client_get_connection_by_uuid (client, uuid) != NULL;
}

static gboolean
gone (gpointer uuid)
{
  return nm_client_get_connection_by_uuid (client, uuid) == NULL;
}

static void
test_new (void)
{
  g_autoptr (NsApn) a = ns_apn_read (NULL);
  set (&a->name, "Spare");
  set (&a->apn, "spare.example");
  set (&a->username, "spare");
  ns_apn_set_password (a, PASSWORD);
  a->auth = NS_APN_AUTH_PAP_CHAP;
  NsApnProblem problem;
  g_autoptr (GError) err = NULL;
  g_autoptr (NMConnection) conn = ns_apn_new_profile (a, SIM, "00101", &problem, &err);
  g_assert_no_error (err);
  g_assert_nonnull (conn);
  added_uuid = g_strdup (nm_connection_get_uuid (conn));
  Saved s = { 0 };
  ns_apn_add_async (client, conn, NULL, saved, &s);
  check_saved (&s);
  /* added for good, not activated: the profile in use stays */
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "AddConnection Spare");
  g_assert_true (wait_for (listed, added_uuid));
  g_assert_true (in_use (CARRIER));

  g_autoptr (NMConnection) st = stored (added_uuid);
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (st);
  g_assert_cmpstr (nm_connection_get_id (st), ==, "Spare");
  g_assert_cmpstr (nm_setting_gsm_get_apn (gsm), ==, "spare.example");
  g_assert_cmpstr (nm_setting_gsm_get_username (gsm), ==, "spare");
  g_assert_cmpstr (nm_setting_gsm_get_sim_id (gsm), ==, SIM);
  g_assert_cmpstr (nm_setting_gsm_get_sim_operator_id (gsm), ==, "00101");
  g_assert_true (nm_setting_gsm_get_home_only (gsm));
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (gsm), ==, NM_SETTING_SECRET_FLAG_NONE);
  g_assert_null (nm_setting_gsm_get_password (gsm));
  assert_secret (added_uuid, NM_SETTING_GSM_PASSWORD, PASSWORD);
  g_assert_cmpint (ns_apn_auth_of (st), ==, NS_APN_AUTH_PAP_CHAP);
  g_assert_cmpint (ns_apn_ip_of (st), ==, NS_APN_IP_V4);
  g_assert_true (nm_setting_connection_get_autoconnect (nm_connection_get_setting_connection (st)));
  g_free (calls ());
}

static void
test_new_clear (void)
{
  /* its only secret taken away: an update without secrets would keep it, so it is cleared after (ClearSecrets) */
  g_autoptr (NsApn) a = ns_apn_read (NM_CONNECTION (profile (added_uuid)));
  ns_apn_set_password (a, "");
  set (&a->username, "");
  save (a, added_uuid);
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "GetSecrets Spare gsm; Update2 Spare; ClearSecrets Spare");
  assert_secret (added_uuid, NM_SETTING_GSM_PASSWORD, NULL);
  g_autoptr (NMConnection) st = stored (added_uuid);
  g_assert_null (nm_setting_gsm_get_username (nm_connection_get_setting_gsm (st)));
  /* the other profile untouched */
  assert_secret (CARRIER, NM_SETTING_GSM_PIN, PIN);
  g_free (calls ());
}

static void
deleted (GObject *src, GAsyncResult *res, gpointer flag)
{
  g_autoptr (GError) err = NULL;
  g_assert_true (nm_remote_connection_delete_finish (NM_REMOTE_CONNECTION (src), res, &err));
  g_assert_no_error (err);
  *(gboolean *) flag = TRUE;
}

static gboolean
is_true (gpointer flag)
{
  return *(gboolean *) flag;
}

static void
test_delete (void)
{
  gboolean done = FALSE;
  nm_remote_connection_delete_async (profile (added_uuid), NULL, deleted, &done);
  g_assert_true (wait_for (is_true, &done));
  g_assert_true (wait_for (gone, added_uuid));
  g_autofree char *c = calls ();
  g_assert_cmpstr (c, ==, "Delete Spare");
  /* the one in use is still there and in use */
  g_assert_true (in_use (CARRIER));
  g_clear_pointer (&added_uuid, g_free);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  if (!g_getenv ("DBUS_SYSTEM_BUS_ADDRESS")) {
    g_print ("1..0 # SKIP run by tests/wired.sh, which starts the stand-in NetworkManager\n");
    return 0;
  }
  g_autoptr (GError) err = NULL;
  bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &err);
  g_assert_no_error (err);
  client = nm_client_new (NULL, &err);
  g_assert_no_error (err);
  g_assert_true (nm_client_get_nm_running (client));
  g_test_add_func ("/apn-nm/read", test_read);
  g_test_add_func ("/apn-nm/edit", test_edit);
  g_test_add_func ("/apn-nm/password", test_password);
  g_test_add_func ("/apn-nm/auth-ip", test_auth_ip);
  g_test_add_func ("/apn-nm/clear", test_clear);
  g_test_add_func ("/apn-nm/refused", test_refused);
  g_test_add_func ("/apn-nm/new", test_new);
  g_test_add_func ("/apn-nm/new-clear", test_new_clear);
  g_test_add_func ("/apn-nm/delete", test_delete);
  int status = g_test_run ();
  g_clear_object (&client);
  g_clear_object (&bus);
  return status;
}
