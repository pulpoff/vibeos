/* The tests' web server, on 127.0.0.1 in the test's own main loop: a podcast's feed (made here, its enclosures on
 * this server), its episodes as short tones (WAV, made here: nothing recorded), chapters, a web page that names the
 * feed, a paged feed, and the ways servers go wrong:
 *
 *   /feed.xml             the feed, ETag "feed-vN" and Last-Modified: 304 to a request that has them
 *   /audio/N.wav          episode N, a tone of `seconds`, with ranges and If-Range on its ETag "wav-N-T"
 *   /broken/N.wav         episode N, which breaks off half way the first `breaks` times it is asked for
 *   /held/N.wav           episode N, its first half, then nothing until pod_test_server_release_held ()
 *   /busy/N.wav           503, every time
 *   /html/N.wav           a sign-in page (text/html) instead of the episode
 *   /permanent            301 to /feed.xml; /permanent2: 308 to /permanent
 *   /temporary            302 to /feed.xml; /mixed: 301 to /temporary
 *   /loop                 a redirect to itself
 *   /old.xml              the feed itself, until pod_test_server_move_old () makes it a 301 to /feed.xml
 *   /new-url.xml          a feed whose itunes:new-feed-url names /feed.xml
 *   /paged.xml            a feed of two pages (the second, /paged2.xml, repeats one of the first's episodes)
 *   /page.html            a web page whose <link rel="alternate"> names /feed.xml
 *   /chapters.json        Podcasting 2.0 chapters for episode 1
 *   /cover.png            a picture
 *   /directory/KIND       the directories' answers from POD_TEST_DATA (the UI test's tests/data/directory):
 *                         itunes, itunes-top, itunes-lookup, fyyd, gpodder; but fyyd's and gpodder.net's for the
 *                         title POD_TEST_ELSEWHERE (a podcast Apple lists without its feed): fyyd's at /gone.xml,
 *                         gpodder.net's at /feed.xml, and another podcast of that title by someone else
 *   /notfound             404; /gone.xml: 410; /unavailable.xml: 503
 *   /big                  a body larger than a test's limit (1 MiB)
 *   /chain                301 to /chain2, 308 to /chain3, 301 to /feed.xml
 *   /nowhere              a 301 without a Location
 *   /empty.xml            202 and nothing in it (a firewall's challenge)
 *   /ua.xml               the feed for an app that says what it is: 403 without a User-Agent, and the connection
 *                         dropped unanswered when it has a web address in it, "(+http", as www.npr.org's firewall does
 *   /gzip.xml             the feed, Content-Encoding gzip; /deflate.xml: deflate
 *   /huge.xml             a feed of many episodes (2000, pod_test_server_set_many), each its own
 *   /cp1251.xml           a Russian feed in windows-1251, which only the Content-Type's charset says;
 *                         /cp1255.xml: a Hebrew one in windows-1255
 *   /break-once.xml       the feed, but its first request's connection closed without an answer
 *   /slow.xml             no answer ever
 *
 * The feed has episodes 1 to 3 at version 1, and 4 too at version 2 (pod_test_server_set_version). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef struct _PodTestServer PodTestServer;

/* the podcast the directories other than Apple's list (/directory/fyyd, /directory/gpodder), by "Test Author" */
#define POD_TEST_ELSEWHERE "Elsewhere Tones"

PodTestServer *pod_test_server_new     (void);
void           pod_test_server_free    (PodTestServer *server);
/* "http://127.0.0.1:PORT" + `path` */
char          *pod_test_server_url     (PodTestServer *server, const char *path);
/* requests for `path` so far, and those that asked for a range */
guint          pod_test_server_hits    (PodTestServer *server, const char *path);
guint          pod_test_server_range_hits (PodTestServer *server, const char *path);
void           pod_test_server_set_version (PodTestServer *server, int version);
/* the episodes' files change: a new ETag, so that a resume starts again */
void           pod_test_server_touch_audio (PodTestServer *server);
void           pod_test_server_set_breaks  (PodTestServer *server, guint breaks);
/* /held/N.wav's answers held half sent now; the rest of them sent */
guint          pod_test_server_held        (PodTestServer *server);
void           pod_test_server_release_held (PodTestServer *server);
void           pod_test_server_move_old    (PodTestServer *server);
/* how long the episodes' tones are (default 3 s) */
void           pod_test_server_set_seconds (PodTestServer *server, guint seconds);
/* how many episodes /huge.xml has */
void           pod_test_server_set_many    (PodTestServer *server, guint many);

/* a tone of `seconds` at `hz`, mono 16-bit 8 kHz WAV */
GBytes        *pod_test_tone_wav       (guint seconds, guint hz);

/* runs the default main context until `*flag` is set or `seconds` pass; whether it was set */
gboolean       pod_test_wait           (gboolean *flag, guint seconds);
/* runs it for `ms` */
void           pod_test_spin           (guint ms);

/* a test's own temporary folder, and all in it, deleted */
void           pod_test_remove_tree    (const char *path);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (PodTestServer, pod_test_server_free)

G_END_DECLS
