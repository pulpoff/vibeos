/* test-remote: the model on a server (dictate-remote.c), the server stood in for on a thread of its own. A reply with
 * nothing in it is asked for once more; given nothing twice, the conversation keeps its turns' order (the chat
 * templates want user and assistant by turns), and the turn can be taken out of it as if never asked. With the
 * user's own account (Claude, or an OpenAI-style one): their key goes to that company, the phone's id and secret
 * never; Claude's tool loop sends its thinking back in the turn that made it, and not after. The warm-up is never
 * waited for, not by dictate_remote_warm () nor by dictate_remote_free (), even with a server that never answers; it
 * waits for the network to come back (a stand-in for GLib's monitor says when), and its model is the first
 * question's, which then does not ask for it again. */
#include <glib/gstdio.h>
#include <string.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

#include "dictate-claude.h"
#include "dictate-device.h"
#include "dictate-memory.h"
#include "dictate-provider.h"
#include "dictate-remote.h"

/* dictate-brain.c's, which needs llama.cpp: the server's errors are of its domain */
G_DEFINE_QUARK (dictate-brain-error-quark, dictate_brain_error)

typedef struct {
  GMutex lock;
  GCond ready;
  guint port;
  GMainLoop *loop;
  guint chats;     /* the questions put to the model */
  guint empty;     /* the first this many get a reply with nothing in it */
  char *roles;     /* the last question's messages, by role: "system,user" */
  char *last;      /* and what its last one says */
  char *users;     /* and what each of its user messages says, apart by '|' */
  GString *tooled; /* each question's tools, in turn: "+" with some, "-" without */
  char *headers;   /* a provider's last request: the headers that matter, "name=value;" */
  char *body;      /* and its body */
  guint claude;    /* the questions put to Claude */
  guint noted;     /* the times notes were asked for */
  gboolean refuse; /* the key is refused */
  guint models;    /* the times the model was asked for */
} Server;

static const char NOTHING[] = "data: {\"choices\":[{\"delta\":{}}]}\n\n"
                              "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
                              "data: [DONE]\n\n";
static const char ASKED[] = "data: {\"choices\":[{\"delta\":{\"content\":\"Who would you like to call?\"}}]}\n\n"
                            "data: [DONE]\n\n";

static void
on_models (SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data)
{
  static const char models[] = "{\"data\":[{\"id\":\"test-model\"}]}";
  Server *s = data;

  g_mutex_lock (&s->lock);
  s->models++;
  g_mutex_unlock (&s->lock);
  soup_server_message_set_status (msg, 200, NULL);
  soup_server_message_set_response (msg, "application/json", SOUP_MEMORY_STATIC, models, strlen (models));
}

static void
on_chat (SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data)
{
  Server *s = data;
  SoupMessageBody *body = soup_server_message_get_request_body (msg);
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GString) roles = g_string_new (NULL);
  JsonArray *messages;
  const char *answer;

  g_assert_true (json_parser_load_from_data (parser, body->data, body->length, NULL));
  messages = json_object_get_array_member (json_node_get_object (json_parser_get_root (parser)), "messages");
  for (guint i = 0; i < json_array_get_length (messages); i++)
    g_string_append_printf (roles, "%s%s", i ? "," : "",
                            json_object_get_string_member (json_array_get_object_element (messages, i), "role"));
  g_mutex_lock (&s->lock);
  g_string_append_c (s->tooled, json_object_has_member (json_node_get_object (json_parser_get_root (parser)), "tools")
                                ? '+' : '-');
  g_free (s->roles);
  s->roles = g_strdup (roles->str);
  g_free (s->users);
  {
    GString *users = g_string_new (NULL);

    for (guint i = 0; i < json_array_get_length (messages); i++)
      {
        JsonObject *m = json_array_get_object_element (messages, i);

        if (!g_strcmp0 (json_object_get_string_member (m, "role"), "user"))
          g_string_append_printf (users, "%s%s", users->len ? "|" : "",
                                  json_object_get_string_member_with_default (m, "content", ""));
      }
    s->users = g_string_free (users, FALSE);
  }
  g_free (s->last);
  s->last = g_strdup (json_object_get_string_member_with_default (
    json_array_get_object_element (messages, json_array_get_length (messages) - 1), "content", ""));
  answer = s->chats++ < s->empty ? NOTHING : ASKED;
  g_mutex_unlock (&s->lock);
  soup_server_message_set_status (msg, 200, NULL);
  soup_server_message_set_response (msg, "text/event-stream", SOUP_MEMORY_STATIC, answer, strlen (answer));
}

