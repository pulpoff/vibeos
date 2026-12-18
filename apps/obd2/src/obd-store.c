/* What the app keeps (obd-store.h) */
#include "obd-store.h"

#include <errno.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define MAX_TRIPS   500
#define MAX_RESULTS 200

static ObdStore *store;

char *
obd_store_dir (void)
{
  const char *env = g_getenv ("OBD2_DATA_DIR");
  return env && *env ? g_strdup (env) : g_build_filename (g_get_user_data_dir (), "vibeos-obd2", NULL);
}

static char *
store_file (void)
{
  g_autofree char *dir = obd_store_dir ();
  return g_build_filename (dir, "obd2.json", NULL);
}

ObdCar *
obd_car_new (const char *name)
{
  ObdCar *car = g_new0 (ObdCar, 1);

  car->id = g_strdup_printf ("car-%" G_GINT64_FORMAT, g_get_real_time ());
  car->name = g_strdup (name ? name : _("My car"));
  car->brand = g_strdup ("");
  car->connection.link.kind = OBD_LINK_BLUETOOTH;
  car->connection.link.port = 0;
  car->connection.mode = OBD_ADAPTER_STANDARD;
  car->fuel = OBD_FUEL_GASOLINE;
  car->displacement = 1.6;
  car->cylinders = 4;
  car->fuel_price = 1.0;
  car->energy_price = 0.3;
  return car;
}

void
obd_car_free (ObdCar *car)
{
  if (!car)
    return;
  g_free (car->id);
  g_free (car->name);
  g_free (car->brand);
  g_free (car->connection.link.address);
  g_free (car->connection.link.name);
  g_free (car->connection.init);
  g_free (car);
}

void
obd_car_spec (const ObdCar *car, ObdCarSpec *spec)
{
  spec->fuel = car->fuel;
  spec->displacement = car->displacement;
  spec->fuel_price = car->fuel == OBD_FUEL_ELECTRIC ? car->energy_price : car->fuel_price;
}

static void
trip_free (ObdTripRecord *t)
{
  g_free (t->car);
  g_free (t);
}

static void
result_free (ObdPerfRecord *r)
{
  g_free (r->car);
  g_free (r);
}

/* ---- reading ---- */

static const char *
str (JsonObject *o, const char *key, const char *fallback)
{
  return o && json_object_has_member (o, key) && JSON_NODE_HOLDS_VALUE (json_object_get_member (o, key))
           ? json_object_get_string_member (o, key) : fallback;
}

static double
num (JsonObject *o, const char *key, double fallback)
{
  return o && json_object_has_member (o, key) ? json_object_get_double_member (o, key) : fallback;
}

static gint64
inum (JsonObject *o, const char *key, gint64 fallback)
{
  return o && json_object_has_member (o, key) ? json_object_get_int_member (o, key) : fallback;
}

static gboolean
flag (JsonObject *o, const char *key, gboolean fallback)
{
  return o && json_object_has_member (o, key) ? json_object_get_boolean_member (o, key) : fallback;
}

static ObdCar *
car_from_json (JsonObject *o)
{
  ObdCar *car = obd_car_new (str (o, "name", NULL));
  JsonObject *c = json_object_has_member (o, "connection") ? json_object_get_object_member (o, "connection") : NULL;

  g_free (car->id);
  car->id = g_strdup (str (o, "id", car->name));
  g_free (car->brand);
  car->brand = g_strdup (str (o, "brand", ""));
  car->fuel = obd_fuel_from_key (str (o, "fuel", "gasoline"));
  car->displacement = num (o, "displacement", 1.6);
  car->cylinders = inum (o, "cylinders", 4);
  car->fuel_price = num (o, "fuel-price", 1.0);
  car->energy_price = num (o, "energy-price", 0.3);
  if (c) {
    car->connection.link.kind = obd_link_kind_from_key (str (c, "kind", "bluetooth"));
    car->connection.link.address = g_strdup (str (c, "address", NULL));
    car->connection.link.name = g_strdup (str (c, "name", NULL));
    car->connection.link.port = inum (c, "port", 0);
    car->connection.protocol = CLAMP (inum (c, "protocol", 0), 0, OBD_PROTO_USER2);
    car->connection.mode = CLAMP (inum (c, "mode", 0), 0, OBD_ADAPTER_COMPATIBLE);
    car->connection.init = g_strdup (str (c, "init", NULL));
  }
  return car;
}

