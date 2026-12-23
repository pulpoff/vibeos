/* A podcast's page while its episodes download, on a headless weston (run-ui.sh), as the owner's S10e had it: a
 * podcast of 1200 episodes, its page scrolled far down, an episode in view downloading.
 *
 * - The download's progress redraws its row's ring and nothing else: the list is not asked for again (no store
 *   signal, no change to its items), no row is bound again or has its icon set again, and the page stays where it was
 *   scrolled to. The download's start and end change that row, and the list stays as it was.
 * - Covers: a picture still loading is not loaded again by its row's updates, it is decoded once however often it is
 *   asked for, and its small copy is kept on disk; covers asked for and let go at once (a list flung past them) are
 *   never decoded. */
#include "../src/pod-feed.h"
#include "../src/pod-net.h"
#include "../src/pod-parse.h"
#include "../src/pod-refresh.h"
#include "../src/pod-settings.h"
#include "../src/pod-store.h"
#include "../src/pod-widgets.h"
#include "../src/pod-window.h"

#include <cairo.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

#define EPISODES 1200

static GtkWidget *window;
static gint64 feed_id;

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
draw_picture (const char *path, int size, double hue)
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, size, size);
  cairo_t *cr = cairo_create (surface);

  cairo_set_source_rgb (cr, 0.2 + 0.6 * hue, 0.3, 0.8 - 0.6 * hue);
  cairo_paint (cr);
  cairo_arc (cr, size * 0.7, size * 0.3, size * 0.15, 0, 2 * G_PI);
  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_fill (cr);
  g_assert_cmpint (cairo_surface_write_to_png (surface, path), ==, CAIRO_STATUS_SUCCESS);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static gint64
