/* dictate-remote: a conversation with a language model on a server, for dictate-brain.h when its model is an
 * address (https://vibeos.top:8443/v1): an OpenAI-style chat API behind the Agent's gateway (the store's
 * docs/api.md, section 17), the reply streamed as it is written. The phone enrolls with the gateway by itself the
 * first time, and again whenever the gateway no longer knows it.
 *
 * Same contract as dictate-brain.h: one thread uses it; the reply's text comes piece by piece. Errors a person can
 * act on (no network, this phone refused, too many questions) are DICTATE_BRAIN_ERROR_USER, worded for them. */
#pragma once

#include "dictate-brain.h"

G_BEGIN_DECLS

typedef struct _DictateRemote DictateRemote;

DictateRemote *dictate_remote_new         (const char *address);
void           dictate_remote_free        (DictateRemote *self);
/* the server's model asked for (and the phone made known to the gateway) ahead of the first question, so that one
 * is answered as fast as the rest: on a thread of its own, never waited for, not while the network is down, with a
 * short timeout and once more when the network comes back; a failure is only logged (the first question asks
 * itself). It is stopped by the first question and by dictate_remote_free (), which return at once */
void           dictate_remote_warm        (DictateRemote *self);
/* the tests' stand-in for GLib's network monitor, which the warm-up asks; NULL: GLib's */
void           dictate_remote_set_network_monitor (GNetworkMonitor *monitor);
void           dictate_remote_reset       (DictateRemote *self, const char *system);
void           dictate_remote_set_system  (DictateRemote *self, const char *system);
/* a line after the newest question's words in every request from now on ("[Answer in Russian.]"), never kept in the
 * conversation (not to Claude: see body_of); NULL: none */
void           dictate_remote_set_note    (DictateRemote *self, const char *note);
/* the exchanges the model is given at most, the newest: older ones are dropped as each question comes
 * (DICTATE_TALK_HISTORY) */
#define DICTATE_REMOTE_HISTORY 12
/* the last question and what followed it dropped */
void           dictate_remote_forget_turn (DictateRemote *self);
void           dictate_remote_forget_reply (DictateRemote *self);
/* an earlier conversation (`n` questions and their replies, oldest first) goes on: added after the system prompt */
void           dictate_remote_restore     (DictateRemote *self, const char *const *said, const char *const *replies,
                                           guint n);
char          *dictate_remote_reply       (DictateRemote *self, const char *text, DictateBrainPiece piece,
                                           gpointer data, GCancellable *cancellable, GError **error);
/* as dictate_brain_step () */
char          *dictate_remote_step        (DictateRemote *self, const char *text, const char *tools,
                                           DictateBrainPiece piece, gpointer data, GPtrArray **calls,
                                           GCancellable *cancellable, GError **error);
void           dictate_remote_add_result  (DictateRemote *self, const char *call_id, const char *result);
/* a picture (a JPEG in base64) that goes with the result of `call_id`, for the model to look at. A server that does
 * not take it is asked again without, and no more are wanted: dictate_remote_takes_pictures () is FALSE then */
void           dictate_remote_add_picture (DictateRemote *self, const char *call_id, const char *picture);
gboolean       dictate_remote_takes_pictures (DictateRemote *self);
void           dictate_remote_last_timing (DictateRemote *self, int *read, int *written, double *read_ms,
                                           double *first_ms, double *total_ms);

G_END_DECLS
