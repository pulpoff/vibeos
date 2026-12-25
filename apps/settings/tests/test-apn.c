/* ns-apn without NetworkManager: each field in and out of a gsm profile, each authentication type (the ppp setting's
 * flags NetworkManager makes the bearer's allowed-auth of) and each APN protocol (ipv4.method, ipv6.method), the form's
 * checks, a new profile as session/sim-apn makes one, and that an edit keeps everything else of the profile. Test
 * passwords only, compared and never printed. */
#include "../src/ns-apn.h"

#include <string.h>

#define PASSWORD     "test-password-1"
#define NEW_PASSWORD "test-password-2"
#define PIN          "1234"

/* a profile with much besides what the editor changes: a SIM, a PIN and a password (agent-owned), the roaming rule,
 * an initial EPS bearer, a ppp setting of PAP with its own MRU and noauth off, IPv4 with a route metric and DNS,
 * IPv6 automatic with its own address mode */
static NMConnection *
full_profile (void)
{
  NMConnection *conn = nm_simple_connection_new ();
  NMSetting *s = nm_setting_connection_new ();
  g_object_set (s, NM_SETTING_CONNECTION_ID, "Carrier", NM_SETTING_CONNECTION_UUID,
                "00000000-0000-4000-8000-000000000020", NM_SETTING_CONNECTION_TYPE, NM_SETTING_GSM_SETTING_NAME,
                NM_SETTING_CONNECTION_AUTOCONNECT, FALSE, NM_SETTING_CONNECTION_AUTOCONNECT_PRIORITY, 5, NULL);
  nm_connection_add_setting (conn, s);
  s = nm_setting_gsm_new ();
  g_object_set (s, NM_SETTING_GSM_APN, "internet.example", NM_SETTING_GSM_USERNAME, "carrier",
                NM_SETTING_GSM_PASSWORD, PASSWORD, NM_SETTING_GSM_PASSWORD_FLAGS, NM_SETTING_SECRET_FLAG_AGENT_OWNED,
                NM_SETTING_GSM_PIN, PIN, NM_SETTING_GSM_SIM_ID, "8900100000000000017",
                NM_SETTING_GSM_SIM_OPERATOR_ID, "00101", NM_SETTING_GSM_HOME_ONLY, TRUE,
                NM_SETTING_GSM_NETWORK_ID, "00101", NM_SETTING_GSM_INITIAL_EPS_BEARER_APN, "ims.example",
                NM_SETTING_GSM_INITIAL_EPS_BEARER_CONFIGURE, TRUE, NM_SETTING_GSM_MTU, 1400, NULL);
  nm_connection_add_setting (conn, s);
  s = nm_setting_ppp_new ();
  g_object_set (s, NM_SETTING_PPP_NOAUTH, FALSE, NM_SETTING_PPP_REFUSE_CHAP, TRUE, NM_SETTING_PPP_REFUSE_MSCHAP, TRUE,
                NM_SETTING_PPP_REFUSE_MSCHAPV2, TRUE, NM_SETTING_PPP_REFUSE_EAP, TRUE, NM_SETTING_PPP_MRU, 1500, NULL);
  nm_connection_add_setting (conn, s);
  s = nm_setting_ip4_config_new ();
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, "auto", NM_SETTING_IP_CONFIG_ROUTE_METRIC, (gint64) 50,
                NM_SETTING_IP_CONFIG_IGNORE_AUTO_DNS, TRUE, NULL);
  nm_setting_ip_config_add_dns (NM_SETTING_IP_CONFIG (s), "192.0.2.53");
  nm_connection_add_setting (conn, s);
  s = nm_setting_ip6_config_new ();
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, "auto", NM_SETTING_IP6_CONFIG_ADDR_GEN_MODE,
                NM_SETTING_IP6_CONFIG_ADDR_GEN_MODE_EUI64, NULL);
  nm_connection_add_setting (conn, s);
  g_autoptr (GError) err = NULL;
  g_assert_true (nm_connection_normalize (conn, NULL, NULL, &err));
  g_assert_no_error (err);
  return conn;
}

