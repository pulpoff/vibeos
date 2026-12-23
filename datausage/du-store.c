/* Data usage's store: see du-store.h.
 *
 * A month's file, "YYYY-MM.tsv":
 *   # vibeos-datausage 1
 *   DD <tab> NET <tab> APP <tab> RX-FRONT <tab> TX-FRONT <tab> RX-BEHIND <tab> TX-BEHIND
 * one line per day, network and app that had any bytes, the days in order and each day's lines sorted. A line that
 * does not read is skipped (a hand edit), so is a month whose first line is another version's. */
#include "du-store.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HEADER "# vibeos-datausage 1\n"

static const char *const net_names[DU_N_NETS] = { "mobile", "wifi", "wired" };

const char *
du_net_name (DuNet net)
{
  g_return_val_if_fail (net < DU_N_NETS, NULL);
  return net_names[net];
}

gboolean
du_net_parse (const char *name, DuNet *net)
{
  for (guint i = 0; name && i < DU_N_NETS; i++)
    if (!strcmp (name, net_names[i])) {
      *net = i;
      return TRUE;
    }
  return FALSE;
}

typedef struct {
  GDateYear   year;
  GDateMonth  month;
  GHashTable *days[32];         /* [day of month]: "NET\tAPP" -> DuCounts, or NULL */
  gboolean    dirty;
} Month;

struct _DuStore {
  char       *dir;
  GHashTable *months;           /* year * 100 + month -> Month */
};

static guint
month_key (GDateYear year, GDateMonth month)
{
  return (guint) year * 100 + month;
}

static void
month_free (Month *m)
{
  for (guint i = 0; i < G_N_ELEMENTS (m->days); i++)
    g_clear_pointer (&m->days[i], g_hash_table_unref);
  g_free (m);
}

static char *
month_path (DuStore *store, GDateYear year, GDateMonth month)
{
  g_autofree char *name = g_strdup_printf ("%04u-%02u.tsv", year, month);
  return g_build_filename (store->dir, name, NULL);
}

DuStore *
du_store_new (const char *dir)
{
  DuStore *store = g_new0 (DuStore, 1);
  store->dir = g_strdup (dir);
  store->months = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) month_free);
  return store;
}

void
du_store_free (DuStore *store)
{
  if (!store)
    return;
  g_hash_table_unref (store->months);
  g_free (store->dir);
  g_free (store);
}

static GHashTable *
day_table (Month *m, guint day)
{
  if (!m->days[day])
    m->days[day] = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  return m->days[day];
}

static DuCounts *
counts_for (GHashTable *day, const char *key)
{
  DuCounts *c = g_hash_table_lookup (day, key);
  if (!c) {
    c = g_new0 (DuCounts, 1);
    g_hash_table_insert (day, g_strdup (key), c);
  }
  return c;
}

static gboolean
parse_u64 (const char *s, guint64 *v)
{
  char *end = NULL;
  if (!*s || *s == '-')
    return FALSE;
  errno = 0;
  *v = g_ascii_strtoull (s, &end, 10);
  return errno == 0 && end && !*end;
}