add_big_podcast (void)
{
  g_autoptr (GString) xml = g_string_new (NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (PodParsed) parsed = NULL;
  const char *url = "https://example.org/big.xml", *image = "https://example.org/big.png";
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  g_string_append_printf (xml,
                          "<rss version=\"2.0\" xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\"><channel>"
                          "<title>The Rest of It</title><itunes:author>Two Hosts</itunes:author>"
                          "<description>Politics, every day.</description><itunes:image href=\"%s\"/>",
                          image);
  for (int n = 0; n < EPISODES; n++)
    {
      g_autoptr (GDateTime) date = g_date_time_new_from_unix_utc (now - (gint64) n * 86400);
      g_autofree char *rfc = g_date_time_format (date, "%a, %d %b %Y %H:%M:%S +0000");

      g_string_append_printf (xml,
                              "<item><title>%d. A question about the state of things, and a long answer to it</title>"
                              "<guid>big-%d</guid><pubDate>%s</pubDate><itunes:duration>%d:00</itunes:duration>"
                              "<enclosure url=\"https://example.org/audio/%d.mp3\" length=\"%d\" type=\"audio/mpeg\"/>"
                              "</item>",
                              EPISODES - n, n, rfc, 40 + n % 30, n, 50 * 1000 * 1000);
    }
  g_string_append (xml, "</channel></rss>");
  parsed = pod_feed_parse (xml->str, xml->len, url, &error);
  g_assert_no_error (error);
  {
    g_autofree char *path = pod_net_image_path (image);

    draw_picture (path, 600, 0.3);
  }
  return pod_subscribe (url, parsed);
}

static GtkWidget *
find_list (GtkWidget *widget)
{
  if (GTK_IS_LIST_VIEW (widget) && gtk_widget_has_css_class (widget, "pod-feed-list") && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_list (child);

      if (found)
        return found;
    }
  return NULL;
}

static PodEpisodeRow *
row_under (GtkWidget *widget)
{
  if (POD_IS_EPISODE_ROW (widget))
    return POD_EPISODE_ROW (widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      PodEpisodeRow *row = row_under (child);

      if (row)
        return row;
    }
  return NULL;
}

/* the row in view showing an episode: the one in the middle of the list's view */
static PodEpisodeRow *
row_in_view (GtkWidget *list)
{
  int h = gtk_widget_get_height (list);

  for (GtkWidget *cell = gtk_widget_get_first_child (list); cell; cell = gtk_widget_get_next_sibling (cell))
    {
      PodEpisodeRow *row = row_under (cell);
      graphene_point_t p;

      if (!row || !pod_episode_row_get_episode (row) || !gtk_widget_get_mapped (GTK_WIDGET (row)))
        continue;
      if (gtk_widget_compute_point (GTK_WIDGET (row), list, &GRAPHENE_POINT_INIT (0, 0), &p) && p.y > h / 3.0
          && p.y < h * 2 / 3.0)
        return row;
    }
  return NULL;
}

static PodEpisodeRow *
row_of (GtkWidget *list, PodEpisode *episode)
{
  for (GtkWidget *cell = gtk_widget_get_first_child (list); cell; cell = gtk_widget_get_next_sibling (cell))
    {
      PodEpisodeRow *row = row_under (cell);

      if (row && pod_episode_row_get_episode (row) == episode)
        return row;
    }
  return NULL;
}

typedef struct {
  guint items, store, icons, changed, progress;
} Seen;

static void
count_items (GListModel *model, guint position, guint removed, guint added, Seen *seen)
{
  seen->items++;
}

static void
count_store (PodStore *store, Seen *seen)
{
  seen->store++;
}

static void
count_icon (GObject *image, GParamSpec *pspec, Seen *seen)
{
  seen->icons++;
}

static void
count_changed (PodEpisode *episode, Seen *seen)
{
  seen->changed++;
}

static void
count_progress (PodEpisode *episode, Seen *seen)
{
  seen->progress++;
}

static void
watch_icons (GtkWidget *widget, Seen *seen)
{
  if (GTK_IS_IMAGE (widget))
    g_signal_connect (widget, "notify::icon-name", G_CALLBACK (count_icon), seen);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    watch_icons (child, seen);
}

static void
test_progress (void)
{
  PodStore *store = pod_store_get_default ();
  GtkWidget *list;
  GtkAdjustment *adjustment;
  GListModel *model;
  PodEpisodeRow *row;
  PodEpisode *episode;
  Seen seen = { 0 };
  double value;

  pod_window_open_feed (window, feed_id);
  pump (1500);
  list = find_list (window);
  g_assert_nonnull (list);
  adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (gtk_widget_get_ancestor (list,
                                                                                             SPONGY_TYPE_SCROLL_VIEW)));
  model = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (list)));
  g_assert_cmpuint (g_list_model_get_n_items (model), ==, EPISODES + 1);
  /* far down, as the owner was */
  gtk_adjustment_set_value (adjustment, gtk_adjustment_get_upper (adjustment) * 0.6);
  pump (800);
  value = gtk_adjustment_get_value (adjustment);
  g_assert_cmpfloat (value, >, 10000);
  row = row_in_view (list);
  g_assert_nonnull (row);
  episode = g_object_ref (pod_episode_row_get_episode (row));
  g_assert_cmpfloat (pod_episode_row_get_ring (row), <, 0);

  g_signal_connect (model, "items-changed", G_CALLBACK (count_items), &seen);
  g_signal_connect (store, "episodes-changed", G_CALLBACK (count_store), &seen);
  g_signal_connect (store, "queue-changed", G_CALLBACK (count_store), &seen);
  g_signal_connect (store, "feeds-changed", G_CALLBACK (count_store), &seen);
  g_signal_connect (episode, "changed", G_CALLBACK (count_changed), &seen);
  g_signal_connect (episode, "progress-changed", G_CALLBACK (count_progress), &seen);
  watch_icons (list, &seen);

  /* it starts (the downloader's states, without the network): its row changes, the list stays */
  pod_store_set_download (store, episode, POD_DOWNLOAD_QUEUED, NULL, 0, NULL);
  pod_store_set_download (store, episode, POD_DOWNLOAD_RUNNING, NULL, 0, NULL);
  pump (600);
  g_assert_cmpuint (seen.items, ==, 0);
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, value);
  g_assert_true (row_of (list, episode) == row);
  g_assert_cmpfloat (pod_episode_row_get_ring (row), ==, 0);
  /* its end button became Cancel: set once */
  g_assert_cmpuint (seen.icons, ==, 1);

  /* its progress, as the downloader tells it: the ring alone */
  memset (&seen, 0, sizeof seen);
  for (int i = 1; i <= 400; i++)
    {
      pod_store_set_progress (store, episode, i / 400.0);
      if (i % 8 == 0)
        pump (4);
    }
  pump (300);
  g_assert_cmpuint (seen.items, ==, 0);
  g_assert_cmpuint (seen.store, ==, 0);
  g_assert_cmpuint (seen.icons, ==, 0);
  g_assert_cmpuint (seen.changed, ==, 0);
  /* a percent at a time: what shows */
  g_assert_cmpuint (seen.progress, ==, 100);
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, value);
  g_assert_true (row_of (list, episode) == row);
  g_assert_cmpfloat (pod_episode_row_get_ring (row), ==, 1);

  /* done: the row changes once more, the list is asked for again once, and it stays as it was */
  memset (&seen, 0, sizeof seen);
  pod_store_set_download (store, episode, POD_DOWNLOAD_DONE, "/nowhere/episode.mp3", 1000, NULL);
  pump (600);
  g_assert_cmpuint (seen.items, ==, 0);
  g_assert_cmpuint (seen.changed, ==, 1);
  g_assert_cmpfloat (gtk_adjustment_get_value (adjustment), ==, value);
  g_assert_true (row_of (list, episode) == row);
  g_assert_cmpfloat (pod_episode_row_get_ring (row), <, 0);

  g_signal_handlers_disconnect_by_data (model, &seen);
  g_signal_handlers_disconnect_by_data (store, &seen);
  g_signal_handlers_disconnect_by_data (episode, &seen);
  g_object_unref (episode);
}

