/* VgTd: TDLib's JSON client on a thread of its own (vg-td.h). */
#include "vg-td.h"
#include "vg-config.h"

#include <dlfcn.h>
#include <gio/gio.h>
#include <stdlib.h>
#include <string.h>

/* the main thread spends at most this long on events at a time, then lets a frame through */
#define BUDGET_US 3000

typedef int (*CreateClientId) (void);
typedef void (*Send) (int client_id, const char *request);
typedef const char *(*Receive) (double timeout);
typedef const char *(*Execute) (const char *request);

typedef struct {
  VgTdReply reply;
  GWeakRef  owner;
  gboolean  has_owner;
  char     *shape;      /* a send's objects' types (request_shape), told in the journal if it fails */
} Pending;

struct _VgTd {
  GObject        parent;

  char          *path;
  void          *lib;
  CreateClientId create_client_id;
  Send           send;
  Receive        receive;
  Execute        execute;
  int            client;

  GThread       *thread;
  gint           stop;          /* atomic */
  gint           closed;        /* atomic: authorizationStateClosed came */
  GAsyncQueue   *queue;         /* VgEvent, for the main thread */
  gint           scheduled;     /* atomic: a dispatch is on its way */
  GMainContext  *context;

  VgTdHandler    handler, hook;
  gpointer       handler_data, hook_data;
  gint64         next_extra;
  GHashTable    *pending;       /* extra -> Pending */

  double         longest_ms;
  guint64        events;
};

G_DEFINE_FINAL_TYPE (VgTd, vg_td, G_TYPE_OBJECT)

static void
pending_free (gpointer data)
{
  Pending *p = data;

  g_weak_ref_clear (&p->owner);
  g_free (p->shape);
  g_free (p);
}

static void
vg_td_finalize (GObject *object)
{
  VgTd *self = VG_TD (object);
  VgEvent *event;

  vg_td_close (self);
  while ((event = g_async_queue_try_pop (self->queue)))
    vg_event_free (event);
  g_async_queue_unref (self->queue);
  g_hash_table_unref (self->pending);
  g_main_context_unref (self->context);
  g_free (self->path);
  /* the library stays loaded: TDLib's threads may still be winding down */
  G_OBJECT_CLASS (vg_td_parent_class)->finalize (object);
}

static void
vg_td_class_init (VgTdClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_td_finalize;
}

static void
vg_td_init (VgTd *self)
{
  self->queue = g_async_queue_new ();
  self->pending = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, pending_free);
  self->context = g_main_context_ref_thread_default ();
  self->next_extra = 1;
}

/* ---- the main thread: events in batches ---- */

static gboolean dispatch (gpointer data);

static void
deliver (VgTd *self, VgEvent *event)
{
  if (event->kind == VG_EVENT_ANSWER)
    {
      Pending *p = g_hash_table_lookup (self->pending, &event->extra);

      if (p)
        {
          g_autoptr (GObject) owner = p->has_owner ? g_weak_ref_get (&p->owner) : NULL;

          /* the error as TDLib words it and the request's types: what a report from the field needs, without the
           * message, its files' paths or its chat */
          if (p->shape && g_strcmp0 (event->type, "error") == 0)
            g_message ("[td] %s: error %d: %s", p->shape, event->error_code, event->text ? event->text : "");

          if (p->reply && (!p->has_owner || owner))
            p->reply (event, owner);
          g_hash_table_remove (self->pending, &event->extra);
        }
      return;
    }
  if (self->handler)
    self->handler (event, self->handler_data);
}

static gboolean
dispatch (gpointer data)
{
  VgTd *self = data;
  gint64 start = g_get_monotonic_time (), now;
  VgEvent *event;

  for (;;)
    {
      while ((event = g_async_queue_try_pop (self->queue)))
        {
          deliver (self, event);
          vg_event_free (event);
          self->events++;
          if ((now = g_get_monotonic_time ()) - start >= BUDGET_US)
            {
              self->longest_ms = MAX (self->longest_ms, (now - start) / 1000.0);
              return G_SOURCE_CONTINUE;
            }
        }
      /* empty: off, unless the thread put one in after the last look */
      g_atomic_int_set (&self->scheduled, 0);
      if (g_async_queue_length (self->queue) <= 0 || !g_atomic_int_compare_and_exchange (&self->scheduled, 0, 1))
        break;
    }
  self->longest_ms = MAX (self->longest_ms, (g_get_monotonic_time () - start) / 1000.0);
  g_object_unref (self);
  return G_SOURCE_REMOVE;
}

/* ---- TDLib's thread ---- */

/* VIBEGRAM_TD_TRACE: what came, by its kind only (and the sign-in's or the connection's state, or the request's number
 * of an answer): its fields hold messages, names and phone numbers */
