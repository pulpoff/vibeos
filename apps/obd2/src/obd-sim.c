/* An ELM327 adapter with a car behind it (obd-sim.h) */
#include "obd-sim.h"

#include <math.h>
#include <string.h>

#define VIN "VBDEM0CAR1N123456"
#define ENGINE_CAN 0x7e8
#define TRANS_CAN  0x7e9
#define ENGINE_K   0x10
#define TRANS_K    0x18

struct _ObdSim {
  ObdSimOptions o;
  /* the adapter's settings */
  gboolean echo, linefeeds, spaces, headers;
  int      protocol;          /* AT SP: 0 automatic */
  gboolean found;             /* the automatic search has found the car's */
  GString *line;              /* what has come of the line being typed */
  /* the car's codes */
  gboolean stored, pending;   /* cleared by service 04 */
  guint    requests;
};

ObdSim *
obd_sim_new (const ObdSimOptions *options)
{
  ObdSim *sim = g_new0 (ObdSim, 1);

  if (options)
    sim->o = *options;
  if (!sim->o.protocol)
    sim->o.protocol = OBD_PROTO_CAN_11_500;
  sim->echo = sim->linefeeds = sim->spaces = TRUE;
  sim->line = g_string_new (NULL);
  sim->stored = sim->pending = !sim->o.no_codes;
  return sim;
}

void
obd_sim_free (ObdSim *sim)
{
  if (!sim)
    return;
  g_string_free (sim->line, TRUE);
  g_free (sim);
}

const char *
obd_sim_vin (void)
{
  return VIN;
}

guint
obd_sim_requests (ObdSim *sim)
{
  return sim->requests;
}

/* ---- the car ---- */

/* the drive, a minute long: (time s, speed km/h) points, straight lines between them */
static const double drive[][2] = {
  { 0, 0 }, { 8, 0 }, { 12, 30 }, { 16, 60 }, { 20, 100 }, { 35, 100 }, { 45, 50 }, { 52, 50 }, { 60, 0 },
};

double
obd_sim_speed (ObdSim *sim, double now)
{
  double t = fmod (MAX (now, 0), 60);

  for (guint i = 1; i < G_N_ELEMENTS (drive); i++)
    if (t <= drive[i][0]) {
      double f = (t - drive[i - 1][0]) / (drive[i][0] - drive[i - 1][0]);
      double v = drive[i - 1][1] + f * (drive[i][1] - drive[i - 1][1]);
      /* a little life at a steady speed */
      if (v > 0 && drive[i - 1][1] == drive[i][1])
        v += 1.5 * sin (now * 0.9);
      return MAX (v, 0);
    }
  return 0;
}

/* how hard it is speeding up: 1 away, 0 steady, -1 slowing */
static double
effort (double now)
{
  double t = fmod (MAX (now, 0), 60);

  for (guint i = 1; i < G_N_ELEMENTS (drive); i++)
    if (t <= drive[i][0])
      return drive[i][1] > drive[i - 1][1] ? 1 : drive[i][1] < drive[i - 1][1] ? -1 : 0;
  return 0;
}

double
obd_sim_rpm (ObdSim *sim, double now)
{
  static const double per_kmh[] = { 0, 110, 62, 42, 32, 26, 22 };
  double v = obd_sim_speed (sim, now);
  int gear = v < 18 ? 1 : v < 35 ? 2 : v < 55 ? 3 : v < 75 ? 4 : v < 95 ? 5 : 6;
  double rpm = v * per_kmh[gear];

  if (v < 3)
    return 780 + 15 * sin (now * 3);
  return MAX (rpm, 900);
}

static double
coolant (double now)
{
  return 20 + 70 * (1 - exp (-now / 90));
}

static double
load (double now)
{
  double e = effort (now);
  return e > 0 ? 72 + 6 * sin (now) : e < 0 ? 12 : obd_sim_speed (NULL, now) > 0 ? 34 + 3 * sin (now * 0.7) : 21;
}

/* ---- replies ---- */

