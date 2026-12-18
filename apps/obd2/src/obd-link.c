/* The ways to an adapter (obd-link.h) */
#include "obd-link.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gunixfdlist.h>
#include <gio/gunixinputstream.h>
#include <gio/gunixoutputstream.h>
#include <glib/gi18n.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <termios.h>
#include <unistd.h>

#define SPP_UUID     "00001101-0000-1000-8000-00805f9b34fb"
#define BLUEZ        "org.bluez"
#define PROFILE_PATH "/top/vibeos/Obd2/spp"

static const char *const kind_keys[] = { "demo", "bluetooth", "ble", "wifi", "usb" };

const char *
obd_link_kind_key (ObdLinkKind kind)
{
  return kind <= OBD_LINK_USB ? kind_keys[kind] : "demo";
}

ObdLinkKind
obd_link_kind_from_key (const char *key)
{
  for (guint i = 0; key && i < G_N_ELEMENTS (kind_keys); i++)
    if (!strcmp (key, kind_keys[i]))
      return i;
  return OBD_LINK_DEMO;
}

const char *
obd_link_kind_name (ObdLinkKind kind)
{
  switch (kind) {
  case OBD_LINK_BLUETOOTH: return _("Bluetooth");
  case OBD_LINK_BLE: return _("Bluetooth LE");
  case OBD_LINK_WIFI: return _("Wi-Fi");
  case OBD_LINK_USB: return _("USB");
  default: return _("Demo");
  }
}

void
obd_link_device_free (ObdLinkDevice *device)
{
  if (!device)
    return;
  g_free (device->address);
  g_free (device->name);
  g_free (device);
}

/* a socket's fd as a stream */
static GIOStream *
socket_stream (int fd, GError **error)
{
  g_autoptr (GSocket) socket = g_socket_new_from_fd (fd, error);

  if (!socket) {
    close (fd);
    return NULL;
  }
  return G_IO_STREAM (g_socket_connection_factory_create_connection (socket));
}

/* any fd (a serial port, a pseudo-terminal) as a stream; the input side closes it */
static GIOStream *
fd_stream (int fd)
{
  g_autoptr (GInputStream) in = g_unix_input_stream_new (fd, TRUE);
  g_autoptr (GOutputStream) out = g_unix_output_stream_new (fd, FALSE);
  return g_simple_io_stream_new (in, out);
}

/* ---- the simulator behind a stream ---- */

typedef struct {
  ObdSim       *sim;
  GIOStream    *stream;
  GCancellable *cancel;
  gint64        start;
  GString      *pending;   /* the reply waiting for its time */
  guint         timer;
  guint8        chunk[256];
  GBytes       *writing;
} Serve;

static void serve_read (Serve *s);

static void
serve_free (Serve *s)
{
  g_clear_handle_id (&s->timer, g_source_remove);
  g_cancellable_cancel (s->cancel);
  g_io_stream_close (s->stream, NULL, NULL);
  g_clear_object (&s->stream);
  g_clear_object (&s->cancel);
  g_clear_pointer (&s->writing, g_bytes_unref);
  g_string_free (s->pending, TRUE);
  obd_sim_free (s->sim);
  g_free (s);
}

static void
serve_write (Serve *s, const char *text)
{
  GOutputStream *out = g_io_stream_get_output_stream (s->stream);
  /* replies are short: a blocking write is fine, and keeps them in order */
  g_output_stream_write_all (out, text, strlen (text), NULL, s->cancel, NULL);
}

static gboolean
serve_due (gpointer data)
{
  Serve *s = data;

  s->timer = 0;
  serve_write (s, s->pending->str);
  g_string_truncate (s->pending, 0);
  return G_SOURCE_REMOVE;
}

static void
serve_got (GObject *source, GAsyncResult *result, gpointer data)
{
  Serve *s = data;
  gssize n = g_input_stream_read_finish (G_INPUT_STREAM (source), result, NULL);
  g_autofree char *reply = NULL;
  guint delay = 0;

  if (n <= 0) {
    serve_free (s);
    return;
  }
  if (s->timer) {
    /* busy: whatever comes stops it */
    g_clear_handle_id (&s->timer, g_source_remove);
    g_string_truncate (s->pending, 0);
    serve_write (s, "STOPPED\r\r>");
    serve_read (s);
    return;
  }
  reply = obd_sim_feed (s->sim, (const char *) s->chunk, n, (g_get_monotonic_time () - s->start) / 1e6, &delay);
  if (reply) {
    g_string_append (s->pending, reply);
    /* before the app's own timers: the Demo shares the app's main loop, and a reply due should not lose a race with
     * the app's wait for it when the loop was held up (a long frame) */
    s->timer = g_timeout_add_full (G_PRIORITY_HIGH, MAX (delay, 1), serve_due, s, NULL);
  }
  serve_read (s);
}

