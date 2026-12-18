/* Service 06's test results (obd-tests.h) */
#include "obd-tests.h"

#include <glib/gi18n.h>

/* the unit and scaling ids: one raw step is `scale` of `unit`, after `offset`; ids from 0x81 are the same units
 * signed */
static const struct {
  guint8      id;
  double      scale, offset;
  const char *unit;
  int         digits;
} uas[] = {
  { 0x01, 1, 0, "", 0 },            { 0x02, 0.1, 0, "", 1 },          { 0x03, 0.01, 0, "", 2 },
  { 0x04, 0.001, 0, "", 3 },        { 0x05, 0.0000305, 0, "", 5 },    { 0x06, 0.000305, 0, "", 4 },
  { 0x07, 0.25, 0, "rpm", 2 },      { 0x08, 0.01, 0, "km/h", 2 },     { 0x09, 1, 0, "km/h", 0 },
  { 0x0a, 0.122, 0, "mV", 1 },      { 0x0b, 0.001, 0, "V", 3 },       { 0x0c, 0.01, 0, "V", 2 },
  { 0x0d, 0.00390625, 0, "mA", 3 }, { 0x0e, 0.001, 0, "A", 3 },       { 0x0f, 0.01, 0, "A", 2 },
  { 0x10, 1, 0, "ms", 0 },          { 0x11, 100, 0, "ms", 0 },        { 0x12, 1, 0, "s", 0 },
  { 0x13, 1, 0, "mΩ", 0 },          { 0x14, 1, 0, "Ω", 0 },           { 0x15, 1, 0, "kΩ", 0 },
  { 0x16, 0.1, -40, "°C", 1 },      { 0x17, 0.01, 0, "kPa", 2 },      { 0x18, 0.0117, 0, "kPa", 3 },
  { 0x19, 0.079, 0, "kPa", 2 },     { 0x1a, 1, 0, "kPa", 0 },         { 0x1b, 10, 0, "kPa", 0 },
  { 0x1c, 0.01, 0, "°", 2 },        { 0x1d, 0.5, 0, "°", 1 },         { 0x1e, 0.0000305, 0, "λ", 4 },
  { 0x1f, 0.05, 0, "", 2 },         { 0x20, 0.0039062, 0, "", 4 },    { 0x21, 1, 0, "mHz", 0 },
  { 0x22, 1, 0, "Hz", 0 },          { 0x23, 1, 0, "kHz", 0 },         { 0x24, 1, 0, "", 0 },
  { 0x25, 1, 0, "km", 0 },          { 0x26, 0.1, 0, "mV/ms", 1 },     { 0x27, 0.01, 0, "g/s", 2 },
  { 0x28, 1, 0, "g/s", 0 },         { 0x29, 0.25, 0, "Pa/s", 2 },     { 0x2a, 0.001, 0, "kg/h", 3 },
  { 0x2b, 1, 0, "", 0 },            { 0x2c, 0.01, 0, "g/cyl", 2 },    { 0x2d, 0.01, 0, "mg/stroke", 2 },
  { 0x2e, 1, 0, "", 0 },            { 0x2f, 0.01, 0, "%", 2 },        { 0x30, 0.001526, 0, "%", 3 },
  { 0x31, 0.001, 0, "L", 3 },       { 0x32, 0.0007747, 0, "mm", 4 },  { 0x33, 0.00024414, 0, "λ", 5 },
  { 0x34, 1, 0, "min", 0 },         { 0x35, 10, 0, "ms", 0 },         { 0x36, 0.01, 0, "g", 2 },
  { 0x37, 0.1, 0, "g", 1 },         { 0x38, 1, 0, "g", 0 },           { 0x39, 0.01, -327.68, "%", 2 },
  { 0x3a, 0.001, 0, "g", 3 },       { 0x3b, 0.0001, 0, "g", 4 },      { 0x3c, 0.1, 0, "µs", 1 },
  { 0x3d, 0.01, 0, "mA", 2 },       { 0x3e, 0.00006103516, 0, "mm²", 5 }, { 0x3f, 0.01, 0, "Pa", 2 },
  { 0x81, 1, 0, "", 0 },            { 0x82, 0.1, 0, "", 1 },          { 0x83, 0.01, 0, "", 2 },
  { 0x84, 0.001, 0, "", 3 },        { 0x85, 0.0000305, 0, "", 5 },    { 0x86, 0.000305, 0, "", 4 },
  { 0x8a, 0.122, 0, "mV", 1 },      { 0x8b, 0.001, 0, "V", 3 },       { 0x8c, 0.01, 0, "V", 2 },
  { 0x8d, 0.00390625, 0, "mA", 3 }, { 0x8e, 0.001, 0, "A", 3 },       { 0x90, 1, 0, "ms", 0 },
  { 0x96, 0.1, 0, "°C", 1 },        { 0x9c, 0.01, 0, "°", 2 },        { 0x9d, 0.5, 0, "°", 1 },
  { 0xa8, 1, 0, "g/s", 0 },         { 0xa9, 0.25, 0, "Pa/s", 2 },     { 0xad, 0.01, 0, "mg/stroke", 2 },
  { 0xae, 0.1, 0, "mg/stroke", 1 }, { 0xaf, 0.01, 0, "%", 2 },        { 0xb0, 0.003052, 0, "%", 3 },
  { 0xb1, 2, 0, "mV/s", 0 },        { 0xfc, 0.01, 0, "kPa", 2 },      { 0xfd, 0.001, 0, "kPa", 3 },
  { 0xfe, 0.25, 0, "Pa", 2 },
};