static void
put16 (GByteArray *b, double v)
{
  guint32 x = (guint32) CLAMP (lround (v), 0, 0xffff);
  guint8 d[2] = { x >> 8, x & 0xff };
  g_byte_array_append (b, d, 2);
}

static void
put8 (GByteArray *b, double v)
{
  guint8 x = (guint8) CLAMP (lround (v), 0, 0xff);
  g_byte_array_append (b, &x, 1);
}

static void
put_bytes (GByteArray *b, const guint8 *d, gsize n)
{
  g_byte_array_append (b, d, n);
}

static const guint8 engine_pids[] = {
  0x01, 0x03, 0x04, 0x05, 0x06, 0x07, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x13, 0x14, 0x15, 0x1c, 0x1f,
  0x21, 0x2e, 0x2f, 0x30, 0x31, 0x33, 0x3c, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x49, 0x4a, 0x4c, 0x4d,
  0x4e, 0x51, 0x5c, 0xa6,
};
static const guint8 trans_pids[] = { 0x01, 0xa4 };
static const guint8 freeze_pids[] = { 0x02, 0x04, 0x05, 0x06, 0x07, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x11 };

static gboolean
has (const guint8 *set, gsize n, guint8 pid)
{
  for (gsize i = 0; i < n; i++)
    if (set[i] == pid)
      return TRUE;
  return FALSE;
}

/* the four bytes a support PID has for `set`: bit 7 of the first is base + 1, the last bit says the next range has
 * some */
static void
support (GByteArray *b, const guint8 *set, gsize n, guint8 base)
{
  guint32 bits = 0;
  for (gsize i = 0; i < n; i++)
    if (set[i] > base && set[i] <= base + 0x20)
      bits |= 1u << (32 - (set[i] - base));
  for (gsize i = 0; i < n; i++)
    if (set[i] > base + 0x20)
      bits |= 1;
  guint8 d[4] = { bits >> 24, bits >> 16, bits >> 8, bits };
  put_bytes (b, d, 4);
}

static gboolean
pid_supported (const guint8 *set, gsize n, guint8 pid)
{
  if (pid % 0x20 == 0) {
    /* a support PID is there when it is the first or the one before says the range has some */
    for (gsize i = 0; i < n; i++)
      if (set[i] > pid)
        return TRUE;
    return pid == 0;
  }
  return has (set, n, pid);
}

