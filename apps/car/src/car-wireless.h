/* A wireless car (RESEARCH.md 3.2): the car's Bluetooth service hands the phone the car's Wi-Fi, the phone joins it
 * and opens TCP to the car, and the session runs over that as over USB.
 *
 * Bluetooth (BlueZ, on the system bus): Car registers a client profile for the projection's RFCOMM service
 * (CAR_WIRELESS_UUID, org.bluez.ProfileManager1) and connects it (Device1.ConnectProfile) on a paired car that is
 * connected (hands-free up) and offers the service. On the RFCOMM link, messages are [u16 BE length of the protobuf]
 * [u16 BE id][protobuf]:
 *
 *   car -> phone   1  start request    {1 the car's IP (string), 2 its port}
 *   phone -> car   2  info request     {}
 *   car -> phone   3  info response    {1 SSID, 2 key, 3 BSSID, 4 security mode, 5 access point type}
 *   phone -> car   7  start response   {1 IP, 2 port, 3 status}
 *   phone -> car   6  connect status   {1 status}
 *
 * Wi-Fi (NetworkManager, on the system bus): a volatile connection to the car's access point (gone once it is
 * deactivated), WPA-PSK, never the default route: the phone's internet stays on mobile data. The phone's own Wi-Fi
 * connection, active before, is activated again when the car goes (car_wireless_finish).
 *
 * Nothing personal goes into the connection log: no SSID, key, BSSID or address. */
#pragma once

#include "car-log.h"

#include <gio/gio.h>
#include <stdbool.h>

#define CAR_WIRELESS_UUID "4de17a00-52cb-11e6-bdf4-0800200c9a66"

/* the messages' ids */
enum {
    CAR_WIRELESS_START_REQUEST = 1,
    CAR_WIRELESS_INFO_REQUEST = 2,
    CAR_WIRELESS_INFO_RESPONSE = 3,
    CAR_WIRELESS_VERSION_REQUEST = 4,
    CAR_WIRELESS_VERSION_RESPONSE = 5,
    CAR_WIRELESS_CONNECT_STATUS = 6,
    CAR_WIRELESS_START_RESPONSE = 7,
};

/* the info response's security modes the phone takes: WPA2-Personal, WPA2/WPA3-Personal */
enum {
    CAR_WIRELESS_WPA2_PERSONAL = 8,
    CAR_WIRELESS_WPA2_WPA3_PERSONAL = 40,
};

typedef struct {
    /* the car's Wi-Fi is joined: a TCP connection to host:port runs the session */
    void (*ready) (void *user, const char *host, guint16 port);
    /* the wireless start failed, or the car's Bluetooth link went before it was done (a message for the user) */
    void (*failed) (void *user, const char *message);
} CarWirelessCallbacks;

typedef struct _CarWireless CarWireless;

/* system_bus: BlueZ's and NetworkManager's (a test's bus in the tests). It waits for BlueZ, registers the profile and
 * watches for cars. */
CarWireless *car_wireless_new (GDBusConnection *system_bus, CarLog *log, const CarWirelessCallbacks *callbacks,
                               void *user);
/* the profile unregistered, the car's Wi-Fi left (the phone's own back) */
void car_wireless_free (CarWireless *wireless);
/* the session over the car's Wi-Fi ended: the car's Wi-Fi left, the phone's own Wi-Fi back, the Bluetooth link
 * closed; the next car connection starts it again */
void car_wireless_finish (CarWireless *wireless);
/* true while a car's wireless start or session holds it */
bool car_wireless_busy (CarWireless *wireless);

/* ---- the messages, for the tests ---- */

/* one framed message */
GBytes *car_wireless_frame (guint16 id, const GByteArray *protobuf);
