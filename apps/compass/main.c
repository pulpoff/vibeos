/* Compass: which way the phone points, on a drawn compass rose, and where you are. The C port of the GJS
 * vibeos.Compass, same dial.
 *
 * The heading comes from iio-sensor-proxy (net.hadess.SensorProxy.Compass, fed by the sensor hub's
 * bcm4775-compass); the dial turns so its N points at magnetic north. The position comes from GeoClue.
 *
 * The sensor's heading is where the device's top edge points. The screen may be turned (a tablet on its side): the
 * dial shows where the screen's top points, the heading less the turn, read from Mutter's DisplayConfig.
 *
 * Both are claimed only while the window is in front: in the background the sensor hub stops streaming (several
 * DSP and CPU wakeups a second) and the GPS is let go. iio-sensor-proxy crashes on a quick claim / release / claim
 * of the compass, so the sensor is released only after 3 s in the background, and coming back within that time
 * keeps it. Its answer to a claim comes with the compass's first reading, and a release, or the app quitting, before
 * that left iio-sensor-proxy 3.9-1+vibeos1 waiting for that reading for good and crashing at the next claim (the
 * Xiaomi Pad 5, 12-19; 3.9-1+vibeos2 fixes it): the release waits for the answer, and a window closed meanwhile keeps
 * the app running until then (CLAIM_WAIT_S at most).
 *
 * The window and its colours are libvibeos's: the dial is drawn in the theme's colours, light or dark, with north
 * and the pointer in its error red. The dial's text grows with the dial; the line under it follows Font size, and
 * all of it Bold text.
 *
 * ⋮ in the top end corner, over the dial, opens the menu: About, VibeOS's About sheet. Beside it, as the Terminal
 * has it, full screen: the dial over the whole screen, the shell's status bar gone and the two buttons with it (they
 * slide up out of the way, as the Terminal's bar). A notice says the way out, as Vibe's does; back (the shell's
 * gesture) leaves full screen, and only that: the buttons come back, and the next back takes the app home. */
#include <vibeos.h>
#include <glib/gi18n.h>
#include <locale.h>
#include <math.h>

#define APP_ID      "vibeos.Compass"
#define SENSOR_BUS  "net.hadess.SensorProxy"
#define SENSOR_PATH "/net/hadess/SensorProxy/Compass"
#define SENSOR_IF   "net.hadess.SensorProxy.Compass"
#define GEO_BUS     "org.freedesktop.GeoClue2"
#define GEO_MANAGER "/org/freedesktop/GeoClue2/Manager"
#define RELEASE_S   3
#define CLAIM_WAIT_S 10        /* a closed window waits this long at most for a claim's answer, to release it */
/* the needle closes 15 % of the gap per 60 Hz frame in the GJS app; as a time constant it is the same at 120 Hz */
#define EASE_TAU_US 102600.0
#define GEO_EXACT   8          /* GClueAccuracyLevel: exact (the dial prints tenths of a second) */
#define PHONE_RADIUS 155.0     /* the dial's radius on an upright phone, which the ticks and pointer are drawn for */
#define NOTICE_MS   6000       /* the full screen notice, as long as Vibe's */
#define FULLSCREEN_MS 250       /* the buttons sliding away into full screen and back, as the Terminal's bar */

/* TRANSLATORS: the compass points, as the dial and the heading ("245°SW") show them */
static const char *const NAMES[] = {NC_("direction", "N"), NC_("direction", "NE"), NC_("direction", "E"),
                                    NC_("direction", "SE"), NC_("direction", "S"), NC_("direction", "SW"),
                                    NC_("direction", "W"), NC_("direction", "NW")};

typedef struct {
  GtkWidget    *win, *area, *status;
  GtkWidget    *full;           /* the full screen button, beside the ⋮ */
  GtkWidget    *end;            /* both, sliding away in full screen */
  GtkWidget    *back;           /* full screen's unseen Back button, for the shell's back gesture */
  VibeosSnackbar *snackbar;     /* the notice on going full screen */
  gboolean      active;         /* in front: the sensor and the GPS are wanted */
  guint         release_id;

  GDBusProxy   *sensor;
  gboolean      sensor_asked;   /* the proxy is being made */
  gboolean      claimed;        /* ClaimCompass sent, not released */
  gboolean      claiming;       /* ... its answer not back yet (iio-sensor-proxy answers with the first reading) */
  gboolean      release_wanted; /* released meanwhile: ReleaseCompass sent once the answer is back */
  gboolean      closed;         /* the window closed: no widget to show anything in */
  GApplication *held;           /* the app, held running until the claim's answer and its release */
  guint         hold_id;
  double        heading;        /* degrees, < 0 = no reading yet: where the screen's top points */
  double        sensor_heading; /* ... where the device's top points, as the sensor gives it */
  int           rotation;       /* the screen's clockwise turn from the device's own upright, degrees */
  GDBusConnection *session;
  guint         display_signal;
  double        shown;          /* where the dial is drawn, easing towards heading */
  guint         tick_id;
  gint64        last_frame;

  GDBusConnection *system;
  char         *geo_client;     /* the GeoClue client object, while started */
  guint         geo_signal;
  gboolean      geo_asked;
  gboolean      have_position;
  double        lat, lon;
  char         *geo_error;
  /* Location off (vibeos-location.h): the dial says so, a tap on it asks the shell to turn it on (the app asks by
   * itself once a run), and the position starts once it is on */
  VibeosLocationWatch *location;
  gboolean      location_off, location_asked, location_asking;
  GCancellable *location_cancel;
  double        dial_cx, dial_cy, dial_r; /* the dial as last drawn, for a tap on its Location lines */
} Compass;