static NMSettingPpp *
ppp (NMConnection *conn)
{
  NMSettingPpp *p = nm_connection_get_setting_ppp (conn);
  g_assert_nonnull (p);
  return p;
}

static const char *
method (NMConnection *conn, gboolean v6)
{
  NMSettingIPConfig *s = v6 ? nm_connection_get_setting_ip6_config (conn) : nm_connection_get_setting_ip4_config (conn);
  g_assert_nonnull (s);
  return nm_setting_ip_config_get_method (s);
}

static void
apply_ok (const NsApn *a, NMConnection *conn)
{
  NsApnProblem problem = NS_APN_OK;
  g_autoptr (GError) err = NULL;
  g_assert_true (ns_apn_apply (a, conn, &problem, &err));
  g_assert_no_error (err);
  g_assert_cmpint (problem, ==, NS_APN_OK);
}

static void
set (char **field, const char *value)
{
  g_free (*field);
  *field = g_strdup (value);
}

/* ---- reading ---- */

static void
test_read (void)
{
  g_autoptr (NMConnection) conn = full_profile ();
  g_autoptr (NsApn) a = ns_apn_read (conn);
  g_assert_cmpstr (a->name, ==, "Carrier");
  g_assert_cmpstr (a->apn, ==, "internet.example");
  g_assert_cmpstr (a->username, ==, "carrier");
  /* the password is never read into the form */
  g_assert_false (a->password_changed);
  g_assert_true (a->password && !*a->password);
  g_assert_cmpint (a->auth, ==, NS_APN_AUTH_PAP);
  g_assert_cmpint (a->ip, ==, NS_APN_IP_V4V6);

  /* a new one: empty, IPv4 as session/sim-apn makes them, the authentication type not set */
  g_autoptr (NsApn) n = ns_apn_read (NULL);
  g_assert_cmpstr (n->name, ==, "");
  g_assert_cmpstr (n->apn, ==, "");
  g_assert_cmpstr (n->username, ==, "");
  g_assert_cmpint (n->auth, ==, NS_APN_AUTH_NOT_SET);
  g_assert_cmpint (n->ip, ==, NS_APN_IP_V4);
  g_assert_false (n->password_changed);

  /* a profile without an APN (the provider database's, auto-config) or a username */
  g_autoptr (NMConnection) bare = nm_simple_connection_new ();
  NMSetting *s = nm_setting_connection_new ();
  g_object_set (s, NM_SETTING_CONNECTION_ID, "Automatic", NULL);
  nm_connection_add_setting (bare, s);
  s = nm_setting_gsm_new ();
  g_object_set (s, NM_SETTING_GSM_AUTO_CONFIG, TRUE, NULL);
  nm_connection_add_setting (bare, s);
  g_autoptr (NsApn) b = ns_apn_read (bare);
  g_assert_cmpstr (b->apn, ==, "");
  g_assert_cmpstr (b->username, ==, "");
  g_assert_cmpint (b->auth, ==, NS_APN_AUTH_NOT_SET);
  /* no IP settings: NetworkManager's default, both families */
  g_assert_cmpint (b->ip, ==, NS_APN_IP_V4V6);
}

/* ---- the authentication type: the ppp flags, read and written ---- */

static NMConnection *
with_ppp (gboolean noauth, gboolean pap, gboolean chap, gboolean mschap, gboolean mschapv2, gboolean eap)
{
  NMConnection *conn = nm_simple_connection_new ();
  NMSetting *s = nm_setting_ppp_new ();
  g_object_set (s, NM_SETTING_PPP_NOAUTH, noauth, NM_SETTING_PPP_REFUSE_PAP, !pap, NM_SETTING_PPP_REFUSE_CHAP, !chap,
                NM_SETTING_PPP_REFUSE_MSCHAP, !mschap, NM_SETTING_PPP_REFUSE_MSCHAPV2, !mschapv2,
                NM_SETTING_PPP_REFUSE_EAP, !eap, NULL);
  nm_connection_add_setting (conn, s);
  return conn;
}

static NsApnAuth
auth_of (gboolean noauth, gboolean pap, gboolean chap, gboolean mschap, gboolean mschapv2, gboolean eap)
{
  g_autoptr (NMConnection) conn = with_ppp (noauth, pap, chap, mschap, mschapv2, eap);
  return ns_apn_auth_of (conn);
}

