/* An adapter's reply read into each ECU's messages (obd-frames.h) */
#include "obd-frames.h"

#include <glib/gi18n.h>
#include <string.h>

gboolean
obd_proto_is_can (ObdProto proto)
{
  return proto >= OBD_PROTO_CAN_11_500;
}

gboolean
obd_proto_is_29bit (ObdProto proto)
{
  return proto == OBD_PROTO_CAN_29_500 || proto == OBD_PROTO_CAN_29_250 || proto == OBD_PROTO_J1939;
}

const char *
obd_proto_name (ObdProto proto)
{
  static const char *const names[] = {
    [OBD_PROTO_AUTO] = "Automatic",
    [OBD_PROTO_J1850_PWM] = "SAE J1850 PWM (41.6 kbaud)",
    [OBD_PROTO_J1850_VPW] = "SAE J1850 VPW (10.4 kbaud)",
    [OBD_PROTO_ISO9141] = "ISO 9141-2 (5 baud init)",
    [OBD_PROTO_KWP_5BAUD] = "ISO 14230-4 KWP (5 baud init)",
    [OBD_PROTO_KWP_FAST] = "ISO 14230-4 KWP (fast init)",
    [OBD_PROTO_CAN_11_500] = "ISO 15765-4 CAN (11 bit, 500 kbaud)",
    [OBD_PROTO_CAN_29_500] = "ISO 15765-4 CAN (29 bit, 500 kbaud)",
    [OBD_PROTO_CAN_11_250] = "ISO 15765-4 CAN (11 bit, 250 kbaud)",
    [OBD_PROTO_CAN_29_250] = "ISO 15765-4 CAN (29 bit, 250 kbaud)",
    [OBD_PROTO_J1939] = "SAE J1939 CAN (29 bit, 250 kbaud)",
    [OBD_PROTO_USER1] = "User1 CAN (11 bit, 125 kbaud)",
    [OBD_PROTO_USER2] = "User2 CAN (11 bit, 50 kbaud)",
  };
  return proto < G_N_ELEMENTS (names) ? names[proto] : "";
}

int
obd_proto_from_dpn (const char *reply)
{
  const char *s = reply;

  while (s && g_ascii_isspace (*s))
    s++;
  if (!s || !*s)
    return -1;
  if (*s == 'A' && g_ascii_isxdigit (s[1]))
    s++;                                   /* "A6": found by the automatic search */
  if (!g_ascii_isxdigit (*s) || (s[1] && !g_ascii_isspace (s[1])))
    return -1;
  int p = g_ascii_xdigit_value (*s);
  return p >= 1 && p <= 12 ? p : -1;
}

static void
message_free (ObdMessage *m)
{
  g_free (m->data);
  g_free (m);
}

void
obd_reply_free (ObdReply *reply)
{
  if (!reply)
    return;
  g_ptr_array_unref (reply->messages);
  g_free (reply->error);
  g_free (reply);
}

static const char *const errors[] = {
  "NO DATA", "UNABLE TO CONNECT", "CAN ERROR", "BUS ERROR", "BUS BUSY", "DATA ERROR", "FB ERROR", "STOPPED",
  "BUFFER FULL", "<RX ERROR", "<DATA ERROR", "LV RESET", "ACT ALERT", "ERR", "?",
};

/* the error word a line is, or NULL; a line with ERROR in it (BUS INIT: ...ERROR) is one */
static const char *
error_word (const char *line)
{
  for (guint i = 0; i < G_N_ELEMENTS (errors); i++)
    if (g_str_has_prefix (line, errors[i]))
      return errors[i];
  return strstr (line, "ERROR") ? "BUS ERROR" : NULL;
}