/* one PID of service 01 (or 02, for the freeze frame: its values when the code was set), its data bytes */
static gboolean
pid_data (ObdSim *sim, gboolean engine, guint8 pid, double now, gboolean freeze, GByteArray *b)
{
  const guint8 *set = engine ? engine_pids : trans_pids;
  gsize n = engine ? G_N_ELEMENTS (engine_pids) : G_N_ELEMENTS (trans_pids);
  double v = obd_sim_speed (sim, now), rpm = obd_sim_rpm (sim, now), ld = load (now);

  if (freeze) {
    if (!engine || !sim->stored)
      return FALSE;
    if (pid == 0x00) {
      support (b, freeze_pids, G_N_ELEMENTS (freeze_pids), 0);
      return TRUE;
    }
    if (!has (freeze_pids, G_N_ELEMENTS (freeze_pids), pid))
      return FALSE;
    /* the moment cylinder 1 misfired: warm, at 2400 rpm and 64 km/h */
    v = 64, rpm = 2400, ld = 58;
    now = 400;
    if (pid == 0x02) {
      guint8 d[2] = { 0x03, 0x01 };
      put_bytes (b, d, 2);
      return TRUE;
    }
  } else if (!pid_supported (set, n, pid)) {
    return FALSE;
  }
  if (pid % 0x20 == 0) {
    support (b, set, n, pid);
    return TRUE;
  }
  switch (pid) {
  case 0x01: {
    /* the light and the count, a spark engine, every monitor there; EVAP not yet complete */
    int count = engine ? (sim->stored ? 2 : 0) : (sim->stored ? 1 : 0);
    guint8 d[4] = { (guint8) ((sim->stored ? 0x80 : 0) | count), 0x07, 0xe5, sim->stored ? 0x04 : 0x00 };
    if (!engine)
      d[0] = count, d[1] = 0x04, d[2] = 0x00, d[3] = 0x00;
    put_bytes (b, d, 4);
    return TRUE;
  }
  case 0x41: {
    guint8 d[4] = { 0x00, 0x07, 0xe5, 0xa4 };
    put_bytes (b, d, 4);
    return TRUE;
  }
  case 0x03: { guint8 d[2] = { effort (now) < 0 ? 0x04 : 0x02, 0x00 }; put_bytes (b, d, 2); return TRUE; }
  case 0x04: put8 (b, ld * 2.55); return TRUE;
  case 0x05: put8 (b, (freeze ? 88 : coolant (now)) + 40); return TRUE;
  case 0x06: put8 (b, 128 + 128 * (3 * sin (now * 2.1)) / 100); return TRUE;
  case 0x07: put8 (b, 128 + 128 * 2.3 / 100); return TRUE;
  case 0x0b: put8 (b, 30 + ld * 0.85); return TRUE;
  case 0x0c: put16 (b, rpm * 4); return TRUE;
  case 0x0d: put8 (b, v); return TRUE;
  case 0x0e: put8 (b, (12 + 4 * sin (now) + 64) * 2); return TRUE;
  case 0x0f: put8 (b, 26 + 40); return TRUE;
  case 0x10: put16 (b, rpm * ld * 1.6 / 120 * 1.2 / 100 * 100); return TRUE;
  case 0x11: put8 (b, (effort (now) > 0 ? 55 : v > 0 ? 22 : 14) * 2.55); return TRUE;
  case 0x13: put8 (b, 0x03); return TRUE;
  case 0x14: {
    guint8 d[2] = { (guint8) ((0.5 + 0.4 * sin (now * 6.3)) * 200), (guint8) (128 + 128 * 1.5 / 100) };
    put_bytes (b, d, 2);
    return TRUE;
  }
  case 0x15: { guint8 d[2] = { (guint8) (0.68 * 200), 0xff }; put_bytes (b, d, 2); return TRUE; }
  case 0x1c: put8 (b, 6); return TRUE;
  case 0x1f: put16 (b, now); return TRUE;
  case 0x21: put16 (b, sim->stored ? 37 : 0); return TRUE;
  case 0x2e: put8 (b, 18 * 2.55); return TRUE;
  case 0x2f: put8 (b, (62 - now * 0.002) * 2.55); return TRUE;
  case 0x30: put8 (b, sim->stored ? 12 : 0); return TRUE;
  case 0x31: put16 (b, sim->stored ? 412 : 0); return TRUE;
  case 0x33: put8 (b, 101); return TRUE;
  case 0x3c: put16 (b, (420 + 2.2 * ld + 40) * 10); return TRUE;
  case 0x42: put16 (b, (rpm > 0 ? 14.1 : 12.6) * 1000); return TRUE;
  case 0x43: put16 (b, ld * 0.9 * 2.55); return TRUE;
  case 0x44: put16 (b, 1.0 / (2.0 / 65536)); return TRUE;
  case 0x45: put8 (b, (effort (now) > 0 ? 48 : 10) * 2.55); return TRUE;
  case 0x46: put8 (b, 18 + 40); return TRUE;
  case 0x47: put8 (b, (effort (now) > 0 ? 58 : 18) * 2.55); return TRUE;
  case 0x49: put8 (b, (effort (now) > 0 ? 62 : v > 0 ? 24 : 15) * 2.55); return TRUE;
  case 0x4a: put8 (b, (effort (now) > 0 ? 31 : v > 0 ? 12 : 7.5) * 2.55); return TRUE;
  case 0x4c: put8 (b, (effort (now) > 0 ? 50 : 16) * 2.55); return TRUE;
  case 0x4d: put16 (b, sim->stored ? 95 : 0); return TRUE;
  case 0x4e: put16 (b, sim->stored ? 1440 : (guint) (now / 60)); return TRUE;
  case 0x51: put8 (b, 1); return TRUE;
  case 0x5c: put8 (b, coolant (now) - 4 + 40); return TRUE;
  case 0xa4: {
    int gear = v < 1 ? 0 : v < 18 ? 1 : v < 35 ? 2 : v < 55 ? 3 : v < 75 ? 4 : v < 95 ? 5 : 6;
    guint8 d[4] = { 0x02, (guint8) (gear << 4), 0, 0 };
    put_bytes (b, d, 4);
    return TRUE;
  }
  case 0xa6: {
    guint32 km10 = (guint32) (1234567 + now * 0.3);
    guint8 d[4] = { km10 >> 24, km10 >> 16, km10 >> 8, km10 };
    put_bytes (b, d, 4);
    return TRUE;
  }
  default:
    return FALSE;
  }
}