static void claim (Compass *c);
static void release (Compass *c);
static void geo_start (Compass *c);
static void geo_stop (Compass *c);

static void
set_status (Compass *c, const char *text)
{
  gtk_label_set_text (GTK_LABEL (c->status), text);
}

/* ---- the needle: eased towards the reading at the display's rate, only while it is still moving ---- */

static gboolean
on_tick (GtkWidget *w, GdkFrameClock *clock, gpointer data)
{
  Compass *c = data;
  gint64 now = gdk_frame_clock_get_frame_time (clock);
  double dt = c->last_frame ? (double) (now - c->last_frame) : 16667.0;
  c->last_frame = now;

  double diff = fmod (c->heading - c->shown + 540.0, 360.0) - 180.0;   /* the short way round */
  if (fabs (diff) <= 0.05) {
    c->shown = c->heading;
    gtk_widget_queue_draw (c->area);
    c->tick_id = 0;
    c->last_frame = 0;
    return G_SOURCE_REMOVE;
  }
  c->shown = fmod (c->shown + diff * (1.0 - exp (-dt / EASE_TAU_US)) + 360.0, 360.0);
  gtk_widget_queue_draw (c->area);
  return G_SOURCE_CONTINUE;
}

static void
start_tick (Compass *c)
{
  if (!c->tick_id && c->active && c->heading >= 0)
    c->tick_id = gtk_widget_add_tick_callback (c->area, on_tick, c, NULL);
}

static void
stop_tick (Compass *c)
{
  if (c->tick_id)
    gtk_widget_remove_tick_callback (c->area, c->tick_id);
  c->tick_id = 0;
  c->last_frame = 0;
}

/* ---- the sensor ---- */

static void
on_sensor_props (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, gpointer data)
{
  Compass *c = data;
  double h;

  if (!g_variant_lookup (changed, "CompassHeading", "d", &h) || h < 0)   /* -1: not known yet */
    return;
  c->sensor_heading = h;
  c->heading = fmod (h - c->rotation + 360.0, 360.0);
  start_tick (c);
}

/* ---- the screen's turn (Mutter's DisplayConfig) ---- */

/* GetCurrentState's logical monitors: (x, y, scale, transform, primary, monitors, properties). The transform is
 * Mutter's: 1 is a 90° turn, a device with its left edge up, so its quarter turns are the device's clockwise turn
 * the screen is laid out for; the flipped transforms (4…7) count as their turn. Without DisplayConfig (another
 * compositor) the screen is taken as upright. */
static void
on_display_state (GObject *object, GAsyncResult *result, gpointer data)
{
  Compass *c = data;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (object), result, NULL);
  g_autoptr (GVariant) logical = NULL;
  GVariantIter iter;
  guint32 transform, chosen = 0;
  gboolean primary, found = FALSE;

  if (!reply)
    return;
  logical = g_variant_get_child_value (reply, 2);
  g_variant_iter_init (&iter, logical);
  while (g_variant_iter_next (&iter, "(iiduba(ssss)@a{sv})", NULL, NULL, NULL, &transform, &primary, NULL, NULL))
    if (!found || primary) {
      chosen = transform;
      found = TRUE;
      if (primary)
        break;
    }
  c->rotation = (int) (chosen % 4) * 90;
  if (c->heading >= 0) {
    c->heading = fmod (c->sensor_heading - c->rotation + 360.0, 360.0);
    start_tick (c);
  }
}

static void
read_display (Compass *c)
{
  g_dbus_connection_call (c->session, "org.gnome.Mutter.DisplayConfig", "/org/gnome/Mutter/DisplayConfig",
                          "org.gnome.Mutter.DisplayConfig", "GetCurrentState", NULL, NULL, G_DBUS_CALL_FLAGS_NONE,
                          -1, NULL, on_display_state, c);
}

static void
on_monitors_changed (GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                     const char *signal, GVariant *parameters, gpointer data)
{
  read_display (data);
}

static void
watch_display (Compass *c)
{
  c->session = g_application_get_dbus_connection (g_application_get_default ());
  if (!c->session)
    return;
  g_object_ref (c->session);
  c->display_signal = g_dbus_connection_signal_subscribe (c->session, NULL, "org.gnome.Mutter.DisplayConfig",
                                                          "MonitorsChanged", "/org/gnome/Mutter/DisplayConfig", NULL,
                                                          G_DBUS_SIGNAL_FLAGS_NONE, on_monitors_changed, c, NULL);
  read_display (c);
}

