/* The connection to the car (obd-session.h) */
#include "obd-session.h"

#include "obd-dtc.h"
#include "obd-elm.h"

#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define HISTORY   2400     /* values kept a sensor: four minutes at ten a second */
#define VE        0.85     /* an engine's volumetric efficiency, for working out the air without a MAF sensor */

typedef struct {
  double  value;
  char   *text;
  double  t;
  float  *ht, *hv;         /* the ring of recent values */
  int     start, count;
} Value;

typedef struct {
  guint32 id;
  guint8  set[32];         /* service 01 PIDs */
} Ecu;

typedef struct {
  char    cmd[24];
  guint8  pids[6];
  int     n;
  gboolean voltage;        /* AT RV */
} Request;

struct _ObdSession {
  GObject        parent;
  ObdState       state;
  char          *status;
  ObdConnection  conn;
  GCancellable  *cancel;          /* this connection's */
  ObdElm        *elm;
  char          *adapter;
  ObdProto       proto;
  GArray        *ecus;            /* Ecu */
  guint8         any[32];
  guint8         dead[32];        /* PIDs claimed but never answered */
  guint8         misses[256];
  GHashTable    *watch;           /* id → count */
  GHashTable    *values;          /* id → Value */
  gint64         t0;
  guint          gen;             /* this connection's number: replies to an older one are dropped */
  /* setting up */
  GPtrArray     *steps;
  guint          step;
  int            timeouts;
  guint8         base;
  /* reading */
  GArray        *round;           /* Request */
  gboolean       round_dirty, busy;
  guint          pos, poll_timer;
  double         rate_times[32];
  guint          rate_n;
  /* the car */
  ObdCarSpec     car;
  gboolean       trip_always;
  ObdTrip        trip;
  double         accel_t, accel_v, accel;
};

G_DEFINE_FINAL_TYPE (ObdSession, obd_session, G_TYPE_OBJECT)

enum { SIGNAL_STATE, SIGNAL_VALUES, SIGNAL_TRAFFIC, N_SIGNALS };
static guint signals[N_SIGNALS];

static void poll_next (ObdSession *self);
static gboolean poll_tick (gpointer data);

static void
value_free (Value *v)
{
  g_free (v->text);
  g_free (v->ht);
  g_free (v->hv);
  g_free (v);
}

static void
conn_clear (ObdConnection *c)
{
  g_free (c->link.address);
  g_free (c->link.name);
  g_free (c->init);
  memset (c, 0, sizeof *c);
}

static void teardown (ObdSession *self);

static void
obd_session_dispose (GObject *object)
{
  teardown (OBD_SESSION (object));
  G_OBJECT_CLASS (obd_session_parent_class)->dispose (object);
}

static void
obd_session_finalize (GObject *object)
{
  ObdSession *self = OBD_SESSION (object);

  g_free (self->status);
  g_free (self->adapter);
  conn_clear (&self->conn);
  g_array_unref (self->ecus);
  g_array_unref (self->round);
  g_hash_table_unref (self->watch);
  g_hash_table_unref (self->values);
  g_clear_pointer (&self->steps, g_ptr_array_unref);
  G_OBJECT_CLASS (obd_session_parent_class)->finalize (object);
}

static void
obd_session_class_init (ObdSessionClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = obd_session_dispose;
  G_OBJECT_CLASS (klass)->finalize = obd_session_finalize;
  signals[SIGNAL_STATE] = g_signal_new ("state-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_VALUES] = g_signal_new ("values-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                         NULL, NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_TRAFFIC] = g_signal_new ("traffic", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                          NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_STRING);
}

static void
obd_session_init (ObdSession *self)
{
  self->ecus = g_array_new (FALSE, TRUE, sizeof (Ecu));
  self->round = g_array_new (FALSE, TRUE, sizeof (Request));
  self->watch = g_hash_table_new (NULL, NULL);
  self->values = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) value_free);
  self->status = g_strdup ("");
  self->car = (ObdCarSpec) { OBD_FUEL_GASOLINE, 1.6, 0 };
  self->t0 = g_get_monotonic_time ();
}

ObdSession *
obd_session_new (void)
{
  return g_object_new (OBD_TYPE_SESSION, NULL);
}

static void
set_state (ObdSession *self, ObdState state, const char *status)
{
  if (status) {
    g_free (self->status);
    self->status = g_strdup (status);
  }
  self->state = state;
  g_signal_emit (self, signals[SIGNAL_STATE], 0);
}

ObdState obd_session_get_state (ObdSession *self) { return self->state; }
const char *obd_session_get_status (ObdSession *self) { return self->status; }
const char *obd_session_get_adapter (ObdSession *self) { return self->adapter; }
ObdProto obd_session_get_protocol (ObdSession *self) { return self->proto; }
const ObdTrip *obd_session_get_trip (ObdSession *self) { return &self->trip; }

gboolean
obd_session_is_demo (ObdSession *self)
{
  return self->state != OBD_STATE_DISCONNECTED && self->conn.link.kind == OBD_LINK_DEMO;
}

const guint32 *
obd_session_get_ecus (ObdSession *self, int *n)
{
  static guint32 ids[16];
  *n = MIN ((int) self->ecus->len, 16);
  for (int i = 0; i < *n; i++)
    ids[i] = g_array_index (self->ecus, Ecu, i).id;
  return ids;
}

void
obd_session_set_car (ObdSession *self, const ObdCarSpec *car)
{
  self->car = *car;
}

void
obd_session_set_trip_always (ObdSession *self, gboolean always)
{
  self->trip_always = always;
  self->round_dirty = TRUE;
}

double
obd_session_now (ObdSession *self)
{
  return (g_get_monotonic_time () - self->t0) / 1e6;
}

void
obd_session_reset_trip (ObdSession *self)
{
  obd_trip_reset (&self->trip, g_get_real_time () / G_USEC_PER_SEC);
}

/* ---- values ---- */

static Value *
value_get (ObdSession *self, guint32 id)
{
  return g_hash_table_lookup (self->values, GUINT_TO_POINTER (id));
}

static void
store (ObdSession *self, guint32 id, double v, char *text)
{
  Value *val = value_get (self, id);
  double t = obd_session_now (self);

  if (!val) {
    val = g_new0 (Value, 1);
    g_hash_table_insert (self->values, GUINT_TO_POINTER (id), val);
  }
  val->value = v;
  g_free (val->text);
  val->text = text;
  val->t = t;
  if (isfinite (v)) {
    if (!val->ht) {
      val->ht = g_new (float, HISTORY);
      val->hv = g_new (float, HISTORY);
    }
    int at = (val->start + val->count) % HISTORY;
    val->ht[at] = t;
    val->hv[at] = v;
    if (val->count < HISTORY)
      val->count++;
    else
      val->start = (val->start + 1) % HISTORY;
  }
}

double
obd_session_value (ObdSession *self, guint32 id)
{
  Value *v = value_get (self, id);
  return v ? v->value : NAN;
}

char *
obd_session_text (ObdSession *self, guint32 id)
{
  Value *v = value_get (self, id);
  return v && v->text ? g_strdup (v->text) : NULL;
}

