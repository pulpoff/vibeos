/* vibeos-car-usbd: USB's accessory mode for Car (car-usb.h), as root. Started by Car through pkexec (polkit action
 * org.vibeos.car-usb) when the user turns on "Connect to car by USB", with its standard input and output one unix
 * socket to Car:
 *
 *   vibeos-car-usbd listen
 *
 * It takes the phone's USB port for the drive: the gadget bound there (the debug gadget's network) is unbound and kept
 * aside, and a listener gadget is bound in its place (18d1:d002, one FunctionFS vendor interface handed every control
 * request). It answers the car's accessory requests; at START it binds the accessory gadget (18d1:2d00, two bulk
 * endpoints) and, once the car has configured it, bridges the endpoints to a socket pair and hands Car one end
 * ("accessory", the descriptor with it). A frame Car writes goes to the car in one USB transfer: some cars want each
 * of the protocol's frames in a transfer of its own.
 *
 * It ends, and binds the gadget that was there again, when Car lets it go (its socket closes), when the car goes
 * (FunctionFS's disable or unbind), on SIGTERM, or after LISTEN_MINUTES with no car. While it runs,
 * /run/vibeos/car-usb-active says so, for the phone's USB watchdogs to leave the port alone.
 *
 * To Car, a line each: "listening", "car-asked" (the car asked for the accessory), "accessory" (with the session's
 * socket), "ended REASON", "error TEXT". */
#include "car-usb.h"

#include <endian.h>
#include <errno.h>
#include <fcntl.h>
#include <glib.h>
#include <linux/usb/functionfs.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONFIGFS "/sys/kernel/config"
#define GADGETS CONFIGFS "/usb_gadget"
#define GADGET GADGETS "/vibeos-car"
#define UDC_DIR "/sys/class/udc"
#define FFS "/run/vibeos-car-usb"
#define ACTIVE_FLAG "/run/vibeos/car-usb-active"
#define LISTEN_MINUTES 10
/* a frame of the protocol at most: its 4-byte header, a 4-byte total for a first fragment, 64 KiB of payload */
#define MAX_FRAME (8 + 65535)

static char udc[128];
static char previous[256];         /* the gadget bound before, rebound at the end */
static int ep0 = -1, ep_in = -1, ep_out = -1;
static int session[2] = { -1, -1 };
static volatile sig_atomic_t stopping;

static void
tell (const char *format, ...)
{
    va_list args;
    va_start (args, format);
    g_autofree char *text = g_strdup_vprintf (format, args);
    va_end (args);
    g_autofree char *line = g_strconcat (text, "\n", NULL);
    if (write (STDOUT_FILENO, line, strlen (line)) < 0)
        stopping = 1;
    g_printerr ("vibeos-car-usbd: %s\n", text);
}

