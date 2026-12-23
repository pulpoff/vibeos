/* The tests' web server: see pod-test-server.h */
#include "pod-test-server.h"

#include <glib/gstdio.h>
#include <libsoup/soup.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

struct _PodTestServer {
  SoupServer *soup;
  char       *base;
  GHashTable *hits, *range_hits;
  int         version;
  guint       tag, breaks, seconds;
  GHashTable *broken;           /* path → times it broke */
  gboolean    old_moved;
  guint       many;             /* /huge.xml's episodes */
  GList      *paused;           /* /slow.xml's requests, never answered */
  GList      *held;             /* /held/N.wav's connections, half sent (Held) */
};

GBytes *
pod_test_tone_wav (guint seconds, guint hz)
{
  const guint rate = 8000, samples = seconds * rate;
  GByteArray *wav = g_byte_array_sized_new (44 + samples * 2);
  guint32 u32;
  guint16 u16;

#define PUT32(v) (u32 = GUINT32_TO_LE (v), g_byte_array_append (wav, (guint8 *) &u32, 4))
#define PUT16(v) (u16 = GUINT16_TO_LE (v), g_byte_array_append (wav, (guint8 *) &u16, 2))
  g_byte_array_append (wav, (guint8 *) "RIFF", 4);
  PUT32 (36 + samples * 2);
  g_byte_array_append (wav, (guint8 *) "WAVEfmt ", 8);
  PUT32 (16);
  PUT16 (1);
  PUT16 (1);
  PUT32 (rate);
  PUT32 (rate * 2);
  PUT16 (2);
  PUT16 (16);
  g_byte_array_append (wav, (guint8 *) "data", 4);
  PUT32 (samples * 2);
  for (guint i = 0; i < samples; i++)
    {
      gint16 s = (gint16) (8000 * sin (2 * G_PI * hz * i / rate));

      PUT16 ((guint16) s);
    }
#undef PUT32
#undef PUT16
  return g_byte_array_free_to_bytes (wav);
}

char *
pod_test_server_url (PodTestServer *server, const char *path)
{
  return g_strconcat (server->base, path, NULL);
}

static void
count (GHashTable *table, const char *path)
{
  guint n = GPOINTER_TO_UINT (g_hash_table_lookup (table, path));

  g_hash_table_insert (table, g_strdup (path), GUINT_TO_POINTER (n + 1));
}

guint
pod_test_server_hits (PodTestServer *server, const char *path)
{
  return GPOINTER_TO_UINT (g_hash_table_lookup (server->hits, path));
}

guint
pod_test_server_range_hits (PodTestServer *server, const char *path)
{
  return GPOINTER_TO_UINT (g_hash_table_lookup (server->range_hits, path));
}

void
pod_test_server_set_version (PodTestServer *server, int version)
{
  server->version = version;
}

void
pod_test_server_touch_audio (PodTestServer *server)
{
  server->tag++;
}

void
pod_test_server_set_breaks (PodTestServer *server, guint breaks)
{
  server->breaks = breaks;
  g_hash_table_remove_all (server->broken);
}

void
pod_test_server_move_old (PodTestServer *server)
{
  server->old_moved = TRUE;
}

void
pod_test_server_set_seconds (PodTestServer *server, guint seconds)
{
  server->seconds = seconds;
}

void
pod_test_server_set_many (PodTestServer *server, guint many)
{
  server->many = many;
}

/* ---- the documents ---------------------------------------------------------------------------------------------- */

static const char *const DATES[] = { NULL, "Mon, 01 Dec 2026 10:00:00 +0000", "Tue, 02 Dec 2026 10:00:00 +0000",
                                     "Wed, 03 Dec 2026 10:00:00 +0000", "Thu, 04 Dec 2026 10:00:00 +0000" };

