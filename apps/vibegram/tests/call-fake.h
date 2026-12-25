/* The calls' made-up TDLib (test-call-manager.c, test-call-window.c): three accounts and one "server" that does what
 * TDLib and Telegram's servers do with createCall, acceptCall, discardCall and sendCallSignalingData (updateCall's
 * states, the key, the signaling carried across in order with a delay). A fixture of static functions, included
 * by each test. */
#pragma once

#include "call/vg-call-manager.h"

#include <string.h>

#define USER_A 1001
#define USER_B 2002
#define USER_C 3003

typedef struct _Side Side;

/* one call as the server knows it: each side has its own id for it, as TDLib gives */
typedef struct {
  Side    *caller, *callee;
  int      caller_id, callee_id;
  gboolean video, ready, over;
} Call;

struct _Side {
  const char    *name;
  gint64         user;
  VgCallManager *m;
  gboolean       offline;     /* the server keeps its calls "not received" */
  gboolean       fail_create; /* createCall answers USER_PRIVACY_RESTRICTED */
  guint          missed;      /* "missed" signals */
  guint          changes;
};

static Side A = { .name = "A", .user = USER_A }, B = { .name = "B", .user = USER_B },
            C = { .name = "C", .user = USER_C };
static Side *const sides[] = { &A, &B, &C };
static GPtrArray *calls;
static int next_id = 10;
static guint ready_delay_callee = 250;  /* the callee's ready comes later: its signaling waits meanwhile */
static guint8 key[256];

/* ---- the made-up server ---- */

typedef struct {
  Side       *to;
  JsonObject *object;
  gboolean    answer;
  VgCallRequest kind;
} Delivery;

/* everything goes in order, one queue per side, as TDLib's updates do */
typedef struct {
  GQueue  q;
  guint   timer;
} Pipe;
static Pipe pipes[3];

static int side_index (Side *s) { return s == &A ? 0 : s == &B ? 1 : 2; }

static gboolean
deliver_next (gpointer data)
{
  Pipe *pipe = data;
  Delivery *d = g_queue_pop_head (&pipe->q);

  pipe->timer = 0;
  if (d)
    {
      if (d->to->m)
        {
          if (d->answer)
            vg_call_manager_answer (d->to->m, d->kind, d->object);
          else
            vg_call_manager_update (d->to->m, d->object);
        }
      json_object_unref (d->object);
      g_free (d);
    }
  if (!g_queue_is_empty (&pipe->q))
    pipe->timer = g_timeout_add (5, deliver_next, pipe);
  return G_SOURCE_REMOVE;
}

static void
post (Side *to, JsonObject *object, gboolean answer, VgCallRequest kind)
{
  Pipe *pipe = &pipes[side_index (to)];
  Delivery *d = g_new0 (Delivery, 1);

  d->to = to;
  d->object = object;
  d->answer = answer;
  d->kind = kind;
  g_queue_push_tail (&pipe->q, d);
  if (!pipe->timer)
    pipe->timer = g_timeout_add (5, deliver_next, pipe);
}

static JsonObject *
state_object (const char *type)
{
  JsonObject *s = json_object_new ();

  json_object_set_string_member (s, "@type", type);
  return s;
}

static void
update_call (Side *to, Call *call, JsonObject *state)
{
  JsonObject *u = json_object_new (), *c = json_object_new ();
  gboolean outgoing = to == call->caller;

  json_object_set_string_member (c, "@type", "call");
  json_object_set_int_member (c, "id", outgoing ? call->caller_id : call->callee_id);
  json_object_set_int_member (c, "user_id", outgoing ? call->callee->user : call->caller->user);
  json_object_set_boolean_member (c, "is_outgoing", outgoing);
  json_object_set_boolean_member (c, "is_video", call->video);
  json_object_set_object_member (c, "state", state);
  json_object_set_string_member (u, "@type", "updateCall");
  json_object_set_object_member (u, "call", c);
  post (to, u, FALSE, VG_CALL_REQUEST_OTHER);
}