static bool
put (const char *path, const char *text)
{
    int fd = open (path, O_WRONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t n = write (fd, text, strlen (text));
    close (fd);
    return n == (ssize_t) strlen (text);
}

static bool
put_at (const char *dir, const char *name, const char *text)
{
    g_autofree char *path = g_build_filename (dir, name, NULL);
    return put (path, text);
}

static bool
write_blob (int fd, GBytes *blob)
{
    gsize n;
    const void *data = g_bytes_get_data (blob, &n);
    return write (fd, data, n) == (ssize_t) n;
}

/* ---- the gadgets ---- */

static bool
find_udc (void)
{
    g_autoptr (GDir) dir = g_dir_open (UDC_DIR, 0, NULL);
    const char *name = dir ? g_dir_read_name (dir) : NULL;
    if (!name)
        return false;
    g_strlcpy (udc, name, sizeof udc);
    return true;
}

/* the gadget bound to the port now: unbound and kept aside */
static void
set_aside (void)
{
    g_autoptr (GDir) dir = g_dir_open (GADGETS, 0, NULL);
    const char *name;
    while (dir && (name = g_dir_read_name (dir))) {
        if (!strcmp (name, "vibeos-car"))
            continue;
        g_autofree char *file = g_build_filename (GADGETS, name, "UDC", NULL);
        g_autofree char *bound = NULL;
        if (g_file_get_contents (file, &bound, NULL, NULL) && !strcmp (g_strstrip (bound), udc)) {
            g_strlcpy (previous, name, sizeof previous);
            put (file, "\n");
            g_printerr ("vibeos-car-usbd: the gadget %s set aside\n", name);
        }
    }
}

static void
bring_back (void)
{
    if (!previous[0])
        return;
    g_autofree char *file = g_build_filename (GADGETS, previous, "UDC", NULL);
    if (!put (file, udc))
        g_printerr ("vibeos-car-usbd: the gadget %s not bound again: %s\n", previous, g_strerror (errno));
    else
        g_printerr ("vibeos-car-usbd: the gadget %s bound again\n", previous);
}

static void
gadget_down (void)
{
    if (ep_in >= 0)
        close (ep_in);
    if (ep_out >= 0)
        close (ep_out);
    ep_in = ep_out = -1;
    put_at (GADGET, "UDC", "\n");
    if (ep0 >= 0)
        close (ep0);
    ep0 = -1;
    umount2 (FFS, MNT_DETACH);
    unlink (GADGET "/configs/c.1/ffs.car");
    rmdir (GADGET "/configs/c.1/strings/0x409");
    rmdir (GADGET "/configs/c.1");
    rmdir (GADGET "/functions/ffs.car");
    rmdir (GADGET "/strings/0x409");
    rmdir (GADGET);
}

static bool
gadget_up (bool accessory)
{
    g_autofree char *product = g_strdup_printf ("0x%04x", accessory ? CAR_USB_ACCESSORY : CAR_USB_LISTENER);
    g_autofree char *vendor = g_strdup_printf ("0x%04x", CAR_USB_VENDOR);
    if (g_mkdir_with_parents (GADGET "/strings/0x409", 0755) || g_mkdir_with_parents (GADGET "/configs/c.1/strings/0x409", 0755) ||
        g_mkdir_with_parents (GADGET "/functions/ffs.car", 0755))
        return false;
    put_at (GADGET, "idVendor", vendor);
    put_at (GADGET, "idProduct", product);
    put_at (GADGET, "bcdUSB", "0x0200");
    put_at (GADGET "/strings/0x409", "manufacturer", "VibeOS");
    put_at (GADGET "/strings/0x409", "product", accessory ? "VibeOS Car accessory" : "VibeOS Car");
    put_at (GADGET "/strings/0x409", "serialnumber", "vibeos-car");
    put_at (GADGET "/configs/c.1/strings/0x409", "configuration", "Car");
    put_at (GADGET "/configs/c.1", "MaxPower", "500");
    if (symlink (GADGET "/functions/ffs.car", GADGET "/configs/c.1/ffs.car") && errno != EEXIST)
        return false;
    g_mkdir_with_parents (FFS, 0700);
    if (mount ("car", FFS, "functionfs", 0, NULL))
        return false;
    ep0 = open (FFS "/ep0", O_RDWR | O_CLOEXEC);
    if (ep0 < 0)
        return false;
    g_autoptr (GBytes) descriptors = car_usb_descriptors (accessory);
    g_autoptr (GBytes) strings = car_usb_strings ();
    if (!write_blob (ep0, descriptors) || !write_blob (ep0, strings))
        return false;
    return put_at (GADGET, "UDC", udc);
}

/* ---- the session's bridge: the car's endpoints to Car's socket ---- */

static bool
read_all (int fd, uint8_t *buf, size_t n)
{
    while (n) {
        ssize_t r = read (fd, buf, n);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return false;
        buf += r;
        n -= (size_t) r;
    }
    return true;
}

/* Car's frames to the car, one in each USB transfer */
static void *
to_car (void *data)
{
    uint8_t *frame = g_malloc (MAX_FRAME);
    for (;;) {
        if (!read_all (session[0], frame, 4))
            break;
        size_t head = 4;
        /* a first fragment that is not the last has the message's total length after the header */
        if ((frame[1] & 0x03) == 0x01) {
            if (!read_all (session[0], frame + 4, 4))
                break;
            head = 8;
        }
        size_t len = (size_t) frame[2] << 8 | frame[3];
        if (!read_all (session[0], frame + head, len))
            break;
        if (write (ep_in, frame, head + len) != (ssize_t) (head + len))
            break;
    }
    g_free (frame);
    shutdown (session[0], SHUT_RDWR);
    return NULL;
}

/* the car's transfers to Car */
static void *
from_car (void *data)
{
    uint8_t *buf = g_malloc (16384);
    for (;;) {
        ssize_t n = read (ep_out, buf, 16384);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        if (write (session[0], buf, (size_t) n) != n)
            break;
    }
    g_free (buf);
    shutdown (session[0], SHUT_RDWR);
    return NULL;
}

static bool
hand_to_car (void)
{
    ep_in = open (FFS "/ep1", O_RDWR | O_CLOEXEC);
    ep_out = open (FFS "/ep2", O_RDWR | O_CLOEXEC);
    if (ep_in < 0 || ep_out < 0 || socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, session))
        return false;
    pthread_t a, b;
    if (pthread_create (&a, NULL, to_car, NULL) || pthread_create (&b, NULL, from_car, NULL))
        return false;
    pthread_detach (a);
    pthread_detach (b);
    /* the line, and the session's socket with it */
    static const char line[] = "accessory\n";
    struct iovec iov = { (void *) line, sizeof line - 1 };
    union {
        char buf[CMSG_SPACE (sizeof (int))];
        struct cmsghdr align;
    } control;
    memset (&control, 0, sizeof control);
    struct msghdr msg = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = control.buf,
                          .msg_controllen = sizeof control.buf };
    struct cmsghdr *c = CMSG_FIRSTHDR (&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN (sizeof (int));
    memcpy (CMSG_DATA (c), &session[1], sizeof (int));
    if (sendmsg (STDOUT_FILENO, &msg, MSG_NOSIGNAL) < 0)
        return false;
    close (session[1]);
    session[1] = -1;
    g_printerr ("vibeos-car-usbd: the accessory's endpoints handed to Car\n");
    return true;
}

