/* USB's accessory mode (car-usb.c): the car's control requests as a car sends them (GET_PROTOCOL, the six strings,
 * SET_AUDIO_MODE, START), the requests that are not ours (stalled), and FunctionFS's descriptor and string blobs.
 * No gadget and no USB: the helper's ep0 loop (src/usbd) calls exactly these. */
#include "car-usb.h"

#include <linux/usb/ch9.h>
#include <linux/usb/functionfs.h>
#include <string.h>

static const uint8_t VENDOR_IN = USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_DEVICE;
static const uint8_t VENDOR_OUT = USB_DIR_OUT | USB_TYPE_VENDOR | USB_RECIP_DEVICE;

static void
send_string (CarUsbAoa *aoa, uint16_t index, const char *text)
{
    CarUsbSetup s = { VENDOR_OUT, CAR_USB_SEND_STRING, 0, index, (uint16_t) (strlen (text) + 1) };
    uint8_t reply[2];
    size_t n;
    g_assert_cmpint (car_usb_aoa_setup (aoa, &s, reply, &n), ==, CAR_USB_RECEIVE);
    car_usb_aoa_data (aoa, &s, (const uint8_t *) text, strlen (text) + 1);
}

static void
test_car_asks (void)
{
    CarUsbAoa aoa;
    car_usb_aoa_init (&aoa);
    uint8_t reply[2];
    size_t n;

    /* GET_PROTOCOL: version 2, little-endian */
    CarUsbSetup get = { VENDOR_IN, CAR_USB_GET_PROTOCOL, 0, 0, 2 };
    g_assert_cmpint (car_usb_aoa_setup (&aoa, &get, reply, &n), ==, CAR_USB_REPLY);
    g_assert_cmpuint (n, ==, 2);
    g_assert_cmpuint (reply[0], ==, 2);
    g_assert_cmpuint (reply[1], ==, 0);

    /* the strings, as a car sends them */
    send_string (&aoa, CAR_USB_MANUFACTURER, "Android");
    send_string (&aoa, CAR_USB_MODEL, "Android Auto");
    send_string (&aoa, CAR_USB_DESCRIPTION, "Android Auto");
    send_string (&aoa, CAR_USB_VERSION, "2.0.1");
    send_string (&aoa, CAR_USB_URI, "https://www.android.com/auto/");
    send_string (&aoa, CAR_USB_SERIAL, "HU-AAAAAA001");
    g_assert_cmpstr (aoa.strings[CAR_USB_MODEL], ==, "Android Auto");
    g_assert_cmpstr (aoa.strings[CAR_USB_SERIAL], ==, "HU-AAAAAA001");
    g_assert_true (car_usb_aoa_projection (&aoa));

    /* SET_AUDIO_MODE: taken */
    CarUsbSetup audio = { VENDOR_OUT, CAR_USB_SET_AUDIO_MODE, 1, 0, 0 };
    g_assert_cmpint (car_usb_aoa_setup (&aoa, &audio, reply, &n), ==, CAR_USB_RECEIVE);
    car_usb_aoa_data (&aoa, &audio, NULL, 0);
    g_assert_true (aoa.audio_mode);
    g_assert_false (aoa.started);

    /* START: the accessory next */
    CarUsbSetup start = { VENDOR_OUT, CAR_USB_START, 0, 0, 0 };
    g_assert_cmpint (car_usb_aoa_setup (&aoa, &start, reply, &n), ==, CAR_USB_RECEIVE);
    car_usb_aoa_data (&aoa, &start, NULL, 0);
    g_assert_true (aoa.started);
    car_usb_aoa_clear (&aoa);
    g_assert_null (aoa.strings[CAR_USB_MODEL]);
}

static void
test_not_ours (void)
{
    CarUsbAoa aoa;
    car_usb_aoa_init (&aoa);
    uint8_t reply[2];
    size_t n;
    /* a standard request, the HID ones, a string index past the six, the wrong direction or recipient: stalled */
    CarUsbSetup cases[] = {
        { USB_DIR_IN | USB_TYPE_STANDARD | USB_RECIP_DEVICE, USB_REQ_GET_STATUS, 0, 0, 2 },
        { VENDOR_OUT, 54, 1, 0, 0 },
        { VENDOR_OUT, 56, 1, 0, 8 },
        { VENDOR_OUT, CAR_USB_SEND_STRING, 0, 6, 4 },
        { VENDOR_OUT, CAR_USB_GET_PROTOCOL, 0, 0, 2 },
        { VENDOR_IN, CAR_USB_START, 0, 0, 0 },
        { USB_DIR_IN | USB_TYPE_VENDOR | USB_RECIP_INTERFACE, CAR_USB_GET_PROTOCOL, 0, 0, 2 },
        { VENDOR_IN, CAR_USB_GET_PROTOCOL, 0, 0, 1 },
    };
    for (size_t i = 0; i < G_N_ELEMENTS (cases); i++)
        g_assert_cmpint (car_usb_aoa_setup (&aoa, &cases[i], reply, &n), ==, CAR_USB_STALL);
    g_assert_false (aoa.started);
    /* a car that is not asking for the projection, and a string with no NUL or bad UTF-8 */
    send_string (&aoa, CAR_USB_MANUFACTURER, "Acme");
    g_assert_false (car_usb_aoa_projection (&aoa));
    CarUsbSetup s = { VENDOR_OUT, CAR_USB_SEND_STRING, 0, CAR_USB_MODEL, 3 };
    car_usb_aoa_data (&aoa, &s, (const uint8_t *) "abc", 3);
    g_assert_cmpstr (aoa.strings[CAR_USB_MODEL], ==, "abc");
    car_usb_aoa_data (&aoa, &s, (const uint8_t *) "\xff\xfe", 2);
    g_assert_null (aoa.strings[CAR_USB_MODEL]);
    car_usb_aoa_clear (&aoa);
}