int
obd_session_history (ObdSession *self, guint32 id, const float **times, const float **values, int *start, int *size)
{
  Value *v = value_get (self, id);

  if (!v || !v->ht)
    return 0;
  *times = v->ht;
  *values = v->hv;
  *start = v->start;
  *size = HISTORY;
  return v->count;
}

/* a recent value: NaN when older than `age` s */
static double
fresh (ObdSession *self, guint32 id, double age)
{
  Value *v = value_get (self, id);
  return v && obd_session_now (self) - v->t <= age ? v->value : NAN;
}

double
obd_session_rate (ObdSession *self)
{
  guint n = MIN (self->rate_n, G_N_ELEMENTS (self->rate_times));
  double now = obd_session_now (self), oldest = now;
  guint count = 0;

  for (guint i = 0; i < n; i++)
    if (now - self->rate_times[i] <= 5) {
      count++;
      oldest = MIN (oldest, self->rate_times[i]);
    }
  return count > 1 && now > oldest ? count / (now - oldest) : 0;
}

/* ---- what the car has ---- */

gboolean
obd_session_supports (ObdSession *self, guint8 pid)
{
  return OBD_SET_HAS (self->any, pid) && !OBD_SET_HAS (self->dead, pid);
}

/* the fuel burnt, by the best way this car allows */
static gboolean
can_rate (ObdSession *self)
{
  if (self->car.fuel == OBD_FUEL_ELECTRIC)
    return FALSE;
  if (obd_session_supports (self, 0x5e))
    return TRUE;
  if (self->car.fuel == OBD_FUEL_DIESEL)
    return obd_session_supports (self, 0x10) && obd_session_supports (self, 0x44);
  return obd_session_supports (self, 0x10)
         || (obd_session_supports (self, 0x0b) && obd_session_supports (self, 0x0f)
             && obd_session_supports (self, 0x0c));
}

static gboolean
app_available (ObdSession *self, int n)
{
  gboolean speed = obd_session_supports (self, 0x0d);

  switch (n) {
  case OBD_APP_VOLTAGE: return TRUE;
  case OBD_APP_FUEL_RATE: return can_rate (self);
  case OBD_APP_CONSUMPTION: case OBD_APP_AVG_CONSUMPTION: case OBD_APP_FUEL_USED: case OBD_APP_FUEL_COST:
    return speed && can_rate (self);
  case OBD_APP_DISTANCE: case OBD_APP_TRIP_TIME: case OBD_APP_AVG_SPEED: case OBD_APP_ACCELERATION:
    return speed;
  case OBD_APP_POWER:
    return obd_session_supports (self, 0x0c) && obd_session_supports (self, 0x62) && obd_session_supports (self, 0x63);
  default:
    return FALSE;
  }
}

GPtrArray *
obd_session_sensors (ObdSession *self)
{
  GPtrArray *out = g_ptr_array_new ();
  guint n;
  const ObdSensor *all = obd_sensors (&n);

  if (self->state != OBD_STATE_CONNECTED)
    return out;
  for (guint i = 0; i < n; i++) {
    guint32 id = all[i].id;
    if (OBD_SENSOR_MODE (id) == 0x01 && !obd_pid_is_support (OBD_SENSOR_PID (id))
        && obd_session_supports (self, OBD_SENSOR_PID (id)))
      g_ptr_array_add (out, (gpointer) &all[i]);
    else if (OBD_SENSOR_MODE (id) == OBD_MODE_APP && app_available (self, OBD_SENSOR_PID (id)))
      g_ptr_array_add (out, (gpointer) &all[i]);
  }
  return out;
}

/* ---- the adapter ---- */

typedef void (*ReplyFunc) (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error,
                           gpointer data);

typedef struct {
  ObdSession *self;
  guint       gen;
  char       *cmd;
  ReplyFunc   func;
  gpointer    data;
  GCancellable *cancel;
} Ask;

static void job_reply (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error,
                       gpointer data);

static void
asked (GObject *source, GAsyncResult *result, gpointer user_data)
{
  Ask *a = user_data;
  g_autoptr (GError) error = NULL;
  g_autofree char *text = obd_elm_send_finish (OBD_ELM (source), result, &error);
  g_autoptr (ObdReply) reply = NULL;

  if (text)
    reply = obd_reply_parse (text, a->self->proto, TRUE, a->cmd);
  /* a reply to a connection before this one is only for a one-off read, which has to end */
  if (a->gen == a->self->gen || a->func == job_reply)
    a->func (a->self, a->cmd, text, reply, error, a->data);
  g_object_unref (a->self);
  g_clear_object (&a->cancel);
  g_free (a->cmd);
  g_free (a);
}

static gboolean
ask_failed (gpointer user_data)
{
  Ask *a = user_data;
  g_autoptr (GError) error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, _("Not connected"));

  a->func (a->self, a->cmd, NULL, NULL, error, a->data);
  g_object_unref (a->self);
  g_clear_object (&a->cancel);
  g_free (a->cmd);
  g_free (a);
  return G_SOURCE_REMOVE;
}

static guint
timeout_for (ObdSession *self, guint ms)
{
  return self->conn.mode == OBD_ADAPTER_COMPATIBLE ? ms * 2 : ms;
}

static void
ask (ObdSession *self, const char *cmd, guint timeout, GCancellable *cancellable, ReplyFunc func, gpointer data)
{
  Ask *a = g_new0 (Ask, 1);

  a->self = g_object_ref (self);
  a->gen = self->gen;
  a->cmd = g_strdup (cmd);
  a->func = func;
  a->data = data;
  a->cancel = cancellable ? g_object_ref (cancellable) : NULL;
  if (!self->elm || !obd_elm_is_open (self->elm)) {
    g_idle_add (ask_failed, a);
    return;
  }
  obd_elm_send (self->elm, cmd, timeout_for (self, timeout), cancellable, asked, a);
}

static void
on_traffic (ObdElm *elm, gboolean sent, const char *text, ObdSession *self)
{
  g_signal_emit (self, signals[SIGNAL_TRAFFIC], 0, sent, text);
}

static void
teardown (ObdSession *self)
{
  g_clear_handle_id (&self->poll_timer, g_source_remove);
  if (self->cancel) {
    g_cancellable_cancel (self->cancel);
    g_clear_object (&self->cancel);
  }
  if (self->elm) {
    g_signal_handlers_disconnect_by_data (self->elm, self);
    obd_elm_close (self->elm);
    g_clear_object (&self->elm);
  }
  self->busy = FALSE;
}

static void
fail (ObdSession *self, const char *why)
{
  teardown (self);
  set_state (self, OBD_STATE_DISCONNECTED, why);
}

void
obd_session_disconnect (ObdSession *self)
{
  if (self->state == OBD_STATE_DISCONNECTED && !self->elm && !self->cancel)
    return;
  teardown (self);
  set_state (self, OBD_STATE_DISCONNECTED, "");
}

static void
on_closed (ObdElm *elm, GError *reason, ObdSession *self)
{
  if (self->state != OBD_STATE_DISCONNECTED)
    fail (self, _("The connection to the adapter was lost"));
}

/* ---- connecting ---- */

static void run_step (ObdSession *self);
static void find_car (ObdSession *self);

static char *
last_line (const char *text)
{
  g_auto (GStrv) lines = g_strsplit_set (text ? text : "", "\r\n", -1);
  for (int i = g_strv_length (lines) - 1; i >= 0; i--) {
    char *l = g_strstrip (lines[i]);
    if (*l)
      return g_strdup (l);
  }
  return NULL;
}

