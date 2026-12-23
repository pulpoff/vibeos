/* Data usage's figures as Settings shows them: see ns-datausage-model.h. */
#include "ns-datausage-model.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <stdio.h>
#include <string.h>

static const char *const net_names[NS_DU_N_NETS] = { "mobile", "wifi", "wired" };

const char *
ns_du_net_name (NsDuNet net)
{
  g_return_val_if_fail (net < NS_DU_N_NETS, NULL);
  return net_names[net];
}

/* ---- sizes ---- */

void
ns_du_size_parts (guint64 bytes, char **number, char **unit)
{
  /* Android's units (Formatter.formatBytes): up one as soon as the figure is over 900 of them */
  static const char *const units[] = {
    /* TRANSLATORS: the units of a size, as Android writes them: bytes, kilobytes (1000 bytes), megabytes, ... */
    NC_ ("size", "B"), NC_ ("size", "kB"), NC_ ("size", "MB"), NC_ ("size", "GB"), NC_ ("size", "TB"),
    NC_ ("size", "PB"),
  };
  double v = (double) bytes;
  guint u = 0;
  while (v > 900 && u + 1 < G_N_ELEMENTS (units)) {
    v /= 1000;
    u++;
  }
  /* whole bytes, and no decimals from 100 on; two below */
  *number = g_strdup_printf (u == 0 || v >= 100 ? "%.0f" : "%.2f", v);
  *unit = g_strdup (g_dpgettext2 (NULL, "size", units[u]));
}

char *
ns_du_size (guint64 bytes)
{
  g_autofree char *number = NULL, *unit = NULL;
  ns_du_size_parts (bytes, &number, &unit);
  /* TRANSLATORS: a size: the number, then its unit ("4.96 GB"), as Android's fileSizeSuffix */
  return g_strdup_printf (C_ ("size", "%1$s %2$s"), number, unit);
}

/* ---- the daemon's replies ---- */

void
ns_du_usage_free (NsDuUsage *u)
{
  if (!u)
    return;
  for (guint i = 0; u->apps && i < u->apps->len; i++)
    g_free (g_array_index (u->apps, NsDuApp, i).id);
  g_clear_pointer (&u->apps, g_array_unref);
  g_clear_pointer (&u->days, g_array_unref);
  g_free (u);
}

static int
by_total (gconstpointer a, gconstpointer b)
{
  const NsDuApp *x = a, *y = b;
  guint64 p = ns_du_app_total (x), q = ns_du_app_total (y);
  return p > q ? -1 : p < q ? 1 : strcmp (x->id, y->id);
}

static gboolean
parse_day (const char *s, GDate *d)
{
  unsigned y, m, day;
  if (!s || strlen (s) != 10 || sscanf (s, "%4u-%2u-%2u", &y, &m, &day) != 3 ||
      !g_date_valid_dmy ((GDateDay) day, (GDateMonth) m, (GDateYear) y))
    return FALSE;
  g_date_clear (d, 1);
  g_date_set_dmy (d, (GDateDay) day, (GDateMonth) m, (GDateYear) y);
  return TRUE;
}

NsDuUsage *
ns_du_usage_from_variant (GVariant *reply, gboolean (*installed) (const char *id, gpointer data), gpointer data)
{
  if (!reply || !g_variant_is_of_type (reply, G_VARIANT_TYPE ("(tta(stttt)a(stt))")))
    return NULL;
  NsDuUsage *u = g_new0 (NsDuUsage, 1);
  u->apps = g_array_new (FALSE, TRUE, sizeof (NsDuApp));
  u->days = g_array_new (FALSE, TRUE, sizeof (guint64));
  g_date_clear (&u->first, 1);
  g_autoptr (GVariantIter) apps = NULL, days = NULL;
  g_variant_get (reply, "(tta(stttt)a(stt))", &u->rx, &u->tx, &apps, &days);
  NsDuApp removed = { NULL };
  const char *id;
  NsDuApp a;
  while (g_variant_iter_next (apps, "(&stttt)", &id, &a.rx_fg, &a.tx_fg, &a.rx_bg, &a.tx_bg)) {
    if (!ns_du_app_total (&a))
      continue;
    if (id[0] != '@' && installed && !installed (id, data)) {
      removed.rx_fg += a.rx_fg;
      removed.tx_fg += a.tx_fg;
      removed.rx_bg += a.rx_bg;
      removed.tx_bg += a.tx_bg;
      continue;
    }
    a.id = g_strdup (id);
    g_array_append_val (u->apps, a);
  }
  if (ns_du_app_total (&removed)) {
    removed.id = g_strdup (NS_DU_REMOVED);
    g_array_append_val (u->apps, removed);
  }
  g_array_sort (u->apps, by_total);
  const char *day;
  guint64 rx, tx;
  while (g_variant_iter_next (days, "(&stt)", &day, &rx, &tx)) {
    if (u->days->len == 0)
      parse_day (day, &u->first);
    guint64 all = rx + tx;
    g_array_append_val (u->days, all);
  }
  return u;
}

