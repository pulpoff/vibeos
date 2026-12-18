/* Fingerprint: the owner's PIN or pattern, once, before fingerprints are added or deleted (ns-fpauth.h).
 *
 * Android asks for the current PIN or pattern before Fingerprint opens (ConfirmLock), and its enrolment is bound to
 * that confirmation (the gatekeeper's challenge token). Here the binding is polkit's: fprintd checks
 * net.reactivated.fprint.device.enroll for every EnrollStart, DeleteEnrolledFinger(s), and Debian's policy for it is
 * auth_self_keep for the active session (allow_any and allow_inactive "no"): the user's own password, which on VibeOS
 * is the PIN or the pattern, and the authorization kept for the process that gave it. So the confirmation is that
 * action, asked for once, here, before the first page, and fprintd's own checks a moment later find it kept and ask
 * nothing (a second prompt for the same PIN was what a plain claim would have brought). The confirmation is the
 * enrolment's real protection on this stack: no VibeOS polkit rule answers this action, and nothing here can authorize
 * it without the owner's secret going through PAM.
 *
 * Who asks for the secret:
 * - with a PIN or pattern set, the shell's polkit agent, on the lock screen's own PIN pad or pattern grid
 *   (authprompt.js: admin auth is lock screen auth), its wrong attempts counted with the lock screen's;
 * - right after the owner has set a PIN or pattern for fingerprint (from Swipe, as Android's "PIN • Fingerprint"),
 *   this process, with the secret just set: a polkit agent of its own, registered for this process alone (as
 *   pkttyagent --process registers; polkitd takes an agent registered for a process over the session's), answers
 *   the one request with it through polkit's helper (PolkitAgent.Session: PAM, polkit-1), and is gone again. Polkit
 *   still checks the secret: an agent only passes it on. Without it the owner would type the PIN they set a second
 *   earlier once more.
 * The authorization is polkit's temporary one: kept for this process (polkitd keys it by the process, the bus name
 * fprintd checks included) for polkit's few minutes, and gone with the process.
 *
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
 */
#define POLKIT_AGENT_I_KNOW_API_IS_SUBJECT_TO_CHANGE
#include "ns-fpauth.h"

#include <polkit/polkit.h>
#include <polkitagent/polkitagent.h>
#include <string.h>
#include <unistd.h>

#define AGENT_PATH "/org/vibeos/Settings/FingerprintAgent"

/* --- the agent of this process, for a secret just set --------------------------------------------------------- */

typedef struct {
  PolkitAgentListener parent_instance;
  char               *secret;
} NsFpListener;

typedef struct {
  PolkitAgentListenerClass parent_class;
} NsFpListenerClass;

static GType ns_fp_listener_get_type (void);
G_DEFINE_TYPE (NsFpListener, ns_fp_listener, POLKIT_AGENT_TYPE_LISTENER)

typedef struct {
  PolkitAgentSession *session;
  GCancellable       *cancellable;
  gulong              cancelled_id;
} Challenge;

static void
challenge_free (Challenge *c)
{
  if (c->cancelled_id)
    g_cancellable_disconnect (c->cancellable, c->cancelled_id);
  g_clear_object (&c->cancellable);
  g_clear_object (&c->session);
  g_free (c);
}

static void
on_request (PolkitAgentSession *session, const char *request, gboolean echo_on, gpointer data)
{
  GTask *task = data;
  NsFpListener *self = g_task_get_source_object (task);

  /* the helper's one prompt (PAM's password): the secret, never shown, never echoed */
  polkit_agent_session_response (session, self->secret ? self->secret : "");
}

static void
on_completed (PolkitAgentSession *session, gboolean gained, gpointer data)
{
  GTask *task = data;

  if (gained)
    g_task_return_boolean (task, TRUE);
  else
    g_task_return_new_error (task, POLKIT_ERROR, POLKIT_ERROR_FAILED, "The secret was not accepted");
  g_object_unref (task);
}

static void
ns_fp_listener_initiate (PolkitAgentListener *listener, const char *action_id, const char *message,
                         const char *icon_name, PolkitDetails *details, const char *cookie, GList *identities,
                         GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
  NsFpListener *self = (NsFpListener *) listener;
  GTask *task = g_task_new (self, cancellable, callback, user_data);
  PolkitIdentity *me = NULL;
  Challenge *c;

  /* fprintd's action only, and only for this user's own password */
  if (g_strcmp0 (action_id, NS_FP_ENROLL_ACTION) || !self->secret) {
    g_task_return_new_error (task, POLKIT_ERROR, POLKIT_ERROR_NOT_SUPPORTED, "Not this agent's action");
    g_object_unref (task);
    return;
  }
  for (GList *l = identities; l && !me; l = l->next)
    if (POLKIT_IS_UNIX_USER (l->data) && polkit_unix_user_get_uid (l->data) == (int) getuid ())
      me = l->data;
  if (!me) {
    g_task_return_new_error (task, POLKIT_ERROR, POLKIT_ERROR_NOT_SUPPORTED, "Not this user's password");
    g_object_unref (task);
    return;
  }
  c = g_new0 (Challenge, 1);
  c->session = polkit_agent_session_new (me, cookie);
  g_task_set_task_data (task, c, (GDestroyNotify) challenge_free);
  g_signal_connect (c->session, "request", G_CALLBACK (on_request), task);
  g_signal_connect (c->session, "completed", G_CALLBACK (on_completed), task);
  if (cancellable) {
    c->cancellable = g_object_ref (cancellable);
    c->cancelled_id = g_cancellable_connect (cancellable, G_CALLBACK (polkit_agent_session_cancel),
                                             c->session, NULL);
  }
  polkit_agent_session_initiate (c->session);
}

