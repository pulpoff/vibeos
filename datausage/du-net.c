/* The phone's network interfaces as data usage sees them: see du-net.h. */
#include "du-net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ETHER_HEADER 14

typedef struct {
  DuIfRole    role;
  DuNet       net;
  const char *down_app;
} Class;

struct _DuIfaces {
  char       *sys_net, *state;
  GHashTable *by_index;       /* ifindex -> DuIface */
  GHashTable *classes;        /* name -> Class: NetworkManager's */
  gboolean    loaded;
  gboolean    count_first;    /* an interface's first reading counts from 0 (since the boot), else from itself */
  gboolean    had_state;      /* the daemon before this one left its readings */
  guint       reads;
};

static void
iface_free (DuIface *i)
{
  g_free (i->name);
  g_free (i);
}

DuIfaces *
du_ifaces_new (const char *sys_net, const char *state, gboolean count_first)
{
  DuIfaces *f = g_new0 (DuIfaces, 1);
  f->count_first = count_first;
  f->sys_net = g_strdup (sys_net);
  f->state = g_strdup (state);
  f->by_index = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) iface_free);
  f->classes = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  return f;
}

void
du_ifaces_free (DuIfaces *f)
{
  if (!f)
    return;
  g_hash_table_unref (f->by_index);
  g_hash_table_unref (f->classes);
  g_free (f->sys_net);
  g_free (f->state);
  g_free (f);
}

static char *
read_line (const char *dir, const char *name, const char *file)
{
  g_autofree char *path = g_build_filename (dir, name, file, NULL);
  char *text = NULL;
  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  return g_strchomp (text);
}

static gboolean
read_u64 (const char *dir, const char *name, const char *file, guint64 *v)
{
  g_autofree char *text = read_line (dir, name, file);
  char *end = NULL;
  if (!text || !*text)
    return FALSE;
  *v = g_ascii_strtoull (text, &end, 10);
  return end && !*end;
}

static gboolean
has (const char *dir, const char *name, const char *file)
{
  g_autofree char *path = g_build_filename (dir, name, file, NULL);
  return g_file_test (path, G_FILE_TEST_EXISTS);
}

/* a lower device of another (a bridge's port, rmnet's IPA device under rmnet_data0, a VLAN's): counted there */
static gboolean
is_lower (const char *dir, const char *name)
{
  g_autofree char *path = g_build_filename (dir, name, NULL);
  g_autoptr (GDir) d = g_dir_open (path, 0, NULL);
  const char *e;
  while (d && (e = g_dir_read_name (d)))
    if (g_str_has_prefix (e, "upper_"))
      return TRUE;
  return FALSE;
}

static gboolean
prefixed (const char *name, const char *const *prefixes)
{
  for (guint i = 0; prefixes[i]; i++)
    if (g_str_has_prefix (name, prefixes[i]))
      return TRUE;
  return FALSE;
}

DuIfRole
du_ifaces_guess (const char *sys_net, const char *name, DuNet *net, const char **down_app)
{
  static const char *const MOBILE[] = { "rmnet", "wwan", "ccmni", "qmapmux", "mhi_hwip", "rev_rmnet", NULL };
  static const char *const VPN[] = { "tun", "tap", "wg", "ipsec", "vti", "nordlynx", "proton", NULL };
  static const char *const WIRED[] = { "eth", "enp", "ens", "eno", "enx", "enu", NULL };
  *down_app = NULL;
  if (!strcmp (name, "lo") || is_lower (sys_net, name))
    return DU_IF_NONE;
  if (g_str_has_prefix (name, "waydroid")) {
    *down_app = DU_APP_ANDROID;
    return DU_IF_DOWNSTREAM;
  }
  g_autofree char *uevent = read_line (sys_net, name, "uevent");
  gboolean wwan = uevent && strstr (uevent, "DEVTYPE=wwan");
  if (has (sys_net, name, "wireless") || has (sys_net, name, "phy80211") ||
      (uevent && strstr (uevent, "DEVTYPE=wlan"))) {
    /* a P2P group's interface (Wi-Fi Direct) is a link between two devices, not the internet */
    if (g_str_has_prefix (name, "p2p"))
      return DU_IF_NONE;
    *net = DU_NET_WIFI;
    return DU_IF_UPLINK;
  }
  if (wwan || prefixed (name, MOBILE)) {
    *net = DU_NET_MOBILE;
    return DU_IF_UPLINK;
  }
  if (prefixed (name, VPN))
    return DU_IF_VPN;
  if (g_str_has_prefix (name, "ppp")) {
    /* a modem's PPP link, or a VPN's: with a modem device in sysfs, the modem's */
    *net = DU_NET_MOBILE;
    return DU_IF_UPLINK;
  }
  if (prefixed (name, WIRED)) {
    *net = DU_NET_WIRED;
    return DU_IF_UPLINK;
  }
  /* usb0 (the developer's link, or a tethering one NetworkManager says is shared), bridges, dummies: nothing */
  return DU_IF_NONE;
}

