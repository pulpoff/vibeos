/* The ways to an adapter: Bluetooth (classic, its serial port profile, through BlueZ), Bluetooth LE (a serial
 * service of the kinds the adapters have, through BlueZ's GATT objects), Wi-Fi (TCP; most adapters are at
 * 192.168.0.10, port 35000), USB (a serial port: /dev/ttyUSB0, /dev/ttyACM0), and the Demo (the adapter in software,
 * obd-sim.h, at the other end of a socket pair).
 *
 * Each gives a GIOStream that ObdElm talks over. */
#pragma once

#include <gio/gio.h>

#include "obd-sim.h"

G_BEGIN_DECLS

typedef enum {
  OBD_LINK_DEMO,
  OBD_LINK_BLUETOOTH,
  OBD_LINK_BLE,
  OBD_LINK_WIFI,
  OBD_LINK_USB,
} ObdLinkKind;

#define OBD_WIFI_HOST "192.168.0.10"
#define OBD_WIFI_PORT 35000
#define OBD_USB_BAUD  38400

typedef struct {
  ObdLinkKind kind;
  char       *address;     /* "00:1D:A5:68:98:8A", "192.168.0.10", "/dev/ttyUSB0"; NULL for the Demo */
  guint       port;        /* Wi-Fi: the TCP port; USB: the baud rate */
  char       *name;        /* the device's name, as shown */
} ObdLinkTarget;

const char *obd_link_kind_key      (ObdLinkKind kind);   /* "bluetooth", for the files */
ObdLinkKind obd_link_kind_from_key (const char *key);
const char *obd_link_kind_name     (ObdLinkKind kind);   /* "Bluetooth LE", translated */

/* opens the way to the adapter; the Demo's car is a fresh ObdSim */
void        obd_link_open          (const ObdLinkTarget *target, GCancellable *cancellable,
                                    GAsyncReadyCallback callback, gpointer data);
GIOStream  *obd_link_open_finish   (GAsyncResult *result, GError **error);

/* the devices to choose from */
typedef struct {
  ObdLinkKind kind;
  char       *address;
  char       *name;
  gboolean    paired;
  gboolean    likely;      /* its name or its services look like an OBD adapter's */
} ObdLinkDevice;

void        obd_link_device_free   (ObdLinkDevice *device);
/* Bluetooth's devices, known and found (classic and LE): an array of ObdLinkDevice; empty without Bluetooth */
GPtrArray  *obd_link_list_bluetooth (void);
/* turns Bluetooth's search for devices on or off; FALSE when there is no adapter or it is off */
gboolean    obd_link_discover      (gboolean on);
/* the serial ports there are, the USB ones first */
GPtrArray  *obd_link_list_serial   (void);

/* answers what comes on `stream` as `sim` would, with its delays, until the stream closes; takes `sim`. A command
 * that comes while the simulated adapter still works on one stops it, as on a real one ("STOPPED"). */
void        obd_sim_serve          (ObdSim *sim, GIOStream *stream);

G_END_DECLS
