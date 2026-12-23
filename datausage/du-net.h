/* The phone's network interfaces as data usage sees them (du-net.c): which network each one is, and what each one
 * counted itself (/sys/class/net/IF/statistics), the ground truth the apps' figures are checked against.
 *
 *  - an uplink: mobile data (a modem's IP interface: NetworkManager's modem device, or rmnet*, wwan*, ccmni*), Wi-Fi
 *    (a wireless interface as a client) or wired (Ethernet, USB Ethernet);
 *  - a VPN (tun*, wg*, ppp* that no modem has): the apps' traffic through it is theirs, on the network it goes out by;
 *  - downstream: the phone carries others' traffic through it and out by the uplink: the hotspot (Wi-Fi in access
 *    point mode, NetworkManager's "shared" connections: USB tethering) is @tethering, Waydroid's bridge @android;
 *  - none of these (the loopback, the developer's USB link, a bridge's or rmnet's lower device, whose traffic is its
 *    upper one's): not counted.
 * NetworkManager's word decides where it has one (du_net_set_class); the names and sysfs decide the rest.
 *
 * An Ethernet-framed interface (Wi-Fi's too) counts each packet's 14-byte header, which no other count has: it is
 * taken off. The counters start again from 0 when an interface comes back (the Wi-Fi's module reloaded): a counter
 * lower than before is new. What was last read is kept in a file (in /run, for this boot only), so a restarted daemon
 * neither counts again what the one before it did nor loses what came between. */
#pragma once

#include <glib.h>

#include "du-store.h"

typedef enum {
  DU_IF_NONE,
  DU_IF_UPLINK,
  DU_IF_VPN,
  DU_IF_DOWNSTREAM,
} DuIfRole;

typedef struct {
  guint32     ifindex;
  char       *name;
  DuIfRole    role;
  DuNet       net;          /* an uplink's network */
  const char *down_app;     /* downstream: DU_APP_TETHERING or DU_APP_ANDROID */
  gboolean    ether;        /* Ethernet framing */
  gboolean    present;      /* still in /sys/class/net */
  /* the counters last read, and whether there were any */
  guint64     rx, tx, rx_packets, tx_packets;
  gboolean    read;
} DuIface;

/* what one interface counted since the last read: bytes without the link's headers */
typedef struct {
  DuIface *iface;
  guint64  rx, tx;
} DuIfDelta;

typedef struct _DuIfaces DuIfaces;

/* @sys_net: "/sys/class/net"; @state: the file the last readings are kept in (NULL: none); @count_first: an
 * interface first seen counts what it carried since it came up (the daemon starts with the boot), else only from
 * then on */
DuIfaces *du_ifaces_new       (const char *sys_net, const char *state, gboolean count_first);
void      du_ifaces_free      (DuIfaces *ifaces);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DuIfaces, du_ifaces_free)
/* NetworkManager's word on interface @name: replaces what was said before; DU_IF_NONE with @known FALSE takes it back */
void      du_ifaces_set_class (DuIfaces *ifaces, const char *name, gboolean known, DuIfRole role, DuNet net,
                               const char *down_app);
/* forgets everything NetworkManager said (it went away, or says everything again) */
void      du_ifaces_clear_classes (DuIfaces *ifaces);
/* the interfaces there now, from sysfs; those gone stay (with their last readings) until du_ifaces_forget_gone */
void      du_ifaces_scan      (DuIfaces *ifaces);
/* the interface with @ifindex (gone or not), or NULL */
DuIface  *du_ifaces_lookup    (DuIfaces *ifaces, guint32 ifindex);
/* reads every interface's counters: what each counted since the last read (DuIfDelta, the uplinks' and the
 * downstream ones'), and keeps the readings in the state file */
GArray   *du_ifaces_read      (DuIfaces *ifaces);
void      du_ifaces_forget_gone (DuIfaces *ifaces);
/* the network the default route goes out by now (IPv4's, else IPv6's): FALSE when there is none */
gboolean  du_ifaces_primary   (DuIfaces *ifaces, const char *proc_net, DuNet *net);

/* what an interface is by its name and sysfs alone (exposed for the tests) */
DuIfRole  du_ifaces_guess     (const char *sys_net, const char *name, DuNet *net, const char **down_app);