/* the hex bytes of `s` with or without spaces; FALSE if anything else is in it or a byte is cut in half */
static gboolean
hex_bytes (const char *s, GByteArray *out)
{
  char hi = 0;
  gboolean half = FALSE;

  for (; *s; s++) {
    if (*s == ' ')
      continue;
    if (!g_ascii_isxdigit (*s))
      return FALSE;
    if (!half) {
      hi = *s;
      half = TRUE;
    } else {
      guint8 b = g_ascii_xdigit_value (hi) << 4 | g_ascii_xdigit_value (*s);
      g_byte_array_append (out, &b, 1);
      half = FALSE;
    }
  }
  return !half;
}

/* one ECU's long CAN message being put together */
typedef struct {
  guint32     ecu;
  GByteArray *data;
  gsize       expected;
  guint8      next;          /* the sequence number the next consecutive frame has */
  guint       index;         /* where it goes among the messages */
} Pending;

static void
add_message (GPtrArray *messages, guint32 ecu, const guint8 *data, gsize len)
{
  ObdMessage *m = g_new0 (ObdMessage, 1);
  m->ecu = ecu;
  m->data = g_memdup2 (data, len);
  m->len = len;
  g_ptr_array_add (messages, m);
}

static Pending *
pending_for (GPtrArray *pending, guint32 ecu)
{
  for (guint i = 0; i < pending->len; i++) {
    Pending *p = pending->pdata[i];
    if (p->ecu == ecu)
      return p;
  }
  return NULL;
}

static void
pending_free (Pending *p)
{
  g_byte_array_unref (p->data);
  g_free (p);
}

/* a CAN frame's bytes after the identifier: PCI first */
static void
can_frame (GPtrArray *messages, GPtrArray *pending, guint32 ecu, const guint8 *f, gsize n)
{
  Pending *p;

  if (n < 1)
    return;
  switch (f[0] >> 4) {
  case 0: {                                  /* a single frame: its length, then the message */
    gsize len = f[0] & 0x0f;
    if (len == 0 && n >= 2) {                /* CAN FD's escape: the length in the next byte */
      len = f[1];
      f++;
      n--;
    }
    if (len == 0 || len > n - 1)
      len = n - 1;
    add_message (messages, ecu, f + 1, len);
    break;
  }
  case 1: {                                  /* a first frame: 12 bits of length, then six bytes */
    if (n < 2)
      return;
    if ((p = pending_for (pending, ecu)))
      g_ptr_array_remove (pending, p);       /* an unfinished one before it is lost */
    p = g_new0 (Pending, 1);
    p->ecu = ecu;
    p->expected = (f[0] & 0x0f) << 8 | f[1];
    p->data = g_byte_array_new ();
    p->next = 1;
    g_byte_array_append (p->data, f + 2, MIN (n - 2, p->expected));
    g_ptr_array_add (pending, p);
    break;
  }
  case 2:                                    /* a consecutive frame: its sequence number, then seven bytes */
    if (!(p = pending_for (pending, ecu)) || (f[0] & 0x0f) != (p->next & 0x0f))
      return;
    p->next++;
    g_byte_array_append (p->data, f + 1, MIN (n - 1, p->expected - p->data->len));
    if (p->data->len >= p->expected) {
      add_message (messages, ecu, p->data->data, p->data->len);
      g_ptr_array_remove (pending, p);
    }
    break;
  default:                                   /* flow control: not a message */
    break;
  }
}

/* the bus a header says, for a reply before the protocol is known: "7E8 ..." 11-bit CAN, "18 DA F1 10 ..." 29-bit
 * CAN, anything else an older bus */
static ObdProto
guess_proto (const char *line, const GByteArray *bytes)
{
  if (strlen (line) > 3 && line[3] == ' ' && g_ascii_isxdigit (line[2]))
    return OBD_PROTO_CAN_11_500;
  if (bytes->len >= 6 && bytes->data[0] == 0x18 && (bytes->data[1] == 0xda || bytes->data[1] == 0xdb))
    return OBD_PROTO_CAN_29_500;
  return OBD_PROTO_ISO9141;
}