static void
store_voltage (ObdSession *self, const char *text)
{
  g_autofree char *l = last_line (text);
  char *end = NULL;
  double v;

  if (!l)
    return;
  v = g_ascii_strtod (l, &end);
  if (end != l && (*end == 'V' || *end == 'v' || !*end) && v > 0 && v < 40)
    store (self, OBD_APP_ID (OBD_APP_VOLTAGE), v, NULL);
}

static void
step_done (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error, gpointer data)
{
  if (self->state != OBD_STATE_ADAPTER)
    return;
  if (error) {
    if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT) && ++self->timeouts < 3) {
      /* the reset again, or on to the next */
      if (strcmp (cmd, "ATZ"))
        self->step++;
      run_step (self);
      return;
    }
    fail (self, _("The adapter does not answer"));
    return;
  }
  self->timeouts = 0;
  if (!strcmp (cmd, "ATZ") || !strcmp (cmd, "ATI")) {
    g_autofree char *l = last_line (text);
    gboolean named = l && (g_str_has_prefix (l, "ELM") || g_str_has_prefix (l, "STN") || g_str_has_prefix (l, "OBD"));
    if (l && (named || !self->adapter) && strcmp (l, "?") && strcmp (l, "OK")) {
      g_free (self->adapter);
      self->adapter = g_steal_pointer (&l);
    }
  } else if (!strcmp (cmd, "ATRV")) {
    store_voltage (self, text);
  }
  self->step++;
  run_step (self);
}

static void
run_step (ObdSession *self)
{
  const char *cmd;

  if (self->step >= self->steps->len) {
    find_car (self);
    return;
  }
  cmd = self->steps->pdata[self->step];
  if (!strcmp (cmd, "ATZ"))
    set_state (self, OBD_STATE_ADAPTER, _("Resetting the adapter"));
  else if (self->step == 1)
    set_state (self, OBD_STATE_ADAPTER, _("Setting the adapter up"));
  ask (self, cmd, !strcmp (cmd, "ATZ") ? 4000 : 2000, self->cancel, step_done, NULL);
}

static void
on_link (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (ObdSession) self = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GIOStream) stream = obd_link_open_finish (result, &error);
  ObdAdapterMode mode = self->conn.mode;

  if (!stream) {
    if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
      g_autofree char *why = g_strdup_printf (_("Could not connect to the adapter: %s"), error->message);
      fail (self, why);
    }
    return;
  }
  self->elm = obd_elm_new (stream);
  g_signal_connect (self->elm, "closed", G_CALLBACK (on_closed), self);
  g_signal_connect (self->elm, "traffic", G_CALLBACK (on_traffic), self);

  g_clear_pointer (&self->steps, g_ptr_array_unref);
  self->steps = g_ptr_array_new_with_free_func (g_free);
  self->step = 0;
  self->timeouts = 0;
  g_ptr_array_add (self->steps, g_strdup ("ATZ"));
  g_ptr_array_add (self->steps, g_strdup ("ATE0"));
  g_ptr_array_add (self->steps, g_strdup ("ATL0"));
  g_ptr_array_add (self->steps, g_strdup (mode == OBD_ADAPTER_FAST ? "ATS0" : "ATS1"));
  g_ptr_array_add (self->steps, g_strdup ("ATH1"));
  if (mode == OBD_ADAPTER_COMPATIBLE) {
    g_ptr_array_add (self->steps, g_strdup ("ATAT0"));
    g_ptr_array_add (self->steps, g_strdup ("ATSTFF"));
  } else {
    g_ptr_array_add (self->steps, g_strdup (mode == OBD_ADAPTER_FAST ? "ATAT2" : "ATAT1"));
  }
  g_ptr_array_add (self->steps, g_strdup_printf ("ATSP%X", self->conn.protocol));
  g_ptr_array_add (self->steps, g_strdup ("ATI"));
  g_ptr_array_add (self->steps, g_strdup ("ATRV"));
  if (self->conn.init) {
    g_auto (GStrv) more = g_strsplit_set (self->conn.init, ";\n", -1);
    for (int i = 0; more[i]; i++) {
      char *c = g_strstrip (more[i]);
      if (*c)
        g_ptr_array_add (self->steps, g_ascii_strup (c, -1));
    }
  }
  run_step (self);
}

void
obd_session_connect (ObdSession *self, const ObdConnection *connection)
{
  obd_session_disconnect (self);
  self->gen++;
  conn_clear (&self->conn);
  self->conn = *connection;
  self->conn.link.address = g_strdup (connection->link.address);
  self->conn.link.name = g_strdup (connection->link.name);
  self->conn.init = g_strdup (connection->init);
  g_clear_pointer (&self->adapter, g_free);
  self->proto = connection->protocol;
  g_array_set_size (self->ecus, 0);
  memset (self->any, 0, sizeof self->any);
  memset (self->dead, 0, sizeof self->dead);
  memset (self->misses, 0, sizeof self->misses);
  g_hash_table_remove_all (self->values);
  self->round_dirty = TRUE;
  self->pos = 0;
  self->rate_n = 0;
  self->t0 = g_get_monotonic_time ();
  self->accel_t = -1;
  self->accel = NAN;
  self->cancel = g_cancellable_new ();
  set_state (self, OBD_STATE_LINK, _("Connecting to the adapter"));
  obd_link_open (&self->conn.link, self->cancel, on_link, g_object_ref (self));
}

static Ecu *
ecu_get (ObdSession *self, guint32 id)
{
  Ecu e = { .id = id };
  guint i;

  for (i = 0; i < self->ecus->len; i++) {
    Ecu *have = &g_array_index (self->ecus, Ecu, i);
    if (have->id == id)
      return have;
    if (have->id > id)
      break;
  }
  g_array_insert_val (self->ecus, i, e);
  return &g_array_index (self->ecus, Ecu, i);
}

/* the support bits of a reply to 01 00, 01 20 ...: into each ECU's set; TRUE when any says the next range has some */
static gboolean
take_support (ObdSession *self, ObdReply *reply, guint8 base)
{
  gboolean more = FALSE;

  for (guint i = 0; reply && i < reply->messages->len; i++) {
    ObdMessage *m = reply->messages->pdata[i];
    if (m->len < 6 || m->data[0] != 0x41 || m->data[1] != base)
      continue;
    Ecu *e = ecu_get (self, m->ecu);
    obd_support_bits (base, m->data + 2, 4, e->set);
    obd_support_bits (base, m->data + 2, 4, self->any);
    more |= base < 0xe0 && OBD_SET_HAS (e->set, base + 0x20);
  }
  return more;
}

static void connected (ObdSession *self);

static void
support_done (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error, gpointer data)
{
  if (self->state != OBD_STATE_ECU)
    return;
  if (!error && take_support (self, reply, self->base)) {
    self->base += 0x20;
    g_autofree char *next = g_strdup_printf ("01%02X", self->base);
    ask (self, next, 3000, self->cancel, support_done, NULL);
    return;
  }
  connected (self);
}

