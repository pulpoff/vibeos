#include "ns-apn.h"

#include <string.h>

/* ModemManager's MMBearerAllowedAuth, as NetworkManager builds it from the ppp setting */
enum {
  ALLOW_NONE     = 1 << 0,
  ALLOW_PAP      = 1 << 1,
  ALLOW_CHAP     = 1 << 2,
  ALLOW_MSCHAP   = 1 << 3,
  ALLOW_MSCHAPV2 = 1 << 4,
  ALLOW_EAP      = 1 << 5,
};
#define ALLOW_OTHERS (ALLOW_MSCHAP | ALLOW_MSCHAPV2 | ALLOW_EAP)

/* NetworkManager's limit for gsm.apn */
#define APN_MAX 64

/* create_gsm_connect_properties (NetworkManager, src/core/devices/wwan/nm-modem-broadband.c), word for word */
static guint
allowed_auth (NMSettingPpp *ppp)
{
  guint allowed = 0;
  if (nm_setting_ppp_get_noauth (ppp))
    allowed = ALLOW_NONE;
  if (!nm_setting_ppp_get_refuse_pap (ppp))
    allowed |= ALLOW_PAP;
  if (!nm_setting_ppp_get_refuse_chap (ppp))
    allowed |= ALLOW_CHAP;
  if (!nm_setting_ppp_get_refuse_mschap (ppp))
    allowed |= ALLOW_MSCHAP;
  if (!nm_setting_ppp_get_refuse_mschapv2 (ppp))
    allowed |= ALLOW_MSCHAPV2;
  if (!nm_setting_ppp_get_refuse_eap (ppp))
    allowed |= ALLOW_EAP;
  return allowed;
}

NsApnAuth
ns_apn_auth_of (NMConnection *conn)
{
  NMSettingPpp *ppp = conn ? nm_connection_get_setting_ppp (conn) : NULL;
  if (!ppp)
    return NS_APN_AUTH_NOT_SET;
  guint allowed = allowed_auth (ppp);
  if (!allowed)
    return NS_APN_AUTH_NOT_SET;
  if (allowed == ALLOW_NONE)
    return NS_APN_AUTH_NONE;
  if (allowed & ALLOW_OTHERS)
    return NS_APN_AUTH_OTHER;
  /* "none" beside a method (noauth, NetworkManager's default): the bearer takes the method (ModemManager's QMI and
   * MBIM bearers both do) */
  if ((allowed & (ALLOW_PAP | ALLOW_CHAP)) == (ALLOW_PAP | ALLOW_CHAP))
    return NS_APN_AUTH_PAP_CHAP;
  return allowed & ALLOW_PAP ? NS_APN_AUTH_PAP : NS_APN_AUTH_CHAP;
}

char *
ns_apn_auth_names (NMConnection *conn)
{
  NMSettingPpp *ppp = conn ? nm_connection_get_setting_ppp (conn) : NULL;
  guint allowed = ppp ? allowed_auth (ppp) : 0;
  static const struct {
    guint       bit;
    const char *name;
  } names[] = { { ALLOW_PAP, "PAP" }, { ALLOW_CHAP, "CHAP" }, { ALLOW_MSCHAP, "MSCHAP" },
                { ALLOW_MSCHAPV2, "MSCHAPv2" }, { ALLOW_EAP, "EAP" } };
  GString *s = g_string_new (NULL);
  for (guint i = 0; i < G_N_ELEMENTS (names); i++) {
    if (!(allowed & names[i].bit))
      continue;
    if (s->len)
      g_string_append (s, ", ");
    g_string_append (s, names[i].name);
  }
  return g_string_free (s, FALSE);
}

/* nm_modem_get_connection_ip_type's reading (NetworkManager, src/core/devices/wwan/nm-modem.c): a family is on
 * unless IPv4 is "disabled", or IPv6 "ignore" or "disabled"; a profile without the setting has it on */
static gboolean
family_on (NMConnection *conn, gboolean v6)
{
  NMSettingIPConfig *s = v6 ? nm_connection_get_setting_ip6_config (conn) : nm_connection_get_setting_ip4_config (conn);
  const char *m = s ? nm_setting_ip_config_get_method (s) : NULL;
  if (v6)
    return g_strcmp0 (m, NM_SETTING_IP6_CONFIG_METHOD_IGNORE) && g_strcmp0 (m, NM_SETTING_IP6_CONFIG_METHOD_DISABLED);
  return g_strcmp0 (m, NM_SETTING_IP4_CONFIG_METHOD_DISABLED) != 0;
}