static void
month_read (DuStore *store, Month *m)
{
  g_autofree char *path = month_path (store, m->year, m->month);
  g_autofree char *text = NULL;
  g_autoptr (GError) error = NULL;
  if (!g_file_get_contents (path, &text, NULL, &error)) {
    if (!g_error_matches (error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
      g_warning ("%s: %s", path, error->message);
    return;
  }
  if (!g_str_has_prefix (text, HEADER)) {
    g_warning ("%s: not a file of this version, left alone", path);
    return;
  }
  guint8 days_in = g_date_get_days_in_month (m->month, m->year);
  g_auto (GStrv) lines = g_strsplit (text + strlen (HEADER), "\n", -1);
  for (guint i = 0; lines[i]; i++) {
    if (!*lines[i] || lines[i][0] == '#')
      continue;
    g_auto (GStrv) f = g_strsplit (lines[i], "\t", -1);
    DuNet net;
    guint64 day, v[4];
    if (g_strv_length (f) != 7 || !parse_u64 (f[0], &day) || day < 1 || day > days_in || !du_net_parse (f[1], &net) ||
        !*f[2] || !parse_u64 (f[3], &v[0]) || !parse_u64 (f[4], &v[1]) || !parse_u64 (f[5], &v[2]) ||
        !parse_u64 (f[6], &v[3]))
      continue;
    g_autofree char *key = g_strdup_printf ("%s\t%s", du_net_name (net), f[2]);
    DuCounts *c = counts_for (day_table (m, (guint) day), key);
    c->rx_fg += v[0];
    c->tx_fg += v[1];
    c->rx_bg += v[2];
    c->tx_bg += v[3];
  }
}

static Month *
month_get (DuStore *store, GDateYear year, GDateMonth month)
{
  Month *m = g_hash_table_lookup (store->months, GUINT_TO_POINTER (month_key (year, month)));
  if (m)
    return m;
  m = g_new0 (Month, 1);
  m->year = year;
  m->month = month;
  month_read (store, m);
  g_hash_table_insert (store->months, GUINT_TO_POINTER (month_key (year, month)), m);
  return m;
}

static gboolean
valid_app (const char *app)
{
  return app && *app && !strpbrk (app, "\t\n\r");
}

void
du_store_add (DuStore *store, const GDate *day, DuNet net, const char *app, guint64 rx, guint64 tx, gboolean front)
{
  g_return_if_fail (g_date_valid (day) && net < DU_N_NETS);
  if (!valid_app (app)) {
    g_warning ("app id \"%s\" not stored", app ? app : "(null)");
    return;
  }
  if (!rx && !tx)
    return;
  Month *m = month_get (store, g_date_get_year (day), g_date_get_month (day));
  g_autofree char *key = g_strdup_printf ("%s\t%s", du_net_name (net), app);
  DuCounts *c = counts_for (day_table (m, g_date_get_day (day)), key);
  if (front) {
    c->rx_fg += rx;
    c->tx_fg += tx;
  } else {
    c->rx_bg += rx;
    c->tx_bg += tx;
  }
  m->dirty = TRUE;
}

gboolean
du_store_dirty (DuStore *store)
{
  GHashTableIter it;
  Month *m;
  g_hash_table_iter_init (&it, store->months);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &m))
    if (m->dirty)
      return TRUE;
  return FALSE;
}

static int
compare_strings (gconstpointer a, gconstpointer b)
{
  return strcmp (*(const char *const *) a, *(const char *const *) b);
}

static gboolean
month_write (DuStore *store, Month *m, GError **error)
{
  GString *out = g_string_new (HEADER);
  for (guint d = 1; d < G_N_ELEMENTS (m->days); d++) {
    if (!m->days[d])
      continue;
    guint n = 0;
    g_autofree gpointer keys = g_hash_table_get_keys_as_array (m->days[d], &n);
    qsort (keys, n, sizeof (char *), compare_strings);
    for (guint i = 0; i < n; i++) {
      const char *key = ((char **) keys)[i];
      DuCounts *c = g_hash_table_lookup (m->days[d], key);
      if (!du_counts_all (c))
        continue;
      g_string_append_printf (out, "%02u\t%s\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT "\t%" G_GUINT64_FORMAT
                              "\t%" G_GUINT64_FORMAT "\n", d, key, c->rx_fg, c->tx_fg, c->rx_bg, c->tx_bg);
    }
  }
  g_autofree char *path = month_path (store, m->year, m->month);
  gboolean ok = g_file_set_contents_full (path, out->str, (gssize) out->len,
                                          G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0644, error);
  g_string_free (out, TRUE);
  return ok;
}

gboolean
du_store_flush (DuStore *store, GError **error)
{
  if (g_mkdir_with_parents (store->dir, 0755) < 0) {
    int e = errno;
    g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (e), "%s: %s", store->dir, g_strerror (e));
    return FALSE;
  }
  GHashTableIter it;
  Month *m;
  g_hash_table_iter_init (&it, store->months);
  while (g_hash_table_iter_next (&it, NULL, (gpointer *) &m)) {
    if (!m->dirty)
      continue;
    if (!month_write (store, m, error))
      return FALSE;
    m->dirty = FALSE;
  }
  return TRUE;
}

