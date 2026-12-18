/* vibeos-car: the phone's side of a car connection, the car service (vibeos.Car.Link on the session bus, car-bus.h).
 * The car's screen is a monitor of the shell's (--screen, car-screen.c) with the car's touches put back into it and the
 * car home on it, or the test picture (car-testui.c) with touch and a beep. The phone's sound goes to the car and the
 * car's microphone comes to the phone (car-audio.c). Its window on the phone is vibeos-car-app.
 *
 * On the phone it is started by its bus name or at login (--service: the car's screen as a monitor, the car home on
 * it) and waits for a car by the phone's transports: a wireless car (car-wireless.c: Bluetooth, then the car's Wi-Fi
 * and TCP), and USB's accessory mode once switched on (car-usb.c). On a desk it waits for a test head unit over TCP
 * (the head unit connects to the phone) or connects to one:
 *
 *   vibeos-car --service [--no-wireless]
 *   vibeos-car --listen 5277 [--screen [--home CMD]] [--log FILE] [--once]
 *   vibeos-car --connect HOST:PORT */
#include "car-assets.h"
#include "car-audio.h"
#include "car-log.h"
#include "car-proto.h"
#include "car-screen.h"
#include "car-bus.h"
#include "car-session.h"
#include "car-testui.h"
#include "car-tls.h"
#include "car-video.h"
#include "car-usb.h"
#include "car-wireless.h"

#include <gio/gio.h>
#include <gio/gunixfdmessage.h>
#include <glib-unix.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* how long the car's monitor stays after the car went (stop_video) */
#define SCREEN_LEAVE_MS 1000
#define FRAME_US (G_USEC_PER_SEC / 30)
/* after a change, more pictures this far apart: a head unit's decoder that keeps frames back shows the last change
 * only when later frames come (OpenAuto's keeps two). They are the same picture again, a few bytes each. */
#define TRAILING_US (G_USEC_PER_SEC / 10)
#define TRAILING_FRAMES 3

typedef struct {
    GMainLoop *loop;
    CarLog *log;
    CarSession *session;
    CarTestUi *ui;
    CarScreen *screen;
    CarBus *bus;
    CarAudio *audio;               /* the car's sink and microphone in PipeWire (--screen: a session of the shell's) */
    GSubprocess *home;             /* --home's process, on the car's monitor */
    CarVideo *video;
    CarVideoSetup setup;
    gint64 video_t0, last_frame;
    bool need_key;
    int trailing;                  /* trailing pictures still due (TRAILING_US apart) */
    int driving, night;            /* the car's last, for a test picture made after they came */
    guint tick_id;
    guint free_id;
    char *log_path, *identity, *encoder, *home_cmd;
    bool once, quitting, use_screen;
    CarScreen *leaving;            /* the screen of a car gone, kept a moment (stop_video) */
    CarWireless *wireless;
    /* USB's accessory mode: its root helper (car-usb.h), while the switch is on */
    GSubprocess *usbd;
    GSocket *usbd_socket;
    GSource *usbd_source;
    GString *usbd_line;
    int usbd_fd;                   /* the session's socket the helper handed over, until its line is read */
    bool usb_session;
    bool wireless_session;         /* the session runs over a car's Wi-Fi: it is left when it ends */
    guint leaving_id;
    int sessions;
} App;

static void
stop_home (App *app)
{
    if (!app->home)
        return;
    g_subprocess_send_signal (app->home, SIGTERM);
    g_clear_object (&app->home);
}

static gboolean
screen_left (gpointer data)
{
    App *app = data;
    app->leaving_id = 0;
    g_clear_pointer (&app->leaving, car_screen_free);
    return G_SOURCE_REMOVE;
}

static void
drop_leaving (App *app)
{
    g_clear_handle_id (&app->leaving_id, g_source_remove);
    g_clear_pointer (&app->leaving, car_screen_free);
}

static void
stop_video (App *app)
{
    g_clear_handle_id (&app->tick_id, g_source_remove);
    car_bus_set_monitor (app->bus, NULL);
    stop_home (app);
    /* the car's monitor stays a moment after vibeos.Car says it went: the shell (extension/car.js) brings the apps on
     * it back to the phone's screen first, and mutter, as the monitor goes, has none of them to put back where they
     * were on it */
    if (app->screen) {
        drop_leaving (app);
        app->leaving = g_steal_pointer (&app->screen);
        car_screen_mute (app->leaving);
        app->leaving_id = g_timeout_add (SCREEN_LEAVE_MS, screen_left, app);
    }
    g_clear_pointer (&app->video, car_video_free);
    g_clear_pointer (&app->ui, car_testui_free);
}