/* what a provider was sent, of the headers that could give something away */
static void
keep_request (Server *s, SoupServerMessage *msg)
{
  static const char *const names[] = { "Authorization", "x-api-key", "anthropic-version", "anthropic-beta",
                                       "X-Vibeos-Device", NULL };
  SoupMessageHeaders *h = soup_server_message_get_request_headers (msg);
  SoupMessageBody *body = soup_server_message_get_request_body (msg);
  GString *kept = g_string_new (NULL);

  for (int i = 0; names[i]; i++)
    if (soup_message_headers_get_one (h, names[i]))
      g_string_append_printf (kept, "%s=%s;", names[i], soup_message_headers_get_one (h, names[i]));
  g_free (s->headers);
  s->headers = g_string_free (kept, FALSE);
  g_free (s->body);
  s->body = g_strndup (body->data, body->length);
}

#define EV(json) "data: " json "\n\n"
/* a reply that thinks, then calls a tool, its input in pieces */
static const char CLAUDE_CALL[] =
  EV ("{\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":12}}}")
  EV ("{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\",\"signature\":\"\"}}")
  EV ("{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"SIG123\"}}")
  EV ("{\"type\":\"content_block_stop\",\"index\":0}")
  EV ("{\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"place_call\",\"input\":{}}}")
  EV ("{\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"who\\\":\"}}")
  EV ("{\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"\\\"Kim\\\"}\"}}")
  EV ("{\"type\":\"content_block_stop\",\"index\":1}")
  EV ("{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"},\"usage\":{\"output_tokens\":9}}")
  EV ("{\"type\":\"message_stop\"}");
static const char CLAUDE_SAYS[] =
  EV ("{\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":20}}}")
  EV ("{\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}")
  EV ("{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Calling \"}}")
  EV ("{\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Kim.\"}}")
  EV ("{\"type\":\"content_block_stop\",\"index\":0}")
  EV ("{\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},\"usage\":{\"output_tokens\":4}}")
  EV ("{\"type\":\"message_stop\"}");

static void
on_claude (SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data)
{
  Server *s = data;
  const char *answer;

  g_mutex_lock (&s->lock);
  keep_request (s, msg);
  answer = s->claude++ == 0 ? CLAUDE_CALL : CLAUDE_SAYS;
  if (s->refuse)
    soup_server_message_set_status (msg, 401, NULL);
  else
    {
      soup_server_message_set_status (msg, 200, NULL);
      soup_server_message_set_response (msg, "text/event-stream", SOUP_MEMORY_STATIC, answer, strlen (answer));
    }
  g_mutex_unlock (&s->lock);
}

static void
on_openai (SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data)
{
  Server *s = data;

  g_mutex_lock (&s->lock);
  keep_request (s, msg);
  g_mutex_unlock (&s->lock);
  soup_server_message_set_status (msg, 200, NULL);
  soup_server_message_set_response (msg, "text/event-stream", SOUP_MEMORY_STATIC, ASKED, strlen (ASKED));
}

/* a model asked for notes: it says something around them, which is not kept */
static void
on_notes (SoupServer *server, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data)
{
  static const char NOTES[] =
    EV ("{\"choices\":[{\"delta\":{\"content\":\"Here they are:\\n- Is called Sam\\n- Likes tea\"}}]}")
    "data: [DONE]\n\n";
  Server *s = data;

  g_mutex_lock (&s->lock);
  keep_request (s, msg);
  s->noted++;
  g_mutex_unlock (&s->lock);
  soup_server_message_set_status (msg, 200, NULL);
  soup_server_message_set_response (msg, "text/event-stream", SOUP_MEMORY_STATIC, NOTES, strlen (NOTES));
}