/* ---- ep0 ---- */

typedef enum { GO_ON, ACCESSORY, CAR_GONE } Next;

static Next
on_setup (CarUsbAoa *aoa, const struct usb_ctrlrequest *r)
{
    CarUsbSetup s = { r->bRequestType, r->bRequest, le16toh (r->wValue), le16toh (r->wIndex), le16toh (r->wLength) };
    uint8_t reply[2];
    size_t reply_len;
    bool in = s.request_type & USB_DIR_IN;
    switch (car_usb_aoa_setup (aoa, &s, reply, &reply_len)) {
    case CAR_USB_REPLY:
        if (write (ep0, reply, MIN (reply_len, s.length)) < 0)
            g_printerr ("vibeos-car-usbd: reply %u: %s\n", s.request, g_strerror (errno));
        break;
    case CAR_USB_RECEIVE: {
        uint8_t data[256];
        ssize_t n = read (ep0, data, MIN (s.length, sizeof data));
        car_usb_aoa_data (aoa, &s, data, n > 0 ? (size_t) n : 0);
        break;
    }
    case CAR_USB_STALL:
        /* the opposite direction stalls it */
        if (in) {
            if (read (ep0, NULL, 0) < 0 && errno != EL2HLT)
                g_printerr ("vibeos-car-usbd: stall %u: %s\n", s.request, g_strerror (errno));
        } else {
            if (write (ep0, NULL, 0) < 0 && errno != EL2HLT)
                g_printerr ("vibeos-car-usbd: stall %u: %s\n", s.request, g_strerror (errno));
        }
        break;
    }
    if (aoa->started) {
        tell ("car-asked %s", car_usb_aoa_projection (aoa) ? "projection" : "other");
        return ACCESSORY;
    }
    return GO_ON;
}