static void
maybe_frame (App *app)
{
    if (!app->session || !app->video || (!app->ui && !app->screen) || car_video_pending (app->video) > 0 ||
        !car_session_video_can_send (app->session))
        return;
    gint64 now = g_get_monotonic_time ();
    bool dirty = app->screen ? car_screen_dirty (app->screen) : car_testui_dirty (app->ui);
    bool trail = app->trailing > 0 && now - app->last_frame >= TRAILING_US;
    if (!app->need_key && !trail && (!dirty || now - app->last_frame < FRAME_US))
        return;
    const uint8_t *pixels;
    int stride;
    if (app->screen) {
        /* nothing from the monitor yet */
        if (!car_screen_take (app->screen, &pixels, &stride))
            return;
    } else {
        car_testui_render (app->ui, &pixels, &stride);
    }
    app->trailing = dirty ? TRAILING_FRAMES : MAX (app->trailing - 1, 0);
    app->last_frame = now;
    if (g_getenv ("CAR_DEBUG_FRAMES"))
        car_log_add (app->log, "push: dirty %d trail %d key %d", dirty, trail, app->need_key);
    car_video_push (app->video, pixels, stride, now - app->video_t0, app->need_key);
    app->need_key = false;
}

static gboolean
tick (gpointer data)
{
    maybe_frame (data);
    return G_SOURCE_CONTINUE;
}

static void
on_au (void *user, const uint8_t *au, size_t len, int64_t time_us, bool key)
{
    App *app = user;
    if (g_getenv ("CAR_DEBUG_FRAMES"))
        car_log_add (app->log, "au: %zu bytes, can send %d", len,
                     app->session ? car_session_video_can_send (app->session) : -1);
    if (app->session)
        car_session_send_video (app->session, au, len, time_us);
    maybe_frame (app);
}

static void
on_state (void *user, CarState state)
{
    App *app = user;
    car_bus_set_state (app->bus, state == CAR_STATE_RUNNING ? "running" :
                                         state == CAR_STATE_ENDED ? "waiting" : "connecting");
}

static void
on_show_native (void *user)
{
    App *app = user;
    if (app->session)
        car_session_show_native (app->session);
}

static void
assistant_done (GObject *bus, GAsyncResult *res, gpointer data)
{
    App *app = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (bus), res, &error);
    if (!ret)
        car_log_add (app->log, "the assistant: Vibe did not answer (%s)", error->message);
}

static void
on_assistant (void *user)
{
    App *app = user;
    /* Vibe by voice alone: the car's screen shows no window of Vibe's (reading and typing are not for the road), and
     * Vibe's window, open or not, stays on the phone. Vibe is asked as the shell asks it for the power key held and
     * let go on a locked phone ("hold", pressed then released, "locked" for no window brought up): it listens until
     * the driver pauses and answers aloud. What the phone is allowed while locked goes by its real lock (Vibe reads
     * that itself). It hears the car's microphone, the session's default source while the car is there, and its voice
     * (media.role Assistant) goes to the car's guidance channel, the car's other sound ducked under it (car-audio.c) */
    car_log_add (app->log, "the assistant: Vibe, by voice");
    g_autoptr (GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus)
        return;
    for (int pressed = 1; pressed >= 0; pressed--) {
        GVariantBuilder params;
        g_variant_builder_init (&params, G_VARIANT_TYPE ("av"));
        g_variant_builder_add (&params, "v", g_variant_new ("(bb)", pressed, TRUE));
        g_dbus_connection_call (bus, "vibeos.Agent", "/vibeos/Agent", "org.gtk.Actions", "Activate",
                                g_variant_new ("(sava{sv})", "hold", &params, NULL), NULL, G_DBUS_CALL_FLAGS_NONE,
                                -1, NULL, assistant_done, app);
    }
}

static char *
on_get_log (void *user)
{
    App *app = user;
    return car_log_text (app->log);
}

/* "Connect to car by USB": not offered yet (meson's usb option, off: CAR_USB 0). UsbAvailable stays false, so the
 * phone's window shows the switch off and why, and SetUsb (true) is refused; the helper is never started (and is not
 * installed), whatever the environment says */
static void begin (App *app, GSocketConnection *connection, const char *transport);

/* ---- USB's accessory mode (car-usb.h): "Connect to car by USB", a switch of the user's ---- */