ObdReply *
obd_reply_parse (const char *text, ObdProto proto, gboolean headers, const char *request)
{
  ObdReply *reply = g_new0 (ObdReply, 1);
  g_auto (GStrv) lines = g_strsplit_set (text ? text : "", "\r\n", -1);
  g_autoptr (GPtrArray) pending = g_ptr_array_new_with_free_func ((GDestroyNotify) pending_free);
  g_autoptr (GByteArray) numbered = NULL;     /* headers off, CAN: the long message the adapter numbers */
  gsize numbered_len = 0;
  g_autofree char *echo = request ? g_strstrip (g_strdup (request)) : NULL;

  reply->messages = g_ptr_array_new_with_free_func ((GDestroyNotify) message_free);
  for (char **l = lines; *l; l++) {
    char *line = g_strstrip (*l);
    g_autoptr (GByteArray) bytes = g_byte_array_new ();
    const char *err;
    ObdProto bus = proto;

    /* what the adapter says of itself: not data */
    while (*line == '>')
      line++;
    if (!*line || g_str_has_prefix (line, "SEARCHING")
        || (g_str_has_prefix (line, "BUS INIT") && !strstr (line, "ERR")))
      continue;
    if (echo && *echo && !g_ascii_strcasecmp (line, echo))
      continue;
    if ((err = error_word (line))) {
      if (!reply->error)
        reply->error = g_strdup (err);
      continue;
    }

    if (!headers) {
      /* CAN: "014" says a long message of 0x14 bytes comes in numbered lines "0: ..." */
      if (strlen (line) == 3 && g_ascii_isxdigit (line[0]) && g_ascii_isxdigit (line[1])
          && g_ascii_isxdigit (line[2])) {
        numbered_len = g_ascii_strtoull (line, NULL, 16);
        g_clear_pointer (&numbered, g_byte_array_unref);
        numbered = g_byte_array_new ();
        continue;
      }
      if (numbered && g_ascii_isxdigit (line[0]) && line[1] == ':') {
        if (hex_bytes (line + 2, bytes))
          g_byte_array_append (numbered, bytes->data, MIN (bytes->len, numbered_len - numbered->len));
        if (numbered->len >= numbered_len) {
          add_message (reply->messages, 0, numbered->data, numbered->len);
          g_clear_pointer (&numbered, g_byte_array_unref);
        }
        continue;
      }
      if (hex_bytes (line, bytes) && bytes->len > 0)
        add_message (reply->messages, 0, bytes->data, bytes->len);
      continue;
    }

    if (!hex_bytes (line, bytes) && !(strlen (line) > 3 && hex_bytes (line + 3, bytes)))
      continue;                             /* something not hex: not a frame */
    g_byte_array_set_size (bytes, 0);
    /* an 11-bit identifier is three digits: an odd count of them on the line */
    gsize digits = 0;
    for (const char *c = line; *c; c++)
      digits += g_ascii_isxdigit (*c) != 0;
    if (bus == OBD_PROTO_AUTO) {
      if (digits % 2 == 1)
        bus = OBD_PROTO_CAN_11_500;
      else {
        hex_bytes (line, bytes);
        bus = guess_proto (line, bytes);
        g_byte_array_set_size (bytes, 0);
      }
    }
    if (obd_proto_is_can (bus) && !obd_proto_is_29bit (bus)) {
      char id[4] = { 0 };
      if (digits % 2 == 0 || strlen (line) < 4)
        continue;
      memcpy (id, line, 3);
      if (hex_bytes (line + 3, bytes) && bytes->len >= 1)
        can_frame (reply->messages, pending, g_ascii_strtoull (id, NULL, 16), bytes->data, bytes->len);
    } else if (obd_proto_is_can (bus)) {
      if (hex_bytes (line, bytes) && bytes->len >= 5) {
        guint32 id = (guint32) bytes->data[0] << 24 | bytes->data[1] << 16 | bytes->data[2] << 8 | bytes->data[3];
        can_frame (reply->messages, pending, id, bytes->data + 4, bytes->len - 4);
      }
    } else if (hex_bytes (line, bytes) && bytes->len >= 5) {
      /* an older bus: three header bytes (the sender third), the message, a checksum byte */
      add_message (reply->messages, bytes->data[2], bytes->data + 3, bytes->len - 4);
    }
  }
  /* a long message cut short is lost: what came of it says nothing for certain */
  return reply;
}