void
du_ifaces_set_class (DuIfaces *f, const char *name, gboolean known, DuIfRole role, DuNet net, const char *down_app)
{
  if (!known) {
    g_hash_table_remove (f->classes, name);
    return;
  }
  Class *c = g_new0 (Class, 1);
  c->role = role;
  c->net = net;
  c->down_app = down_app;
  g_hash_table_insert (f->classes, g_strdup (name), c);
  /* an interface there now takes it at once */
  GHashTableIter it;
  DuIface *i;
  g_hash_table_iter_init (&it, f->by_index);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &i))
    if (i->present && !strcmp (i->name, name)) {
      i->role = role;
      i->net = net;
      i->down_app = down_app;
    }
}

void
du_ifaces_clear_classes (DuIfaces *f)
{
  g_hash_table_remove_all (f->classes);
}

static void
classify (DuIfaces *f, DuIface *i)
{
  Class *c = g_hash_table_lookup (f->classes, i->name);
  if (c) {
    i->role = c->role;
    i->net = c->net;
    i->down_app = c->down_app;
    return;
  }
  i->role = du_ifaces_guess (f->sys_net, i->name, &i->net, &i->down_app);
}

/* the readings the daemon before this one left: "IFINDEX NAME RX TX RXP TXP" */
static void
load_state (DuIfaces *f)
{
  f->loaded = TRUE;
  g_autofree char *text = NULL;
  if (!f->state || !g_file_get_contents (f->state, &text, NULL, NULL))
    return;
  f->had_state = TRUE;
  g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
  for (guint n = 0; lines[n]; n++) {
    g_auto (GStrv) w = g_strsplit (lines[n], " ", -1);
    if (g_strv_length (w) != 6)
      continue;
    guint32 index = (guint32) g_ascii_strtoull (w[0], NULL, 10);
    if (!index || g_hash_table_contains (f->by_index, GUINT_TO_POINTER (index)))
      continue;
    DuIface *i = g_new0 (DuIface, 1);
    i->ifindex = index;
    i->name = g_strdup (w[1]);
    i->rx = g_ascii_strtoull (w[2], NULL, 10);
    i->tx = g_ascii_strtoull (w[3], NULL, 10);
    i->rx_packets = g_ascii_strtoull (w[4], NULL, 10);
    i->tx_packets = g_ascii_strtoull (w[5], NULL, 10);
    i->read = TRUE;
    g_hash_table_insert (f->by_index, GUINT_TO_POINTER (index), i);
  }
}

static void
save_state (DuIfaces *f)
{
  if (!f->state)
    return;
  GString *s = g_string_new (NULL);
  GHashTableIter it;
  DuIface *i;
  g_hash_table_iter_init (&it, f->by_index);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &i))
    if (i->read && i->present)
      g_string_append_printf (s, "%u %s %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %"
                              G_GUINT64_FORMAT "\n", i->ifindex, i->name, i->rx, i->tx, i->rx_packets, i->tx_packets);
  g_autoptr (GError) error = NULL;
  if (!g_file_set_contents_full (f->state, s->str, (gssize) s->len, G_FILE_SET_CONTENTS_CONSISTENT, 0644, &error))
    g_debug ("%s", error->message);
  g_string_free (s, TRUE);
}

void
du_ifaces_scan (DuIfaces *f)
{
  if (!f->loaded)
    load_state (f);
  GHashTableIter it;
  DuIface *i;
  g_hash_table_iter_init (&it, f->by_index);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &i))
    i->present = FALSE;
  g_autoptr (GDir) d = g_dir_open (f->sys_net, 0, NULL);
  const char *name;
  while (d && (name = g_dir_read_name (d))) {
    guint64 index;
    if (!read_u64 (f->sys_net, name, "ifindex", &index) || !index)
      continue;
    i = g_hash_table_lookup (f->by_index, GUINT_TO_POINTER ((guint32) index));
    if (i && strcmp (i->name, name)) {
      /* the index is another interface's now: what was read of the old one is no use */
      g_hash_table_remove (f->by_index, GUINT_TO_POINTER ((guint32) index));
      i = NULL;
    }
    if (!i) {
      i = g_new0 (DuIface, 1);
      i->ifindex = (guint32) index;
      i->name = g_strdup (name);
      g_hash_table_insert (f->by_index, GUINT_TO_POINTER (i->ifindex), i);
    }
    i->present = TRUE;
    guint64 type = 0;
    i->ether = read_u64 (f->sys_net, name, "type", &type) && type == 1;
    classify (f, i);
  }
}

DuIface *
du_ifaces_lookup (DuIfaces *f, guint32 ifindex)
{
  return g_hash_table_lookup (f->by_index, GUINT_TO_POINTER (ifindex));
}

/* what a counter went up by: all of it if it went down (the interface started again) */
static guint64
went_up (guint64 now, guint64 before)
{
  return now >= before ? now - before : now;
}