static uint32_t
le32 (const uint8_t *p)
{
    return (uint32_t) p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24;
}

/* walks a speed's descriptors: their count, and the endpoints' addresses and packet sizes */
static const uint8_t *
walk (const uint8_t *p, uint32_t count, int *endpoints, uint16_t *packet)
{
    for (uint32_t i = 0; i < count; i++) {
        g_assert_cmpuint (p[0], >=, 2);
        if (p[1] == USB_DT_INTERFACE) {
            g_assert_cmpuint (p[0], ==, USB_DT_INTERFACE_SIZE);
            g_assert_cmpuint (p[5], ==, USB_CLASS_VENDOR_SPEC);
        } else if (p[1] == USB_DT_ENDPOINT) {
            g_assert_cmpuint (p[3], ==, USB_ENDPOINT_XFER_BULK);
            g_assert_cmpuint (p[2], ==, *endpoints == 0 ? (1 | USB_DIR_IN) : 2);
            *packet = (uint16_t) (p[4] | p[5] << 8);
            (*endpoints)++;
        } else {
            g_assert_cmpuint (p[1], ==, USB_DT_SS_ENDPOINT_COMP);
        }
        p += p[0];
    }
    return p;
}

static void
check_descriptors (bool accessory)
{
    g_autoptr (GBytes) blob = car_usb_descriptors (accessory);
    gsize n;
    const uint8_t *d = g_bytes_get_data (blob, &n);
    g_assert_cmpuint (le32 (d), ==, FUNCTIONFS_DESCRIPTORS_MAGIC_V2);
    g_assert_cmpuint (le32 (d + 4), ==, n);
    uint32_t flags = le32 (d + 8);
    g_assert_cmpuint (flags & (FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC), ==,
                      FUNCTIONFS_HAS_FS_DESC | FUNCTIONFS_HAS_HS_DESC | FUNCTIONFS_HAS_SS_DESC);
    /* the listener is handed every control request, before configuration too; the accessory is not */
    g_assert_cmpint (!!(flags & FUNCTIONFS_ALL_CTRL_RECIP), ==, !accessory);
    g_assert_cmpint (!!(flags & FUNCTIONFS_CONFIG0_SETUP), ==, !accessory);
    const uint8_t *p = d + 24;
    const uint16_t packets[3] = { 64, 512, 1024 };
    for (int speed = 0; speed < 3; speed++) {
        int endpoints = 0;
        uint16_t packet = 0;
        p = walk (p, le32 (d + 12 + 4 * speed), &endpoints, &packet);
        g_assert_cmpint (endpoints, ==, accessory ? 2 : 0);
        if (accessory)
            g_assert_cmpuint (packet, ==, packets[speed]);
    }
    g_assert_true (p == d + n);
}

static void
test_descriptors (void)
{
    check_descriptors (false);
    check_descriptors (true);
    g_autoptr (GBytes) strings = car_usb_strings ();
    gsize n;
    const uint8_t *s = g_bytes_get_data (strings, &n);
    g_assert_cmpuint (le32 (s), ==, FUNCTIONFS_STRINGS_MAGIC);
    g_assert_cmpuint (le32 (s + 4), ==, n);
    g_assert_cmpuint (le32 (s + 8), ==, 1);
    g_assert_cmpuint (le32 (s + 12), ==, 1);
    g_assert_cmpuint (s[16] | s[17] << 8, ==, 0x0409);
    g_assert_cmpstr ((const char *) s + 18, ==, "VibeOS Car");
}

int
main (int argc, char **argv)
{
    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/usb/car-asks", test_car_asks);
    g_test_add_func ("/usb/not-ours", test_not_ours);
    g_test_add_func ("/usb/descriptors", test_descriptors);
    return g_test_run ();
}