static const char *const unit_keys[] = { "speed", "consumption", "volume", "pressure", "flow", "temperature",
                                         "acceleration", "power", "torque" };

static int *
unit_field (ObdUnits *u, int i)
{
  int *fields[] = { (int *) &u->speed, (int *) &u->consumption, (int *) &u->volume, (int *) &u->pressure,
                    (int *) &u->flow, (int *) &u->temperature, (int *) &u->acceleration, (int *) &u->power,
                    (int *) &u->torque };
  return fields[i];
}

static void
load (void)
{
  g_autofree char *path = store_file ();
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonObject *root = NULL;

  store = g_new0 (ObdStore, 1);
  store->cars = g_ptr_array_new_with_free_func ((GDestroyNotify) obd_car_free);
  store->trips = g_ptr_array_new_with_free_func ((GDestroyNotify) trip_free);
  store->results = g_ptr_array_new_with_free_func ((GDestroyNotify) result_free);
  store->dashboards = json_object_new ();
  store->animate_gauges = TRUE;

  if (json_parser_load_from_file (parser, path, NULL) && JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    root = json_node_get_object (json_parser_get_root (parser));
  if (!root)
    return;

  store->set_up = flag (root, "set-up", FALSE);
  store->stats_always = flag (root, "stats-always", FALSE);
  store->keep_screen_on = flag (root, "keep-screen-on", FALSE);
  store->animate_gauges = flag (root, "animate-gauges", TRUE);
  store->current = g_strdup (str (root, "current", NULL));
  if (json_object_has_member (root, "units")) {
    JsonObject *u = json_object_get_object_member (root, "units");
    ObdUnits *units = obd_units_get ();
    for (guint i = 0; i < G_N_ELEMENTS (unit_keys); i++)
      *unit_field (units, i) = inum (u, unit_keys[i], *unit_field (units, i));
    g_free (units->currency);
    units->currency = g_strdup (str (u, "currency", "$"));
  }
  if (json_object_has_member (root, "cars")) {
    JsonArray *a = json_object_get_array_member (root, "cars");
    for (guint i = 0; i < json_array_get_length (a); i++)
      g_ptr_array_add (store->cars, car_from_json (json_array_get_object_element (a, i)));
  }
  if (json_object_has_member (root, "trips")) {
    JsonArray *a = json_object_get_array_member (root, "trips");
    for (guint i = 0; i < json_array_get_length (a); i++) {
      JsonObject *o = json_array_get_object_element (a, i);
      ObdTripRecord *t = g_new0 (ObdTripRecord, 1);
      t->started = inum (o, "started", 0);
      t->seconds = num (o, "seconds", 0);
      t->moving = num (o, "moving", 0);
      t->distance = num (o, "distance", 0);
      t->fuel = num (o, "fuel", 0);
      t->max_speed = num (o, "max-speed", 0);
      t->cost = num (o, "cost", 0);
      t->car = g_strdup (str (o, "car", ""));
      g_ptr_array_add (store->trips, t);
    }
  }
  if (json_object_has_member (root, "results")) {
    JsonArray *a = json_object_get_array_member (root, "results");
    for (guint i = 0; i < json_array_get_length (a); i++) {
      JsonObject *o = json_array_get_object_element (a, i);
      ObdPerfRecord *r = g_new0 (ObdPerfRecord, 1);
      const char *key = str (o, "kind", "");
      r->when = inum (o, "when", 0);
      r->kind = OBD_N_PERF;
      for (int k = 0; k < OBD_N_PERF; k++)
        if (!strcmp (key, obd_perf_key (k)))
          r->kind = k;
      r->time = num (o, "time", 0);
      r->distance = num (o, "distance", 0);
      r->end_speed = num (o, "end-speed", 0);
      r->car = g_strdup (str (o, "car", ""));
      if (r->kind < OBD_N_PERF)
        g_ptr_array_add (store->results, r);
      else
        result_free (r);
    }
  }
  if (json_object_has_member (root, "dashboards")) {
    json_object_unref (store->dashboards);
    store->dashboards = json_object_ref (json_object_get_object_member (root, "dashboards"));
  }
}

ObdStore *
obd_store_get (void)
{
  if (!store)
    load ();
  return store;
}

void
obd_store_reset (void)
{
  if (!store)
    return;
  g_ptr_array_unref (store->cars);
  g_ptr_array_unref (store->trips);
  g_ptr_array_unref (store->results);
  json_object_unref (store->dashboards);
  g_free (store->current);
  g_clear_pointer (&store, g_free);
}

/* ---- writing ---- */

void
obd_store_save (void)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *dir = obd_store_dir (), *path = store_file (), *text = NULL;
  g_autoptr (GError) error = NULL;
  ObdUnits *units = obd_units_get ();

  obd_store_get ();
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "set-up");
  json_builder_add_boolean_value (b, store->set_up);
  json_builder_set_member_name (b, "stats-always");
  json_builder_add_boolean_value (b, store->stats_always);
  json_builder_set_member_name (b, "keep-screen-on");
  json_builder_add_boolean_value (b, store->keep_screen_on);
  json_builder_set_member_name (b, "animate-gauges");
  json_builder_add_boolean_value (b, store->animate_gauges);
  if (store->current) {
    json_builder_set_member_name (b, "current");
    json_builder_add_string_value (b, store->current);
  }

  json_builder_set_member_name (b, "units");
  json_builder_begin_object (b);
  for (guint i = 0; i < G_N_ELEMENTS (unit_keys); i++) {
    json_builder_set_member_name (b, unit_keys[i]);
    json_builder_add_int_value (b, *unit_field (units, i));
  }
  json_builder_set_member_name (b, "currency");
  json_builder_add_string_value (b, units->currency ? units->currency : "$");
  json_builder_end_object (b);

  json_builder_set_member_name (b, "cars");
  json_builder_begin_array (b);
  for (guint i = 0; i < store->cars->len; i++) {
    ObdCar *car = store->cars->pdata[i];
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "id");
    json_builder_add_string_value (b, car->id);
    json_builder_set_member_name (b, "name");
    json_builder_add_string_value (b, car->name);
    json_builder_set_member_name (b, "brand");
    json_builder_add_string_value (b, car->brand ? car->brand : "");
    json_builder_set_member_name (b, "fuel");
    json_builder_add_string_value (b, obd_fuel_key (car->fuel));
    json_builder_set_member_name (b, "displacement");
    json_builder_add_double_value (b, car->displacement);
    json_builder_set_member_name (b, "cylinders");
    json_builder_add_int_value (b, car->cylinders);
    json_builder_set_member_name (b, "fuel-price");
    json_builder_add_double_value (b, car->fuel_price);
    json_builder_set_member_name (b, "energy-price");
    json_builder_add_double_value (b, car->energy_price);
    json_builder_set_member_name (b, "connection");
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "kind");
    json_builder_add_string_value (b, obd_link_kind_key (car->connection.link.kind));
    if (car->connection.link.address) {
      json_builder_set_member_name (b, "address");
      json_builder_add_string_value (b, car->connection.link.address);
    }
    if (car->connection.link.name) {
      json_builder_set_member_name (b, "name");
      json_builder_add_string_value (b, car->connection.link.name);
    }
    json_builder_set_member_name (b, "port");
    json_builder_add_int_value (b, car->connection.link.port);
    json_builder_set_member_name (b, "protocol");
    json_builder_add_int_value (b, car->connection.protocol);
    json_builder_set_member_name (b, "mode");
    json_builder_add_int_value (b, car->connection.mode);
    if (car->connection.init) {
      json_builder_set_member_name (b, "init");
      json_builder_add_string_value (b, car->connection.init);
    }
    json_builder_end_object (b);
    json_builder_end_object (b);
  }
  json_builder_end_array (b);

  json_builder_set_member_name (b, "trips");
  json_builder_begin_array (b);
  for (guint i = store->trips->len > MAX_TRIPS ? store->trips->len - MAX_TRIPS : 0; i < store->trips->len; i++) {
    ObdTripRecord *t = store->trips->pdata[i];
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "started");
    json_builder_add_int_value (b, t->started);
    json_builder_set_member_name (b, "seconds");
    json_builder_add_double_value (b, t->seconds);
    json_builder_set_member_name (b, "moving");
    json_builder_add_double_value (b, t->moving);
    json_builder_set_member_name (b, "distance");
    json_builder_add_double_value (b, t->distance);
    json_builder_set_member_name (b, "fuel");
    json_builder_add_double_value (b, t->fuel);
    json_builder_set_member_name (b, "max-speed");
    json_builder_add_double_value (b, t->max_speed);
    json_builder_set_member_name (b, "cost");
    json_builder_add_double_value (b, t->cost);
    json_builder_set_member_name (b, "car");
    json_builder_add_string_value (b, t->car ? t->car : "");
    json_builder_end_object (b);
  }
  json_builder_end_array (b);

  json_builder_set_member_name (b, "results");
  json_builder_begin_array (b);
  for (guint i = store->results->len > MAX_RESULTS ? store->results->len - MAX_RESULTS : 0; i < store->results->len;
       i++) {
    ObdPerfRecord *r = store->results->pdata[i];
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "when");
    json_builder_add_int_value (b, r->when);
    json_builder_set_member_name (b, "kind");
    json_builder_add_string_value (b, obd_perf_key (r->kind));
    json_builder_set_member_name (b, "time");
    json_builder_add_double_value (b, r->time);
    json_builder_set_member_name (b, "distance");
    json_builder_add_double_value (b, r->distance);
    json_builder_set_member_name (b, "end-speed");
    json_builder_add_double_value (b, r->end_speed);
    json_builder_set_member_name (b, "car");
    json_builder_add_string_value (b, r->car ? r->car : "");
    json_builder_end_object (b);
  }
  json_builder_end_array (b);

  json_builder_set_member_name (b, "dashboards");
  {
    JsonNode *d = json_node_new (JSON_NODE_OBJECT);
    json_node_set_object (d, store->dashboards);
    json_builder_add_value (b, d);
  }
  json_builder_end_object (b);

  root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  json_generator_set_pretty (gen, TRUE);
  text = json_generator_to_data (gen, NULL);
  g_mkdir_with_parents (dir, 0700);
  if (!g_file_set_contents_full (path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error))
    g_warning ("Could not save %s: %s", path, error->message);
}

