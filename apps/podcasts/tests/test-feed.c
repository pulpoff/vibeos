/* pod-feed: RSS 2.0 with the iTunes tags, Podcasting 2.0 and Podlove chapters; Atom with enclosures and a next page;
 * a paged feed; relative addresses; malformed feeds (a bare "&", "&nbsp;", a tag left open, Latin-1 bytes, a byte
 * order mark and blank lines before the declaration, a prefix never declared); what is not a feed; a web page's
 * feeds; the dates, durations and times feeds write; addresses resolved. */
#include <string.h>

#include "pod-feed.h"

static char *
fixture (const char *name, gsize *length)
{
  g_autofree char *path = g_build_filename (g_getenv ("POD_TEST_DATA"), name, NULL);
  g_autoptr (GError) error = NULL;
  char *data = NULL;

  g_assert_true (g_file_get_contents (path, &data, length, &error));
  g_assert_no_error (error);
  return data;
}

static PodParsed *
parse_fixture (const char *name, const char *base)
{
  gsize length;
  g_autofree char *data = fixture (name, &length);
  g_autoptr (GError) error = NULL;
  PodParsed *parsed = pod_feed_parse (data, length, base, &error);

  g_assert_no_error (error);
  g_assert_nonnull (parsed);
  return parsed;
}

static gint64
utc (int y, int mo, int d, int h, int mi, int s)
{
  g_autoptr (GDateTime) dt = g_date_time_new_utc (y, mo, d, h, mi, s);

  return g_date_time_to_unix (dt);
}