static void
serve_read (Serve *s)
{
  g_input_stream_read_async (g_io_stream_get_input_stream (s->stream), s->chunk, sizeof s->chunk,
                             G_PRIORITY_DEFAULT, s->cancel, serve_got, s);
}

void
obd_sim_serve (ObdSim *sim, GIOStream *stream)
{
  Serve *s = g_new0 (Serve, 1);

  s->sim = sim;
  s->stream = g_object_ref (stream);
  s->cancel = g_cancellable_new ();
  s->start = g_get_monotonic_time ();
  s->pending = g_string_new (NULL);
  serve_read (s);
}

static GIOStream *
open_demo (GError **error)
{
  int fds[2];
  GIOStream *app, *car;

  if (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) < 0) {
    int e = errno;
    g_set_error_literal (error, G_IO_ERROR, g_io_error_from_errno (e), g_strerror (e));
    return NULL;
  }
  car = socket_stream (fds[1], error);
  if (!car) {
    close (fds[0]);
    return NULL;
  }
  app = socket_stream (fds[0], error);
  if (!app) {
    g_object_unref (car);
    return NULL;
  }
  obd_sim_serve (obd_sim_new (&(ObdSimOptions) { .transmission = TRUE, .delay_ms = 20 }), car);
  g_object_unref (car);
  return app;
}

/* ---- USB: a serial port ---- */

static speed_t
baud (guint rate)
{
  switch (rate) {
  case 9600: return B9600;
  case 19200: return B19200;
  case 57600: return B57600;
  case 115200: return B115200;
  case 230400: return B230400;
  case 500000: return B500000;
  default: return B38400;
  }
}

static GIOStream *
open_serial (const char *path, guint rate, GError **error)
{
  struct termios t;
  int fd = open (path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);

  if (fd < 0) {
    int e = errno;
    if (e == EACCES)
      g_set_error (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                   _("Not allowed to open %s. The user has to be in the dialout group."), path);
    else
      g_set_error (error, G_IO_ERROR, g_io_error_from_errno (e), "%s: %s", path, g_strerror (e));
    return NULL;
  }
  if (tcgetattr (fd, &t) == 0) {
    cfmakeraw (&t);
    cfsetispeed (&t, baud (rate));
    cfsetospeed (&t, baud (rate));
    t.c_cflag |= CLOCAL | CREAD;
    t.c_cflag &= ~CRTSCTS;
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    tcsetattr (fd, TCSANOW, &t);
    tcflush (fd, TCIOFLUSH);
  }
  return fd_stream (fd);
}

static char *
read_line (const char *path)
{
  char *text = NULL;
  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  return g_strstrip (text);
}

GPtrArray *
obd_link_list_serial (void)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) obd_link_device_free);
  g_autoptr (GDir) dir = g_dir_open ("/sys/class/tty", 0, NULL);
  const char *name;

  while (dir && (name = g_dir_read_name (dir))) {
    gboolean usb = g_str_has_prefix (name, "ttyUSB") || g_str_has_prefix (name, "ttyACM");
    if (!usb && !g_str_has_prefix (name, "rfcomm"))
      continue;
    ObdLinkDevice *d = g_new0 (ObdLinkDevice, 1);
    g_autofree char *base = g_build_filename ("/sys/class/tty", name, "device", NULL);
    g_autofree char *product = NULL, *maker = NULL;
    /* the USB device's names are two or three folders up, depending on the driver */
    for (int up = 1; up <= 3 && !product; up++) {
      g_autoptr (GString) p = g_string_new (base);
      for (int i = 0; i < up; i++)
        g_string_append (p, "/..");
      g_autofree char *pp = g_build_filename (p->str, "product", NULL);
      g_autofree char *mp = g_build_filename (p->str, "manufacturer", NULL);
      product = read_line (pp);
      if (product)
        maker = read_line (mp);
    }
    d->kind = OBD_LINK_USB;
    d->address = g_build_filename ("/dev", name, NULL);
    d->name = product ? g_strdup_printf ("%s%s%s", maker ? maker : "", maker ? " " : "", product)
                      : g_strdup (d->address);
    d->likely = usb;
    g_ptr_array_add (out, d);
  }
  return out;
}

/* ---- Wi-Fi ---- */

static void
on_tcp (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GTask) task = data;
  GError *error = NULL;
  GSocketConnection *c = g_socket_client_connect_to_host_finish (G_SOCKET_CLIENT (source), result, &error);

  if (!c) {
    g_task_return_error (task, error);
    return;
  }
  g_socket_set_option (g_socket_connection_get_socket (c), IPPROTO_TCP, TCP_NODELAY, 1, NULL);
  g_task_return_pointer (task, c, g_object_unref);
}