#define USBD LIBEXECDIR "/vibeos-car-usbd"

/* the helper, pkexec to start it as root, and a USB device controller */
static bool
usb_available (void)
{
    if (!CAR_USB)
        return false;
    /* a desk's test: a stand-in for the helper (RESEARCH.md 10) */
    if (g_getenv ("CAR_USBD_COMMAND"))
        return true;
    g_autofree char *pkexec = g_find_program_in_path ("pkexec");
    g_autoptr (GDir) udc = g_dir_open ("/sys/class/udc", 0, NULL);
    return pkexec && udc && g_dir_read_name (udc) && g_file_test (USBD, G_FILE_TEST_IS_EXECUTABLE);
}

/* the switch off: the helper's socket closed, and it puts the phone's own gadget back on the port as it ends */
static void
usb_stop (App *app)
{
    if (app->usbd_source) {
        g_source_destroy (app->usbd_source);
        g_clear_pointer (&app->usbd_source, g_source_unref);
    }
    if (app->usbd_socket)
        g_socket_close (app->usbd_socket, NULL);
    g_clear_object (&app->usbd_socket);
    g_clear_object (&app->usbd);
    if (app->usbd_fd >= 0)
        close (app->usbd_fd);
    app->usbd_fd = -1;
    if (app->usbd_line)
        g_string_truncate (app->usbd_line, 0);
    car_bus_set_usb (app->bus, false, usb_available ());
}

static void
usbd_said (App *app, const char *line)
{
    car_log_add (app->log, "USB: %s", line);
    if (!strcmp (line, "listening")) {
        car_bus_set_state (app->bus, "waiting");
    } else if (!strcmp (line, "accessory") && app->usbd_fd >= 0) {
        g_autoptr (GError) error = NULL;
        g_autoptr (GSocket) socket = g_socket_new_from_fd (app->usbd_fd, &error);
        if (!socket) {
            car_log_add (app->log, "USB: the session's socket: %s", error->message);
            return;
        }
        app->usbd_fd = -1;
        if (app->session) {
            car_log_add (app->log, "USB: a session is open already: the car by USB waits");
            return;
        }
        g_autoptr (GSocketConnection) connection = g_socket_connection_factory_create_connection (socket);
        app->usb_session = true;
        begin (app, connection, "USB, accessory mode");
    } else if (g_str_has_prefix (line, "error ")) {
        car_bus_set_message (app->bus, _("The phone's USB port could not be switched for the car."));
    } else if (!strcmp (line, "ended no-car")) {
        car_bus_set_message (app->bus, _("No car came on the USB port: \"Connect to car by USB\" is off again."));
    }
}

static gboolean
usbd_readable (GSocket *socket, GIOCondition condition, gpointer data)
{
    App *app = data;
    char buf[256];
    GInputVector v = { buf, sizeof buf };
    GSocketControlMessage **messages = NULL;
    int n_messages = 0;
    gssize n = g_socket_receive_message (socket, NULL, &v, 1, &messages, &n_messages, NULL, NULL, NULL);
    for (int i = 0; i < n_messages; i++) {
        if (G_IS_UNIX_FD_MESSAGE (messages[i])) {
            int count;
            g_autofree int *fds = g_unix_fd_message_steal_fds (G_UNIX_FD_MESSAGE (messages[i]), &count);
            for (int k = 0; k < count; k++) {
                if (app->usbd_fd < 0)
                    app->usbd_fd = fds[k];
                else
                    close (fds[k]);
            }
        }
        g_object_unref (messages[i]);
    }
    g_free (messages);
    if (n <= 0) {
        /* the helper ended: the port is the phone's own again */
        car_log_add (app->log, "USB: the switch is off");
        g_clear_pointer (&app->usbd_source, g_source_unref);
        usb_stop (app);
        if (!app->session)
            car_bus_set_state (app->bus, app->wireless ? "waiting" : "off");
        return G_SOURCE_REMOVE;
    }
    g_string_append_len (app->usbd_line, buf, n);
    char *end;
    while ((end = memchr (app->usbd_line->str, '\n', app->usbd_line->len))) {
        g_autofree char *line = g_strndup (app->usbd_line->str, (gsize) (end - app->usbd_line->str));
        g_string_erase (app->usbd_line, 0, end - app->usbd_line->str + 1);
        usbd_said (app, line);
    }
    return G_SOURCE_CONTINUE;
}