/* service 06's test results for one monitor (CAN): MID, then each test's TID, unit and scaling, value, min, max */
static gboolean
mid_data (ObdSim *sim, guint8 mid, double now, GByteArray *b)
{
  static const guint8 mids[] = { 0x01, 0x02, 0x21, 0xa1, 0xa2, 0xa3, 0xa4, 0xa5 };
  struct { guint8 mid, tid, uas; guint16 value, min, max; } tests[] = {
    { 0x01, 0x01, 0x0a, 3690, 3072, 4096 },     /* rich to lean switch threshold, 0.122 mV units */
    { 0x01, 0x05, 0x10, 75, 0, 200 },           /* rich to lean switch time, ms */
    { 0x01, 0x06, 0x10, 82, 0, 200 },           /* lean to rich switch time */
    { 0x02, 0x07, 0x0a, 1100, 0, 3280 },        /* the minimum voltage in the test */
    { 0x02, 0x08, 0x0a, 5980, 4920, 0xffff },   /* the maximum */
    { 0x21, 0x80, 0x20, (guint16) (sim->stored ? 0x90 : 0x40), 0x00, 0x80 },  /* catalyst: failing while P0420 is */
    { 0xa1, 0x0b, 0x24, 0, 0, 0xffff },
    { 0xa1, 0x0c, 0x24, 0, 0, 0xffff },
    { 0xa2, 0x0b, 0x24, (guint16) (sim->stored ? 7 : 0), 0, 0xffff },
    { 0xa2, 0x0c, 0x24, (guint16) (sim->stored ? 18 : 0), 0, 0xffff },
    { 0xa3, 0x0b, 0x24, 0, 0, 0xffff },
    { 0xa3, 0x0c, 0x24, 0, 0, 0xffff },
    { 0xa4, 0x0b, 0x24, 0, 0, 0xffff },
    { 0xa4, 0x0c, 0x24, 1, 0, 0xffff },
    { 0xa5, 0x0b, 0x24, 0, 0, 0xffff },
    { 0xa5, 0x0c, 0x24, 0, 0, 0xffff },
  };
  gboolean any = FALSE;

  if (mid % 0x20 == 0) {
    support (b, mids, G_N_ELEMENTS (mids), mid);
    for (guint i = 0; i < G_N_ELEMENTS (mids); i++)
      any |= mids[i] > mid;
    return mid == 0 || any;
  }
  for (guint i = 0; i < G_N_ELEMENTS (tests); i++) {
    if (tests[i].mid != mid)
      continue;
    /* each test's record: MID, TID, unit and scaling, value, minimum, maximum */
    guint8 d[9] = { mid, tests[i].tid, tests[i].uas, tests[i].value >> 8, tests[i].value, tests[i].min >> 8,
                    tests[i].min, tests[i].max >> 8, tests[i].max };
    put_bytes (b, d, 9);
    any = TRUE;
  }
  return any;
}

/* ---- framing ---- */

static void
eol (ObdSim *sim, GString *out)
{
  g_string_append (out, sim->linefeeds ? "\r\n" : "\r");
}

static void
hex_line (ObdSim *sim, GString *out, const char *header, const guint8 *d, gsize n)
{
  if (header) {
    g_string_append (out, header);
    if (sim->spaces)
      g_string_append_c (out, ' ');
  }
  for (gsize i = 0; i < n; i++)
    g_string_append_printf (out, sim->spaces && i + 1 < n ? "%02X " : "%02X", d[i]);
  eol (sim, out);
}

