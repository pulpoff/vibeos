/* USSD sessions (ussd.h). */
#include "ussd.h"
#include "mmi.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>

#define MM_ERROR "org.freedesktop.ModemManager1.Error."
#define TIMEOUT_MS 60000                /* a code's or an answer's wait for the network */
#define REPLY_WAIT_MS (5 * 60000)       /* the network's wait for the user, which it ends itself well before */
#define DUPLICATE_US (30 * G_USEC_PER_SEC)
#define RECENT 4                        /* the texts shown last, against which a notification is a duplicate */

/* MMModem3gppUssdSessionState */
enum { MM_USSD_UNKNOWN, MM_USSD_IDLE, MM_USSD_ACTIVE, MM_USSD_USER_RESPONSE };

typedef enum {
  SESSION_NONE,
  SESSION_RUNNING,              /* a code or an answer on its way: the network's text awaited */
  SESSION_WAITING,              /* the network's question shown: the user's answer awaited */
} Session;

struct _Ussd {
  Modem *modem;
  UssdCallbacks callbacks;
  gpointer data;

  Session session;
  GCancellable *cancellable;    /* the session's asks of ModemManager */
  guint timeout;
  char *code;                   /* the code to send once the modem's old session is cancelled */
  /* the texts shown last, and when: the QMI originate's late reply brings a session's last one again, maybe once
   * the next session has begun */
  char *recent[RECENT];
  gint64 recent_at[RECENT];
};

static guint
timeout_ms (void)
{
  const char *ms = g_getenv ("VIBEOS_DIALER_USSD_TIMEOUT_MS");

  return ms && atoi (ms) > 0 ? (guint) atoi (ms) : TIMEOUT_MS;
}

static const char * const states[] = { "idle", "active", "user-response" };

const char *
ussd_get_state (Ussd *self)
{
  return modem_has_ussd (self->modem) ? states[self->session] : "";
}

static void
set_session (Ussd *self, Session session)
{
  gboolean changed = session != self->session;

  self->session = session;
  if (session == SESSION_NONE)
    {
      g_cancellable_cancel (self->cancellable);
      g_clear_object (&self->cancellable);
      g_clear_pointer (&self->code, g_free);
    }
  if (changed)
    self->callbacks.state_changed (self->data);
}

static gboolean on_timeout (gpointer data);

static void
start_timer (Ussd *self, guint ms)
{
  g_clear_handle_id (&self->timeout, g_source_remove);
  self->timeout = g_timeout_add (ms, on_timeout, self);
}

/* the modem's session ended too; nothing waits for its answer */
static void
cancel_at_modem (Ussd *self)
{
  if (modem_has_ussd (self->modem))
    modem_ussd_call (self->modem, "Cancel", NULL, NULL, NULL, NULL);
}

/* what a refusal of ModemManager's (or none from it) tells the user; the log has its name only, as its message may
 * quote the network's text */
static const char *
error_words (const GError *error)
{
  g_autofree char *name = g_dbus_error_is_remote_error (error) ? g_dbus_error_get_remote_error (error) : NULL;

  g_message ("ussd: refused (%s)", name ? name : error->message);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
    return _("No answer from the network. Try again later.");
  if (!name)
    return _("Connection problem or invalid code.");
  if (g_str_equal (name, MM_ERROR "Core.Aborted"))
    return _("The network ended the session.");
  if (g_str_equal (name, MM_ERROR "Core.WrongState") || g_str_equal (name, MM_ERROR "Core.InProgress"))
    return _("Another code is still running. Try again in a moment.");
  if (g_str_equal (name, MM_ERROR "MobileEquipment.NoNetwork")
      || g_str_equal (name, MM_ERROR "MobileEquipment.NetworkTimeout")
      || g_str_equal (name, MM_ERROR "MobileEquipment.NetworkNotAllowed"))
    return _("No mobile network. Try again later.");
  if (g_str_has_prefix (name, "org.freedesktop.DBus.Error."))
    return _("Mobile network not available");
  return _("Connection problem or invalid code.");
}