static gpointer
server_thread (gpointer data)
{
  Server *s = data;
  g_autoptr (GMainContext) context = g_main_context_new ();
  g_autoptr (SoupServer) server = NULL;
  GSList *uris;

  g_main_context_push_thread_default (context);
  server = soup_server_new (NULL, NULL);
  soup_server_add_handler (server, "/v1/models", on_models, s, NULL);
  soup_server_add_handler (server, "/v1/chat/completions", on_chat, s, NULL);
  soup_server_add_handler (server, "/claude/v1/messages", on_claude, s, NULL);
  soup_server_add_handler (server, "/openai/v1/chat/completions", on_openai, s, NULL);
  soup_server_add_handler (server, "/memory/v1/models", on_models, s, NULL);
  soup_server_add_handler (server, "/memory/v1/chat/completions", on_notes, s, NULL);
  g_assert_true (soup_server_listen_local (server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, NULL));
  uris = soup_server_get_uris (server);
  g_mutex_lock (&s->lock);
  s->port = g_uri_get_port (uris->data);
  s->loop = g_main_loop_new (context, FALSE);
  g_cond_signal (&s->ready);
  g_mutex_unlock (&s->lock);
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  g_main_loop_run (s->loop);
  g_main_context_pop_thread_default (context);
  return NULL;
}

static GThread *
server_start (Server *s, guint empty)
{
  GThread *thread;

  g_mutex_init (&s->lock);
  g_cond_init (&s->ready);
  s->empty = empty;
  s->tooled = g_string_new (NULL);
  thread = g_thread_new ("model", server_thread, s);
  g_mutex_lock (&s->lock);
  while (!s->loop)
    g_cond_wait (&s->ready, &s->lock);
  g_mutex_unlock (&s->lock);
  return thread;
}

static void
server_stop (Server *s, GThread *thread)
{
  g_main_loop_quit (s->loop);
  g_thread_join (thread);
  g_main_loop_unref (s->loop);
  g_free (s->roles);
  g_free (s->last);
  g_free (s->users);
  g_free (s->headers);
  g_free (s->body);
  g_string_free (s->tooled, TRUE);
  g_mutex_clear (&s->lock);
  g_cond_clear (&s->ready);
}

static const char TOOLS[] = "[{\"type\":\"function\",\"function\":{\"name\":\"place_call\",\"description\":\"Calls.\","
                            "\"parameters\":{\"type\":\"object\",\"properties\":{}}}}]";

static char *
ask_with (DictateRemote *remote, const char *text, const char *tools)
{
  g_autoptr (GPtrArray) calls = NULL;
  g_autoptr (GError) error = NULL;
  char *reply = dictate_remote_step (remote, text, tools, NULL, NULL, &calls, NULL, &error);

  g_assert_no_error (error);
  g_assert_nonnull (reply);
  g_assert_true (!calls || calls->len == 0);
  return reply;
}

static char *
ask (DictateRemote *remote, const char *text)
{
  return ask_with (remote, text, NULL);
}

/* nothing twice: asked once more, and "" then; the next question follows an assistant turn, not a user one */
static void
test_empty_twice (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 2);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote = dictate_remote_new (address);
  g_autofree char *nothing = NULL, *asked = NULL;

  dictate_remote_reset (remote, "You are a test.");
  nothing = ask (remote, "Call him.");
  g_assert_cmpstr (nothing, ==, "");
  g_assert_cmpuint (s.chats, ==, 2);
  g_assert_cmpstr (s.roles, ==, "system,user");
  asked = ask (remote, "Call him, please.");
  g_assert_cmpstr (asked, ==, "Who would you like to call?");
  g_assert_cmpuint (s.chats, ==, 3);
  g_assert_cmpstr (s.roles, ==, "system,user,assistant,user");
  dictate_remote_free (remote);
  server_stop (&s, thread);
}

/* nothing once: asked again without the tools, it answers, and the user's question is in the conversation once */
static void
test_empty_once (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 1);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote = dictate_remote_new (address);
  g_autofree char *asked = NULL;

  dictate_remote_reset (remote, "You are a test.");
  asked = ask_with (remote, "Call him.", TOOLS);
  g_assert_cmpstr (asked, ==, "Who would you like to call?");
  g_assert_cmpuint (s.chats, ==, 2);
  g_assert_cmpstr (s.tooled->str, ==, "+-");
  g_assert_cmpstr (s.roles, ==, "system,user");
  g_assert_cmpstr (s.last, ==, "Call him.");
  dictate_remote_free (remote);
  server_stop (&s, thread);
}