/* ---- Bluetooth: BlueZ ---- */

static GDBusConnection *
system_bus (void)
{
  static GDBusConnection *bus;
  if (!bus)
    bus = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  return bus;
}

static char *
device_path (GDBusConnection *bus, const char *address, char **adapter)
{
  g_autoptr (GVariant) r = g_dbus_connection_call_sync (bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager",
                                                        "GetManagedObjects", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
                                                        NULL, NULL);
  g_autoptr (GVariantIter) objects = NULL;
  const char *path;
  GVariant *ifaces;

  if (!r)
    return NULL;
  g_variant_get (r, "(a{oa{sa{sv}}})", &objects);
  while (g_variant_iter_next (objects, "{&o@a{sa{sv}}}", &path, &ifaces)) {
    g_autoptr (GVariant) props = g_variant_lookup_value (ifaces, "org.bluez.Device1", NULL);
    const char *a = NULL;
    g_variant_unref (ifaces);
    if (props && g_variant_lookup (props, "Address", "&s", &a) && !g_ascii_strcasecmp (a, address)) {
      const char *ad = NULL;
      if (adapter && g_variant_lookup (props, "Adapter", "&o", &ad))
        *adapter = g_strdup (ad);
      return g_strdup (path);
    }
  }
  return NULL;
}

static gboolean
name_is_likely (const char *name)
{
  g_autofree char *n = g_ascii_strup (name ? name : "", -1);
  static const char *const words[] = { "OBD", "ELM", "VGATE", "V-LINK", "VLINK", "ICAR", "KONNWEI", "VEEPEAK",
                                       "CARISTA", "BAFX", "SCAN", "KW9", "LELINK", "CAR", "IOS-VLINK", "OBDLINK" };
  for (guint i = 0; i < G_N_ELEMENTS (words); i++)
    if (strstr (n, words[i]))
      return TRUE;
  return FALSE;
}

/* the BLE serial services the adapters have */
static gboolean
uuid_is_serial (const char *uuid)
{
  static const char *const prefixes[] = { "0000fff0", "0000ffe0", "000018f0", "6e400001", "e7810a71" };
  for (guint i = 0; i < G_N_ELEMENTS (prefixes); i++)
    if (!g_ascii_strncasecmp (uuid, prefixes[i], 8))
      return TRUE;
  return FALSE;
}

