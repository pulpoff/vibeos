/* The app on a headless weston (run-ui.sh) of one size, POD_TEST_NAME's: a phone or a tablet, upright or on its side.
 *
 * A library made first: podcasts from the test server and from feeds made here, their covers drawn here, a queue,
 * an episode in progress, played ones, favorites, a download, one downloading, and an episode in the mini player.
 * Then each screen in turn, as POD_STEPS would walk to it (pod-window.h), checked to show without a warning; with
 * POD_TEST_SHOTS=DIR, a picture of each at the screen's size: DIR/NAME-SCREEN.png. */
#include "../src/pod-feed.h"
#include "../src/pod-net.h"
#include "../src/pod-parse.h"
#include "../src/pod-player.h"
#include "../src/pod-refresh.h"
#include "../src/pod-settings.h"
#include "../src/pod-store.h"
#include "../src/pod-window.h"
#include "pod-test-server.h"

#include "../src/pod-widgets.h"

#include <cairo.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

static const char *name;
static GtkWidget *window;
static PodTestServer *server;
/* the screens that asked for more than window mode's smallest window, 360 x 400 dp */
static GString *too_big;
/* the labels in a scrolled page that would take a touch from it (selectable, or with GtkLabel's own links) */
static GString *grabbing;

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

/* the window drawn as the screen would show it, at its scale. A widget that asked to be drawn again (a cover
 * loaded late, on a busy machine) leaves the window without a frame until the next one is drawn: waited for, a few
 * seconds at most */
static GdkTexture *
picture (void)
{
  int w = gtk_widget_get_width (window), h = gtk_widget_get_height (window);
  double scale = vibeos_device_scale (window);
  GskRenderNode *node = NULL;
  GdkTexture *texture;

  for (int tries = 0; !node && tries < 50; tries++)
    {
      g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (window);
      GtkSnapshot *snapshot = gtk_snapshot_new ();

      if (tries)
        pump (100);
      gtk_snapshot_scale (snapshot, scale, scale);
      gdk_paintable_snapshot (paintable, snapshot, w, h);
      node = gtk_snapshot_free_to_node (snapshot);
    }
  g_assert_nonnull (node);
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (window)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, round (w * scale), round (h * scale)));
  gsk_render_node_unref (node);
  return texture;
}

/* where a screen too large for the smallest window gets its width: at each level the children that ask for more than
 * 100 dp, then down into the widest of them */
static void
print_wide (GtkWidget *widget, int depth)
{
  GtkWidget *widest = NULL;
  int most = 0;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      int min = 0;
      g_auto (GStrv) classes = gtk_widget_get_css_classes (child);
      g_autofree char *joined = g_strjoinv (".", classes);

      if (!gtk_widget_get_visible (child))
        continue;
      gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1, &min, NULL, NULL, NULL);
      if (min <= 100)
        continue;
      g_printerr ("#   %*s%s.%s %d\n", depth * 2, "", G_OBJECT_TYPE_NAME (child), joined, min);
      if (min > most)
        {
          most = min;
          widest = child;
        }
    }
  if (widest)
    print_wide (widest, depth + 1);
}

/* Text in a scrolled page never takes a touch that starts on it: a selectable GtkLabel, or one with links of its own
 * (they make it focusable, with the "link" class), claims the touch at the press, the page is refused it, and a drag
 * on the text selected it instead of scrolling (the owner's S10e, 2026-12-18) */
static void
check_labels (GtkWidget *widget, const char *what)
{
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    check_labels (child, what);
  if (!GTK_IS_LABEL (widget) || !gtk_widget_get_ancestor (widget, SPONGY_TYPE_SCROLL_VIEW))
    return;
  if (gtk_label_get_selectable (GTK_LABEL (widget)) || gtk_widget_has_css_class (widget, "link")
      || gtk_widget_get_focusable (widget))
    {
      g_autofree char *text = g_utf8_substring (gtk_label_get_text (GTK_LABEL (widget)), 0, 40);

      g_string_append_printf (grabbing, "\n#   %s: \"%s\"%s%s", what, text,
                              gtk_label_get_selectable (GTK_LABEL (widget)) ? " (selectable)" : "",
                              gtk_widget_has_css_class (widget, "link") ? " (GtkLabel's links)" : "");
    }
}

