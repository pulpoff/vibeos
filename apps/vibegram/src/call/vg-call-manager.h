/* VgCallManager: VibeGram's private calls on TDLib, one at a time, as the official apps make them.
 *
 * TDLib does the call's handshake (createCall, acceptCall, discardCall; updateCall with its states); once the call
 * is ready, the manager makes its connection (vg-call-session.h) with the key and the servers TDLib gives, and
 * carries its signaling both ways (sendCallSignalingData, updateNewCallSignalingData). Signaling that comes before
 * the call is ready waits for it.
 *
 * One call at a time: another that comes meanwhile is turned away at once, as are calls that come during a phone
 * call (vg-call-phone.h). TDLib has no "busy" of its own, so it is the decline the official apps' TDLib clients
 * send: the caller hears the call end. A phone call that is answered during a VibeGram call puts it on hold.
 *
 * The manager reaches TDLib through VgCallSend (VgTd in the app; a made-up server in the tests) and is given
 * TDLib's updates and answers. Its log has call ids and states: no user ids, names, numbers, keys or emojis. */
#pragma once

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

#include "vg-call-phone.h"
#include "vg-call-session.h"

G_BEGIN_DECLS

#define VG_TYPE_CALL_MANAGER (vg_call_manager_get_type ())
G_DECLARE_FINAL_TYPE (VgCallManager, vg_call_manager, VG, CALL_MANAGER, GObject)

typedef enum {
  VG_CALL_IDLE,             /* no call */
  VG_CALL_REQUESTING,       /* ours, asked of TDLib (createCall), no call id yet */
  VG_CALL_WAITING,          /* ours, sent: "Calling…", or "Ringing…" once received (vg_call_manager_received) */
  VG_CALL_RINGING,          /* theirs: the answer screen */
  VG_CALL_EXCHANGING,       /* answered, the keys being made: "Connecting…" */
  VG_CALL_ACTIVE,           /* ready: the connection (vg_call_manager_net) */
  VG_CALL_ENDED,            /* over (vg_call_manager_end): shown a moment, then IDLE */
} VgCallPhase;

typedef enum {
  VG_CALL_END_NONE,
  VG_CALL_END_HUNG_UP,      /* either side hung up an answered call */
  VG_CALL_END_MISSED,       /* ours not answered, or theirs not answered here */
  VG_CALL_END_DECLINED,     /* ours declined (or the far end was busy), or theirs declined here */
  VG_CALL_END_BUSY,         /* theirs turned away here: another call, or a phone call */
  VG_CALL_END_FAILED,       /* the connection could not be made, or was lost */
  VG_CALL_END_ERROR,        /* TDLib's error (vg_call_manager_error: privacy, blocked, an old app) */
} VgCallEnd;

/* the request kinds whose answers the manager wants back */
typedef enum {
  VG_CALL_REQUEST_CREATE,   /* createCall: callId, or an error */
  VG_CALL_REQUEST_ACCEPT,   /* acceptCall: ok, or an error */
  VG_CALL_REQUEST_OTHER,    /* discardCall, sendCallSignalingData: no answer wanted */
} VgCallRequest;

/* sends `request` (taken) to TDLib; an answer to a CREATE or ACCEPT goes to vg_call_manager_answer */
typedef void (*VgCallSend) (JsonObject *request, VgCallRequest kind, gpointer backend);

VgCallManager *vg_call_manager_new (VgCallSend send, gpointer backend);

/* TDLib's updates (updateCall, updateNewCallSignalingData; the others are not looked at) and the answers asked for */
void        vg_call_manager_update (VgCallManager *self, JsonObject *update);
void        vg_call_manager_answer (VgCallManager *self, VgCallRequest kind, JsonObject *answer);
/* the phone's own calls (vg-call-phone.h) */
void        vg_call_manager_set_phone (VgCallManager *self, VgCallPhoneState state);
VgCallPhoneState vg_call_manager_phone (VgCallManager *self);

/* the user's asks: FALSE with `error` (a sentence for the user) when it cannot be done now */
gboolean    vg_call_manager_call   (VgCallManager *self, gint64 user_id, gboolean video, GError **error);
gboolean    vg_call_manager_accept (VgCallManager *self, gboolean video, GError **error);
/* hang up, cancel or decline */
void        vg_call_manager_hang_up (VgCallManager *self);
void        vg_call_manager_set_muted (VgCallManager *self, gboolean muted);
/* FALSE when there is no camera */
gboolean    vg_call_manager_set_video (VgCallManager *self, gboolean on);
void        vg_call_manager_set_speaker (VgCallManager *self, gboolean on);
gboolean    vg_call_manager_flip (VgCallManager *self);
/* the ended call's screen was closed: back to IDLE now */
void        vg_call_manager_dismiss (VgCallManager *self);

/* the call: everything below changes with "changed"; the pictures with "video-changed" */
VgCallPhase vg_call_manager_phase (VgCallManager *self);
int         vg_call_manager_id (VgCallManager *self);
gint64      vg_call_manager_user (VgCallManager *self);
gboolean    vg_call_manager_outgoing (VgCallManager *self);
gboolean    vg_call_manager_is_video (VgCallManager *self);       /* placed or offered as a video call */
gboolean    vg_call_manager_received (VgCallManager *self);       /* ours reached the far end's app: "Ringing…" */
VgCallNet   vg_call_manager_net (VgCallManager *self);
/* the key's four emojis once ACTIVE (never logged), or NULL */
const char *const *vg_call_manager_emojis (VgCallManager *self);
/* seconds since the call connected first, 0 before */
int         vg_call_manager_duration (VgCallManager *self);
gboolean    vg_call_manager_muted (VgCallManager *self);
gboolean    vg_call_manager_video (VgCallManager *self);          /* our camera is on */
gboolean    vg_call_manager_speaker (VgCallManager *self);
gboolean    vg_call_manager_held (VgCallManager *self);           /* on hold: a phone call is up */
gboolean    vg_call_manager_remote_muted (VgCallManager *self);
VgCallVideo vg_call_manager_remote_video (VgCallManager *self);
gboolean    vg_call_manager_remote_low_battery (VgCallManager *self);
VgCallEnd   vg_call_manager_end (VgCallManager *self);
/* with VG_CALL_END_ERROR: a sentence for the user */
const char *vg_call_manager_error (VgCallManager *self);
/* the connection (pictures, the camera), while ACTIVE, or NULL */
VgCallMedia *vg_call_manager_media (VgCallManager *self);

/* the protocol VibeGram speaks (callProtocol), for createCall and acceptCall */
JsonObject *vg_call_manager_protocol (void);

G_END_DECLS