static int
compare_uint (gconstpointer a, gconstpointer b)
{
  guint x = *(const guint *) a, y = *(const guint *) b;
  return x < y ? -1 : x > y;
}

/* the months there are files for, as year * 100 + month, oldest first */
static GArray *
months_on_disk (DuStore *store)
{
  GArray *found = g_array_new (FALSE, FALSE, sizeof (guint));
  g_autoptr (GDir) dir = g_dir_open (store->dir, 0, NULL);
  const char *name;
  while (dir && (name = g_dir_read_name (dir))) {
    unsigned y, mo;
    char rest[8];
    if (strlen (name) != 11 || sscanf (name, "%4u-%2u.%4s", &y, &mo, rest) != 3 || strcmp (rest, "tsv") ||
        mo < 1 || mo > 12)
      continue;
    guint key = month_key (y, mo);
    g_array_append_val (found, key);
  }
  g_array_sort (found, compare_uint);
  return found;
}

void
du_store_prune (DuStore *store, const GDate *today, guint keep)
{
  /* the oldest month kept: @keep - 1 months before today's */
  int index = (int) g_date_get_year (today) * 12 + (int) g_date_get_month (today) - 1 - (int) MAX (keep, 1u) + 1;
  guint oldest = month_key ((GDateYear) (index / 12), (GDateMonth) (index % 12 + 1));
  g_autoptr (GArray) found = months_on_disk (store);
  for (guint i = 0; i < found->len; i++) {
    guint key = g_array_index (found, guint, i);
    if (key >= oldest)
      continue;
    g_autofree char *path = month_path (store, key / 100, key % 100);
    if (unlink (path) < 0 && errno != ENOENT)
      g_warning ("%s: %s", path, g_strerror (errno));
    g_hash_table_remove (store->months, GUINT_TO_POINTER (key));
  }
}

void
du_store_trim (DuStore *store, const GDate *today)
{
  guint keep = month_key (g_date_get_year (today), g_date_get_month (today));
  GHashTableIter it;
  gpointer key;
  Month *m;
  g_hash_table_iter_init (&it, store->months);
  while (g_hash_table_iter_next (&it, &key, (gpointer *) &m))
    if (!m->dirty && GPOINTER_TO_UINT (key) != keep)
      g_hash_table_iter_remove (&it);
}

/* the day's table, the month read if need be */
static GHashTable *
day_of (DuStore *store, const GDate *day)
{
  Month *m = month_get (store, g_date_get_year (day), g_date_get_month (day));
  return m->days[g_date_get_day (day)];
}

gboolean
du_store_first_day (DuStore *store, DuNet net, GDate *first)
{
  g_autoptr (GArray) found = months_on_disk (store);
  /* and the months only in memory (not flushed yet) */
  GHashTableIter it;
  gpointer key;
  g_hash_table_iter_init (&it, store->months);
  while (g_hash_table_iter_next (&it, &key, NULL)) {
    guint k = GPOINTER_TO_UINT (key);
    g_array_append_val (found, k);
  }
  g_array_sort (found, compare_uint);
  g_autofree char *prefix = g_strdup_printf ("%s\t", du_net_name (net));
  for (guint i = 0; i < found->len; i++) {
    guint k = g_array_index (found, guint, i);
    Month *m = month_get (store, k / 100, k % 100);
    for (guint d = 1; d < G_N_ELEMENTS (m->days); d++) {
      if (!m->days[d])
        continue;
      GHashTableIter di;
      const char *dk;
      DuCounts *c;
      g_hash_table_iter_init (&di, m->days[d]);
      while (g_hash_table_iter_next (&di, (gpointer *) &dk, (gpointer *) &c))
        if (g_str_has_prefix (dk, prefix) && du_counts_all (c)) {
          g_date_clear (first, 1);
          g_date_set_dmy (first, (GDateDay) d, m->month, m->year);
          return TRUE;
        }
    }
  }
  return FALSE;
}