static bool
usb_start (App *app)
{
    int pair[2];
    if (!CAR_USB)
        return false;
    if (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair))
        return false;
    g_autoptr (GSubprocessLauncher) launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_take_stdin_fd (launcher, pair[1]);
    g_subprocess_launcher_take_stdout_fd (launcher, dup (pair[1]));
    g_autoptr (GError) error = NULL;
    /* polkit asks (org.vibeos.car-usb): the phone's USB port goes to the car until it is let go */
    g_auto (GStrv) argv = NULL;
    const char *stand_in = g_getenv ("CAR_USBD_COMMAND");
    if (stand_in && !g_shell_parse_argv (stand_in, NULL, &argv, &error)) {
        car_log_add (app->log, "USB: CAR_USBD_COMMAND: %s", error->message);
        close (pair[0]);
        return false;
    }
    if (argv)
        app->usbd = g_subprocess_launcher_spawnv (launcher, (const char *const *) argv, &error);
    else
        app->usbd = g_subprocess_launcher_spawn (launcher, &error, "pkexec", USBD, "listen", NULL);
    if (!app->usbd) {
        car_log_add (app->log, "USB: the helper did not start: %s", error->message);
        close (pair[0]);
        return false;
    }
    app->usbd_socket = g_socket_new_from_fd (pair[0], NULL);
    if (!app->usbd_line)
        app->usbd_line = g_string_new (NULL);
    app->usbd_source = g_socket_create_source (app->usbd_socket, G_IO_IN | G_IO_HUP | G_IO_ERR, NULL);
    g_source_set_callback (app->usbd_source, G_SOURCE_FUNC (usbd_readable), app, NULL);
    g_source_attach (app->usbd_source, NULL);
    return true;
}

static bool
on_set_usb (void *user, bool on)
{
    App *app = user;
    if (!on) {
        if (app->usbd)
            car_log_add (app->log, "USB: switched off");
        usb_stop (app);
        return true;
    }
    if (app->usbd)
        return true;
    if (!usb_available () || !usb_start (app)) {
        car_log_add (app->log, "USB: asked for, but this phone has no USB accessory mode");
        return false;
    }
    car_log_add (app->log, "USB: switched on");
    car_bus_set_usb (app->bus, true, true);
    return true;
}

static const CarBusCallbacks bus_callbacks = {
    .show_native = on_show_native,
    .assistant = on_assistant,
    .get_log = on_get_log,
    .set_usb = on_set_usb,
};