static JsonObject *
pending (gboolean received)
{
  JsonObject *s = state_object ("callStatePending");

  json_object_set_boolean_member (s, "is_created", TRUE);
  json_object_set_boolean_member (s, "is_received", received);
  return s;
}

static JsonObject *
ready_state (void)
{
  JsonObject *s = state_object ("callStateReady"), *p = vg_call_manager_protocol ();
  JsonArray *emojis = json_array_new ();
  g_autofree char *b64 = g_base64_encode (key, sizeof key);
  /* four of the emojis TDLib draws a key's from (made up here: no key is drawn) */
  static const char *const four[] = { "\U0001F42F", "\U0001F34E", "\U0001F680", "\U0001F33B" };

  json_object_set_object_member (s, "protocol", p);
  json_object_set_array_member (s, "servers", json_array_new ());
  json_object_set_string_member (s, "config", "{}");
  json_object_set_string_member (s, "encryption_key", b64);
  for (int i = 0; i < 4; i++)
    json_array_add_string_element (emojis, four[i]);
  json_object_set_array_member (s, "emojis", emojis);
  json_object_set_boolean_member (s, "allow_p2p", TRUE);
  json_object_set_boolean_member (s, "is_group_call_supported", FALSE);
  json_object_set_string_member (s, "custom_parameters", "{}");
  return s;
}

static JsonObject *
discarded (const char *reason)
{
  JsonObject *s = state_object ("callStateDiscarded");

  json_object_set_object_member (s, "reason", state_object (reason));
  json_object_set_boolean_member (s, "need_rating", FALSE);
  json_object_set_boolean_member (s, "need_debug_information", FALSE);
  json_object_set_boolean_member (s, "need_log", FALSE);
  return s;
}

static Side *
side_of_user (gint64 user)
{
  for (guint i = 0; i < G_N_ELEMENTS (sides); i++)
    if (sides[i]->user == user)
      return sides[i];
  return NULL;
}

static Call *
find_call (Side *from, int id, gboolean *is_caller)
{
  for (guint i = 0; i < calls->len; i++)
    {
      Call *c = calls->pdata[i];

      if (c->caller == from && c->caller_id == id)
        return *is_caller = TRUE, c;
      if (c->callee == from && c->callee_id == id)
        return *is_caller = FALSE, c;
    }
  return NULL;
}

typedef struct {
  Call *call;
  Side *to;
} Ready;

static gboolean
send_ready (gpointer data)
{
  Ready *r = data;

  if (!r->call->over)
    update_call (r->to, r->call, ready_state ());
  g_free (r);
  return G_SOURCE_REMOVE;
}

static void
end_call (Call *call, const char *reason)
{
  if (call->over)
    return;
  call->over = TRUE;
  update_call (call->caller, call, discarded (reason));
  update_call (call->callee, call, discarded (reason));
}

