/* An access point name (APN) as the SIMs page edits it, the way Android's APN editor does: a NetworkManager gsm
 * profile's name, APN, username, password, authentication type and APN protocol. libnm and GLib only, so the tests
 * run it as the page does, against a stand-in NetworkManager (tests/test-apn-nm.c).
 *
 * The fields in the profile, and what NetworkManager (1.58) makes of them for ModemManager's bearer:
 *   Name                 connection.id
 *   APN                  gsm.apn, with gsm.auto-config off (an APN of the provider database would win over it)
 *   Username             gsm.username (none: unset, as NetworkManager wants it)
 *   Password             gsm.password, system-owned (no secret flags), as the Wi-Fi passwords are. It is never read
 *                        into the form: an edit keeps the profile's own unless a new one is typed. None is
 *                        "not required", so that a username alone does not make NetworkManager ask for one.
 *   Authentication type  the ppp setting's noauth and refuse-* flags: NetworkManager's create_gsm_connect_properties
 *                        (src/core/devices/wwan/nm-modem-broadband.c) makes the bearer's allowed-auth of them,
 *                        "none" for noauth and each method that is not refused. Without a ppp setting it sets none,
 *                        and ModemManager picks (CHAP on QMI modems where there is a username or password).
 *   APN protocol         ipv4.method and ipv6.method: nm_modem_get_connection_ip_type (nm-modem.c) asks for an IPv4
 *                        bearer when IPv6 is "ignore" or "disabled", an IPv6 one when IPv4 is "disabled", else
 *                        IPv4v6 (then IPv4, then IPv6, as the modem offers them).
 * Everything else in the profile is kept as it is. */
#pragma once

#include <NetworkManager.h>

/* the authentication types Android offers, in its order, then the profile's own others */
typedef enum {
  NS_APN_AUTH_NONE,        /* allowed-auth "none": noauth, every method refused */
  NS_APN_AUTH_PAP,
  NS_APN_AUTH_CHAP,
  NS_APN_AUTH_PAP_CHAP,
  NS_APN_AUTH_NOT_SET,     /* no ppp setting, or one that allows nothing: ModemManager's default */
  NS_APN_AUTH_OTHER,       /* another mix (MSCHAP, MSCHAPv2, EAP): kept as it is unless another type is picked */
} NsApnAuth;
#define NS_APN_AUTH_CHOICES 4

/* the APN protocols Android offers, in its order, then a profile with neither family (no bearer at all) */
typedef enum {
  NS_APN_IP_V4,
  NS_APN_IP_V6,
  NS_APN_IP_V4V6,
  NS_APN_IP_NONE,
} NsApnIp;
#define NS_APN_IP_CHOICES 3

/* what is wrong with the form, the first thing found; the page says it */
typedef enum {
  NS_APN_OK,
  NS_APN_NO_NAME,          /* the name is empty */
  NS_APN_NO_APN,           /* the APN is empty */
  NS_APN_APN_TOO_LONG,     /* over 64 characters, NetworkManager's limit */
  NS_APN_APN_BAD_CHARS,    /* other than A-Z, a-z, 0-9, '.', '-', '_': NetworkManager's rule (gsm.apn), after
                            * 3GPP TS 23.003 9.1 */
} NsApnProblem;

typedef struct {
  char      *name, *apn, *username;   /* never NULL; "" none */
  NsApnAuth  auth;
  NsApnIp    ip;
  gboolean   password_changed;        /* a new password was typed: `password` ("" none); else the profile's stays */
  char      *password;
} NsApn;

/* `conn` (NULL: a new profile: IPv4 as session/sim-apn makes them, the authentication type not set) */
NsApn       *ns_apn_read (NMConnection *conn);
void         ns_apn_free (NsApn *a);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NsApn, ns_apn_free)
/* a password typed in (NULL or "": none); the old one is wiped */
void         ns_apn_set_password (NsApn *a, const char *password);

NsApnAuth    ns_apn_auth_of (NMConnection *conn);
/* what NS_APN_AUTH_OTHER allows, NetworkManager's names with commas between them ("PAP, MSCHAPv2") */
char        *ns_apn_auth_names (NMConnection *conn);
NsApnIp      ns_apn_ip_of (NMConnection *conn);

NsApnProblem ns_apn_check_apn (const char *apn);
NsApnProblem ns_apn_check (const NsApn *a);

/* `a` into `conn`, all or nothing: a copy of `conn` is changed and checked (ns_apn_check, then NetworkManager's own
 * rules), and only a copy that passes replaces `conn`'s settings. An authentication type or a protocol that did not
 * change leaves its settings exactly as they were. The password goes in only when it was changed. FALSE: `*problem`
 * says what is wrong with the form, or `error` (NetworkManager's rules) is set; `conn` is unchanged. */
gboolean     ns_apn_apply (const NsApn *a, NMConnection *conn, NsApnProblem *problem, GError **error);
/* a new profile with `a` in it, as session/sim-apn makes one: for the SIM `sim_id` (ICCID) of the operator
 * `sim_operator` (MCC and MNC) where they are known (NULL: any SIM), at home only, connecting by itself */
NMConnection *ns_apn_new_profile (const NsApn *a, const char *sim_id, const char *sim_operator, NsApnProblem *problem,
                                  GError **error);

/* `a` (which passed ns_apn_check) saved into `conn` for good: a copy changed by ns_apn_apply goes to NetworkManager
 * (Update2), so libnm's copy changes only once NetworkManager has it. A changed password first fetches the profile's
 * stored secrets (GetSecrets), so that the others (the SIM PIN) stay: NetworkManager replaces them all when an
 * update has any. A password taken away with no other secret left is cleared after the update (ClearSecrets), as an
 * update without secrets keeps the old ones. If the profile was in use on `dev`, it is activated there again, so that
 * the change applies at once. */
void         ns_apn_save_async (NMClient *client, NMRemoteConnection *conn, const NsApn *a, NMDevice *dev,
                                GCancellable *cancellable, GAsyncReadyCallback done, gpointer data);
/* adds `conn` (ns_apn_new_profile's) for good, without activating it */
void         ns_apn_add_async (NMClient *client, NMConnection *conn, GCancellable *cancellable,
                               GAsyncReadyCallback done, gpointer data);
gboolean     ns_apn_save_finish (GAsyncResult *res, GError **error);

/* the active connection of `conn` on `dev` (connecting or connected), or NULL */
NMActiveConnection *ns_apn_active (NMConnection *conn, NMDevice *dev);
