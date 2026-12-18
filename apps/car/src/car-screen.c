/* The car's screen as a virtual monitor of mutter's (car-screen.h).
 *
 * The steps, each waiting for the one before: a RemoteDesktop session (for the touches), a ScreenCast session tied
 * to it, RecordVirtual with one mode at the visible size, then Start. Mutter makes the monitor and says which
 * PipeWire node has its pictures (PipeWireStreamAdded); pipewiresrc records it into an appsink that keeps only the
 * latest. Both sessions end with Stop, or when Car's bus connection goes. */
#include "car-screen.h"
#include "car-proto.h"

#include <gio/gio.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <string.h>

#define MUTTER_RD "org.gnome.Mutter.RemoteDesktop"
#define MUTTER_RD_PATH "/org/gnome/Mutter/RemoteDesktop"
#define MUTTER_RD_SESSION "org.gnome.Mutter.RemoteDesktop.Session"
#define MUTTER_SC "org.gnome.Mutter.ScreenCast"
#define MUTTER_SC_PATH "/org/gnome/Mutter/ScreenCast"
#define MUTTER_SC_SESSION "org.gnome.Mutter.ScreenCast.Session"
#define MUTTER_SC_STREAM "org.gnome.Mutter.ScreenCast.Stream"
#define DISPLAY_CONFIG "org.gnome.Mutter.DisplayConfig"
#define DISPLAY_CONFIG_PATH "/org/gnome/Mutter/DisplayConfig"
#define VIRTUAL_PRODUCT "Virtual remote monitor"

/* the slots mutter is told of: a pointer's id modulo this */
#define SLOTS 10

struct _CarScreen {
    gatomicrefcount refs;
    bool closed;                          /* freed, failed or closed: no more callbacks */
    CarLog *log;
    CarScreenCallbacks callbacks;
    void *user;
    GMainContext *context;
    GCancellable *cancel;
    GDBusConnection *bus;
    int width, height;                    /* the picture the car gets */
    int view_width, view_height;          /* the monitor: the visible part */
    int touch_width, touch_height;
    int fps;
    char *rd_path, *sc_path, *stream_path;
    guint closed_sub, stream_sub;
    GHashTable *virtual_before;           /* virtual monitors' connectors before Car's */
    char *connector;
    GstElement *pipeline;
    GstElement *sink;

    GMutex lock;                          /* the streaming thread's: latest and notify */
    GstSample *latest;
    bool notify;                          /* a frame notification is on its way to the main context */

    bool dirty;
    GstSample *taken;                     /* what the last car_screen_take gave out, mapped */
    GstMapInfo taken_map;
    GstVideoInfo *taken_info;
    uint8_t *padded;                      /* the picture with its margins, when it has margins */

    bool slot_down[SLOTS];
};

static CarScreen *
screen_ref (CarScreen *s)
{
    g_atomic_ref_count_inc (&s->refs);
    return s;
}

static void release_taken (CarScreen *s);

static void
screen_unref (CarScreen *s)
{
    if (!g_atomic_ref_count_dec (&s->refs))
        return;
    g_clear_pointer (&s->latest, gst_sample_unref);
    release_taken (s);
    g_mutex_clear (&s->lock);
    g_clear_object (&s->cancel);
    g_clear_object (&s->bus);
    g_clear_pointer (&s->virtual_before, g_hash_table_unref);
    g_main_context_unref (s->context);
    g_free (s->rd_path);
    g_free (s->sc_path);
    g_free (s->stream_path);
    g_free (s->connector);
    g_free (s->padded);
    g_free (s);
}

static void
fail (CarScreen *s, const char *what, const GError *error)
{
    if (s->closed)
        return;
    s->closed = true;
    g_autofree char *msg = g_strdup_printf ("%s: %s", what, error ? error->message : "failed");
    car_log_add (s->log, "car screen: %s", msg);
    if (s->callbacks.closed)
        s->callbacks.closed (s->user, msg);
}

/* ---- the pictures ---- */

static void
release_taken (CarScreen *s)
{
    if (!s->taken)
        return;
    gst_buffer_unmap (gst_sample_get_buffer (s->taken), &s->taken_map);
    g_clear_pointer (&s->taken, gst_sample_unref);
    g_clear_pointer (&s->taken_info, gst_video_info_free);
}

static gboolean
frame_arrived (gpointer data)
{
    CarScreen *s = data;
    g_mutex_lock (&s->lock);
    s->notify = false;
    g_mutex_unlock (&s->lock);
    if (s->closed)
        return G_SOURCE_REMOVE;
    s->dirty = true;
    if (s->callbacks.frame)
        s->callbacks.frame (s->user);
    return G_SOURCE_REMOVE;
}