static void
shot (const char *what)
{
  const char *shots = g_getenv ("POD_TEST_SHOTS");
  g_autoptr (GdkTexture) texture = NULL;
  g_autofree char *file = NULL, *path = NULL;

  pump (700);
  check_labels (window, what);
  /* nothing on it asks for more than the smallest window that has its layout. On a phone's layout that is the
   * smallest window a tablet's window mode makes, 360 x 400 dp; a tablet's layout (its rail beside the page) is only
   * ever in a window whose sides are both VIBEOS_TABLET_MIN_WIDTH at least, smaller ones going to the phone's */
  {
    GtkWidget *child = gtk_window_get_child (GTK_WINDOW (window));
    gboolean tablet = vibeos_layout_is_tablet (vibeos_layout_get_for_window (GTK_WINDOW (window)));
    int most_width = tablet ? VIBEOS_TABLET_MIN_WIDTH : 360, most_height = tablet ? VIBEOS_TABLET_MIN_WIDTH : 400;
    int min_width, min_height;

    gtk_widget_measure (child, GTK_ORIENTATION_HORIZONTAL, -1, &min_width, NULL, NULL, NULL);
    gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, MAX (min_width, most_width), &min_height, NULL, NULL, NULL);
    if (min_width > most_width || min_height > most_height)
      {
        g_string_append_printf (too_big, " %s (%dx%d)", what, min_width, min_height);
        g_printerr ("# %s is %d x %d dp at least:\n", what, min_width, min_height);
        print_wide (child, 0);
      }
  }
  if (!shots || !*shots)
    return;
  texture = picture ();
  file = g_strdup_printf ("%s-%s.png", name, what);
  path = g_build_filename (shots, file, NULL);
  g_assert_true (gdk_texture_save_to_png (texture, path));
  g_print ("# %s: %dx%d\n", path, gdk_texture_get_width (texture), gdk_texture_get_height (texture));
}

/* ---- the library -------------------------------------------------------------------------------------------- */

/* a cover: two of the podcast's colours and its initial, written where the cache keeps the picture at `url` */
static void
draw_cover (const char *url, const char *title, double hue)
{
  g_autofree char *path = pod_net_image_path (url);
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 600, 600);
  cairo_t *cr = cairo_create (surface);
  cairo_pattern_t *gradient = cairo_pattern_create_linear (0, 0, 600, 600);
  char initial[8] = { 0 };
  cairo_text_extents_t extents;

  cairo_pattern_add_color_stop_rgb (gradient, 0, 0.3 + 0.6 * hue, 0.25, 0.9 - 0.6 * hue);
  cairo_pattern_add_color_stop_rgb (gradient, 1, 0.1, 0.15 + 0.4 * hue, 0.35);
  cairo_set_source (cr, gradient);
  cairo_paint (cr);
  cairo_arc (cr, 470, 130, 90, 0, 2 * G_PI);
  cairo_set_source_rgba (cr, 1, 1, 1, 0.18);
  cairo_fill (cr);
  g_unichar_to_utf8 (g_utf8_get_char (title), initial);
  cairo_select_font_face (cr, "sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
  cairo_set_font_size (cr, 280);
  cairo_text_extents (cr, initial, &extents);
  cairo_move_to (cr, 300 - extents.width / 2 - extents.x_bearing, 330 - extents.height / 2 - extents.y_bearing);
  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_show_text (cr, initial);
  g_assert_cmpint (cairo_surface_write_to_png (surface, path), ==, CAIRO_STATUS_SUCCESS);
  cairo_pattern_destroy (gradient);
  cairo_destroy (cr);
  cairo_surface_destroy (surface);
}

static const struct {
  const char *title, *author, *about;
  int episodes;
} podcasts[] = {
  { "Morning Science", "Lab Coat Radio", "Ten minutes of new research every weekday morning.", 6 },
  { "History Hour", "Old Maps Collective", "Long stories from the past, told slowly.", 5 },
  { "The Kitchen Table", "Ana and Tom", "Two friends cook, eat and talk about everything else.", 4 },
  { "Night Sky Notes", "Backyard Observatory", "What to look for in the sky this week.", 5 },
  { "Garden Talk", "Green Thumbs", "Questions from listeners about plants, soil and seasons.", 3 },
  { "City Walks", "Pavement Press", "A walk through one neighbourhood per episode.", 4 },
};

static const char *const episode_titles[] = {
  "Why do cats purr?", "The lost library of the north", "Bread without yeast", "Jupiter's moons this month",
  "Tomatoes in pots", "Along the old harbour", "How memory works", "A river that changed course",
  "Soup for a cold night", "Meteor showers explained", "Pruning in winter", "Market streets at dawn",
};