static void
dpn_done (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error, gpointer data)
{
  g_autofree char *l = last_line (text);
  int p = l ? obd_proto_from_dpn (l) : -1;

  if (self->state != OBD_STATE_ECU)
    return;
  if (p > 0)
    self->proto = p;
  else if (self->ecus->len) {
    /* no answer: the headers tell */
    guint32 id = g_array_index (self->ecus, Ecu, 0).id;
    self->proto = id > 0xfff ? OBD_PROTO_CAN_29_500 : id >= 0x700 ? OBD_PROTO_CAN_11_500 : OBD_PROTO_ISO9141;
  }
  if (self->ecus->len && self->base == 0 && OBD_SET_HAS (self->any, 0x20)) {
    self->base = 0x20;
    ask (self, "0120", 3000, self->cancel, support_done, NULL);
    return;
  }
  connected (self);
}

static void
first_done (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error, gpointer data)
{
  if (self->state != OBD_STATE_ECU)
    return;
  self->base = 0;
  if (!error)
    take_support (self, reply, 0x00);
  if (!self->ecus->len) {
    const char *word = reply && reply->error ? reply->error : NULL;
    g_autofree char *why = NULL;
    if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
      why = g_strdup_printf (_("The adapter does not answer: %s"), error->message);
    else
      why = word ? g_strdup_printf (_("The car does not answer (%s). Is the ignition on?"), word)
                 : g_strdup (_("The car does not answer. Is the ignition on?"));
    fail (self, why);
    return;
  }
  ask (self, "ATDPN", 2000, self->cancel, dpn_done, NULL);
}

static void
find_car (ObdSession *self)
{
  set_state (self, OBD_STATE_ECU, _("Connecting to the car"));
  /* searching the buses takes a while on the older ones */
  ask (self, "0100", 25000, self->cancel, first_done, NULL);
}

static void
connected (ObdSession *self)
{
  obd_session_reset_trip (self);
  self->round_dirty = TRUE;
  set_state (self, OBD_STATE_CONNECTED, "");
  poll_next (self);
}

/* ---- reading the sensors ---- */

void
obd_session_watch (ObdSession *self, guint32 id)
{
  guint n = GPOINTER_TO_UINT (g_hash_table_lookup (self->watch, GUINT_TO_POINTER (id)));
  g_hash_table_insert (self->watch, GUINT_TO_POINTER (id), GUINT_TO_POINTER (n + 1));
  if (n == 0) {
    self->round_dirty = TRUE;
    poll_next (self);
  }
}

void
obd_session_unwatch (ObdSession *self, guint32 id)
{
  guint n = GPOINTER_TO_UINT (g_hash_table_lookup (self->watch, GUINT_TO_POINTER (id)));
  if (n <= 1) {
    g_hash_table_remove (self->watch, GUINT_TO_POINTER (id));
    self->round_dirty = TRUE;
  } else {
    g_hash_table_insert (self->watch, GUINT_TO_POINTER (id), GUINT_TO_POINTER (n - 1));
  }
}

static void
need (ObdSession *self, guint8 set[32], guint8 pid)
{
  if (obd_session_supports (self, pid))
    OBD_SET_ADD (set, pid);
}

static void
need_rate (ObdSession *self, guint8 set[32])
{
  if (obd_session_supports (self, 0x5e)) {
    need (self, set, 0x5e);
  } else {
    need (self, set, 0x10);
    need (self, set, 0x44);
    if (!obd_session_supports (self, 0x10)) {
      need (self, set, 0x0b);
      need (self, set, 0x0f);
      need (self, set, 0x0c);
    }
  }
}

/* how many ECUs have any of `pids`: the adapter can stop waiting when that many have answered */
static int
answering (ObdSession *self, const guint8 *pids, int n)
{
  int count = 0;
  for (guint i = 0; i < self->ecus->len; i++) {
    Ecu *e = &g_array_index (self->ecus, Ecu, i);
    for (int k = 0; k < n; k++)
      if (OBD_SET_HAS (e->set, pids[k])) {
        count++;
        break;
      }
  }
  return count;
}

static void
build_round (ObdSession *self)
{
  guint8 set[32] = { 0 };
  gboolean voltage = FALSE, trip = self->trip_always;
  GHashTableIter it;
  gpointer key;
  gboolean many = self->conn.mode == OBD_ADAPTER_FAST && obd_proto_is_can (self->proto);
  Request r = { 0 };

  g_array_set_size (self->round, 0);
  self->pos = 0;
  self->round_dirty = FALSE;
  g_hash_table_iter_init (&it, self->watch);
  while (g_hash_table_iter_next (&it, &key, NULL)) {
    guint32 id = GPOINTER_TO_UINT (key);
    if (OBD_SENSOR_MODE (id) == 0x01) {
      need (self, set, OBD_SENSOR_PID (id));
      continue;
    }
    switch (OBD_SENSOR_PID (id)) {
    case OBD_APP_VOLTAGE: voltage = TRUE; break;
    case OBD_APP_FUEL_RATE: need_rate (self, set); break;
    case OBD_APP_POWER: need (self, set, 0x0c); need (self, set, 0x62); need (self, set, 0x63); break;
    case OBD_APP_ACCELERATION: need (self, set, 0x0d); break;
    default: trip = TRUE; break;
    }
  }
  if (trip) {
    need (self, set, 0x0d);
    need_rate (self, set);
  }
  for (int pid = 1; pid < 256; pid++) {
    if (!OBD_SET_HAS (set, pid) || obd_pid_is_support (pid))
      continue;
    gboolean fits = many && obd_pid_length (pid) > 0;
    if (r.n && (!fits || r.n == 6)) {
      g_array_append_val (self->round, r);
      r = (Request) { 0 };
    }
    r.pids[r.n++] = pid;
    if (!fits) {
      g_array_append_val (self->round, r);
      r = (Request) { 0 };
    }
  }
  if (r.n)
    g_array_append_val (self->round, r);
  for (guint i = 0; i < self->round->len; i++) {
    Request *q = &g_array_index (self->round, Request, i);
    GString *c = g_string_new ("01");
    for (int k = 0; k < q->n; k++)
      g_string_append_printf (c, "%02X", q->pids[k]);
    if (self->conn.mode == OBD_ADAPTER_FAST && obd_proto_is_can (self->proto)) {
      int count = answering (self, q->pids, q->n);
      if (count > 0 && count < 10)
        g_string_append_printf (c, "%d", count);
    }
    g_strlcpy (q->cmd, c->str, sizeof q->cmd);
    g_string_free (c, TRUE);
  }
  if (voltage) {
    Request v = { .voltage = TRUE };
    g_strlcpy (v.cmd, "ATRV", sizeof v.cmd);
    g_array_append_val (self->round, v);
  }
}