NsApnIp
ns_apn_ip_of (NMConnection *conn)
{
  gboolean v4 = family_on (conn, FALSE), v6 = family_on (conn, TRUE);
  return v4 && v6 ? NS_APN_IP_V4V6 : v4 ? NS_APN_IP_V4 : v6 ? NS_APN_IP_V6 : NS_APN_IP_NONE;
}

static char *
dup_or_empty (const char *s)
{
  return g_strdup (s ? s : "");
}

NsApn *
ns_apn_read (NMConnection *conn)
{
  NsApn *a = g_new0 (NsApn, 1);
  NMSettingGsm *gsm = conn ? nm_connection_get_setting_gsm (conn) : NULL;
  a->name = dup_or_empty (conn ? nm_connection_get_id (conn) : NULL);
  a->apn = dup_or_empty (gsm ? nm_setting_gsm_get_apn (gsm) : NULL);
  a->username = dup_or_empty (gsm ? nm_setting_gsm_get_username (gsm) : NULL);
  a->password = g_strdup ("");
  a->auth = conn ? ns_apn_auth_of (conn) : NS_APN_AUTH_NOT_SET;
  a->ip = conn ? ns_apn_ip_of (conn) : NS_APN_IP_V4;
  return a;
}

static void
wipe (char *secret)
{
  if (secret) {
    explicit_bzero (secret, strlen (secret));
    g_free (secret);
  }
}

void
ns_apn_free (NsApn *a)
{
  if (!a)
    return;
  g_free (a->name);
  g_free (a->apn);
  g_free (a->username);
  wipe (a->password);
  g_free (a);
}

void
ns_apn_set_password (NsApn *a, const char *password)
{
  wipe (a->password);
  a->password = g_strdup (password ? password : "");
  a->password_changed = TRUE;
}

NsApnProblem
ns_apn_check_apn (const char *apn)
{
  g_autofree char *t = g_strstrip (g_strdup (apn ? apn : ""));
  if (!*t)
    return NS_APN_NO_APN;
  if (strlen (t) > APN_MAX)
    return NS_APN_APN_TOO_LONG;
  for (const char *p = t; *p; p++)
    if (!g_ascii_isalnum (*p) && *p != '.' && *p != '_' && *p != '-')
      return NS_APN_APN_BAD_CHARS;
  return NS_APN_OK;
}

NsApnProblem
ns_apn_check (const NsApn *a)
{
  g_autofree char *name = g_strstrip (g_strdup (a->name ? a->name : ""));
  if (!*name)
    return NS_APN_NO_NAME;
  return ns_apn_check_apn (a->apn);
}

static void
password_into (NMConnection *conn, const char *password)
{
  NMSettingGsm *gsm = nm_connection_get_setting_gsm (conn);
  /* system-owned, as the Wi-Fi passwords; none needs none, so that NetworkManager does not ask an agent for one */
  if (password && *password)
    g_object_set (gsm, NM_SETTING_GSM_PASSWORD, password, NM_SETTING_GSM_PASSWORD_FLAGS, NM_SETTING_SECRET_FLAG_NONE,
                  NULL);
  else
    g_object_set (gsm, NM_SETTING_GSM_PASSWORD, NULL, NM_SETTING_GSM_PASSWORD_FLAGS,
                  NM_SETTING_SECRET_FLAG_NOT_REQUIRED, NULL);
}

static void
auth_into (NMConnection *conn, NsApnAuth auth)
{
  NMSettingPpp *ppp = nm_connection_get_setting_ppp (conn);
  if (!ppp) {
    ppp = NM_SETTING_PPP (nm_setting_ppp_new ());
    nm_connection_add_setting (conn, NM_SETTING (ppp));
  }
  gboolean pap = auth == NS_APN_AUTH_PAP || auth == NS_APN_AUTH_PAP_CHAP;
  gboolean chap = auth == NS_APN_AUTH_CHAP || auth == NS_APN_AUTH_PAP_CHAP;
  /* the other methods refused: Android's four types have none of them. noauth is "none" only for None; beside a
   * method it is left as it is (on by default), which no bearer takes for "none" and pppd needs */
  g_object_set (ppp, NM_SETTING_PPP_REFUSE_PAP, !pap, NM_SETTING_PPP_REFUSE_CHAP, !chap,
                NM_SETTING_PPP_REFUSE_MSCHAP, TRUE, NM_SETTING_PPP_REFUSE_MSCHAPV2, TRUE, NM_SETTING_PPP_REFUSE_EAP,
                TRUE, NULL);
  if (auth == NS_APN_AUTH_NONE)
    g_object_set (ppp, NM_SETTING_PPP_NOAUTH, TRUE, NULL);
}