static gint64
add_podcast (int index)
{
  g_autoptr (GString) xml = g_string_new (NULL);
  g_autoptr (GError) error = NULL;
  g_autoptr (PodParsed) parsed = NULL;
  g_autofree char *url = g_strdup_printf ("https://example.org/podcast-%d.xml", index);
  g_autofree char *image = g_strdup_printf ("https://example.org/cover-%d.png", index);
  g_autofree char *audio = pod_test_server_url (server, "/audio/1.wav");
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  g_string_append_printf (xml,
                          "<rss version=\"2.0\" xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\"><channel>"
                          "<title>%s</title><itunes:author>%s</itunes:author><description><![CDATA[<p>%s</p>"
                          "<p>More on <a href=\"https://example.org/about\">our page</a>.</p>]]></description>"
                          "<link>https://example.org/</link><itunes:image href=\"%s\"/>",
                          podcasts[index].title, podcasts[index].author, podcasts[index].about, image);
  for (int n = 0; n < podcasts[index].episodes; n++)
    {
      g_autoptr (GDateTime) date = g_date_time_new_from_unix_utc (now - (gint64) (n * 3 + index) * 86400 - 3600);
      g_autofree char *rfc = g_date_time_format (date, "%a, %d %b %Y %H:%M:%S +0000");

      g_string_append_printf (xml,
                              "<item><title>%s</title><guid>p%d-e%d</guid><pubDate>%s</pubDate>"
                              "<description><![CDATA[<p>In this episode: %s.</p><ul><li>00:00 Hello</li>"
                              "<li>02:15 The question</li><li>14:40 What listeners wrote</li></ul>"
                              "<p>More at <a href=\"https://example.org\">our website</a>.</p>]]></description>"
                              "<itunes:duration>%d:%02d</itunes:duration>"
                              "<enclosure url=\"%s?p=%d&amp;e=%d\" length=\"%d\" type=\"audio/mpeg\"/></item>",
                              episode_titles[(index * 2 + n) % G_N_ELEMENTS (episode_titles)], index, n, rfc,
                              episode_titles[(index * 2 + n) % G_N_ELEMENTS (episode_titles)],
                              12 + (n * 7 + index * 5) % 50, (n * 13) % 60, audio, index, n,
                              (20 + n * 3) * 1000 * 1000);
    }
  g_string_append (xml, "</channel></rss>");
  parsed = pod_feed_parse (xml->str, xml->len, url, &error);
  g_assert_no_error (error);
  draw_cover (image, podcasts[index].title, index / 6.0);
  return pod_subscribe (url, parsed);
}

static void
on_preview (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *final = NULL;
  g_autoptr (PodParsed) parsed = pod_preview_finish (result, &final, NULL, NULL);

  g_assert_nonnull (parsed);
  *(gint64 *) data = pod_subscribe (final, parsed);
}

static void
make_library (void)
{
  PodStore *store = pod_store_get_default ();
  g_autofree char *url = pod_test_server_url (server, "/feed.xml");
  g_autofree char *cover = pod_test_server_url (server, "/cover.png");
  gint64 tone = 0, ids[G_N_ELEMENTS (podcasts)];
  PodQuery all = { .sort = POD_SORT_DATE_NEW };
  g_autoptr (GPtrArray) episodes = NULL;
  g_autoptr (GPtrArray) queue = g_ptr_array_new ();

  pod_preview (url, NULL, on_preview, &tone);
  while (!tone)
    g_main_context_iteration (NULL, TRUE);
  draw_cover (cover, "Tone Talk", 0.9);
  for (guint i = 0; i < G_N_ELEMENTS (podcasts); i++)
    ids[i] = add_podcast (i);
  episodes = pod_store_episodes (store, &all);
  g_assert_cmpuint (episodes->len, >, 20);
  /* new ones in the inbox: the newest of a few */
  for (guint i = 0; i < 6; i++)
    pod_store_set_state (store, episodes->pdata[i], POD_STATE_NEW);
  /* a queue of four, the first in progress and in the mini player */
  for (guint i = 6; i < 10; i++)
    g_ptr_array_add (queue, episodes->pdata[i]);
  pod_store_queue_add (store, queue, POD_ENQUEUE_BACK, 0);
  {
    PodEpisode *e = episodes->pdata[6];
    /* chapters, the third with a picture of its own, for the full player's (it is in the second) */
    g_autofree char *chapters = g_strdup_printf ("[{\"start\": 0, \"title\": \"Hello\"},"
                                                 " {\"start\": %" G_GINT64_FORMAT ", \"title\": \"The question\"},"
                                                 " {\"start\": %" G_GINT64_FORMAT ", \"title\": \"What listeners "
                                                 "wrote\", \"image\": \"https://example.org/chapter-3.png\"},"
                                                 " {\"start\": %" G_GINT64_FORMAT ", \"title\": \"Goodbye\"}]",
                                                 e->duration_ms / 4, e->duration_ms / 2, e->duration_ms * 9 / 10);

    draw_cover ("https://example.org/chapter-3.png", "Write", 0.6);
    pod_store_set_chapters (store, e, chapters);
    pod_store_set_position (store, e, e->duration_ms * 2 / 5, TRUE);
    pod_store_add_played (store, e, e->duration_ms * 2 / 5);
    pod_player_load_episode (pod_player_get_default (), e);
  }
  pod_store_set_position (store, episodes->pdata[12], ((PodEpisode *) episodes->pdata[12])->duration_ms / 4, TRUE);
  /* played, some lately */
  for (guint i = 14; i < 20; i++)
    {
      pod_store_add_played (store, episodes->pdata[i], ((PodEpisode *) episodes->pdata[i])->duration_ms);
      pod_store_set_completed (store, episodes->pdata[i]);
    }
  pod_store_set_favorite (store, episodes->pdata[7], TRUE);
  pod_store_set_favorite (store, episodes->pdata[15], TRUE);
  /* one downloaded (a tone), one downloading */
  {
    g_autoptr (GBytes) wav = pod_test_tone_wav (3, 440);
    g_autofree char *path = g_build_filename (g_getenv ("POD_DATA_DIR"), "tone.wav", NULL);

    g_mkdir_with_parents (g_getenv ("POD_DATA_DIR"), 0700);
    g_assert_true (g_file_set_contents (path, g_bytes_get_data (wav, NULL), g_bytes_get_size (wav), NULL));
    pod_store_set_download (store, episodes->pdata[8], POD_DOWNLOAD_DONE, path, 21500000, NULL);
    pod_store_set_download (store, episodes->pdata[2], POD_DOWNLOAD_RUNNING, NULL, 0, NULL);
    pod_store_set_progress (store, episodes->pdata[2], 0.4);
  }
  (void) ids;
  /* refreshed just now: nothing looked for at the window's opening */
  {
    g_autofree char *now = g_strdup_printf ("%" G_GINT64_FORMAT, g_get_real_time () / G_USEC_PER_SEC);

    pod_store_set_meta (store, "last-refresh", now);
  }
}