static void
fail (Ussd *self, const char *message)
{
  g_clear_handle_id (&self->timeout, g_source_remove);
  set_session (self, SESSION_NONE);
  self->callbacks.failed (message, self->data);
}

static void
deliver (Ussd *self, const char *text, gboolean needs_reply, gboolean from_network)
{
  g_message ("ussd: %s, %u characters%s", from_network ? "the network's own text" : "the network's answer",
             (guint) g_utf8_strlen (text, -1), needs_reply ? ", awaiting a reply" : "");
  g_free (self->recent[RECENT - 1]);
  memmove (&self->recent[1], &self->recent[0], (RECENT - 1) * sizeof *self->recent);
  memmove (&self->recent_at[1], &self->recent_at[0], (RECENT - 1) * sizeof *self->recent_at);
  self->recent[0] = g_strdup (text);
  self->recent_at[0] = g_get_monotonic_time ();
  g_clear_handle_id (&self->timeout, g_source_remove);
  if (needs_reply)
    {
      if (!self->cancellable)
        self->cancellable = g_cancellable_new ();
      start_timer (self, REPLY_WAIT_MS);
    }
  set_session (self, needs_reply ? SESSION_WAITING : SESSION_NONE);
  self->callbacks.message (text, needs_reply, from_network, self->data);
}

static gboolean
on_timeout (gpointer data)
{
  Ussd *self = data;

  self->timeout = 0;
  g_message ("ussd: no answer in time");
  cancel_at_modem (self);
  fail (self, self->session == SESSION_WAITING ? _("The session timed out.")
                                               : _("No answer from the network. Try again later."));
  return G_SOURCE_REMOVE;
}

/* --- the answers to our asks */

typedef struct {
  Ussd *self;
  char *text;
} Reply;

static void
on_reply_state (GObject *source, GAsyncResult *result, gpointer data)
{
  Reply *reply = data;
  g_autoptr(GError) error = NULL;
  guint state = modem_ussd_get_state_finish (NULL, result, &error);

  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    /* not read: a menu's text with no way to answer would strand the user, a text that wanted an answer shown
     * as a plain one only ends the session */
    deliver (reply->self, reply->text, !error && state == MM_USSD_USER_RESPONSE, FALSE);
  g_free (reply->text);
  g_free (reply);
}

static void
on_reply (GObject *source, GAsyncResult *result, gpointer data)
{
  Ussd *self = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) answer = modem_ussd_call_finish (NULL, result, &error);
  const char *text;
  Reply *reply;

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (!answer)
    {
      fail (self, error_words (error));
      return;
    }
  g_variant_get (answer, "(&s)", &text);
  /* a QMI modem's Respond: the network's next text comes as a property (on_properties) */
  if (!*text)
    return;
  reply = g_new0 (Reply, 1);
  reply->self = self;
  reply->text = g_strdup (text);
  modem_ussd_get_state (self->modem, self->cancellable, on_reply_state, reply);
}

static void
send_code (Ussd *self)
{
  modem_ussd_call (self->modem, "Initiate", g_variant_new ("(s)", self->code), self->cancellable, on_reply, self);
}

static void
on_cancelled_old (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) answer = modem_ussd_call_finish (NULL, result, &error);

  if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    send_code (data);
}

/* ModemManager's own session first: one nobody answered (the network's question while the service was away) is
 * cancelled, or Initiate would be refused */
static void
on_initial_state (GObject *source, GAsyncResult *result, gpointer data)
{
  Ussd *self = data;
  g_autoptr(GError) error = NULL;
  guint state = modem_ussd_get_state_finish (NULL, result, &error);

  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (!error && state != MM_USSD_IDLE && state != MM_USSD_UNKNOWN)
    {
      g_message ("ussd: the modem's earlier session cancelled first");
      modem_ussd_call (self->modem, "Cancel", NULL, self->cancellable, on_cancelled_old, self);
      return;
    }
  send_code (self);
}