/* one ECU's message as the adapter shows it */
static void
frame_out (ObdSim *sim, GString *out, gboolean engine, const guint8 *msg, gsize len, int number)
{
  if (obd_proto_is_can (sim->o.protocol)) {
    char id[16];
    gboolean b29 = obd_proto_is_29bit (sim->o.protocol);
    if (b29)
      g_snprintf (id, sizeof id, sim->spaces ? "18 DA F1 %02X" : "18DAF1%02X", engine ? 0x10 : 0x18);
    else
      g_snprintf (id, sizeof id, "%03X", engine ? ENGINE_CAN : TRANS_CAN);
    if (len <= 7) {
      guint8 f[8] = { (guint8) len };
      memcpy (f + 1, msg, len);
      if (sim->headers)
        hex_line (sim, out, id, f, sim->o.padded ? 8 : len + 1);
      else
        hex_line (sim, out, NULL, msg, len);
      return;
    }
    if (!sim->headers)
      g_string_append_printf (out, "%03X", (guint) len), eol (sim, out);
    gsize at = 0;
    for (int seq = 0; at < len; seq++) {
      guint8 f[8] = { 0 };
      gsize take, first = seq == 0;
      if (first) {
        f[0] = 0x10 | (len >> 8);
        f[1] = len & 0xff;
        take = MIN (6, len);
        memcpy (f + 2, msg, take);
      } else {
        f[0] = 0x20 | (seq & 0x0f);
        take = MIN (7, len - at);
        memcpy (f + 1, msg + at, take);
      }
      if (sim->headers) {
        hex_line (sim, out, id, f, sim->o.padded ? 8 : take + (first ? 2 : 1));
      } else {
        g_string_append_printf (out, sim->spaces ? "%X: " : "%X:", seq & 0x0f);
        hex_line (sim, out, NULL, first ? f + 2 : f + 1, take);
      }
      at += take;
    }
    return;
  }
  /* an older bus: a header of three bytes, the message, a checksum */
  {
    guint8 f[16] = { 0x48, 0x6b, engine ? ENGINE_K : TRANS_K };
    gsize n = MIN (len, 11);
    guint8 sum = 0;
    memcpy (f + 3, msg, n);
    for (gsize i = 0; i < n + 3; i++)
      sum += f[i];
    f[n + 3] = sum;
    if (sim->headers)
      hex_line (sim, out, NULL, f, n + 4);
    else
      hex_line (sim, out, NULL, msg, n);
  }
  (void) number;
}

/* ---- requests ---- */