/* one family on or off; a family already so is left exactly as it was */
static void
family_into (NMConnection *conn, gboolean v6, gboolean on)
{
  if (family_on (conn, v6) == on)
    return;
  NMSettingIPConfig *s = v6 ? nm_connection_get_setting_ip6_config (conn) : nm_connection_get_setting_ip4_config (conn);
  if (!s) {
    s = NM_SETTING_IP_CONFIG (v6 ? nm_setting_ip6_config_new () : nm_setting_ip4_config_new ());
    nm_connection_add_setting (conn, NM_SETTING (s));
  }
  /* IPv6 off as session/sim-apn has it ("ignore"); IPv4 has no "ignore" */
  const char *method = on ? "auto" : v6 ? NM_SETTING_IP6_CONFIG_METHOD_IGNORE : NM_SETTING_IP4_CONFIG_METHOD_DISABLED;
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, method, NULL);
  if (!on) {
    /* what NetworkManager allows no family that is off */
    g_object_set (s, NM_SETTING_IP_CONFIG_GATEWAY, NULL, NULL);
    nm_setting_ip_config_clear_addresses (s);
    nm_setting_ip_config_clear_dns (s);
    nm_setting_ip_config_clear_dns_searches (s);
  }
}

gboolean
ns_apn_apply (const NsApn *a, NMConnection *conn, NsApnProblem *problem, GError **error)
{
  *problem = ns_apn_check (a);
  if (*problem != NS_APN_OK)
    return FALSE;
  g_autoptr (NMConnection) copy = nm_simple_connection_new_clone (conn);
  NMSettingConnection *sc = nm_connection_get_setting_connection (copy);
  if (!sc) {
    sc = NM_SETTING_CONNECTION (nm_setting_connection_new ());
    nm_connection_add_setting (copy, NM_SETTING (sc));
  }
  g_autofree char *name = g_strstrip (g_strdup (a->name));
  g_object_set (sc, NM_SETTING_CONNECTION_ID, name, NULL);

  NMSettingGsm *gsm = nm_connection_get_setting_gsm (copy);
  if (!gsm) {
    gsm = NM_SETTING_GSM (nm_setting_gsm_new ());
    nm_connection_add_setting (copy, NM_SETTING (gsm));
  }
  g_autofree char *apn = g_strstrip (g_strdup (a->apn));
  /* an APN typed in is the one: the database's (auto-config) would win over it, and NetworkManager refuses both */
  g_object_set (gsm, NM_SETTING_GSM_APN, apn, NM_SETTING_GSM_USERNAME, a->username && *a->username ? a->username : NULL,
                NM_SETTING_GSM_AUTO_CONFIG, FALSE, NULL);
  if (a->password_changed)
    password_into (copy, a->password);

  if (a->auth < NS_APN_AUTH_CHOICES && a->auth != ns_apn_auth_of (conn))
    auth_into (copy, a->auth);
  if (a->ip < NS_APN_IP_CHOICES && a->ip != ns_apn_ip_of (conn)) {
    family_into (copy, FALSE, a->ip != NS_APN_IP_V6);
    family_into (copy, TRUE, a->ip != NS_APN_IP_V4);
  }
  if (!nm_connection_normalize (copy, NULL, NULL, error))
    return FALSE;
  nm_connection_replace_settings_from_connection (conn, copy);
  return TRUE;
}

static gboolean
operator_id (const char *id)
{
  size_t n = id ? strlen (id) : 0;
  if (n != 5 && n != 6)
    return FALSE;
  for (size_t i = 0; i < n; i++)
    if (!g_ascii_isdigit (id[i]))
      return FALSE;
  return TRUE;
}