/* what the status line says when the sensor service could not be asked: the D-Bus error itself goes to the log */
static const char *
sensor_error_text (const GError *error)
{
  if (g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN)
      || g_error_matches (error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER))
    return _("The sensor service is not running, so the compass cannot be read.");
  return _("The compass cannot be read right now.");
}

/* the app let go once the claim is answered and released (a closed window's) */
static void
drop_hold (Compass *c)
{
  g_clear_handle_id (&c->hold_id, g_source_remove);
  if (c->held)
    g_application_release (g_steal_pointer (&c->held));
}

static gboolean
on_hold_timeout (gpointer data)
{
  Compass *c = data;

  c->hold_id = 0;
  g_message ("compass: no answer to the claim in %d s: quitting with it unanswered", CLAIM_WAIT_S);
  drop_hold (c);
  return G_SOURCE_REMOVE;
}

static void
on_claimed (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_proxy_call_finish (G_DBUS_PROXY (src), res, &error);

  c->claiming = FALSE;
  if (!ret) {
    c->claimed = FALSE;
    c->release_wanted = FALSE;
    g_message ("compass: claim failed: %s", error->message);
    if (!c->closed)
      set_status (c, sensor_error_text (error));
    drop_hold (c);
    return;
  }
  if (c->release_wanted) {
    c->release_wanted = FALSE;
    release (c);
    return;
  }
  if (!c->closed)
    set_status (c, _("Hold the device flat, away from metal. Move it in a figure 8 to calibrate."));
}

static void
claim_call (Compass *c)
{
  if (!c->active || !c->sensor)
    return;
  /* back in front before a release asked for meanwhile was sent: the claim kept */
  c->release_wanted = FALSE;
  if (c->claimed)
    return;
  c->claimed = TRUE;
  c->claiming = TRUE;
  g_dbus_proxy_call (c->sensor, "ClaimCompass", NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_claimed, c);
}

static void
on_sensor_proxy (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;

  c->sensor = g_dbus_proxy_new_for_bus_finish (res, &error);
  c->sensor_asked = FALSE;
  if (!c->sensor) {
    g_message ("compass: no sensor service: %s", error->message);
    set_status (c, sensor_error_text (error));
    return;
  }
  g_autoptr (GVariant) has = g_dbus_proxy_get_cached_property (c->sensor, "HasCompass");
  if (has && !g_variant_get_boolean (has)) {
    set_status (c, _("This device has no compass."));
    g_clear_object (&c->sensor);
    return;
  }
  g_signal_connect (c->sensor, "g-properties-changed", G_CALLBACK (on_sensor_props), c);
  claim_call (c);
}

static void
claim (Compass *c)
{
  if (c->sensor) {
    claim_call (c);
    return;
  }
  if (c->sensor_asked)
    return;
  c->sensor_asked = TRUE;
  g_dbus_proxy_new_for_bus (G_BUS_TYPE_SYSTEM, G_DBUS_PROXY_FLAGS_NONE, NULL, SENSOR_BUS, SENSOR_PATH, SENSOR_IF,
                            NULL, on_sensor_proxy, c);
}

static void
on_released (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GVariant) ret = g_dbus_proxy_call_finish (G_DBUS_PROXY (src), res, NULL);

  drop_hold (data);
}

/* not before the claim is answered: sent once it is (on_claimed) */
static void
release (Compass *c)
{
  if (!c->claimed || !c->sensor) {
    drop_hold (c);
    return;
  }
  if (c->claiming) {
    c->release_wanted = TRUE;
    return;
  }
  c->claimed = FALSE;
  g_dbus_proxy_call (c->sensor, "ReleaseCompass", NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, on_released, c);
}

/* ---- where you are: one GeoClue client, started while in front ---- */

static void
location_answered (GObject *src, GAsyncResult *res, gpointer data)
{
  g_autoptr (GError) error = NULL;
  gboolean on = vibeos_location_ask_finish (res, &error);
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;   /* the window closed */
  Compass *c = data;
  c->location_asking = FALSE;
  if (error)
    g_message ("compass: the shell cannot ask: %s", error->message);
  else
    g_message ("compass: Location %s", on ? "turned on" : "stays off");
  /* on: the watch starts the position (location_on) */
}

/* the shell's "Turn on Location?": user_action for a tap on the dial (always asked), else the app's own need (once a
 * run, and not after the user's Not now) */
static void
ask_location (Compass *c, gboolean user_action)
{
  if (c->location_asking || c->closed || (!user_action && c->location_asked))
    return;
  c->location_asked = TRUE;
  c->location_asking = TRUE;
  if (!c->location_cancel)
    c->location_cancel = g_cancellable_new ();
  vibeos_location_ask (APP_ID, user_action, c->location_cancel, location_answered, c);
}

static void
location_off (Compass *c)
{
  c->location_off = TRUE;
  g_clear_pointer (&c->geo_error, g_free);
  gtk_widget_queue_draw (c->area);
  ask_location (c, FALSE);
}