static gboolean
reply_ecu (ObdSim *sim, gboolean engine, const guint8 *req, gsize n, double now, GString *out)
{
  g_autoptr (GByteArray) msg = g_byte_array_new ();
  gboolean can = obd_proto_is_can (sim->o.protocol);
  guint8 service = req[0];
  guint8 head[2] = { service | 0x40, 0 };

  switch (service) {
  case 0x01:
    if (n < 2)
      return FALSE;
    put_bytes (msg, head, 1);
    /* CAN answers up to six PIDs in one request; an older bus only the first */
    for (gsize i = 1; i < (can ? MIN (n, 7) : 2); i++) {
      g_autoptr (GByteArray) d = g_byte_array_new ();
      if (pid_data (sim, engine, req[i], now, FALSE, d)) {
        put_bytes (msg, &req[i], 1);
        put_bytes (msg, d->data, d->len);
      }
    }
    if (msg->len == 1)
      return FALSE;
    break;
  case 0x02: {
    g_autoptr (GByteArray) d = g_byte_array_new ();
    if (n < 2 || (n >= 3 && req[2] != 0) || !pid_data (sim, engine, req[1], now, TRUE, d))
      return FALSE;
    guint8 h[3] = { 0x42, req[1], 0x00 };
    put_bytes (msg, h, 3);
    put_bytes (msg, d->data, d->len);
    break;
  }
  case 0x03: case 0x07: case 0x0a: {
    g_autoptr (GByteArray) codes = g_byte_array_new ();
    if (engine && service == 0x03 && sim->stored) {
      guint8 c[] = { 0x03, 0x01, 0x04, 0x20 };          /* P0301, P0420 */
      put_bytes (codes, c, sizeof c);
    } else if (!engine && service == 0x03 && sim->stored) {
      guint8 c[] = { 0x07, 0x15 };                      /* P0715 */
      put_bytes (codes, c, sizeof c);
    } else if (engine && service == 0x07 && sim->pending) {
      guint8 c[] = { 0x01, 0x71 };                      /* P0171 */
      put_bytes (codes, c, sizeof c);
    } else if (engine && service == 0x0a && !sim->o.no_codes) {
      guint8 c[] = { 0x04, 0x20 };                      /* P0420 stays until the catalyst passes */
      put_bytes (codes, c, sizeof c);
    }
    if (!engine && service != 0x03)
      return FALSE;
    if (can) {
      guint8 h[2] = { service | 0x40, (guint8) (codes->len / 2) };
      put_bytes (msg, h, 2);
      put_bytes (msg, codes->data, codes->len);
      break;
    }
    /* an older bus: three codes a message, padded with 0000; none still says so */
    for (gsize at = 0; at < MAX (codes->len, 1); at += 6) {
      guint8 m[7] = { service | 0x40 };
      memcpy (m + 1, codes->data + at, MIN (6, codes->len - at));
      frame_out (sim, out, engine, m, 7, 0);
    }
    return TRUE;
  }
  case 0x04:
    if (engine) {
      sim->stored = sim->pending = FALSE;
    }
    put_bytes (msg, head, 1);
    break;
  case 0x06:
    if (!can || n < 2 || !engine)
      return FALSE;
    put_bytes (msg, head, 1);
    {
      g_autoptr (GByteArray) d = g_byte_array_new ();
      if (!mid_data (sim, req[1], now, d))
        return FALSE;
      if (req[1] % 0x20 == 0)
        put_bytes (msg, &req[1], 1);     /* a support MID: "46 00" and its four bytes */
      put_bytes (msg, d->data, d->len);
    }
    break;
  case 0x09: {
    static const guint8 infos[] = { 0x02, 0x04, 0x06, 0x0a };
    static const guint8 legacy_infos[] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x09, 0x0a };
    g_autoptr (GByteArray) d = g_byte_array_new ();
    guint8 items = 1;
    if (n < 2)
      return FALSE;
    if (req[1] == 0x00) {
      put_bytes (msg, (guint8[]) { 0x49, 0x00 }, 2);
      if (!can)
        put_bytes (msg, (guint8[]) { 0x01 }, 1);
      if (engine)
        support (msg, can ? infos : legacy_infos, can ? G_N_ELEMENTS (infos) : G_N_ELEMENTS (legacy_infos), 0);
      else
        support (msg, (guint8[]) { 0x0a }, 1, 0);
      if (!can) {
        frame_out (sim, out, engine, msg->data, msg->len, 0);
        return TRUE;
      }
      break;
    }
    switch (req[1]) {
    case 0x02:
      if (!engine)
        return FALSE;
      if (!can)
        put_bytes (d, (guint8[]) { 0, 0, 0 }, 3);
      put_bytes (d, (const guint8 *) VIN, 17);
      break;
    case 0x04: {
      char cal[16] = "VIBEOBD2SIM0001";
      if (!engine)
        return FALSE;
      put_bytes (d, (const guint8 *) cal, 16);
      break;
    }
    case 0x06:
      if (!engine)
        return FALSE;
      put_bytes (d, (guint8[]) { 0x1a, 0x2b, 0x3c, 0x4d }, 4);
      break;
    case 0x0a: {
      char name[20] = { 0 };
      memcpy (name, engine ? "ECM\0-EngineControl" : "TCM\0-TransmissionCtl", engine ? 18 : 20);
      put_bytes (d, (const guint8 *) name, 20);
      break;
    }
    case 0x01: case 0x03: case 0x05:
      /* how many messages the VIN, the calibration ID and its check number take on an older bus */
      if (can || !engine)
        return FALSE;
      put_bytes (msg, (guint8[]) { 0x49, req[1], req[1] == 0x01 ? 5 : req[1] == 0x03 ? 4 : 1 }, 3);
      frame_out (sim, out, engine, msg->data, msg->len, 0);
      return TRUE;
    default:
      return FALSE;
    }
    if (can) {
      put_bytes (msg, (guint8[]) { 0x49, req[1], items }, 3);
      put_bytes (msg, d->data, d->len);
      break;
    }
    /* an older bus: numbered messages of four bytes */
    for (gsize at = 0, k = 1; at < d->len; at += 4, k++) {
      guint8 m[7] = { 0x49, req[1], (guint8) k };
      memcpy (m + 3, d->data + at, MIN (4, d->len - at));
      frame_out (sim, out, engine, m, 7, (int) k);
    }
    return TRUE;
  }
  default:
    return FALSE;
  }
  frame_out (sim, out, engine, msg->data, msg->len, 0);
  return TRUE;
}