static void
append_item (PodTestServer *server, GString *xml, int n, const char *audio_dir)
{
  gsize size = 44 + server->seconds * 8000 * 2;

  g_string_append_printf (xml,
                          "<item><title>Episode %d</title><guid isPermaLink=\"false\">ep-%d</guid>"
                          "<pubDate>%s</pubDate><description><![CDATA[<p>Show notes of episode %d. "
                          "At 0:01 it starts; <a href=\"https://example.org/%d\">a link</a>.</p>]]></description>"
                          "<enclosure url=\"%s/%s/%d.wav\" length=\"%" G_GSIZE_FORMAT "\" type=\"audio/x-wav\"/>"
                          "<itunes:duration>0:%02u</itunes:duration><itunes:episode>%d</itunes:episode>",
                          n, n, DATES[n], n, n, server->base, audio_dir, n, size, server->seconds, n);
  if (n == 1)
    g_string_append_printf (xml, "<podcast:chapters url=\"%s/chapters.json\" type=\"application/json+chapters\"/>",
                            server->base);
  if (n == 2)
    g_string_append (xml, "<psc:chapters version=\"1.2\"><psc:chapter start=\"00:00:00\" title=\"Opening\"/>"
                          "<psc:chapter start=\"00:00:01.500\" title=\"Second half\"/></psc:chapters>");
  g_string_append (xml, "</item>");
}

static char *
make_feed (PodTestServer *server, const char *title, const char *extra_channel, int first, int last,
           const char *audio_dir)
{
  GString *xml = g_string_new (NULL);

  g_string_append_printf (xml,
                          "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                          "<rss version=\"2.0\" xmlns:itunes=\"http://www.itunes.com/dtds/podcast-1.0.dtd\" "
                          "xmlns:podcast=\"https://podcastindex.org/namespace/1.0\" "
                          "xmlns:psc=\"http://podlove.org/simple-chapters\" "
                          "xmlns:atom=\"http://www.w3.org/2005/Atom\"><channel>"
                          "<title>%s</title><link>https://example.org/</link>"
                          "<description>A podcast of tones, for the tests.</description>"
                          "<itunes:author>Test Author</itunes:author><language>en</language>"
                          "<itunes:image href=\"%s/cover.png\"/>%s",
                          title, server->base, extra_channel ? extra_channel : "");
  for (int n = last; n >= first; n--)
    append_item (server, xml, n, audio_dir);
  g_string_append (xml, "</channel></rss>\n");
  return g_string_free (xml, FALSE);
}

static void
respond (SoupServerMessage *msg, guint status, const char *type, const char *body, gsize len)
{
  soup_server_message_set_status (msg, status, NULL);
  if (body)
    soup_server_message_set_response (msg, type, SOUP_MEMORY_COPY, body, len);
}

static void
redirect (SoupServerMessage *msg, guint status, const char *to)
{
  soup_server_message_set_status (msg, status, NULL);
  soup_message_headers_replace (soup_server_message_get_response_headers (msg), "Location", to);
}

/* a resumable file: ranges, If-Range */
static void
serve_file (PodTestServer *server, SoupServerMessage *msg, const char *path, GBytes *bytes, const char *etag,
            const char *type)
{
  SoupMessageHeaders *req = soup_server_message_get_request_headers (msg);
  SoupMessageHeaders *res = soup_server_message_get_response_headers (msg);
  const char *range = soup_message_headers_get_one (req, "Range");
  const char *if_range = soup_message_headers_get_one (req, "If-Range");
  gsize size;
  const char *data = g_bytes_get_data (bytes, &size);
  goffset from = -1;

  soup_message_headers_replace (res, "ETag", etag);
  soup_message_headers_replace (res, "Accept-Ranges", "bytes");
  if (range && g_str_has_prefix (range, "bytes="))
    {
      count (server->range_hits, path);
      from = g_ascii_strtoll (range + 6, NULL, 10);
    }
  /* the range only for the file it was part of */
  if (from >= 0 && if_range && strcmp (if_range, etag))
    from = -1;
  /* libsoup's own range handling kept out of it: this server answers ranges itself */
  soup_message_headers_remove (req, "Range");
  if (from > (goffset) size)
    {
      soup_server_message_set_status (msg, SOUP_STATUS_REQUESTED_RANGE_NOT_SATISFIABLE, NULL);
      soup_message_headers_set_content_range (res, -1, -1, size);
      return;
    }
  if (from == (goffset) size)
    {
      g_autofree char *value = g_strdup_printf ("bytes */%" G_GSIZE_FORMAT, size);

      soup_server_message_set_status (msg, SOUP_STATUS_REQUESTED_RANGE_NOT_SATISFIABLE, NULL);
      soup_message_headers_replace (res, "Content-Range", value);
      return;
    }
  if (from > 0)
    {
      soup_server_message_set_status (msg, SOUP_STATUS_PARTIAL_CONTENT, NULL);
      soup_message_headers_set_content_range (res, from, size - 1, size);
      soup_server_message_set_response (msg, type, SOUP_MEMORY_COPY, data + from, size - from);
      return;
    }
  respond (msg, SOUP_STATUS_OK, type, data, size);
}