static void
test_rss (void)
{
  g_autoptr (PodParsed) feed = parse_fixture ("feed-rss.xml", "https://example.com/tone-hour/feed.xml");
  PodItem *item;
  PodChapter *chapter;
  PodLink *link;

  g_assert_cmpstr (feed->title, ==, "The Tone Hour");
  g_assert_cmpstr (feed->link, ==, "https://example.com/tone-hour/");
  g_assert_cmpstr (feed->author, ==, "Ada Example");
  g_assert_cmpstr (feed->image, ==, "https://example.com/tone-hour/cover.jpg");
  g_assert_cmpstr (feed->language, ==, "en-gb");
  g_assert_cmpstr (feed->description, ==, "<p>A show about <b>sine waves</b> &amp; their friends.</p>");
  g_assert_cmpstr (feed->type, ==, "serial");
  g_assert_cmpstr (feed->new_url, ==, "https://example.org/tone-hour/rss");
  g_assert_true (feed->complete);
  g_assert_null (feed->next_url);
  g_assert_cmpuint (feed->funding->len, ==, 2);
  link = feed->funding->pdata[0];
  g_assert_cmpstr (link->url, ==, "https://example.com/support");
  g_assert_cmpstr (link->text, ==, "Support the show");
  g_assert_cmpuint (feed->items->len, ==, 4);

  item = feed->items->pdata[0];
  g_assert_cmpstr (item->title, ==, "Episode 3: Square waves");
  g_assert_cmpstr (item->guid, ==, "tone-hour-3");
  g_assert_cmpstr (item->link, ==, "https://example.com/tone-hour/3");
  /* content:encoded before description */
  g_assert_cmpstr (item->description, ==, "<p>Long notes. Chapters at 01:30 and 1:02:03.</p>");
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.com/tone-hour/3.mp3");
  g_assert_cmpstr (item->mime, ==, "audio/mpeg");
  g_assert_cmpint (item->size, ==, 12345678);
  g_assert_cmpint (item->pub_date, ==, utc (2025, 12, 15, 7, 30, 0));
  g_assert_cmpint (item->duration_ms, ==, 3723000);
  g_assert_cmpstr (item->image, ==, "https://example.com/tone-hour/3.jpg");
  g_assert_cmpint (item->number, ==, 3);
  g_assert_cmpint (item->season, ==, 2);
  g_assert_cmpstr (item->episode_type, ==, "full");
  g_assert_cmpstr (item->chapters_url, ==, "https://example.com/tone-hour/3.chapters.json");
  g_assert_cmpstr (item->chapters_type, ==, "application/json+chapters");
  /* VTT is the transcript read best */
  g_assert_cmpstr (item->transcript_url, ==, "https://example.com/tone-hour/3.vtt");
  g_assert_cmpstr (item->transcript_type, ==, "text/vtt");
  g_assert_null (item->chapters);

  item = feed->items->pdata[1];
  /* an empty guid is none */
  g_assert_null (item->guid);
  g_assert_cmpstr (item->description, ==, "Summary only.");
  /* the picture is passed over for the first sound */
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.com/tone-hour/2.m4a");
  g_assert_cmpstr (item->mime, ==, "audio/x-m4a");
  g_assert_cmpint (item->size, ==, 2000);
  g_assert_cmpint (item->pub_date, ==, utc (2025, 12, 7, 18, 0, 0));
  g_assert_cmpint (item->duration_ms, ==, 3723000);
  g_assert_null (item->image);
  g_assert_nonnull (item->chapters);
  g_assert_cmpuint (item->chapters->len, ==, 2);
  chapter = item->chapters->pdata[0];
  g_assert_cmpint (chapter->start_ms, ==, 0);
  g_assert_cmpstr (chapter->title, ==, "Intro");
  g_assert_cmpstr (chapter->image, ==, "https://example.com/intro.png");
  chapter = item->chapters->pdata[1];
  g_assert_cmpint (chapter->start_ms, ==, 600500);
  g_assert_cmpstr (chapter->title, ==, "Second");
  g_assert_cmpstr (chapter->url, ==, "https://example.com/second");

  item = feed->items->pdata[2];
  /* Media RSS when there is no enclosure */
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.com/tone-hour/1.ogg");
  g_assert_cmpstr (item->mime, ==, "audio/ogg");
  g_assert_cmpint (item->size, ==, 4000);
  g_assert_cmpint (item->duration_ms, ==, 62000);
  g_assert_cmpstr (item->image, ==, "https://example.com/tone-hour/1-thumb.jpg");
  g_assert_cmpint (item->pub_date, ==, utc (2025, 11, 1, 5, 0, 0));

  item = feed->items->pdata[3];
  g_assert_cmpstr (item->title, ==, "A text-only post");
  g_assert_null (item->enclosure_url);
  g_assert_cmpint (item->pub_date, ==, 0);
  g_assert_cmpint (item->duration_ms, ==, 0);
}

static void
test_atom (void)
{
  g_autoptr (PodParsed) feed = parse_fixture ("feed-atom.xml", "https://example.org/somewhere/else.xml");
  PodItem *item;

  g_assert_cmpstr (feed->title, ==, "Atom Waves");
  g_assert_cmpstr (feed->description, ==, "Waves, in Atom.");
  g_assert_cmpstr (feed->link, ==, "https://example.org/");
  g_assert_cmpstr (feed->author, ==, "Bea Example");
  /* xml:base */
  g_assert_cmpstr (feed->image, ==, "https://example.org/atom/logo.png");
  g_assert_cmpstr (feed->next_url, ==, "https://example.org/atom/feed.atom?page=2");
  g_assert_cmpstr (feed->language, ==, "de");
  g_assert_cmpuint (feed->items->len, ==, 2);

  item = feed->items->pdata[0];
  g_assert_cmpstr (item->guid, ==, "urn:example:wave-2");
  g_assert_cmpstr (item->link, ==, "https://example.org/atom/waves/2.html");
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.org/atom/waves/2.mp3");
  g_assert_cmpstr (item->mime, ==, "audio/mpeg");
  g_assert_cmpint (item->size, ==, 555);
  /* published, not updated */
  g_assert_cmpint (item->pub_date, ==, utc (2025, 12, 1, 9, 0, 0));
  /* content before summary, its HTML as HTML */
  g_assert_cmpstr (item->description, ==, "<p>The <i>content</i>.</p>");

  item = feed->items->pdata[1];
  g_assert_cmpstr (item->link, ==, "https://example.org/atom/waves/1.html");
  g_assert_cmpstr (item->enclosure_url, ==, "https://cdn.example.org/1.mp4");
  g_assert_cmpstr (item->mime, ==, "video/mp4");
  g_assert_cmpint (item->pub_date, ==, utc (2025, 11, 1, 9, 0, 0));
  g_assert_nonnull (strstr (item->description, "<b>content</b>"));
}

