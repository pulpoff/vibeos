/* USB's accessory mode: the car's control requests and FunctionFS's descriptors (car-usb.h) */
#include "car-usb.h"

#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <string.h>

void
car_usb_aoa_init (CarUsbAoa *aoa)
{
    memset (aoa, 0, sizeof *aoa);
}

void
car_usb_aoa_clear (CarUsbAoa *aoa)
{
    for (int i = 0; i < CAR_USB_STRINGS; i++)
        g_clear_pointer (&aoa->strings[i], g_free);
    aoa->audio_mode = aoa->started = false;
}

static bool
vendor_to_device (const CarUsbSetup *s, bool in)
{
    uint8_t want = USB_TYPE_VENDOR | USB_RECIP_DEVICE | (in ? USB_DIR_IN : USB_DIR_OUT);
    return s->request_type == want;
}

CarUsbAction
car_usb_aoa_setup (CarUsbAoa *aoa, const CarUsbSetup *s, uint8_t reply[2], size_t *reply_len)
{
    *reply_len = 0;
    switch (s->request) {
    case CAR_USB_GET_PROTOCOL:
        if (!vendor_to_device (s, true) || s->length < 2)
            return CAR_USB_STALL;
        /* version 2: audio and HID requests known (the car may send SET_AUDIO_MODE) */
        reply[0] = 2;
        reply[1] = 0;
        *reply_len = 2;
        return CAR_USB_REPLY;
    case CAR_USB_SEND_STRING:
        if (!vendor_to_device (s, false) || s->index >= CAR_USB_STRINGS)
            return CAR_USB_STALL;
        return CAR_USB_RECEIVE;
    case CAR_USB_START:
    case CAR_USB_SET_AUDIO_MODE:
        if (!vendor_to_device (s, false))
            return CAR_USB_STALL;
        return CAR_USB_RECEIVE;
    default:
        return CAR_USB_STALL;
    }
}

void
car_usb_aoa_data (CarUsbAoa *aoa, const CarUsbSetup *s, const uint8_t *data, size_t len)
{
    switch (s->request) {
    case CAR_USB_SEND_STRING: {
        /* NUL-terminated as sent, or not: up to the first NUL, valid UTF-8 only */
        size_t n = 0;
        while (n < len && data[n])
            n++;
        g_free (aoa->strings[s->index]);
        aoa->strings[s->index] = g_utf8_validate ((const char *) data, (gssize) n, NULL)
                                     ? g_strndup ((const char *) data, n) : NULL;
        break;
    }
    case CAR_USB_START:
        aoa->started = true;
        break;
    case CAR_USB_SET_AUDIO_MODE:
        aoa->audio_mode = s->value != 0;
        break;
    default:
        break;
    }
}

bool
car_usb_aoa_projection (const CarUsbAoa *aoa)
{
    return !g_strcmp0 (aoa->strings[CAR_USB_MANUFACTURER], "Android") &&
           !g_strcmp0 (aoa->strings[CAR_USB_MODEL], "Android Auto");
}

/* ---- FunctionFS ---- */

static void
put16 (GByteArray *out, uint16_t v)
{
    uint8_t b[2] = { (uint8_t) v, (uint8_t) (v >> 8) };
    g_byte_array_append (out, b, 2);
}

static void
put32 (GByteArray *out, uint32_t v)
{
    uint8_t b[4] = { (uint8_t) v, (uint8_t) (v >> 8), (uint8_t) (v >> 16), (uint8_t) (v >> 24) };
    g_byte_array_append (out, b, 4);
}

static void
put_interface (GByteArray *out, uint8_t endpoints)
{
    const uint8_t d[USB_DT_INTERFACE_SIZE] = {
        USB_DT_INTERFACE_SIZE, USB_DT_INTERFACE, 0, 0, endpoints,
        USB_CLASS_VENDOR_SPEC, USB_SUBCLASS_VENDOR_SPEC, 0, 1,
    };
    g_byte_array_append (out, d, sizeof d);
}

static void
put_endpoint (GByteArray *out, uint8_t address, uint16_t max_packet)
{
    const uint8_t d[USB_DT_ENDPOINT_SIZE] = {
        USB_DT_ENDPOINT_SIZE, USB_DT_ENDPOINT, address, USB_ENDPOINT_XFER_BULK,
        (uint8_t) max_packet, (uint8_t) (max_packet >> 8), 0,
    };
    g_byte_array_append (out, d, sizeof d);
}

static void
put_companion (GByteArray *out)
{
    const uint8_t d[USB_DT_SS_EP_COMP_SIZE] = { USB_DT_SS_EP_COMP_SIZE, USB_DT_SS_ENDPOINT_COMP, 0, 0, 0, 0 };
    g_byte_array_append (out, d, sizeof d);
}

GBytes *
car_usb_descriptors (bool accessory)
{
    uint32_t flags = FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC;
    /* the listener sees every control request, before the car configures the device too */
    if (!accessory)
        flags |= FUNCTIONFS_ALL_CTRL_RECIP | FUNCTIONFS_CONFIG0_SETUP;
    uint8_t endpoints = accessory ? 2 : 0;
    GByteArray *body = g_byte_array_new ();
    /* full speed, high speed: the interface and its endpoints; super speed with a companion after each endpoint */
    const uint16_t packets[3] = { 64, 512, 1024 };
    for (int speed = 0; speed < 3; speed++) {
        put_interface (body, endpoints);
        if (accessory) {
            put_endpoint (body, 1 | USB_DIR_IN, packets[speed]);
            if (speed == 2)
                put_companion (body);
            put_endpoint (body, 2 | USB_DIR_OUT, packets[speed]);
            if (speed == 2)
                put_companion (body);
        }
    }
    uint32_t counts[3] = { 1u + endpoints, 1u + endpoints, 1u + endpoints * 2u };
    GByteArray *out = g_byte_array_new ();
    put32 (out, FUNCTIONFS_DESCRIPTORS_MAGIC_V2);
    put32 (out, 12 + 12 + body->len);
    put32 (out, flags);
    for (int i = 0; i < 3; i++)
        put32 (out, counts[i]);
    g_byte_array_append (out, body->data, body->len);
    g_byte_array_unref (body);
    return g_byte_array_free_to_bytes (out);
}

GBytes *
car_usb_strings (void)
{
    static const char name[] = "VibeOS Car";
    GByteArray *out = g_byte_array_new ();
    put32 (out, FUNCTIONFS_STRINGS_MAGIC);
    put32 (out, 16 + 2 + sizeof name);
    put32 (out, 1);                /* one string */
    put32 (out, 1);                /* in one language */
    put16 (out, 0x0409);
    g_byte_array_append (out, (const guint8 *) name, sizeof name);
    return g_byte_array_free_to_bytes (out);
}
