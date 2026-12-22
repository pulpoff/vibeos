/* vr-pad: game pads (vr-pad.h). */
#include "vr-pad.h"

#include <libmanette.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define DEAD 0.12
/* the stick as a direction in the menus: pushed past PUSH, let go under REST */
#define PUSH 0.6
#define REST 0.35
/* a direction held steps again, as a held arrow key does */
#define REPEAT_DELAY_MS 380
#define REPEAT_MS 130

struct VrPad {
    ManetteMonitor *monitor;
    GPtrArray *devices;                 /* ManetteDevice, each with our handlers */
    ManetteDevice *last;                /* the one played last (not a reference: cleared when it goes) */
    VrPadPressed pressed;
    void *user;
    double stick_x, stick_y, trig_l, trig_r;
    int hat_x, hat_y;
    bool btn_gas, btn_brake, shoulder_l, shoulder_r;
    bool dpad_left, dpad_right, dpad_up, dpad_down;
    bool drift, boost, reset, peek;
    bool trig_signed;                   /* an axis trigger that rests at -1 */
    bool triggers;                      /* the pad played last has L2 and R2 */
    VrPadFamily family;
    int stick_dir_x, stick_dir_y;
    int dir_x, dir_y;                   /* the direction held, for the menus */
    guint repeat;
};

static void
press (VrPad *pad, VrPadButton b)
{
    if (pad->pressed)
        pad->pressed (b, pad->user);
}

VrPadFamily
vr_pad_family_of (const char *guid, const char *name)
{
    /* the SDL GUID: bus, then the vendor's id little-endian in its fifth and sixth bytes */
    unsigned vendor = 0;
    if (guid && strlen (guid) >= 12) {
        char hex[5] = { guid[10], guid[11], guid[8], guid[9], 0 };
        vendor = (unsigned) strtoul (hex, NULL, 16);
    }
    if (vendor == 0x054c)
        return VR_FAMILY_PLAYSTATION;
    if (vendor == 0x057e)
        return VR_FAMILY_NINTENDO;
    if (vendor == 0x045e)
        return VR_FAMILY_XBOX;
    if (name) {
        g_autofree char *n = g_ascii_strdown (name, -1);
        if (strstr (n, "dualsense") || strstr (n, "dualshock") || strstr (n, "playstation") || strstr (n, "ps4")
            || strstr (n, "ps5") || strstr (n, "ps3") || strstr (n, "sony"))
            return VR_FAMILY_PLAYSTATION;
        if (strstr (n, "nintendo") || strstr (n, "switch") || strstr (n, "pro controller") || strstr (n, "joy-con"))
            return VR_FAMILY_NINTENDO;
        /* a DualShock 4 on Bluetooth calls itself only "Wireless Controller" */
        if (g_str_equal (n, "wireless controller"))
            return VR_FAMILY_PLAYSTATION;
    }
    return VR_FAMILY_XBOX;
}

static bool
has_triggers (ManetteDevice *dev)
{
    return manette_device_has_input (dev, EV_ABS, ABS_Z) || manette_device_has_input (dev, EV_ABS, ABS_RZ)
           || manette_device_has_input (dev, EV_KEY, BTN_TL2) || manette_device_has_input (dev, EV_KEY, BTN_TR2);
}

/* the pad being played: its family and triggers for the prompts and the shoulders */
static void
played (VrPad *pad, ManetteDevice *dev)
{
    if (dev == pad->last)
        return;
    pad->last = dev;
    pad->family = vr_pad_family_of (manette_device_get_guid (dev), manette_device_get_name (dev));
    pad->triggers = has_triggers (dev);
}

/* ---- the menus' direction, from the d-pad, the hat and the stick ---- */