static void
test_paged (void)
{
  g_autoptr (PodParsed) feed = parse_fixture ("feed-page2.xml", "https://example.com/paged/feed.xml?page=2");
  PodItem *item;

  g_assert_cmpstr (feed->next_url, ==, "https://example.com/paged/feed.xml?page=3");
  g_assert_cmpuint (feed->items->len, ==, 1);
  item = feed->items->pdata[0];
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.com/paged/old.mp3");
}

static void
test_relative (void)
{
  g_autoptr (PodParsed) feed = parse_fixture ("feed-relative.xml", "https://example.com/feeds/rel.xml");
  PodItem *item;

  g_assert_cmpstr (feed->link, ==, "https://example.com/relative/");
  g_assert_cmpstr (feed->image, ==, "https://example.com/feeds/img/cover.png");
  item = feed->items->pdata[0];
  g_assert_cmpstr (item->link, ==, "https://example.com/feeds/items/here.html");
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.com/feeds/audio/here.mp3");
  item = feed->items->pdata[1];
  g_assert_cmpstr (item->enclosure_url, ==, "https://cdn.example.net/there.mp3");
  item = feed->items->pdata[2];
  /* no type: guessed from the address */
  g_assert_cmpstr (item->enclosure_url, ==, "https://other.example.org/x.opus?token=1");
  g_assert_cmpstr (item->mime, ==, "audio/ogg");

  /* without an address of its own, relative ones stay as they are */
  {
    gsize length;
    g_autofree char *data = fixture ("feed-relative.xml", &length);
    g_autoptr (PodParsed) bare = pod_feed_parse (data, length, NULL, NULL);

    g_assert_nonnull (bare);
    g_assert_cmpstr (((PodItem *) bare->items->pdata[0])->enclosure_url, ==, "audio/here.mp3");
  }
}

static void
test_malformed (void)
{
  g_autoptr (PodParsed) feed = parse_fixture ("feed-malformed.xml", "https://example.com/broken/feed.xml");
  PodItem *item;

  g_assert_cmpstr (feed->title, ==, "Broken & Bold Tones");
  g_assert_cmpstr (feed->description, ==, "Has\xc2\xa0" "a non-breaking space and <b>an unclosed tag</b>");
  g_assert_cmpuint (feed->items->len, ==, 2);
  item = feed->items->pdata[0];
  g_assert_cmpstr (item->title, ==, "Still readable");
  /* an undeclared itunes: prefix still read */
  g_assert_cmpint (item->duration_ms, ==, (45 * 60 + 10) * 1000);
  g_assert_cmpint (item->pub_date, ==, utc (2025, 12, 15, 16, 30, 0));
  g_assert_cmpstr (item->enclosure_url, ==, "https://example.com/broken/1.mp3?a=1&b=2");
  /* a length that is no number: unknown */
  g_assert_cmpint (item->size, ==, 0);
  item = feed->items->pdata[1];
  g_assert_true (g_str_has_prefix (item->title, "Second one"));
}