static GstFlowReturn
new_sample (GstAppSink *sink, gpointer data)
{
    CarScreen *s = data;   /* alive: the pipeline is stopped before the screen is let go */
    GstSample *sample = gst_app_sink_pull_sample (sink);
    if (!sample)
        return GST_FLOW_EOS;
    g_mutex_lock (&s->lock);
    if (s->latest)
        gst_sample_unref (s->latest);
    s->latest = sample;
    bool send = !s->notify;
    s->notify = true;
    g_mutex_unlock (&s->lock);
    if (send)
        g_main_context_invoke_full (s->context, G_PRIORITY_DEFAULT, frame_arrived, screen_ref (s),
                                    (GDestroyNotify) screen_unref);
    return GST_FLOW_OK;
}

static gboolean
on_bus_message (GstBus *bus, GstMessage *message, gpointer data)
{
    CarScreen *s = data;
    if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR) {
        g_autoptr (GError) error = NULL;
        gst_message_parse_error (message, &error, NULL);
        fail (s, "recording", error);
    } else if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS) {
        fail (s, "recording", NULL);
    }
    return G_SOURCE_CONTINUE;
}

static void
record (CarScreen *s, guint32 node)
{
    if (s->pipeline)
        return;
    /* always-copy: a buffer of mutter's goes back to it at once, the latest picture is kept as long as the car
     * needs it */
    g_autofree char *desc = g_strdup_printf (
        "pipewiresrc path=%u always-copy=true do-timestamp=true client-name=vibeos-car ! "
        "videoconvert ! video/x-raw,format=BGRx,width=%d,height=%d ! "
        "appsink name=sink sync=false max-buffers=1 drop=true",
        node, s->view_width, s->view_height);
    g_autoptr (GError) error = NULL;
    GstElement *p = gst_parse_launch (desc, &error);
    if (!p) {
        fail (s, "the recording pipeline", error);
        return;
    }
    s->pipeline = p;
    s->sink = gst_bin_get_by_name (GST_BIN (p), "sink");
    GstAppSinkCallbacks cb = { .new_sample = new_sample };
    gst_app_sink_set_callbacks (GST_APP_SINK (s->sink), &cb, s, NULL);
    g_autoptr (GstBus) bus = gst_pipeline_get_bus (GST_PIPELINE (p));
    gst_bus_add_watch (bus, on_bus_message, s);
    if (gst_element_set_state (p, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
        fail (s, "recording", NULL);
    else
        car_log_add (s->log, "car screen: recording PipeWire node %u", node);
}

bool
car_screen_dirty (CarScreen *s)
{
    return s->dirty;
}

bool
car_screen_take (CarScreen *s, const uint8_t **pixels, int *stride)
{
    g_mutex_lock (&s->lock);
    GstSample *sample = s->latest ? gst_sample_ref (s->latest) : NULL;
    g_mutex_unlock (&s->lock);
    if (!sample)
        return false;
    s->dirty = false;
    if (sample != s->taken) {
        release_taken (s);
        GstVideoInfo info;
        GstCaps *caps = gst_sample_get_caps (sample);
        GstBuffer *buf = gst_sample_get_buffer (sample);
        if (!caps || !buf || !gst_video_info_from_caps (&info, caps) ||
            GST_VIDEO_INFO_WIDTH (&info) != s->view_width || GST_VIDEO_INFO_HEIGHT (&info) != s->view_height ||
            !gst_buffer_map (buf, &s->taken_map, GST_MAP_READ)) {
            gst_sample_unref (sample);
            return false;
        }
        s->taken = sample;
        s->taken_info = gst_video_info_copy (&info);
    } else {
        gst_sample_unref (sample);
    }
    const uint8_t *data = s->taken_map.data;
    int view_stride = GST_VIDEO_INFO_PLANE_STRIDE (s->taken_info, 0);
    if (s->view_width == s->width && s->view_height == s->height) {
        *pixels = data;
        *stride = view_stride;
        return true;
    }
    /* the margins: the head unit crops half of each from either side */
    gsize row = (gsize) s->width * 4;
    if (!s->padded)
        s->padded = g_malloc0 (row * (gsize) s->height);
    int x0 = (s->width - s->view_width) / 2, y0 = (s->height - s->view_height) / 2;
    for (int y = 0; y < s->view_height; y++)
        memcpy (s->padded + (gsize) (y0 + y) * row + (gsize) x0 * 4, data + (gsize) y * (gsize) view_stride,
                (gsize) s->view_width * 4);
    *pixels = s->padded;
    *stride = (int) row;
    return true;
}

/* ---- touches and keys ---- */

static void
notify (CarScreen *s, const char *method, GVariant *args)
{
    if (s->closed || !s->rd_path) {
        g_variant_unref (g_variant_ref_sink (args));
        return;
    }
    g_dbus_connection_call (s->bus, MUTTER_RD, s->rd_path, MUTTER_RD_SESSION, method, args, NULL,
                            G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
touch_point (CarScreen *s, const CarPointer *p, double *x, double *y)
{
    *x = CLAMP ((double) p->x * s->view_width / MAX (s->touch_width, 1), 0, s->view_width - 1);
    *y = CLAMP ((double) p->y * s->view_height / MAX (s->touch_height, 1), 0, s->view_height - 1);
}

static void
touch_down (CarScreen *s, const CarPointer *p)
{
    guint slot = (guint) ABS (p->id) % SLOTS;
    double x, y;
    touch_point (s, p, &x, &y);
    if (s->slot_down[slot])
        notify (s, "NotifyTouchMotion", g_variant_new ("(sudd)", s->stream_path, slot, x, y));
    else
        notify (s, "NotifyTouchDown", g_variant_new ("(sudd)", s->stream_path, slot, x, y));
    s->slot_down[slot] = true;
}

static void
touch_up (CarScreen *s, guint slot)
{
    if (!s->slot_down[slot])
        return;
    s->slot_down[slot] = false;
    notify (s, "NotifyTouchUp", g_variant_new ("(u)", slot));
}

void
car_screen_touch (CarScreen *s, const CarInput *in)
{
    if (!in->has_touch || !s->stream_path || s->closed)
        return;
    int n = CLAMP (in->n_pointers, 0, (int) G_N_ELEMENTS (in->pointers));
    int i = CLAMP (in->action_index, 0, MAX (n - 1, 0));
    switch (in->action) {
    case CAR_TOUCH_DOWN:
    case CAR_TOUCH_POINTER_DOWN:
        if (n)
            touch_down (s, &in->pointers[i]);
        break;
    case CAR_TOUCH_UP:
    case CAR_TOUCH_POINTER_UP:
        if (n) {
            /* where it was let go, then up */
            touch_down (s, &in->pointers[i]);
            touch_up (s, (guint) ABS (in->pointers[i].id) % SLOTS);
        }
        /* the last finger: nothing is down any more */
        if (in->action == CAR_TOUCH_UP)
            for (guint k = 0; k < SLOTS; k++)
                touch_up (s, k);
        break;
    case CAR_TOUCH_MOVE:
        for (int k = 0; k < n; k++) {
            guint slot = (guint) ABS (in->pointers[k].id) % SLOTS;
            if (s->slot_down[slot])
                touch_down (s, &in->pointers[k]);
        }
        break;
    default:   /* cancelled */
        for (guint k = 0; k < SLOTS; k++)
            touch_up (s, k);
        break;
    }
}

void
car_screen_keysym (CarScreen *s, uint32_t keysym, bool down)
{
    notify (s, "NotifyKeyboardKeysym", g_variant_new ("(ub)", keysym, down));
}

/* ---- the sessions ---- */

/* the virtual monitors' connectors now (DisplayConfig's GetCurrentState) */
static GHashTable *
virtual_monitors (GVariant *state)
{
    GHashTable *set = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
    g_autoptr (GVariant) monitors = g_variant_get_child_value (state, 1);
    for (gsize i = 0; i < g_variant_n_children (monitors); i++) {
        g_autoptr (GVariant) m = g_variant_get_child_value (monitors, i);
        const char *connector, *vendor, *product, *serial;
        g_variant_get_child (m, 0, "(&s&s&s&s)", &connector, &vendor, &product, &serial);
        if (g_str_equal (product, VIRTUAL_PRODUCT) || g_str_has_prefix (connector, "Meta-"))
            g_hash_table_add (set, g_strdup (connector));
    }
    return set;
}

static void
found_connector (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) state = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
    if (state && !s->closed) {
        g_autoptr (GHashTable) now = virtual_monitors (state);
        GHashTableIter it;
        gpointer key;
        g_hash_table_iter_init (&it, now);
        while (g_hash_table_iter_next (&it, &key, NULL))
            if (!s->virtual_before || !g_hash_table_contains (s->virtual_before, key)) {
                s->connector = g_strdup (key);
                break;
            }
    }
    if (!s->closed) {
        car_log_add (s->log, "car screen: monitor %s, %dx%d", s->connector ? s->connector : "(not found)",
                     s->view_width, s->view_height);
        if (s->callbacks.ready)
            s->callbacks.ready (s->user, s->connector);
    }
    screen_unref (s);
}

static void
on_stream_added (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
                 GVariant *params, gpointer data)
{
    CarScreen *s = data;
    if (s->closed)
        return;
    guint32 node;
    g_variant_get (params, "(u)", &node);
    record (s, node);
    if (s->closed)
        return;
    g_dbus_connection_call (s->bus, DISPLAY_CONFIG, DISPLAY_CONFIG_PATH, DISPLAY_CONFIG, "GetCurrentState", NULL,
                            NULL, G_DBUS_CALL_FLAGS_NONE, 5000, s->cancel, found_connector, screen_ref (s));
}

static void
on_session_closed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                   const char *signal, GVariant *params, gpointer data)
{
    fail (data, "the shell closed the car's monitor", NULL);
}

/* each step's reply, or its failure */
static GVariant *
step_finish (CarScreen *s, GAsyncResult *result, const char *what)
{
    g_autoptr (GError) error = NULL;
    GVariant *reply = g_dbus_connection_call_finish (s->bus, result, &error);
    if (!reply && !g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        fail (s, what, error);
    if (reply && s->closed)
        g_clear_pointer (&reply, g_variant_unref);
    return reply;
}

static void
started (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GVariant) reply = step_finish (s, result, "starting the remote desktop session");
    screen_unref (s);
}

static void
recording (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GVariant) reply = step_finish (s, result, "the virtual monitor");
    if (reply) {
        g_variant_get (reply, "(o)", &s->stream_path);
        s->stream_sub = g_dbus_connection_signal_subscribe (s->bus, MUTTER_SC, MUTTER_SC_STREAM,
                                                            "PipeWireStreamAdded", s->stream_path, NULL,
                                                            G_DBUS_SIGNAL_FLAGS_NONE, on_stream_added, s, NULL);
        g_dbus_connection_call (s->bus, MUTTER_RD, s->rd_path, MUTTER_RD_SESSION, "Start", NULL, NULL,
                                G_DBUS_CALL_FLAGS_NONE, -1, s->cancel, started, screen_ref (s));
    }
    screen_unref (s);
}

static void
screen_cast_session (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GVariant) reply = step_finish (s, result, "the screen cast session");
    if (reply) {
        g_variant_get (reply, "(o)", &s->sc_path);
        GVariantBuilder mode, modes, props;
        g_variant_builder_init (&mode, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add (&mode, "{sv}", "size", g_variant_new ("(uu)", s->view_width, s->view_height));
        g_variant_builder_add (&mode, "{sv}", "refresh-rate", g_variant_new_double (s->fps));
        g_variant_builder_add (&mode, "{sv}", "is-preferred", g_variant_new_boolean (TRUE));
        g_variant_builder_init (&modes, G_VARIANT_TYPE ("aa{sv}"));
        g_variant_builder_add_value (&modes, g_variant_builder_end (&mode));
        g_variant_builder_init (&props, G_VARIANT_TYPE_VARDICT);
        /* no pointer on a car's screen: it is touched */
        g_variant_builder_add (&props, "{sv}", "cursor-mode", g_variant_new_uint32 (0));
        /* a monitor of the phone's, not a shared screen */
        g_variant_builder_add (&props, "{sv}", "is-platform", g_variant_new_boolean (TRUE));
        g_variant_builder_add (&props, "{sv}", "modes", g_variant_builder_end (&modes));
        g_dbus_connection_call (s->bus, MUTTER_SC, s->sc_path, MUTTER_SC_SESSION, "RecordVirtual",
                                g_variant_new ("(a{sv})", &props), G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE,
                                -1, s->cancel, recording, screen_ref (s));
    }
    screen_unref (s);
}

static void
session_id (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GVariant) reply = step_finish (s, result, "the remote desktop session's id");
    if (reply) {
        g_autoptr (GVariant) v = NULL;
        g_variant_get (reply, "(v)", &v);
        GVariantBuilder props;
        g_variant_builder_init (&props, G_VARIANT_TYPE_VARDICT);
        g_variant_builder_add (&props, "{sv}", "remote-desktop-session-id", v);
        g_dbus_connection_call (s->bus, MUTTER_SC, MUTTER_SC_PATH, MUTTER_SC, "CreateSession",
                                g_variant_new ("(a{sv})", &props), G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE,
                                -1, s->cancel, screen_cast_session, screen_ref (s));
    }
    screen_unref (s);
}

