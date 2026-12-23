/* virtual-pad: a virtual game pad on /dev/uinput, for pad-test.sh (tests only, not installed).
 *
 *   virtual-pad ds4|xbox|snes
 *
 * ds4   a DualShock 4 on Bluetooth as the kernel's hid-playstation makes it (054c:09cc, "Wireless Controller"): the
 *       pad libmanette's mapping database knows, with analog L2 and R2 and the d-pad as a hat
 * xbox  an Xbox Series pad on USB as xpad makes it (045e:0b12): its database entry, analog LT and RT
 * snes  a cheap SNES-style USB pad no database knows (its own ids): four face buttons, L and R, Select and Start,
 *       the d-pad as the X and Y axes, and no triggers at all
 *
 * Prints the device's directory in /sys, then reads commands, one a line, from its standard input:
 *
 *   press NAME | release NAME | tap NAME     south east west north l1 r1 l2 r2 select start home dup ddown dleft dright
 *   axis NAME VALUE                          x y (the left stick), l2 r2 (0 .. 1), hatx haty (-1, 0, 1); -1 .. 1
 *   sleep MS
 *
 * The names are positions (south is Cross, A, B on a Nintendo pad); each is sent as the code that pad's kernel
 * driver sends for it. The device goes at the end of the input. Needs write access to /dev/uinput (root, as a rule). */
#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    const char *name;
    int code;                           /* -1: this pad has none */
} Key;

typedef struct {
    const char *kind, *name;
    int bus, vendor, product, version;
    Key keys[16];
    int axes[8];                        /* ABS_* codes; -1 ends */
    int trigger_max;                    /* the triggers' range 0 .. max */
    int stick_min, stick_max;
} Pad;

static const Pad pads[] = {
    { "ds4", "Wireless Controller", BUS_BLUETOOTH, 0x054c, 0x09cc, 0x8100,
      { { "south", BTN_SOUTH }, { "east", BTN_EAST }, { "north", BTN_NORTH }, { "west", BTN_WEST },
        { "l1", BTN_TL }, { "r1", BTN_TR }, { "l2", BTN_TL2 }, { "r2", BTN_TR2 }, { "select", BTN_SELECT },
        { "start", BTN_START }, { "home", BTN_MODE }, { "thumbl", BTN_THUMBL }, { "thumbr", BTN_THUMBR },
        { NULL, 0 } },
      { ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_HAT0X, ABS_HAT0Y }, 255, 0, 255 },
    /* xpad's X and Y are BTN_X (0x133) and BTN_Y (0x134): west and north */
    { "xbox", "Microsoft Xbox Series S|X Controller", BUS_USB, 0x045e, 0x0b12, 0x0501,
      { { "south", BTN_A }, { "east", BTN_B }, { "west", BTN_X }, { "north", BTN_Y }, { "l1", BTN_TL },
        { "r1", BTN_TR }, { "select", BTN_SELECT }, { "start", BTN_START }, { "home", BTN_MODE },
        { "thumbl", BTN_THUMBL }, { "thumbr", BTN_THUMBR }, { NULL, 0 } },
      { ABS_X, ABS_Y, ABS_Z, ABS_RX, ABS_RY, ABS_RZ, ABS_HAT0X, ABS_HAT0Y }, 1023, -32768, 32767 },
    { "snes", "Generic USB SNES-style Gamepad", BUS_USB, 0x7a71, 0x0e5e, 0x0110,
      { { "south", BTN_SOUTH }, { "east", BTN_EAST }, { "north", BTN_NORTH }, { "west", BTN_WEST },
        { "l1", BTN_TL }, { "r1", BTN_TR }, { "select", BTN_SELECT }, { "start", BTN_START }, { NULL, 0 } },
      { ABS_X, ABS_Y, -1 }, 0, -127, 127 },
};

static const Pad *pad;
static int fd = -1;

static int
emit (int type, int code, int value)
{
    struct input_event ev;
    memset (&ev, 0, sizeof ev);
    ev.type = type;
    ev.code = code;
    ev.value = value;
    return write (fd, &ev, sizeof ev) == (ssize_t) sizeof ev ? 0 : -1;
}

static void
sync_ (void)
{
    emit (EV_SYN, SYN_REPORT, 0);
}

static int
has_axis (int code)
{
    for (int i = 0; i < 8 && pad->axes[i] >= 0; i++)
        if (pad->axes[i] == code)
            return 1;
    return 0;
}

static int
key_code (const char *name)
{
    for (int i = 0; pad->keys[i].name; i++)
        if (!strcmp (pad->keys[i].name, name))
            return pad->keys[i].code;
    return -1;
}

static void
axis (int code, double v)
{
    if (!has_axis (code))
        return;
    int value;
    if (code == ABS_Z || code == ABS_RZ)
        value = (int) (v * pad->trigger_max + 0.5);
    else if (code == ABS_HAT0X || code == ABS_HAT0Y)
        value = v < -0.5 ? -1 : v > 0.5 ? 1 : 0;
    else
        value = (int) (pad->stick_min + (v + 1.0) * 0.5 * (pad->stick_max - pad->stick_min) + 0.5);
    emit (EV_ABS, code, value);
    sync_ ();
}

