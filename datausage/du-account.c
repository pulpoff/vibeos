/* One reading's traffic into the store: see du-account.h. */
#include "du-account.h"
#include "du-bpf.h"

#include <string.h>

typedef struct {
  guint64 rx, tx;
} Pair;

void
du_account (DuStore *store, const GDate *day, GArray *counts, GArray *deltas, DuIfaces *ifaces, gboolean have_primary,
            DuNet primary, const char *front_app, DuResolve resolve, gpointer data)
{
  /* the phone's own sockets on each downstream interface, taken off what the interface carried */
  g_autoptr (GHashTable) local = g_hash_table_new_full (NULL, NULL, NULL, g_free);
  for (guint n = 0; counts && n < counts->len; n++) {
    DuBpfCount *c = &g_array_index (counts, DuBpfCount, n);
    DuIface *i = du_ifaces_lookup (ifaces, c->ifindex);
    if (!i || (!c->rx_bytes && !c->tx_bytes))
      continue;
    switch (i->role) {
    case DU_IF_UPLINK:
    case DU_IF_VPN: {
      DuNet net = i->net;
      if (i->role == DU_IF_VPN) {
        if (!have_primary)
          continue;
        net = primary;
      }
      const char *app = resolve (c->cgroup, c->pid, data);
      gboolean front = front_app && *front_app && !strcmp (app, front_app);
      du_store_add (store, day, net, app, c->rx_bytes, c->tx_bytes, front);
      if (i->role == DU_IF_VPN)
        du_store_add (store, day, net, DU_APP_VPN, c->rx_bytes, c->tx_bytes, FALSE);
      break;
    }
    case DU_IF_DOWNSTREAM: {
      Pair *p = g_hash_table_lookup (local, i);
      if (!p) {
        p = g_new0 (Pair, 1);
        g_hash_table_insert (local, i, p);
      }
      p->rx += c->rx_bytes;
      p->tx += c->tx_bytes;
      break;
    }
    case DU_IF_NONE:
      break;
    }
  }
  for (guint n = 0; deltas && n < deltas->len; n++) {
    DuIfDelta *d = &g_array_index (deltas, DuIfDelta, n);
    DuIface *i = d->iface;
    if (i->role == DU_IF_UPLINK) {
      du_store_add (store, day, i->net, DU_APP_TOTAL, d->rx, d->tx, FALSE);
    } else if (i->role == DU_IF_DOWNSTREAM && have_primary && i->down_app) {
      Pair *p = g_hash_table_lookup (local, i);
      guint64 in = d->rx > (p ? p->rx : 0) ? d->rx - (p ? p->rx : 0) : 0;
      guint64 out = d->tx > (p ? p->tx : 0) ? d->tx - (p ? p->tx : 0) : 0;
      /* what came in from the devices went out by the uplink, and the other way */
      du_store_add (store, day, primary, i->down_app, out, in, FALSE);
    }
  }
}