NMConnection *
ns_apn_new_profile (const NsApn *a, const char *sim_id, const char *sim_operator, NsApnProblem *problem,
                    GError **error)
{
  NMConnection *conn = nm_simple_connection_new ();
  g_autofree char *uuid = nm_utils_uuid_generate ();
  NMSetting *s = nm_setting_connection_new ();
  g_object_set (s, NM_SETTING_CONNECTION_ID, "APN", NM_SETTING_CONNECTION_UUID, uuid,
                NM_SETTING_CONNECTION_TYPE, NM_SETTING_GSM_SETTING_NAME, NM_SETTING_CONNECTION_AUTOCONNECT, TRUE, NULL);
  nm_connection_add_setting (conn, s);
  /* session/sim-apn's: pinned to the SIM (NetworkManager's rule: 5 or 6 digits for the operator), at home only, and
   * without a password none is asked for */
  s = nm_setting_gsm_new ();
  g_object_set (s, NM_SETTING_GSM_HOME_ONLY, TRUE, NM_SETTING_GSM_PASSWORD_FLAGS, NM_SETTING_SECRET_FLAG_NOT_REQUIRED,
                NULL);
  if (sim_id && *sim_id)
    g_object_set (s, NM_SETTING_GSM_SIM_ID, sim_id, NULL);
  if (operator_id (sim_operator))
    g_object_set (s, NM_SETTING_GSM_SIM_OPERATOR_ID, sim_operator, NULL);
  nm_connection_add_setting (conn, s);
  s = nm_setting_ip4_config_new ();
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, NM_SETTING_IP4_CONFIG_METHOD_AUTO, NULL);
  nm_connection_add_setting (conn, s);
  s = nm_setting_ip6_config_new ();
  g_object_set (s, NM_SETTING_IP_CONFIG_METHOD, NM_SETTING_IP6_CONFIG_METHOD_IGNORE, NULL);
  nm_connection_add_setting (conn, s);
  if (!ns_apn_apply (a, conn, problem, error))
    g_clear_object (&conn);
  return conn;
}

NMActiveConnection *
ns_apn_active (NMConnection *conn, NMDevice *dev)
{
  NMActiveConnection *ac = dev && conn ? nm_device_get_active_connection (dev) : NULL;
  if (!ac || (NMConnection *) nm_active_connection_get_connection (ac) != conn)
    return NULL;
  NMActiveConnectionState st = nm_active_connection_get_state (ac);
  return st == NM_ACTIVE_CONNECTION_STATE_ACTIVATING || st == NM_ACTIVE_CONNECTION_STATE_ACTIVATED ? ac : NULL;
}

/* ---- saving ---- */

typedef struct {
  NMClient           *client;
  NMRemoteConnection *conn;
  NMDevice           *dev;
  NMConnection       *copy;          /* what goes to NetworkManager */
  char               *password;      /* the new one ("" none), when it changed; else NULL */
  gboolean            again;         /* it was in use on dev: activated there again once saved */
  gboolean            clear;         /* the password taken away and no other secret left: ClearSecrets after */
} Save;

static void
save_free (Save *s)
{
  g_clear_object (&s->client);
  g_clear_object (&s->conn);
  g_clear_object (&s->dev);
  g_clear_object (&s->copy);
  wipe (s->password);
  g_free (s);
}

static void
fail (GTask *task, GError *err)
{
  g_task_return_error (task, err);
  g_object_unref (task);
}

static void
done_ok (GTask *task)
{
  g_task_return_boolean (task, TRUE);
  g_object_unref (task);
}

static void
reactivated (GObject *src, GAsyncResult *res, gpointer task)
{
  GError *err = NULL;
  g_autoptr (NMActiveConnection) ac = nm_client_activate_connection_finish (NM_CLIENT (src), res, &err);
  if (!ac)
    fail (task, err);
  else
    done_ok (task);
}

static void
saved (GTask *task)
{
  Save *s = g_task_get_task_data (task);
  if (!s->again) {
    done_ok (task);
    return;
  }
  nm_client_activate_connection_async (s->client, NM_CONNECTION (s->conn), s->dev, NULL, g_task_get_cancellable (task),
                                       reactivated, task);
}

static void
cleared (GObject *src, GAsyncResult *res, gpointer task)
{
  GError *err = NULL;
  g_autoptr (GVariant) v = nm_client_dbus_call_finish (NM_CLIENT (src), res, &err);
  if (!v)
    fail (task, err);
  else
    saved (task);
}