GPtrArray *
obd_link_list_bluetooth (void)
{
  GPtrArray *out = g_ptr_array_new_with_free_func ((GDestroyNotify) obd_link_device_free);
  GDBusConnection *bus = system_bus ();
  g_autoptr (GVariant) r = NULL;
  g_autoptr (GVariantIter) objects = NULL;
  const char *path;
  GVariant *ifaces;

  if (!bus)
    return out;
  r = g_dbus_connection_call_sync (bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager", "GetManagedObjects", NULL,
                                   NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
  if (!r)
    return out;
  g_variant_get (r, "(a{oa{sa{sv}}})", &objects);
  while (g_variant_iter_next (objects, "{&o@a{sa{sv}}}", &path, &ifaces)) {
    g_autoptr (GVariant) props = g_variant_lookup_value (ifaces, "org.bluez.Device1", NULL);
    g_autofree const char **uuids = NULL;
    const char *address = NULL, *name = NULL;
    gboolean paired = FALSE, spp = FALSE, ble = FALSE;
    g_variant_unref (ifaces);
    if (!props || !g_variant_lookup (props, "Address", "&s", &address))
      continue;
    if (!g_variant_lookup (props, "Alias", "&s", &name))
      g_variant_lookup (props, "Name", "&s", &name);
    g_variant_lookup (props, "Paired", "b", &paired);
    if (g_variant_lookup (props, "UUIDs", "^a&s", &uuids))
      for (int i = 0; uuids[i]; i++) {
        spp |= !g_ascii_strcasecmp (uuids[i], SPP_UUID);
        ble |= uuid_is_serial (uuids[i]);
      }
    {
      const char *type = NULL;
      /* an LE-only device has a random address or only LE services */
      if (g_variant_lookup (props, "AddressType", "&s", &type) && !strcmp (type, "random"))
        ble = TRUE;
    }
    ObdLinkDevice *d = g_new0 (ObdLinkDevice, 1);
    d->kind = ble && !spp ? OBD_LINK_BLE : OBD_LINK_BLUETOOTH;
    d->address = g_strdup (address);
    d->name = g_strdup (name ? name : address);
    d->paired = paired;
    d->likely = spp || ble || name_is_likely (name);
    g_ptr_array_add (out, d);
  }
  return out;
}

static char *
first_adapter (GDBusConnection *bus)
{
  g_autoptr (GVariant) r = g_dbus_connection_call_sync (bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager",
                                                        "GetManagedObjects", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
                                                        NULL, NULL);
  g_autoptr (GVariantIter) objects = NULL;
  const char *path;
  GVariant *ifaces;
  char *found = NULL;

  if (!r)
    return NULL;
  g_variant_get (r, "(a{oa{sa{sv}}})", &objects);
  while (g_variant_iter_next (objects, "{&o@a{sa{sv}}}", &path, &ifaces)) {
    g_autoptr (GVariant) props = g_variant_lookup_value (ifaces, "org.bluez.Adapter1", NULL);
    gboolean powered = FALSE;
    g_variant_unref (ifaces);
    if (!found && props && g_variant_lookup (props, "Powered", "b", &powered) && powered)
      found = g_strdup (path);
  }
  return found;
}

gboolean
obd_link_discover (gboolean on)
{
  GDBusConnection *bus = system_bus ();
  g_autofree char *adapter = bus ? first_adapter (bus) : NULL;
  g_autoptr (GVariant) r = NULL;

  if (!adapter)
    return FALSE;
  r = g_dbus_connection_call_sync (bus, BLUEZ, adapter, "org.bluez.Adapter1", on ? "StartDiscovery" : "StopDiscovery",
                                   NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
  return r != NULL || !on;
}

/* Bluetooth classic: BlueZ finds the serial port's channel and hands over the socket, through a profile of ours
 * (org.bluez.Profile1) */

static GTask *profile_task;     /* the connection that waits for its socket */
static guint profile_object;
static guint profile_timer;     /* connected, the socket not come yet */

static void rfcomm_open (GTask *outer);

static gboolean
profile_late (gpointer data)
{
  GTask *task = g_steal_pointer (&profile_task);

  profile_timer = 0;
  if (task) {
    if (!g_task_return_error_if_cancelled (task))
      rfcomm_open (task);
    g_object_unref (task);
  }
  return G_SOURCE_REMOVE;
}

static void
profile_call (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
              GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
  if (!strcmp (method, "NewConnection")) {
    GDBusMessage *msg = g_dbus_method_invocation_get_message (invocation);
    GUnixFDList *fds = g_dbus_message_get_unix_fd_list (msg);
    gint32 index = -1;
    g_autoptr (GVariant) props = NULL;
    const char *device;
    g_variant_get (params, "(&oh@a{sv})", &device, &index, &props);
    int fd = fds ? g_unix_fd_list_get (fds, index, NULL) : -1;
    if (fd >= 0 && profile_task) {
      GError *error = NULL;
      g_clear_handle_id (&profile_timer, g_source_remove);
      GIOStream *s = socket_stream (fd, &error);
      GTask *task = g_steal_pointer (&profile_task);
      if (s)
        g_task_return_pointer (task, s, g_object_unref);
      else
        g_task_return_error (task, error);
      g_object_unref (task);
    } else if (fd >= 0) {
      close (fd);
    }
    g_dbus_method_invocation_return_value (invocation, NULL);
    return;
  }
  g_dbus_method_invocation_return_value (invocation, NULL);
}

static const char profile_xml[] =
  "<node><interface name='org.bluez.Profile1'>"
  "<method name='Release'/>"
  "<method name='NewConnection'><arg type='o' direction='in'/><arg type='h' direction='in'/>"
  "<arg type='a{sv}' direction='in'/></method>"
  "<method name='RequestDisconnection'><arg type='o' direction='in'/></method>"
  "</interface></node>";

static gboolean
profile_register (GDBusConnection *bus)
{
  static gboolean done;
  static const GDBusInterfaceVTable vtable = { profile_call, NULL, NULL };
  g_autoptr (GDBusNodeInfo) info = NULL;
  g_autoptr (GVariant) r = NULL;
  GVariantBuilder opts;

  if (done)
    return TRUE;
  info = g_dbus_node_info_new_for_xml (profile_xml, NULL);
  profile_object = g_dbus_connection_register_object (bus, PROFILE_PATH, info->interfaces[0], &vtable, NULL, NULL,
                                                      NULL);
  if (!profile_object)
    return FALSE;
  g_variant_builder_init (&opts, G_VARIANT_TYPE ("a{sv}"));
  g_variant_builder_add (&opts, "{sv}", "Name", g_variant_new_string ("OBD2 serial port"));
  g_variant_builder_add (&opts, "{sv}", "Role", g_variant_new_string ("client"));
  g_variant_builder_add (&opts, "{sv}", "AutoConnect", g_variant_new_boolean (FALSE));
  r = g_dbus_connection_call_sync (bus, BLUEZ, "/org/bluez", "org.bluez.ProfileManager1", "RegisterProfile",
                                   g_variant_new ("(osa{sv})", PROFILE_PATH, SPP_UUID, &opts), NULL,
                                   G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL);
  done = r != NULL;
  return done;
}

typedef struct {
  char  *address;
  char  *path;
} BtData;

static void
bt_data_free (BtData *b)
{
  g_free (b->address);
  g_free (b->path);
  g_free (b);
}

/* the fallback: an RFCOMM socket to channel 1, where nearly every adapter has its serial port */
struct obd_sockaddr_rc {
  sa_family_t rc_family;
  guint8      rc_bdaddr[6];
  guint8      rc_channel;
};

static void
rfcomm_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  BtData *b = data;
  struct obd_sockaddr_rc sa = { .rc_family = 31 /* AF_BLUETOOTH */, .rc_channel = 1 };
  unsigned int a[6];
  GError *error = NULL;
  int fd;

  if (sscanf (b->address, "%x:%x:%x:%x:%x:%x", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5]) != 6) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "%s", b->address);
    return;
  }
  for (int i = 0; i < 6; i++)
    sa.rc_bdaddr[i] = a[5 - i];
  fd = socket (31, SOCK_STREAM | SOCK_CLOEXEC, 3 /* BTPROTO_RFCOMM */);
  if (fd < 0 || connect (fd, (struct sockaddr *) &sa, sizeof sa) < 0) {
    int e = errno;
    if (fd >= 0)
      close (fd);
    g_task_return_new_error (task, G_IO_ERROR, g_io_error_from_errno (e), _("Could not connect to %s: %s"),
                             b->address, g_strerror (e));
    return;
  }
  GIOStream *s = socket_stream (fd, &error);
  if (s)
    g_task_return_pointer (task, s, g_object_unref);
  else
    g_task_return_error (task, error);
}

