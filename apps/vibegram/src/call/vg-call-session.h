/* VgCallSession: one private call's connection, protocol 11.0.0, the way Telegram's own clients make it: the
 * signaling channel (vg-call-signaling.h) under TDLib's sendCallSignalingData and updateNewCallSignalingData, and
 * the media (vg-call-media.h) on webrtcbin.
 *
 * The caller offers first; the callee never offers before the caller's offer is in. Either side may offer later
 * (its camera). An offer that crosses ours: the callee ignores the caller's, the caller takes the callee's back
 * after its own. The far end's ICE candidates wait until both descriptions are in. Only the caller restarts ICE, on
 * a failed or silent connection, at most once in 5 s; the callee follows a restart the far end makes. The call has
 * failed after 20 s without a connection; a lost one is told after 2 s.
 *
 * The mute and camera state goes to the far end as a MediaState on the "data" channel, when it opens and on every
 * change. Nothing private reaches the logs: message types and sizes, states, never SDP, candidates or keys. */
#pragma once

#include <gtk/gtk.h>
#include <json-glib/json-glib.h>

#include "vg-call-media.h"

G_BEGIN_DECLS

typedef struct _VgCallSession VgCallSession;

typedef enum {
  VG_CALL_NET_CONNECTING,       /* not connected yet */
  VG_CALL_NET_CONNECTED,
  VG_CALL_NET_RECONNECTING,     /* was connected, and has not been for 2 s */
  VG_CALL_NET_FAILED,           /* 20 s without a connection, or the media cannot go on: end the call */
} VgCallNet;

typedef enum {
  VG_CALL_VIDEO_INACTIVE,
  VG_CALL_VIDEO_SUSPENDED,
  VG_CALL_VIDEO_ACTIVE,
} VgCallVideo;

typedef struct {
  const guint8 *key;                /* callStateReady.encryption_key: 256 bytes */
  gboolean      outgoing;           /* this side placed the call */
  JsonArray    *servers;            /* callStateReady.servers (borrowed) */
  gboolean      allow_p2p;          /* FALSE: relays only */
  const char   *custom_parameters;  /* callStateReady.custom_parameters (JSON text), or NULL */
  gboolean      video;              /* the camera from the start */
  gboolean      muted;
  gboolean      speaker;
} VgCallSessionConfig;

typedef struct {
  /* a packet for sendCallSignalingData */
  void (*emit) (GBytes *data, gpointer user);
  /* the connection's state; reason is set with VG_CALL_NET_FAILED (for the log, not for the user) */
  void (*net) (VgCallNet net, const char *reason, gpointer user);
  /* the far end's MediaState */
  void (*remote) (gboolean muted, VgCallVideo video, gboolean low_battery, gpointer user);
  /* a picture came or went (vg_call_session_media's paintables) */
  void (*video) (gpointer user);
} VgCallSessionCallbacks;

/* NULL with `error` set when this call cannot be made here (no media, a transport this side does not have). None of
 * the callbacks may free the session: free it from an idle. */
VgCallSession *vg_call_session_new (const VgCallSessionConfig *cfg, const VgCallSessionCallbacks *callbacks,
                                    gpointer user, GError **error);
void           vg_call_session_free (VgCallSession *self);
/* updateNewCallSignalingData's data */
void           vg_call_session_receive (VgCallSession *self, const guint8 *data, gsize len);

void           vg_call_session_set_muted (VgCallSession *self, gboolean muted);
/* a phone call is up: the call on hold (both ways silent, the camera paused, the far end told muted) until it is
 * over */
void           vg_call_session_set_hold (VgCallSession *self, gboolean held);
gboolean       vg_call_session_held (VgCallSession *self);
/* the camera on or off; FALSE when there is no camera to turn on */
gboolean       vg_call_session_set_video (VgCallSession *self, gboolean on);
gboolean       vg_call_session_video (VgCallSession *self);
void           vg_call_session_set_speaker (VgCallSession *self, gboolean on);
void           vg_call_session_set_low_battery (VgCallSession *self, gboolean low);
gboolean       vg_call_session_flip (VgCallSession *self);
VgCallNet      vg_call_session_net (VgCallSession *self);
VgCallMedia   *vg_call_session_media (VgCallSession *self);
/* an ICE restart now (tests; the caller's own restarts are automatic) */
void           vg_call_session_restart (VgCallSession *self);

G_END_DECLS