/* ---- cars ---- */

ObdCar *
obd_store_find_car (const char *id)
{
  obd_store_get ();
  for (guint i = 0; id && i < store->cars->len; i++)
    if (!strcmp (((ObdCar *) store->cars->pdata[i])->id, id))
      return store->cars->pdata[i];
  return NULL;
}

ObdCar *
obd_store_car (void)
{
  ObdCar *car;

  obd_store_get ();
  if ((car = obd_store_find_car (store->current)))
    return car;
  if (!store->cars->len)
    g_ptr_array_add (store->cars, obd_car_new (NULL));
  car = store->cars->pdata[0];
  g_free (store->current);
  store->current = g_strdup (car->id);
  return car;
}

void
obd_store_remove_car (const char *id)
{
  ObdCar *car = obd_store_find_car (id);

  if (!car)
    return;
  json_object_remove_member (store->dashboards, id);
  g_ptr_array_remove (store->cars, car);
  if (!g_strcmp0 (store->current, id))
    g_clear_pointer (&store->current, g_free);
}

/* ---- trips and results ---- */

void
obd_store_add_trip (const ObdTrip *trip, const char *car, double price)
{
  ObdTripRecord *t = g_new0 (ObdTripRecord, 1);

  obd_store_get ();
  t->started = trip->started;
  t->seconds = trip->seconds;
  t->moving = trip->moving;
  t->distance = trip->distance;
  t->fuel = trip->fuel;
  t->max_speed = trip->max_speed;
  t->cost = trip->fuel * price;
  t->car = g_strdup (car ? car : "");
  g_ptr_array_add (store->trips, t);
}