/* the app's own sensors, from what came */
static void
work_out (ObdSession *self, gboolean speed_came)
{
  double rate = NAN, speed = fresh (self, OBD_SENSOR_ID (1, 0x0d, 0), 5);
  ObdFuel fuel = self->car.fuel;

  if (fuel != OBD_FUEL_ELECTRIC) {
    double maf = fresh (self, OBD_SENSOR_ID (1, 0x10, 0), 5), lambda = fresh (self, OBD_SENSOR_ID (1, 0x44, 0), 5);
    if (obd_session_supports (self, 0x5e)) {
      rate = fresh (self, OBD_SENSOR_ID (1, 0x5e, 0), 5);
    } else {
      if (!isfinite (maf) && !obd_session_supports (self, 0x10)) {
        double map = fresh (self, OBD_SENSOR_ID (1, 0x0b, 0), 5), iat = fresh (self, OBD_SENSOR_ID (1, 0x0f, 0), 5);
        double rpm = fresh (self, OBD_SENSOR_ID (1, 0x0c, 0), 5);
        /* the air the engine takes in, by its speed, its size and the manifold's pressure and temperature */
        maf = rpm / 120 * self->car.displacement * VE * map / (0.28705 * (iat + 273.15));
      }
      if (!isfinite (lambda) || lambda <= 0)
        lambda = fuel == OBD_FUEL_DIESEL ? NAN : 1;
      if (isfinite (maf) && obd_fuel_afr (fuel) > 0)
        rate = maf / (obd_fuel_afr (fuel) * lambda) * 3600 / obd_fuel_density (fuel);
    }
    if (isfinite (rate))
      store (self, OBD_APP_ID (OBD_APP_FUEL_RATE), rate, NULL);
  }
  if (!speed_came)
    return;
  double t = obd_session_now (self);
  if (isfinite (speed)) {
    if (self->accel_t >= 0 && t - self->accel_t > 0.05 && t - self->accel_t < 3) {
      double a = (speed - self->accel_v) / 3.6 / (t - self->accel_t);
      self->accel = isfinite (self->accel) ? 0.6 * a + 0.4 * self->accel : a;
      store (self, OBD_APP_ID (OBD_APP_ACCELERATION), self->accel, NULL);
    }
    self->accel_t = t;
    self->accel_v = speed;
    if (isfinite (rate)) {
      if (speed >= 3)
        store (self, OBD_APP_ID (OBD_APP_CONSUMPTION), rate / speed * 100, NULL);
      else
        store (self, OBD_APP_ID (OBD_APP_CONSUMPTION), NAN, NULL);
    }
  }
  obd_trip_feed (&self->trip, t, speed, fresh (self, OBD_APP_ID (OBD_APP_FUEL_RATE), 5));
  store (self, OBD_APP_ID (OBD_APP_DISTANCE), self->trip.distance, NULL);
  store (self, OBD_APP_ID (OBD_APP_TRIP_TIME), self->trip.seconds, NULL);
  store (self, OBD_APP_ID (OBD_APP_AVG_SPEED), obd_trip_avg_speed (&self->trip), NULL);
  if (can_rate (self)) {
    store (self, OBD_APP_ID (OBD_APP_FUEL_USED), self->trip.fuel, NULL);
    store (self, OBD_APP_ID (OBD_APP_AVG_CONSUMPTION), obd_trip_avg_consumption (&self->trip), NULL);
    store (self, OBD_APP_ID (OBD_APP_FUEL_COST), self->trip.fuel * self->car.fuel_price, NULL);
  }
}

static void
take_pid (ObdSession *self, guint8 pid, const guint8 *d, int n)
{
  const ObdSensor *list[8];
  int count = obd_sensors_for_pid (pid, list, G_N_ELEMENTS (list));

  for (int i = 0; i < count; i++) {
    if (list[i]->quantity == OBD_Q_TEXT)
      store (self, list[i]->id, NAN, obd_sensor_text (list[i], d, n));
    else
      store (self, list[i]->id, obd_sensor_decode (list[i], d, n), NULL);
  }
  self->misses[pid] = 0;
}

/* one ECU's message to a request of several PIDs: each PID and its bytes, one after another */
static void
take_message (ObdSession *self, const ObdMessage *m, const Request *q, guint8 got[32])
{
  gsize i = 1;

  while (i < m->len) {
    guint8 pid = m->data[i];
    int len = obd_pid_length (pid);
    gboolean asked = FALSE;
    for (int k = 0; k < q->n; k++)
      asked |= q->pids[k] == pid;
    if (!asked)
      break;
    if (q->n == 1 || len <= 0)
      len = m->len - i - 1;
    if (i + 1 + len > m->len)
      break;
    if (!OBD_SET_HAS (got, pid)) {
      take_pid (self, pid, m->data + i + 1, len);
      OBD_SET_ADD (got, pid);
    }
    i += 1 + len;
  }
}

static void
polled (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error, gpointer data)
{
  guint index = GPOINTER_TO_UINT (data);
  gboolean speed_came = FALSE;

  self->busy = FALSE;
  if (self->state != OBD_STATE_CONNECTED)
    return;
  if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
    return;
  if (error) {
    if (++self->timeouts >= 5) {
      fail (self, _("The adapter stopped answering"));
      return;
    }
  } else {
    self->timeouts = 0;
    self->rate_times[self->rate_n++ % G_N_ELEMENTS (self->rate_times)] = obd_session_now (self);
  }
  if (!error && index < self->round->len && !self->round_dirty) {
    Request *q = &g_array_index (self->round, Request, index);
    if (q->voltage) {
      store_voltage (self, text);
    } else {
      guint8 got[32] = { 0 };
      /* the ECUs in order: the engine's value first */
      for (guint e = 0; e < self->ecus->len; e++)
        for (guint i = 0; reply && i < reply->messages->len; i++) {
          ObdMessage *m = reply->messages->pdata[i];
          if (m->ecu == g_array_index (self->ecus, Ecu, e).id && m->len >= 2 && m->data[0] == 0x41)
            take_message (self, m, q, got);
        }
      for (guint i = 0; reply && i < reply->messages->len && self->ecus->len == 0; i++)
        take_message (self, reply->messages->pdata[i], q, got);
      for (int k = 0; k < q->n; k++) {
        if (q->pids[k] == 0x0d && OBD_SET_HAS (got, 0x0d))
          speed_came = TRUE;
        if (!OBD_SET_HAS (got, q->pids[k]) && ++self->misses[q->pids[k]] >= 4) {
          /* the car says it has it, but never gives it */
          OBD_SET_ADD (self->dead, q->pids[k]);
          self->round_dirty = TRUE;
        }
      }
      work_out (self, speed_came);
    }
    g_signal_emit (self, signals[SIGNAL_VALUES], 0);
  }
  if (self->conn.mode == OBD_ADAPTER_COMPATIBLE && !self->poll_timer)
    self->poll_timer = g_timeout_add (100, poll_tick, self);
  else
    poll_next (self);
}

static gboolean
poll_tick (gpointer data)
{
  ObdSession *self = data;

  self->poll_timer = 0;
  poll_next (self);
  return G_SOURCE_REMOVE;
}

static void
poll_next (ObdSession *self)
{
  Request *q;

  if (self->poll_timer)
    return;   /* it runs soon */
  if (self->state != OBD_STATE_CONNECTED || self->busy || !self->elm)
    return;
  if (self->round_dirty)
    build_round (self);
  if (!self->round->len)
    return;
  /* the one-off reads go between, one at a time */
  if (obd_elm_pending (self->elm) > 0) {
    self->poll_timer = g_timeout_add (50, poll_tick, self);
    return;
  }
  if (self->pos >= self->round->len)
    self->pos = 0;
  q = &g_array_index (self->round, Request, self->pos);
  self->busy = TRUE;
  ask (self, q->cmd, q->voltage ? 2000 : 3000, self->cancel, polled, GUINT_TO_POINTER (self->pos));
  self->pos++;
}