/* the covers of the directories' answers (POD_TEST_DATA: Add podcast's suggestions, its search), drawn into the
 * cache as the library's are, so that no picture is asked of the network */
static void
draw_directory_covers (void)
{
  static const struct {
    const char *file;
    GPtrArray *(*parse) (const char *json, gssize length, GError **error);
  } answers[] = {
    { "itunes-top.json", pod_search_parse_itunes_top }, { "itunes-lookup.json", pod_search_parse_itunes },
    { "itunes-search.json", pod_search_parse_itunes }, { "fyyd.json", pod_search_parse_fyyd },
    { "gpodder.json", pod_search_parse_gpodder },
  };
  guint n = 0;

  for (guint i = 0; i < G_N_ELEMENTS (answers); i++)
    {
      g_autofree char *path = g_build_filename (g_getenv ("POD_TEST_DATA"), answers[i].file, NULL);
      g_autofree char *json = NULL;
      g_autoptr (GPtrArray) results = NULL;
      gsize length;

      if (!g_file_get_contents (path, &json, &length, NULL))
        continue;
      results = answers[i].parse (json, length, NULL);
      for (guint j = 0; results && j < results->len; j++)
        {
          PodSearchResult *r = results->pdata[j];
          g_autofree char *cached = r->image ? pod_net_image_path (r->image) : NULL;

          if (cached && !g_file_test (cached, G_FILE_TEST_EXISTS))
            draw_cover (r->image, r->title, fmod (n++ * 0.37, 1.0));
        }
    }
}

/* ---- the screens ---------------------------------------------------------------------------------------------- */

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

static void
screen (const char *what, const char *steps)
{
  g_auto (GStrv) each = g_strsplit (steps, ";", -1);
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  /* what the screen before left open over the window (a menu, a dialog, a sheet, a search) goes */
  for (GtkWidget *child = gtk_widget_get_first_child (GTK_WIDGET (overlay)), *next; child; child = next)
    {
      next = gtk_widget_get_next_sibling (child);
      if (child != gtk_overlay_get_child (overlay))
        gtk_overlay_remove_overlay (overlay, child);
    }
  /* from Home, the player closed */
  pod_window_step (window, "close-player");
  pod_window_step (window, "tab:home");
  pump (400);
  for (guint i = 0; each[i]; i++)
    if (*each[i])
      {
        pod_window_step (window, each[i]);
        pump (500);
      }
  shot (what);
}

/* the label of `css_class` under `widget`, or NULL */
static GtkWidget *
find_label (GtkWidget *widget, const char *css_class, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget)
      && (css_class ? gtk_widget_has_css_class (widget, css_class)
                    : !g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text)))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_label (child, css_class, text);

      if (found)
        return found;
    }
  return NULL;
}