/* an unanswered turn taken out: the next question is the conversation's only one */
static void
test_forget_unanswered (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 2);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote = dictate_remote_new (address);
  g_autofree char *nothing = NULL, *asked = NULL;

  dictate_remote_reset (remote, "You are a test.");
  nothing = ask (remote, "Call him.");
  g_assert_cmpstr (nothing, ==, "");
  dictate_remote_forget_turn (remote);
  asked = ask (remote, "Call Max.");
  g_assert_cmpstr (asked, ==, "Who would you like to call?");
  g_assert_cmpstr (s.roles, ==, "system,user");
  g_assert_cmpstr (s.last, ==, "Call Max.");
  dictate_remote_free (remote);
  server_stop (&s, thread);
}

/* F2: a reply taken back (a card spoken of with none there) goes from the conversation; the question stays, and the
 * one asked after it comes next (dictate_remote_forget_reply) */
static void
test_forget_reply (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote = dictate_remote_new (address);
  g_autofree char *first = NULL, *again = NULL;

  dictate_remote_reset (remote, "You are a test.");
  first = ask (remote, "Call him.");
  g_assert_cmpstr (first, ==, "Who would you like to call?");
  dictate_remote_forget_reply (remote);
  again = ask (remote, NULL);
  g_assert_cmpstr (again, ==, "Who would you like to call?");
  /* no assistant message between: the reply taken back is not in what was sent */
  g_assert_cmpstr (s.roles, ==, "system,user");
  g_assert_cmpstr (s.last, ==, "Call him.");
  dictate_remote_free (remote);
  server_stop (&s, thread);
}

/* the note goes after the newest question only, in what is sent, and a new one replaces it from the next request */
static void
test_note (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote = dictate_remote_new (address);
  g_autofree char *first = NULL, *second = NULL, *third = NULL;

  dictate_remote_reset (remote, "You are a test.");
  dictate_remote_set_note (remote, "[Answer in Ukrainian.]");
  first = ask (remote, "Call him.");
  g_assert_cmpstr (s.last, ==, "Call him.\n\n[Answer in Ukrainian.]");
  dictate_remote_set_note (remote, "[Answer in Russian.]");
  second = ask (remote, "Anna.");
  /* the first question as it was asked, without the note it had then */
  g_assert_cmpstr (s.users, ==, "Call him.|Anna.\n\n[Answer in Russian.]");
  dictate_remote_set_note (remote, NULL);
  third = ask (remote, "Thanks.");
  g_assert_cmpstr (s.users, ==, "Call him.|Anna.|Thanks.");
  dictate_remote_free (remote);
  server_stop (&s, thread);
}

static void
assert_has (const char *text, const char *part)
{
  if (!strstr (text, part))
    g_error ("no \"%s\" in: %s", part, text);
}

static void
assert_lacks (const char *text, const char *part)
{
  if (strstr (text, part))
    g_error ("\"%s\" in: %s", part, text);
}

/* ~/.config/vibeos/vibe.conf, in the test's own directories */
static void
write_conf (const char *text)
{
  g_autofree char *dir = g_build_filename (g_get_user_config_dir (), "vibeos", NULL);
  g_autofree char *path = g_build_filename (dir, "vibe.conf", NULL);

  g_assert_cmpint (g_mkdir_with_parents (dir, 0700), ==, 0);
  g_assert_true (g_file_set_contents (path, text, -1, NULL));
}

/* nothing that names this phone */
static void
assert_anonymous (Server *s)
{
  assert_lacks (s->headers, "X-Vibeos-Device");
  assert_lacks (s->headers, dictate_device_secret ());
  assert_lacks (s->headers, dictate_device_id ());
  assert_lacks (s->body, dictate_device_secret ());
  assert_lacks (s->body, dictate_device_id ());
}