/* ---- one-off reads ---- */

/* a job: commands one after another, each reply handled by the job's own function, which says the next command or
 * ends it */
typedef struct _Job Job;
typedef const char *(*JobFunc) (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error);

struct _Job {
  ObdSession *self;
  GTask      *task;
  JobFunc     func;
  gpointer    result;        /* what it builds */
  GDestroyNotify free;
  int         step;
  guint8      base;
  GArray     *ids;           /* scratch */
  char        cmd[64];
};

static void
job_free (Job *job)
{
  if (job->result && job->free)
    job->free (job->result);
  g_clear_pointer (&job->ids, g_array_unref);
  g_free (job);
}

static void
job_reply (ObdSession *self, const char *cmd, const char *text, ObdReply *reply, const GError *error, gpointer data)
{
  GTask *task = data;
  Job *job = g_task_get_task_data (task);
  const char *next;

  if (g_task_return_error_if_cancelled (task)) {
    g_object_unref (task);
    return;
  }
  if (error && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) {
    g_task_return_error (task, g_error_copy (error));
    g_object_unref (task);
    return;
  }
  next = job->func (job, cmd, text, reply, error);
  if (!next) {
    if (!g_task_had_error (task) && !g_task_get_completed (task))
      g_task_return_pointer (task, g_steal_pointer (&job->result), job->free);
    g_object_unref (task);
    return;
  }
  g_strlcpy (job->cmd, next, sizeof job->cmd);
  ask (self, job->cmd, 5000, g_task_get_cancellable (task), job_reply, task);
}

static void
job_start (ObdSession *self, JobFunc func, const char *first, gpointer result, GDestroyNotify free_func,
           GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data, gpointer tag)
{
  GTask *task = g_task_new (self, cancellable, callback, data);
  Job *job = g_new0 (Job, 1);

  g_task_set_source_tag (task, tag);
  job->self = self;
  job->task = task;
  job->func = func;
  job->result = result;
  job->free = free_func;
  job->ids = g_array_new (FALSE, TRUE, 1);
  g_array_set_size (job->ids, 32);
  g_task_set_task_data (task, job, (GDestroyNotify) job_free);
  if (self->state != OBD_STATE_CONNECTED) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, _("Not connected"));
    g_object_unref (task);
    return;
  }
  g_strlcpy (job->cmd, first, sizeof job->cmd);
  ask (self, job->cmd, 5000, cancellable, job_reply, task);
}

static gboolean
counted (ObdSession *self)
{
  return obd_proto_is_can (self->proto);
}

/* trouble codes */

void
obd_codes_free (ObdCodes *codes)
{
  if (!codes)
    return;
  g_array_unref (codes->codes);
  g_free (codes);
}

static void
add_codes (ObdSession *self, ObdCodes *codes, ObdReply *reply, guint8 service, ObdCodeKind kind)
{
  guint32 ecus[16];
  int n = reply ? obd_reply_ecus (reply, service | 0x40, ecus, 16) : 0;

  for (int e = 0; e < n; e++) {
    g_autoptr (GBytes) bytes = obd_reply_dtc_bytes (reply, service, ecus[e]);
    gsize size;
    const guint8 *d = bytes ? g_bytes_get_data (bytes, &size) : NULL;
    if (!d)
      continue;
    g_auto (GStrv) list = obd_dtc_list_parse (d, size, counted (self));
    for (int i = 0; list && list[i]; i++) {
      gboolean twice = FALSE;
      for (guint k = 0; k < codes->codes->len; k++) {
        ObdCode *have = &g_array_index (codes->codes, ObdCode, k);
        twice |= have->kind == kind && have->ecu == ecus[e] && !strcmp (have->code, list[i]);
      }
      if (twice)
        continue;
      ObdCode c = { .kind = kind, .ecu = ecus[e] };
      g_strlcpy (c.code, list[i], sizeof c.code);
      g_array_append_val (codes->codes, c);
    }
  }
}

static const char *
codes_step (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error)
{
  ObdCodes *codes = job->result;
  ObdSession *self = job->self;

  switch (job->step++) {
  case 0: {
    const ObdMessage *m = reply ? obd_reply_find (reply, 0x01, 0x01, 0) : NULL;
    ObdReadiness r;
    if (m && obd_readiness_parse (m->data + 2, m->len - 2, FALSE, &r)) {
      codes->mil = r.mil;
      codes->count = r.dtc_count;
    }
    return "03";
  }
  case 1:
    add_codes (self, codes, reply, 0x03, OBD_CODE_STORED);
    return "07";
  case 2:
    add_codes (self, codes, reply, 0x07, OBD_CODE_PENDING);
    return "0A";
  default:
    codes->permanent_read = reply && reply->messages->len > 0;
    add_codes (self, codes, reply, 0x0a, OBD_CODE_PERMANENT);
    return NULL;
  }
}

void
obd_session_read_codes (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  ObdCodes *codes = g_new0 (ObdCodes, 1);

  codes->codes = g_array_new (FALSE, TRUE, sizeof (ObdCode));
  job_start (self, codes_step, "0101", codes, (GDestroyNotify) obd_codes_free, cancellable, callback, data,
             obd_session_read_codes);
}

ObdCodes *
obd_session_read_codes_finish (ObdSession *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

static const char *
clear_step (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error)
{
  gboolean ok = reply && obd_reply_find (reply, 0x04, -1, 0) != NULL;

  if (!ok) {
    const char *word = reply && reply->error ? reply->error : NULL;
    if (reply && reply->messages->len) {
      /* a negative answer: 7F 04 22, the engine running or the car moving */
      g_task_return_new_error (job->task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                               _("The car refused. Switch the engine off, leave the ignition on and try again."));
    } else {
      g_task_return_new_error (job->task, G_IO_ERROR, G_IO_ERROR_FAILED, _("The car did not answer%s%s"),
                               word ? ": " : "", word ? word : "");
    }
    return NULL;
  }
  job->result = GINT_TO_POINTER (TRUE);
  /* the trip and the values from before do not hold after clearing */
  return NULL;
}

void
obd_session_clear_codes (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  job_start (self, clear_step, "04", NULL, NULL, cancellable, callback, data, obd_session_clear_codes);
}

gboolean
obd_session_clear_codes_finish (ObdSession *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error) != NULL;
}

/* the freeze frame */

void
obd_freeze_frame_free (ObdFreezeFrame *frame)
{
  if (!frame)
    return;
  for (guint i = 0; frame->values && i < frame->values->len; i++)
    g_free (g_array_index (frame->values, ObdFrameValue, i).text);
  g_clear_pointer (&frame->values, g_array_unref);
  g_free (frame);
}

/* the next PID of the frame to ask for, from `from` on, or -1 */
static int
frame_next (Job *job, int from)
{
  guint8 *set = (guint8 *) job->ids->data;
  for (int pid = from; pid < 256; pid++)
    if (OBD_SET_HAS (set, pid) && pid != 0x02 && !obd_pid_is_support (pid))
      return pid;
  return -1;
}