/* the link under the middle of `words` in `label`'s text */
static const char *
link_over (GtkWidget *label, const char *words)
{
  const char *text = gtk_label_get_text (GTK_LABEL (label)), *at = strstr (text, words);
  PangoRectangle rect;
  int lx, ly;

  g_assert_nonnull (at);
  pango_layout_index_to_pos (gtk_label_get_layout (GTK_LABEL (label)), (int) (at - text + strlen (words) / 2), &rect);
  gtk_label_get_layout_offsets (GTK_LABEL (label), &lx, &ly);
  return pod_text_link_at (GTK_LABEL (label), lx + PANGO_PIXELS (rect.x) + 1.0, ly + PANGO_PIXELS (rect.y + rect.height / 2));
}

/* the show notes' links found where their words are drawn, and none over the text around them */
static void
check_notes_links (void)
{
  GtkWidget *notes = find_label (window, "pod-episode-notes", NULL);

  g_assert_nonnull (notes);
  g_assert_false (gtk_label_get_selectable (GTK_LABEL (notes)));
  g_assert_cmpstr (link_over (notes, "our website"), ==, "https://example.org");
  g_assert_true (g_str_has_prefix (link_over (notes, "02:15"), "pod-seek:"));
  g_assert_null (link_over (notes, "The question"));
  g_assert_null (link_over (notes, "In this episode"));
}

/* the About sheet, and its Credits or Legal page (`row`, NULL for none) */
static void
about (const char *what, const char *row)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = gtk_widget_get_first_child (GTK_WIDGET (overlay)), *next; child; child = next)
    {
      next = gtk_widget_get_next_sibling (child);
      if (child != gtk_overlay_get_child (overlay))
        gtk_overlay_remove_overlay (overlay, child);
    }
  pod_window_step (window, "close-player");
  pod_window_step (window, "tab:home");
  pump (400);
  pod_window_about (window);
  pump (800);
  if (row)
    {
      GtkWidget *label = find_label (window, NULL, row);

      g_assert_nonnull (label);
      g_signal_emit_by_name (gtk_widget_get_ancestor (label, VIBEOS_TYPE_LIST_ROW), "clicked");
      pump (800);
    }
  shot (what);
}

/* the preview of the test server's `path` (NULL: a podcast Apple has alone), which cannot be loaded: why, in the words
 * `text`, with Try again or not, and in the log (`warning`, NULL for none) */
static void
preview_failing (const char *what, const char *path, const char *warning, const char *text, gboolean retry)
{
  g_autofree char *url = path ? pod_test_server_url (server, path) : g_strdup ("");
  g_autofree char *steps = g_strdup_printf ("add;preview:%s", url);
  GtkWidget *label, *button;

  if (warning)
    g_test_expect_message ("vibeos-podcasts", G_LOG_LEVEL_WARNING, warning);
  screen (what, steps);
  g_test_assert_expected_messages ();
  if (!text)
    return;
  label = find_label (window, NULL, text);
  if (!label)
    g_error ("%s: no \"%s\" on the screen", what, text);
  button = find_label (window, NULL, "Try again");
  g_assert_true (!!button == retry);
}

/* the label saying `text`, once the window shows it (a few seconds at most), or NULL */
static GtkWidget *
wait_label (const char *text)
{
  gint64 end = g_get_monotonic_time () + 30 * G_USEC_PER_SEC;
  GtkWidget *label;

  while (!(label = find_label (window, NULL, text)) && g_get_monotonic_time () < end)
    pump (100);
  return label;
}

/* a directory's podcast, TITLE|AUTHOR|URL (no URL: Apple's, listed without its feed), previewed: the log says `logs`
 * in order ("W:" a warning, "M:" a message, then the pattern), and `text` is shown at the end, its screen taken then */
static void
preview_result (const char *what, const char *result, const char *const *logs, const char *text)
{
  g_autofree char *steps = g_strdup_printf ("add;result:%s", result);

  for (guint i = 0; logs && logs[i]; i++)
    g_test_expect_message ("vibeos-podcasts", logs[i][0] == 'W' ? G_LOG_LEVEL_WARNING : G_LOG_LEVEL_MESSAGE,
                           logs[i] + 2);
  screen (what, steps);
  if (!wait_label (text))
    g_error ("%s: no \"%s\" on the screen", what, text);
  g_test_assert_expected_messages ();
  shot (what);
}

/* "feed:N;episode:M" for the episode in the mini player (one in progress), as the subscriptions and its podcast's
 * page list them */