static void
rfcomm_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GTask) outer = data;
  GError *error = NULL;
  GIOStream *s = g_task_propagate_pointer (G_TASK (result), &error);

  if (s)
    g_task_return_pointer (outer, s, g_object_unref);
  else
    g_task_return_error (outer, error);
}

static void
rfcomm_open (GTask *outer)
{
  BtData *b = g_task_get_task_data (outer);
  GTask *inner = g_task_new (NULL, g_task_get_cancellable (outer), rfcomm_done, g_object_ref (outer));
  BtData *copy = g_new0 (BtData, 1);

  copy->address = g_strdup (b->address);
  g_task_set_task_data (inner, copy, (GDestroyNotify) bt_data_free);
  g_task_run_in_thread (inner, rfcomm_thread);
  g_object_unref (inner);
}

static void
on_connect_profile (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GTask) outer = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) r = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  if (!profile_task || profile_task != outer)
    return;      /* the socket came already (NewConnection before the reply) */
  if (r) {
    /* connected: the socket comes in NewConnection, soon */
    profile_timer = g_timeout_add (5000, profile_late, NULL);
    return;
  }
  g_clear_object (&profile_task);
  if (g_task_return_error_if_cancelled (outer))
    return;
  g_debug ("ConnectProfile: %s; trying channel 1", error->message);
  rfcomm_open (outer);
}

static void
open_bluetooth (GTask *task, const char *address)
{
  GDBusConnection *bus = system_bus ();
  BtData *b = g_new0 (BtData, 1);

  b->address = g_strdup (address);
  g_task_set_task_data (task, b, (GDestroyNotify) bt_data_free);
  if (bus)
    b->path = device_path (bus, address, NULL);
  if (!bus || !b->path || profile_task || !profile_register (bus)) {
    rfcomm_open (task);
    return;
  }
  profile_task = g_object_ref (task);
  g_dbus_connection_call (bus, BLUEZ, b->path, "org.bluez.Device1", "ConnectProfile",
                          g_variant_new ("(s)", SPP_UUID), NULL, G_DBUS_CALL_FLAGS_NONE, 30000,
                          g_task_get_cancellable (task), on_connect_profile, g_object_ref (task));
}

/* Bluetooth LE: a bridge between a socket pair and the adapter's two characteristics, one written to and one that
 * notifies */

typedef struct {
  GDBusConnection *bus;
  char            *device, *write_path, *notify_path;
  gboolean         write_command;    /* written without a response */
  GSocket         *socket;           /* our end of the pair */
  GSource         *watch;
  guint            changed, gone;
  GQueue           out;              /* GBytes, to write in order */
  gboolean         writing, closed;
  guint            mtu;
} Ble;

