/* Service 06: the results of the monitors that do not run all the time (Noncontinuous monitors), as a CAN car
 * reports them (SAE J1979, ISO 15031-5): for each monitor (MID) its tests (TID), each with a value, the limits it has
 * to be within and a unit and scaling id (UASID) that says how to read the three numbers.
 *
 * The monitors' and the standard tests' names and the units are the app's own wording of the standard's tables. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  guint8  mid, tid, uasid;
  double  value, min, max;      /* scaled */
  const char *unit;             /* "mV", "ms", "" */
  int     digits;
  gboolean passed;
} ObdTestResult;

/* reads the records after the 0x46 of a reply: MID, TID, UASID, value, minimum, maximum (9 bytes each). Returns an
 * array of ObdTestResult. */
GArray     *obd_tests_parse      (const guint8 *d, gsize n);
/* the monitor's name ("Catalyst monitor, bank 1"), translated; newly allocated */
char       *obd_test_mid_name    (guint8 mid);
/* a standard test's name ("Rich to lean switch time"), translated, or "Test $80" for a manufacturer's; newly
 * allocated */
char       *obd_test_tid_name    (guint8 mid, guint8 tid);
/* scales a raw value by its UASID: the unit's symbol and the decimals to show set */
double      obd_test_scale       (guint8 uasid, guint16 raw, const char **unit, int *digits);

G_END_DECLS