/* Location went on, however it went on: the position, while in front */
static void
location_on (gpointer data)
{
  Compass *c = data;
  c->location_off = FALSE;
  gtk_widget_queue_draw (c->area);
  if (c->active && !c->closed)
    geo_start (c);
}

static void
geo_failed (Compass *c, const char *what, GError *error)
{
  g_message ("compass: %s: %s", what, error ? error->message : "?");
  /* turned down moments after Location went on (GeoClue not told yet): asked again a second later */
  if (error && c->location && vibeos_location_watch_refused (c->location)) {
    geo_stop (c);
    return;
  }
  if (vibeos_location_error_is_off (error)) {
    geo_stop (c);
    location_off (c);
    return;
  }
  g_free (c->geo_error);
  c->geo_error = g_strdup (_("Location unavailable"));
  gtk_widget_queue_draw (c->area);
}

static void
on_location (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
             GVariant *params, gpointer data)
{
  Compass *c = data;
  const char *old_path, *new_path;
  g_autoptr (GError) error = NULL;

  g_variant_get (params, "(&o&o)", &old_path, &new_path);
  g_autoptr (GVariant) all = g_dbus_connection_call_sync (bus, GEO_BUS, new_path, "org.freedesktop.DBus.Properties",
                                                          "GetAll", g_variant_new ("(s)", "org.freedesktop.GeoClue2.Location"),
                                                          G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000,
                                                          NULL, &error);
  if (!all) {
    geo_failed (c, "location", error);
    return;
  }
  g_autoptr (GVariant) props = g_variant_get_child_value (all, 0);
  if (g_variant_lookup (props, "Latitude", "d", &c->lat) && g_variant_lookup (props, "Longitude", "d", &c->lon)) {
    c->have_position = TRUE;
    g_clear_pointer (&c->geo_error, g_free);
    gtk_widget_queue_draw (c->area);
  }
}

static gboolean
geo_set (Compass *c, const char *prop, GVariant *value, GError **error)
{
  g_autoptr (GVariant) ret = g_dbus_connection_call_sync (c->system, GEO_BUS, c->geo_client,
                                                          "org.freedesktop.DBus.Properties", "Set",
                                                          g_variant_new ("(ssv)", "org.freedesktop.GeoClue2.Client",
                                                                         prop, value),
                                                          NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, error);
  return ret != NULL;
}

static void
on_geo_started (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);

  if (!ret)
    geo_failed (c, "start", error);   /* refused, or no agent to ask */
}

static void
on_geo_client (GObject *src, GAsyncResult *res, gpointer data)
{
  Compass *c = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) ret = g_dbus_connection_call_finish (G_DBUS_CONNECTION (src), res, &error);

  c->geo_asked = FALSE;
  if (!ret) {
    geo_failed (c, "client", error);
    return;
  }
  g_variant_get (ret, "(o)", &c->geo_client);
  if (!geo_set (c, "DesktopId", g_variant_new_string (APP_ID), &error) ||
      !geo_set (c, "RequestedAccuracyLevel", g_variant_new_uint32 (GEO_EXACT), &error)) {
    geo_failed (c, "client setup", error);
    g_clear_pointer (&c->geo_client, g_free);
    return;
  }
  c->geo_signal = g_dbus_connection_signal_subscribe (c->system, GEO_BUS, "org.freedesktop.GeoClue2.Client",
                                                      "LocationUpdated", c->geo_client, NULL,
                                                      G_DBUS_SIGNAL_FLAGS_NONE, on_location, c, NULL);
  if (!c->active) {             /* backgrounded while the client was made */
    geo_stop (c);
    return;
  }
  g_dbus_connection_call (c->system, GEO_BUS, c->geo_client, "org.freedesktop.GeoClue2.Client", "Start", NULL,
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_geo_started, c);
}