static gboolean
ns_fp_listener_initiate_finish (PolkitAgentListener *listener, GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}

static void
ns_fp_listener_finalize (GObject *object)
{
  NsFpListener *self = (NsFpListener *) object;

  if (self->secret) {
    explicit_bzero (self->secret, strlen (self->secret));
    g_free (self->secret);
  }
  G_OBJECT_CLASS (ns_fp_listener_parent_class)->finalize (object);
}

static void
ns_fp_listener_class_init (NsFpListenerClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = ns_fp_listener_finalize;
  POLKIT_AGENT_LISTENER_CLASS (klass)->initiate_authentication = ns_fp_listener_initiate;
  POLKIT_AGENT_LISTENER_CLASS (klass)->initiate_authentication_finish = ns_fp_listener_initiate_finish;
}

static void
ns_fp_listener_init (NsFpListener *self)
{
}


/* --- the check ------------------------------------------------------------------------------------------------ */

typedef struct {
  char            *secret;
  PolkitAuthority *authority;
  NsFpListener    *listener;
  gpointer         registration;
  char            *bus_name;
} Authorize;

static void
authorize_free (Authorize *a)
{
  if (a->registration)
    polkit_agent_listener_unregister (a->registration);
  g_clear_object (&a->listener);
  g_clear_object (&a->authority);
  if (a->secret) {
    explicit_bzero (a->secret, strlen (a->secret));
    g_free (a->secret);
  }
  g_free (a->bus_name);
  g_free (a);
}

static void
checked (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (PolkitAuthorizationResult) result =
    polkit_authority_check_authorization_finish (POLKIT_AUTHORITY (source), res, &error);

  if (!result) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  g_task_return_boolean (task, polkit_authorization_result_get_is_authorized (result));
}

static void
authority_got (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  Authorize *a = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (PolkitSubject) subject = NULL;

  a->authority = polkit_authority_get_finish (res, &error);
  if (!a->authority) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  if (a->secret) {
    g_autoptr (PolkitSubject) me = polkit_unix_process_new_for_owner (getpid (), 0, getuid ());
    g_autoptr (GError) agent_error = NULL;

    a->listener = g_object_new (ns_fp_listener_get_type (), NULL);
    a->listener->secret = g_strdup (a->secret);
    a->registration = polkit_agent_listener_register_with_options (POLKIT_AGENT_LISTENER (a->listener),
                                                                   POLKIT_AGENT_REGISTER_FLAGS_NONE, me, AGENT_PATH,
                                                                   NULL, g_task_get_cancellable (task),
                                                                   &agent_error);
    /* without it the shell's prompt asks: the owner types the PIN once more, nothing is let through */
    if (!a->registration)
      g_warning ("Fingerprint: no polkit agent of Settings' own: %s", agent_error->message);
  }
  /* the subject fprintd checks: this process's name on the system bus */
  subject = polkit_system_bus_name_new (a->bus_name);
  polkit_authority_check_authorization (a->authority, subject, NS_FP_ENROLL_ACTION, NULL,
                                        POLKIT_CHECK_AUTHORIZATION_FLAGS_ALLOW_USER_INTERACTION,
                                        g_task_get_cancellable (task), checked, g_object_ref (task));
}

static void
bus_got (GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr (GTask) task = data;
  Authorize *a = g_task_get_task_data (task);
  g_autoptr (GError) error = NULL;
  g_autoptr (GDBusConnection) bus = g_bus_get_finish (res, &error);

  if (!bus) {
    g_task_return_error (task, g_steal_pointer (&error));
    return;
  }
  a->bus_name = g_strdup (g_dbus_connection_get_unique_name (bus));
  polkit_authority_get_async (g_task_get_cancellable (task), authority_got, g_object_ref (task));
}

void
ns_fp_authorize (const char *secret, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, user_data);
  Authorize *a = g_new0 (Authorize, 1);

  a->secret = g_strdup (secret);
  g_task_set_task_data (task, a, (GDestroyNotify) authorize_free);
  g_bus_get (G_BUS_TYPE_SYSTEM, cancellable, bus_got, task);
}

gboolean
ns_fp_authorize_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_boolean (G_TASK (result), error);
}
