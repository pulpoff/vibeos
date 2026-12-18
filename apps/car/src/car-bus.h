/* vibeos.Car.Link on the session bus (/vibeos/Car, interface vibeos.Car): what the rest of VibeOS knows of a car connection. The car screen's
 * home (vibeos-car-home), the shell (extension/car.js: the car's monitor, its rail) and apps in car mode (Navi) read
 * it:
 *
 *   State    s   "off", "waiting" (for a car), "connecting", "running"
 *   Monitor  s   the car's monitor's connector in the shell (Meta-0...), "" while there is none
 *   Driving  b   the car is moving: no typing, short lists, no message text on the screen
 *   Night    b   the car's lights say night: the car screen's darker look, Navi's night map
 *   CarName  s   the connected car's make and model as it says them ("" while none)
 *   Message  s   why the last connection ended, for the user (translated), "" after a plain goodbye or while one runs
 *   Usb      b   "Connect to car by USB" is on
 *   UsbAvailable b   this phone can be connected by USB (its USB accessory mode is there)
 *
 *   ShowNative ()   the car's own screens back (the car screen's Exit)
 *   Assistant ()    Vibe listens, through the car's microphone (the car screen's microphone, the car's voice key)
 *   GetLog () -> s  the connection log, as it is saved for a report (car-log.h: no serial, places or numbers)
 *   SetUsb (b)      "Connect to car by USB" on or off (refused while UsbAvailable is false)
 *
 * The rail's width (RailWidth, i) is the car home's to set (SetRail): the shell keeps that strip of the car's monitor
 * for it, so that maximized apps leave it free. */
#pragma once

#include <gio/gio.h>
#include <stdbool.h>

#define CAR_BUS_NAME "vibeos.Car.Link"
#define CAR_BUS_PATH "/vibeos/Car"
#define CAR_BUS_INTERFACE "vibeos.Car"

typedef struct _CarBus CarBus;

typedef struct {
    void (*show_native) (void *user);
    void (*assistant) (void *user);
    /* the log's text, newly allocated */
    char *(*get_log) (void *user);
    /* TRUE if it was done */
    bool (*set_usb) (void *user, bool on);
} CarBusCallbacks;

/* owns vibeos.Car.Link on the session bus (taken when the bus is there) */
CarBus *car_bus_new (const CarBusCallbacks *callbacks, void *user);
void car_bus_free (CarBus *service);

void car_bus_set_state (CarBus *service, const char *state);
void car_bus_set_monitor (CarBus *service, const char *connector);
void car_bus_set_driving (CarBus *service, bool driving, bool night);
void car_bus_set_car_name (CarBus *service, const char *name);
void car_bus_set_message (CarBus *service, const char *message);
void car_bus_set_usb (CarBus *service, bool on, bool available);