gboolean
ussd_initiate (Ussd *self, const char *code, gboolean emergency_only, GError **error)
{
  g_autofree char *masked = mmi_mask (code);

  if (!modem_is_available (self->modem))
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, _("Mobile network not available"));
  else if (!modem_has_ussd (self->modem))
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("This phone's modem cannot send codes."));
  else if (emergency_only)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                 _("No mobile service. Codes need a SIM card and a network."));
  else if (self->session != SESSION_NONE)
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_BUSY, _("Another code is still running. Try again in a moment."));
  else
    {
      g_message ("ussd: sending %s", masked);
      self->cancellable = g_cancellable_new ();
      self->code = g_strdup (code);
      start_timer (self, timeout_ms ());
      set_session (self, SESSION_RUNNING);
      modem_ussd_get_state (self->modem, self->cancellable, on_initial_state, self);
      return TRUE;
    }
  g_message ("ussd: %s not sent", masked);
  return FALSE;
}

gboolean
ussd_respond (Ussd *self, const char *text, GError **error)
{
  if (self->session != SESSION_WAITING)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_FAILED, _("The network is not waiting for an answer."));
      return FALSE;
    }
  if (!*text)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("No answer to send"));
      return FALSE;
    }
  g_message ("ussd: answering, %u characters", (guint) g_utf8_strlen (text, -1));
  start_timer (self, timeout_ms ());
  set_session (self, SESSION_RUNNING);
  modem_ussd_call (self->modem, "Respond", g_variant_new ("(s)", text), self->cancellable, on_reply, self);
  return TRUE;
}

void
ussd_cancel (Ussd *self)
{
  if (self->session == SESSION_NONE)
    return;
  g_message ("ussd: cancelled");
  g_clear_handle_id (&self->timeout, g_source_remove);
  set_session (self, SESSION_NONE);
  cancel_at_modem (self);
}

/* --- the network's own texts, and its end of the session */

static void
on_network_text (Ussd *self, const char *text, gboolean needs_reply)
{
  /* the QMI originate's late reply: a text already shown, again as a notification */
  for (guint i = 0; i < RECENT && !needs_reply; i++)
    if (g_strcmp0 (text, self->recent[i]) == 0 && g_get_monotonic_time () - self->recent_at[i] < DUPLICATE_US)
      {
        g_message ("ussd: the same text again, not shown twice");
        return;
      }
  deliver (self, text, needs_reply, self->session == SESSION_NONE);
}

static void
on_properties (GVariant *changed, gpointer data)
{
  Ussd *self = data;
  const char *text;
  guint state;

  if (g_variant_lookup (changed, "NetworkRequest", "&s", &text) && *text)
    on_network_text (self, text, TRUE);
  if (g_variant_lookup (changed, "NetworkNotification", "&s", &text) && *text)
    on_network_text (self, text, FALSE);
  /* the question shown, and the session idle: the network ended it (or timed it out). While a code or an answer
   * is on its way, idle means nothing: a QMI modem's Respond sets it before the network's text comes */
  if (g_variant_lookup (changed, "State", "u", &state) && state == MM_USSD_IDLE && self->session == SESSION_WAITING)
    {
      g_message ("ussd: the network ended the session");
      fail (self, _("The network ended the session."));
    }
}

static void
on_available (gboolean available, gpointer data)
{
  Ussd *self = data;

  if (!available && self->session != SESSION_NONE)
    fail (self, _("Mobile network not available"));
  else
    self->callbacks.state_changed (self->data);
}

Ussd *
ussd_new (Modem *modem, const UssdCallbacks *callbacks, gpointer data)
{
  static const ModemUssdCallbacks modem_callbacks = { .available_changed = on_available,
                                                      .properties_changed = on_properties };
  Ussd *self = g_new0 (Ussd, 1);

  self->modem = modem;
  self->callbacks = *callbacks;
  self->data = data;
  modem_set_ussd_callbacks (modem, &modem_callbacks, self);
  return self;
}

void
ussd_free (Ussd *self)
{
  static const ModemUssdCallbacks none = { 0 };

  modem_set_ussd_callbacks (self->modem, &none, NULL);
  g_clear_handle_id (&self->timeout, g_source_remove);
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_free (self->code);
  for (guint i = 0; i < RECENT; i++)
    g_free (self->recent[i]);
  g_free (self);
}