static void
server (JsonObject *request, VgCallRequest kind, gpointer backend)
{
  Side *from = backend;
  const char *type = json_object_get_string_member (request, "@type");
  gboolean is_caller = FALSE;
  Call *call;

  if (g_str_equal (type, "createCall"))
    {
      Side *to = side_of_user (json_object_get_int_member (request, "user_id"));
      JsonObject *answer;

      g_assert_nonnull (json_object_get_object_member (request, "protocol"));
      if (from->fail_create || !to)
        {
          answer = state_object ("error");
          json_object_set_int_member (answer, "code", 400);
          json_object_set_string_member (answer, "message", "USER_PRIVACY_RESTRICTED");
          post (from, answer, TRUE, kind);
          return;
        }
      call = g_new0 (Call, 1);
      call->caller = from;
      call->callee = to;
      call->caller_id = next_id++;
      call->callee_id = next_id++;
      call->video = json_object_get_boolean_member (request, "is_video");
      g_ptr_array_add (calls, call);
      /* TDLib's first update before createCall's answer, as it can come */
      update_call (from, call, pending (FALSE));
      answer = state_object ("callId");
      json_object_set_int_member (answer, "id", call->caller_id);
      post (from, answer, TRUE, kind);
      if (!to->offline)
        {
          update_call (to, call, pending (FALSE));
          update_call (from, call, pending (TRUE));
        }
    }
  else if (g_str_equal (type, "acceptCall"))
    {
      call = find_call (from, json_object_get_int_member (request, "call_id"), &is_caller);
      g_assert_nonnull (call);
      g_assert_false (is_caller);
      post (from, state_object ("ok"), TRUE, kind);
      update_call (call->caller, call, state_object ("callStateExchangingKeys"));
      update_call (call->callee, call, state_object ("callStateExchangingKeys"));
      call->ready = TRUE;
      Ready *r1 = g_new0 (Ready, 1), *r2 = g_new0 (Ready, 1);
      r1->call = r2->call = call;
      r1->to = call->caller;
      r2->to = call->callee;
      g_timeout_add (20, send_ready, r1);
      g_timeout_add (20 + ready_delay_callee, send_ready, r2);
    }
  else if (g_str_equal (type, "discardCall"))
    {
      call = find_call (from, json_object_get_int_member (request, "call_id"), &is_caller);
      g_assert_nonnull (call);
      if (!call->over)
        update_call (from, call, state_object ("callStateHangingUp"));
      if (json_object_get_boolean_member (request, "is_disconnected"))
        end_call (call, "callDiscardReasonDisconnected");
      else if (call->ready)
        end_call (call, "callDiscardReasonHungUp");
      else
        end_call (call, is_caller ? "callDiscardReasonMissed" : "callDiscardReasonDeclined");
    }
  else if (g_str_equal (type, "sendCallSignalingData"))
    {
      JsonObject *u;

      call = find_call (from, json_object_get_int_member (request, "call_id"), &is_caller);
      g_assert_nonnull (call);
      if (!call->over)
        {
          u = state_object ("updateNewCallSignalingData");
          json_object_set_int_member (u, "call_id", is_caller ? call->callee_id : call->caller_id);
          json_object_set_string_member (u, "data", json_object_get_string_member (request, "data"));
          post (is_caller ? call->callee : call->caller, u, FALSE, VG_CALL_REQUEST_OTHER);
        }
    }
  json_object_unref (request);
}

/* ---- the harness ---- */

static gboolean
drain_done (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

static gboolean
wait_for (gboolean (*cond) (void), guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * (gint64) 1000;
  gboolean tick;

  while (!(cond && cond ()))
    {
      if (g_get_monotonic_time () > end)
        return FALSE;
      tick = FALSE;
      g_timeout_add (20, drain_done, &tick);
      while (!tick)
        g_main_context_iteration (NULL, TRUE);
    }
  return TRUE;
}

static void
on_missed (VgCallManager *m, gint64 user, gboolean video, gpointer data)
{
  ((Side *) data)->missed++;
}

static void
on_changed (VgCallManager *m, gpointer data)
{
  ((Side *) data)->changes++;
}

static void
setup (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (sides); i++)
    {
      Side *s = sides[i];

      s->m = vg_call_manager_new (server, s);
      s->offline = s->fail_create = FALSE;
      s->missed = s->changes = 0;
      g_signal_connect (s->m, "missed", G_CALLBACK (on_missed), s);
      g_signal_connect (s->m, "changed", G_CALLBACK (on_changed), s);
    }
  calls = g_ptr_array_new_with_free_func (g_free);
  ready_delay_callee = 250;
}

static void
teardown (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (sides); i++)
    vg_call_manager_hang_up (sides[i]->m);
  wait_for (NULL, 200);
  for (guint i = 0; i < G_N_ELEMENTS (sides); i++)
    g_clear_object (&sides[i]->m);
  /* the updates in flight land on nothing; the sessions freed in idles, their pipelines stopped */
  wait_for (NULL, 400);
  g_clear_pointer (&calls, g_ptr_array_unref);
}
