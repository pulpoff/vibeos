/* What the app keeps comes back as it was */
#include "obd-store.h"

#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

static void
test_roundtrip (void)
{
  g_autofree char *dir = g_dir_make_tmp ("obd2-store-XXXXXX", NULL);
  ObdStore *s;
  ObdCar *car;
  ObdTrip trip;
  ObdPerf perf = { .kind = OBD_PERF_0_100, .time = 9.5 };
  ObdUnits *u = obd_units_get ();
  JsonNode *dash;
  ObdRecording *rec;
  g_autofree char *path = NULL, *csv = NULL;
  g_auto (GStrv) list = NULL;

  g_setenv ("OBD2_DATA_DIR", dir, TRUE);
  s = obd_store_get ();
  g_assert_cmpuint (s->cars->len, ==, 0);
  car = obd_store_car ();
  g_assert_nonnull (car);
  g_free (car->name);
  car->name = g_strdup ("Blue one");
  car->connection.link.kind = OBD_LINK_WIFI;
  car->connection.link.address = g_strdup ("192.168.0.10");
  car->connection.link.port = 35000;
  car->connection.mode = OBD_ADAPTER_FAST;
  car->connection.protocol = OBD_PROTO_CAN_29_500;
  car->connection.init = g_strdup ("ATSH7E0");
  car->fuel = OBD_FUEL_DIESEL;
  car->displacement = 2.0;
  s->set_up = TRUE;
  s->stats_always = TRUE;
  u->speed = OBD_UNITS_IMPERIAL;
  u->pressure = OBD_PRES_BAR;
  g_free (u->currency);
  u->currency = g_strdup ("€");
  obd_trip_reset (&trip, 1700000000);
  obd_trip_feed (&trip, 0, 50, 5);
  obd_trip_feed (&trip, 3, 50, 5);
  obd_store_add_trip (&trip, car->id, 1.8);
  obd_store_add_result (&perf, car->id);
  obd_store_set_dashboard (car->id, json_from_string ("{\"pages\":[[\"010C00:needle\"]]}", NULL));
  obd_store_save ();

  /* again, from the file */
  obd_store_reset ();
  u->speed = OBD_UNITS_METRIC;
  s = obd_store_get ();
  g_assert_true (s->set_up);
  g_assert_true (s->stats_always);
  g_assert_cmpint (u->speed, ==, OBD_UNITS_IMPERIAL);
  g_assert_cmpint (u->pressure, ==, OBD_PRES_BAR);
  g_assert_cmpstr (u->currency, ==, "€");
  g_assert_cmpuint (s->cars->len, ==, 1);
  car = obd_store_car ();
  g_assert_cmpstr (car->name, ==, "Blue one");
  g_assert_cmpint (car->connection.link.kind, ==, OBD_LINK_WIFI);
  g_assert_cmpstr (car->connection.link.address, ==, "192.168.0.10");
  g_assert_cmpuint (car->connection.link.port, ==, 35000);
  g_assert_cmpint (car->connection.mode, ==, OBD_ADAPTER_FAST);
  g_assert_cmpint (car->connection.protocol, ==, OBD_PROTO_CAN_29_500);
  g_assert_cmpstr (car->connection.init, ==, "ATSH7E0");
  g_assert_cmpint (car->fuel, ==, OBD_FUEL_DIESEL);
  g_assert_cmpfloat_with_epsilon (car->displacement, 2.0, 1e-9);
  g_assert_cmpuint (s->trips->len, ==, 1);
  g_assert_cmpfloat_with_epsilon (((ObdTripRecord *) s->trips->pdata[0])->cost, trip.fuel * 1.8, 1e-9);
  g_assert_cmpuint (s->results->len, ==, 1);
  g_assert_cmpint (((ObdPerfRecord *) s->results->pdata[0])->kind, ==, OBD_PERF_0_100);
  dash = obd_store_dashboard (car->id);
  g_assert_nonnull (dash);
  g_assert_true (JSON_NODE_HOLDS_OBJECT (dash));

  /* a recording */
  rec = obd_recording_new ((guint32[]) { OBD_SENSOR_ID (1, 0x0c, 0), OBD_SENSOR_ID (1, 0x0d, 0) }, 2, NULL);
  obd_recording_add (rec, 0.5, (double[]) { 800, 0 });
  obd_recording_add (rec, 1.0, (double[]) { 1200.25, NAN });
  g_assert_cmpint (obd_recording_rows (rec), ==, 2);
  path = obd_recording_finish (rec);
  g_assert_true (g_file_get_contents (path, &csv, NULL, NULL));
  g_assert_cmpstr (csv, ==, "Time (s),Engine speed (rpm),Vehicle speed (mph)\n0.50,800.000,0.000\n1.00,1200.250,\n");
  list = obd_recordings_list ();
  g_assert_cmpuint (g_strv_length (list), ==, 1);

  /* removing the car takes its dashboard */
  obd_store_remove_car (car->id);
  g_assert_cmpuint (s->cars->len, ==, 0);
  g_remove (path);
  {
    g_autofree char *json = g_build_filename (dir, "obd2.json", NULL);
    g_autofree char *recs = g_build_filename (dir, "recordings", NULL);
    g_remove (json);
    g_rmdir (recs);
    g_rmdir (dir);
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/store/roundtrip", test_roundtrip);
  return g_test_run ();
}