static const char *
freeze_step (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error)
{
  ObdFreezeFrame *frame = job->result;
  guint8 *set = (guint8 *) job->ids->data;
  const ObdMessage *m;
  int pid;

  if (job->step == 0) {
    /* 42 02 00 A B: the code that froze it */
    job->step = 1;
    m = reply ? obd_reply_find (reply, 0x02, 0x02, 0) : NULL;
    if (m && m->len >= 5) {
      frame->ecu = m->ecu;
      if (!obd_dtc_format (m->data[3], m->data[4], frame->code))
        frame->code[0] = 0;
    }
    job->base = 0;
    return "020000";
  }
  if (job->step == 1) {
    /* the PIDs the frame has, in ranges of 32 */
    m = reply ? obd_reply_find (reply, 0x02, job->base, frame->ecu) : NULL;
    if (m && m->len >= 7) {
      frame->ecu = m->ecu;
      obd_support_bits (job->base, m->data + 3, 4, set);
      if (job->base < 0xe0 && OBD_SET_HAS (set, job->base + 0x20)) {
        job->base += 0x20;
        g_snprintf (job->cmd, sizeof job->cmd, "02%02X00", job->base);
        return job->cmd;
      }
    }
    job->step = 2;
    if (!frame->code[0] && !(m && m->len >= 7) && job->base == 0) {
      /* no frame */
      return NULL;
    }
    pid = frame_next (job, 0);
    if (pid < 0)
      return NULL;
    g_snprintf (job->cmd, sizeof job->cmd, "02%02X00", pid);
    return job->cmd;
  }
  /* a value: "02" PID "00" */
  pid = g_ascii_xdigit_value (cmd[2]) << 4 | g_ascii_xdigit_value (cmd[3]);
  m = reply ? obd_reply_find (reply, 0x02, pid, frame->ecu) : NULL;
  if (m && m->len > 3) {
    const ObdSensor *list[8];
    int count = obd_sensors_for_pid (pid, list, G_N_ELEMENTS (list));
    for (int i = 0; i < count; i++) {
      ObdFrameValue v = { .id = list[i]->id };
      if (list[i]->quantity == OBD_Q_TEXT) {
        v.value = NAN;
        v.text = obd_sensor_text (list[i], m->data + 3, m->len - 3);
      } else {
        v.value = obd_sensor_decode (list[i], m->data + 3, m->len - 3);
      }
      if (isfinite (v.value) || v.text)
        g_array_append_val (frame->values, v);
    }
  }
  pid = frame_next (job, pid + 1);
  if (pid < 0)
    return NULL;
  g_snprintf (job->cmd, sizeof job->cmd, "02%02X00", pid);
  return job->cmd;
}

void
obd_session_read_freeze (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  ObdFreezeFrame *frame = g_new0 (ObdFreezeFrame, 1);

  frame->values = g_array_new (FALSE, TRUE, sizeof (ObdFrameValue));
  job_start (self, freeze_step, "020200", frame, (GDestroyNotify) obd_freeze_frame_free, cancellable, callback, data,
             obd_session_read_freeze);
}