static void
test_claude (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *url = g_strdup_printf ("http://127.0.0.1:%u/claude/v1", s.port);
  const DictateProvider *claude = dictate_provider_by_id ("claude");
  g_autoptr (GPtrArray) calls = NULL, none = NULL, more = NULL, refused = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *first = NULL, *said = NULL, *next = NULL;
  DictateRemote *remote;
  DictateBrainCall *call;

  g_setenv ("VIBE_CLAUDE_URL", url, TRUE);
  g_assert_true (dictate_provider_for_url (url) == claude);
  g_assert_null (dictate_provider_chosen ());
  write_conf ("[chat]\nprovider=claude\nkey=sk-test-123\n");     /* no model: Claude has one of its own */
  g_assert_true (dictate_provider_chosen () == claude);

  remote = dictate_remote_new (url);
  dictate_remote_reset (remote, "You are a test.");
  first = dictate_remote_step (remote, "Call Kim.", TOOLS, NULL, NULL, &calls, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (calls->len, ==, 1);
  call = calls->pdata[0];
  g_assert_cmpstr (call->id, ==, "toolu_1");
  g_assert_cmpstr (call->name, ==, "place_call");
  g_assert_cmpstr (call->arguments, ==, "{\"who\":\"Kim\"}");
  assert_has (s.headers, "x-api-key=sk-test-123;");
  assert_has (s.headers, "anthropic-version=" DICTATE_CLAUDE_VERSION ";");
  assert_has (s.headers, "anthropic-beta=server-side-fallback-2026-07-01;");
  assert_lacks (s.headers, "Authorization");
  assert_anonymous (&s);
  assert_has (s.body, "\"model\":\"claude-opus-5-5\"");
  assert_has (s.body, "\"system\":\"You are a test.\"");
  assert_has (s.body, "\"input_schema\"");
  assert_lacks (s.body, "temperature");
  assert_lacks (s.body, "\"role\":\"system\"");

  /* the tool's result: the thinking goes back with the call it came with */
  dictate_remote_add_result (remote, "toolu_1", "{\"ok\":true}");
  said = dictate_remote_step (remote, NULL, TOOLS, NULL, NULL, &none, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (said, ==, "Calling Kim.");
  assert_has (s.body, "\"type\":\"thinking\"");
  assert_has (s.body, "SIG123");
  assert_has (s.body, "\"type\":\"tool_use\"");
  assert_has (s.body, "\"type\":\"tool_result\",\"tool_use_id\":\"toolu_1\"");
  assert_anonymous (&s);

  /* a new question: that turn goes as its call and words, without its thinking */
  next = dictate_remote_step (remote, "Thanks.", TOOLS, NULL, NULL, &more, NULL, &error);
  g_assert_no_error (error);
  assert_lacks (s.body, "SIG123");
  assert_lacks (s.body, "\"type\":\"thinking\"");
  assert_has (s.body, "\"type\":\"tool_use\"");
  assert_has (s.body, "Calling Kim.");

  /* a refused key is said so, and nothing enrolls */
  s.refuse = TRUE;
  g_assert_null (dictate_remote_step (remote, "Again.", NULL, NULL, NULL, &refused, NULL, &error));
  g_assert_error (error, DICTATE_BRAIN_ERROR, DICTATE_BRAIN_ERROR_USER);
  assert_has (error->message, "did not accept your key");

  dictate_remote_free (remote);
  g_unsetenv ("VIBE_CLAUDE_URL");
  server_stop (&s, thread);
}

static void
test_openai (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *url = g_strdup_printf ("http://127.0.0.1:%u/openai/v1", s.port);
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) calls = NULL;
  g_autofree char *reply = NULL;
  DictateRemote *remote;

  g_setenv ("VIBE_OPENAI_URL", url, TRUE);
  remote = dictate_remote_new (url);
  dictate_remote_reset (remote, "You are a test.");
  /* no key, no model: said so, and nothing is sent */
  write_conf ("[chat]\nprovider=openai\n");
  g_assert_null (dictate_remote_step (remote, "Hello.", NULL, NULL, NULL, &calls, NULL, &error));
  g_assert_error (error, DICTATE_BRAIN_ERROR, DICTATE_BRAIN_ERROR_USER);
  g_assert_null (s.body);
  g_clear_error (&error);

  write_conf ("[chat]\nprovider=openai\nkey = sk-open-9 \nmodel=some-model\n");
  reply = ask (remote, "Hello.");
  g_assert_cmpstr (reply, ==, "Who would you like to call?");
  assert_has (s.headers, "Authorization=Bearer sk-open-9;");
  assert_anonymous (&s);
  assert_has (s.body, "\"model\":\"some-model\"");
  assert_has (s.body, "max_completion_tokens");
  assert_lacks (s.body, "temperature");
  /* a model changed in the file is the next question's */
  write_conf ("[chat]\nprovider=openai\nkey=sk-open-9\nmodel=other-model\n");
  {
    g_autofree char *again = ask (remote, "Hello again.");

    assert_has (s.body, "\"model\":\"other-model\"");
  }
  dictate_remote_free (remote);
  g_unsetenv ("VIBE_OPENAI_URL");
  server_stop (&s, thread);
}

/* vibe.conf: without it VibeOS's server; with it, only the provider it names has its key */
static void
test_config_file (void)
{
  const DictateProvider *deepseek = dictate_provider_by_id ("deepseek");
  const DictateProvider *openai = dictate_provider_by_id ("openai");
  g_autofree char *key = NULL;

  g_assert_null (dictate_provider_by_id ("vibeos"));
  g_assert_null (dictate_provider_for_url ("https://vibeos.top:8443/v1"));
  g_assert_null (dictate_provider_for_url ("https://api.openai.com.example.org/v1"));
  g_assert_null (dictate_provider_chosen ());
  g_assert_null (dictate_provider_key (openai));

  write_conf ("# mine\n[chat]\nprovider=deepseek\nkey=abc123\n");
  g_assert_true (dictate_provider_chosen () == deepseek);
  key = dictate_provider_key (deepseek);
  g_assert_cmpstr (key, ==, "abc123");
  g_assert_null (dictate_provider_key (openai));           /* never another company's key */
  g_assert_null (dictate_provider_model (deepseek));       /* it must name one */

  write_conf ("[chat]\nprovider=deepseek\nkey=a key with spaces\n");
  g_assert_null (dictate_provider_key (deepseek));
  write_conf ("[chat]\nprovider=somebody\nkey=abc\n");
  g_assert_null (dictate_provider_chosen ());
  write_conf ("[chat]\nprovider=vibeos\n");
  g_assert_null (dictate_provider_chosen ());
  write_conf ("not a config file\n");
  g_assert_null (dictate_provider_chosen ());
}

/* notes about the user: asked for every few questions, from the user's words, and forgotten when told to */
static void
test_memory (void)
{
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/memory/v1", s.port);
  g_autofree char *path = g_build_filename (g_get_user_data_dir (), "vibeos-dictate", "memory.txt", NULL);
  g_autofree char *notes = NULL;
  GStatBuf st;

  g_assert_null (dictate_memory_notes ());
  dictate_memory_heard ("My name is Sam.", address);
  dictate_memory_heard ("I like tea.", address);
  dictate_memory_heard ("   ", address);
  dictate_memory_heard ("Set an alarm.", address);
  dictate_memory_wait ();
  g_assert_cmpuint (s.noted, ==, 0);
  dictate_memory_heard ("Thanks.\nBye.", address);
  dictate_memory_wait ();
  g_assert_cmpuint (s.noted, ==, 1);
  assert_has (s.body, "My name is Sam.");
  assert_has (s.body, "I like tea.");
  assert_has (s.body, "Thanks. Bye.");
  notes = dictate_memory_notes ();
  g_assert_cmpstr (notes, ==, "- Is called Sam\n- Likes tea");
  g_assert_cmpint (g_stat (path, &st), ==, 0);
  g_assert_cmpint (st.st_mode & 0777, ==, 0600);

  /* the next time it is given the notes it has, and only what was said since */
  for (int i = 0; i < DICTATE_MEMORY_EVERY; i++)
    dictate_memory_heard ("More.", address);
  dictate_memory_wait ();
  g_assert_cmpuint (s.noted, ==, 2);
  assert_has (s.body, "Likes tea");
  assert_lacks (s.body, "My name is Sam.");

  /* a cleared conversation takes what was waiting with it, not the notes */
  for (int i = 0; i < DICTATE_MEMORY_EVERY - 1; i++)
    dictate_memory_heard ("Secret.", address);
  dictate_memory_drop_pending ();
  dictate_memory_heard ("One.", address);
  dictate_memory_wait ();
  g_assert_cmpuint (s.noted, ==, 2);
  {
    g_autofree char *still = dictate_memory_notes ();

    g_assert_nonnull (still);
  }
  dictate_memory_forget ();
  g_assert_null (dictate_memory_notes ());
  server_stop (&s, thread);
}

/* --- the warm-up */

/* GLib's network monitor stood in for: up or down as the test says, and its change told as GLib's is */
typedef struct {
  GObject parent;
  gboolean available;
} FakeMonitor;
typedef GObjectClass FakeMonitorClass;

enum { PROP_0, PROP_AVAILABLE, PROP_METERED, PROP_CONNECTIVITY };

static gboolean
fake_monitor_initable_init (GInitable *initable, GCancellable *cancellable, GError **error)
{
  return TRUE;
}

static void
fake_monitor_initable_iface (GInitableIface *iface)
{
  iface->init = fake_monitor_initable_init;
}

static void
fake_monitor_iface (GNetworkMonitorInterface *iface)
{
}

G_DEFINE_TYPE_WITH_CODE (FakeMonitor, fake_monitor, G_TYPE_OBJECT,
                         G_IMPLEMENT_INTERFACE (G_TYPE_INITABLE, fake_monitor_initable_iface)
                         G_IMPLEMENT_INTERFACE (G_TYPE_NETWORK_MONITOR, fake_monitor_iface))

static void
fake_monitor_get_property (GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
  gboolean available = g_atomic_int_get (&((FakeMonitor *) object)->available);

  if (id == PROP_AVAILABLE)
    g_value_set_boolean (value, available);
  else if (id == PROP_METERED)
    g_value_set_boolean (value, FALSE);
  else if (id == PROP_CONNECTIVITY)
    g_value_set_enum (value, available ? G_NETWORK_CONNECTIVITY_FULL : G_NETWORK_CONNECTIVITY_LOCAL);
}

static void
fake_monitor_class_init (FakeMonitorClass *class)
{
  class->get_property = fake_monitor_get_property;
  g_object_class_override_property (class, PROP_AVAILABLE, "network-available");
  g_object_class_override_property (class, PROP_METERED, "network-metered");
  g_object_class_override_property (class, PROP_CONNECTIVITY, "connectivity");
}

static void
fake_monitor_init (FakeMonitor *self)
{
}

static GNetworkMonitor *
fake_monitor_new (gboolean available)
{
  FakeMonitor *self = g_object_new (fake_monitor_get_type (), NULL);

  self->available = available;
  return G_NETWORK_MONITOR (self);
}

static void
fake_monitor_set (GNetworkMonitor *monitor, gboolean available)
{
  g_atomic_int_set (&((FakeMonitor *) monitor)->available, available);
  g_signal_emit_by_name (monitor, "network-changed", available);
}

/* the debug messages (the warm-up's "agent: warmed up"), as they come from its thread */
static GMutex debug_lock;
static GString *debugged;

static void
on_debug (const char *domain, GLogLevelFlags level, const char *message, gpointer data)
{
  g_mutex_lock (&debug_lock);
  g_string_append_printf (debugged, "%s\n", message);
  g_mutex_unlock (&debug_lock);
}

static gboolean
debugged_within (const char *what, guint ms)
{
  for (guint waited = 0;; waited += 20)
    {
      gboolean seen;

      g_mutex_lock (&debug_lock);
      seen = strstr (debugged->str, what) != NULL;
      g_mutex_unlock (&debug_lock);
      if (seen || waited >= ms)
        return seen;
      g_usleep (20 * 1000);
    }
}

static guint
models_asked (Server *s)
{
  guint n;

  g_mutex_lock (&s->lock);
  n = s->models;
  g_mutex_unlock (&s->lock);
  return n;
}

/* the network up: the warm-up asks for the model at once, and the first question takes it */
static void
test_warm_model (void)
{
  g_autoptr (GNetworkMonitor) monitor = fake_monitor_new (TRUE);
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote;
  g_autofree char *reply = NULL;

  g_string_truncate (debugged, 0);
  dictate_remote_set_network_monitor (monitor);
  remote = dictate_remote_new (address);
  dictate_remote_reset (remote, "You are a test.");
  dictate_remote_warm (remote);
  g_assert_true (debugged_within ("agent: warmed up", 10000));
  g_assert_cmpuint (models_asked (&s), ==, 1);
  reply = ask (remote, "Call him.");
  g_assert_cmpstr (reply, ==, "Who would you like to call?");
  g_assert_cmpuint (models_asked (&s), ==, 1);
  dictate_remote_free (remote);
  dictate_remote_set_network_monitor (NULL);
  server_stop (&s, thread);
}

/* the network down: nothing asked until it is back, then once */
static void
test_warm_offline (void)
{
  g_autoptr (GNetworkMonitor) monitor = fake_monitor_new (FALSE);
  Server s = { 0 };
  GThread *thread = server_start (&s, 0);
  g_autofree char *address = g_strdup_printf ("http://127.0.0.1:%u/v1", s.port);
  DictateRemote *remote;
  g_autofree char *reply = NULL;

  g_string_truncate (debugged, 0);
  dictate_remote_set_network_monitor (monitor);
  remote = dictate_remote_new (address);
  dictate_remote_reset (remote, "You are a test.");
  dictate_remote_warm (remote);
  g_usleep (500 * 1000);
  g_assert_cmpuint (models_asked (&s), ==, 0);
  fake_monitor_set (monitor, TRUE);
  g_assert_true (debugged_within ("agent: warmed up", 15000));
  g_assert_cmpuint (models_asked (&s), ==, 1);
  reply = ask (remote, "Call him.");
  g_assert_cmpstr (reply, ==, "Who would you like to call?");
  g_assert_cmpuint (models_asked (&s), ==, 1);
  dictate_remote_free (remote);
  dictate_remote_set_network_monitor (NULL);
  server_stop (&s, thread);
}

/* a server that takes the connection and never answers (Wi-Fi gone under it): nobody waits for the warm-up, neither
 * the one who starts it nor the one who frees the remote (a window's going joins the thread that does) */
static void
test_warm_silent (void)
{
  g_autoptr (GNetworkMonitor) monitor = fake_monitor_new (TRUE);
  g_autoptr (GError) error = NULL;
  g_autoptr (GSocket) socket = g_socket_new (G_SOCKET_FAMILY_IPV4, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_TCP,
                                             &error);
  g_autoptr (GInetAddress) loopback = g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
  g_autoptr (GSocketAddress) any = g_inet_socket_address_new (loopback, 0);
  g_autoptr (GSocketAddress) bound = NULL;
  g_autofree char *address = NULL;
  DictateRemote *remote;
  gint64 t0;

  g_assert_no_error (error);
  g_assert_true (g_socket_bind (socket, any, TRUE, &error));
  g_assert_true (g_socket_listen (socket, &error));
  bound = g_socket_get_local_address (socket, &error);
  g_assert_no_error (error);
  address = g_strdup_printf ("http://127.0.0.1:%u/v1", g_inet_socket_address_get_port (G_INET_SOCKET_ADDRESS (bound)));
  dictate_remote_set_network_monitor (monitor);
  remote = dictate_remote_new (address);
  t0 = g_get_monotonic_time ();
  dictate_remote_warm (remote);
  g_assert_cmpint (g_get_monotonic_time () - t0, <, G_TIME_SPAN_SECOND / 2);
  /* its request under way, unanswered */
  g_usleep (500 * 1000);
  t0 = g_get_monotonic_time ();
  dictate_remote_free (remote);
  g_assert_cmpint (g_get_monotonic_time () - t0, <, G_TIME_SPAN_SECOND / 2);
  dictate_remote_set_network_monitor (NULL);
  /* its thread, cancelled, ends by itself while the socket is still there */
  g_usleep (500 * 1000);
}

int
main (int argc, char **argv)
{
  g_setenv ("GIO_USE_PROXY_RESOLVER", "dummy", TRUE);
  g_test_init (&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
  debugged = g_string_new (NULL);
  g_log_set_handler (NULL, G_LOG_LEVEL_DEBUG, on_debug, NULL);
  g_test_add_func ("/remote/empty-twice", test_empty_twice);
  g_test_add_func ("/remote/empty-once", test_empty_once);
  g_test_add_func ("/remote/forget-unanswered", test_forget_unanswered);
  g_test_add_func ("/remote/forget-reply", test_forget_reply);
  g_test_add_func ("/remote/note", test_note);
  g_test_add_func ("/remote/claude", test_claude);
  g_test_add_func ("/remote/openai", test_openai);
  g_test_add_func ("/remote/config-file", test_config_file);
  g_test_add_func ("/remote/memory", test_memory);
  g_test_add_func ("/remote/warm-model", test_warm_model);
  g_test_add_func ("/remote/warm-offline", test_warm_offline);
  g_test_add_func ("/remote/warm-silent", test_warm_silent);
  return g_test_run ();
}