static char *
reply_at (ObdSim *sim, const char *cmd, guint *delay)
{
  const char *version = sim->o.clone ? "ELM327 v2.1" : "ELM327 v1.5";
  char eolstr[3] = { '\r', sim->linefeeds ? '\n' : 0, 0 };

  if (!strcmp (cmd, "Z") || !strcmp (cmd, "WS") || !strcmp (cmd, "D")) {
    if (strcmp (cmd, "D")) {
      sim->echo = sim->linefeeds = sim->spaces = TRUE;
      sim->headers = FALSE;
      sim->protocol = 0;
      sim->found = FALSE;
      *delay = !strcmp (cmd, "Z") ? 600 : 300;
      return g_strdup_printf ("%s%s%s", eolstr, version, eolstr);
    }
    sim->headers = FALSE;
    sim->spaces = sim->echo = TRUE;
    return g_strdup ("OK");
  }
  if (!strcmp (cmd, "I"))
    return g_strdup (version);
  if (!strcmp (cmd, "@1"))
    return g_strdup ("OBDII to RS232 Interpreter");
  if (!strcmp (cmd, "RV"))
    return g_strdup ("14.1V");
  if (cmd[0] && strchr ("ELSH", cmd[0]) && (cmd[1] == '0' || cmd[1] == '1') && !cmd[2]) {
    gboolean on = cmd[1] == '1';
    switch (cmd[0]) {
    case 'E': sim->echo = on; break;
    case 'L': sim->linefeeds = on; break;
    case 'S': sim->spaces = on; break;
    case 'H': sim->headers = on; break;
    }
    return g_strdup ("OK");
  }
  if ((g_str_has_prefix (cmd, "SP") || g_str_has_prefix (cmd, "TP")) && strlen (cmd) >= 3) {
    const char *p = cmd + 2;
    if (*p == 'A')
      p++;
    if (!g_ascii_isxdigit (*p) || p[1])
      return g_strdup ("?");
    sim->protocol = g_ascii_xdigit_value (*p);
    sim->found = FALSE;
    return g_strdup ("OK");
  }
  if (!strcmp (cmd, "DPN")) {
    if (sim->protocol == 0)
      return g_strdup_printf ("A%X", sim->found ? sim->o.protocol : 0);
    return g_strdup_printf ("%X", sim->protocol);
  }
  if (!strcmp (cmd, "DP")) {
    if (sim->o.clone)
      return g_strdup ("?");
    int p = sim->protocol ? sim->protocol : sim->found ? (int) sim->o.protocol : 0;
    return g_strdup_printf ("%s%s", sim->protocol == 0 ? "AUTO, " : "", p ? obd_proto_name (p) : "");
  }
  if (!strcmp (cmd, "AT2") && sim->o.clone)
    return g_strdup ("?");
  if (g_str_has_prefix (cmd, "AT") || g_str_has_prefix (cmd, "ST") || g_str_has_prefix (cmd, "CAF")
      || g_str_has_prefix (cmd, "SH") || g_str_has_prefix (cmd, "CRA") || g_str_has_prefix (cmd, "M")
      || g_str_has_prefix (cmd, "PC") || g_str_has_prefix (cmd, "FC") || g_str_has_prefix (cmd, "CEA")
      || g_str_has_prefix (cmd, "AL") || g_str_has_prefix (cmd, "CFC") || g_str_has_prefix (cmd, "R"))
    return g_strdup ("OK");
  return g_strdup ("?");
}