static void
trace_in (VgEvent *event)
{
  const char *type = event->type ? event->type : "?";

  if (event->kind == VG_EVENT_AUTH)
    g_printerr ("td -> %s %s\n", type, event->auth ? event->auth : "?");
  else if (event->kind == VG_EVENT_CONNECTION)
    g_printerr ("td -> %s %s\n", type, event->text ? event->text : "?");
  else if (event->extra)
    g_printerr ("td -> %s #%" G_GINT64_FORMAT "\n", type, event->extra);
  else
    g_printerr ("td -> %s\n", type);
}

static gpointer
receive_thread (gpointer data)
{
  VgTd *self = data;
  g_autoptr (JsonParser) parser = json_parser_new_immutable ();

  while (!g_atomic_int_get (&self->stop))
    {
      const char *text = self->receive (1.0);
      g_autoptr (GError) error = NULL;
      JsonNode *root;
      VgEvent *event;

      if (!text)
        continue;
      if (!json_parser_load_from_data (parser, text, -1, &error) || !(root = json_parser_steal_root (parser)))
        {
          g_warning ("TDLib sent what is not JSON: %s", error ? error->message : "empty");
          continue;
        }
      event = vg_event_new_from_json (root);
      json_node_unref (root);
      if (g_getenv ("VIBEGRAM_TD_TRACE"))
        trace_in (event);
      if (self->hook)
        self->hook (event, self->hook_data);
      if (event->kind == VG_EVENT_AUTH && g_str_equal (event->auth, "authorizationStateClosed"))
        g_atomic_int_set (&self->closed, 1);
      g_async_queue_push (self->queue, event);
      if (g_atomic_int_compare_and_exchange (&self->scheduled, 0, 1))
        {
          GSource *source = g_idle_source_new ();

          /* below the frame clock's priority: frames first, events between them */
          g_source_set_priority (source, G_PRIORITY_DEFAULT_IDLE);
          g_source_set_callback (source, dispatch, g_object_ref (self), NULL);
          g_source_set_static_name (source, "[vibegram] TDLib events");
          g_source_attach (source, self->context);
          g_source_unref (source);
        }
    }
  return NULL;
}

/* ---- the client ---- */

static const char *
default_path (void)
{
  const char *env = g_getenv ("VIBEGRAM_TDJSON");

  return env && *env ? env : VG_TDJSON_PATH;
}

VgTd *
vg_td_new (const char *path, GError **error)
{
  g_autoptr (VgTd) self = g_object_new (VG_TYPE_TD, NULL);

  self->path = g_strdup (path ? path : default_path ());
  self->lib = dlopen (self->path, RTLD_NOW | RTLD_LOCAL);
  if (!self->lib)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s", dlerror ());
      return NULL;
    }
  self->create_client_id = (CreateClientId) dlsym (self->lib, "td_create_client_id");
  self->send = (Send) dlsym (self->lib, "td_send");
  self->receive = (Receive) dlsym (self->lib, "td_receive");
  self->execute = (Execute) dlsym (self->lib, "td_execute");
  if (!self->create_client_id || !self->send || !self->receive || !self->execute)
    {
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "%s is not TDLib's JSON library", self->path);
      return NULL;
    }
  /* TDLib's own log, to the standard error (the journal): fatal errors only. Its errors (1) may print what the server
   * sent, a message or a name with it, so only VIBEGRAM_TD_VERBOSITY asks for them */
  {
    g_autoptr (JsonObject) req = vg_req ("setLogVerbosityLevel");

    json_object_set_int_member (req, "new_verbosity_level", g_getenv ("VIBEGRAM_TD_VERBOSITY")
                                                              ? atoi (g_getenv ("VIBEGRAM_TD_VERBOSITY")) : 0);
    g_free (vg_td_execute (self, g_steal_pointer (&req)));
  }
  self->client = self->create_client_id ();
  return g_steal_pointer (&self);
}

void
vg_td_start (VgTd *self)
{
  if (self->thread)
    return;
  self->thread = g_thread_new ("vibegram-td", receive_thread, self);
  /* a first request: TDLib starts the client on its first request, and answers with the authorization state */
  vg_td_send (self, vg_req ("getOption"), NULL, NULL);
}

const char *
vg_td_get_path (VgTd *self)
{
  return self->path;
}

void
vg_td_set_handler (VgTd *self, VgTdHandler handler, gpointer data)
{
  self->handler = handler;
  self->handler_data = data;
}

void
vg_td_set_thread_hook (VgTd *self, VgTdHandler hook, gpointer data)
{
  self->hook = hook;
  self->hook_data = data;
}

