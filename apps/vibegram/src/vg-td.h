/* VgTd: one TDLib client through its JSON interface (libtdjson), loaded at run time.
 *
 * The library is VibeGram's own build of TDLib (/usr/lib/vibeos-vibegram/libtdjson.so.VERSION), or another that
 * speaks the same four functions: VIBEGRAM_TDJSON in the environment names one (the fake backend of tests/ and of
 * the speed measurements, which makes up chats and messages with no account).
 *
 * TDLib's answers and updates are read on a thread of their own, which also parses the JSON and makes VibeGram's
 * objects of it (vg-model.h): the main thread gets them ready, in batches, a few milliseconds at a time between
 * frames, so that a burst of updates (the chat list at start, a long history) never holds up a frame.
 *
 *   td = vg_td_new (NULL, &error);
 *   vg_td_set_handler (td, on_event, store);          updates, on the main thread
 *   vg_td_start (td);
 *   vg_td_send (td, vg_req ("getMe"), on_me, self);   a request, its answer to on_me on the main thread */
#pragma once

#include "vg-model.h"

G_BEGIN_DECLS

#define VG_TYPE_TD (vg_td_get_type ())
G_DECLARE_FINAL_TYPE (VgTd, vg_td, VG, TD, GObject)

/* the answer to a request (kind VG_EVENT_ANSWER; type "error" for a failure), on the main thread. `owner` is the
 * object given with the request: the callback is not called once it is gone */
typedef void (*VgTdReply) (VgEvent *answer, gpointer owner);
typedef void (*VgTdHandler) (VgEvent *event, gpointer data);

/* the library at `path`, or VIBEGRAM_TDJSON's, or VibeGram's own; NULL with `error` when it cannot be loaded */
VgTd     *vg_td_new          (const char *path, GError **error);
/* the path of the library loaded */
const char *vg_td_get_path   (VgTd *self);
/* where updates go, on the main thread */
void      vg_td_set_handler  (VgTd *self, VgTdHandler handler, gpointer data);
/* a look at every event on TDLib's own thread, before it goes to the main one (what the local history keeps) */
void      vg_td_set_thread_hook (VgTd *self, VgTdHandler hook, gpointer data);
/* TDLib's thread started, and the client woken: after the handler and the thread hook are set */
void      vg_td_start        (VgTd *self);
/* sends `request` (taken); the answer goes to `reply` with `owner` (a GObject, held weakly), or nowhere */
void      vg_td_send         (VgTd *self, JsonObject *request, VgTdReply reply, gpointer owner);
/* TDLib's synchronous requests (setLogVerbosityLevel, getTextEntities): the answer's JSON text */
char     *vg_td_execute      (VgTd *self, JsonObject *request);
/* closes the client and waits (up to a few seconds) for TDLib to say it is closed */
void      vg_td_close        (VgTd *self);
/* a new client after authorizationStateClosed (a log out): the same library and thread, the next account */
void      vg_td_restart      (VgTd *self);

/* how much the main thread spent on events: the longest batch and the events in all, for the frame statistics */
void      vg_td_get_stats    (VgTd *self, double *longest_ms, guint64 *events);

G_END_DECLS