void
obd_store_add_result (const ObdPerf *perf, const char *car)
{
  ObdPerfRecord *r = g_new0 (ObdPerfRecord, 1);

  obd_store_get ();
  r->when = g_get_real_time () / G_USEC_PER_SEC;
  r->kind = perf->kind;
  r->time = perf->time;
  r->distance = perf->distance;
  r->end_speed = perf->end_speed;
  r->car = g_strdup (car ? car : "");
  g_ptr_array_add (store->results, r);
}

JsonNode *
obd_store_dashboard (const char *car)
{
  obd_store_get ();
  return car && json_object_has_member (store->dashboards, car) ? json_object_get_member (store->dashboards, car)
                                                                 : NULL;
}

void
obd_store_set_dashboard (const char *car, JsonNode *node)
{
  obd_store_get ();
  json_object_set_member (store->dashboards, car, node);
}

/* ---- recordings ---- */

struct _ObdRecording {
  FILE  *file;
  char  *path;
  int    n, rows;
};

static void
csv_field (GString *line, const char *text)
{
  if (strpbrk (text, ",\"\n")) {
    g_string_append_c (line, '"');
    for (const char *s = text; *s; s++) {
      if (*s == '"')
        g_string_append_c (line, '"');
      g_string_append_c (line, *s);
    }
    g_string_append_c (line, '"');
  } else {
    g_string_append (line, text);
  }
}