static gboolean
repeat_step (gpointer data)
{
    VrPad *pad = data;
    if (pad->dir_y)
        press (pad, pad->dir_y < 0 ? VR_PAD_UP : VR_PAD_DOWN);
    else if (pad->dir_x)
        press (pad, pad->dir_x < 0 ? VR_PAD_LEFT : VR_PAD_RIGHT);
    else {
        pad->repeat = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean
repeat_start (gpointer data)
{
    VrPad *pad = data;
    pad->repeat = g_timeout_add (REPEAT_MS, repeat_step, pad);
    repeat_step (pad);
    return G_SOURCE_REMOVE;
}

static void
direction (VrPad *pad)
{
    int x = (pad->dpad_right || pad->hat_x > 0 || pad->stick_dir_x > 0) - (pad->dpad_left || pad->hat_x < 0 || pad->stick_dir_x < 0);
    int y = (pad->dpad_down || pad->hat_y > 0 || pad->stick_dir_y > 0) - (pad->dpad_up || pad->hat_y < 0 || pad->stick_dir_y < 0);
    if (x == pad->dir_x && y == pad->dir_y)
        return;
    bool new_y = y && y != pad->dir_y, new_x = x && x != pad->dir_x;
    pad->dir_x = x;
    pad->dir_y = y;
    if (pad->repeat) {
        g_source_remove (pad->repeat);
        pad->repeat = 0;
    }
    if (new_y)
        press (pad, y < 0 ? VR_PAD_UP : VR_PAD_DOWN);
    else if (new_x)
        press (pad, x < 0 ? VR_PAD_LEFT : VR_PAD_RIGHT);
    if (x || y)
        pad->repeat = g_timeout_add (REPEAT_DELAY_MS, repeat_start, pad);
}

static int
stick_dir (double v, int dir)
{
    if (v <= -PUSH)
        return -1;
    if (v >= PUSH)
        return 1;
    if (fabs (v) < REST)
        return 0;
    return dir;
}

/* ---- events ---- */

static void
button (VrPad *pad, guint16 code, bool down)
{
    switch (code) {
    case BTN_SOUTH:
        pad->drift = down;
        if (down)
            press (pad, VR_PAD_CHOOSE);
        break;
    case BTN_EAST:
        if (down)
            press (pad, VR_PAD_BACK);
        break;
    case BTN_WEST:
        pad->boost = down;
        break;
    case BTN_NORTH:
        pad->reset = down;
        break;
    case BTN_TR:
        pad->shoulder_r = down;
        break;
    case BTN_TL:
        pad->shoulder_l = down;
        break;
    case BTN_TL2:
        pad->triggers = true;
        pad->btn_brake = down;
        break;
    case BTN_TR2:
        pad->triggers = true;
        pad->btn_gas = down;
        break;
    case BTN_START:
        if (down)
            press (pad, VR_PAD_PAUSE);
        return;
    case BTN_SELECT:
        pad->peek = down;
        if (down)
            press (pad, VR_PAD_PEEK);
        return;
    case BTN_MODE:
        /* Home: the shell's */
        return;
    case BTN_DPAD_UP:
        pad->dpad_up = down;
        direction (pad);
        break;
    case BTN_DPAD_DOWN:
        pad->dpad_down = down;
        direction (pad);
        break;
    case BTN_DPAD_LEFT:
        pad->dpad_left = down;
        direction (pad);
        break;
    case BTN_DPAD_RIGHT:
        pad->dpad_right = down;
        direction (pad);
        break;
    default:
        if (down)
            press (pad, VR_PAD_OTHER);
        return;
    }
    if (down && code != BTN_SOUTH && code != BTN_EAST)
        press (pad, VR_PAD_ACTIVE);
}

static void
on_press (ManetteDevice *dev, ManetteEvent *event, VrPad *pad)
{
    guint16 code;
    played (pad, dev);
    if (manette_event_get_button (event, &code))
        button (pad, code, true);
}

static void
on_release (ManetteDevice *dev, ManetteEvent *event, VrPad *pad)
{
    guint16 code;
    if (manette_event_get_button (event, &code))
        button (pad, code, false);
}

static void
on_axis (ManetteDevice *dev, ManetteEvent *event, VrPad *pad)
{
    guint16 axis;
    double v;
    if (!manette_event_get_absolute (event, &axis, &v))
        return;
    bool active = false;
    switch (axis) {
    case ABS_X:
        pad->stick_x = v;
        pad->stick_dir_x = stick_dir (v, pad->stick_dir_x);
        direction (pad);
        active = fabs (v) > REST;
        break;
    case ABS_Y:
        pad->stick_y = v;
        pad->stick_dir_y = stick_dir (v, pad->stick_dir_y);
        direction (pad);
        active = fabs (v) > REST;
        break;
    case ABS_Z:
    case ABS_RZ:
        pad->triggers = true;
        if (v < -0.2)
            pad->trig_signed = true;
        if (pad->trig_signed)
            v = (v + 1.0) * 0.5;
        if (axis == ABS_Z)
            pad->trig_l = v;
        else
            pad->trig_r = v;
        active = v > 0.25;
        break;
    default:
        return;
    }
    if (active) {
        played (pad, dev);
        press (pad, VR_PAD_ACTIVE);
    }
}

static void
on_hat (ManetteDevice *dev, ManetteEvent *event, VrPad *pad)
{
    guint16 axis;
    gint8 v;
    if (!manette_event_get_hat (event, &axis, &v))
        return;
    played (pad, dev);
    if (axis == ABS_HAT0X)
        pad->hat_x = v;
    else if (axis == ABS_HAT0Y)
        pad->hat_y = v;
    else
        return;
    direction (pad);
    if (v)
        press (pad, VR_PAD_ACTIVE);
}

static void on_disconnected (ManetteDevice *dev, VrPad *pad);

static void
add_device (VrPad *pad, ManetteDevice *dev)
{
    g_ptr_array_add (pad->devices, g_object_ref (dev));
    g_signal_connect (dev, "button-press-event", G_CALLBACK (on_press), pad);
    g_signal_connect (dev, "button-release-event", G_CALLBACK (on_release), pad);
    g_signal_connect (dev, "absolute-axis-event", G_CALLBACK (on_axis), pad);
    g_signal_connect (dev, "hat-axis-event", G_CALLBACK (on_hat), pad);
    g_signal_connect (dev, "disconnected", G_CALLBACK (on_disconnected), pad);
    pad->last = NULL;
    played (pad, dev);
    static const char *const families[3] = { "xbox", "playstation", "nintendo" };
    g_message ("pad: %s (%s), %s, %s", manette_device_get_name (dev), manette_device_get_guid (dev),
               families[pad->family], pad->triggers ? "triggers" : "no triggers: L1 and R1 brake and gas");
}

static void
drop_device (VrPad *pad, ManetteDevice *dev)
{
    g_signal_handlers_disconnect_by_data (dev, pad);
    if (pad->last == dev)
        pad->last = NULL;
    g_ptr_array_remove (pad->devices, dev);
    if (pad->devices->len == 0) {
        pad->stick_x = pad->stick_y = pad->trig_l = pad->trig_r = 0;
        pad->hat_x = pad->hat_y = 0;
        pad->stick_dir_x = pad->stick_dir_y = 0;
        pad->btn_gas = pad->btn_brake = pad->shoulder_l = pad->shoulder_r = false;
        pad->dpad_left = pad->dpad_right = pad->dpad_up = pad->dpad_down = false;
        pad->drift = pad->boost = pad->reset = pad->peek = false;
        direction (pad);
    } else {
        played (pad, g_ptr_array_index (pad->devices, pad->devices->len - 1));
    }
}

static void
on_disconnected (ManetteDevice *dev, VrPad *pad)
{
    g_message ("pad gone: %s", manette_device_get_name (dev));
    drop_device (pad, dev);
    if (pad->devices->len == 0)
        press (pad, VR_PAD_DISCONNECTED);
}

static void
on_connected (ManetteMonitor *monitor, ManetteDevice *dev, VrPad *pad)
{
    add_device (pad, dev);
    press (pad, VR_PAD_CONNECTED);
}

VrPad *
vr_pad_new (VrPadPressed pressed, void *user)
{
    VrPad *pad = g_new0 (VrPad, 1);
    pad->pressed = pressed;
    pad->user = user;
    pad->devices = g_ptr_array_new_with_free_func (g_object_unref);
    pad->monitor = manette_monitor_new ();
    g_signal_connect (pad->monitor, "device-connected", G_CALLBACK (on_connected), pad);
    g_autoptr (ManetteMonitorIter) it = manette_monitor_iterate (pad->monitor);
    ManetteDevice *dev;
    while (manette_monitor_iter_next (it, &dev))
        add_device (pad, dev);
    return pad;
}

void
vr_pad_free (VrPad *pad)
{
    if (!pad)
        return;
    if (pad->repeat)
        g_source_remove (pad->repeat);
    for (guint i = 0; i < pad->devices->len; i++)
        g_signal_handlers_disconnect_by_data (g_ptr_array_index (pad->devices, i), pad);
    g_ptr_array_unref (pad->devices);
    g_signal_handlers_disconnect_by_data (pad->monitor, pad);
    g_object_unref (pad->monitor);
    g_free (pad);
}

void
vr_pad_state (VrPad *pad, VrPadState *out)
{
    double x = pad->stick_x;
    x = fabs (x) < DEAD ? 0.0 : (x - copysign (DEAD, x)) / (1.0 - DEAD);
    if (pad->dpad_left || pad->hat_x < 0)
        x = -1.0;
    if (pad->dpad_right || pad->hat_x > 0)
        x = 1.0;
    out->connected = pad->devices->len > 0;
    /* a little curve: fine steering near the middle */
    out->steer = (float) (x * fabs (x) * 0.4 + x * 0.6);
    bool shoulder_gas = !pad->triggers && pad->shoulder_r, shoulder_brake = !pad->triggers && pad->shoulder_l;
    out->gas = (pad->btn_gas || shoulder_gas) ? 1.0f : (float) fmax (0.0, pad->trig_r);
    out->brake = (pad->btn_brake || shoulder_brake) ? 1.0f : (float) fmax (0.0, pad->trig_l);
    if (out->gas < 0.06f)
        out->gas = 0.0f;
    if (out->brake < 0.06f)
        out->brake = 0.0f;
    out->drift = pad->drift || (pad->triggers && pad->shoulder_l);
    out->boost = pad->boost || (pad->triggers && pad->shoulder_r);
    out->reset = pad->reset;
    out->peek = pad->peek;
    out->family = pad->family;
    out->triggers = pad->triggers;
}

void
vr_pad_rumble (VrPad *pad, float strong, float weak, int ms)
{
    for (guint i = 0; i < pad->devices->len; i++) {
        ManetteDevice *dev = g_ptr_array_index (pad->devices, i);
        if (manette_device_has_rumble (dev))
            manette_device_rumble (dev, (guint16) (fminf (strong, 1.0f) * 65535.0f),
                                   (guint16) (fminf (weak, 1.0f) * 65535.0f), (guint16) ms);
    }
}