/* `body` compressed as Content-Encoding `encoding` ("gzip" or "deflate") says */
static GBytes *
compress (const char *body, gsize len, const char *encoding)
{
  g_autoptr (GZlibCompressor) zlib = g_zlib_compressor_new (!strcmp (encoding, "gzip")
                                                              ? G_ZLIB_COMPRESSOR_FORMAT_GZIP
                                                              : G_ZLIB_COMPRESSOR_FORMAT_ZLIB, 6);
  g_autoptr (GInputStream) plain = g_memory_input_stream_new_from_data (body, len, NULL);
  g_autoptr (GInputStream) packed = g_converter_input_stream_new (plain, G_CONVERTER (zlib));
  g_autoptr (GOutputStream) out = g_memory_output_stream_new_resizable ();

  g_assert_cmpint (g_output_stream_splice (out, packed, G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET, NULL, NULL), >, 0);
  return g_memory_output_stream_steal_as_bytes (G_MEMORY_OUTPUT_STREAM (out));
}

/* a feed of `count` episodes, each its own (a guid and an address of its own): a big podcast's */
static char *
make_many (PodTestServer *server, guint count)
{
  GString *xml = g_string_new (NULL);

  g_string_append_printf (xml, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<rss version=\"2.0\"><channel>"
                               "<title>Many Tones</title><link>https://example.org/</link>"
                               "<description>A podcast of many episodes.</description>");
  for (guint n = count; n >= 1; n--)
    g_string_append_printf (xml,
                            "<item><title>Episode %u</title><guid>many-%u</guid><pubDate>%s</pubDate>"
                            "<description>Episode %u of many, with a few words of show notes.</description>"
                            "<enclosure url=\"%s/audio/1.wav?n=%u\" length=\"1000\" type=\"audio/x-wav\"/>"
                            "</item>",
                            n, n, DATES[1 + n % 4], n, server->base, n);
  g_string_append (xml, "</channel></rss>\n");
  return g_string_free (xml, FALSE);
}

/* the connection closed with no answer at all */
static void
serve_nothing (SoupServerMessage *msg)
{
  GIOStream *stream = soup_server_message_steal_connection (msg);

  g_io_stream_close (stream, NULL, NULL);
  g_object_unref (stream);
}

/* half a file, then the connection closed: a network that went */
typedef struct {
  GIOStream *stream;
  GBytes    *out;
} Broken;

static void
on_broken_written (GObject *source, GAsyncResult *result, gpointer data)
{
  Broken *b = data;

  g_output_stream_write_all_finish (G_OUTPUT_STREAM (source), result, NULL, NULL);
  g_io_stream_close (b->stream, NULL, NULL);
  g_object_unref (b->stream);
  g_bytes_unref (b->out);
  g_free (b);
}