/* ep0's events, and Car's socket, until the next step */
static Next
wait_events (CarUsbAoa *aoa, bool accessory, int minutes)
{
    gint64 end = minutes ? g_get_monotonic_time () + (gint64) minutes * 60 * G_USEC_PER_SEC : 0;
    bool enabled = false;
    while (!stopping) {
        struct pollfd fds[2] = { { ep0, POLLIN, 0 }, { STDIN_FILENO, POLLIN, 0 } };
        int r = poll (fds, 2, 1000);
        if (r < 0 && errno != EINTR)
            return CAR_GONE;
        if (end && g_get_monotonic_time () > end) {
            tell ("ended no-car");
            return CAR_GONE;
        }
        if (fds[1].revents) {
            char c;
            if (read (STDIN_FILENO, &c, 1) <= 0) {
                g_printerr ("vibeos-car-usbd: Car let go\n");
                return CAR_GONE;
            }
        }
        if (!(fds[0].revents & POLLIN))
            continue;
        struct usb_functionfs_event events[4];
        ssize_t n = read (ep0, events, sizeof events);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN)
                continue;
            return CAR_GONE;
        }
        for (ssize_t i = 0; i < n / (ssize_t) sizeof events[0]; i++) {
            switch (events[i].type) {
            case FUNCTIONFS_SETUP:
                if (!accessory && on_setup (aoa, &events[i].u.setup) == ACCESSORY)
                    return ACCESSORY;
                break;
            case FUNCTIONFS_ENABLE:
                if (accessory && !enabled) {
                    enabled = true;
                    if (!hand_to_car ()) {
                        tell ("error the accessory's endpoints");
                        return CAR_GONE;
                    }
                }
                break;
            case FUNCTIONFS_DISABLE:
            case FUNCTIONFS_UNBIND:
                /* the car went (the listener's port is disabled and enabled as hosts come and go) */
                if (accessory && enabled) {
                    tell ("ended car-gone");
                    return CAR_GONE;
                }
                break;
            default:
                break;
            }
        }
    }
    return CAR_GONE;
}

static void
on_stop (int sig)
{
    stopping = 1;
}

int
main (int argc, char **argv)
{
    if (argc != 2 || strcmp (argv[1], "listen")) {
        g_printerr ("usage: vibeos-car-usbd listen (as root, started by Car)\n");
        return 2;
    }
    if (geteuid () != 0) {
        g_printerr ("vibeos-car-usbd: needs root\n");
        return 2;
    }
    struct sigaction sa = { .sa_handler = on_stop };
    sigaction (SIGTERM, &sa, NULL);
    sigaction (SIGINT, &sa, NULL);
    sigaction (SIGHUP, &sa, NULL);
    signal (SIGPIPE, SIG_IGN);
    if (!find_udc ()) {
        tell ("error no USB device controller");
        return 1;
    }
    if (access (GADGETS, F_OK)) {
        tell ("error no USB gadget support (configfs)");
        return 1;
    }
    g_mkdir_with_parents ("/run/vibeos", 0755);
    g_file_set_contents (ACTIVE_FLAG, "car\n", -1, NULL);
    gadget_down ();            /* one left by a helper that was killed */
    set_aside ();
    int status = 0;
    CarUsbAoa aoa;
    car_usb_aoa_init (&aoa);
    if (!gadget_up (false)) {
        tell ("error the listener gadget: %s", g_strerror (errno));
        status = 1;
    } else {
        tell ("listening");
        if (wait_events (&aoa, false, LISTEN_MINUTES) == ACCESSORY) {
            /* the car looks for the accessory now: the listener goes, the accessory comes */
            gadget_down ();
            if (!gadget_up (true)) {
                tell ("error the accessory gadget: %s", g_strerror (errno));
                status = 1;
            } else {
                wait_events (&aoa, true, 0);
            }
        }
    }
    gadget_down ();
    if (session[0] >= 0)
        close (session[0]);
    car_usb_aoa_clear (&aoa);
    bring_back ();
    unlink (ACTIVE_FLAG);
    tell ("ended");
    return status;
}