ObdRecording *
obd_recording_new (const guint32 *ids, int n, GError **error)
{
  g_autofree char *base = obd_store_dir ();
  g_autofree char *dir = g_build_filename (base, "recordings", NULL);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  g_autofree char *name = g_date_time_format (now, "%Y-%m-%d_%H-%M-%S.csv");
  g_autoptr (GString) head = g_string_new (NULL);
  ObdRecording *rec;
  ObdUnits *u = obd_units_get ();

  g_mkdir_with_parents (dir, 0700);
  rec = g_new0 (ObdRecording, 1);
  rec->path = g_build_filename (dir, name, NULL);
  rec->n = n;
  rec->file = g_fopen (rec->path, "w");
  if (!rec->file) {
    int e = errno;
    g_set_error (error, G_IO_ERROR, g_io_error_from_errno (e), "%s: %s", rec->path, g_strerror (e));
    g_free (rec->path);
    g_free (rec);
    return NULL;
  }
  /* the header: what each column is, in the units chosen */
  g_string_append (head, "Time (s)");
  for (int i = 0; i < n; i++) {
    const ObdSensor *s = obd_sensor_find (ids[i]);
    const char *sym = s ? obd_units_symbol (u, s->quantity) : "";
    g_autofree char *col = s ? (sym && *sym ? g_strdup_printf ("%s (%s)", obd_sensor_name (s), sym)
                                            : g_strdup (obd_sensor_name (s)))
                             : g_strdup_printf ("%06X", ids[i]);
    g_string_append_c (head, ',');
    csv_field (head, col);
  }
  g_string_append_c (head, '\n');
  fputs (head->str, rec->file);
  return rec;
}

void
obd_recording_add (ObdRecording *rec, double t, const double *values)
{
  char buf[G_ASCII_DTOSTR_BUF_SIZE];

  fputs (g_ascii_formatd (buf, sizeof buf, "%.2f", t), rec->file);
  for (int i = 0; i < rec->n; i++) {
    fputc (',', rec->file);
    if (isfinite (values[i]))
      fputs (g_ascii_formatd (buf, sizeof buf, "%.3f", values[i]), rec->file);
  }
  fputc ('\n', rec->file);
  rec->rows++;
}

int
obd_recording_rows (ObdRecording *rec)
{
  return rec->rows;
}

char *
obd_recording_finish (ObdRecording *rec)
{
  char *path = rec->path;
  fclose (rec->file);
  g_free (rec);
  return path;
}

static int
newest_first (gconstpointer a, gconstpointer b)
{
  return -g_strcmp0 (*(char **) a, *(char **) b);
}

GStrv
obd_recordings_list (void)
{
  g_autofree char *base = obd_store_dir ();
  g_autofree char *dir = g_build_filename (base, "recordings", NULL);
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  GPtrArray *out = g_ptr_array_new ();
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    if (g_str_has_suffix (name, ".csv"))
      g_ptr_array_add (out, g_build_filename (dir, name, NULL));
  g_ptr_array_sort (out, newest_first);
  g_ptr_array_add (out, NULL);
  return (GStrv) g_ptr_array_free (out, FALSE);
}