static void
serve_broken (SoupServerMessage *msg, GBytes *bytes, const char *etag)
{
  gsize size;
  const char *data = g_bytes_get_data (bytes, &size);
  GString *out = g_string_new (NULL);
  Broken *b = g_new0 (Broken, 1);

  g_string_append_printf (out,
                          "HTTP/1.1 200 OK\r\nContent-Type: audio/x-wav\r\nContent-Length: %" G_GSIZE_FORMAT "\r\n"
                          "ETag: %s\r\nAccept-Ranges: bytes\r\nConnection: close\r\n\r\n",
                          size, etag);
  g_string_append_len (out, data, size / 2);
  b->stream = soup_server_message_steal_connection (msg);
  b->out = g_string_free_to_bytes (out);
  g_output_stream_write_all_async (g_io_stream_get_output_stream (b->stream), g_bytes_get_data (b->out, NULL),
                                   g_bytes_get_size (b->out), G_PRIORITY_DEFAULT, NULL, on_broken_written, b);
}

/* half a file, then nothing until pod_test_server_release_held: a download that runs as long as a test needs */
typedef struct {
  GIOStream *stream;
  GBytes    *rest;
} Held;

static void
on_held_written (GObject *source, GAsyncResult *result, gpointer data)
{
  g_output_stream_write_all_finish (G_OUTPUT_STREAM (source), result, NULL, NULL);
}

static void
serve_held (PodTestServer *server, SoupServerMessage *msg, GBytes *bytes, const char *etag)
{
  gsize size;
  const char *data = g_bytes_get_data (bytes, &size);
  GString *head = g_string_new (NULL);
  Held *h = g_new0 (Held, 1);
  GBytes *out;

  g_string_append_printf (head,
                          "HTTP/1.1 200 OK\r\nContent-Type: audio/x-wav\r\nContent-Length: %" G_GSIZE_FORMAT "\r\n"
                          "ETag: %s\r\nAccept-Ranges: bytes\r\nConnection: close\r\n\r\n",
                          size, etag);
  g_string_append_len (head, data, size / 2);
  h->stream = soup_server_message_steal_connection (msg);
  h->rest = g_bytes_new (data + size / 2, size - size / 2);
  out = g_string_free_to_bytes (head);
  /* the bytes stay with the write: freed with the server */
  g_object_set_data_full (G_OBJECT (h->stream), "pod-head", out, (GDestroyNotify) g_bytes_unref);
  g_output_stream_write_all_async (g_io_stream_get_output_stream (h->stream), g_bytes_get_data (out, NULL),
                                   g_bytes_get_size (out), G_PRIORITY_DEFAULT, NULL, on_held_written, NULL);
  server->held = g_list_append (server->held, h);
}

static void
on_rest_written (GObject *source, GAsyncResult *result, gpointer data)
{
  Held *h = data;

  g_output_stream_write_all_finish (G_OUTPUT_STREAM (source), result, NULL, NULL);
  g_io_stream_close (h->stream, NULL, NULL);
  g_object_unref (h->stream);
  g_bytes_unref (h->rest);
  g_free (h);
}

void
pod_test_server_release_held (PodTestServer *server)
{
  GList *held = g_steal_pointer (&server->held);

  for (GList *l = held; l; l = l->next)
    {
      Held *h = l->data;

      g_output_stream_write_all_async (g_io_stream_get_output_stream (h->stream), g_bytes_get_data (h->rest, NULL),
                                       g_bytes_get_size (h->rest), G_PRIORITY_DEFAULT, NULL, on_rest_written, h);
    }
  g_list_free (held);
}

guint
pod_test_server_held (PodTestServer *server)
{
  return g_list_length (server->held);
}