static void
updated (GObject *src, GAsyncResult *res, gpointer task)
{
  Save *s = g_task_get_task_data (task);
  GError *err = NULL;
  g_autoptr (GVariant) v = nm_remote_connection_update2_finish (NM_REMOTE_CONNECTION (src), res, &err);
  if (!v) {
    fail (task, err);
    return;
  }
  if (!s->clear) {
    saved (task);
    return;
  }
  nm_client_dbus_call (s->client, nm_connection_get_path (NM_CONNECTION (s->conn)),
                       NM_DBUS_INTERFACE_SETTINGS_CONNECTION, "ClearSecrets", NULL, G_VARIANT_TYPE ("()"), -1,
                       g_task_get_cancellable (task), cleared, task);
}

static void
update (GTask *task)
{
  Save *s = g_task_get_task_data (task);
  GVariant *settings = nm_connection_to_dbus (s->copy, NM_CONNECTION_SERIALIZE_ALL);
  nm_remote_connection_update2 (s->conn, settings, NM_SETTINGS_UPDATE2_FLAG_TO_DISK, NULL,
                                g_task_get_cancellable (task), updated, task);
}

static gboolean
has_secrets (NMConnection *conn)
{
  g_autoptr (GVariant) v = nm_connection_to_dbus (conn, NM_CONNECTION_SERIALIZE_WITH_SECRETS);
  GVariantIter it;
  GVariant *setting;
  gboolean any = FALSE;
  g_variant_iter_init (&it, v);
  while (!any && g_variant_iter_next (&it, "{&s@a{sv}}", NULL, &setting)) {
    any = g_variant_n_children (setting) > 0;
    g_variant_unref (setting);
  }
  return any;
}

static void
secrets_got (GObject *src, GAsyncResult *res, gpointer task)
{
  Save *s = g_task_get_task_data (task);
  g_autoptr (GError) err = NULL;
  g_autoptr (GVariant) stored = nm_remote_connection_get_secrets_finish (NM_REMOTE_CONNECTION (src), res, &err);
  /* without them (not allowed to read them) the new password goes alone, and NetworkManager keeps only it */
  if (stored)
    nm_connection_update_secrets (s->copy, NM_SETTING_GSM_SETTING_NAME, stored, NULL);
  else
    g_debug ("APN: the stored secrets: %s", err->message);
  password_into (s->copy, s->password);
  s->clear = !*s->password && !has_secrets (s->copy);
  update (task);
}

void
ns_apn_save_async (NMClient *client, NMRemoteConnection *conn, const NsApn *a, NMDevice *dev,
                   GCancellable *cancellable, GAsyncReadyCallback done, gpointer data)
{
  GTask *task = g_task_new (client, cancellable, done, data);
  Save *s = g_new0 (Save, 1);
  s->client = g_object_ref (client);
  s->conn = g_object_ref (conn);
  s->dev = dev ? g_object_ref (dev) : NULL;
  s->copy = nm_simple_connection_new_clone (NM_CONNECTION (conn));
  s->again = ns_apn_active (NM_CONNECTION (conn), dev) != NULL;
  g_task_set_task_data (task, s, (GDestroyNotify) save_free);
  NsApnProblem problem;
  GError *err = NULL;
  if (!ns_apn_apply (a, s->copy, &problem, &err)) {
    fail (task, err ? err : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "the form is not complete"));
    return;
  }
  if (!a->password_changed) {
    /* no secrets in the update: NetworkManager keeps the stored ones */
    update (task);
    return;
  }
  s->password = g_strdup (a->password);
  nm_remote_connection_get_secrets_async (conn, NM_SETTING_GSM_SETTING_NAME, cancellable, secrets_got, task);
}

static void
added (GObject *src, GAsyncResult *res, gpointer task)
{
  GError *err = NULL;
  g_autoptr (NMRemoteConnection) conn = nm_client_add_connection_finish (NM_CLIENT (src), res, &err);
  if (!conn)
    fail (task, err);
  else
    done_ok (task);
}

void
ns_apn_add_async (NMClient *client, NMConnection *conn, GCancellable *cancellable, GAsyncReadyCallback done,
                  gpointer data)
{
  GTask *task = g_task_new (client, cancellable, done, data);
  nm_client_add_connection_async (client, conn, TRUE, cancellable, added, task);
}

gboolean
ns_apn_save_finish (GAsyncResult *res, GError **error)
{
  return g_task_propagate_boolean (G_TASK (res), error);
}
