/* obd2-simd: the app's simulated ELM327 adapter and car (obd-sim.h), served as a real adapter is reached, for trying
 * the app and its connection settings without a car:
 *
 *   obd2-simd [--port 35000]            over TCP on 127.0.0.1, as a Wi-Fi adapter (the app's Wi-Fi: that address)
 *   obd2-simd --pty                     on a pseudo-terminal, as a USB adapter: its path is printed (the app's USB)
 *
 * --protocol N (the car's bus, as AT SP numbers it: 6 CAN 11-bit 500k, 3 ISO 9141-2 ...), --delay MS (a slow
 * adapter), --clone (a cheap copy), --padded (CAN frames of eight bytes), --no-codes, --no-transmission. Each TCP
 * connection gets a car of its own, its drive starting then. */
#define _GNU_SOURCE   /* posix_openpt, ptsname */

#include "obd-link.h"
#include "obd-sim.h"

#include <fcntl.h>
#include <gio/gio.h>
#include <gio/gunixinputstream.h>
#include <gio/gunixoutputstream.h>
#include <stdio.h>
#include <stdlib.h>
#include <termios.h>
#include <unistd.h>

static ObdSimOptions options = { .transmission = TRUE };

static gboolean
on_incoming (GSocketService *service, GSocketConnection *connection, GObject *source, gpointer data)
{
  g_print ("connected\n");
  obd_sim_serve (obd_sim_new (&options), G_IO_STREAM (connection));
  return TRUE;
}

static int
serve_pty (void)
{
  int master = posix_openpt (O_RDWR | O_NOCTTY | O_CLOEXEC), slave;
  struct termios t;
  const char *name;
  GIOStream *stream;

  if (master < 0 || grantpt (master) < 0 || unlockpt (master) < 0 || !(name = ptsname (master))) {
    perror ("obd2-simd: a pseudo-terminal");
    return 1;
  }
  /* kept open here, so the app closing its end is not the end of the terminal; raw, with no echo of its own */
  slave = open (name, O_RDWR | O_NOCTTY | O_CLOEXEC);
  if (slave < 0 || tcgetattr (slave, &t) < 0) {
    perror ("obd2-simd: the terminal's other end");
    return 1;
  }
  cfmakeraw (&t);
  tcsetattr (slave, TCSANOW, &t);
  stream = g_simple_io_stream_new (g_unix_input_stream_new (master, TRUE), g_unix_output_stream_new (master, FALSE));
  obd_sim_serve (obd_sim_new (&options), stream);
  g_object_unref (stream);
  g_print ("%s\n", name);
  return 0;
}

int
main (int argc, char **argv)
{
  g_autoptr (GMainLoop) loop = g_main_loop_new (NULL, FALSE);
  int port = 35000, protocol = 0, delay = 0;
  gboolean pty = FALSE, clone = FALSE, padded = FALSE, no_codes = FALSE, no_transmission = FALSE;
  GOptionEntry entries[] = {
    { "port", 0, 0, G_OPTION_ARG_INT, &port, "The TCP port (35000)", "PORT" },
    { "pty", 0, 0, G_OPTION_ARG_NONE, &pty, "On a pseudo-terminal, not TCP", NULL },
    { "protocol", 0, 0, G_OPTION_ARG_INT, &protocol, "The car's bus, as AT SP numbers it (6)", "N" },
    { "delay", 0, 0, G_OPTION_ARG_INT, &delay, "Each reply's wait beyond the usual", "MS" },
    { "clone", 0, 0, G_OPTION_ARG_NONE, &clone, "A cheap copy (v2.1)", NULL },
    { "padded", 0, 0, G_OPTION_ARG_NONE, &padded, "CAN frames of eight bytes", NULL },
    { "no-codes", 0, 0, G_OPTION_ARG_NONE, &no_codes, "A car with no trouble codes", NULL },
    { "no-transmission", 0, 0, G_OPTION_ARG_NONE, &no_transmission, "The engine's ECU alone", NULL },
    { NULL }
  };
  g_autoptr (GOptionContext) context = g_option_context_new ("- a simulated ELM327 adapter and car");
  g_autoptr (GError) error = NULL;

  g_option_context_add_main_entries (context, entries, NULL);
  if (!g_option_context_parse (context, &argc, &argv, &error)) {
    g_printerr ("obd2-simd: %s\n", error->message);
    return 2;
  }
  options = (ObdSimOptions) { .protocol = protocol, .transmission = !no_transmission, .delay_ms = delay,
                              .padded = padded, .no_codes = no_codes, .clone = clone };
  setvbuf (stdout, NULL, _IOLBF, 0);
  if (pty) {
    if (serve_pty ())
      return 1;
  } else {
    GSocketService *service = g_socket_service_new ();
    /* this machine's own only */
    g_autoptr (GSocketAddress) where = g_inet_socket_address_new_from_string ("127.0.0.1", port);
    if (!g_socket_listener_add_address (G_SOCKET_LISTENER (service), where, G_SOCKET_TYPE_STREAM,
                                        G_SOCKET_PROTOCOL_TCP, NULL, NULL, &error)) {
      g_printerr ("obd2-simd: port %d: %s\n", port, error->message);
      return 1;
    }
    g_signal_connect (service, "incoming", G_CALLBACK (on_incoming), NULL);
    g_print ("listening on 127.0.0.1 port %d\n", port);
  }
  g_main_loop_run (loop);
  return 0;
}
