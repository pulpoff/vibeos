/* USSD: the service's side of the codes sent to the network (*100#, *131#), and of the network's own messages, through
 * ModemManager's Modem3gppUssd on the modem that makes calls (modem.h).
 *
 * One session at a time, as Android has it: a code goes out (Initiate), the network answers with a text, which may
 * ask for an answer (a menu); the answer goes out (Respond) and the next text comes, until the network ends the
 * session or the user does (Cancel). The network may also send a text, or a question, on its own.
 *
 * ModemManager's ways differ by modem, and both are followed here:
 *  - AT modems (the Galaxy S10 family's exynos-cpd, +CUSD): each Initiate and Respond answers with the network's
 *    next text; the session's state (does it want an answer?) is read after it, as ModemManager's property change may
 *    come after the reply;
 *  - QMI modems (the POCO X3 NFC): a Respond answers with "" at once and sets the state to idle, and the network's
 *    next text comes as the NetworkRequest or NetworkNotification property; the first answer may come twice (the
 *    originate's late reply, as a notification).
 * No answer within VIBEOS_DIALER_USSD_TIMEOUT_MS (60 s) ends the session with "No answer from the network".
 *
 * The codes may carry a voucher's or a card's digits: the log shows them masked (mmi_mask), and the network's texts
 * not at all. Nothing of it goes into the call log, as on Android. */
#pragma once

#include <gio/gio.h>

#include "modem.h"

typedef struct _Ussd Ussd;

typedef struct {
  /* the state (ussd_get_state) changed */
  void (*state_changed) (gpointer data);
  /* the network's text: an answer in the session, or its own (@from_network: no session of ours asked for it);
   * @needs_reply, the network waits for the user's answer */
  void (*message) (const char *text, gboolean needs_reply, gboolean from_network, gpointer data);
  /* the session ended without an answer: @message, in the user's words */
  void (*failed) (const char *message, gpointer data);
} UssdCallbacks;

Ussd       *ussd_new (Modem *modem, const UssdCallbacks *callbacks, gpointer data);
void        ussd_free (Ussd *self);

/* "" (the modem cannot, or there is none), "idle", "active" (waiting for the network), "user-response" (the network
 * waits for the user) */
const char *ussd_get_state (Ussd *self);
/* @code, as mmi_classify gave it, sent to the network; FALSE with @error when it cannot be (a session is going, no
 * modem, no network): what comes of it, through the callbacks */
gboolean    ussd_initiate (Ussd *self, const char *code, gboolean emergency_only, GError **error);
/* the user's answer to the network's question */
gboolean    ussd_respond (Ussd *self, const char *text, GError **error);
/* the session ends, at the user's ask (no callback follows) */
void        ussd_cancel (Ussd *self);