static void
test_auth_read (void)
{
  g_autoptr (NMConnection) none = nm_simple_connection_new ();
  g_assert_cmpint (ns_apn_auth_of (none), ==, NS_APN_AUTH_NOT_SET);
  /* allowed-auth "none" alone: noauth, every method refused */
  g_assert_cmpint (auth_of (TRUE, FALSE, FALSE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_NONE);
  /* nothing allowed (noauth off, every method refused): ModemManager's default, as without the setting */
  g_assert_cmpint (auth_of (FALSE, FALSE, FALSE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_NOT_SET);
  /* a method, with noauth on or off */
  g_assert_cmpint (auth_of (TRUE, TRUE, FALSE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_PAP);
  g_assert_cmpint (auth_of (FALSE, TRUE, FALSE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_PAP);
  g_assert_cmpint (auth_of (TRUE, FALSE, TRUE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_CHAP);
  g_assert_cmpint (auth_of (FALSE, FALSE, TRUE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_CHAP);
  g_assert_cmpint (auth_of (TRUE, TRUE, TRUE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_PAP_CHAP);
  g_assert_cmpint (auth_of (FALSE, TRUE, TRUE, FALSE, FALSE, FALSE), ==, NS_APN_AUTH_PAP_CHAP);
  /* MSCHAP, MSCHAPv2 or EAP allowed: none of Android's four, named by its methods */
  g_assert_cmpint (auth_of (TRUE, TRUE, TRUE, TRUE, TRUE, TRUE), ==, NS_APN_AUTH_OTHER);
  g_assert_cmpint (auth_of (FALSE, FALSE, FALSE, FALSE, TRUE, FALSE), ==, NS_APN_AUTH_OTHER);
  g_assert_cmpint (auth_of (TRUE, FALSE, FALSE, FALSE, FALSE, TRUE), ==, NS_APN_AUTH_OTHER);
  g_autoptr (NMConnection) all = with_ppp (TRUE, TRUE, TRUE, TRUE, TRUE, TRUE);
  g_autofree char *names = ns_apn_auth_names (all);
  g_assert_cmpstr (names, ==, "PAP, CHAP, MSCHAP, MSCHAPv2, EAP");
  g_autoptr (NMConnection) v2 = with_ppp (FALSE, FALSE, FALSE, FALSE, TRUE, FALSE);
  g_autofree char *names2 = ns_apn_auth_names (v2);
  g_assert_cmpstr (names2, ==, "MSCHAPv2");
}

static void
check_flags (NMConnection *conn, gboolean noauth, gboolean pap, gboolean chap)
{
  NMSettingPpp *p = ppp (conn);
  g_assert_cmpint (nm_setting_ppp_get_noauth (p), ==, noauth);
  g_assert_cmpint (nm_setting_ppp_get_refuse_pap (p), ==, !pap);
  g_assert_cmpint (nm_setting_ppp_get_refuse_chap (p), ==, !chap);
  g_assert_true (nm_setting_ppp_get_refuse_mschap (p));
  g_assert_true (nm_setting_ppp_get_refuse_mschapv2 (p));
  g_assert_true (nm_setting_ppp_get_refuse_eap (p));
}

static void
test_auth_write (void)
{
  /* each type into a profile without a ppp setting (session/sim-apn's): one is added */
  const struct {
    NsApnAuth auth;
    gboolean  pap, chap;
  } types[] = { { NS_APN_AUTH_NONE, FALSE, FALSE }, { NS_APN_AUTH_PAP, TRUE, FALSE }, { NS_APN_AUTH_CHAP, FALSE, TRUE },
                { NS_APN_AUTH_PAP_CHAP, TRUE, TRUE } };
  for (guint i = 0; i < G_N_ELEMENTS (types); i++) {
    g_autoptr (NMConnection) conn = full_profile ();
    nm_connection_remove_setting (conn, NM_TYPE_SETTING_PPP);
    g_autoptr (NsApn) a = ns_apn_read (conn);
    g_assert_cmpint (a->auth, ==, NS_APN_AUTH_NOT_SET);
    a->auth = types[i].auth;
    apply_ok (a, conn);
    /* noauth stays on beside a method (the ppp setting's default) */
    check_flags (conn, TRUE, types[i].pap, types[i].chap);
    g_assert_cmpint (ns_apn_auth_of (conn), ==, types[i].auth);
  }
  /* from PAP (noauth off: kept beside a method) to each */
  for (guint i = 0; i < G_N_ELEMENTS (types); i++) {
    g_autoptr (NMConnection) conn = full_profile ();
    g_autoptr (NsApn) a = ns_apn_read (conn);
    a->auth = types[i].auth;
    apply_ok (a, conn);
    check_flags (conn, types[i].auth == NS_APN_AUTH_NONE, types[i].pap, types[i].chap);
    g_assert_cmpint (ns_apn_auth_of (conn), ==, types[i].auth);
    g_assert_cmpuint (nm_setting_ppp_get_mru (ppp (conn)), ==, 1500);
  }
  /* the profile's own others, or not set, picked again: the ppp setting as it was */
  g_autoptr (NMConnection) other = with_ppp (TRUE, FALSE, FALSE, FALSE, TRUE, FALSE);
  NMSetting *s = nm_setting_connection_new ();
  g_object_set (s, NM_SETTING_CONNECTION_ID, "x", NM_SETTING_CONNECTION_UUID, "00000000-0000-4000-8000-000000000030",
                NM_SETTING_CONNECTION_TYPE, NM_SETTING_GSM_SETTING_NAME, NULL);
  nm_connection_add_setting (other, s);
  nm_connection_add_setting (other, nm_setting_gsm_new ());
  g_autoptr (NsApn) a = ns_apn_read (other);
  set (&a->apn, "internet");
  g_assert_cmpint (a->auth, ==, NS_APN_AUTH_OTHER);
  apply_ok (a, other);
  g_assert_true (nm_setting_ppp_get_refuse_pap (ppp (other)));
  g_assert_false (nm_setting_ppp_get_refuse_mschapv2 (ppp (other)));
  g_assert_true (nm_setting_ppp_get_refuse_eap (ppp (other)));
  g_autoptr (NMConnection) unset = full_profile ();
  nm_connection_remove_setting (unset, NM_TYPE_SETTING_PPP);
  g_autoptr (NsApn) u = ns_apn_read (unset);
  apply_ok (u, unset);
  g_assert_null (nm_connection_get_setting_ppp (unset));
}

/* ---- the APN protocol: ipv4.method and ipv6.method ---- */

static NMConnection *
with_methods (const char *m4, const char *m6)
{
  NMConnection *conn = full_profile ();
  g_object_set (nm_connection_get_setting_ip4_config (conn), NM_SETTING_IP_CONFIG_METHOD, m4, NULL);
  if (g_strcmp0 (m4, "auto"))
    nm_setting_ip_config_clear_dns (nm_connection_get_setting_ip4_config (conn));
  g_object_set (nm_connection_get_setting_ip6_config (conn), NM_SETTING_IP_CONFIG_METHOD, m6, NULL);
  return conn;
}

static void
test_ip (void)
{
  const struct {
    const char *m4, *m6;
    NsApnIp     ip;
  } read[] = { { "auto", "ignore", NS_APN_IP_V4 }, { "auto", "disabled", NS_APN_IP_V4 },
               { "disabled", "auto", NS_APN_IP_V6 }, { "auto", "auto", NS_APN_IP_V4V6 },
               { "disabled", "ignore", NS_APN_IP_NONE }, { "disabled", "disabled", NS_APN_IP_NONE } };
  for (guint i = 0; i < G_N_ELEMENTS (read); i++) {
    g_autoptr (NMConnection) conn = with_methods (read[i].m4, read[i].m6);
    g_assert_cmpint (ns_apn_ip_of (conn), ==, read[i].ip);
  }

  /* from each to each: a family turned on is automatic, one turned off is IPv4 "disabled" or IPv6 "ignore", one left
   * as it was keeps its method ("disabled" stays "disabled") */
  const struct {
    const char *m4, *m6;
  } from[] = { { "auto", "ignore" }, { "auto", "disabled" }, { "disabled", "auto" }, { "auto", "auto" },
               { "disabled", "ignore" } };
  for (guint f = 0; f < G_N_ELEMENTS (from); f++) {
    for (NsApnIp to = NS_APN_IP_V4; to < NS_APN_IP_CHOICES; to++) {
      g_autoptr (NMConnection) conn = with_methods (from[f].m4, from[f].m6);
      NsApnIp was = ns_apn_ip_of (conn);
      g_autoptr (NsApn) a = ns_apn_read (conn);
      a->ip = to;
      apply_ok (a, conn);
      g_assert_cmpint (ns_apn_ip_of (conn), ==, to);
      gboolean v4 = to != NS_APN_IP_V6, v6 = to != NS_APN_IP_V4;
      gboolean was4 = was == NS_APN_IP_V4 || was == NS_APN_IP_V4V6, was6 = was == NS_APN_IP_V6 || was == NS_APN_IP_V4V6;
      g_assert_cmpstr (method (conn, FALSE), ==, v4 == was4 ? from[f].m4 : v4 ? "auto" : "disabled");
      g_assert_cmpstr (method (conn, TRUE), ==, v6 == was6 ? from[f].m6 : v6 ? "auto" : "ignore");
    }
  }

  /* IPv4 turned off: its DNS server goes (NetworkManager allows none then); IPv6 left on keeps its address mode */
  g_autoptr (NMConnection) conn = full_profile ();
  g_autoptr (NsApn) a = ns_apn_read (conn);
  a->ip = NS_APN_IP_V6;
  apply_ok (a, conn);
  g_assert_cmpstr (method (conn, FALSE), ==, "disabled");
  g_assert_cmpuint (nm_setting_ip_config_get_num_dns (nm_connection_get_setting_ip4_config (conn)), ==, 0);
  g_assert_cmpint (nm_setting_ip6_config_get_addr_gen_mode (NM_SETTING_IP6_CONFIG (nm_connection_get_setting_ip6_config (conn))),
                   ==, NM_SETTING_IP6_CONFIG_ADDR_GEN_MODE_EUI64);
  /* neither, picked again: as it was */
  g_autoptr (NMConnection) off = with_methods ("disabled", "ignore");
  g_autoptr (NsApn) o = ns_apn_read (off);
  g_assert_cmpint (o->ip, ==, NS_APN_IP_NONE);
  apply_ok (o, off);
  g_assert_cmpstr (method (off, FALSE), ==, "disabled");
  g_assert_cmpstr (method (off, TRUE), ==, "ignore");
}

/* ---- the fields ---- */

static void
test_fields (void)
{
  g_autoptr (NMConnection) conn = full_profile ();
  g_autoptr (NsApn) a = ns_apn_read (conn);
  /* the name and the APN as typed, without the spaces at their ends */
  set (&a->name, "  Work data ");
  set (&a->apn, " web.example-1_a ");
  set (&a->username, "someone");
  apply_ok (a, conn);
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (conn);
  g_assert_cmpstr (nm_connection_get_id (conn), ==, "Work data");
  g_assert_cmpstr (nm_setting_gsm_get_apn (gsm), ==, "web.example-1_a");
  g_assert_cmpstr (nm_setting_gsm_get_username (gsm), ==, "someone");
  /* the password not typed: the profile's own and its flags stay */
  g_assert_true (!g_strcmp0 (nm_setting_gsm_get_password (gsm), PASSWORD));
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (gsm), ==, NM_SETTING_SECRET_FLAG_AGENT_OWNED);
  g_assert_true (!g_strcmp0 (nm_setting_gsm_get_pin (gsm), PIN));

  /* a username taken away: none (NetworkManager refuses an empty one) */
  set (&a->username, "");
  apply_ok (a, conn);
  g_assert_null (nm_setting_gsm_get_username (nm_connection_get_setting_gsm (conn)));

  /* a new password: system-owned, as the Wi-Fi passwords */
  ns_apn_set_password (a, NEW_PASSWORD);
  g_assert_true (a->password_changed);
  apply_ok (a, conn);
  gsm = nm_connection_get_setting_gsm (conn);
  g_assert_true (!g_strcmp0 (nm_setting_gsm_get_password (gsm), NEW_PASSWORD));
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (gsm), ==, NM_SETTING_SECRET_FLAG_NONE);
  g_assert_true (!g_strcmp0 (nm_setting_gsm_get_pin (gsm), PIN));

  /* the password taken away: none, and none needed */
  ns_apn_set_password (a, "");
  apply_ok (a, conn);
  gsm = nm_connection_get_setting_gsm (conn);
  g_assert_null (nm_setting_gsm_get_password (gsm));
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (gsm), ==, NM_SETTING_SECRET_FLAG_NOT_REQUIRED);
  ns_apn_set_password (a, NULL);
  g_assert_true (a->password && !*a->password);

  /* an APN typed for a profile that took the provider database's: auto-config off, as NetworkManager wants */
  g_autoptr (NMConnection) bare = full_profile ();
  g_object_set (nm_connection_get_setting_gsm (bare), NM_SETTING_GSM_APN, NULL, NM_SETTING_GSM_USERNAME, NULL,
                NM_SETTING_GSM_PASSWORD, NULL, NM_SETTING_GSM_AUTO_CONFIG, TRUE, NULL);
  g_autoptr (NsApn) b = ns_apn_read (bare);
  set (&b->apn, "internet");
  apply_ok (b, bare);
  g_assert_false (nm_setting_gsm_get_auto_config (nm_connection_get_setting_gsm (bare)));
  g_assert_cmpstr (nm_setting_gsm_get_apn (nm_connection_get_setting_gsm (bare)), ==, "internet");
}

/* ---- the checks ---- */

static NsApnProblem
check (const char *name, const char *apn)
{
  g_autoptr (NsApn) a = ns_apn_read (NULL);
  set (&a->name, name);
  set (&a->apn, apn);
  return ns_apn_check (a);
}

static void
test_check (void)
{
  g_assert_cmpint (check ("Data", "internet"), ==, NS_APN_OK);
  g_assert_cmpint (check ("Data", "Web.Example-1_x"), ==, NS_APN_OK);
  g_assert_cmpint (check ("Data", "  internet  "), ==, NS_APN_OK);
  /* the name first, as Android checks them */
  g_assert_cmpint (check ("", ""), ==, NS_APN_NO_NAME);
  g_assert_cmpint (check ("   ", "internet"), ==, NS_APN_NO_NAME);
  g_assert_cmpint (check ("Data", ""), ==, NS_APN_NO_APN);
  g_assert_cmpint (check ("Data", " \t "), ==, NS_APN_NO_APN);
  /* 64 characters at most, NetworkManager's limit */
  g_autofree char *max = g_strnfill (64, 'a');
  g_autofree char *over = g_strnfill (65, 'a');
  g_assert_cmpint (check ("Data", max), ==, NS_APN_OK);
  g_assert_cmpint (check ("Data", over), ==, NS_APN_APN_TOO_LONG);
  /* letters A-Z, digits, '.', '-' and '_' only */
  const char *bad[] = { "web example", "user@internet", "internet/1", "интернет", "ü.example", "a,b", "a:b", "*" };
  for (guint i = 0; i < G_N_ELEMENTS (bad); i++)
    g_assert_cmpint (check ("Data", bad[i]), ==, NS_APN_APN_BAD_CHARS);
  g_assert_cmpint (ns_apn_check_apn (NULL), ==, NS_APN_NO_APN);

  /* a form with a problem changes nothing */
  g_autoptr (NMConnection) conn = full_profile ();
  g_autoptr (NMConnection) before = nm_simple_connection_new_clone (conn);
  g_autoptr (NsApn) a = ns_apn_read (conn);
  set (&a->apn, "web example");
  a->auth = NS_APN_AUTH_CHAP;
  NsApnProblem problem;
  g_autoptr (GError) err = NULL;
  g_assert_false (ns_apn_apply (a, conn, &problem, &err));
  g_assert_no_error (err);
  g_assert_cmpint (problem, ==, NS_APN_APN_BAD_CHARS);
  g_assert_true (nm_connection_compare (conn, before, NM_SETTING_COMPARE_FLAG_EXACT));
  set (&a->apn, "internet");
  set (&a->name, "");
  g_assert_false (ns_apn_apply (a, conn, &problem, &err));
  g_assert_cmpint (problem, ==, NS_APN_NO_NAME);
  g_assert_true (nm_connection_compare (conn, before, NM_SETTING_COMPARE_FLAG_EXACT));
}

/* ---- an edit keeps the rest ---- */

static gint
by_text (gconstpointer a, gconstpointer b)
{
  return g_strcmp0 (*(char *const *) a, *(char *const *) b);
}

/* the properties `after` differs from `before` in, "setting.property" sorted, ", " between */
static char *
changed (NMConnection *before, NMConnection *after)
{
  g_autoptr (GHashTable) diffs = NULL;
  if (nm_connection_diff (before, after, NM_SETTING_COMPARE_FLAG_EXACT, &diffs))
    return g_strdup ("");
  g_autoptr (GPtrArray) keys = g_ptr_array_new_with_free_func (g_free);
  GHashTableIter it, pit;
  gpointer setting, props, prop;
  g_hash_table_iter_init (&it, diffs);
  while (g_hash_table_iter_next (&it, &setting, &props)) {
    g_hash_table_iter_init (&pit, props);
    while (g_hash_table_iter_next (&pit, &prop, NULL))
      g_ptr_array_add (keys, g_strdup_printf ("%s.%s", (char *) setting, (char *) prop));
  }
  g_ptr_array_sort (keys, by_text);
  g_ptr_array_add (keys, NULL);
  return g_strjoinv (", ", (char **) keys->pdata);
}

static void
test_keeps (void)
{
  /* nothing changed in the form: nothing changes (the APN was there, auto-config was off) */
  g_autoptr (NMConnection) conn = full_profile ();
  g_autoptr (NMConnection) before = nm_simple_connection_new_clone (conn);
  g_autoptr (NsApn) a = ns_apn_read (conn);
  apply_ok (a, conn);
  g_autofree char *none = changed (before, conn);
  g_assert_cmpstr (none, ==, "");

  /* every field changed: those properties only */
  set (&a->name, "Work");
  set (&a->apn, "work.example");
  set (&a->username, "worker");
  ns_apn_set_password (a, NEW_PASSWORD);
  a->auth = NS_APN_AUTH_PAP_CHAP;
  a->ip = NS_APN_IP_V6;
  apply_ok (a, conn);
  g_autofree char *all = changed (before, conn);
  g_assert_cmpstr (all, ==, "connection.id, gsm.apn, gsm.password, gsm.password-flags, gsm.username, "
                            "ipv4.dns, ipv4.method, ppp.refuse-chap");
  /* the rest as it was */
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (conn);
  g_assert_cmpstr (nm_setting_gsm_get_sim_id (gsm), ==, "8900100000000000017");
  g_assert_cmpstr (nm_setting_gsm_get_sim_operator_id (gsm), ==, "00101");
  g_assert_cmpstr (nm_setting_gsm_get_network_id (gsm), ==, "00101");
  g_assert_true (nm_setting_gsm_get_home_only (gsm));
  g_assert_cmpstr (nm_setting_gsm_get_initial_eps_apn (gsm), ==, "ims.example");
  g_assert_true (!g_strcmp0 (nm_setting_gsm_get_pin (gsm), PIN));
  NMSettingConnection *sc = nm_connection_get_setting_connection (conn);
  g_assert_cmpstr (nm_setting_connection_get_uuid (sc), ==, "00000000-0000-4000-8000-000000000020");
  g_assert_false (nm_setting_connection_get_autoconnect (sc));
  g_assert_cmpint (nm_setting_connection_get_autoconnect_priority (sc), ==, 5);
  g_assert_cmpint (nm_setting_ip_config_get_route_metric (nm_connection_get_setting_ip4_config (conn)), ==, 50);
}

/* ---- a new profile ---- */

static void
test_new (void)
{
  g_autoptr (NsApn) a = ns_apn_read (NULL);
  set (&a->name, "My data");
  set (&a->apn, "internet.example");
  NsApnProblem problem;
  g_autoptr (GError) err = NULL;
  g_autoptr (NMConnection) conn = ns_apn_new_profile (a, "8900100000000000017", "00101", &problem, &err);
  g_assert_no_error (err);
  g_assert_nonnull (conn);
  g_assert_true (nm_connection_verify (conn, &err));
  NMSettingConnection *sc = nm_connection_get_setting_connection (conn);
  g_assert_cmpstr (nm_setting_connection_get_connection_type (sc), ==, NM_SETTING_GSM_SETTING_NAME);
  g_assert_cmpstr (nm_setting_connection_get_id (sc), ==, "My data");
  g_assert_true (g_uuid_string_is_valid (nm_setting_connection_get_uuid (sc)));
  g_assert_true (nm_setting_connection_get_autoconnect (sc));
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (conn);
  g_assert_cmpstr (nm_setting_gsm_get_apn (gsm), ==, "internet.example");
  g_assert_cmpstr (nm_setting_gsm_get_sim_id (gsm), ==, "8900100000000000017");
  g_assert_cmpstr (nm_setting_gsm_get_sim_operator_id (gsm), ==, "00101");
  g_assert_true (nm_setting_gsm_get_home_only (gsm));
  g_assert_null (nm_setting_gsm_get_username (gsm));
  g_assert_null (nm_setting_gsm_get_password (gsm));
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (gsm), ==, NM_SETTING_SECRET_FLAG_NOT_REQUIRED);
  g_assert_null (nm_connection_get_setting_ppp (conn));
  g_assert_cmpstr (method (conn, FALSE), ==, "auto");
  g_assert_cmpstr (method (conn, TRUE), ==, "ignore");

  /* with a username, a password, CHAP and both families; a SIM not known, an operator NetworkManager would refuse */
  set (&a->username, "someone");
  ns_apn_set_password (a, PASSWORD);
  a->auth = NS_APN_AUTH_CHAP;
  a->ip = NS_APN_IP_V4V6;
  g_autoptr (NMConnection) more = ns_apn_new_profile (a, NULL, "0010", &problem, &err);
  g_assert_no_error (err);
  g_assert_nonnull (more);
  gsm = nm_connection_get_setting_gsm (more);
  g_assert_null (nm_setting_gsm_get_sim_id (gsm));
  g_assert_null (nm_setting_gsm_get_sim_operator_id (gsm));
  g_assert_cmpstr (nm_setting_gsm_get_username (gsm), ==, "someone");
  g_assert_true (!g_strcmp0 (nm_setting_gsm_get_password (gsm), PASSWORD));
  g_assert_cmpuint (nm_setting_gsm_get_password_flags (gsm), ==, NM_SETTING_SECRET_FLAG_NONE);
  check_flags (more, TRUE, FALSE, TRUE);
  g_assert_cmpstr (method (more, FALSE), ==, "auto");
  g_assert_cmpstr (method (more, TRUE), ==, "auto");
  g_autoptr (NMConnection) letters = ns_apn_new_profile (a, "", "0010a", &problem, &err);
  g_assert_null (nm_setting_gsm_get_sim_operator_id (nm_connection_get_setting_gsm (letters)));
  g_assert_null (nm_setting_gsm_get_sim_id (nm_connection_get_setting_gsm (letters)));

  /* nothing made of a form with a problem */
  set (&a->apn, "");
  g_assert_null (ns_apn_new_profile (a, NULL, NULL, &problem, &err));
  g_assert_cmpint (problem, ==, NS_APN_NO_APN);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/apn/read", test_read);
  g_test_add_func ("/apn/auth-read", test_auth_read);
  g_test_add_func ("/apn/auth-write", test_auth_write);
  g_test_add_func ("/apn/ip", test_ip);
  g_test_add_func ("/apn/fields", test_fields);
  g_test_add_func ("/apn/check", test_check);
  g_test_add_func ("/apn/keeps", test_keeps);
  g_test_add_func ("/apn/new", test_new);
  return g_test_run ();
}
