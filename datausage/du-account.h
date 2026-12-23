/* One reading's traffic into the store (du-account.c): what the kernel's counters (du-bpf.h) and the interfaces
 * (du-net.h) counted since the last reading, put on @day.
 *
 *  - The sockets' traffic on an uplink is their app's on its network (front if the app is @front_app, the app whose
 *    window has the focus with the screen on), the system's included.
 *  - Through a VPN it is their app's on the network the VPN goes out by (@primary), and @vpn's too (du-store.h).
 *  - On a downstream interface (the hotspot, Waydroid's bridge) the phone's own sockets talk to the devices or the
 *    container (DHCP, DNS, adb): that is not internet traffic and is left out. What the interface carried besides is
 *    others' traffic through the phone: @tethering's or @android's on @primary, what came in on the interface sent
 *    out (its "rx" is the uplink's "tx").
 *  - Each uplink's own count is its network's @total. */
#pragma once

#include "du-net.h"
#include "du-store.h"

#include <gio/gio.h>

/* the app the traffic of control group @cgroup and process @pid is (du_apps_resolve), never NULL */
typedef const char *(*DuResolve) (guint64 cgroup, guint32 pid, gpointer data);

void du_account (DuStore *store, const GDate *day, GArray *counts, GArray *deltas, DuIfaces *ifaces,
                 gboolean have_primary, DuNet primary, const char *front_app, DuResolve resolve, gpointer data);
