/* What an ELM327-type adapter's reply to an OBD request says: its lines read into the messages of each control unit
 * (ECU) that answered.
 *
 * The app asks with headers on (AT H1), so that every line says which ECU sent it: on CAN its identifier (7E8, or
 * 18DAF110 with 29 bits), on the older buses (J1850, ISO 9141-2, ISO 14230-4) three header bytes, the third the
 * sender's address, and a checksum byte at the end. On CAN a message longer than a frame comes in several (ISO
 * 15765-2: a first frame with the length, then consecutive frames), put together here per ECU. Replies with headers
 * off are read too (an adapter that ignored AT H1): every line is then the one ECU's, and CAN's long messages come as
 * the adapter numbers them ("014", "0: 49 02 01 ...").
 *
 * The adapter's own lines (SEARCHING..., BUS INIT: ...OK) are skipped; its error words (NO DATA, CAN ERROR, ?) are
 * kept as the reply's error. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the ELM327's protocol numbers (AT SP / AT DPN) */
typedef enum {
  OBD_PROTO_AUTO = 0,
  OBD_PROTO_J1850_PWM = 1,
  OBD_PROTO_J1850_VPW = 2,
  OBD_PROTO_ISO9141 = 3,
  OBD_PROTO_KWP_5BAUD = 4,
  OBD_PROTO_KWP_FAST = 5,
  OBD_PROTO_CAN_11_500 = 6,
  OBD_PROTO_CAN_29_500 = 7,
  OBD_PROTO_CAN_11_250 = 8,
  OBD_PROTO_CAN_29_250 = 9,
  OBD_PROTO_J1939 = 10,
  OBD_PROTO_USER1 = 11,
  OBD_PROTO_USER2 = 12,
} ObdProto;

gboolean    obd_proto_is_can     (ObdProto proto);
gboolean    obd_proto_is_29bit   (ObdProto proto);
/* "ISO 15765-4 CAN (11 bit, 500 kbaud)": the standard's name, not translated */
const char *obd_proto_name       (ObdProto proto);
/* AT DPN's reply ("A6", "3") as a protocol; -1 if it is none */
int         obd_proto_from_dpn   (const char *reply);

typedef struct {
  guint32  ecu;     /* the CAN identifier (0x7e8), or an older bus's sender address (0x10); 0 when headers are off */
  guint8  *data;    /* the message: its service byte (0x41 ...) first */
  gsize    len;
} ObdMessage;

typedef struct {
  GPtrArray *messages;   /* ObdMessage *, in the order they came (CAN's put together) */
  char      *error;      /* the adapter's first error word in the reply ("NO DATA"), or NULL */
} ObdReply;

/* reads the reply text (everything before the '>' prompt), with `headers` on or off; `request` is the request's text,
 * for an echo to skip. With the protocol not known yet (OBD_PROTO_AUTO) a header's form tells the bus. */
ObdReply   *obd_reply_parse      (const char *text, ObdProto proto, gboolean headers, const char *request);
void        obd_reply_free       (ObdReply *reply);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (ObdReply, obd_reply_free)

/* the first message from `ecu` (0: any) that starts with `service` | 0x40 and, unless `pid` is -1, `pid`; NULL if
 * none. A negative reply (0x7f) is not one. */
const ObdMessage *obd_reply_find (const ObdReply *reply, guint8 service, int pid, guint32 ecu);
/* the ECUs that answered with `service` | 0x40, in the order they came; `ecus` holds up to `max` */
int         obd_reply_ecus       (const ObdReply *reply, guint8 service, guint32 *ecus, int max);
/* the data an ECU sent for a service 09 item (`pid`), its messages put together: on CAN (`can`) the one message after
 * its count byte (none for the support PIDs 00, 20 ...), on the older buses each numbered message's four bytes in
 * their order. NULL when it sent none. */
GBytes     *obd_reply_info       (const ObdReply *reply, guint8 pid, guint32 ecu, gboolean can);
/* the trouble codes' bytes an ECU sent for service 03, 07 or 0A: on CAN the one message after the service byte (the
 * count first), on the older buses every message's six bytes after it, in order */
GBytes     *obd_reply_dtc_bytes  (const ObdReply *reply, guint8 service, guint32 ecu);

/* the ECU's usual name for its address: "Engine" for 7E8 or 10, "Transmission" for 7E9 or 18 (translated), else the
 * address in hex; newly allocated */
char       *obd_ecu_label        (guint32 ecu);

G_END_DECLS
