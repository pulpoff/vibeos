/* vr-pad: game pads (vr-pad.h). */
#include "vr-pad.h"

#include <libmanette.h>
#include <linux/input-event-codes.h>
#include <math.h>

#define DEAD 0.12

struct VrPad {
    ManetteMonitor *monitor;
    GPtrArray *devices;                 /* ManetteDevice, each with our handlers */
    VrPadPressed pressed;
    void *user;
    double stick_x, hat_x, trig_l, trig_r;
    bool btn_gas, btn_brake, dpad_left, dpad_right;
    bool drift, boost_a, boost_b, reset;
    bool trig_signed;                   /* an axis trigger that rests at -1 */
};

static void
press (VrPad *pad, VrPadButton b)
{
    if (pad->pressed)
        pad->pressed (b, pad->user);
}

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
        pad->boost_a = down;
        break;
    case BTN_TR:
        pad->boost_b = down;
        break;
    case BTN_NORTH:
        pad->reset = down;
        break;
    case BTN_TL2:
        pad->btn_brake = down;
        break;
    case BTN_TR2:
        pad->btn_gas = down;
        break;
    case BTN_START:
        if (down)
            press (pad, VR_PAD_PAUSE);
        break;
    case BTN_DPAD_UP:
        if (down)
            press (pad, VR_PAD_UP);
        break;
    case BTN_DPAD_DOWN:
        if (down)
            press (pad, VR_PAD_DOWN);
        break;
    case BTN_DPAD_LEFT:
        pad->dpad_left = down;
        if (down)
            press (pad, VR_PAD_LEFT);
        break;
    case BTN_DPAD_RIGHT:
        pad->dpad_right = down;
        if (down)
            press (pad, VR_PAD_RIGHT);
        break;
    default:
        if (down)
            press (pad, VR_PAD_OTHER);
        break;
    }
}

static void
on_press (ManetteDevice *dev, ManetteEvent *event, VrPad *pad)
{
    guint16 code;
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
    switch (axis) {
    case ABS_X:
        pad->stick_x = v;
        break;
    case ABS_Z:
    case ABS_RZ:
        if (v < -0.2)
            pad->trig_signed = true;
        if (pad->trig_signed)
            v = (v + 1.0) * 0.5;
        if (axis == ABS_Z)
            pad->trig_l = v;
        else
            pad->trig_r = v;
        break;
    default:
        break;
    }
}

static void
on_hat (ManetteDevice *dev, ManetteEvent *event, VrPad *pad)
{
    guint16 axis;
    gint8 v;
    if (!manette_event_get_hat (event, &axis, &v))
        return;
    if (axis == ABS_HAT0X) {
        if (v < 0 && pad->hat_x >= 0)
            press (pad, VR_PAD_LEFT);
        if (v > 0 && pad->hat_x <= 0)
            press (pad, VR_PAD_RIGHT);
        pad->hat_x = v;
    } else if (axis == ABS_HAT0Y) {
        if (v < 0)
            press (pad, VR_PAD_UP);
        else if (v > 0)
            press (pad, VR_PAD_DOWN);
    }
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
    g_message ("pad: %s", manette_device_get_name (dev));
}

static void
drop_device (VrPad *pad, ManetteDevice *dev)
{
    g_signal_handlers_disconnect_by_data (dev, pad);
    g_ptr_array_remove (pad->devices, dev);
    if (pad->devices->len == 0) {
        pad->stick_x = pad->hat_x = pad->trig_l = pad->trig_r = 0;
        pad->btn_gas = pad->btn_brake = pad->dpad_left = pad->dpad_right = false;
        pad->drift = pad->boost_a = pad->boost_b = pad->reset = false;
    }
}

static void
on_disconnected (ManetteDevice *dev, VrPad *pad)
{
    drop_device (pad, dev);
}

static void
on_connected (ManetteMonitor *monitor, ManetteDevice *dev, VrPad *pad)
{
    add_device (pad, dev);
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
    out->gas = pad->btn_gas ? 1.0f : (float) fmax (0.0, pad->trig_r);
    out->brake = pad->btn_brake ? 1.0f : (float) fmax (0.0, pad->trig_l);
    if (out->gas < 0.06f)
        out->gas = 0.0f;
    if (out->brake < 0.06f)
        out->brake = 0.0f;
    out->drift = pad->drift;
    out->boost = pad->boost_a || pad->boost_b;
    out->reset = pad->reset;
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