double
obd_test_scale (guint8 uasid, guint16 raw, const char **unit, int *digits)
{
  for (guint i = 0; i < G_N_ELEMENTS (uas); i++)
    if (uas[i].id == uasid) {
      double v = uasid >= 0x80 ? (double) (gint16) raw : (double) raw;
      if (unit)
        *unit = uas[i].unit;
      if (digits)
        *digits = uas[i].digits;
      return v * uas[i].scale + uas[i].offset;
    }
  if (unit)
    *unit = "";
  if (digits)
    *digits = 0;
  return raw;
}

GArray *
obd_tests_parse (const guint8 *d, gsize n)
{
  GArray *out = g_array_new (FALSE, TRUE, sizeof (ObdTestResult));

  for (gsize i = 0; i + 9 <= n; i += 9) {
    ObdTestResult r = { .mid = d[i], .tid = d[i + 1], .uasid = d[i + 2] };
    guint16 v = d[i + 3] << 8 | d[i + 4], lo = d[i + 5] << 8 | d[i + 6], hi = d[i + 7] << 8 | d[i + 8];
    r.value = obd_test_scale (r.uasid, v, &r.unit, &r.digits);
    r.min = obd_test_scale (r.uasid, lo, NULL, NULL);
    r.max = obd_test_scale (r.uasid, hi, NULL, NULL);
    r.passed = r.value >= r.min && r.value <= r.max;
    g_array_append_val (out, r);
  }
  return out;
}

char *
obd_test_mid_name (guint8 mid)
{
  static const char *const sensors[] = { "B1S1", "B1S2", "B1S3", "B1S4", "B2S1", "B2S2", "B2S3", "B2S4",
                                         "B3S1", "B3S2", "B3S3", "B3S4", "B4S1", "B4S2", "B4S3", "B4S4" };

  if (mid >= 0x01 && mid <= 0x10)
    return g_strdup_printf (_("Oxygen sensor monitor %s"), sensors[mid - 0x01]);
  if (mid >= 0x21 && mid <= 0x24)
    return g_strdup_printf (_("Catalyst monitor, bank %d"), mid - 0x20);
  if (mid >= 0x31 && mid <= 0x34)
    return g_strdup_printf (_("EGR monitor, bank %d"), mid - 0x30);
  if (mid >= 0x35 && mid <= 0x38)
    return g_strdup_printf (_("VVT monitor, bank %d"), mid - 0x34);
  if (mid == 0x39)
    return g_strdup (_("Evaporative system monitor, cap off"));
  if (mid >= 0x3a && mid <= 0x3c)
    return g_strdup_printf (_("Evaporative system monitor, %s leak"),
                            mid == 0x3a ? "0.090\"" : mid == 0x3b ? "0.040\"" : "0.020\"");
  if (mid == 0x3d)
    return g_strdup (_("Purge flow monitor"));
  if (mid >= 0x41 && mid <= 0x50)
    return g_strdup_printf (_("Oxygen sensor heater monitor %s"), sensors[mid - 0x41]);
  if (mid >= 0x61 && mid <= 0x64)
    return g_strdup_printf (_("Heated catalyst monitor, bank %d"), mid - 0x60);
  if (mid >= 0x71 && mid <= 0x74)
    return g_strdup_printf (_("Secondary air monitor %d"), mid - 0x70);
  if (mid >= 0x81 && mid <= 0x84)
    return g_strdup_printf (_("Fuel system monitor, bank %d"), mid - 0x80);
  if (mid >= 0x85 && mid <= 0x86)
    return g_strdup_printf (_("Boost pressure control monitor, bank %d"), mid - 0x84);
  if (mid >= 0x90 && mid <= 0x91)
    return g_strdup_printf (_("NOx adsorber monitor, bank %d"), mid - 0x8f);
  if (mid >= 0x98 && mid <= 0x99)
    return g_strdup_printf (_("NOx catalyst monitor, bank %d"), mid - 0x97);
  if (mid == 0xa1)
    return g_strdup (_("Misfire monitor, general data"));
  if (mid >= 0xa2 && mid <= 0xad)
    return g_strdup_printf (_("Misfire monitor, cylinder %d"), mid - 0xa1);
  if (mid >= 0xb0 && mid <= 0xb1)
    return g_strdup_printf (_("Particulate filter monitor, bank %d"), mid - 0xaf);
  return g_strdup_printf (_("Monitor $%02X"), mid);
}

char *
obd_test_tid_name (guint8 mid, guint8 tid)
{
  static const char *const o2[] = {
    NULL,
    N_("Rich to lean sensor threshold voltage"),
    N_("Lean to rich sensor threshold voltage"),
    N_("Low sensor voltage for switch time"),
    N_("High sensor voltage for switch time"),
    N_("Rich to lean switch time"),
    N_("Lean to rich switch time"),
    N_("Minimum sensor voltage in the test"),
    N_("Maximum sensor voltage in the test"),
    N_("Time between sensor transitions"),
    N_("Sensor period"),
    N_("Misfire counts, average of the last ten drive cycles"),
    N_("Misfire counts, last or current drive cycle"),
  };

  if (tid >= 0x01 && tid < G_N_ELEMENTS (o2))
    return g_strdup (_(o2[tid]));
  return g_strdup_printf (_("Test $%02X"), tid);
}