static void ble_write_next (Ble *b);

static void
ble_free (Ble *b)
{
  g_clear_object (&b->socket);
  g_free (b->device);
  g_free (b->write_path);
  g_free (b->notify_path);
  g_object_unref (b->bus);
  g_free (b);
}

static void
ble_close (Ble *b)
{
  if (b->closed)
    return;
  b->closed = TRUE;
  if (b->watch) {
    g_source_destroy (b->watch);
    g_clear_pointer (&b->watch, g_source_unref);
  }
  if (b->changed)
    g_dbus_connection_signal_unsubscribe (b->bus, b->changed);
  if (b->gone)
    g_dbus_connection_signal_unsubscribe (b->bus, b->gone);
  b->changed = b->gone = 0;
  g_dbus_connection_call (b->bus, BLUEZ, b->notify_path, "org.bluez.GattCharacteristic1", "StopNotify", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
  g_dbus_connection_call (b->bus, BLUEZ, b->device, "org.bluez.Device1", "Disconnect", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
  g_socket_close (b->socket, NULL);
  g_queue_clear_full (&b->out, (GDestroyNotify) g_bytes_unref);
  if (!b->writing)
    ble_free (b);
}

static void
ble_written (GObject *source, GAsyncResult *result, gpointer data)
{
  Ble *b = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) r = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  b->writing = FALSE;
  if (b->closed) {
    ble_free (b);
    return;
  }
  if (!r) {
    g_debug ("BLE write: %s", error->message);
    ble_close (b);
    return;
  }
  ble_write_next (b);
}

static void
ble_write_next (Ble *b)
{
  g_autoptr (GBytes) chunk = NULL;
  GVariantBuilder opts;

  if (b->writing || b->closed || !(chunk = g_queue_pop_head (&b->out)))
    return;
  b->writing = TRUE;
  g_variant_builder_init (&opts, G_VARIANT_TYPE ("a{sv}"));
  g_variant_builder_add (&opts, "{sv}", "type", g_variant_new_string (b->write_command ? "command" : "request"));
  g_dbus_connection_call (b->bus, BLUEZ, b->write_path, "org.bluez.GattCharacteristic1", "WriteValue",
                          g_variant_new ("(@aya{sv})",
                                         g_variant_new_fixed_array (G_VARIANT_TYPE_BYTE, g_bytes_get_data (chunk, NULL),
                                                                    g_bytes_get_size (chunk), 1), &opts),
                          NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, ble_written, b);
}

/* the app wrote: on to the adapter, in pieces it takes */
static gboolean
ble_readable (GSocket *socket, GIOCondition cond, gpointer data)
{
  Ble *b = data;
  char buf[512];
  gssize n = (cond & G_IO_IN) ? g_socket_receive (socket, buf, sizeof buf, NULL, NULL) : 0;

  if (n <= 0) {
    g_clear_pointer (&b->watch, g_source_unref);
    ble_close (b);
    return G_SOURCE_REMOVE;
  }
  for (gssize at = 0; at < n; at += b->mtu)
    g_queue_push_tail (&b->out, g_bytes_new (buf + at, MIN ((gssize) b->mtu, n - at)));
  ble_write_next (b);
  return G_SOURCE_CONTINUE;
}

static void
ble_notified (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
              GVariant *params, gpointer data)
{
  Ble *b = data;
  const char *which;
  g_autoptr (GVariant) changed = NULL, value = NULL;
  g_autoptr (GVariant) invalidated = NULL;

  g_variant_get (params, "(&s@a{sv}@as)", &which, &changed, &invalidated);
  if (!strcmp (path, b->notify_path) && !strcmp (which, "org.bluez.GattCharacteristic1")
      && (value = g_variant_lookup_value (changed, "Value", G_VARIANT_TYPE_BYTESTRING))) {
    gsize n;
    const guint8 *d = g_variant_get_fixed_array (value, &n, 1);
    if (n)
      g_socket_send (b->socket, (const char *) d, n, NULL, NULL);
  } else if (!strcmp (path, b->device) && !strcmp (which, "org.bluez.Device1")) {
    gboolean connected = TRUE;
    if (g_variant_lookup (changed, "Connected", "b", &connected) && !connected)
      ble_close (b);
  }
}

typedef struct {
  char  *address, *device;
  int    tries;
  guint  timer;
} BleOpen;

static void
ble_open_free (BleOpen *o)
{
  g_clear_handle_id (&o->timer, g_source_remove);
  g_free (o->address);
  g_free (o->device);
  g_free (o);
}

/* finds the serial characteristics among the device's: one that notifies and one written to, in the same service,
 * not one of the standard services (0x1800 and so on, 0x18F0 aside) */
static gboolean
ble_find (GDBusConnection *bus, const char *device, char **write_path, char **notify_path, gboolean *command)
{
  g_autoptr (GVariant) r = g_dbus_connection_call_sync (bus, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager",
                                                        "GetManagedObjects", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 5000,
                                                        NULL, NULL);
  g_autoptr (GVariantIter) objects = NULL;
  g_autoptr (GHashTable) services = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  g_autoptr (GPtrArray) chars = g_ptr_array_new_with_free_func ((GDestroyNotify) g_variant_unref);
  const char *path;
  GVariant *ifaces;
  g_autofree char *prefix = g_strconcat (device, "/", NULL);

  if (!r)
    return FALSE;
  g_variant_get (r, "(a{oa{sa{sv}}})", &objects);
  while (g_variant_iter_next (objects, "{&o@a{sa{sv}}}", &path, &ifaces)) {
    g_autoptr (GVariant) s = g_variant_lookup_value (ifaces, "org.bluez.GattService1", NULL);
    g_autoptr (GVariant) c = g_variant_lookup_value (ifaces, "org.bluez.GattCharacteristic1", NULL);
    const char *uuid = NULL;
    if (g_str_has_prefix (path, prefix)) {
      if (s && g_variant_lookup (s, "UUID", "&s", &uuid))
        g_hash_table_insert (services, g_strdup (path), g_strdup (uuid));
      if (c)
        g_ptr_array_add (chars, g_variant_new ("(s@a{sv})", path, c));
    }
    g_variant_unref (ifaces);
  }
  /* each service: its first notifying characteristic and its first written one */
  GHashTableIter it;
  gpointer key, val;
  int best = -1;
  g_hash_table_iter_init (&it, services);
  while (g_hash_table_iter_next (&it, &key, &val)) {
    const char *spath = key, *suuid = val;
    char *w = NULL, *nfy = NULL;
    gboolean cmd = FALSE;
    int score;
    if (!g_ascii_strncasecmp (suuid, "000018", 6) && g_ascii_strncasecmp (suuid, "000018f0", 8))
      continue;
    for (guint i = 0; i < chars->len; i++) {
      const char *cpath;
      g_autoptr (GVariant) props = NULL;
      g_autofree const char **flags = NULL;
      const char *service = NULL;
      g_variant_get (chars->pdata[i], "(&s@a{sv})", &cpath, &props);
      if (!g_variant_lookup (props, "Service", "&o", &service) || strcmp (service, spath)
          || !g_variant_lookup (props, "Flags", "^a&s", &flags))
        continue;
      gboolean can_notify = g_strv_contains (flags, "notify") || g_strv_contains (flags, "indicate");
      gboolean can_command = g_strv_contains (flags, "write-without-response");
      gboolean can_write = can_command || g_strv_contains (flags, "write");
      if (can_notify && !nfy)
        nfy = g_strdup (cpath);
      if (can_write && !w) {
        w = g_strdup (cpath);
        cmd = can_command;
      }
    }
    score = !w || !nfy ? -1 : uuid_is_serial (suuid) ? 2 : 1;
    if (score > best) {
      best = score;
      g_free (*write_path);
      g_free (*notify_path);
      *write_path = g_steal_pointer (&w);
      *notify_path = g_steal_pointer (&nfy);
      *command = cmd;
    }
    g_free (w);
    g_free (nfy);
  }
  return best > 0;
}

static void
ble_started (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GTask) task = data;
  BleOpen *o = g_task_get_task_data (task);
  GError *error = NULL;
  g_autoptr (GVariant) r = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  Ble *b;
  int fds[2];

  if (!r) {
    g_task_return_error (task, error);
    return;
  }
  if (socketpair (AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, fds) < 0) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_FAILED, "socketpair: %s", g_strerror (errno));
    return;
  }
  b = g_new0 (Ble, 1);
  b->bus = g_object_ref (G_DBUS_CONNECTION (source));
  b->device = g_strdup (o->device);
  b->mtu = 20;
  ble_find (b->bus, o->device, &b->write_path, &b->notify_path, &b->write_command);
  b->socket = g_socket_new_from_fd (fds[1], NULL);
  b->changed = g_dbus_connection_signal_subscribe (b->bus, BLUEZ, "org.freedesktop.DBus.Properties",
                                                   "PropertiesChanged", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                   ble_notified, b, NULL);
  b->watch = g_socket_create_source (b->socket, G_IO_IN | G_IO_HUP | G_IO_ERR, NULL);
  g_source_set_callback (b->watch, (GSourceFunc) (void (*) (void)) ble_readable, b, NULL);
  g_source_attach (b->watch, NULL);
  {
    GIOStream *s = socket_stream (fds[0], &error);
    if (!s) {
      ble_close (b);
      g_task_return_error (task, error);
      return;
    }
    g_task_return_pointer (task, s, g_object_unref);
  }
}