static void
handle (SoupServer *soup, SoupServerMessage *msg, const char *path, GHashTable *query, gpointer data)
{
  PodTestServer *server = data;
  SoupMessageHeaders *req = soup_server_message_get_request_headers (msg);
  SoupMessageHeaders *res = soup_server_message_get_response_headers (msg);
  int n = 0;

  count (server->hits, path);
  if (!strcmp (path, "/feed.xml") || (!strcmp (path, "/old.xml") && !server->old_moved))
    {
      g_autofree char *etag = g_strdup_printf ("\"feed-v%d\"", server->version);
      const char *modified = server->version == 1 ? "Wed, 03 Dec 2026 10:00:00 GMT" : "Thu, 04 Dec 2026 10:00:00 GMT";
      const char *if_none = soup_message_headers_get_one (req, "If-None-Match");
      g_autofree char *xml = NULL;

      soup_message_headers_replace (res, "ETag", etag);
      soup_message_headers_replace (res, "Last-Modified", modified);
      if (if_none && !strcmp (if_none, etag))
        {
          soup_server_message_set_status (msg, SOUP_STATUS_NOT_MODIFIED, NULL);
          return;
        }
      xml = make_feed (server, "Tone Talk", NULL, 1, server->version >= 2 ? 4 : 3, "audio");
      respond (msg, SOUP_STATUS_OK, "application/rss+xml", xml, strlen (xml));
    }
  else if (!strcmp (path, "/old.xml"))
    redirect (msg, SOUP_STATUS_MOVED_PERMANENTLY, "/feed.xml");
  else if (!strcmp (path, "/new-url.xml"))
    {
      g_autofree char *extra = g_strdup_printf ("<itunes:new-feed-url>%s/feed.xml</itunes:new-feed-url>",
                                                server->base);
      g_autofree char *xml = make_feed (server, "Tone Talk", extra, 1, 3, "audio");

      respond (msg, SOUP_STATUS_OK, "application/rss+xml", xml, strlen (xml));
    }
  else if (!strcmp (path, "/paged.xml") || !strcmp (path, "/paged2.xml"))
    {
      gboolean first = !strcmp (path, "/paged.xml");
      g_autofree char *extra = first ? g_strdup_printf ("<atom:link rel=\"next\" href=\"%s/paged2.xml\"/>",
                                                        server->base)
                                     : NULL;
      g_autofree char *xml = make_feed (server, "Paged Tones", extra, first ? 2 : 1, first ? 3 : 2, "audio");

      respond (msg, SOUP_STATUS_OK, "application/rss+xml", xml, strlen (xml));
    }
  else if (!strcmp (path, "/page.html"))
    {
      g_autofree char *html = g_strdup_printf ("<!DOCTYPE html><html><head><title>Tone Talk</title>"
                                               "<link rel=\"alternate\" type=\"application/rss+xml\" "
                                               "title=\"Tone Talk\" href=\"/feed.xml\"></head>"
                                               "<body><p>Our podcast.</p></body></html>");

      respond (msg, SOUP_STATUS_OK, "text/html", html, strlen (html));
    }
  else if (!strcmp (path, "/chapters.json"))
    {
      static const char json[] = "{\"version\":\"1.2.0\",\"chapters\":[{\"startTime\":0,\"title\":\"Hello\"},"
                                 "{\"startTime\":1,\"title\":\"Middle\"},{\"startTime\":2.5,\"title\":\"End\"}]}";

      respond (msg, SOUP_STATUS_OK, "application/json+chapters", json, strlen (json));
    }
  else if ((!strcmp (path, "/directory/fyyd") || !strcmp (path, "/directory/gpodder")) && query
           && !g_strcmp0 (g_hash_table_lookup (query, path[11] == 'f' ? "title" : "q"), POD_TEST_ELSEWHERE))
    {
      /* a podcast Apple lists without its feed, looked for in the other directories: fyyd lists it at an address it
       * has left (410), gpodder.net at its feed, and another of that title by someone else */
      g_autofree char *json = path[11] == 'f'
        ? g_strdup_printf ("{\"status\":1,\"data\":[{\"title\":\"%s\",\"author\":\"Test Author\","
                           "\"xmlURL\":\"%s/gone.xml\"}]}", POD_TEST_ELSEWHERE, server->base)
        : g_strdup_printf ("[{\"title\":\"%s\",\"author\":\"Someone Else\",\"url\":\"%s/unavailable.xml\"},"
                           "{\"title\":\"%s\",\"author\":\"Test Author (test@example.com)\","
                           "\"url\":\"%s/feed.xml\"}]",
                           POD_TEST_ELSEWHERE, server->base, POD_TEST_ELSEWHERE, server->base);

      respond (msg, SOUP_STATUS_OK, "application/json", json, strlen (json));
    }
  else if (g_str_has_prefix (path, "/directory/"))
    {
      /* the directories' answers (tests/data/directory), for pages that search with POD_DIRECTORY_URL set to
       * /directory */
      static const char *const answers[][2] = { { "/directory/itunes", "itunes-search.json" },
                                                { "/directory/itunes-top", "itunes-top.json" },
                                                { "/directory/itunes-lookup", "itunes-lookup.json" },
                                                { "/directory/fyyd", "fyyd.json" },
                                                { "/directory/gpodder", "gpodder.json" } };
      const char *dir = g_getenv ("POD_TEST_DATA");

      for (guint i = 0; i < G_N_ELEMENTS (answers); i++)
        if (!strcmp (path, answers[i][0]) && dir)
          {
            g_autofree char *file = g_build_filename (dir, answers[i][1], NULL);
            g_autofree char *json = NULL;
            gsize size;

            if (g_file_get_contents (file, &json, &size, NULL))
              {
                respond (msg, SOUP_STATUS_OK, "application/json", json, size);
                return;
              }
          }
      respond (msg, SOUP_STATUS_NOT_FOUND, "text/plain", "not here", 8);
    }
  else if (!strcmp (path, "/cover.png"))
    {
      /* the PNG signature and a few bytes: the cache does not read pictures */
      static const char png[] = "\x89PNG\r\n\x1a\nnot really a picture";

      respond (msg, SOUP_STATUS_OK, "image/png", png, sizeof png - 1);
    }
  else if (!strcmp (path, "/permanent"))
    redirect (msg, SOUP_STATUS_MOVED_PERMANENTLY, "/feed.xml");
  else if (!strcmp (path, "/permanent2"))
    redirect (msg, SOUP_STATUS_PERMANENT_REDIRECT, "/permanent");
  else if (!strcmp (path, "/temporary"))
    redirect (msg, SOUP_STATUS_FOUND, "/feed.xml");
  else if (!strcmp (path, "/mixed"))
    redirect (msg, SOUP_STATUS_MOVED_PERMANENTLY, "/temporary");
  else if (!strcmp (path, "/loop"))
    redirect (msg, SOUP_STATUS_FOUND, "/loop");
  else if (!strcmp (path, "/chain"))
    redirect (msg, SOUP_STATUS_MOVED_PERMANENTLY, "/chain2");
  else if (!strcmp (path, "/chain2"))
    redirect (msg, SOUP_STATUS_PERMANENT_REDIRECT, "/chain3");
  else if (!strcmp (path, "/chain3"))
    redirect (msg, SOUP_STATUS_MOVED_PERMANENTLY, "/feed.xml");
  else if (!strcmp (path, "/nowhere"))
    soup_server_message_set_status (msg, SOUP_STATUS_MOVED_PERMANENTLY, NULL);
  else if (!strcmp (path, "/gone.xml"))
    respond (msg, SOUP_STATUS_GONE, "text/plain", "gone", 4);
  else if (!strcmp (path, "/unavailable.xml"))
    respond (msg, SOUP_STATUS_SERVICE_UNAVAILABLE, "text/plain", "later", 5);
  else if (!strcmp (path, "/empty.xml"))
    /* a firewall's challenge: accepted, and nothing in it */
    respond (msg, SOUP_STATUS_ACCEPTED, "text/html", "", 0);
  else if (!strcmp (path, "/ua.xml"))
    {
      const char *agent = soup_message_headers_get_one (req, "User-Agent");

      if (!agent || !*agent)
        respond (msg, SOUP_STATUS_FORBIDDEN, "text/plain", "no robots", 9);
      else if (strstr (agent, "(+http"))
        serve_nothing (msg);
      else
        {
          g_autofree char *xml = make_feed (server, "Tone Talk", NULL, 1, 3, "audio");

          respond (msg, SOUP_STATUS_OK, "application/rss+xml", xml, strlen (xml));
        }
    }
  else if (!strcmp (path, "/gzip.xml") || !strcmp (path, "/deflate.xml"))
    {
      const char *encoding = !strcmp (path, "/gzip.xml") ? "gzip" : "deflate";
      g_autofree char *xml = make_feed (server, "Packed Tones", NULL, 1, 3, "audio");
      g_autoptr (GBytes) packed = compress (xml, strlen (xml), encoding);

      soup_message_headers_replace (res, "Content-Encoding", encoding);
      respond (msg, SOUP_STATUS_OK, "application/rss+xml", g_bytes_get_data (packed, NULL),
               g_bytes_get_size (packed));
    }
  else if (!strcmp (path, "/huge.xml"))
    {
      g_autofree char *xml = make_many (server, server->many);

      respond (msg, SOUP_STATUS_OK, "application/rss+xml", xml, strlen (xml));
    }
  else if (!strcmp (path, "/cp1251.xml") || !strcmp (path, "/cp1255.xml"))
    {
      /* the encoding in the Content-Type alone, none in the XML */
      gboolean russian = !strcmp (path, "/cp1251.xml");
      const char *charset = russian ? "windows-1251" : "windows-1255";
      const char *title = russian ? "Подкаст о звуках" : "פודקאסט של צלילים";
      g_autofree char *utf8 = g_strdup_printf ("<?xml version=\"1.0\"?>\n<rss version=\"2.0\"><channel>"
                                               "<title>%s</title><description>%s</description>"
                                               "<item><title>%s 1</title><guid>enc-1</guid>"
                                               "<enclosure url=\"%s/audio/1.wav\" length=\"1000\" "
                                               "type=\"audio/x-wav\"/></item></channel></rss>\n",
                                               title, title, title, server->base);
      gsize len = 0;
      g_autofree char *body = g_convert (utf8, -1, charset, "UTF-8", NULL, &len, NULL);
      g_autofree char *type = g_strdup_printf ("application/rss+xml; charset=%s", charset);

      g_assert_nonnull (body);
      respond (msg, SOUP_STATUS_OK, type, body, len);
    }
  else if (!strcmp (path, "/break-once.xml"))
    {
      /* a kept-alive connection the server had closed: the first ask gets nothing */
      if (pod_test_server_hits (server, path) == 1)
        serve_nothing (msg);
      else
        {
          g_autofree char *xml = make_feed (server, "Tone Talk", NULL, 1, 3, "audio");

          respond (msg, SOUP_STATUS_OK, "application/rss+xml", xml, strlen (xml));
        }
    }
  else if (!strcmp (path, "/slow.xml"))
    {
      /* a server that takes the request and never answers */
      soup_server_message_pause (msg);
      server->paused = g_list_prepend (server->paused, g_object_ref (msg));
    }
  else if (!strcmp (path, "/big"))
    {
      gsize size = 1024 * 1024 + 1;
      g_autofree char *body = g_malloc0 (size);

      respond (msg, SOUP_STATUS_OK, "application/octet-stream", body, size);
    }
  else if (sscanf (path, "/busy/%d.wav", &n) == 1)
    respond (msg, SOUP_STATUS_SERVICE_UNAVAILABLE, "text/plain", "busy", 4);
  else if ((sscanf (path, "/audio/%d.wav", &n) == 1 || sscanf (path, "/broken/%d.wav", &n) == 1
            || sscanf (path, "/html/%d.wav", &n) == 1 || sscanf (path, "/held/%d.wav", &n) == 1)
           && n >= 1 && n <= 4)
    {
      g_autoptr (GBytes) wav = pod_test_tone_wav (server->seconds, 220 * n);
      g_autofree char *etag = g_strdup_printf ("\"wav-%d-%u\"", n, server->tag);

      if (g_str_has_prefix (path, "/html/"))
        {
          static const char page[] = "<html><body>Sign in to the Wi-Fi</body></html>";

          respond (msg, SOUP_STATUS_OK, "text/html", page, strlen (page));
        }
      else if (g_str_has_prefix (path, "/broken/")
               && GPOINTER_TO_UINT (g_hash_table_lookup (server->broken, path)) < server->breaks
               && !soup_message_headers_get_one (req, "Range"))
        {
          count (server->broken, path);
          serve_broken (msg, wav, etag);
        }
      else if (g_str_has_prefix (path, "/held/"))
        serve_held (server, msg, wav, etag);
      else
        serve_file (server, msg, path, wav, etag, "audio/x-wav");
    }
  else
    respond (msg, SOUP_STATUS_NOT_FOUND, "text/plain", "not here", 8);
}

