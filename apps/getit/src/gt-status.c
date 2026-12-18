/* gt-status: the session's status (gt-pages.h), as Flud's Session status: the speeds, whether peers can reach the
 * port, how many torrents and how many finished, and what went down and up this session. */
#include "gt-pages.h"

#include "gt-client.h"
#include "gt-format.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef struct {
  GtkWidget *page, *speed, *incoming, *count, *finished, *active, *session, *dht, *waiting;
  guint      poll_id;
} Status;

static void
status_free (Status *s)
{
  g_clear_handle_id (&s->poll_id, g_source_remove);
  g_free (s);
}

static void
on_totals (GVariant *t, const GError *error, gpointer data)
{
  Status *s = g_object_get_data (G_OBJECT (data), "gt-status");
  guint32 down = 0, up = 0;
  guint64 downloaded = 0, uploaded = 0;
  int count = 0, finished = 0, active = 0, downloading = 0, port = 0;
  gboolean incoming = FALSE, dht = FALSE;
  const char *waiting = "";

  if (!s || !t)
    return;
  g_variant_lookup (t, "down", "u", &down);
  g_variant_lookup (t, "up", "u", &up);
  g_variant_lookup (t, "downloaded", "t", &downloaded);
  g_variant_lookup (t, "uploaded", "t", &uploaded);
  g_variant_lookup (t, "count", "i", &count);
  g_variant_lookup (t, "finished", "i", &finished);
  g_variant_lookup (t, "active", "i", &active);
  g_variant_lookup (t, "downloading", "i", &downloading);
  g_variant_lookup (t, "port", "i", &port);
  g_variant_lookup (t, "incoming", "b", &incoming);
  g_variant_lookup (t, "dht", "b", &dht);
  g_variant_lookup (t, "waiting", "&s", &waiting);

  g_autofree char *d = gt_format_speed (down), *u = gt_format_speed (up);
  g_autofree char *speed = g_strdup_printf ("↓ %s · ↑ %s", d, u);
  gt_ui_value_row_set (s->speed, speed);
  g_autofree char *in = port <= 0 ? g_strdup (_("Not listening"))
                      : incoming ? g_strdup_printf (_("Peers reach port %d"), port)
                                 : g_strdup_printf (_("No incoming connections on port %d yet"), port);
  gt_ui_value_row_set (s->incoming, in);
  g_autofree char *c = g_strdup_printf ("%d", count), *f = g_strdup_printf ("%d", finished);
  g_autofree char *a = g_strdup_printf (_("%d (%d downloading)"), active, downloading);
  gt_ui_value_row_set (s->count, c);
  gt_ui_value_row_set (s->finished, f);
  gt_ui_value_row_set (s->active, a);
  g_autofree char *dd = gt_format_size (downloaded), *uu = gt_format_size (uploaded);
  g_autofree char *sess = g_strdup_printf ("↓ %s · ↑ %s", dd, uu);
  gt_ui_value_row_set (s->session, sess);
  gt_ui_value_row_set (s->dht, dht ? _("On") : _("Off"));
  gt_ui_value_row_set (s->waiting, g_str_equal (waiting, "wifi") ? _("Waiting for Wi-Fi")
                                   : g_str_equal (waiting, "charger") ? _("Waiting for the charger")
                                   : g_str_equal (waiting, "battery") ? _("Paused: the battery is low")
                                   : _("Running"));
}

static gboolean
on_poll (gpointer data)
{
  Status *s = data;

  if (gtk_widget_get_mapped (s->page))
    gt_client_call_for (G_OBJECT (s->page), "Totals", NULL, on_totals);
  return G_SOURCE_CONTINUE;
}

static GtkWidget *
row (GtkWidget *group, const char *title)
{
  GtkWidget *r = gt_ui_value_row (title, "");
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), r);
  return r;
}

GtkWidget *
gt_status_new (void)
{
  Status *s = g_new0 (Status, 1);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *scroll = spongy_scroll_view_new (), *g;

  gtk_widget_add_css_class (column, "gt-column");
  g = gt_ui_section (column, NULL);
  s->waiting = row (g, _("Session"));
  s->speed = row (g, _("Total speed"));
  s->incoming = row (g, _("Incoming connections"));
  s->dht = row (g, _("DHT"));
  g = gt_ui_section (column, _("Torrents"));
  s->count = row (g, _("Torrents"));
  s->active = row (g, _("Active"));
  s->finished = row (g, _("Finished"));
  g = gt_ui_section (column, _("Transferred"));
  s->session = row (g, _("This session"));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), vibeos_clamp_new (column, 720));
  s->page = gt_ui_page_new (_("Session status"), TRUE, scroll, NULL);
  g_object_set_data_full (G_OBJECT (s->page), "gt-status", s, (GDestroyNotify) status_free);
  s->poll_id = g_timeout_add_seconds (1, on_poll, s);
  gt_client_call_for (G_OBJECT (s->page), "Totals", NULL, on_totals);
  return s->page;
}