/* an object's "@type" and those of the objects in it, by member, nothing else: sendMessage{input_message_content:
 * inputMessagePhoto{photo:inputPhoto{photo:inputFileLocal},caption:formattedText}} */
static void
shape_of (GString *s, JsonNode *node)
{
  if (JSON_NODE_HOLDS_ARRAY (node))
    {
      JsonArray *array = json_node_get_array (node);

      g_string_append_c (s, '[');
      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          if (i)
            g_string_append_c (s, ',');
          shape_of (s, json_array_get_element (array, i));
        }
      g_string_append_c (s, ']');
    }
  else if (JSON_NODE_HOLDS_OBJECT (node))
    {
      JsonObject *object = json_node_get_object (node);
      g_autoptr (GList) members = json_object_get_members (object);
      gboolean inner = FALSE;

      g_string_append (s, vg_json_type (object));
      for (GList *m = members; m; m = m->next)
        {
          JsonNode *child = json_object_get_member (object, m->data);

          if (!JSON_NODE_HOLDS_OBJECT (child) && !JSON_NODE_HOLDS_ARRAY (child))
            continue;
          if (JSON_NODE_HOLDS_ARRAY (child) && json_array_get_length (json_node_get_array (child)) == 0)
            continue;
          g_string_append_printf (s, "%s%s:", inner ? "," : "{", (const char *) m->data);
          shape_of (s, child);
          inner = TRUE;
        }
      if (inner)
        g_string_append_c (s, '}');
    }
}

/* the shape of a request that sends a message or a file, NULL for the others */
static char *
request_shape (JsonObject *req)
{
  static const char *const sends[] = { "sendMessage", "sendMessageAlbum", "resendMessages", "forwardMessages",
                                       "editMessageText", "setProfilePhoto", NULL };
  GString *s;

  if (!g_strv_contains (sends, vg_json_type (req)))
    return NULL;
  s = g_string_new (NULL);
  {
    g_autoptr (JsonNode) node = json_node_init_object (json_node_alloc (), req);

    shape_of (s, node);
  }
  if (s->len > 600)
    g_string_truncate (s, 600);
  return g_string_free (s, FALSE);
}

void
vg_td_send (VgTd *self, JsonObject *request, VgTdReply reply, gpointer owner)
{
  g_autoptr (JsonObject) req = request;
  g_autofree char *text = NULL;
  g_autofree char *shape = request_shape (req);
  gint64 extra = self->next_extra++;

  if (reply || owner || shape)
    {
      Pending *p = g_new0 (Pending, 1);

      p->shape = g_steal_pointer (&shape);
      p->reply = reply;
      p->has_owner = owner != NULL;
      g_weak_ref_init (&p->owner, owner);
      g_hash_table_insert (self->pending, g_memdup2 (&extra, sizeof extra), p);
    }
  /* getOption without a name: the first request only wakes TDLib up */
  if (g_str_equal (vg_json_type (req), "getOption") && !json_object_has_member (req, "name"))
    json_object_set_string_member (req, "name", "version");
  json_object_set_int_member (req, "@extra", extra);
  text = vg_req_to_string (req);
  /* the request's kind and number only: its fields hold the API key, a phone number, a message's text */
  if (g_getenv ("VIBEGRAM_TD_TRACE"))
    g_printerr ("td <- %s #%" G_GINT64_FORMAT "\n", vg_json_type (req), extra);
  self->send (self->client, text);
}

char *
vg_td_execute (VgTd *self, JsonObject *request)
{
  g_autoptr (JsonObject) req = request;
  g_autofree char *text = vg_req_to_string (req);
  const char *answer = self->execute (text);

  return g_strdup (answer ? answer : "");
}

void
vg_td_close (VgTd *self)
{
  if (!self->thread)
    return;
  if (!g_atomic_int_get (&self->closed))
    {
      gint64 until = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;

      vg_td_send (self, vg_req ("close"), NULL, NULL);
      while (!g_atomic_int_get (&self->closed) && g_get_monotonic_time () < until)
        g_usleep (20000);
    }
  g_atomic_int_set (&self->stop, 1);
  g_thread_join (self->thread);
  self->thread = NULL;
}

void
vg_td_restart (VgTd *self)
{
  g_hash_table_remove_all (self->pending);
  g_atomic_int_set (&self->closed, 0);
  self->client = self->create_client_id ();
  vg_td_send (self, vg_req ("getOption"), NULL, NULL);
}

void
vg_td_get_stats (VgTd *self, double *longest_ms, guint64 *events)
{
  if (longest_ms)
    *longest_ms = self->longest_ms;
  if (events)
    *events = self->events;
  self->longest_ms = 0;
}