static void
on_screen_ready (void *user, const char *connector)
{
    App *app = user;
    car_bus_set_monitor (app->bus, connector);
    if (!app->home_cmd || app->home)
        return;
    g_autoptr (GError) error = NULL;
    g_auto (GStrv) argv = NULL;
    if (!g_shell_parse_argv (app->home_cmd, NULL, &argv, &error)) {
        car_log_add (app->log, "home: %s", error->message);
        return;
    }
    g_autoptr (GSubprocessLauncher) launcher = g_subprocess_launcher_new (G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_setenv (launcher, "VIBEOS_CAR_MONITOR", connector ? connector : "", TRUE);
    app->home = g_subprocess_launcher_spawnv (launcher, (const char *const *) argv, &error);
    if (!app->home)
        car_log_add (app->log, "home: %s", error->message);
}

static void
on_screen_frame (void *user)
{
    maybe_frame (user);
}

static gboolean
screen_gone (gpointer data)
{
    App *app = data;
    if (app->session)
        car_session_stop (app->session);
    return G_SOURCE_REMOVE;
}

static void
on_screen_closed (void *user, const char *error)
{
    /* the car's screen cannot work without its monitor: the session ends (not from inside the screen's call) */
    g_idle_add (screen_gone, user);
}

static const CarScreenCallbacks screen_callbacks = {
    .ready = on_screen_ready,
    .frame = on_screen_frame,
    .closed = on_screen_closed,
};

static void
on_video_start (void *user, const CarVideoSetup *setup)
{
    App *app = user;
    stop_video (app);
    app->setup = *setup;
    g_autoptr (GError) error = NULL;
    app->video = car_video_new (setup->width, setup->height, setup->max_fps, app->encoder, on_au, app, &error);
    if (!app->video) {
        car_log_add (app->log, "encoder: %s", error->message);
        car_session_stop (app->session);
        return;
    }
    car_log_add (app->log, "encoder: %s", car_video_encoder_name (app->video));
    if (app->use_screen) {
        app->screen = car_screen_new (setup, app->log, &screen_callbacks, app);
    } else {
        app->ui = car_testui_new (setup);
        car_testui_set_driving (app->ui, app->driving, app->night);
    }
    app->video_t0 = g_get_monotonic_time ();
    app->need_key = true;
    app->tick_id = g_timeout_add (FRAME_US / 1000, tick, app);
}

static void
on_video_ready (void *user)
{
    maybe_frame (user);
}

static void
on_video_focus (void *user, bool projected)
{
    App *app = user;
    if (projected)
        app->need_key = true;
}

/* the car's keys on the car's monitor: as the keys GTK apps know (XF86Back is VibeOS's back); the voice key to Vibe */
static void
screen_key (App *app, uint32_t keycode, bool down)
{
    static const struct {
        uint32_t keycode, keysym;
    } keys[] = {
        { CAR_KEY_BACK, 0x1008ff26 },               /* XF86Back */
        { CAR_KEY_DPAD_UP, 0xff52 },                /* Up */
        { CAR_KEY_DPAD_DOWN, 0xff54 },
        { CAR_KEY_DPAD_LEFT, 0xff51 },
        { CAR_KEY_DPAD_RIGHT, 0xff53 },
        { CAR_KEY_DPAD_CENTER, 0xff0d },            /* Return */
        { CAR_KEY_ENTER, 0xff0d },
        { CAR_KEY_MEDIA_PLAY_PAUSE, 0x1008ff14 },   /* XF86AudioPlay */
        { CAR_KEY_MEDIA_PLAY, 0x1008ff14 },
        { CAR_KEY_MEDIA_PAUSE, 0x1008ff31 },        /* XF86AudioPause */
        { CAR_KEY_MEDIA_NEXT, 0x1008ff17 },         /* XF86AudioNext */
        { CAR_KEY_MEDIA_PREVIOUS, 0x1008ff16 },     /* XF86AudioPrev */
    };
    car_log_add (app->log, "key %u %s", keycode, down ? "down" : "up");
    if (keycode == CAR_KEY_SEARCH || keycode == CAR_KEY_VOICE_ASSIST) {
        if (down)
            on_assistant (app);
        return;
    }
    for (size_t i = 0; i < G_N_ELEMENTS (keys); i++)
        if (keys[i].keycode == keycode)
            car_screen_keysym (app->screen, keys[i].keysym, down);
}

static void
on_input (void *user, const CarInput *in)
{
    App *app = user;
    if (app->screen) {
        car_screen_touch (app->screen, in);
        for (int k = 0; k < in->n_keys; k++)
            screen_key (app, in->keys[k].keycode, in->keys[k].down);
        return;
    }
    if (!app->ui)
        return;
    if (in->has_touch && in->n_pointers > 0) {
        int i = (in->action == CAR_TOUCH_DOWN || in->action == CAR_TOUCH_UP || in->action == CAR_TOUCH_POINTER_DOWN ||
                 in->action == CAR_TOUCH_POINTER_UP) ? CLAMP (in->action_index, 0, in->n_pointers - 1) : 0;
        if (car_testui_touch (app->ui, in->action, in->pointers[i].x, in->pointers[i].y)) {
            int rate, channels;
            if (car_session_audio_format (app->session, CAR_AUDIO_GUIDANCE, &rate, &channels)) {
                g_autoptr (GBytes) beep = car_tone (rate, channels, 880, 250);
                car_session_play_pcm (app->session, CAR_AUDIO_GUIDANCE, beep);
            } else {
                car_testui_set_note (app->ui, "no guidance audio channel");
            }
        }
    }
    for (int k = 0; k < in->n_keys; k++) {
        g_autofree char *note = g_strdup_printf ("key %u %s", in->keys[k].keycode, in->keys[k].down ? "down" : "up");
        car_testui_set_note (app->ui, note);
    }
    maybe_frame (app);
}

static void
on_driving (void *user, int driving, int night)
{
    App *app = user;
    app->driving = driving;
    app->night = night;
    /* 0: no restrictions (parked); anything else limits what the screen may show */
    car_bus_set_driving (app->bus, driving > 0, night == 1);
    if (app->ui)
        car_testui_set_driving (app->ui, driving, night);
}

static gboolean
free_session (gpointer data)
{
    App *app = data;
    app->free_id = 0;
    g_clear_pointer (&app->session, car_session_free);
    if (app->once || app->quitting)
        g_main_loop_quit (app->loop);
    return G_SOURCE_REMOVE;
}

/* ---- the car's sound and microphone ---- */

static void
audio_play (void *user, CarSink sink, GBytes *pcm)
{
    App *app = user;
    if (app->session)
        car_session_play_pcm (app->session, sink == CAR_SINK_GUIDANCE ? CAR_AUDIO_GUIDANCE : CAR_AUDIO_MEDIA, pcm);
}

static void
audio_mic_wanted (void *user, bool wanted)
{
    App *app = user;
    if (app->session)
        car_session_mic (app->session, wanted);
}

static const CarAudioCallbacks audio_callbacks = {
    .play = audio_play,
    .mic_wanted = audio_mic_wanted,
};

static void
on_audio_ready (void *user)
{
    App *app = user;
    int rate, channels;
    /* the test picture beeps by itself; the phone's sound is the shell session's */
    if (!app->use_screen)
        return;
    if (!app->audio && !(app->audio = car_audio_new (&audio_callbacks, app))) {
        car_log_add (app->log, "no PipeWire: the phone's sound stays on the phone");
        return;
    }
    if (car_session_audio_format (app->session, CAR_AUDIO_MEDIA, &rate, &channels) &&
        car_audio_add_sink (app->audio, CAR_SINK_MEDIA, rate, channels))
        car_log_add (app->log, "sound: the sink \"Car\", %d Hz, %d channels", rate, channels);
    if (car_session_audio_format (app->session, CAR_AUDIO_GUIDANCE, &rate, &channels) &&
        car_audio_add_sink (app->audio, CAR_SINK_GUIDANCE, rate, channels))
        car_log_add (app->log, "sound: the sink \"Car (directions)\", %d Hz, %d channels", rate, channels);
    if (car_session_mic_format (app->session, &rate, &channels) && car_audio_add_mic (app->audio, rate, channels))
        car_log_add (app->log, "sound: the source \"Car microphone\", %d Hz, %d channels", rate, channels);
}

static void
on_mic_data (void *user, const uint8_t *pcm, size_t len)
{
    App *app = user;
    if (app->audio)
        car_audio_mic_data (app->audio, pcm, len);
}

/* the car's name for the phone's window: its make and model as it says them, else the head unit's */
static void
on_head_unit (void *user, const CarHeadUnit *hu)
{
    App *app = user;
    const char *make = hu->car_make && *hu->car_make ? hu->car_make : hu->hu_make;
    const char *model = hu->car_make && *hu->car_make ? hu->car_model : hu->hu_model;
    g_autofree char *name = g_strstrip (g_strdup_printf ("%s %s", make ? make : "", model ? model : ""));
    car_bus_set_car_name (app->bus, name);
}

static void
on_ended (void *user, CarEnd end, const char *detail)
{
    App *app = user;
    stop_video (app);
    car_bus_set_car_name (app->bus, NULL);
    car_bus_set_message (app->bus, end == CAR_END_NONE || end == CAR_END_BYE ? NULL : car_end_message (end));
    g_clear_pointer (&app->audio, car_audio_free);
    if (app->wireless_session) {
        app->wireless_session = false;
        car_wireless_finish (app->wireless);
    }
    if (app->usb_session) {
        /* a drive by USB is over: the port goes back to the phone's own gadget */
        app->usb_session = false;
        usb_stop (app);
    }
    printf ("%s\n", car_end_message (end));
    fflush (stdout);
    if (app->log_path) {
        g_autoptr (GError) error = NULL;
        if (!car_log_export (app->log, app->log_path, &error))
            fprintf (stderr, "could not save the log: %s\n", error->message);
    }
    /* not from inside the session's own call */
    if (!app->free_id)
        app->free_id = g_idle_add (free_session, app);
}

static const CarSessionCallbacks callbacks = {
    .state_changed = on_state,
    .head_unit = on_head_unit,
    .video_start = on_video_start,
    .video_ready = on_video_ready,
    .video_focus = on_video_focus,
    .input = on_input,
    .driving = on_driving,
    .mic_data = on_mic_data,
    .audio_ready = on_audio_ready,
    .ended = on_ended,
};

static void
begin (App *app, GSocketConnection *connection, const char *transport)
{
    GSocket *socket = g_socket_connection_get_socket (connection);
    g_socket_set_option (socket, IPPROTO_TCP, TCP_NODELAY, 1, NULL);
    app->session = car_session_new (G_IO_STREAM (connection), transport, app->identity, app->log, &callbacks, app);
    g_autoptr (GBytes) i32 = car_icon_png (32), i64 = car_icon_png (64), i128 = car_icon_png (128);
    car_session_set_icons (app->session, i32, i64, i128);
    app->sessions++;
    app->driving = app->night = -1;
    car_bus_set_message (app->bus, NULL);
    car_session_start (app->session);
}

static gboolean
incoming (GSocketService *service, GSocketConnection *connection, GObject *source, gpointer data)
{
    App *app = data;
    if (app->session) {
        car_log_add (app->log, "a second connection while one is open: refused");
        g_io_stream_close (G_IO_STREAM (connection), NULL, NULL);
        return TRUE;
    }
    begin (app, connection, "TCP, the head unit connected");
    return TRUE;
}

static void
connected (GObject *source, GAsyncResult *result, gpointer data)
{
    App *app = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GSocketConnection) connection = g_socket_client_connect_to_host_finish (G_SOCKET_CLIENT (source),
                                                                                       result, &error);
    if (!connection) {
        fprintf (stderr, "could not connect: %s\n", error->message);
        g_main_loop_quit (app->loop);
        return;
    }
    begin (app, connection, "TCP, the phone connected");
}