char *
obd_sim_command (ObdSim *sim, const char *line, double now, guint *delay_ms)
{
  g_autoptr (GString) out = g_string_new (NULL);
  g_autofree char *cmd = NULL;
  guint delay = 40;

  /* the command, upper case, without spaces */
  {
    GString *c = g_string_new (NULL);
    for (const char *s = line; *s; s++)
      if (*s != ' ' && *s != '\t' && *s != '\n')
        g_string_append_c (c, g_ascii_toupper (*s));
    cmd = g_string_free (c, FALSE);
  }
  if (sim->echo)
    g_string_append_printf (out, "%s\r", line);

  if (!*cmd) {
    /* an empty line repeats the last command on a real one; here it says nothing */
  } else if (g_str_has_prefix (cmd, "AT")) {
    g_autofree char *r = reply_at (sim, cmd + 2, &delay);
    g_string_append (out, r);
    eol (sim, out);
  } else {
    /* an OBD request: hex digits; an odd last digit is how many replies to wait for */
    g_autoptr (GByteArray) req = g_byte_array_new ();
    gsize len = strlen (cmd);
    gboolean ok = len >= 2;
    for (gsize i = 0; ok && i + 1 < len; i += 2) {
      if (!g_ascii_isxdigit (cmd[i]) || !g_ascii_isxdigit (cmd[i + 1]))
        ok = FALSE;
      else {
        guint8 b = g_ascii_xdigit_value (cmd[i]) << 4 | g_ascii_xdigit_value (cmd[i + 1]);
        g_byte_array_append (req, &b, 1);
      }
    }
    if (len % 2 == 1 && !g_ascii_isxdigit (cmd[len - 1]))
      ok = FALSE;
    if (!ok || req->len == 0) {
      g_string_append (out, "?");
      eol (sim, out);
    } else if (sim->protocol != 0 && sim->protocol != (int) sim->o.protocol) {
      g_string_append (out, obd_proto_is_can (sim->protocol) ? "CAN ERROR" : "BUS INIT: ...ERROR");
      eol (sim, out);
      delay = 1200;
    } else {
      gboolean any;
      sim->requests++;
      if (sim->protocol == 0 && !sim->found) {
        g_string_append (out, "SEARCHING...");
        eol (sim, out);
        sim->found = TRUE;
        delay = obd_proto_is_can (sim->o.protocol) ? 900 : 2500;
      }
      any = reply_ecu (sim, TRUE, req->data, req->len, now, out);
      if (sim->o.transmission)
        any |= reply_ecu (sim, FALSE, req->data, req->len, now, out);
      if (!any) {
        g_string_append (out, "NO DATA");
        eol (sim, out);
      }
      if (!obd_proto_is_can (sim->o.protocol))
        delay += 60;
    }
  }
  /* the prompt, after an empty line */
  g_string_append (out, "\r>");
  if (delay_ms)
    *delay_ms = delay + sim->o.delay_ms;
  return g_string_free (g_steal_pointer (&out), FALSE);
}

char *
obd_sim_feed (ObdSim *sim, const char *data, gsize len, double now, guint *delay_ms)
{
  GString *replies = NULL;
  guint total = 0;

  for (gsize i = 0; i < len; i++) {
    char c = data[i];
    if (c == '\r') {
      guint d = 0;
      g_autofree char *r = obd_sim_command (sim, sim->line->str, now, &d);
      if (!replies)
        replies = g_string_new (NULL);
      g_string_append (replies, r);
      total += d;
      g_string_truncate (sim->line, 0);
    } else if (c != '\n' && c != 0) {
      g_string_append_c (sim->line, c);
    }
  }
  if (delay_ms)
    *delay_ms = total;
  return replies ? g_string_free (replies, FALSE) : NULL;
}