PodTestServer *
pod_test_server_new (void)
{
  PodTestServer *server = g_new0 (PodTestServer, 1);
  g_autoptr (GError) error = NULL;
  GSList *uris;
  GUri *uri;

  server->soup = soup_server_new ("server-header", "pod-test", NULL);
  server->hits = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  server->range_hits = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  server->broken = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  server->version = 1;
  server->seconds = 3;
  server->breaks = 1;
  server->many = 2000;
  if (!soup_server_listen_local (server->soup, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error))
    g_error ("the test server: %s", error->message);
  soup_server_add_handler (server->soup, NULL, handle, server, NULL);
  uris = soup_server_get_uris (server->soup);
  uri = uris->data;
  server->base = g_strdup_printf ("http://127.0.0.1:%d", g_uri_get_port (uri));
  g_slist_free_full (uris, (GDestroyNotify) g_uri_unref);
  return server;
}

void
pod_test_server_free (PodTestServer *server)
{
  if (!server)
    return;
  for (GList *l = server->paused; l; l = l->next)
    soup_server_message_unpause (l->data);
  g_list_free_full (server->paused, g_object_unref);
  for (GList *l = server->held; l; l = l->next)
    {
      Held *h = l->data;

      g_io_stream_close (h->stream, NULL, NULL);
      g_object_unref (h->stream);
      g_bytes_unref (h->rest);
      g_free (h);
    }
  g_list_free (server->held);
  soup_server_disconnect (server->soup);
  g_object_unref (server->soup);
  g_hash_table_unref (server->hits);
  g_hash_table_unref (server->range_hits);
  g_hash_table_unref (server->broken);
  g_free (server->base);
  g_free (server);
}