const ObdMessage *
obd_reply_find (const ObdReply *reply, guint8 service, int pid, guint32 ecu)
{
  for (guint i = 0; i < reply->messages->len; i++) {
    const ObdMessage *m = reply->messages->pdata[i];
    if (ecu && m->ecu != ecu)
      continue;
    if (m->len >= 1 && m->data[0] == (service | 0x40) && (pid < 0 || (m->len >= 2 && m->data[1] == pid)))
      return m;
  }
  return NULL;
}

int
obd_reply_ecus (const ObdReply *reply, guint8 service, guint32 *ecus, int max)
{
  int n = 0;

  for (guint i = 0; i < reply->messages->len; i++) {
    const ObdMessage *m = reply->messages->pdata[i];
    gboolean seen = FALSE;
    if (m->len < 1 || m->data[0] != (service | 0x40))
      continue;
    for (int j = 0; j < n && !seen; j++)
      seen = ecus[j] == m->ecu;
    if (!seen && n < max)
      ecus[n++] = m->ecu;
  }
  return n;
}

GBytes *
obd_reply_info (const ObdReply *reply, guint8 pid, guint32 ecu, gboolean can)
{
  g_autoptr (GByteArray) out = g_byte_array_new ();
  gboolean found = FALSE;

  if (can) {
    const ObdMessage *m = obd_reply_find (reply, 0x09, pid, ecu);
    gsize skip = pid % 0x20 == 0 ? 2 : 3;     /* the support PIDs have no count byte */
    if (!m || m->len < skip)
      return NULL;
    return g_bytes_new (m->data + skip, m->len - skip);
  }
  /* "49 02 NN" and four bytes, NN counting from 1, in their numbers' order */
  for (guint want = 1; want <= 255; want++) {
    gboolean any = FALSE;
    for (guint i = 0; i < reply->messages->len && !any; i++) {
      const ObdMessage *m = reply->messages->pdata[i];
      if ((ecu && m->ecu != ecu) || m->len < 4 || m->data[0] != 0x49 || m->data[1] != pid || m->data[2] != want)
        continue;
      g_byte_array_append (out, m->data + 3, m->len - 3);
      any = found = TRUE;
    }
    if (!any)
      break;
  }
  return found ? g_byte_array_free_to_bytes (g_steal_pointer (&out)) : NULL;
}

GBytes *
obd_reply_dtc_bytes (const ObdReply *reply, guint8 service, guint32 ecu)
{
  g_autoptr (GByteArray) out = g_byte_array_new ();
  gboolean found = FALSE;

  for (guint i = 0; i < reply->messages->len; i++) {
    const ObdMessage *m = reply->messages->pdata[i];
    if (m->ecu != ecu || m->len < 1 || m->data[0] != (service | 0x40))
      continue;
    found = TRUE;
    g_byte_array_append (out, m->data + 1, m->len - 1);
  }
  return found ? g_byte_array_free_to_bytes (g_steal_pointer (&out)) : NULL;
}

char *
obd_ecu_label (guint32 ecu)
{
  switch (ecu) {
  case 0x7e8: case 0x10: case 0x18daf110:
    return g_strdup (_("Engine"));
  case 0x7e9: case 0x18: case 0x18daf118:
    return g_strdup (_("Transmission"));
  case 0:
    return g_strdup (_("Control unit"));
  default:
    return g_strdup_printf (ecu > 0xfff ? "%08X" : ecu > 0xff ? "%03X" : "%02X", ecu);
  }
}