static char *
current_episode_steps (void)
{
  PodStore *store = pod_store_get_default ();
  PodEpisode *current = pod_player_get_episode (pod_player_get_default ());
  g_autoptr (GPtrArray) feeds = pod_store_feeds (store, g_settings_get_enum (pod_settings (), "subscriptions-sort"));

  g_assert_nonnull (current);
  for (guint i = 0; i < feeds->len; i++)
    {
      PodFeed *feed = feeds->pdata[i];
      PodQuery query = { .feed_id = feed->id, .filter = feed->episode_filter, .sort = feed->episode_sort };
      g_autoptr (GPtrArray) episodes = NULL;

      if (feed->id != current->feed_id)
        continue;
      episodes = pod_store_episodes (store, &query);
      for (guint j = 0; j < episodes->len; j++)
        if (((PodEpisode *) episodes->pdata[j])->id == current->id)
          return g_strdup_printf ("tab:subscriptions;feed:%u;episode:%u", i, j);
    }
  g_assert_not_reached ();
}

static void
test_screens (void)
{
  g_autofree char *preview = pod_test_server_url (server, "/paged.xml");
  g_autofree char *preview_step = g_strdup_printf ("add;preview:%s", preview);
  g_autofree char *opml = g_build_filename (g_getenv ("POD_TEST_DATA"), "import.opml", NULL);
  g_autofree char *import_step = g_strdup_printf ("add;opml:%s", opml);
  g_autofree char *episode_steps = current_episode_steps ();
  struct {
    const char *what, *steps;
  } screens[] = {
    { "home", "" },
    { "queue", "tab:queue" },
    { "inbox", "tab:inbox" },
    { "subscriptions", "tab:subscriptions" },
    { "feed", "tab:subscriptions;feed:1" },
    { "feed-info", "tab:subscriptions;feed:1;info" },
    { "feed-settings", "tab:subscriptions;feed:1;podcast-settings" },
    { "episode", "tab:subscriptions;feed:1;episode:0" },
    { "subscriptions-select", "tab:subscriptions;select" },
    { "subscriptions-list", "tab:subscriptions;view:list" },
    { "subscriptions-menu", "tab:subscriptions;menu" },
    { "feed-scrolled", "tab:subscriptions;feed:3;scroll" },
    { "feed-select", "tab:subscriptions;feed:1;select" },
    { "feed-filter", "tab:subscriptions;feed:1;filter" },
    { "feed-search", "tab:subscriptions;feed:1;search:the" },
    { "episode-progress", episode_steps },
    { "player", "player" },
    { "player-notes", "player;notes" },
    { "player-chapters", "player;chapters" },
    { "speed", "player;speed" },
    { "sleep", "player;sleep" },
    { "sleep-on", "player;sleep-on" },
    { "player-menu", "player;menu" },
    { "more", "more" },
    { "add", "add" },
    { "add-url", "add;url" },
    { "discover", "add;discover" },
    { "import", import_step },
    { "search", "add;search:science" },
    { "preview", preview_step },
    { "episodes", "list:episodes" },
    { "downloads", "list:downloads" },
    { "history", "list:history" },
    { "favorites", "list:favorites" },
    { "settings", "settings" },
    { "settings-playback", "settings;page:playback" },
    { "settings-downloads", "settings;page:downloads" },
    { "settings-interface", "settings;page:interface" },
    { "settings-import", "settings;page:import" },
    { "stats", "stats" },
    { "stats-years", "stats;tab:years" },
    { "stats-downloads", "stats;tab:downloads" },
    { "stats-period", "stats;period" },
    { "app-search", "tab:home;search:night" },
    { "app-search-none", "tab:home;search:zzqx" },
    { "queue-select", "tab:queue;select" },
    { "inbox-select", "tab:inbox;select" },
    { "queue-sort", "tab:queue;sort" },
    { "episodes-filter", "list:episodes;filter" },
    { "home-customize", "customize" },
    { "queue-drag", "tab:queue;drag:0,2" },
    { "home-welcome", "welcome" },
  };

  /* POD_TEST_ONLY=add,search: those screens alone, while working on them */
  g_auto (GStrv) only = g_getenv ("POD_TEST_ONLY") ? g_strsplit (g_getenv ("POD_TEST_ONLY"), ",", -1) : NULL;

  for (guint i = 0; i < G_N_ELEMENTS (screens); i++)
    if (!only || g_strv_contains ((const char *const *) only, screens[i].what))
      {
        screen (screens[i].what, screens[i].steps);
        if (!strcmp (screens[i].what, "episode"))
          check_notes_links ();
      }
  if (!only || g_strv_contains ((const char *const *) only, "about"))
    {
      about ("about", NULL);
      about ("about-credits", "Credits");
      about ("about-legal", "Legal");
    }
  /* a podcast that cannot be subscribed to says why, in plain words */
  if (!only || g_strv_contains ((const char *const *) only, "preview-failing"))
    {
      preview_failing ("preview-gone", "/gone.xml", "The podcast at http://*/gone.xml could not be read: HTTP 410*",
                       "The podcast's feed is no longer at this address. The podcast may have moved or ended.",
                       FALSE);
      preview_failing ("preview-unavailable", "/unavailable.xml",
                       "The podcast at http://*/unavailable.xml could not be read: HTTP 503*",
                       "The podcast's server has a problem right now. Try again later.", TRUE);
      preview_failing ("preview-apple-only", NULL, NULL,
                       "Apple Podcasts does not give out this podcast's feed, and no other directory lists it, so it "
                       "cannot be subscribed to here.", FALSE);
      /* one Apple lists without its feed, found in the other directories by its title and author: the first address
       * they give is gone, the next one's feed is previewed (not the one of that title by someone else, whose server
       * fails: that would be a warning more) */
      {
        static const char *const logs[] = {
          "M:\"" POD_TEST_ELSEWHERE "\": Apple Podcasts gives no feed; the podcast is listed at http://*/gone.xml too",
          "W:The podcast at http://*/gone.xml could not be read: HTTP 410*", NULL
        };

        preview_result ("preview-elsewhere", POD_TEST_ELSEWHERE "|Test Author", logs,
                        "A podcast of tones, for the tests.");
      }
      /* one they do not have */
      {
        static const char *const logs[] = {
          "M:\"Nowhere Tones\" cannot be subscribed to: Apple Podcasts gives no feed, and no other directory lists it",
          NULL
        };

        preview_result ("preview-nowhere", "Nowhere Tones|Nobody", logs,
                        "Apple Podcasts does not give out this podcast's feed, and no other directory lists it, so "
                        "it cannot be subscribed to here.");
        g_assert_null (find_label (window, NULL, "Try again"));
      }
      /* a directory's podcast whose listed feed is gone (an old listing), found under its title, moved: its feed */
      {
        g_autofree char *url = pod_test_server_url (server, "/notfound");
        g_autofree char *gone = g_strdup_printf (POD_TEST_ELSEWHERE "|Test Author|%s", url);
        static const char *const logs[] = {
          "W:The podcast at http://*/notfound could not be read: HTTP 404*",
          "M:\"" POD_TEST_ELSEWHERE "\": its listed feed failed; the podcast is listed at http://*/gone.xml too",
          "W:The podcast at http://*/gone.xml could not be read: HTTP 410*", NULL
        };

        preview_result ("preview-moved", gone, logs, "A podcast of tones, for the tests.");
      }
      /* one whose listed feed is gone and that is nowhere else: why its own feed failed */
      {
        g_autofree char *url = pod_test_server_url (server, "/notfound");
        g_autofree char *gone = g_strdup_printf ("Nowhere Tones|Nobody|%s", url);
        static const char *const logs[] = { "W:The podcast at http://*/notfound could not be read: HTTP 404*", NULL };

        preview_result ("preview-moved-nowhere", gone, logs,
                        "The podcast's feed is no longer at this address. The podcast may have moved or ended.");
      }
      /* Subscribe: the button says how far it is, and becomes Open podcast; the podcast is in the library */
      {
        g_autofree char *url = pod_test_server_url (server, "/huge.xml");
        g_autofree char *steps = g_strdup_printf ("add;preview:%s", url);
        GtkWidget *label;
        g_autoptr (PodFeed) feed = NULL;
        gint64 end;

        screen ("preview-big", steps);
        label = find_label (window, NULL, "Subscribe");
        g_assert_nonnull (label);
        /* libvibeos's filled button (vibeos-filled-button), a GtkButton */
        g_signal_emit_by_name (gtk_widget_get_ancestor (label, GTK_TYPE_BUTTON), "clicked");
        g_assert_true (g_str_has_prefix (gtk_label_get_text (GTK_LABEL (label)), "Subscribing…"));
        g_assert_false (gtk_widget_get_sensitive (gtk_widget_get_ancestor (label, GTK_TYPE_BUTTON)));
        end = g_get_monotonic_time () + 60 * G_USEC_PER_SEC;
        while (strcmp (gtk_label_get_text (GTK_LABEL (label)), "Open podcast") && g_get_monotonic_time () < end)
          pump (100);
        g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (label)), ==, "Open podcast");
        /* all of it, beside the cover on a phone too: the button's sides 24 dp each, as a filled button's */
        pump (300);
        g_assert_false (pango_layout_is_ellipsized (gtk_label_get_layout (GTK_LABEL (label))));
        g_assert_cmpint (gtk_widget_get_width (gtk_widget_get_ancestor (label, GTK_TYPE_BUTTON))
                           - gtk_widget_get_width (label), <=, 48);
        shot ("preview-subscribed");
        feed = pod_store_feed_by_url (pod_store_get_default (), url);
        g_assert_nonnull (feed);
        g_assert_cmpuint (feed->n_episodes, ==, 2000);
      }
      /* a server that has not answered yet: what the loading is doing (last: it never answers) */
      preview_failing ("preview-loading", "/slow.xml", NULL, "Asking the podcast's server…", FALSE);
    }
  /* Back from a page and from the player */
  pod_window_step (window, "player");
  pump (400);
  g_assert_true (pod_window_player_is_open (window));
  pod_window_step (window, "back");
  pump (400);
  g_assert_false (pod_window_player_is_open (window));
}