/* ---- waiting ---------------------------------------------------------------------------------------------------- */

static gboolean
on_timeout (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

gboolean
pod_test_wait (gboolean *flag, guint seconds)
{
  gboolean timed_out = FALSE;
  guint id = g_timeout_add_seconds (seconds, on_timeout, &timed_out);

  while (!*flag && !timed_out)
    g_main_context_iteration (NULL, TRUE);
  if (!timed_out)
    g_source_remove (id);
  return *flag;
}

void
pod_test_spin (guint ms)
{
  gboolean done = FALSE;

  g_timeout_add (ms, on_timeout, &done);
  while (!done)
    g_main_context_iteration (NULL, TRUE);
}

void
pod_test_remove_tree (const char *path)
{
  g_autoptr (GDir) dir = NULL;
  const char *name;

  /* only what a test made under the temporary folder */
  g_return_if_fail (path && g_str_has_prefix (path, g_get_tmp_dir ()) && strlen (path) > strlen (g_get_tmp_dir ()) + 1);
  dir = g_dir_open (path, 0, NULL);
  while (dir && (name = g_dir_read_name (dir)))
    {
      g_autofree char *child = g_build_filename (path, name, NULL);

      if (g_file_test (child, G_FILE_TEST_IS_DIR) && !g_file_test (child, G_FILE_TEST_IS_SYMLINK))
        pod_test_remove_tree (child);
      else
        g_unlink (child);
    }
  g_rmdir (path);
}
