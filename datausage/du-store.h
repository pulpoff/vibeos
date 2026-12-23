/* Data usage's store (du-store.c): bytes per day, per network and per app, received and sent, with the app in front
 * or behind, kept in a file per month in the state directory (/var/lib/vibeos-datausage/2026-12.tsv). Only the
 * months changed since the last flush are written again, each as a whole and in one step (written beside it, then
 * renamed over it), so a crash or a power cut leaves the month as it was or as it is now, never half of it.
 *
 * Besides the apps (desktop ids without ".desktop") a day has these entries:
 *   @total      what the network's interfaces themselves counted (/sys/class/net/IF/statistics), the ground truth
 *   @system     what the system's own processes sent and received (services, the shell, the kernel's sockets)
 *   @vpn        how much of the apps' traffic went through a VPN's interface: it is in the apps' figures, and the
 *               VPN's own carrying of it (in @system, its process's or the kernel's socket) is that much again
 *   @tethering  what the hotspot and tethered devices used, through the phone
 *   @android    the Android apps' (Waydroid's container, behind the phone's NAT)
 *   @other      an app's whose process was gone before it could be told
 * The @total and @vpn figures, and @system's, are all "behind" (background). */
#pragma once

#include <glib.h>

typedef enum {
  DU_NET_MOBILE,
  DU_NET_WIFI,
  DU_NET_WIRED,
  DU_N_NETS
} DuNet;

#define DU_APP_TOTAL     "@total"
#define DU_APP_SYSTEM    "@system"
#define DU_APP_VPN       "@vpn"
#define DU_APP_TETHERING "@tethering"
#define DU_APP_ANDROID   "@android"
#define DU_APP_OTHER     "@other"

/* "mobile", "wifi", "wired" */
const char *du_net_name (DuNet net);
gboolean    du_net_parse (const char *name, DuNet *net);

typedef struct {
  guint64 rx_fg, tx_fg;      /* while the app was in front (its window had the focus, the screen on) */
  guint64 rx_bg, tx_bg;      /* the rest of the time */
} DuCounts;

static inline guint64
du_counts_rx (const DuCounts *c)
{
  return c->rx_fg + c->rx_bg;
}

static inline guint64
du_counts_tx (const DuCounts *c)
{
  return c->tx_fg + c->tx_bg;
}

static inline guint64
du_counts_all (const DuCounts *c)
{
  return c->rx_fg + c->rx_bg + c->tx_fg + c->tx_bg;
}

typedef struct _DuStore DuStore;

/* the store in @dir (made if it is not there); nothing is read until it is needed */
DuStore  *du_store_new   (const char *dir);
void      du_store_free  (DuStore *store);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DuStore, du_store_free)

/* adds bytes to @app's figures on @day for @net. An @app with a tab or a line break in it is refused */
void      du_store_add   (DuStore *store, const GDate *day, DuNet net, const char *app, guint64 rx, guint64 tx,
                          gboolean front);
/* whether something was added since the last flush */
gboolean  du_store_dirty (DuStore *store);
/* writes the months changed since the last flush */
gboolean  du_store_flush (DuStore *store, GError **error);
/* deletes the files of the months before the @keep months up to @today's (12 keeps this month and the 11 before) */
void      du_store_prune (DuStore *store, const GDate *today, guint keep);
/* forgets the months read for a question, but for @today's month and those with changes not flushed yet */
void      du_store_trim  (DuStore *store, const GDate *today);
/* the first day anything was stored for @net, FALSE if there is none */
gboolean  du_store_first_day (DuStore *store, DuNet net, GDate *first);

/* one app's figures on a day: Counts per day from @first to @last (as many as there are days) */
GArray   *du_store_app_days (DuStore *store, DuNet net, const char *app, const GDate *first, const GDate *last);

/* The usage as it is shown, from @first to @last:
 *  @apps   app id -> DuCounts (newly allocated table): the apps and the entries above but @total and @vpn, with
 *          @system made up so that the day's entries add up to what the interfaces counted (when they counted more
 *          than the processes did: the kernel's own traffic, DHCP's raw sockets, headers): each day's @system is the
 *          larger of (@total less everything else) and (@system less @vpn)
 *  @days   DuCounts per day (as many as there are days), the entries' sum
 *  @total  their sum over the whole time */
void      du_store_usage (DuStore *store, DuNet net, const GDate *first, const GDate *last, GHashTable **apps,
                          GArray **days, DuCounts *total);