/* Window mode (POD_TEST_WINDOW, weston's desktop shell): each screen opened in the smallest window a tablet's window
 * mode makes, 360 x 400 dp, then the window made wider step by step to the whole screen and back, the screen
 * following live (not opened again), without a warning and within the window at each size */
static void
resize (int width, int height)
{
  gtk_window_set_default_size (GTK_WINDOW (window), width, height);
  pump (600);
  g_assert_cmpint (gtk_widget_get_width (window), ==, width);
  g_assert_cmpint (gtk_widget_get_height (window), ==, height);
}

static void
test_window_mode (void)
{
  static const int sizes[][2] = { { 360, 400 }, { 600, 760 }, { 840, 760 }, { 1180, 760 }, { 480, 400 } };
  static const struct {
    const char *what, *steps;
  } screens[] = {
    { "home", "" }, { "queue", "tab:queue" }, { "subscriptions", "tab:subscriptions" },
    { "feed", "tab:subscriptions;feed:1" }, { "episode", "tab:subscriptions;feed:1;episode:0" },
    { "player", "player" }, { "add", "add" }, { "settings", "settings" }, { "stats", "stats" },
  };

  for (guint j = 0; j < G_N_ELEMENTS (screens); j++)
    {
      resize (sizes[0][0], sizes[0][1]);
      for (guint i = 0; i < G_N_ELEMENTS (sizes); i++)
        {
          g_autofree char *what = g_strdup_printf ("%s-%dx%d", screens[j].what, sizes[i][0], sizes[i][1]);

          if (i == 0)
            screen (what, screens[j].steps);
          else
            {
              resize (sizes[i][0], sizes[i][1]);
              shot (what);
            }
        }
    }
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  g_autofree char *directory = NULL;
  guint warnings = 0;
  int status;

  name = g_getenv ("POD_TEST_NAME") ? g_getenv ("POD_TEST_NAME") : "ui";
  /* before the test's fatal warnings: the desk's GTK may not know all of libvibeos's stylesheet (@media) */
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Podcasts/podcasts.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/lists.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/add.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/player.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/feeds.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  vibeos_css_load_resource ("/vibeos/Podcasts/settings.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/Podcasts/icons");
  g_test_init (&argc, &argv, NULL);
  server = pod_test_server_new ();
  /* the directories' answers from the test server */
  directory = pod_test_server_url (server, "/directory");
  g_setenv ("POD_DIRECTORY_URL", directory, TRUE);
  g_settings_set_uint (pod_settings (), "update-interval", 0);
  make_library ();
  draw_directory_covers ();
  app = gtk_application_new ("vibeos.PodcastsTest", G_APPLICATION_NON_UNIQUE);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  window = pod_window_new (app);
  gtk_window_present (GTK_WINDOW (window));
  pump (1500);
  g_log_set_writer_func (fail_on_warnings, &warnings, NULL);
  too_big = g_string_new (NULL);
  grabbing = g_string_new (NULL);
  if (g_getenv ("POD_TEST_WINDOW"))
    g_test_add_func ("/ui/window-mode", test_window_mode);
  else
    g_test_add_func ("/ui/screens", test_screens);
  status = g_test_run ();
  gtk_window_destroy (GTK_WINDOW (window));
  pod_test_server_free (server);
  if (too_big->len)
    {
      g_printerr ("# larger than the smallest window with its layout (360 x 400, or %d x %d on a tablet's):%s\n",
                  VIBEOS_TABLET_MIN_WIDTH, VIBEOS_TABLET_MIN_WIDTH, too_big->str);
      return 1;
    }
  if (grabbing->len)
    {
      g_printerr ("# text in a scrolled page that takes the touch (a drag on it would not scroll):%s\n",
                  grabbing->str);
      return 1;
    }
  if (warnings)
    {
      g_printerr ("# %u warnings\n", warnings);
      return 1;
    }
  return status;
}