GArray *
du_store_app_days (DuStore *store, DuNet net, const char *app, const GDate *first, const GDate *last)
{
  GArray *out = g_array_new (FALSE, TRUE, sizeof (DuCounts));
  g_autofree char *key = g_strdup_printf ("%s\t%s", du_net_name (net), app);
  for (GDate d = *first; g_date_compare (&d, last) <= 0; g_date_add_days (&d, 1)) {
    GHashTable *t = day_of (store, &d);
    DuCounts *c = t ? g_hash_table_lookup (t, key) : NULL;
    DuCounts v = { 0 };
    if (c)
      v = *c;
    g_array_append_val (out, v);
  }
  return out;
}

static void
add_counts (DuCounts *to, const DuCounts *c)
{
  to->rx_fg += c->rx_fg;
  to->tx_fg += c->tx_fg;
  to->rx_bg += c->rx_bg;
  to->tx_bg += c->tx_bg;
}

/* the larger of a - b and c - d, none below 0 */
static guint64
larger_rest (guint64 a, guint64 b, guint64 c, guint64 d)
{
  guint64 x = a > b ? a - b : 0, y = c > d ? c - d : 0;
  return MAX (x, y);
}

void
du_store_usage (DuStore *store, DuNet net, const GDate *first, const GDate *last, GHashTable **apps, GArray **days,
                DuCounts *total)
{
  GHashTable *sums = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  GArray *series = g_array_new (FALSE, TRUE, sizeof (DuCounts));
  DuCounts all = { 0 };
  g_autofree char *prefix = g_strdup_printf ("%s\t", du_net_name (net));
  gsize plen = strlen (prefix);
  for (GDate d = *first; g_date_compare (&d, last) <= 0; g_date_add_days (&d, 1)) {
    GHashTable *t = day_of (store, &d);
    DuCounts day = { 0 }, measured = { 0 }, system = { 0 }, vpn = { 0 }, iface = { 0 };
    GHashTableIter it;
    const char *key;
    DuCounts *c;
    if (t)
      g_hash_table_iter_init (&it, t);
    while (t && g_hash_table_iter_next (&it, (gpointer *) &key, (gpointer *) &c)) {
      if (strncmp (key, prefix, plen))
        continue;
      const char *app = key + plen;
      if (!strcmp (app, DU_APP_TOTAL)) {
        add_counts (&iface, c);
      } else if (!strcmp (app, DU_APP_VPN)) {
        add_counts (&vpn, c);
      } else if (!strcmp (app, DU_APP_SYSTEM)) {
        add_counts (&system, c);
      } else {
        add_counts (&measured, c);
        DuCounts *s = g_hash_table_lookup (sums, app);
        if (!s) {
          s = g_new0 (DuCounts, 1);
          g_hash_table_insert (sums, g_strdup (app), s);
        }
        add_counts (s, c);
      }
    }
    /* the system's share: what the interfaces counted beyond the apps, or what its own sockets did beyond carrying
     * the apps' VPN traffic, whichever is more; all of it behind */
    DuCounts sys = { 0 };
    sys.rx_bg = larger_rest (du_counts_rx (&iface), du_counts_rx (&measured), du_counts_rx (&system),
                             du_counts_rx (&vpn));
    sys.tx_bg = larger_rest (du_counts_tx (&iface), du_counts_tx (&measured), du_counts_tx (&system),
                             du_counts_tx (&vpn));
    if (du_counts_all (&sys)) {
      DuCounts *s = g_hash_table_lookup (sums, DU_APP_SYSTEM);
      if (!s) {
        s = g_new0 (DuCounts, 1);
        g_hash_table_insert (sums, g_strdup (DU_APP_SYSTEM), s);
      }
      add_counts (s, &sys);
    }
    add_counts (&day, &measured);
    add_counts (&day, &sys);
    add_counts (&all, &day);
    g_array_append_val (series, day);
  }
  if (apps)
    *apps = sums;
  else
    g_hash_table_unref (sums);
  if (days)
    *days = series;
  else
    g_array_unref (series);
  if (total)
    *total = all;
}
