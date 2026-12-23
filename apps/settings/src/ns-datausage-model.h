/* Data usage's figures as Settings shows them (ns-datausage-model.c), apart from the pages so the tests can check them:
 * sizes in Android's words, vibeos-datausage's replies (vibeos.DataUsage, datausage/vibeos-datausage.c) read into
 * lists, the chart's running total, a typed data warning. GLib only. */
#pragma once

#include <glib.h>

/* the networks, as vibeos.DataUsage names them */
typedef enum {
  NS_DU_MOBILE,
  NS_DU_WIFI,
  NS_DU_WIRED,
  NS_DU_N_NETS
} NsDuNet;

const char *ns_du_net_name (NsDuNet net);

/* the special entries (the daemon's), besides apps */
#define NS_DU_SYSTEM    "@system"
#define NS_DU_TETHERING "@tethering"
#define NS_DU_ANDROID   "@android"
#define NS_DU_OTHER     "@other"
/* the apps that are not installed any more, together (as Android's "Removed apps") */
#define NS_DU_REMOVED   "@removed"

/* A size as Android's Settings writes it (Formatter.formatFileSize: units of 1000), the number and its unit apart:
 * "4.96" "GB", "26.35" "MB", "800" "MB", "0" "B". Two decimals under 100, none from 100 on; the decimal point the
 * user's (LC_NUMERIC). Newly allocated. */
void   ns_du_size_parts (guint64 bytes, char **number, char **unit);
/* both together: "4.96 GB" (the unit translated, as in Android: "%1$s %2$s") */
char  *ns_du_size (guint64 bytes);

typedef struct {
  char   *id;              /* a desktop id without ".desktop", or one of the entries above */
  guint64 rx_fg, tx_fg;    /* in front */
  guint64 rx_bg, tx_bg;    /* behind */
} NsDuApp;

static inline guint64
ns_du_app_total (const NsDuApp *a)
{
  return a->rx_fg + a->tx_fg + a->rx_bg + a->tx_bg;
}

typedef struct {
  guint64  rx, tx;         /* the whole span's */
  GArray  *apps;           /* NsDuApp, the biggest first */
  GArray  *days;           /* guint64 per day: received and sent */
  GDate    first;          /* the first day's date */
} NsDuUsage;

void       ns_du_usage_free (NsDuUsage *u);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NsDuUsage, ns_du_usage_free)

/* GetUsage's reply, (tta(stttt)a(stt)), read; apps that @installed (a desktop id without ".desktop" -> TRUE if it is
 * installed, NULL: all are) says are gone are added up into one NS_DU_REMOVED, and entries of nothing left out. The
 * apps sorted again, the biggest first. NULL for a reply of another type */
NsDuUsage *ns_du_usage_from_variant (GVariant *reply, gboolean (*installed) (const char *id, gpointer data),
                                     gpointer data);

/* the running total of @days (guint64), up to and with day @upto (an index: today), newly allocated, as many as
 * @upto + 1 */
GArray    *ns_du_cumulative (GArray *days, guint upto);

typedef struct {
  char *first, *last;      /* "YYYY-MM-DD" */
} NsDuCycle;

/* GetCycles' reply, a(ss): NsDuCycle, the current one first; NULL for another type */
GArray    *ns_du_cycles_from_variant (GVariant *reply);
void       ns_du_cycles_free (GArray *cycles);

/* A data warning typed in gigabytes ("2", "2.5", "2,5", " 0.5 "): the bytes (units of 1000, as the sizes are
 * shown), FALSE for anything else, nothing, 0 or more than 100 000 GB */
gboolean   ns_du_parse_gb (const char *text, guint64 *bytes);
/* the warning as it is typed again: "2", "2.5" (the user's decimal point) */
char      *ns_du_gb_text (guint64 bytes);