static gboolean
cover_loaded (GtkWidget *cover)
{
  return pod_cover_get_texture (POD_COVER (cover)) != NULL;
}

static void
test_covers (void)
{
  const char *url = "https://example.org/one-cover.png";
  g_autofree char *path = pod_net_image_path (url);
  g_autofree char *hash = g_compute_checksum_for_string (G_CHECKSUM_SHA1, url, -1);
  g_autofree char *thumb_name = g_strdup_printf ("%s-192.png", hash);
  g_autofree char *thumb = g_build_filename (pod_cache_dir (), "thumbs", thumb_name, NULL);
  GtkWidget *cover = g_object_ref_sink (pod_cover_new (56)), *again = g_object_ref_sink (pod_cover_new (56));
  GPtrArray *flung = g_ptr_array_new_with_free_func (g_object_unref);
  guint run0, dropped0, run, dropped;

  draw_picture (path, 1500, 0.7);
  pod_texture_counts (&run0, &dropped0);
  /* a row updated over and over while its cover loads (as it was on each tick of a download) */
  for (int i = 0; i < 50; i++)
    {
      pod_cover_set (POD_COVER (cover), url, "One");
      g_main_context_iteration (NULL, FALSE);
    }
  for (int i = 0; i < 200 && !g_file_test (thumb, G_FILE_TEST_EXISTS); i++)
    pump (20);
  pump (200);
  pod_texture_counts (&run, &dropped);
  g_assert_cmpuint (run - run0, ==, 1);
  g_assert_true (g_file_test (thumb, G_FILE_TEST_EXISTS));
  g_assert_true (cover_loaded (cover));
  /* another row with it: from memory, no decode */
  pod_cover_set (POD_COVER (again), url, "One");
  pump (100);
  pod_texture_counts (&run, &dropped);
  g_assert_cmpuint (run - run0, ==, 1);
  g_assert_true (cover_loaded (again));

  /* a list flung past forty covers, stopping on the last three: those three decoded, none of the others */
  pod_texture_counts (&run0, &dropped0);
  for (int i = 0; i < 40; i++)
    {
      g_autofree char *name = g_strdup_printf ("flung-%d.png", i);
      g_autofree char *file = g_build_filename (pod_cache_dir (), name, NULL);
      g_autofree char *uri = g_filename_to_uri (file, NULL, NULL);
      GtkWidget *c = g_object_ref_sink (pod_cover_new (56));

      draw_picture (file, 300, i / 40.0);
      pod_cover_set (POD_COVER (c), uri, "Flung");
      /* bound to another episode with no picture: the load let go */
      if (i < 37)
        pod_cover_set (POD_COVER (c), NULL, "Flung");
      g_ptr_array_add (flung, c);
    }
  for (int i = 0; i < 100 && !cover_loaded (flung->pdata[39]); i++)
    pump (20);
  pump (300);
  pod_texture_counts (&run, &dropped);
  g_assert_cmpuint (run - run0, ==, 3);
  for (int i = 37; i < 40; i++)
    g_assert_true (cover_loaded (flung->pdata[i]));
  g_ptr_array_unref (flung);
  g_object_unref (cover);
  g_object_unref (again);
}

static GLogWriterOutput
fail_on_warnings (GLogLevelFlags level, const GLogField *fields, gsize n, gpointer data)
{
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    {
      for (gsize i = 0; i < n; i++)
        if (!g_strcmp0 (fields[i].key, "MESSAGE"))
          g_printerr ("# %s\n", (const char *) fields[i].value);
      (*(guint *) data)++;
    }
  return g_log_writer_default (level, fields, n, data);
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  guint warnings = 0;
  int status;

  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Podcasts/podcasts.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/lists.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/player.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/feeds.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/Podcasts/icons");
  g_test_init (&argc, &argv, NULL);
  g_settings_set_uint (pod_settings (), "update-interval", 0);
  feed_id = add_big_podcast ();
  {
    g_autofree char *now = g_strdup_printf ("%" G_GINT64_FORMAT, g_get_real_time () / G_USEC_PER_SEC);

    pod_store_set_meta (pod_store_get_default (), "last-refresh", now);
  }
  app = gtk_application_new ("vibeos.PodcastsDownloadsTest", G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  window = pod_window_new (app);
  gtk_window_present (GTK_WINDOW (window));
  pump (1500);
  g_log_set_writer_func (fail_on_warnings, &warnings, NULL);
  g_test_add_func ("/downloads-ui/progress", test_progress);
  g_test_add_func ("/downloads-ui/covers", test_covers);
  status = g_test_run ();
  gtk_window_destroy (GTK_WINDOW (window));
  if (warnings)
    {
      g_printerr ("# %u warnings\n", warnings);
      return 1;
    }
  return status;
}
