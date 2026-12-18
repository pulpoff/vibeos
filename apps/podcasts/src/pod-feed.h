/* pod-feed: a podcast's feed read, as podcast apps read them.
 *
 * RSS 2.0 with the iTunes tags (itunes:author, image, duration, summary, episode, season, episodeType, new-feed-url,
 * type, complete), content:encoded, Media RSS (media:content as the enclosure when there is none, media:thumbnail),
 * Podcasting 2.0's namespace (podcast:chapters, transcript, funding, guid, season and episode) and Podlove Simple
 * Chapters (psc:chapters); Atom feeds too (an entry's link rel="enclosure"), and a paged feed's next page (atom:link
 * rel="next"). It is libxml2's parser in its recovering mode, with no network and no entities loaded: a feed with a
 * stray "&" or an HTML entity, a wrong encoding name or a tag left open still gives what can be read of it.
 *
 * Addresses are made absolute against the feed's own. Text is trimmed; a description keeps its HTML. Dates are RFC 822
 * as feeds write it (missing day names, two-digit years, zone names, no seconds) or RFC 3339; durations "1:02:03",
 * "62:03" or seconds. A value that cannot be read is left out, never guessed. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define POD_FEED_ERROR (pod_feed_error_quark ())
GQuark pod_feed_error_quark (void);

typedef enum {
  POD_FEED_ERROR_NOT_XML,     /* nothing readable as XML */
  POD_FEED_ERROR_HTML,        /* a web page, not a feed: pod_feed_discover () may find its feeds */
  POD_FEED_ERROR_NOT_FEED,    /* XML, but neither RSS nor Atom (an OPML file, say) */
  POD_FEED_ERROR_EMPTY,       /* nothing at all, or only white space */
} PodFeedError;

/* a chapter: where it starts, its title, and a link and a picture of its own (NULL for none) */
typedef struct {
  gint64 start_ms;
  char  *title, *url, *image;
} PodChapter;

PodChapter *pod_chapter_new  (gint64 start_ms, const char *title);
void        pod_chapter_free (PodChapter *chapter);

/* a link with a text: podcast:funding, a page's feed */
typedef struct {
  char *url, *text;
} PodLink;

PodLink    *pod_link_new  (const char *url, const char *text);
void        pod_link_free (PodLink *link);

typedef struct {
  char      *guid;              /* NULL when the item has none */
  char      *title, *link;
  char      *description;       /* HTML: content:encoded, else description, else itunes:summary */
  char      *enclosure_url, *mime;
  gint64     size;              /* bytes; 0 unknown */
  gint64     pub_date;          /* Unix seconds; 0 unknown */
  gint64     duration_ms;       /* 0 unknown */
  char      *image;             /* the episode's own picture */
  char      *chapters_url, *chapters_type;      /* podcast:chapters (application/json+chapters) */
  char      *transcript_url, *transcript_type;  /* podcast:transcript, the one this app reads best */
  int        season, number;    /* 0 none */
  char      *episode_type;      /* "full", "trailer", "bonus"; NULL */
  GPtrArray *chapters;          /* PodChapter, from psc:chapters, in order; NULL when none */
} PodItem;

typedef struct {
  char      *title, *author, *description, *link, *image, *language;
  char      *next_url;          /* a paged feed's next page */
  char      *new_url;           /* itunes:new-feed-url: the podcast has moved */
  char      *type;              /* itunes:type, "episodic" or "serial"; NULL */
  gboolean   complete;          /* itunes:complete: no more episodes will come */
  GPtrArray *funding;           /* PodLink, podcast:funding */
  GPtrArray *items;             /* PodItem, in the feed's order */
  int        extra_refs;        /* pod_parsed_ref's; pod_parsed_free frees it once none are left */
} PodParsed;

void       pod_item_free   (PodItem *item);
/* one more holder of it, each freeing it with pod_parsed_free */
PodParsed *pod_parsed_ref  (PodParsed *parsed);
void       pod_parsed_free (PodParsed *parsed);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (PodParsed, pod_parsed_free)

/* `length` -1: up to the NUL. `base_url`: the address it came from, for relative ones (may be NULL). Items without a
 * title or an enclosure are kept (a feed's text-only posts); the caller decides what to list. */
PodParsed *pod_feed_parse     (const char *data, gssize length, const char *base_url, GError **error);
/* the same, `charset` the encoding the server named (its Content-Type's), for text that declares none and is not
 * UTF-8 */
PodParsed *pod_feed_parse_charset (const char *data, gssize length, const char *base_url, const char *charset,
                                   GError **error);

/* the feeds an HTML page links to (<link rel="alternate" type="application/rss+xml" or atom+xml>), absolute, as
 * PodLink with the link's title; empty when none */
GPtrArray *pod_feed_discover  (const char *html, gssize length, const char *base_url);

/* the dates and durations feeds write; 0 (a date) or -1 (a duration) when unreadable */
gint64     pod_parse_date     (const char *text);
gint64     pod_parse_duration_ms (const char *text);
/* Podlove's normal play time, "HH:MM:SS.mmm", "MM:SS", "SS.mmm"; -1 when unreadable */
gint64     pod_parse_npt_ms   (const char *text);

/* `url` resolved against `base`; a copy of `url` when it is absolute already or cannot be resolved; NULL for NULL */
char      *pod_resolve_url    (const char *base, const char *url);

G_END_DECLS