static void
geo_start (Compass *c)
{
  if (c->geo_client || c->geo_asked)
    return;
  /* Location off: GeoClue would only turn the compass down */
  if (!vibeos_location_enabled ()) {
    location_off (c);
    return;
  }
  c->location_off = FALSE;
  if (!c->system) {
    g_autoptr (GError) error = NULL;
    c->system = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, &error);
    if (!c->system) {
      geo_failed (c, "system bus", error);
      return;
    }
  }
  c->geo_asked = TRUE;
  g_dbus_connection_call (c->system, GEO_BUS, GEO_MANAGER, "org.freedesktop.GeoClue2.Manager", "GetClient", NULL,
                          G_VARIANT_TYPE ("(o)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, on_geo_client, c);
}

/* GeoClue drops a client whose owner leaves the bus, so this matters only while the app runs in the background */
static void
geo_stop (Compass *c)
{
  if (!c->geo_client)
    return;
  if (c->geo_signal)
    g_dbus_connection_signal_unsubscribe (c->system, c->geo_signal);
  c->geo_signal = 0;
  g_dbus_connection_call (c->system, GEO_BUS, c->geo_client, "org.freedesktop.GeoClue2.Client", "Stop", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_dbus_connection_call (c->system, GEO_BUS, GEO_MANAGER, "org.freedesktop.GeoClue2.Manager", "DeleteClient",
                          g_variant_new ("(o)", c->geo_client), NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL);
  g_clear_pointer (&c->geo_client, g_free);
}

/* ---- in front or not ---- */

static gboolean
on_release_timeout (gpointer data)
{
  Compass *c = data;

  c->release_id = 0;
  if (!c->active) {
    release (c);
    geo_stop (c);
  }
  return G_SOURCE_REMOVE;
}

static void
set_active (Compass *c, gboolean on)
{
  if (on == c->active)
    return;
  c->active = on;
  if (on) {
    g_clear_handle_id (&c->release_id, g_source_remove);
    claim (c);
    geo_start (c);
    start_tick (c);
  } else {
    stop_tick (c);
    if (!c->release_id)
      c->release_id = g_timeout_add_seconds (RELEASE_S, on_release_timeout, c);
  }
}

/* in front = focused and not suspended (the shell covers an app with another or with the lock screen) */
static void
sync_active (Compass *c)
{
  set_active (c, gtk_window_is_active (GTK_WINDOW (c->win)) && !gtk_window_is_suspended (GTK_WINDOW (c->win)));
}

static void
on_window_notify (GObject *win, GParamSpec *pspec, gpointer data)
{
  sync_active (data);
}

static gboolean
on_close (GtkWindow *win, gpointer data)
{
  Compass *c = data;

  g_clear_handle_id (&c->release_id, g_source_remove);
  stop_tick (c);
  c->closed = TRUE;
  c->active = FALSE;
  /* the app runs on until the claim is answered and released (iio-sensor-proxy: see the top) */
  if (c->claimed && !c->held) {
    c->held = G_APPLICATION (gtk_window_get_application (win));
    g_application_hold (c->held);
    c->hold_id = g_timeout_add_seconds (CLAIM_WAIT_S, on_hold_timeout, c);
  }
  release (c);
  geo_stop (c);
  /* the shell's question, if one is open, answers no one now */
  g_cancellable_cancel (c->location_cancel);
  g_clear_pointer (&c->location, vibeos_location_watch_free);
  return FALSE;
}

/* ---- the dial ---- */

static double
rad (double d)
{
  return d * G_PI / 180.0;
}

/* text in the window's font, size in px, regular or (bold) a little heavier, both as Bold text draws them;
 * returns its ink extents through ink */
static PangoLayout *
text_layout (GtkWidget *w, const char *text, double size, gboolean bold, PangoRectangle *ink)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (w, text);
  PangoContext *context = pango_layout_get_context (layout);
  PangoFontDescription *font = pango_font_description_copy (pango_context_get_font_description (context));

  pango_font_description_set_absolute_size (font, size * PANGO_SCALE);
  pango_font_description_set_weight (font, vibeos_font_weight (bold ? 600 : 400));
  pango_layout_set_font_description (layout, font);
  pango_font_description_free (font);
  pango_layout_get_pixel_extents (layout, ink, NULL);
  return layout;
}

/* centred on x, its ink's baseline-ish bottom at y (as cairo_show_text at y) */
static void
centred (cairo_t *cr, GtkWidget *w, const char *text, double size, gboolean bold, double x, double y)
{
  PangoRectangle ink;
  g_autoptr (PangoLayout) layout = text_layout (w, text, size, bold, &ink);
  int baseline = pango_layout_get_baseline (layout) / PANGO_SCALE;

  cairo_move_to (cr, x - ink.width / 2.0 - ink.x, y - baseline);
  pango_cairo_show_layout (cr, layout);
}

/* text along the dial: centred on its own middle at dist from the centre, turned to angle a */
static void
along (cairo_t *cr, GtkWidget *w, double a, double dist, const char *text, double size, gboolean bold,
       VibeosColor color)
{
  PangoRectangle ink;
  g_autoptr (PangoLayout) layout = text_layout (w, text, size, bold, &ink);
  GdkRGBA rgba = vibeos_color (color);

  cairo_save (cr);
  cairo_rotate (cr, rad (a));
  cairo_translate (cr, 0, -dist);
  gdk_cairo_set_source_rgba (cr, &rgba);
  cairo_move_to (cr, -ink.width / 2.0 - ink.x, -ink.height / 2.0 - ink.y);
  pango_cairo_show_layout (cr, layout);
  cairo_restore (cr);
}

static void
dms (char *out, gsize n, double v, const char *pos, const char *neg)
{
  double a = fabs (v);
  int d = (int) floor (a);
  int m = (int) floor ((a - d) * 60);
  double s = ((a - d) * 60 - m) * 60;

  g_snprintf (out, n, "%d°%02d'%.1f\"%s", d, m, s, v >= 0 ? pos : neg);
}

static void
source (cairo_t *cr, VibeosColor color, double alpha)
{
  GdkRGBA rgba = vibeos_color_alpha (color, alpha);

  gdk_cairo_set_source_rgba (cr, &rgba);
}

/* A round dial a shade off the window's background: ticks and degrees on the rim, N/E/S/W and the intercardinals
 * inside, all turning with the heading; a red pointer fixed at the top; the heading and where you are in the
 * middle. Every colour is the theme's, read as the dial draws. */
static void
draw (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
  Compass *c = data;
  GtkWidget *wd = GTK_WIDGET (area);
  double R = MIN (w, h) / 2.0 * 0.86, cx = w / 2.0, cy = h / 2.0;   /* a margin round the dial */
  double rim = R * 0.80;                                           /* where the ticks start */
  double u = MAX (1.0, R / PHONE_RADIUS);                           /* the ticks and pointer grow with the dial */

  /* body: a disc with a rim band a shade further from the window's background */
  source (cr, VIBEOS_SURFACE_CONTAINER_HIGHEST, 1);
  cairo_arc (cr, cx, cy, R, 0, 2 * G_PI);
  cairo_fill (cr);
  source (cr, VIBEOS_SURFACE_CONTAINER, 1);
  cairo_arc (cr, cx, cy, rim - 2, 0, 2 * G_PI);
  cairo_fill (cr);
  source (cr, VIBEOS_ON_SURFACE, 0.08);
  cairo_set_line_width (cr, 1);
  cairo_arc (cr, cx, cy, rim * 0.72, 0, 2 * G_PI);
  cairo_stroke (cr);

  cairo_save (cr);
  cairo_translate (cr, cx, cy);
  cairo_rotate (cr, -rad (c->shown));
  /* rim ticks: every 2°, longer every 10°, strongest and longest at the cardinals */
  for (int a = 0; a < 360; a += 2) {
    gboolean card = a % 90 == 0, ten = a % 10 == 0;
    cairo_save (cr);
    cairo_rotate (cr, rad (a));
    source (cr, VIBEOS_ON_SURFACE, card ? 1 : ten ? 0.85 : 0.45);
    cairo_set_line_width (cr, (card ? 3 : ten ? 1.8 : 1) * u);
    cairo_move_to (cr, 0, -R + 4 * u);
    cairo_line_to (cr, 0, -R + (card ? 22 : ten ? 15 : 10) * u);
    cairo_stroke (cr);
    cairo_restore (cr);
  }
  /* degrees every 30° just inside the ticks, letters further in (they turn with it) */
  for (int a = 0; a < 360; a += 30) {
    char deg[8];
    g_snprintf (deg, sizeof deg, "%d", a);
    along (cr, wd, a, R - 38 * u, deg, R * 0.075, FALSE, VIBEOS_ON_SURFACE);
  }
  /* the cardinal points large, the others small: NAMES has them every 45° from north */
  for (int i = 0; i < 8; i++) {
    const char *name = g_dpgettext2 (NULL, "direction", NAMES[i]);
    if (i % 2 == 0)
      along (cr, wd, i * 45, rim * 0.80, name, R * 0.14, TRUE, i == 0 ? VIBEOS_ERROR : VIBEOS_ON_SURFACE);
    else
      along (cr, wd, i * 45, rim * 0.80, name, R * 0.065, FALSE, VIBEOS_ON_SURFACE_VARIANT);
  }
  cairo_restore (cr);

  /* the fixed red pointer at the top: where the phone points */
  source (cr, VIBEOS_ERROR, 1);
  cairo_move_to (cr, cx, cy - R + 14 * u);
  cairo_line_to (cr, cx - 10 * u, cy - R - 6 * u);
  cairo_line_to (cr, cx + 10 * u, cy - R - 6 * u);
  cairo_close_path (cr);
  cairo_fill (cr);
  cairo_set_line_width (cr, 2.5 * u);
  cairo_move_to (cr, cx, cy - R + 10 * u);
  cairo_line_to (cr, cx, cy - R + 30 * u);
  cairo_stroke (cr);

  /* the middle: heading, a divider, where you are */
  char hd[32];
  if (c->heading < 0)
    g_strlcpy (hd, "—", sizeof hd);
  else
    g_snprintf (hd, sizeof hd, "%d°%s", (int) lround (c->heading) % 360,
                g_dpgettext2 (NULL, "direction", NAMES[(int) lround (c->heading / 45) % 8]));
  source (cr, VIBEOS_ON_SURFACE, 1);
  centred (cr, wd, hd, R * 0.24, FALSE, cx, cy - R * 0.04);
  source (cr, VIBEOS_ON_SURFACE, 0.35);
  cairo_set_line_width (cr, 1);
  cairo_move_to (cr, cx - R * 0.30, cy + R * 0.06);
  cairo_line_to (cr, cx + R * 0.30, cy + R * 0.06);
  cairo_stroke (cr);

  /* a location pin */
  double py = cy + R * 0.17, pr = R * 0.045;
  source (cr, VIBEOS_ON_SURFACE, 1);
  cairo_arc (cr, cx, py, pr, G_PI, 0);
  cairo_line_to (cr, cx, py + pr * 2.2);
  cairo_close_path (cr);
  cairo_fill (cr);
  source (cr, VIBEOS_SURFACE_CONTAINER, 1);
  cairo_arc (cr, cx, py, pr * 0.42, 0, 2 * G_PI);
  cairo_fill (cr);
  source (cr, VIBEOS_ON_SURFACE, 1);
  centred (cr, wd, _("Location"), R * 0.07, TRUE, cx, cy + R * 0.38);
  c->dial_cx = cx;
  c->dial_cy = cy;
  c->dial_r = R;
  if (c->location_off && !c->have_position) {
    source (cr, VIBEOS_ON_SURFACE_VARIANT, 1);
    /* TRANSLATORS: on the dial, under "Location", while Location (Settings, Location) is off for every app */
    centred (cr, wd, _("Location is off"), R * 0.062, FALSE, cx, cy + R * 0.49);
    /* TRANSLATORS: on the dial, under "Location is off": a tap there offers to turn it on */
    centred (cr, wd, _("Tap to turn it on"), R * 0.062, FALSE, cx, cy + R * 0.59);
  } else if (c->have_position) {
    char lat[32], lon[32];
    dms (lat, sizeof lat, c->lat, C_("direction", "N"), C_("direction", "S"));
    dms (lon, sizeof lon, c->lon, C_("direction", "E"), C_("direction", "W"));
    centred (cr, wd, lat, R * 0.062, FALSE, cx, cy + R * 0.49);
    centred (cr, wd, lon, R * 0.062, FALSE, cx, cy + R * 0.59);
  } else {
    source (cr, VIBEOS_ON_SURFACE_VARIANT, 1);
    centred (cr, wd, c->geo_error ? c->geo_error : _("Locating…"), R * 0.062, FALSE, cx, cy + R * 0.49);
  }
}

/* a tap on the dial's Location lines while Location is off: the shell offers to turn it on */
static void
on_dial_released (GtkGestureClick *click, int n, double x, double y, Compass *c)
{
  if (!c->location_off || c->dial_r <= 0)
    return;
  double dy = (y - c->dial_cy) / c->dial_r, dx = (x - c->dial_cx) / c->dial_r;
  if (dy >= 0.28 && dy <= 0.68 && fabs (dx) <= 0.6)
    ask_location (c, TRUE);
}

/* ---- the window ---- */

/* text in sp, sizes in dp: libvibeos converts them for Font size; the status is body text, as every app's (14 sp) */
static const char CSS[] =
  "window.compass, window.compass .compass-bg { background-color: @vibeos_surface; color: @vibeos_on_surface; }"
  ".compass-status { color: @vibeos_on_surface_variant; font-size: 14sp; font-weight: 400; }"
  /* full screen's "Back": there for the shell's back gesture to click, never seen or touched (the Terminal's) */
  ".compass-back-probe { opacity: 0; min-width: 48dp; min-height: 40dp; padding: 0; border: none; background: none;"
  " box-shadow: none; }";

static const VibeosAboutInfo compass_about = { .name = N_("Compass"), .icon_name = APP_ID };

static void
on_more (GtkWidget *button, gpointer data)
{
  VibeosMenu *menu = vibeos_menu_new ();
  vibeos_menu_append_about (menu, &compass_about);
  vibeos_menu_present (menu, button);
}

/* ---- full screen ---- */

static void
leave_fullscreen (gpointer data)
{
  Compass *c = data;

  if (c->win && gtk_window_is_fullscreen (GTK_WINDOW (c->win)))
    gtk_window_unfullscreen (GTK_WINDOW (c->win));
}

static void
on_full (GtkWidget *button, gpointer data)
{
  Compass *c = data;

  if (gtk_window_is_fullscreen (GTK_WINDOW (c->win)))
    {
      gtk_window_unfullscreen (GTK_WINDOW (c->win));
      return;
    }
  gtk_window_fullscreen (GTK_WINDOW (c->win));
  /* the way out, said and at hand, as Vibe has it */
  /* TRANSLATORS: a notice when the compass goes full screen */
  vibeos_snackbar_show (c->snackbar, _("Full screen. Swipe in from the side to leave."),
                        /* TRANSLATORS: that notice's button: out of full screen */
                        C_("full screen", "Leave"), leave_fullscreen, c, NOTICE_MS);
}

static void
on_back (GtkButton *button, gpointer data)
{
  leave_fullscreen (data);
}

/* Full screen, as the Terminal's: no buttons on top, the dial alone. The shell's back gesture clicks the showing button
 * named "Back" in the window's top band (extension/a11y.js), so full screen has one that no one sees or touches, as
 * the Terminal's; out of full screen there is none, and back takes the app home as ever */
static void
on_fullscreened (GtkWindow *window, GParamSpec *pspec, gpointer data)
{
  Compass *c = data;
  gboolean full = gtk_window_is_fullscreen (window);

  gtk_revealer_set_reveal_child (GTK_REVEALER (c->end), !full);
  gtk_widget_set_visible (c->back, full);
  if (!full)
    vibeos_snackbar_dismiss (c->snackbar);
}

static void
on_activate (GtkApplication *app, gpointer data)
{
  Compass *c = data;

  if (c->win) {
    gtk_window_present (GTK_WINDOW (c->win));
    return;
  }
  c->win = vibeos_window_new (app);
  gtk_window_set_title (GTK_WINDOW (c->win), _("Compass"));
  gtk_widget_add_css_class (c->win, "compass");
  /* the window's size from the start: the dial is laid out once for it */
  vibeos_layout_get_for_window (GTK_WINDOW (c->win));

  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (box, "compass-bg");
  c->area = gtk_drawing_area_new ();
  gtk_widget_set_hexpand (c->area, TRUE);
  gtk_widget_set_vexpand (c->area, TRUE);
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (c->area), draw, c, NULL);
  GtkGesture *tap = gtk_gesture_click_new ();
  g_signal_connect (tap, "released", G_CALLBACK (on_dial_released), c);
  gtk_widget_add_controller (c->area, GTK_EVENT_CONTROLLER (tap));
  c->location = vibeos_location_watch_new (location_on, c);
  c->status = gtk_label_new ("");
  gtk_widget_add_css_class (c->status, "compass-status");
  gtk_label_set_wrap (GTK_LABEL (c->status), TRUE);
  gtk_label_set_justify (GTK_LABEL (c->status), GTK_JUSTIFY_CENTER);
  gtk_widget_set_margin_start (c->status, 24);
  gtk_widget_set_margin_end (c->status, 24);
  gtk_widget_set_margin_bottom (c->status, 40);
  gtk_box_append (GTK_BOX (box), c->area);
  gtk_box_append (GTK_BOX (box), c->status);
  GtkWidget *over = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (over), box);
  /* full screen and the ⋮ side by side, as a top bar's actions (vibeos-top-bar.h): the ⋮ centred on the bar's 64 dp,
   * 22 dp from the end, the box's class putting it there (and moving both in beside a window's ×) */
  GtkWidget *end = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (end, "vibeos-top-bar-end");
  gtk_widget_set_margin_top (end, (VIBEOS_TOP_BAR_HEIGHT - 48) / 2);
  c->full = vibeos_icon_button_new ("compass-fullscreen-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (c->full), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Full screen"), -1);
  g_signal_connect (c->full, "clicked", G_CALLBACK (on_full), c);
  gtk_box_append (GTK_BOX (end), c->full);
  GtkWidget *more = vibeos_icon_button_new ("vibeos-more-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), NULL);
  gtk_box_append (GTK_BOX (end), more);
  /* in full screen they slide up out of the way, as the Terminal's bar does (over the dial, they take no room) */
  c->end = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (c->end), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  gtk_revealer_set_transition_duration (GTK_REVEALER (c->end), FULLSCREEN_MS);
  gtk_revealer_set_reveal_child (GTK_REVEALER (c->end), TRUE);
  gtk_revealer_set_child (GTK_REVEALER (c->end), end);
  gtk_widget_set_halign (c->end, GTK_ALIGN_END);
  gtk_widget_set_valign (c->end, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (over), c->end);
  c->snackbar = VIBEOS_SNACKBAR (vibeos_snackbar_new ());
  gtk_overlay_add_overlay (GTK_OVERLAY (over), GTK_WIDGET (c->snackbar));
  vibeos_window_set_content (GTK_WINDOW (c->win), over);

  c->back = gtk_button_new ();
  gtk_widget_set_focusable (c->back, FALSE);
  gtk_widget_set_can_target (c->back, FALSE);
  gtk_widget_set_halign (c->back, GTK_ALIGN_START);
  gtk_widget_set_valign (c->back, GTK_ALIGN_START);
  gtk_widget_add_css_class (c->back, "compass-back-probe");
  /* TRANSLATORS: the shell's back gesture clicks the showing button named "Back" */
  gtk_accessible_update_property (GTK_ACCESSIBLE (c->back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (c->back), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Exit full screen"), -1);
  gtk_widget_set_visible (c->back, FALSE);
  g_signal_connect (c->back, "clicked", G_CALLBACK (on_back), c);
  gtk_overlay_add_overlay (vibeos_window_get_overlay (c->win), c->back);
  g_signal_connect (c->win, "notify::fullscreened", G_CALLBACK (on_fullscreened), c);

  g_signal_connect (c->win, "close-request", G_CALLBACK (on_close), c);
  g_signal_connect (c->win, "notify::is-active", G_CALLBACK (on_window_notify), c);
  g_signal_connect (c->win, "notify::suspended", G_CALLBACK (on_window_notify), c);
  gtk_window_present (GTK_WINDOW (c->win));
  watch_display (c);
  sync_active (c);
}

/* libvibeos's colours and text, which follow the theme and Font size */
static void
on_startup (GApplication *app, gpointer data)
{
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_string (CSS, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

int
main (int argc, char **argv)
{
  Compass c = {.heading = -1};
  g_autoptr (GtkApplication) app = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  app = gtk_application_new (APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), &c);
  int status = g_application_run (G_APPLICATION (app), argc, argv);
  if (c.display_signal)
    g_dbus_connection_signal_unsubscribe (c.session, c.display_signal);
  g_clear_object (&c.session);
  g_clear_object (&c.sensor);
  g_clear_object (&c.system);
  g_free (c.geo_error);
  g_clear_pointer (&c.location, vibeos_location_watch_free);
  g_clear_object (&c.location_cancel);
  return status;
}
