/* USB's accessory mode (RESEARCH.md 3.1): the car is the USB host; it asks the phone for the accessory protocol by
 * vendor control requests, and the phone comes back as an accessory, 18d1:2d00, one vendor interface with two bulk
 * endpoints, over which the session runs as over TCP.
 *
 * On VibeOS the gadget is FunctionFS's (configfs), not Android's f_accessory: no kernel change. A root helper,
 * vibeos-car-usbd (src/usbd), started by Car through pkexec when the user turns on "Connect to car by USB" (a manual
 * switch, off by default), puts a listener gadget on the phone's USB port in place of the one bound there (the debug
 * gadget's network): one vendor interface with no endpoints, which is handed every control request
 * (FUNCTIONFS_ALL_CTRL_RECIP, FUNCTIONFS_CONFIG0_SETUP). It answers the car's requests here (car_usb_aoa_*), and at
 * START it binds the accessory gadget and hands Car its two endpoints. When the car goes, or Car lets it go, the gadget
 * that was there before is bound again.
 *
 * The control requests (the car to the phone, vendor type, the device as recipient):
 *   51 GET_PROTOCOL    IN,  2 bytes: the protocol's version (2)
 *   52 SEND_STRING     OUT, a string, wIndex: 0 manufacturer, 1 model, 2 description, 3 version, 4 URI, 5 serial
 *   53 START           OUT, no data: the phone comes back as the accessory
 *   58 SET_AUDIO_MODE  OUT, no data: taken and ignored (the car's audio goes over the protocol)
 *   54-57 the accessory HID requests: refused */
#pragma once

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

#define CAR_USB_VENDOR 0x18d1
/* the accessory, as a car looks for it */
#define CAR_USB_ACCESSORY 0x2d00
/* the listener gadget's own, as the debug gadget's d001 */
#define CAR_USB_LISTENER 0xd002

enum {
    CAR_USB_GET_PROTOCOL = 51,
    CAR_USB_SEND_STRING = 52,
    CAR_USB_START = 53,
    CAR_USB_SET_AUDIO_MODE = 58,
};

enum {
    CAR_USB_MANUFACTURER,
    CAR_USB_MODEL,
    CAR_USB_DESCRIPTION,
    CAR_USB_VERSION,
    CAR_USB_URI,
    CAR_USB_SERIAL,
    CAR_USB_STRINGS,
};

/* a control request's setup packet, in host order */
typedef struct {
    uint8_t request_type;
    uint8_t request;
    uint16_t value;
    uint16_t index;
    uint16_t length;
} CarUsbSetup;

typedef enum {
    CAR_USB_REPLY,                 /* an IN request: send *reply (reply_len bytes) */
    CAR_USB_RECEIVE,               /* an OUT request: read its setup.length bytes, then car_usb_aoa_data () */
    CAR_USB_STALL,                 /* not ours: stalled */
} CarUsbAction;

typedef struct {
    char *strings[CAR_USB_STRINGS];
    bool audio_mode;
    bool started;                  /* START came: the accessory next */
} CarUsbAoa;

void car_usb_aoa_init (CarUsbAoa *aoa);
void car_usb_aoa_clear (CarUsbAoa *aoa);
CarUsbAction car_usb_aoa_setup (CarUsbAoa *aoa, const CarUsbSetup *setup, uint8_t reply[2], size_t *reply_len);
/* an OUT request's data (none for START and SET_AUDIO_MODE) */
void car_usb_aoa_data (CarUsbAoa *aoa, const CarUsbSetup *setup, const uint8_t *data, size_t len);
/* the car asked for the projection (manufacturer "Android", model "Android Auto", as the cars send them) */
bool car_usb_aoa_projection (const CarUsbAoa *aoa);

/* FunctionFS's blobs for ep0: the descriptors of the listener (no endpoints, every control request) or of the
 * accessory (a bulk IN endpoint, ep1, and a bulk OUT one, ep2), at full, high and super speed; and the strings */
GBytes *car_usb_descriptors (bool accessory);
GBytes *car_usb_strings (void);