/* ---- a wireless car (car-wireless.c) ---- */

static void
wireless_connected (GObject *source, GAsyncResult *result, gpointer data)
{
    App *app = data;
    g_autoptr (GError) error = NULL;
    g_autoptr (GSocketConnection) connection = g_socket_client_connect_finish (G_SOCKET_CLIENT (source), result,
                                                                               &error);
    if (!connection || app->session) {
        car_log_add (app->log, "wireless: no TCP connection to the car: %s",
                     connection ? "a session is open already" : error->message);
        if (!connection)
            car_bus_set_message (app->bus, _("Could not connect to the car over its Wi-Fi."));
        car_bus_set_state (app->bus, "off");
        car_wireless_finish (app->wireless);
        return;
    }
    app->wireless_session = true;
    begin (app, connection, "Wi-Fi, the phone connected");
}

static void
on_wireless_ready (void *user, const char *host, guint16 port)
{
    App *app = user;
    if (app->session) {
        car_log_add (app->log, "wireless: a session is open already: the car's Wi-Fi is left");
        car_wireless_finish (app->wireless);
        return;
    }
    car_bus_set_state (app->bus, "connecting");
    g_autoptr (GSocketClient) client = g_socket_client_new ();
    g_socket_client_set_timeout (client, 15);
    g_autoptr (GSocketConnectable) address = g_network_address_new (host, port);
    g_socket_client_connect_async (client, address, NULL, wireless_connected, app);
}

