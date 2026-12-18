/* pod-parse: what the app reads besides feeds, none of it needing GTK or the network.
 *
 *   chapters      Podcasting 2.0's JSON chapters (podcast:chapters), and the ID3v2 CHAP frames an MP3 carries
 *   OPML          a list of podcasts, read (outlines nested in folders too) and written
 *   show notes    an episode's HTML as Pango markup for a label: paragraphs, lists, emphasis and links kept, the rest
 *                 dropped, and times in the text ("12:34", "1:02:03") made links that seek there
 *   search        the answers of the directories searched without an account: Apple's iTunes Search API (and its
 *                 top charts), fyyd and gpodder.net */
#pragma once

#include <glib.h>

#include "pod-feed.h"

G_BEGIN_DECLS

/* ---- chapters ---- */

/* the chapters of a JSON chapters file, in order; chapters marked "toc": false are left out. NULL and `error` when it
 * is not one */
GPtrArray *pod_chapters_parse_json (const char *data, gssize length, GError **error);
/* the CHAP frames of the ID3v2 tag at the start of `data` (ID3v2.3 or 2.4, the first bytes of an MP3), ordered by
 * their start, each titled by its TIT2 and linked by its WXXX; NULL when there is no tag or no chapter in it */
GPtrArray *pod_chapters_parse_id3  (const guint8 *data, gsize length);
/* the same from a file (only its tag is read) */
GPtrArray *pod_chapters_read_file  (const char *path);

/* ---- OPML ---- */

typedef struct {
  char *title, *url, *html_url;
} PodOpmlEntry;

void       pod_opml_entry_free (PodOpmlEntry *entry);
/* every outline with an xmlUrl (type rss or none), in order, nested ones too; NULL and `error` when it is no OPML */
GPtrArray *pod_opml_parse      (const char *data, gssize length, GError **error);
/* an OPML 2.0 document of `entries` (PodOpmlEntry), dated `now` (Unix seconds) */
char      *pod_opml_write      (GPtrArray *entries, gint64 now);

/* ---- show notes ---- */

/* the scheme of the links a time in the show notes becomes: "pod-seek:MS" */
#define POD_SEEK_SCHEME "pod-seek:"

/* `html` as Pango markup: <b>, <i>, <a href>, line breaks; paragraphs and list items each on lines of their own
 * ("• " before an item), headings bold, images and scripts left out, entities decoded. With `times`, a time not
 * inside a link becomes a link to POD_SEEK_SCHEME followed by its milliseconds. Never NULL */
char      *pod_html_to_markup  (const char *html, gboolean times);
/* the text alone, whitespace collapsed, paragraphs one newline apart. Never NULL */
char      *pod_html_to_text    (const char *html);

/* ---- search ---- */

typedef struct {
  char *title, *author, *feed_url, *image;
  char *itunes_id;              /* a chart's entry, whose feed is looked up (pod_search_itunes_lookup_url) */
} PodSearchResult;

void       pod_search_result_free (PodSearchResult *result);

/* the addresses: an iTunes search for podcasts; a lookup of iTunes ids (comma-separated); a country's top
 * podcasts (`country` two letters, lowercase); fyyd's and gpodder.net's searches */
char      *pod_search_itunes_url        (const char *term);
char      *pod_search_itunes_lookup_url (const char *ids);
char      *pod_search_itunes_top_url    (const char *country, guint limit);
char      *pod_search_fyyd_url          (const char *term);
char      *pod_search_gpodder_url       (const char *term);

/* their answers as PodSearchResult, those without a feed address left out but Apple's with an iTunes id (a chart's
 * entry, whose feed is looked up; a search's podcast that Apple has alone, without a feed for other apps); NULL and
 * `error` when the answer is not what the service sends */
GPtrArray *pod_search_parse_itunes      (const char *json, gssize length, GError **error);
GPtrArray *pod_search_parse_itunes_top  (const char *json, gssize length, GError **error);
GPtrArray *pod_search_parse_fyyd        (const char *json, gssize length, GError **error);
GPtrArray *pod_search_parse_gpodder     (const char *json, gssize length, GError **error);

/* a feed's address as several directories may give it, compared: without its scheme, in lower case, no slash at
 * the end */
char      *pod_search_feed_key          (const char *url);

/* a result of the directories' searches: `list`'s `index` */
typedef struct {
  guint list, index;
} PodSearchPick;

/* The results of several directories' searches (`lists`, `n` of them, the first directory's first; NULL for one
 * without an answer) as one list: a feed listed again left out, and a podcast of the same title as one an earlier
 * directory lists with a feed (an older listing of it: gpodder.net's and fyyd's feeds of a podcast are often gone);
 * one without a feed (Apple's alone) is kept when no directory has its title with a feed. */
GArray    *pod_search_merge             (GPtrArray *const *lists, guint n);
/* The podcast `title` by `author` (may be NULL) in the results of other directories' searches for it (`lists`, `n`
 * of them, NULL for one without an answer): those with a feed and the same title (as pod_search_merge compares
 * them), by the same author where both name one, each feed once, in order. For a podcast Apple lists without its
 * feed, which other directories often have (Radio France's). The results are `lists`' own; never NULL */
GPtrArray *pod_search_find              (GPtrArray *const *lists, guint n, const char *title, const char *author);

/* `url` as typed into "Add podcast by address": a scheme added where there is none, feed:// and itpc:// / pcast://
 * turned into https:// (or http:// for feed:http://), spaces trimmed. NULL when it cannot be an address */
char      *pod_normalize_feed_url       (const char *url);

G_END_DECLS