ObdFreezeFrame *
obd_session_read_freeze_finish (ObdSession *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

/* the vehicle's identifiers and monitors */

static void
ecu_info_free (ObdEcuInfo *e)
{
  g_free (e->name);
  g_strfreev (e->calibrations);
  g_strfreev (e->cvns);
  g_free (e->obd_standard);
  g_free (e->fuel_type);
  g_free (e);
}

void
obd_vehicle_info_free (ObdVehicleInfo *info)
{
  if (!info)
    return;
  g_free (info->vin);
  g_ptr_array_unref (info->ecus);
  g_free (info);
}

static ObdEcuInfo *
info_ecu (ObdVehicleInfo *info, guint32 id)
{
  for (guint i = 0; i < info->ecus->len; i++)
    if (((ObdEcuInfo *) info->ecus->pdata[i])->ecu == id)
      return info->ecus->pdata[i];
  ObdEcuInfo *e = g_new0 (ObdEcuInfo, 1);
  e->ecu = id;
  g_ptr_array_add (info->ecus, e);
  return e;
}

/* printable ASCII of `d`, the NULs and the rest dropped */
static char *
ascii (const guint8 *d, gsize n)
{
  GString *s = g_string_new (NULL);
  for (gsize i = 0; i < n; i++)
    if (d[i] >= 0x20 && d[i] < 0x7f)
      g_string_append_c (s, d[i]);
  return g_strstrip (g_string_free (s, FALSE));
}

/* the items of service 09's info `pid` from each ECU, in pieces of `size` bytes */
static void
info_items (ObdSession *self, ObdVehicleInfo *info, ObdReply *reply, guint8 pid, gsize size, gboolean hex)
{
  guint32 ecus[16];
  int n = reply ? obd_reply_ecus (reply, 0x49, ecus, 16) : 0;
  gboolean can = counted (self);

  for (int e = 0; e < n; e++) {
    g_autoptr (GBytes) b = obd_reply_info (reply, pid, ecus[e], can);
    gsize len;
    const guint8 *d = b ? g_bytes_get_data (b, &len) : NULL;
    if (!d || !len)
      continue;
    ObdEcuInfo *ecu = info_ecu (info, ecus[e]);
    if (pid == 0x02) {
      /* the VIN: 17 characters, after the padding older buses have */
      g_autofree char *vin = ascii (d, len);
      if (strlen (vin) >= 17 && !info->vin)
        info->vin = g_strdup (vin + strlen (vin) - 17);
      continue;
    }
    if (pid == 0x0a) {
      /* "ECM\0-EngineControl": the short name padded with NULs to four, a dash and the long one */
      g_free (ecu->name);
      ecu->name = ascii (d, len);
      continue;
    }
    g_autoptr (GPtrArray) items = g_ptr_array_new ();
    for (gsize at = 0; at + size <= len; at += size) {
      if (hex) {
        GString *h = g_string_new (NULL);
        for (gsize k = 0; k < size; k++)
          g_string_append_printf (h, "%02X", d[at + k]);
        g_ptr_array_add (items, g_string_free (h, FALSE));
      } else {
        char *t = ascii (d + at, size);
        if (*t)
          g_ptr_array_add (items, t);
        else
          g_free (t);
      }
    }
    g_ptr_array_add (items, NULL);
    if (pid == 0x04) {
      g_strfreev (ecu->calibrations);
      ecu->calibrations = (GStrv) g_ptr_array_free (g_steal_pointer (&items), FALSE);
    } else {
      g_strfreev (ecu->cvns);
      ecu->cvns = (GStrv) g_ptr_array_free (g_steal_pointer (&items), FALSE);
    }
  }
}

static void
info_monitors (ObdVehicleInfo *info, ObdReply *reply, guint8 pid)
{
  for (guint i = 0; reply && i < reply->messages->len; i++) {
    ObdMessage *m = reply->messages->pdata[i];
    if (m->len < 3 || m->data[0] != 0x41 || m->data[1] != pid)
      continue;
    ObdEcuInfo *e = info_ecu (info, m->ecu);
    if (pid == 0x01)
      e->has_since_clear = obd_readiness_parse (m->data + 2, m->len - 2, FALSE, &e->since_clear);
    else if (pid == 0x41)
      e->has_this_cycle = obd_readiness_parse (m->data + 2, m->len - 2, TRUE, &e->this_cycle);
    else {
      const ObdSensor *s = obd_sensor_find (OBD_SENSOR_ID (1, pid, 0));
      char *t = s ? obd_sensor_text (s, m->data + 2, m->len - 2) : NULL;
      if (pid == 0x1c) {
        g_free (e->obd_standard);
        e->obd_standard = t;
      } else {
        g_free (e->fuel_type);
        e->fuel_type = t;
      }
    }
  }
}

static const char *
info_step (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error)
{
  ObdVehicleInfo *info = job->result;
  ObdSession *self = job->self;
  static const char *const order[] = { "0902", "0904", "0906", "090A", "0101", "0141", "011C", "0151", NULL };

  switch (job->step) {
  case 0: info_items (self, info, reply, 0x02, 17, FALSE); break;
  case 1: info_items (self, info, reply, 0x04, 16, FALSE); break;
  case 2: info_items (self, info, reply, 0x06, 4, TRUE); break;
  case 3: info_items (self, info, reply, 0x0a, 20, FALSE); break;
  case 4: info_monitors (info, reply, 0x01); break;
  case 5: info_monitors (info, reply, 0x41); break;
  case 6: info_monitors (info, reply, 0x1c); break;
  case 7: info_monitors (info, reply, 0x51); break;
  }
  job->step++;
  /* skip what no ECU has */
  while (order[job->step]) {
    const char *c = order[job->step];
    guint8 pid = (guint8) strtol (c + 2, NULL, 16);
    if (c[1] == '9' || obd_session_supports (self, pid))
      return c;
    job->step++;
  }
  /* each ECU's count of PIDs, and the ECUs in order */
  for (guint i = 0; i < self->ecus->len; i++) {
    Ecu *e = &g_array_index (self->ecus, Ecu, i);
    ObdEcuInfo *ei = info_ecu (info, e->id);
    for (int pid = 1; pid < 256; pid++)
      ei->n_pids += OBD_SET_HAS (e->set, pid) && !obd_pid_is_support (pid);
  }
  return NULL;
}

static int
ecu_order (gconstpointer a, gconstpointer b)
{
  const ObdEcuInfo *x = *(ObdEcuInfo **) a, *y = *(ObdEcuInfo **) b;
  return x->ecu < y->ecu ? -1 : x->ecu > y->ecu;
}

void
obd_session_read_info (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  ObdVehicleInfo *info = g_new0 (ObdVehicleInfo, 1);

  info->ecus = g_ptr_array_new_with_free_func ((GDestroyNotify) ecu_info_free);
  job_start (self, info_step, "0902", info, (GDestroyNotify) obd_vehicle_info_free, cancellable, callback, data,
             obd_session_read_info);
}

ObdVehicleInfo *
obd_session_read_info_finish (ObdSession *self, GAsyncResult *result, GError **error)
{
  ObdVehicleInfo *info = g_task_propagate_pointer (G_TASK (result), error);
  if (info)
    g_ptr_array_sort (info->ecus, ecu_order);
  return info;
}

/* service 06 */

static int
tests_next (Job *job, int from)
{
  guint8 *set = (guint8 *) job->ids->data;
  for (int mid = from; mid < 256; mid++)
    if (OBD_SET_HAS (set, mid) && mid % 0x20)
      return mid;
  return -1;
}

static const char *
tests_step (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error)
{
  GArray *out = job->result;
  guint8 *set = (guint8 *) job->ids->data;
  int mid;

  if (job->step == 0) {
    gboolean any = FALSE, more = FALSE;
    for (guint i = 0; reply && i < reply->messages->len; i++) {
      ObdMessage *m = reply->messages->pdata[i];
      if (m->len < 6 || m->data[0] != 0x46 || m->data[1] != job->base)
        continue;
      obd_support_bits (job->base, m->data + 2, 4, set);
      any = TRUE;
    }
    more = any && job->base < 0xe0 && OBD_SET_HAS (set, job->base + 0x20);
    if (more) {
      job->base += 0x20;
      g_snprintf (job->cmd, sizeof job->cmd, "06%02X", job->base);
      return job->cmd;
    }
    job->step = 1;
    mid = tests_next (job, 1);
    if (mid < 0)
      return NULL;
    g_snprintf (job->cmd, sizeof job->cmd, "06%02X", mid);
    return job->cmd;
  }
  mid = g_ascii_xdigit_value (cmd[2]) << 4 | g_ascii_xdigit_value (cmd[3]);
  for (guint i = 0; reply && i < reply->messages->len; i++) {
    ObdMessage *m = reply->messages->pdata[i];
    if (m->len < 10 || m->data[0] != 0x46 || m->data[1] != mid)
      continue;
    g_autoptr (GArray) r = obd_tests_parse (m->data + 1, m->len - 1);
    g_array_append_vals (out, r->data, r->len);
  }
  mid = tests_next (job, mid + 1);
  if (mid < 0)
    return NULL;
  g_snprintf (job->cmd, sizeof job->cmd, "06%02X", mid);
  return job->cmd;
}

void
obd_session_read_tests (ObdSession *self, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  if (self->state == OBD_STATE_CONNECTED && !obd_proto_is_can (self->proto)) {
    GTask *task = g_task_new (self, cancellable, callback, data);
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                             _("The car's bus is not CAN: its monitors' tests are its maker's own"));
    g_object_unref (task);
    return;
  }
  job_start (self, tests_step, "0600", g_array_new (FALSE, TRUE, sizeof (ObdTestResult)),
             (GDestroyNotify) g_array_unref, cancellable, callback, data, obd_session_read_tests);
}

GArray *
obd_session_read_tests_finish (ObdSession *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

/* the terminal */

static const char *
raw_step (Job *job, const char *cmd, const char *text, ObdReply *reply, const GError *error)
{
  if (error) {
    g_task_return_error (job->task, g_error_copy (error));
    return NULL;
  }
  job->result = g_strdup (text ? text : "");
  return NULL;
}

void
obd_session_send_raw (ObdSession *self, const char *command, GCancellable *cancellable,
                      GAsyncReadyCallback callback, gpointer data)
{
  g_autofree char *c = g_ascii_strup (command, -1);
  job_start (self, raw_step, g_strstrip (c), NULL, g_free, cancellable, callback, data, obd_session_send_raw);
}

char *
obd_session_send_raw_finish (ObdSession *self, GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---- the VIN ---- */

int
obd_vin_year (const char *vin)
{
  /* 1980 (A) to 2009 (9), then again from 2010 */
  static const char years[] = "ABCDEFGHJKLMNPRSTVWXY123456789";
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  const char *at;
  int year, limit = g_date_time_get_year (now) + 1;

  if (!vin || strlen (vin) != 17 || !(at = strchr (years, vin[9])))
    return 0;
  year = 1980 + (int) (at - years);
  while (year + 30 <= limit)
    year += 30;
  return year;
}

const char *
obd_vin_region (const char *vin)
{
  char c = vin && strlen (vin) == 17 ? g_ascii_toupper (vin[0]) : 0;

  if (c >= 'A' && c <= 'H')
    return _("Africa");
  if (c >= 'J' && c <= 'R')
    return _("Asia");
  if (c >= 'S' && c <= 'Z')
    return _("Europe");
  if (c >= '1' && c <= '5')
    return _("North America");
  if (c == '6' || c == '7')
    return _("Oceania");
  if (c == '8' || c == '9')
    return _("South America");
  return NULL;
}