static void
test_encodings (void)
{
  /* Latin-1 bytes, declared so */
  static const char latin1[] = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?>\n"
                               "<rss version=\"2.0\"><channel><title>Caf\xe9 Tones</title>"
                               "<item><title>Na\xefve \x93quotes\x94</title></item></channel></rss>";
  /* Windows-1252 bytes said to be UTF-8 (or not said at all) */
  static const char liar[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><rss><channel><title>R\xe9sum\xe9 \x80"
                             "</title></channel></rss>";
  /* a byte order mark, then blank lines before the declaration */
  static const char bom[] = "\xef\xbb\xbf\n\n  <?xml version=\"1.0\"?><rss><channel><title>BOM \xc3\xa9</title>"
                            "</channel></rss>";
  /* UTF-8 said to be Latin-1 */
  static const char utf8_liar[] = "<?xml version=\"1.0\" encoding=\"iso-8859-1\"?><rss><channel>"
                                  "<title>Gr\xc3\xbc\xc3\x9f" "e</title></channel></rss>";
  /* an encoding nobody knows, its bytes Windows-1252 */
  static const char unknown[] = "<?xml version=\"1.0\" encoding=\"x-made-up\"?><rss><channel>"
                                "<title>Caf\xe9</title></channel></rss>";
  g_autoptr (GError) error = NULL;
  g_autoptr (PodParsed) a = pod_feed_parse (latin1, -1, NULL, &error);
  g_autoptr (PodParsed) b = NULL, c = NULL, d = NULL, e = NULL, f = NULL;
  g_autofree char *utf16 = NULL;
  gsize utf16_length = 0;

  g_assert_no_error (error);
  g_assert_cmpstr (a->title, ==, "Café Tones");
  g_assert_cmpstr (((PodItem *) a->items->pdata[0])->title, ==, "Naïve “quotes”");
  b = pod_feed_parse (liar, -1, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (b->title, ==, "Résumé €");
  c = pod_feed_parse (bom, -1, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (c->title, ==, "BOM é");
  d = pod_feed_parse (utf8_liar, -1, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (d->title, ==, "Grüße");
  e = pod_feed_parse (unknown, -1, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (e->title, ==, "Café");
  /* UTF-16 with its byte order mark, declared so */
  {
    g_autofree char *body = g_convert ("<?xml version=\"1.0\" encoding=\"UTF-16\"?><rss><channel>"
                                       "<title>Sechzehn ✓</title></channel></rss>", -1, "UTF-16LE", "UTF-8", NULL,
                                       &utf16_length, NULL);

    g_assert_nonnull (body);
    utf16 = g_malloc (utf16_length + 2);
    utf16[0] = (char) 0xFF;
    utf16[1] = (char) 0xFE;
    memcpy (utf16 + 2, body, utf16_length);
  }
  f = pod_feed_parse (utf16, utf16_length + 2, NULL, &error);
  g_assert_no_error (error);
  g_assert_cmpstr (f->title, ==, "Sechzehn ✓");
}

static void
test_errors (void)
{
  static const char junk[] = "\x01\x02\x03\x89PNG\x0d\x0a\x1a\x0a\x00\x00garbage";
  static const char opml[] = "<?xml version=\"1.0\"?><opml version=\"2.0\"><body><outline xmlUrl=\"x\"/></body></opml>";
  static const char other[] = "<?xml version=\"1.0\"?><svg xmlns=\"http://www.w3.org/2000/svg\"/>";
  gsize length;
  g_autofree char *html = fixture ("page.html", &length);
  GError *error = NULL;

  g_assert_null (pod_feed_parse (html, length, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_HTML);
  g_clear_error (&error);
  g_assert_null (pod_feed_parse ("<html><body><rss>no</rss></body></html>", -1, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_HTML);
  g_clear_error (&error);
  g_assert_null (pod_feed_parse (opml, -1, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED);
  g_clear_error (&error);
  g_assert_null (pod_feed_parse (other, -1, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED);
  g_clear_error (&error);
  g_assert_null (pod_feed_parse (junk, sizeof junk - 1, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML);
  g_clear_error (&error);
  /* nothing at all (a server's empty answer) is said apart from what is not XML */
  g_assert_null (pod_feed_parse ("", 0, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_EMPTY);
  g_clear_error (&error);
  g_assert_null (pod_feed_parse (" \r\n\t ", -1, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_EMPTY);
  g_clear_error (&error);
  g_assert_null (pod_feed_parse ("just words, no tags", -1, NULL, &error));
  g_assert_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML);
  g_clear_error (&error);
}

/* a feed that declares no encoding: the server's (Content-Type's charset) when its text is not UTF-8 */
static void
test_charset (void)
{
  /* "Радио" in Windows-1251, then in UTF-8 */
  static const char cp1251[] = "<rss version=\"2.0\"><channel><title>\xd0\xe0\xe4\xe8\xee</title></channel></rss>";
  static const char utf8[] = "<rss version=\"2.0\"><channel><title>\xd0\xa0\xd0\xb0\xd0\xb4\xd0\xb8\xd0\xbe"
                             "</title></channel></rss>";
  static const char declared[] = "<?xml version=\"1.0\" encoding=\"windows-1251\"?>"
                                 "<rss version=\"2.0\"><channel><title>\xd0\xe0\xe4\xe8\xee</title></channel></rss>";
  g_autoptr (GError) error = NULL;
  PodParsed *parsed;

  parsed = pod_feed_parse_charset (cp1251, -1, NULL, "windows-1251", &error);
  g_assert_no_error (error);
  g_assert_cmpstr (parsed->title, ==, "Радио");
  pod_parsed_free (parsed);
  /* the server's name in any case */
  parsed = pod_feed_parse_charset (cp1251, -1, NULL, "Windows-1251", &error);
  g_assert_no_error (error);
  g_assert_cmpstr (parsed->title, ==, "Радио");
  pod_parsed_free (parsed);
  /* UTF-8 stays UTF-8, whatever the server says */
  parsed = pod_feed_parse_charset (utf8, -1, NULL, "windows-1251", &error);
  g_assert_no_error (error);
  g_assert_cmpstr (parsed->title, ==, "Радио");
  pod_parsed_free (parsed);
  /* the feed's own declaration first */
  parsed = pod_feed_parse_charset (declared, -1, NULL, "iso-8859-5", &error);
  g_assert_no_error (error);
  g_assert_cmpstr (parsed->title, ==, "Радио");
  pod_parsed_free (parsed);
  /* a name that is no encoding: read as any text that is not UTF-8 (valid UTF-8 comes out, never a failure) */
  parsed = pod_feed_parse_charset (cp1251, -1, NULL, "no-such-charset", &error);
  g_assert_no_error (error);
  g_assert_true (g_utf8_validate (parsed->title, -1, NULL));
  pod_parsed_free (parsed);
}

static void
test_rdf (void)
{
  static const char rdf[] = "<?xml version=\"1.0\"?>"
    "<rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\" xmlns=\"http://purl.org/rss/1.0/\""
    " xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
    "<channel><title>RDF Tones</title></channel>"
    "<item><title>One</title><dc:date>2025-01-02T03:04:05Z</dc:date></item></rdf:RDF>";
  g_autoptr (PodParsed) feed = pod_feed_parse (rdf, -1, NULL, NULL);

  g_assert_nonnull (feed);
  g_assert_cmpstr (feed->title, ==, "RDF Tones");
  g_assert_cmpuint (feed->items->len, ==, 1);
  g_assert_cmpint (((PodItem *) feed->items->pdata[0])->pub_date, ==, utc (2025, 1, 2, 3, 4, 5));
}

static void
test_discover (void)
{
  gsize length;
  g_autofree char *html = fixture ("page.html", &length);
  g_autoptr (GPtrArray) found = pod_feed_discover (html, length, "https://example.com/index.html");
  PodLink *link;

  g_assert_cmpuint (found->len, ==, 3);
  link = found->pdata[0];
  /* relative to <base href> */
  g_assert_cmpstr (link->url, ==, "https://example.com/site/feed.xml");
  g_assert_cmpstr (link->text, ==, "Tone Hour (MP3)");
  link = found->pdata[1];
  g_assert_cmpstr (link->url, ==, "https://example.com/site/feed.atom");
  link = found->pdata[2];
  g_assert_cmpstr (link->url, ==, "https://example.com/other.xml");
  g_assert_null (link->text);

  g_clear_pointer (&found, g_ptr_array_unref);
  found = pod_feed_discover ("<p>nothing here</p>", -1, NULL);
  g_assert_cmpuint (found->len, ==, 0);
}

static void
test_dates (void)
{
  gint64 noon = utc (2025, 12, 15, 12, 0, 0);

  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 12:00:00 GMT"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 12:00:00 +0000"), ==, noon);
  g_assert_cmpint (pod_parse_date ("15 Dec 2025 12:00:00 Z"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon,15 Dec 2025 13:00:00 +0100"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 13:00:00 +01:00"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 07:00:00 EST"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 04:00:00 PST"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 13:00:00 CET"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 14:00:00 CEST"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 08:00:00 EDT"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 13:00:00 BST"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Monday, 15 December 2025 12:00:00 UTC"), ==, noon);
  g_assert_cmpint (pod_parse_date ("15 dec 25 12:00 gmt"), ==, noon);
  g_assert_cmpint (pod_parse_date ("  Mon,   15  DEC   2025   12:00:00   GMT  "), ==, noon);
  g_assert_cmpint (pod_parse_date ("Dec 15 2025 12:00:00 GMT"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025 12:00:00"), ==, noon);
  g_assert_cmpint (pod_parse_date ("Mon, 15 Dec 2025"), ==, utc (2025, 12, 15, 0, 0, 0));
  g_assert_cmpint (pod_parse_date ("Tue, 5 Jan 99 01:02:03 GMT"), ==, utc (1999, 1, 5, 1, 2, 3));
  g_assert_cmpint (pod_parse_date ("Fri, 05 Jan 2024 10:00:00.000 GMT"), ==, utc (2024, 1, 5, 10, 0, 0));
  g_assert_cmpint (pod_parse_date ("2025-12-15T12:00:00Z"), ==, noon);
  g_assert_cmpint (pod_parse_date ("2025-12-15T13:00:00.123+01:00"), ==, noon);
  g_assert_cmpint (pod_parse_date ("2025-12-15 12:00:00"), ==, noon);
  g_assert_cmpint (pod_parse_date ("2025-12-15"), ==, utc (2025, 12, 15, 0, 0, 0));
  g_assert_cmpint (pod_parse_date ("Sun, 29 Feb 2024 00:00:00 GMT"), ==, utc (2024, 2, 29, 0, 0, 0));
  /* unreadable */
  g_assert_cmpint (pod_parse_date (NULL), ==, 0);
  g_assert_cmpint (pod_parse_date (""), ==, 0);
  g_assert_cmpint (pod_parse_date ("yesterday"), ==, 0);
  g_assert_cmpint (pod_parse_date ("31 Feb 2025 00:00:00 GMT"), ==, 0);
  g_assert_cmpint (pod_parse_date ("15 Dec 2025 25:00:00 GMT"), ==, 0);
  g_assert_cmpint (pod_parse_date ("2025-13-45T00:00:00Z"), ==, 0);
}

static void
test_durations (void)
{
  g_assert_cmpint (pod_parse_duration_ms ("1:02:03"), ==, 3723000);
  g_assert_cmpint (pod_parse_duration_ms ("01:02:03"), ==, 3723000);
  g_assert_cmpint (pod_parse_duration_ms ("62:03"), ==, 3723000);
  g_assert_cmpint (pod_parse_duration_ms ("3723"), ==, 3723000);
  g_assert_cmpint (pod_parse_duration_ms ("3723.5"), ==, 3723500);
  g_assert_cmpint (pod_parse_duration_ms (" 45:10 "), ==, 2710000);
  g_assert_cmpint (pod_parse_duration_ms ("00:00:01,250"), ==, 1250);
  g_assert_cmpint (pod_parse_duration_ms ("PT1H2M3S"), ==, 3723000);
  g_assert_cmpint (pod_parse_duration_ms ("PT45M"), ==, 2700000);
  g_assert_cmpint (pod_parse_duration_ms ("0"), ==, 0);
  g_assert_cmpint (pod_parse_duration_ms (""), ==, -1);
  g_assert_cmpint (pod_parse_duration_ms (NULL), ==, -1);
  g_assert_cmpint (pod_parse_duration_ms ("about an hour"), ==, -1);
  g_assert_cmpint (pod_parse_duration_ms ("1:2:3:4"), ==, -1);
  g_assert_cmpint (pod_parse_duration_ms ("-5"), ==, -1);
  g_assert_cmpint (pod_parse_duration_ms ("12:"), ==, -1);
  g_assert_cmpint (pod_parse_duration_ms ("1.5:00"), ==, -1);

  g_assert_cmpint (pod_parse_npt_ms ("00:10:00.500"), ==, 600500);
  g_assert_cmpint (pod_parse_npt_ms ("10:00"), ==, 600000);
  g_assert_cmpint (pod_parse_npt_ms ("12.25"), ==, 12250);
  g_assert_cmpint (pod_parse_npt_ms ("0"), ==, 0);
  g_assert_cmpint (pod_parse_npt_ms ("x"), ==, -1);
}

static void
test_resolve (void)
{
  g_autofree char *a = pod_resolve_url ("https://example.com/a/b.xml", "c.mp3");
  g_autofree char *b = pod_resolve_url ("https://example.com/a/b.xml", "/c.mp3");
  g_autofree char *c = pod_resolve_url ("https://example.com/a/b.xml", "//cdn.example.org/c.mp3");
  g_autofree char *d = pod_resolve_url ("https://example.com/a/b.xml", "http://other.example.net/x");
  g_autofree char *e = pod_resolve_url (NULL, "  rel.mp3 ");
  g_autofree char *f = pod_resolve_url ("https://example.com/a/b.xml", "../up.mp3");
  g_autofree char *g = pod_resolve_url ("https://example.com/", "mailto:me@example.com");

  g_assert_cmpstr (a, ==, "https://example.com/a/c.mp3");
  g_assert_cmpstr (b, ==, "https://example.com/c.mp3");
  g_assert_cmpstr (c, ==, "https://cdn.example.org/c.mp3");
  g_assert_cmpstr (d, ==, "http://other.example.net/x");
  g_assert_cmpstr (e, ==, "rel.mp3");
  g_assert_cmpstr (f, ==, "https://example.com/up.mp3");
  g_assert_cmpstr (g, ==, "mailto:me@example.com");
  g_assert_null (pod_resolve_url ("https://example.com/", NULL));
  g_assert_null (pod_resolve_url ("https://example.com/", "   "));
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/feed/rss", test_rss);
  g_test_add_func ("/feed/atom", test_atom);
  g_test_add_func ("/feed/paged", test_paged);
  g_test_add_func ("/feed/relative", test_relative);
  g_test_add_func ("/feed/malformed", test_malformed);
  g_test_add_func ("/feed/encodings", test_encodings);
  g_test_add_func ("/feed/errors", test_errors);
  g_test_add_func ("/feed/charset", test_charset);
  g_test_add_func ("/feed/rdf", test_rdf);
  g_test_add_func ("/feed/discover", test_discover);
  g_test_add_func ("/feed/dates", test_dates);
  g_test_add_func ("/feed/durations", test_durations);
  g_test_add_func ("/feed/resolve", test_resolve);
  return g_test_run ();
}