GArray *
ns_du_cumulative (GArray *days, guint upto)
{
  GArray *out = g_array_new (FALSE, TRUE, sizeof (guint64));
  guint64 sum = 0;
  for (guint i = 0; days && i < days->len && i <= upto; i++) {
    sum += g_array_index (days, guint64, i);
    g_array_append_val (out, sum);
  }
  return out;
}

GArray *
ns_du_cycles_from_variant (GVariant *reply)
{
  if (!reply || !g_variant_is_of_type (reply, G_VARIANT_TYPE ("(a(ss))")))
    return NULL;
  GArray *out = g_array_new (FALSE, TRUE, sizeof (NsDuCycle));
  g_autoptr (GVariantIter) it = NULL;
  const char *a, *z;
  g_variant_get (reply, "(a(ss))", &it);
  while (g_variant_iter_next (it, "(&s&s)", &a, &z)) {
    GDate d;
    if (!parse_day (a, &d) || !parse_day (z, &d))
      continue;
    NsDuCycle c = { g_strdup (a), g_strdup (z) };
    g_array_append_val (out, c);
  }
  return out;
}

void
ns_du_cycles_free (GArray *cycles)
{
  for (guint i = 0; cycles && i < cycles->len; i++) {
    g_free (g_array_index (cycles, NsDuCycle, i).first);
    g_free (g_array_index (cycles, NsDuCycle, i).last);
  }
  if (cycles)
    g_array_unref (cycles);
}

/* ---- the data warning, typed ---- */

#define GB 1000000000.0

gboolean
ns_du_parse_gb (const char *text, guint64 *bytes)
{
  if (!text)
    return FALSE;
  g_autofree char *s = g_strstrip (g_strdup (text));
  /* digits with one decimal point or comma, whichever the keyboard gave */
  guint dots = 0, digits = 0;
  for (char *p = s; *p; p++) {
    if (*p == ',' || *p == '.') {
      *p = '.';
      dots++;
    } else if (g_ascii_isdigit (*p)) {
      digits++;
    } else {
      return FALSE;
    }
  }
  if (!digits || dots > 1 || strlen (s) > 12)
    return FALSE;
  double v = g_ascii_strtod (s, NULL);
  if (v <= 0 || v > 100000)
    return FALSE;
  guint64 b = (guint64) (v * GB + 0.5);
  if (!b)
    return FALSE;
  *bytes = b;
  return TRUE;
}

char *
ns_du_gb_text (guint64 bytes)
{
  char buf[G_ASCII_DTOSTR_BUF_SIZE];
  /* at most three decimals (a megabyte), the zeros at the end left off */
  g_ascii_formatd (buf, sizeof (buf), "%.3f", (double) bytes / GB);
  char *dot = strchr (buf, '.');
  if (dot) {
    char *end = buf + strlen (buf) - 1;
    while (end > dot && *end == '0')
      *end-- = '\0';
    if (end == dot)
      *end = '\0';
  }
  const char *point = localeconv ()->decimal_point;
  dot = strchr (buf, '.');
  if (!dot || !point || !strcmp (point, "."))
    return g_strdup (buf);
  *dot = '\0';
  return g_strconcat (buf, point, dot + 1, NULL);
}