GArray *
du_ifaces_read (DuIfaces *f)
{
  GArray *out = g_array_new (FALSE, FALSE, sizeof (DuIfDelta));
  GHashTableIter it;
  DuIface *i;
  g_hash_table_iter_init (&it, f->by_index);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &i)) {
    if (!i->present)
      continue;
    guint64 rx, tx, rxp, txp;
    if (!read_u64 (f->sys_net, i->name, "statistics/rx_bytes", &rx) ||
        !read_u64 (f->sys_net, i->name, "statistics/tx_bytes", &tx) ||
        !read_u64 (f->sys_net, i->name, "statistics/rx_packets", &rxp) ||
        !read_u64 (f->sys_net, i->name, "statistics/tx_packets", &txp))
      continue;
    /* an interface's first reading counts from 0 when it came up after the daemon started, or after the one before
     * it (whose readings it has), or when the daemon started with the boot: what it carried before (the boot's first
     * seconds) is the system's then. A daemon started later (installed, or its readings lost) counts the interfaces
     * that were up from its first reading on: the hours before were never seen */
    gboolean from_zero = !i->read && (f->count_first || f->had_state || f->reads > 0);
    if (!i->read && !from_zero) {
      i->rx = rx;
      i->tx = tx;
      i->rx_packets = rxp;
      i->tx_packets = txp;
    }
    guint64 drx = went_up (rx, i->read ? i->rx : from_zero ? 0 : rx);
    guint64 dtx = went_up (tx, i->read ? i->tx : from_zero ? 0 : tx);
    guint64 drxp = went_up (rxp, i->read ? i->rx_packets : from_zero ? 0 : rxp);
    guint64 dtxp = went_up (txp, i->read ? i->tx_packets : from_zero ? 0 : txp);
    i->rx = rx;
    i->tx = tx;
    i->rx_packets = rxp;
    i->tx_packets = txp;
    i->read = TRUE;
    if (i->role != DU_IF_UPLINK && i->role != DU_IF_DOWNSTREAM)
      continue;
    if (i->ether) {
      drx = drx > drxp * ETHER_HEADER ? drx - drxp * ETHER_HEADER : 0;
      dtx = dtx > dtxp * ETHER_HEADER ? dtx - dtxp * ETHER_HEADER : 0;
    }
    if (!drx && !dtx)
      continue;
    DuIfDelta d = { i, drx, dtx };
    g_array_append_val (out, d);
  }
  f->reads++;
  save_state (f);
  return out;
}

void
du_ifaces_forget_gone (DuIfaces *f)
{
  GHashTableIter it;
  DuIface *i;
  g_hash_table_iter_init (&it, f->by_index);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &i))
    if (!i->present)
      g_hash_table_iter_remove (&it);
}

static DuIface *
by_name (DuIfaces *f, const char *name)
{
  GHashTableIter it;
  DuIface *i;
  g_hash_table_iter_init (&it, f->by_index);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &i))
    if (i->present && !strcmp (i->name, name))
      return i;
  return NULL;
}

gboolean
du_ifaces_primary (DuIfaces *f, const char *proc_net, DuNet *net)
{
  /* the default routes by an uplink, the lowest metric first: a VPN's own default route is not one */
  guint64 best = G_MAXUINT64;
  gboolean found = FALSE;
  g_autofree char *v4 = g_build_filename (proc_net, "route", NULL);
  g_autofree char *text = NULL;
  if (g_file_get_contents (v4, &text, NULL, NULL)) {
    g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
    for (guint n = 1; lines[n]; n++) {
      char name[64];
      unsigned dest, gw, flags, refs, use, metric, mask;
      if (sscanf (lines[n], "%63s %x %x %x %u %u %u %x", name, &dest, &gw, &flags, &refs, &use, &metric, &mask) != 8 ||
          dest || mask)
        continue;
      DuIface *i = by_name (f, name);
      if (i && i->role == DU_IF_UPLINK && metric < best) {
        best = metric;
        *net = i->net;
        found = TRUE;
      }
    }
  }
  if (found)
    return TRUE;
  g_autofree char *v6 = g_build_filename (proc_net, "ipv6_route", NULL);
  g_clear_pointer (&text, g_free);
  if (g_file_get_contents (v6, &text, NULL, NULL)) {
    g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
    for (guint n = 0; lines[n]; n++) {
      g_auto (GStrv) w = g_strsplit_set (g_strstrip (lines[n]), " ", -1);
      GPtrArray *words = g_ptr_array_new ();
      for (guint k = 0; w[k]; k++)
        if (*w[k])
          g_ptr_array_add (words, w[k]);
      /* dest, its length, source, its length, next hop, metric, refs, use, flags, device */
      if (words->len == 10 && !strcmp (words->pdata[0], "00000000000000000000000000000000") &&
          !strcmp (words->pdata[1], "00")) {
        guint64 metric = g_ascii_strtoull (words->pdata[5], NULL, 16);
        DuIface *i = by_name (f, words->pdata[9]);
        if (i && i->role == DU_IF_UPLINK && metric < best) {
          best = metric;
          *net = i->net;
          found = TRUE;
        }
      }
      g_ptr_array_unref (words);
    }
  }
  return found;
}