static gboolean
ble_resolved (gpointer data)
{
  GTask *task = data;
  BleOpen *o = g_task_get_task_data (task);
  GDBusConnection *bus = system_bus ();
  g_autoptr (GVariant) r = NULL, v = NULL;
  g_autofree char *w = NULL, *n = NULL;
  gboolean resolved = FALSE, cmd = FALSE;

  o->timer = 0;
  if (g_task_return_error_if_cancelled (task)) {
    g_object_unref (task);
    return G_SOURCE_REMOVE;
  }
  r = g_dbus_connection_call_sync (bus, BLUEZ, o->device, "org.freedesktop.DBus.Properties", "Get",
                                   g_variant_new ("(ss)", "org.bluez.Device1", "ServicesResolved"), NULL,
                                   G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
  if (r) {
    g_variant_get (r, "(v)", &v);
    resolved = g_variant_get_boolean (v);
  }
  if (!resolved) {
    if (++o->tries > 60) {
      g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_TIMED_OUT, _("The adapter's services did not come"));
      g_object_unref (task);
    } else {
      o->timer = g_timeout_add (250, ble_resolved, task);
    }
    return G_SOURCE_REMOVE;
  }
  if (!ble_find (bus, o->device, &w, &n, &cmd)) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED,
                             _("This device has no serial service an OBD adapter has"));
    g_object_unref (task);
    return G_SOURCE_REMOVE;
  }
  g_dbus_connection_call (bus, BLUEZ, n, "org.bluez.GattCharacteristic1", "StartNotify", NULL, NULL,
                          G_DBUS_CALL_FLAGS_NONE, 10000, NULL, ble_started, task);
  return G_SOURCE_REMOVE;
}