/* a button by name: a key, or for a pad that has them as axes, the triggers and the d-pad */
static void
button (const char *name, int down)
{
    int code = key_code (name);
    if (code >= 0) {
        emit (EV_KEY, code, down);
        sync_ ();
        return;
    }
    if (!strcmp (name, "l2"))
        axis (ABS_Z, down);
    else if (!strcmp (name, "r2"))
        axis (ABS_RZ, down);
    else if (!strncmp (name, "d", 1) && has_axis (ABS_HAT0X)) {
        int x = !strcmp (name, "dleft") ? -1 : !strcmp (name, "dright") ? 1 : 0;
        int y = !strcmp (name, "dup") ? -1 : !strcmp (name, "ddown") ? 1 : 0;
        axis (x ? ABS_HAT0X : ABS_HAT0Y, down ? (x ? x : y) : 0);
    } else if (!strncmp (name, "d", 1)) {
        /* the d-pad as the stick's axes, as such pads have it */
        int x = !strcmp (name, "dleft") ? -1 : !strcmp (name, "dright") ? 1 : 0;
        int y = !strcmp (name, "dup") ? -1 : !strcmp (name, "ddown") ? 1 : 0;
        axis (x ? ABS_X : ABS_Y, down ? (x ? x : y) : 0);
    } else {
        fprintf (stderr, "virtual-pad: %s has no %s\n", pad->kind, name);
    }
}

static void
sleep_ms (long ms)
{
    struct timespec t = { ms / 1000, (ms % 1000) * 1000000L };
    while (nanosleep (&t, &t) < 0 && errno == EINTR)
        ;
}

int
main (int argc, char **argv)
{
    for (unsigned i = 0; argc == 2 && i < sizeof pads / sizeof *pads; i++)
        if (!strcmp (argv[1], pads[i].kind))
            pad = &pads[i];
    if (!pad) {
        fprintf (stderr, "usage: virtual-pad ds4|xbox|snes\n");
        return 2;
    }
    fd = open ("/dev/uinput", O_WRONLY | O_CLOEXEC);
    if (fd < 0) {
        perror ("/dev/uinput");
        return 77;
    }
    ioctl (fd, UI_SET_EVBIT, EV_KEY);
    for (int i = 0; pad->keys[i].name; i++)
        ioctl (fd, UI_SET_KEYBIT, pad->keys[i].code);
    ioctl (fd, UI_SET_EVBIT, EV_ABS);
    for (int i = 0; i < 8 && pad->axes[i] >= 0; i++) {
        int code = pad->axes[i];
        struct uinput_abs_setup abs;
        memset (&abs, 0, sizeof abs);
        abs.code = code;
        if (code == ABS_Z || code == ABS_RZ) {
            abs.absinfo.maximum = pad->trigger_max;
        } else if (code == ABS_HAT0X || code == ABS_HAT0Y) {
            abs.absinfo.minimum = -1;
            abs.absinfo.maximum = 1;
        } else {
            abs.absinfo.minimum = pad->stick_min;
            abs.absinfo.maximum = pad->stick_max;
            abs.absinfo.value = (pad->stick_min + pad->stick_max) / 2;
            abs.absinfo.flat = (pad->stick_max - pad->stick_min) / 64;
        }
        ioctl (fd, UI_SET_ABSBIT, code);
        ioctl (fd, UI_ABS_SETUP, &abs);
    }
    struct uinput_setup setup;
    memset (&setup, 0, sizeof setup);
    setup.id.bustype = pad->bus;
    setup.id.vendor = pad->vendor;
    setup.id.product = pad->product;
    setup.id.version = pad->version;
    snprintf (setup.name, sizeof setup.name, "%s", pad->name);
    if (ioctl (fd, UI_DEV_SETUP, &setup) < 0 || ioctl (fd, UI_DEV_CREATE) < 0) {
        perror ("uinput");
        return 1;
    }
    char sysname[64] = "";
    ioctl (fd, UI_GET_SYSNAME (sizeof sysname), sysname);
    printf ("/sys/devices/virtual/input/%s\n", sysname);
    fflush (stdout);

    char line[256];
    while (fgets (line, sizeof line, stdin)) {
        char cmd[32] = "", name[32] = "";
        double v = 0;
        int n = sscanf (line, "%31s %31s %lf", cmd, name, &v);
        if (n < 1 || cmd[0] == '#')
            continue;
        if (!strcmp (cmd, "press"))
            button (name, 1);
        else if (!strcmp (cmd, "release"))
            button (name, 0);
        else if (!strcmp (cmd, "tap")) {
            button (name, 1);
            sleep_ms (90);
            button (name, 0);
        } else if (!strcmp (cmd, "axis")) {
            int code = !strcmp (name, "x") ? ABS_X : !strcmp (name, "y") ? ABS_Y : !strcmp (name, "l2") ? ABS_Z
                       : !strcmp (name, "r2") ? ABS_RZ : !strcmp (name, "hatx") ? ABS_HAT0X
                       : !strcmp (name, "haty") ? ABS_HAT0Y : -1;
            if (code >= 0)
                axis (code, v);
        } else if (!strcmp (cmd, "sleep")) {
            sleep_ms (atol (name));
        } else {
            fprintf (stderr, "virtual-pad: what is %s?\n", cmd);
        }
    }
    ioctl (fd, UI_DEV_DESTROY);
    close (fd);
    return 0;
}