static void
on_wireless_failed (void *user, const char *message)
{
    App *app = user;
    car_bus_set_message (app->bus, message);
}

static const CarWirelessCallbacks wireless_callbacks = {
    .ready = on_wireless_ready,
    .failed = on_wireless_failed,
};

static gboolean
on_signal (gpointer data)
{
    App *app = data;
    app->quitting = true;
    if (app->session && car_session_get_state (app->session) != CAR_STATE_ENDED)
        car_session_stop (app->session);
    else
        g_main_loop_quit (app->loop);
    return G_SOURCE_CONTINUE;
}

int
main (int argc, char **argv)
{
    setlocale (LC_ALL, "");
    bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
    textdomain (GETTEXT_PACKAGE);

    App app = { .driving = -1, .night = -1, .usbd_fd = -1 };
    int port = 0;
    gboolean service_mode = FALSE, no_wireless = FALSE;
    g_autofree char *connect = NULL;
    GOptionEntry entries[] = {
        { "listen", 'l', 0, G_OPTION_ARG_INT, &port, "Wait for a head unit on this machine's TCP port", "PORT" },
        { "connect", 'c', 0, G_OPTION_ARG_STRING, &connect, "Connect to a head unit", "HOST:PORT" },
        { "log", 0, 0, G_OPTION_ARG_FILENAME, &app.log_path, "Save the connection log here when it ends", "FILE" },
        { "identity", 0, 0, G_OPTION_ARG_FILENAME, &app.identity, "The phone certificate's folder", "DIR" },
        { "encoder", 0, 0, G_OPTION_ARG_STRING, &app.encoder, "The GStreamer H.264 encoder to use", "NAME" },
        { "screen", 0, 0, G_OPTION_ARG_NONE, &app.use_screen, "The car's screen as a monitor of the shell's", NULL },
        { "home", 0, 0, G_OPTION_ARG_STRING, &app.home_cmd, "With --screen: run this for the car's monitor (its "
          "connector in VIBEOS_CAR_MONITOR)", "CMD" },
        { "once", 0, 0, G_OPTION_ARG_NONE, &app.once, "Quit when the first session ends", NULL },
        { "service", 0, 0, G_OPTION_ARG_NONE, &service_mode, "The phone's car service (vibeos.Car.Link), started "
          "by the session bus: it waits for a car by the transports the phone has", NULL },
        { "no-wireless", 0, 0, G_OPTION_ARG_NONE, &no_wireless, "With --service: no wireless cars", NULL },
        { NULL },
    };
    g_autoptr (GOptionContext) options = g_option_context_new ("- the phone's side of a car connection");
    g_option_context_add_main_entries (options, entries, NULL);
    g_autoptr (GError) error = NULL;
    if (!g_option_context_parse (options, &argc, &argv, &error) || (!port && !connect && !service_mode)) {
        fprintf (stderr, "%s\n", error ? error->message : "--service, --listen PORT or --connect HOST:PORT");
        return 2;
    }
    if (service_mode) {
        /* a real car: its screen is a monitor of the shell's, with the car home on it */
        app.use_screen = TRUE;
        if (!app.home_cmd)
            app.home_cmd = g_strdup ("vibeos-car-home");
    }
    if (!app.identity)
        app.identity = g_build_filename (g_get_user_data_dir (), "vibeos-car", NULL);
    /* the phone's certificate is made before a car is there: making the key takes a while on a phone, and a head
     * unit waits only so long for the handshake */
    if (!car_tls_ensure_identity (app.identity, &error)) {
        fprintf (stderr, "%s\n", error->message);
        return 1;
    }

    app.loop = g_main_loop_new (NULL, FALSE);
    app.log = car_log_new ();
    app.bus = car_bus_new (&bus_callbacks, &app);
    /* the phone's service has nothing to wait on until a transport is there (USB, wireless: RESEARCH.md 3) */
    car_bus_set_state (app.bus, port || connect ? "waiting" : "off");
    car_bus_set_usb (app.bus, false, usb_available ());
    car_log_set_echo (app.log, true);
    if (service_mode && !no_wireless) {
        /* BlueZ and NetworkManager are the system's */
        g_autoptr (GDBusConnection) system = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
        if (system) {
            app.wireless = car_wireless_new (system, app.log, &wireless_callbacks, &app);
            car_bus_set_state (app.bus, "waiting");
        }
        else
            car_log_add (app.log, "wireless: no system bus: %s", error->message);
        g_clear_error (&error);
    }
    g_unix_signal_add (SIGINT, on_signal, &app);
    g_unix_signal_add (SIGTERM, on_signal, &app);

    g_autoptr (GSocketService) service = NULL;
    if (port) {
        service = g_socket_service_new ();
        /* this machine only: a test head unit runs beside the prototype, and nothing else should reach it */
        g_autoptr (GInetAddress) loopback = g_inet_address_new_loopback (G_SOCKET_FAMILY_IPV4);
        g_autoptr (GSocketAddress) address = g_inet_socket_address_new (loopback, (guint16) port);
        if (!g_socket_listener_add_address (G_SOCKET_LISTENER (service), address, G_SOCKET_TYPE_STREAM,
                                            G_SOCKET_PROTOCOL_TCP, NULL, NULL, &error)) {
            fprintf (stderr, "could not listen on %d: %s\n", port, error->message);
            return 1;
        }
        g_signal_connect (service, "incoming", G_CALLBACK (incoming), &app);
        g_socket_service_start (service);
        fprintf (stderr, "car: waiting for a head unit on 127.0.0.1:%d\n", port);
    } else if (connect) {
        g_autoptr (GSocketClient) client = g_socket_client_new ();
        g_socket_client_connect_to_host_async (client, connect, 5288, NULL, connected, &app);
    }
    g_main_loop_run (app.loop);

    stop_video (&app);
    drop_leaving (&app);
    g_clear_handle_id (&app.free_id, g_source_remove);
    g_clear_pointer (&app.session, car_session_free);
    g_clear_pointer (&app.wireless, car_wireless_free);
    usb_stop (&app);
    if (app.usbd_line)
        g_string_free (app.usbd_line, TRUE);
    car_bus_free (app.bus);
    car_log_free (app.log);
    g_main_loop_unref (app.loop);
    g_free (app.log_path);
    g_free (app.identity);
    g_free (app.encoder);
    g_free (app.home_cmd);
    return 0;
}