static void
ble_connected (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  GError *error = NULL;
  g_autoptr (GVariant) r = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  if (!r) {
    g_task_return_error (task, error);
    g_object_unref (task);
    return;
  }
  ble_resolved (task);
}

static void
open_ble (GTask *task, const char *address)
{
  GDBusConnection *bus = system_bus ();
  BleOpen *o = g_new0 (BleOpen, 1);

  o->address = g_strdup (address);
  g_task_set_task_data (task, o, (GDestroyNotify) ble_open_free);
  if (!bus || !(o->device = device_path (bus, address, NULL))) {
    g_task_return_new_error (task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND,
                             _("Bluetooth does not know %s. Search for it first."), address);
    g_object_unref (task);
    return;
  }
  g_dbus_connection_call (bus, BLUEZ, o->device, "org.bluez.Device1", "Connect", NULL, NULL, G_DBUS_CALL_FLAGS_NONE,
                          30000, g_task_get_cancellable (task), ble_connected, task);
}

/* ---- all of them ---- */

void
obd_link_open (const ObdLinkTarget *target, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  GError *error = NULL;
  GIOStream *s;

  g_task_set_source_tag (task, obd_link_open);
  switch (target->kind) {
  case OBD_LINK_WIFI: {
    g_autoptr (GSocketClient) client = g_socket_client_new ();
    g_socket_client_set_timeout (client, 10);
    g_socket_client_set_enable_proxy (client, FALSE);     /* the adapter is on the car's own network */
    g_socket_client_connect_to_host_async (client, target->address && *target->address ? target->address
                                                                                        : OBD_WIFI_HOST,
                                           target->port ? target->port : OBD_WIFI_PORT, cancellable, on_tcp, task);
    return;
  }
  case OBD_LINK_USB:
    s = open_serial (target->address ? target->address : "/dev/ttyUSB0", target->port ? target->port : OBD_USB_BAUD,
                     &error);
    break;
  case OBD_LINK_BLUETOOTH:
    if (!target->address) {
      error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Choose the adapter first"));
      s = NULL;
      break;
    }
    open_bluetooth (task, target->address);
    g_object_unref (task);
    return;
  case OBD_LINK_BLE:
    if (!target->address) {
      error = g_error_new_literal (G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Choose the adapter first"));
      s = NULL;
      break;
    }
    open_ble (task, target->address);
    return;
  default:
    s = open_demo (&error);
    break;
  }
  if (s)
    g_task_return_pointer (task, s, g_object_unref);
  else
    g_task_return_error (task, error);
  g_object_unref (task);
}

GIOStream *
obd_link_open_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}