static void
remote_desktop_session (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GVariant) reply = step_finish (s, result, "the remote desktop session");
    if (reply) {
        g_variant_get (reply, "(o)", &s->rd_path);
        s->closed_sub = g_dbus_connection_signal_subscribe (s->bus, MUTTER_RD, MUTTER_RD_SESSION, "Closed",
                                                            s->rd_path, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                            on_session_closed, s, NULL);
        g_dbus_connection_call (s->bus, MUTTER_RD, s->rd_path, "org.freedesktop.DBus.Properties", "Get",
                                g_variant_new ("(ss)", MUTTER_RD_SESSION, "SessionId"), G_VARIANT_TYPE ("(v)"),
                                G_DBUS_CALL_FLAGS_NONE, -1, s->cancel, session_id, screen_ref (s));
    }
    screen_unref (s);
}

static void
monitors_before (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) state = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
    if (state)
        s->virtual_before = virtual_monitors (state);
    if (!s->closed)
        g_dbus_connection_call (s->bus, MUTTER_RD, MUTTER_RD_PATH, MUTTER_RD, "CreateSession", NULL,
                                G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, -1, s->cancel,
                                remote_desktop_session, screen_ref (s));
    screen_unref (s);
}

static void
got_bus (GObject *source, GAsyncResult *result, gpointer data)
{
    CarScreen *s = data;
    g_autoptr (GError) error = NULL;
    GDBusConnection *bus = g_bus_get_finish (result, &error);
    if (!bus) {
        if (!g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            fail (s, "the session bus", error);
    } else if (s->closed) {
        g_object_unref (bus);
    } else {
        s->bus = bus;
        g_dbus_connection_call (s->bus, DISPLAY_CONFIG, DISPLAY_CONFIG_PATH, DISPLAY_CONFIG, "GetCurrentState",
                                NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, s->cancel, monitors_before,
                                screen_ref (s));
    }
    screen_unref (s);
}

CarScreen *
car_screen_new (const CarVideoSetup *setup, CarLog *log, const CarScreenCallbacks *callbacks, void *user)
{
    gst_init (NULL, NULL);
    CarScreen *s = g_new0 (CarScreen, 1);
    g_atomic_ref_count_init (&s->refs);
    g_mutex_init (&s->lock);
    s->log = log;
    s->callbacks = *callbacks;
    s->user = user;
    s->context = g_main_context_ref_thread_default ();
    s->cancel = g_cancellable_new ();
    s->width = setup->width;
    s->height = setup->height;
    /* even sizes: the encoder's 4:2:0 */
    s->view_width = MAX (2, (setup->width - setup->margin_width) & ~1);
    s->view_height = MAX (2, (setup->height - setup->margin_height) & ~1);
    s->touch_width = setup->touch_width > 0 ? setup->touch_width : s->view_width;
    s->touch_height = setup->touch_height > 0 ? setup->touch_height : s->view_height;
    s->fps = CLAMP (setup->max_fps, 1, 60);
    g_bus_get (G_BUS_TYPE_SESSION, s->cancel, got_bus, screen_ref (s));
    return s;
}

void
car_screen_free (CarScreen *s)
{
    if (!s)
        return;
    s->closed = true;
    g_cancellable_cancel (s->cancel);
    if (s->pipeline) {
        /* joins the streaming thread: no new_sample after this */
        gst_element_set_state (s->pipeline, GST_STATE_NULL);
        g_autoptr (GstBus) bus = gst_pipeline_get_bus (GST_PIPELINE (s->pipeline));
        gst_bus_remove_watch (bus);
        g_clear_object (&s->sink);
        g_clear_pointer (&s->pipeline, gst_object_unref);
    }
    if (s->bus) {
        if (s->closed_sub)
            g_dbus_connection_signal_unsubscribe (s->bus, s->closed_sub);
        if (s->stream_sub)
            g_dbus_connection_signal_unsubscribe (s->bus, s->stream_sub);
        /* the monitor goes with the remote desktop session */
        if (s->rd_path)
            g_dbus_connection_call (s->bus, MUTTER_RD, s->rd_path, MUTTER_RD_SESSION, "Stop", NULL, NULL,
                                    G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
    }
    screen_unref (s);
}
