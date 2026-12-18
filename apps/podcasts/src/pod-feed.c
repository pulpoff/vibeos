/* pod-feed: see pod-feed.h */
#include "pod-feed.h"

#include <libxml/HTMLparser.h>
#include <libxml/encoding.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <string.h>

G_DEFINE_QUARK (pod-feed-error-quark, pod_feed_error)

/* the namespaces a feed's tags are read in */
#define NS_ITUNES  "http://www.itunes.com/dtds/podcast-1.0.dtd"
#define NS_PODCAST "https://podcastindex.org/namespace/1.0"
#define NS_PODCAST_OLD "https://github.com/Podcastindex-org/podcast-namespace/blob/main/docs/1.0.md"
#define NS_PSC     "http://podlove.org/simple-chapters"
#define NS_CONTENT "http://purl.org/rss/1.0/modules/content/"
#define NS_ATOM    "http://www.w3.org/2005/Atom"
#define NS_MEDIA   "http://search.yahoo.com/mrss/"
#define NS_DC      "http://purl.org/dc/elements/1.1/"
#define NS_RDF     "http://www.w3.org/1999/02/22-rdf-syntax-ns#"
#define NS_RSS10   "http://purl.org/rss/1.0/"

/* which namespace a tag is in, as one of these */
typedef enum {
  NS_NONE,          /* RSS 2.0's own tags, which have none (and RSS 1.0's) */
  NS_IS_ITUNES,
  NS_IS_PODCAST,
  NS_IS_PSC,
  NS_IS_CONTENT,
  NS_IS_ATOM,
  NS_IS_MEDIA,
  NS_IS_DC,
  NS_IS_RDF,
  NS_OTHER,
} Ns;

/* ---- the structures ---- */

PodChapter *
pod_chapter_new (gint64 start_ms, const char *title)
{
  PodChapter *chapter = g_new0 (PodChapter, 1);

  chapter->start_ms = start_ms;
  chapter->title = g_strdup (title);
  return chapter;
}

void
pod_chapter_free (PodChapter *chapter)
{
  if (!chapter)
    return;
  g_free (chapter->title);
  g_free (chapter->url);
  g_free (chapter->image);
  g_free (chapter);
}

PodLink *
pod_link_new (const char *url, const char *text)
{
  PodLink *link = g_new0 (PodLink, 1);

  link->url = g_strdup (url);
  link->text = g_strdup (text);
  return link;
}

void
pod_link_free (PodLink *link)
{
  if (!link)
    return;
  g_free (link->url);
  g_free (link->text);
  g_free (link);
}

void
pod_item_free (PodItem *item)
{
  if (!item)
    return;
  g_free (item->guid);
  g_free (item->title);
  g_free (item->link);
  g_free (item->description);
  g_free (item->enclosure_url);
  g_free (item->mime);
  g_free (item->image);
  g_free (item->chapters_url);
  g_free (item->chapters_type);
  g_free (item->transcript_url);
  g_free (item->transcript_type);
  g_free (item->episode_type);
  g_clear_pointer (&item->chapters, g_ptr_array_unref);
  g_free (item);
}

PodParsed *
pod_parsed_ref (PodParsed *parsed)
{
  g_atomic_int_inc (&parsed->extra_refs);
  return parsed;
}

void
pod_parsed_free (PodParsed *parsed)
{
  if (!parsed)
    return;
  /* another holder still has it */
  if (g_atomic_int_get (&parsed->extra_refs) > 0)
    {
      g_atomic_int_add (&parsed->extra_refs, -1);
      return;
    }
  g_free (parsed->title);
  g_free (parsed->author);
  g_free (parsed->description);
  g_free (parsed->link);
  g_free (parsed->image);
  g_free (parsed->language);
  g_free (parsed->next_url);
  g_free (parsed->new_url);
  g_free (parsed->type);
  g_clear_pointer (&parsed->funding, g_ptr_array_unref);
  g_clear_pointer (&parsed->items, g_ptr_array_unref);
  g_free (parsed);
}

/* ---- addresses ---- */

/* the scheme of `url` when it starts with one followed by "//" or is one of the schemes written without them */
static gboolean
has_scheme (const char *url)
{
  const char *p = url;

  if (!g_ascii_isalpha (*p))
    return FALSE;
  while (g_ascii_isalnum (*p) || *p == '+' || *p == '-' || *p == '.')
    p++;
  if (*p != ':')
    return FALSE;
  return g_str_has_prefix (p, "://") || g_ascii_strncasecmp (url, "mailto:", 7) == 0
         || g_ascii_strncasecmp (url, "data:", 5) == 0 || g_ascii_strncasecmp (url, "urn:", 4) == 0;
}

char *
pod_resolve_url (const char *base, const char *url)
{
  g_autofree char *trimmed = NULL;
  char *resolved;

  if (!url)
    return NULL;
  trimmed = g_strstrip (g_strdup (url));
  if (!*trimmed)
    return NULL;
  if (has_scheme (trimmed) || !base || !*base)
    return g_steal_pointer (&trimmed);
  resolved = g_uri_resolve_relative (base, trimmed, G_URI_FLAGS_NONE, NULL);
  return resolved ? resolved : g_steal_pointer (&trimmed);
}

/* ---- dates and times ---- */

static const char *const months[] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov",
                                      "dec" };
static const char *const weekdays[] = { "mon", "tue", "wed", "thu", "fri", "sat", "sun" };

static const struct {
  const char *name;
  int minutes;
} zones[] = {
  { "gmt", 0 }, { "utc", 0 }, { "ut", 0 }, { "z", 0 }, { "wet", 0 },
  { "est", -300 }, { "edt", -240 }, { "cst", -360 }, { "cdt", -300 }, { "mst", -420 }, { "mdt", -360 },
  { "pst", -480 }, { "pdt", -420 }, { "akst", -540 }, { "akdt", -480 }, { "hst", -600 },
  { "bst", 60 }, { "cet", 60 }, { "cest", 120 }, { "met", 60 }, { "mest", 120 }, { "eet", 120 }, { "eest", 180 },
  { "msk", 180 }, { "jst", 540 }, { "kst", 540 }, { "aest", 600 }, { "aedt", 660 }, { "nzst", 720 },
  { "nzdt", 780 },
};

static gboolean
all_digits (const char *s)
{
  if (!*s)
    return FALSE;
  for (; *s; s++)
    if (!g_ascii_isdigit (*s))
      return FALSE;
  return TRUE;
}

/* an RFC 3339 or ISO 8601 date and time, its offset or UTC; a date alone is its midnight in UTC */
static gint64
parse_iso (const char *text)
{
  g_autofree char *s = g_strdup (text);
  g_autoptr (GTimeZone) utc = g_time_zone_new_utc ();
  g_autoptr (GDateTime) dt = NULL;
  size_t n = strlen (s);

  /* "2024-01-05 10:00:00": a space for the T */
  if (n > 10 && s[10] == ' ')
    s[10] = 'T';
  if (n == 10)
    {
      g_autofree char *midnight = g_strconcat (s, "T00:00:00Z", NULL);

      dt = g_date_time_new_from_iso8601 (midnight, utc);
    }
  else
    dt = g_date_time_new_from_iso8601 (s, utc);
  return dt ? g_date_time_to_unix (dt) : 0;
}

static int
days_in_month (int year, int month)
{
  static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };

  if (month == 2 && ((year % 4 == 0 && year % 100 != 0) || year % 400 == 0))
    return 29;
  return days[month - 1];
}

/* RFC 822's date as feeds write it: the weekday optional, the day before or after the month, a two-digit year, the
 * seconds left out, a zone by name or by offset or none (UTC) */
static gint64
parse_rfc822 (const char *text)
{
  g_autofree char *lower = g_ascii_strdown (text, -1);
  g_auto (GStrv) tokens = NULL;
  int day = 0, month = 0, year = -1, hour = 0, minute = 0, second = 0, offset = 0;
  gboolean pm = FALSE, am = FALSE;
  g_autoptr (GDateTime) dt = NULL;

  g_strdelimit (lower, ",", ' ');
  tokens = g_strsplit_set (lower, " \t\r\n", -1);
  for (int i = 0; tokens[i]; i++)
    {
      char *t = tokens[i];
      size_t n = strlen (t);
      gboolean matched = FALSE;

      if (!n)
        continue;
      /* a trailing full stop ("Jan.", "Tue.") */
      if (n > 1 && t[n - 1] == '.')
        t[--n] = '\0';
      if (strchr (t, ':') && g_ascii_isdigit (t[0]))
        {
          int h = 0, m = 0, s = 0;
          char *end = NULL;

          /* "10:00", "10:00:00", "10:00:00.000", and a zone glued to it ("10:00:00+0100", "10:00:00Z") */
          h = (int) g_ascii_strtoll (t, &end, 10);
          if (*end != ':')
            return 0;
          m = (int) g_ascii_strtoll (end + 1, &end, 10);
          if (*end == ':')
            s = (int) g_ascii_strtoll (end + 1, &end, 10);
          if (*end == '.')
            for (end++; g_ascii_isdigit (*end); end++)
              ;
          if (h > 23 || m > 59 || s > 60)
            return 0;
          hour = h;
          minute = m;
          second = MIN (s, 59);
          if (*end == '+' || *end == '-')
            t = end;
          else if (*end == 'z' && !end[1])
            continue;
          else if (!*end)
            continue;
          else
            continue;
          n = strlen (t);
        }
      if ((t[0] == '+' || t[0] == '-') && n >= 3)
        {
          /* +hhmm, +hh:mm, +hh */
          const char *p = t + 1;
          int hh, mm = 0;

          if (!g_ascii_isdigit (p[0]) || !g_ascii_isdigit (p[1]))
            continue;
          hh = (p[0] - '0') * 10 + (p[1] - '0');
          p += 2;
          if (*p == ':')
            p++;
          if (g_ascii_isdigit (p[0]) && g_ascii_isdigit (p[1]))
            mm = (p[0] - '0') * 10 + (p[1] - '0');
          if (hh > 14 || mm > 59)
            continue;
          offset = (t[0] == '-' ? -1 : 1) * (hh * 60 + mm);
          continue;
        }
      if (all_digits (t))
        {
          gint64 v = g_ascii_strtoll (t, NULL, 10);

          if (n == 4)
            year = (int) v;
          else if (!day && v >= 1 && v <= 31 && (n <= 2) && (month == 0 || year < 0))
            day = (int) v;
          else if (n <= 2 && year < 0)
            year = (int) (v < 70 ? 2000 + v : 1900 + v);
          else
            return 0;
          continue;
        }
      if (!strcmp (t, "pm"))
        {
          pm = TRUE;
          continue;
        }
      if (!strcmp (t, "am"))
        {
          am = TRUE;
          continue;
        }
      for (guint m = 0; m < G_N_ELEMENTS (months) && !matched; m++)
        if (n >= 3 && !strncmp (t, months[m], 3))
          {
            month = (int) m + 1;
            matched = TRUE;
          }
      for (guint w = 0; w < G_N_ELEMENTS (weekdays) && !matched; w++)
        if (n >= 3 && !strncmp (t, weekdays[w], 3))
          matched = TRUE;
      for (guint z = 0; z < G_N_ELEMENTS (zones) && !matched; z++)
        if (!strcmp (t, zones[z].name))
          {
            offset = zones[z].minutes;
            matched = TRUE;
          }
      /* any other word (an unknown zone's name, "at") is passed over */
    }
  if (pm && hour < 12)
    hour += 12;
  if (am && hour == 12)
    hour = 0;
  if (!day || !month || year < 1900 || year > 9999 || day > days_in_month (year, month))
    return 0;
  dt = g_date_time_new_utc (year, month, day, hour, minute, second);
  if (!dt)
    return 0;
  return g_date_time_to_unix (dt) - (gint64) offset * 60;
}

gint64
pod_parse_date (const char *text)
{
  g_autofree char *s = NULL;

  if (!text)
    return 0;
  s = g_strstrip (g_strdup (text));
  if (!*s)
    return 0;
  /* "2024-01-05T10:00:00Z", "2024-01-05" */
  if (strlen (s) >= 10 && g_ascii_isdigit (s[0]) && g_ascii_isdigit (s[3]) && s[4] == '-' && s[7] == '-')
    return parse_iso (s);
  return parse_rfc822 (s);
}

/* "1:02:03", "62:03", "3723", "3723.5" (a comma for the point too); -1 when unreadable */
static gint64
parse_clock (const char *text)
{
  g_auto (GStrv) parts = NULL;
  guint n;
  double total = 0;

  if (!text || !*text)
    return -1;
  parts = g_strsplit (text, ":", -1);
  n = g_strv_length (parts);
  if (n < 1 || n > 3)
    return -1;
  for (guint i = 0; i < n; i++)
    {
      char *p = parts[i];
      gboolean last = i == n - 1, point = FALSE;
      double v;

      if (!*p)
        return -1;
      for (char *c = p; *c; c++)
        {
          if (*c == ',')
            *c = '.';
          if (*c == '.')
            {
              if (!last || point || c == p)
                return -1;
              point = TRUE;
            }
          else if (!g_ascii_isdigit (*c))
            return -1;
        }
      v = g_ascii_strtod (p, NULL);
      total = total * 60 + v;
    }
  return (gint64) (total * 1000 + 0.5);
}

/* ISO 8601's durations, "PT1H2M3S", "PT45M", "P0DT1H": a few feeds write them */
static gint64
parse_iso_duration (const char *text)
{
  const char *p = text + 1;
  double total = 0;
  gboolean time = FALSE, any = FALSE;

  while (*p)
    {
      char *end = NULL;
      double v;

      if (*p == 'T')
        {
          time = TRUE;
          p++;
          continue;
        }
      v = g_ascii_strtod (p, &end);
      if (end == p || v < 0)
        return -1;
      switch (*end)
        {
        case 'D':
          total += v * 86400;
          break;
        case 'H':
          total += v * 3600;
          break;
        case 'M':
          if (!time)
            return -1;   /* months: not a podcast's length */
          total += v * 60;
          break;
        case 'S':
          total += v;
          break;
        default:
          return -1;
        }
      any = TRUE;
      p = end + 1;
    }
  return any ? (gint64) (total * 1000 + 0.5) : -1;
}

gint64
pod_parse_duration_ms (const char *text)
{
  g_autofree char *s = NULL;

  if (!text)
    return -1;
  s = g_strstrip (g_strdup (text));
  if (s[0] == 'P' && s[1])
    return parse_iso_duration (s);
  return parse_clock (s);
}

gint64
pod_parse_npt_ms (const char *text)
{
  g_autofree char *s = NULL;

  if (!text)
    return -1;
  s = g_strstrip (g_strdup (text));
  return parse_clock (s);
}

/* ---- reading the XML ---- */

static Ns
ns_of_uri (const char *uri)
{
  if (!uri)
    return NS_NONE;
  if (!strcmp (uri, NS_ITUNES) || !g_ascii_strcasecmp (uri, NS_ITUNES))
    return NS_IS_ITUNES;
  if (!strcmp (uri, NS_PODCAST) || !strcmp (uri, NS_PODCAST_OLD) || g_str_has_prefix (uri, NS_PODCAST))
    return NS_IS_PODCAST;
  if (g_str_has_prefix (uri, NS_PSC))
    return NS_IS_PSC;
  if (!strcmp (uri, NS_CONTENT))
    return NS_IS_CONTENT;
  if (!strcmp (uri, NS_ATOM))
    return NS_IS_ATOM;
  if (g_str_has_prefix (uri, "http://search.yahoo.com/mrss") || g_str_has_prefix (uri, "https://search.yahoo.com/mrss"))
    return NS_IS_MEDIA;
  if (!strcmp (uri, NS_DC))
    return NS_IS_DC;
  if (!strcmp (uri, NS_RDF))
    return NS_IS_RDF;
  if (!strcmp (uri, NS_RSS10))
    return NS_NONE;
  return NS_OTHER;
}

/* a tag's namespace, and its name without a prefix: a prefix the feed forgot to declare ("itunes:duration" with no
 * xmlns:itunes, which libxml2 keeps as the whole name) is taken by its usual meaning */
static Ns
node_ns (xmlNode *node, const char **local)
{
  const char *name = (const char *) node->name;
  const char *colon;

  if (node->ns)
    {
      *local = name;
      return ns_of_uri ((const char *) node->ns->href);
    }
  colon = strchr (name, ':');
  if (!colon)
    {
      *local = name;
      return NS_NONE;
    }
  *local = colon + 1;
  if (!strncmp (name, "itunes:", 7))
    return NS_IS_ITUNES;
  if (!strncmp (name, "podcast:", 8))
    return NS_IS_PODCAST;
  if (!strncmp (name, "psc:", 4))
    return NS_IS_PSC;
  if (!strncmp (name, "content:", 8))
    return NS_IS_CONTENT;
  if (!strncmp (name, "atom:", 5))
    return NS_IS_ATOM;
  if (!strncmp (name, "media:", 6))
    return NS_IS_MEDIA;
  if (!strncmp (name, "dc:", 3))
    return NS_IS_DC;
  return NS_OTHER;
}

static gboolean
is (xmlNode *node, Ns ns, const char *name)
{
  const char *local;

  return node->type == XML_ELEMENT_NODE && node_ns (node, &local) == ns && !strcmp (local, name);
}

/* an attribute, case as written; trimmed, NULL when empty */
static char *
attr (xmlNode *node, const char *name)
{
  xmlChar *value = xmlGetProp (node, (const xmlChar *) name);
  char *copy;

  if (!value)
    {
      /* "href" written "HREF" */
      for (xmlAttr *a = node->properties; a; a = a->next)
        if (!g_ascii_strcasecmp ((const char *) a->name, name))
          {
            value = xmlNodeGetContent ((xmlNode *) a);
            break;
          }
      if (!value)
        return NULL;
    }
  copy = g_strstrip (g_strdup ((const char *) value));
  xmlFree (value);
  if (!*copy)
    g_clear_pointer (&copy, g_free);
  return copy;
}

/* the text inside, trimmed; NULL when there is none */
static char *
text_of (xmlNode *node)
{
  xmlChar *content = xmlNodeGetContent (node);
  char *copy;

  if (!content)
    return NULL;
  copy = g_strstrip (g_strdup ((const char *) content));
  xmlFree (content);
  if (!*copy)
    g_clear_pointer (&copy, g_free);
  return copy;
}

/* what is inside as markup: HTML escaped into the text (the usual way, or CDATA) comes out as that HTML; tags written
 * as XML (XHTML, content:encoded with real elements) come out as their XML */
static char *
inner_markup (xmlNode *node)
{
  gboolean elements = FALSE;
  GString *out;
  xmlBuffer *buffer;

  for (xmlNode *child = node->children; child; child = child->next)
    if (child->type == XML_ELEMENT_NODE)
      elements = TRUE;
  if (!elements)
    return text_of (node);
  buffer = xmlBufferCreate ();
  for (xmlNode *child = node->children; child; child = child->next)
    xmlNodeDump (buffer, node->doc, child, 0, 0);
  out = g_string_new ((const char *) xmlBufferContent (buffer));
  xmlBufferFree (buffer);
  g_strstrip (out->str);
  out->len = strlen (out->str);
  if (!out->len)
    {
      g_string_free (out, TRUE);
      return NULL;
    }
  return g_string_free (out, FALSE);
}

/* the base an address in `node` is relative to: xml:base where the feed has it, else the feed's own address */
static char *
base_of (xmlNode *node)
{
  xmlChar *base = xmlNodeGetBase (node->doc, node);
  char *copy = base ? g_strdup ((const char *) base) : NULL;

  if (base)
    xmlFree (base);
  return copy;
}

static char *
resolve_in (xmlNode *node, char *url)
{
  g_autofree char *base = NULL;
  char *resolved;

  if (!url)
    return NULL;
  base = base_of (node);
  resolved = pod_resolve_url (base, url);
  g_free (url);
  return resolved;
}

/* keeps the first value given for a field: a later tag of the same meaning does not replace it */
static void
take (char **field, char *value)
{
  if (!value)
    return;
  if (*field)
    g_free (value);
  else
    *field = value;
}

static int
parse_int (const char *text)
{
  gint64 v;
  char *end = NULL;

  if (!text)
    return 0;
  v = g_ascii_strtoll (text, &end, 10);
  if (end == text || v < 0 || v > G_MAXINT)
    return 0;
  return (int) v;
}

static gint64
parse_size (const char *text)
{
  gint64 v;
  char *end = NULL;

  if (!text)
    return 0;
  v = g_ascii_strtoll (text, &end, 10);
  return end != text && v > 0 ? v : 0;
}

/* a media type from an address's extension, for an enclosure that has none or a vague one */
static const char *
mime_from_url (const char *url)
{
  static const struct {
    const char *ext, *mime;
  } types[] = {
    { ".mp3", "audio/mpeg" }, { ".m4a", "audio/mp4" }, { ".m4b", "audio/mp4" }, { ".aac", "audio/aac" },
    { ".ogg", "audio/ogg" }, { ".oga", "audio/ogg" }, { ".opus", "audio/ogg" }, { ".flac", "audio/flac" },
    { ".wav", "audio/wav" }, { ".mp4", "video/mp4" }, { ".m4v", "video/mp4" }, { ".mov", "video/quicktime" },
    { ".webm", "video/webm" }, { ".mkv", "video/x-matroska" },
  };
  g_autofree char *path = NULL;
  const char *q;

  if (!url)
    return NULL;
  /* the path's end, before a query or a fragment */
  q = strpbrk (url, "?#");
  path = g_ascii_strdown (url, q ? q - url : -1);
  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    if (g_str_has_suffix (path, types[i].ext))
      return types[i].mime;
  return NULL;
}

/* how good an enclosure is: 3 typed sound or film, 2 sound or film by its extension, 1 nothing says what it is, 0 a
 * picture, a document or anything else: never played */
static int
enclosure_rank (const char *url, const char *type, const char *medium)
{
  if (!url)
    return -1;
  if (type && (g_str_has_prefix (type, "audio/") || g_str_has_prefix (type, "video/")))
    return 3;
  if (medium && (!strcmp (medium, "audio") || !strcmp (medium, "video")))
    return 3;
  if (mime_from_url (url))
    return 2;
  if (!type || !g_ascii_strcasecmp (type, "application/octet-stream")
      || !g_ascii_strcasecmp (type, "binary/octet-stream"))
    return 1;
  return 0;
}

typedef struct {
  int    rank;
  char  *url, *mime;
  gint64 size;
  gint64 duration_ms;
} Enclosure;

static void
enclosure_offer (Enclosure *best, char *url, char *type, gint64 size, const char *medium, gint64 duration_ms)
{
  int rank = enclosure_rank (url, type, medium);

  if (rank >= 1 && rank > best->rank)
    {
      g_free (best->url);
      g_free (best->mime);
      best->rank = rank;
      best->url = url;
      if (!type || rank < 3)
        {
          const char *guessed = mime_from_url (url);

          g_free (type);
          type = guessed ? g_strdup (guessed)
                 : medium && !strcmp (medium, "video") ? g_strdup ("video/mp4")
                 : medium && !strcmp (medium, "audio") ? g_strdup ("audio/mpeg") : NULL;
        }
      best->mime = type;
      best->size = size;
      best->duration_ms = duration_ms;
      return;
    }
  g_free (url);
  g_free (type);
}

static int
transcript_rank (const char *type)
{
  if (!type)
    return 1;
  if (!g_ascii_strcasecmp (type, "text/vtt"))
    return 5;
  if (!g_ascii_strcasecmp (type, "application/x-subrip") || !g_ascii_strcasecmp (type, "application/srt")
      || !g_ascii_strcasecmp (type, "text/srt"))
    return 4;
  if (!g_ascii_strcasecmp (type, "application/json"))
    return 3;
  if (!g_ascii_strcasecmp (type, "text/html"))
    return 2;
  return 1;
}

static int
compare_chapters (gconstpointer a, gconstpointer b)
{
  const PodChapter *x = *(PodChapter *const *) a, *y = *(PodChapter *const *) b;

  return x->start_ms < y->start_ms ? -1 : x->start_ms > y->start_ms;
}

static GPtrArray *
read_psc (xmlNode *chapters)
{
  GPtrArray *list = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_chapter_free);

  for (xmlNode *child = chapters->children; child; child = child->next)
    {
      g_autofree char *start = NULL, *title = NULL;
      PodChapter *chapter;
      gint64 ms;

      if (!is (child, NS_IS_PSC, "chapter"))
        continue;
      start = attr (child, "start");
      ms = pod_parse_npt_ms (start);
      if (ms < 0)
        continue;
      title = attr (child, "title");
      chapter = pod_chapter_new (ms, title ? title : "");
      chapter->url = resolve_in (child, attr (child, "href"));
      chapter->image = resolve_in (child, attr (child, "image"));
      g_ptr_array_add (list, chapter);
    }
  g_ptr_array_sort (list, compare_chapters);
  if (!list->len)
    g_clear_pointer (&list, g_ptr_array_unref);
  return list;
}

/* an Atom link's relation: "alternate" when it has none */
static char *
link_rel (xmlNode *node)
{
  char *rel = attr (node, "rel");

  return rel ? rel : g_strdup ("alternate");
}

/* Media RSS: a media:content's or a media:group's contents offered as the enclosure, a media:thumbnail as the
 * picture */
static void
read_media (xmlNode *node, Enclosure *best, char **image)
{
  if (is (node, NS_IS_MEDIA, "group"))
    {
      for (xmlNode *child = node->children; child; child = child->next)
        read_media (child, best, image);
      return;
    }
  if (is (node, NS_IS_MEDIA, "content"))
    {
      g_autofree char *size = attr (node, "fileSize"), *medium = attr (node, "medium");
      g_autofree char *duration = attr (node, "duration");
      gint64 ms = duration ? pod_parse_duration_ms (duration) : -1;

      enclosure_offer (best, resolve_in (node, attr (node, "url")), attr (node, "type"), parse_size (size), medium,
                       ms);
      for (xmlNode *child = node->children; child; child = child->next)
        if (is (child, NS_IS_MEDIA, "thumbnail"))
          take (image, resolve_in (child, attr (child, "url")));
    }
  else if (is (node, NS_IS_MEDIA, "thumbnail"))
    take (image, resolve_in (node, attr (node, "url")));
}

static PodItem *
read_item (xmlNode *node, gboolean atom)
{
  PodItem *item = g_new0 (PodItem, 1);
  Enclosure enclosure = { 0 }, media = { 0 };
  g_autofree char *encoded = NULL, *plain = NULL, *summary = NULL, *media_image = NULL, *itunes_image = NULL;
  g_autofree char *dc_date = NULL, *updated = NULL, *atom_content = NULL, *atom_summary = NULL;
  g_autofree char *itunes_title = NULL;
  int transcript = 0, p_season = 0, p_episode = 0;
  gint64 duration = -1;

  for (xmlNode *child = node->children; child; child = child->next)
    {
      const char *local;
      Ns ns;

      if (child->type != XML_ELEMENT_NODE)
        continue;
      ns = node_ns (child, &local);
      if (ns == NS_NONE || (atom && ns == NS_IS_ATOM))
        {
          if (!strcmp (local, "title"))
            take (&item->title, text_of (child));
          else if (!atom && !strcmp (local, "link"))
            take (&item->link, resolve_in (child, text_of (child)));
          else if (!atom && !strcmp (local, "description"))
            take (&plain, inner_markup (child));
          else if (!atom && !strcmp (local, "guid"))
            take (&item->guid, text_of (child));
          else if (!atom && !strcmp (local, "pubDate"))
            {
              g_autofree char *date = text_of (child);

              if (!item->pub_date)
                item->pub_date = pod_parse_date (date);
            }
          else if (!atom && !strcmp (local, "enclosure"))
            {
              g_autofree char *length = attr (child, "length");

              enclosure_offer (&enclosure, resolve_in (child, attr (child, "url")), attr (child, "type"),
                               parse_size (length), NULL, -1);
            }
          else if (atom && !strcmp (local, "id"))
            take (&item->guid, text_of (child));
          else if (atom && !strcmp (local, "published"))
            {
              g_autofree char *date = text_of (child);

              item->pub_date = pod_parse_date (date);
            }
          else if (atom && !strcmp (local, "updated"))
            take (&updated, text_of (child));
          else if (atom && !strcmp (local, "content"))
            take (&atom_content, inner_markup (child));
          else if (atom && !strcmp (local, "summary"))
            take (&atom_summary, inner_markup (child));
          else if (atom && !strcmp (local, "link"))
            {
              g_autofree char *rel = link_rel (child);

              if (!strcmp (rel, "enclosure"))
                {
                  g_autofree char *length = attr (child, "length");

                  enclosure_offer (&enclosure, resolve_in (child, attr (child, "href")), attr (child, "type"),
                                   parse_size (length), NULL, -1);
                }
              else if (!strcmp (rel, "alternate"))
                take (&item->link, resolve_in (child, attr (child, "href")));
            }
        }
      else if (ns == NS_IS_CONTENT && !strcmp (local, "encoded"))
        take (&encoded, inner_markup (child));
      else if (ns == NS_IS_DC && !strcmp (local, "date"))
        take (&dc_date, text_of (child));
      else if (ns == NS_IS_ITUNES)
        {
          if (!strcmp (local, "summary"))
            take (&summary, inner_markup (child));
          else if (!strcmp (local, "duration"))
            {
              g_autofree char *text = text_of (child);

              duration = pod_parse_duration_ms (text);
            }
          else if (!strcmp (local, "image"))
            take (&itunes_image, resolve_in (child, attr (child, "href")));
          else if (!strcmp (local, "episode"))
            {
              g_autofree char *text = text_of (child);

              item->number = parse_int (text);
            }
          else if (!strcmp (local, "season"))
            {
              g_autofree char *text = text_of (child);

              item->season = parse_int (text);
            }
          else if (!strcmp (local, "episodeType"))
            {
              g_autofree char *text = text_of (child);

              if (text && !item->episode_type)
                item->episode_type = g_ascii_strdown (text, -1);
            }
          else if (!strcmp (local, "title"))
            take (&itunes_title, text_of (child));
        }
      else if (ns == NS_IS_PODCAST)
        {
          if (!strcmp (local, "chapters") && !item->chapters_url)
            {
              item->chapters_url = resolve_in (child, attr (child, "url"));
              if (item->chapters_url)
                item->chapters_type = attr (child, "type");
            }
          else if (!strcmp (local, "transcript"))
            {
              g_autofree char *type = attr (child, "type");
              char *url = resolve_in (child, attr (child, "url"));
              int rank = transcript_rank (type);

              if (url && rank > transcript)
                {
                  transcript = rank;
                  g_free (item->transcript_url);
                  g_free (item->transcript_type);
                  item->transcript_url = url;
                  item->transcript_type = g_steal_pointer (&type);
                }
              else
                g_free (url);
            }
          else if (!strcmp (local, "season"))
            {
              g_autofree char *text = text_of (child);

              p_season = parse_int (text);
            }
          else if (!strcmp (local, "episode"))
            {
              g_autofree char *text = text_of (child);

              p_episode = parse_int (text);
            }
        }
      else if (ns == NS_IS_PSC && !strcmp (local, "chapters") && !item->chapters)
        item->chapters = read_psc (child);
      else if (ns == NS_IS_MEDIA)
        read_media (child, &media, &media_image);
      else if (ns == NS_IS_ATOM && !atom && !strcmp (local, "link"))
        {
          g_autofree char *rel = link_rel (child);

          if (!strcmp (rel, "enclosure"))
            {
              g_autofree char *length = attr (child, "length");

              enclosure_offer (&enclosure, resolve_in (child, attr (child, "href")), attr (child, "type"),
                               parse_size (length), NULL, -1);
            }
        }
    }

  /* the enclosure, else the best of Media RSS */
  if (enclosure.url)
    {
      item->enclosure_url = enclosure.url;
      item->mime = enclosure.mime;
      item->size = enclosure.size;
      g_free (media.url);
      g_free (media.mime);
    }
  else
    {
      item->enclosure_url = media.url;
      item->mime = media.mime;
      item->size = media.size;
      if (duration < 0)
        duration = media.duration_ms;
    }
  item->duration_ms = MAX (duration, 0);
  if (!item->pub_date && dc_date)
    item->pub_date = pod_parse_date (dc_date);
  if (!item->pub_date && updated)
    item->pub_date = pod_parse_date (updated);
  if (!item->title)
    item->title = g_steal_pointer (&itunes_title);
  if (!item->season)
    item->season = p_season;
  if (!item->number)
    item->number = p_episode;
  /* the conditions in brackets: g_steal_pointer's macro puts a * before its argument */
  item->description = g_steal_pointer ((encoded ? &encoded : plain ? &plain : atom_content ? &atom_content
                                        : atom_summary ? &atom_summary : &summary));
  item->image = g_steal_pointer ((itunes_image ? &itunes_image : &media_image));
  if (item->guid && !*item->guid)
    g_clear_pointer (&item->guid, g_free);
  return item;
}

/* the channel's or the Atom feed's own tags, and its items */
static void
read_channel (PodParsed *parsed, xmlNode *channel, gboolean atom)
{
  g_autofree char *itunes_author = NULL, *editor = NULL, *dc_creator = NULL, *atom_author = NULL;
  g_autofree char *itunes_image = NULL, *rss_image = NULL, *media_image = NULL, *atom_logo = NULL;
  g_autofree char *summary = NULL, *subtitle = NULL, *atom_icon = NULL;

  for (xmlNode *child = channel->children; child; child = child->next)
    {
      const char *local;
      Ns ns;

      if (child->type != XML_ELEMENT_NODE)
        continue;
      ns = node_ns (child, &local);
      if (ns == NS_NONE || (atom && ns == NS_IS_ATOM))
        {
          if (!strcmp (local, "item") || (atom && !strcmp (local, "entry")))
            g_ptr_array_add (parsed->items, read_item (child, atom));
          else if (!strcmp (local, "title"))
            take (&parsed->title, text_of (child));
          else if (!atom && !strcmp (local, "link"))
            take (&parsed->link, resolve_in (child, text_of (child)));
          else if (!atom && !strcmp (local, "description"))
            take (&parsed->description, inner_markup (child));
          else if (!atom && !strcmp (local, "language"))
            take (&parsed->language, text_of (child));
          else if (!atom && !strcmp (local, "managingEditor"))
            take (&editor, text_of (child));
          else if (!atom && !strcmp (local, "image"))
            {
              for (xmlNode *sub = child->children; sub; sub = sub->next)
                if (is (sub, NS_NONE, "url"))
                  take (&rss_image, resolve_in (sub, text_of (sub)));
            }
          else if (atom && !strcmp (local, "subtitle"))
            take (&subtitle, inner_markup (child));
          else if (atom && !strcmp (local, "logo"))
            take (&atom_logo, resolve_in (child, text_of (child)));
          else if (atom && !strcmp (local, "icon"))
            take (&atom_icon, resolve_in (child, text_of (child)));
          else if (atom && !strcmp (local, "author"))
            {
              for (xmlNode *sub = child->children; sub; sub = sub->next)
                if (is (sub, NS_IS_ATOM, "name"))
                  take (&atom_author, text_of (sub));
            }
          if (atom && !strcmp (local, "link"))
            {
              g_autofree char *rel = link_rel (child);

              if (!strcmp (rel, "next"))
                take (&parsed->next_url, resolve_in (child, attr (child, "href")));
              else if (!strcmp (rel, "alternate"))
                take (&parsed->link, resolve_in (child, attr (child, "href")));
            }
        }
      else if (ns == NS_IS_ATOM && !strcmp (local, "link"))
        {
          g_autofree char *rel = link_rel (child);

          if (!strcmp (rel, "next"))
            take (&parsed->next_url, resolve_in (child, attr (child, "href")));
        }
      else if (ns == NS_IS_ITUNES)
        {
          if (!strcmp (local, "author"))
            take (&itunes_author, text_of (child));
          else if (!strcmp (local, "image"))
            take (&itunes_image, resolve_in (child, attr (child, "href")));
          else if (!strcmp (local, "summary"))
            take (&summary, inner_markup (child));
          else if (!strcmp (local, "new-feed-url"))
            take (&parsed->new_url, resolve_in (child, text_of (child)));
          else if (!strcmp (local, "type"))
            {
              g_autofree char *text = text_of (child);

              if (text && !parsed->type)
                parsed->type = g_ascii_strdown (text, -1);
            }
          else if (!strcmp (local, "complete"))
            {
              g_autofree char *text = text_of (child);

              parsed->complete = text && !g_ascii_strcasecmp (text, "yes");
            }
        }
      else if (ns == NS_IS_PODCAST && !strcmp (local, "funding"))
        {
          char *url = resolve_in (child, attr (child, "url"));
          g_autofree char *text = text_of (child);

          if (url)
            g_ptr_array_add (parsed->funding, pod_link_new (url, text));
          g_free (url);
        }
      else if (ns == NS_IS_DC && !strcmp (local, "creator"))
        take (&dc_creator, text_of (child));
      else if (ns == NS_IS_DC && !strcmp (local, "language"))
        take (&parsed->language, text_of (child));
      else if (ns == NS_IS_MEDIA && !strcmp (local, "thumbnail"))
        take (&media_image, resolve_in (child, attr (child, "url")));
    }
  parsed->author = g_steal_pointer ((itunes_author ? &itunes_author : editor ? &editor : dc_creator ? &dc_creator
                                     : &atom_author));
  parsed->image = g_steal_pointer ((itunes_image ? &itunes_image : media_image ? &media_image
                                    : rss_image ? &rss_image : atom_logo ? &atom_logo : &atom_icon));
  if (!parsed->description)
    parsed->description = g_steal_pointer ((summary ? &summary : &subtitle));
}

/* ---- the encoding ---- */

/* the encoding the XML declaration names, lowercased, or NULL */
static char *
declared_encoding (const char *data, gsize length)
{
  const char *end, *enc;
  gsize n = MIN (length, 200);
  g_autofree char *head = g_strndup (data, n);

  if (!g_str_has_prefix (head, "<?xml"))
    return NULL;
  end = strstr (head, "?>");
  if (!end)
    return NULL;
  enc = g_strstr_len (head, end - head, "encoding");
  if (!enc)
    return NULL;
  enc += strlen ("encoding");
  while (*enc == ' ' || *enc == '=')
    enc++;
  if (*enc == '"' || *enc == '\'')
    {
      char quote = *enc++;
      const char *close = strchr (enc, quote);

      if (close)
        return g_ascii_strdown (enc, close - enc);
    }
  return NULL;
}

/* bytes said to be UTF-8 (or saying nothing) that are not: read as Windows-1252, the usual culprit, which takes
 * every byte (those it leaves undefined as Latin-1's) */
static char *
from_cp1252 (const char *data, gsize length)
{
  static const gunichar high[32] = {
    0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D,
    0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A,
    0x0153, 0x9D, 0x017E, 0x0178,
  };
  GString *out = g_string_sized_new (length + length / 8);

  for (gsize i = 0; i < length; i++)
    {
      guchar c = (guchar) data[i];

      if (c < 0x80)
        g_string_append_c (out, (char) c);
      else
        g_string_append_unichar (out, c < 0xA0 ? high[c - 0x80] : (gunichar) c);
    }
  return g_string_free (out, FALSE);
}

/* text converted to UTF-8 still declares the encoding it had: the declaration is written anew */
static char *
redeclare_utf8 (char *converted)
{
  char *end;
  char *out;

  if (!g_str_has_prefix (converted, "<?xml") || !(end = strstr (converted, "?>")))
    return converted;
  out = g_strconcat ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>", end + 2, NULL);
  g_free (converted);
  return out;
}

/* ---- a feed that is not well-formed ---- */

static gboolean
xml_name_char (char c)
{
  return g_ascii_isalnum (c) || c == ':' || c == '_' || c == '-' || c == '.' || (guchar) c >= 0x80;
}

/* where `needle` starts at or after `p`, or NULL */
static const char *
find (const char *p, const char *end, const char *needle)
{
  gsize n = strlen (needle);

  for (; p + n <= end; p++)
    if (*p == needle[0] && !memcmp (p, needle, n))
      return p;
  return NULL;
}

/* "&" at `p` as XML takes it: a character reference or one of XML's five entities kept, an HTML entity ("&nbsp;",
 * "&eacute;") as its character's number, anything else ("AT&T", "?a=1&b=2") escaped; returns how much it used */
static gsize
put_ampersand (GString *out, const char *p, const char *end)
{
  static const char *const xml_entities[] = { "amp", "lt", "gt", "quot", "apos", NULL };
  const char *q = p + 1;
  char name[16];
  gsize n = 0;

  if (q < end && *q == '#')
    {
      gboolean hex = q + 1 < end && (q[1] == 'x' || q[1] == 'X');
      const char *digits = q + (hex ? 2 : 1), *r = digits;

      while (r < end && (hex ? g_ascii_isxdigit (*r) : g_ascii_isdigit (*r)))
        r++;
      if (r > digits && r < end && *r == ';' && r - digits < 8)
        {
          g_string_append_len (out, p, r + 1 - p);
          return r + 1 - p;
        }
    }
  else
    {
      while (q + n < end && n < sizeof name - 1 && g_ascii_isalnum (q[n]))
        {
          name[n] = q[n];
          n++;
        }
      name[n] = '\0';
      if (n && q + n < end && q[n] == ';')
        {
          const htmlEntityDesc *entity;

          if (g_strv_contains (xml_entities, name))
            {
              g_string_append_len (out, p, n + 2);
              return n + 2;
            }
          entity = htmlEntityLookup ((const xmlChar *) name);
          if (entity)
            {
              g_string_append_printf (out, "&#%u;", entity->value);
              return n + 2;
            }
        }
    }
  g_string_append (out, "&amp;");
  return 1;
}

/* text or an attribute's value: "&" and "<" made what XML wants */
static void
put_text (GString *out, const char *p, const char *end)
{
  while (p < end)
    {
      if (*p == '&')
        p += put_ampersand (out, p, end);
      else if (*p == '<')
        {
          g_string_append (out, "&lt;");
          p++;
        }
      else
        g_string_append_c (out, *p++);
    }
}

/* HTML's empty elements, written in feeds as "<br>" without a "/"; not "link" or "source", which RSS gives text */
static gboolean
html_void (const char *name)
{
  static const char *const names[] = { "br", "hr", "img", "wbr", "input", "meta", "col", "area", "param", "track",
                                       "embed", "basefont", NULL };

  for (int i = 0; names[i]; i++)
    if (!g_ascii_strcasecmp (name, names[i]))
      return TRUE;
  return FALSE;
}

/* A start tag from `p` (at its "<"): written with its attributes quoted and escaped; returns where it ends (after
 * its ">"), or NULL when the text ends first. `name` gets the element's name, `empty` whether it closes itself. */
static const char *
put_start_tag (GString *out, const char *p, const char *end, char **name, gboolean *empty)
{
  const char *q = p + 1, *name_end;

  while (q < end && xml_name_char (*q))
    q++;
  name_end = q;
  *name = g_strndup (p + 1, name_end - p - 1);
  *empty = FALSE;
  g_string_append_len (out, p, name_end - p);
  while (q < end)
    {
      const char *attr, *attr_end;

      while (q < end && g_ascii_isspace (*q))
        q++;
      if (q >= end)
        break;
      if (*q == '>')
        {
          if (html_void (*name) && !strchr (*name, ':'))
            {
              *empty = TRUE;
              g_string_append_c (out, '/');
            }
          g_string_append_c (out, '>');
          return q + 1;
        }
      if (*q == '/' && q + 1 < end && q[1] == '>')
        {
          *empty = TRUE;
          g_string_append (out, "/>");
          return q + 2;
        }
      attr = q;
      while (q < end && xml_name_char (*q))
        q++;
      attr_end = q;
      if (attr_end == attr)
        {
          /* something that is not an attribute: passed over */
          q++;
          continue;
        }
      while (q < end && g_ascii_isspace (*q))
        q++;
      g_string_append_c (out, ' ');
      g_string_append_len (out, attr, attr_end - attr);
      g_string_append (out, "=\"");
      if (q < end && *q == '=')
        {
          const char *value, *value_end;

          q++;
          while (q < end && g_ascii_isspace (*q))
            q++;
          if (q < end && (*q == '"' || *q == '\''))
            {
              char quote = *q++;

              value = q;
              while (q < end && *q != quote)
                q++;
              value_end = q;
              if (q < end)
                q++;
            }
          else
            {
              /* a value without quotes: up to a space or the tag's end */
              value = q;
              while (q < end && !g_ascii_isspace (*q) && *q != '>' && !(*q == '/' && q + 1 < end && q[1] == '>'))
                q++;
              value_end = q;
            }
          for (const char *v = value; v < value_end;)
            {
              if (*v == '"')
                {
                  g_string_append (out, "&quot;");
                  v++;
                }
              else if (*v == '&')
                v += put_ampersand (out, v, value_end);
              else if (*v == '<')
                {
                  g_string_append (out, "&lt;");
                  v++;
                }
              else
                g_string_append_c (out, *v++);
            }
        }
      else
        /* an attribute without a value, as HTML writes "controls": its name as its value */
        g_string_append_len (out, attr, attr_end - attr);
      g_string_append_c (out, '"');
    }
  return NULL;
}

/* Text that libxml2 could not read as XML, mended as a browser would before it is read again: tags closed in the
 * order they were opened (an end tag for one further out closes those inside it, one for an element that is not
 * open is dropped, and the rest are closed at the end), "<br>" and HTML's other empty elements closed, HTML's
 * entities made characters, a bare "&" or "<" escaped and attributes quoted. Comments, CDATA sections, processing
 * instructions and the document type pass unchanged. */
static char *
repair_xml (const char *data, gsize length)
{
  GString *out = g_string_sized_new (length + length / 8 + 64);
  g_autoptr (GPtrArray) open = g_ptr_array_new_with_free_func (g_free);
  const char *p = data, *end = data + length;

  while (p < end)
    {
      const char *text = p;

      while (p < end && *p != '<')
        p++;
      put_text (out, text, p);
      if (p >= end)
        break;
      if (end - p >= 4 && !memcmp (p, "<!--", 4))
        {
          const char *close = find (p + 4, end, "-->");

          g_string_append_len (out, p, close ? close + 3 - p : end - p);
          if (!close)
            g_string_append (out, "-->");
          p = close ? close + 3 : end;
        }
      else if (end - p >= 9 && !memcmp (p, "<![CDATA[", 9))
        {
          const char *close = find (p + 9, end, "]]>");

          g_string_append_len (out, p, close ? close + 3 - p : end - p);
          if (!close)
            g_string_append (out, "]]>");
          p = close ? close + 3 : end;
        }
      else if (end - p >= 2 && p[1] == '?')
        {
          const char *close = find (p + 2, end, "?>");

          if (!close)
            break;
          g_string_append_len (out, p, close + 2 - p);
          p = close + 2;
        }
      else if (end - p >= 2 && p[1] == '!')
        {
          /* <!DOCTYPE …>, with its internal subset in brackets */
          const char *q = p + 2;
          int depth = 0;
          char quote = 0;

          for (; q < end; q++)
            {
              if (quote)
                quote = *q == quote ? 0 : quote;
              else if (*q == '"' || *q == '\'')
                quote = *q;
              else if (*q == '[')
                depth++;
              else if (*q == ']')
                depth--;
              else if (*q == '>' && depth <= 0)
                break;
            }
          if (q >= end)
            break;
          g_string_append_len (out, p, q + 1 - p);
          p = q + 1;
        }
      else if (end - p >= 3 && p[1] == '/' && xml_name_char (p[2]))
        {
          const char *q = p + 2, *close;
          g_autofree char *name = NULL;
          int found = -1;

          while (q < end && xml_name_char (*q))
            q++;
          name = g_strndup (p + 2, q - p - 2);
          close = memchr (q, '>', end - q);
          p = close ? close + 1 : end;
          for (int i = (int) open->len - 1; i >= 0 && found < 0; i--)
            if (!strcmp (open->pdata[i], name))
              found = i;
          /* <Title>…</title> */
          for (int i = (int) open->len - 1; i >= 0 && found < 0; i--)
            if (!g_ascii_strcasecmp (open->pdata[i], name))
              found = i;
          if (found < 0)
            continue;
          while ((int) open->len > found)
            {
              g_string_append_printf (out, "</%s>", (char *) open->pdata[open->len - 1]);
              g_ptr_array_remove_index (open, open->len - 1);
            }
        }
      else if (end - p >= 2 && (g_ascii_isalpha (p[1]) || p[1] == '_' || (guchar) p[1] >= 0x80))
        {
          char *name = NULL;
          gboolean empty;
          gsize mark = out->len;
          const char *after = put_start_tag (out, p, end, &name, &empty);

          if (!after)
            {
              /* the text ends inside a tag: the tag goes */
              g_free (name);
              g_string_truncate (out, mark);
              break;
            }
          if (empty)
            g_free (name);
          else
            g_ptr_array_add (open, name);
          p = after;
        }
      else
        {
          /* "a < b" */
          g_string_append (out, "&lt;");
          p++;
        }
    }
  while (open->len)
    {
      g_string_append_printf (out, "</%s>", (char *) open->pdata[open->len - 1]);
      g_ptr_array_remove_index (open, open->len - 1);
    }
  return g_string_free (out, FALSE);
}

/* whether libxml2 can read text in `encoding` */
static gboolean
encoding_known (const char *encoding)
{
  xmlCharEncodingHandlerPtr handler = xmlFindCharEncodingHandler (encoding);

  if (!handler)
    return FALSE;
  xmlCharEncCloseFunc (handler);
  return TRUE;
}

/* ---- the feed ---- */

static gboolean
looks_like_html (const char *data, gsize length)
{
  gsize n = MIN (length, 1024);
  g_autofree char *head = g_ascii_strdown (data, n);

  return g_str_has_prefix (head, "<!doctype html") || g_str_has_prefix (head, "<html")
         || (strstr (head, "<html") && !strstr (head, "<rss") && !strstr (head, "<feed") && !strstr (head, "<rdf"));
}

PodParsed *
pod_feed_parse (const char *data, gssize length, const char *base_url, GError **error)
{
  return pod_feed_parse_charset (data, length, base_url, NULL, error);
}

PodParsed *
pod_feed_parse_charset (const char *data, gssize length, const char *base_url, const char *charset, GError **error)
{
  g_autofree char *converted = NULL, *encoding = NULL, *recoded = NULL;
  const char *start = data;
  gsize n;
  xmlDoc *doc;
  xmlNode *root, *channel = NULL;
  const char *local;
  Ns ns;
  PodParsed *parsed;
  gboolean atom = FALSE, rdf = FALSE;

  if (!data)
    length = 0;
  n = length < 0 ? strlen (data) : (gsize) length;
  /* a byte order mark and whitespace before the declaration, which XML does not allow */
  if (n >= 3 && (guchar) start[0] == 0xEF && (guchar) start[1] == 0xBB && (guchar) start[2] == 0xBF)
    {
      start += 3;
      n -= 3;
    }
  /* UTF-16, by its byte order mark: made UTF-8 first, so that what follows reads it as any other */
  else if (n >= 2 && (((guchar) start[0] == 0xFF && (guchar) start[1] == 0xFE)
                      || ((guchar) start[0] == 0xFE && (guchar) start[1] == 0xFF)))
    {
      recoded = g_convert (start + 2, (n - 2) & ~(gsize) 1, "UTF-8",
                         (guchar) start[0] == 0xFF ? "UTF-16LE" : "UTF-16BE", NULL, NULL, NULL);
      if (!recoded)
        {
          g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML, "Not a feed: no XML in it");
          return NULL;
        }
      recoded = redeclare_utf8 (recoded);
      start = recoded;
      n = strlen (recoded);
    }
  while (n && g_ascii_isspace (*start))
    {
      start++;
      n--;
    }
  if (!n)
    {
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_EMPTY, "Not a feed: nothing in it");
      return NULL;
    }
  if (start[0] != '<')
    {
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML, "Not a feed: no XML in it");
      return NULL;
    }
  if (looks_like_html (start, n))
    {
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_HTML, "A web page, not a feed");
      return NULL;
    }
  encoding = declared_encoding (start, n);
  /* no encoding declared: the one the server named (Content-Type's charset), for text that is not UTF-8 (a
   * Windows-1251 or -1255 feed without a declaration). UTF-8 text stays UTF-8 whatever the server said */
  if (!encoding && !recoded && charset && *charset && !g_utf8_validate (start, n, NULL))
    {
      g_autofree char *named = g_ascii_strdown (charset, -1);

      static const char *const as_is[] = { "utf-8", "utf8", "iso-8859-1", "iso8859-1", "latin1", "latin-1",
                                           "us-ascii", "ascii", "windows-1252", "cp1252", NULL };

      /* (Latin-1 and its kin go on as below: read as Windows-1252, as feeds mean it) */
      if (!g_strv_contains (as_is, named))
        {
          char *text = g_convert (start, n, "UTF-8", named, NULL, NULL, NULL);

          /* (bytes that are not that encoding either go on as any text that is not UTF-8) */
          if (text)
            {
              recoded = redeclare_utf8 (text);
              start = recoded;
              n = strlen (recoded);
            }
        }
    }
  {
    static const char *const western[] = { "iso-8859-1", "iso8859-1", "latin1", "latin-1", "l1", "us-ascii",
                                           "ascii", "windows-1252", "cp1252", NULL };
    gboolean valid = g_utf8_validate (start, n, NULL);
    gboolean utf8 = !encoding || !strcmp (encoding, "utf-8") || !strcmp (encoding, "utf8");
    gboolean latin = encoding && g_strv_contains (western, encoding);
    gboolean unknown = encoding && !utf8 && !latin && !encoding_known (encoding);

    /* Latin-1 as feeds mean it (Windows-1252), and the bytes of one saying UTF-8 or an encoding nobody knows that
     * are not UTF-8; bytes said to be Latin-1 that are UTF-8 (never true of Latin-1 text with a letter beyond
     * ASCII) are UTF-8 */
    if (!valid && (utf8 || latin || unknown))
      converted = redeclare_utf8 (from_cp1252 (start, n));
    else if (valid && (latin || unknown))
      converted = redeclare_utf8 (g_strndup (start, n));
    if (converted)
      {
        start = converted;
        n = strlen (converted);
      }
  }
  /* read as it is when it is well-formed; else mended first, and read in libxml2's recovery mode */
  doc = xmlReadMemory (start, (int) MIN (n, G_MAXINT), base_url, (converted || recoded) ? "UTF-8" : NULL,
                       XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_NOCDATA
                       | XML_PARSE_COMPACT);
  if (!doc)
    {
      g_autofree char *mended = repair_xml (start, n);

      doc = xmlReadMemory (mended, (int) MIN (strlen (mended), G_MAXINT), base_url,
                           (converted || recoded) ? "UTF-8" : NULL,
                           XML_PARSE_RECOVER | XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING
                           | XML_PARSE_NOCDATA | XML_PARSE_COMPACT);
    }
  root = doc ? xmlDocGetRootElement (doc) : NULL;
  if (!root)
    {
      if (doc)
        xmlFreeDoc (doc);
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML, "Not a feed: it cannot be read as XML");
      return NULL;
    }
  ns = node_ns (root, &local);
  if (!g_ascii_strcasecmp (local, "html"))
    {
      xmlFreeDoc (doc);
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_HTML, "A web page, not a feed");
      return NULL;
    }
  if (!strcmp (local, "rss") && ns != NS_IS_ATOM)
    {
      for (xmlNode *child = root->children; child && !channel; child = child->next)
        if (is (child, NS_NONE, "channel"))
          channel = child;
    }
  else if (!strcmp (local, "feed") && (ns == NS_IS_ATOM || ns == NS_NONE))
    {
      channel = root;
      atom = TRUE;
    }
  else if (!strcmp (local, "RDF") && ns == NS_IS_RDF)
    {
      for (xmlNode *child = root->children; child && !channel; child = child->next)
        if (is (child, NS_NONE, "channel"))
          channel = child;
      rdf = TRUE;
    }
  if (!channel)
    {
      xmlFreeDoc (doc);
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED, "Not a feed: neither RSS nor Atom");
      return NULL;
    }
  parsed = g_new0 (PodParsed, 1);
  parsed->funding = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_link_free);
  parsed->items = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_item_free);
  read_channel (parsed, channel, atom);
  /* RSS 1.0: the items beside the channel */
  if (rdf)
    for (xmlNode *child = root->children; child; child = child->next)
      if (is (child, NS_NONE, "item"))
        g_ptr_array_add (parsed->items, read_item (child, FALSE));
  if (atom && !parsed->language)
    {
      xmlChar *lang = xmlNodeGetLang (root);

      if (lang)
        {
          parsed->language = g_strdup ((const char *) lang);
          xmlFree (lang);
        }
    }
  xmlFreeDoc (doc);
  return parsed;
}

/* ---- a page's feeds ---- */

static void
discover_in (xmlNode *node, const char *base, GPtrArray *found)
{
  for (; node; node = node->next)
    {
      if (node->type != XML_ELEMENT_NODE)
        continue;
      if (!g_ascii_strcasecmp ((const char *) node->name, "link"))
        {
          g_autofree char *rel = attr (node, "rel"), *type = attr (node, "type"), *href = attr (node, "href");
          g_autofree char *title = attr (node, "title"), *url = NULL;
          g_auto (GStrv) rels = NULL;
          gboolean alternate = FALSE;

          if (!rel || !type || !href)
            continue;
          rels = g_strsplit_set (rel, " \t\n", -1);
          for (int i = 0; rels[i]; i++)
            if (!g_ascii_strcasecmp (rels[i], "alternate"))
              alternate = TRUE;
          if (!alternate || (g_ascii_strcasecmp (type, "application/rss+xml")
                             && g_ascii_strcasecmp (type, "application/atom+xml")
                             && g_ascii_strcasecmp (type, "application/x-rss+xml")))
            continue;
          url = pod_resolve_url (base, href);
          if (url && !g_str_has_prefix (url, "javascript:"))
            {
              gboolean seen = FALSE;

              for (guint i = 0; i < found->len; i++)
                if (!strcmp (((PodLink *) found->pdata[i])->url, url))
                  seen = TRUE;
              if (!seen)
                g_ptr_array_add (found, pod_link_new (url, title));
            }
          continue;
        }
      discover_in (node->children, base, found);
    }
}

/* <base href> where the page has one */
static char *
page_base (xmlNode *node, const char *base)
{
  for (; node; node = node->next)
    {
      if (node->type != XML_ELEMENT_NODE)
        continue;
      if (!g_ascii_strcasecmp ((const char *) node->name, "base"))
        {
          g_autofree char *href = attr (node, "href");

          if (href)
            return pod_resolve_url (base, href);
        }
      else
        {
          char *found = page_base (node->children, base);

          if (found)
            return found;
        }
    }
  return NULL;
}

GPtrArray *
pod_feed_discover (const char *html, gssize length, const char *base_url)
{
  GPtrArray *found = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_link_free);
  g_autofree char *base = NULL;
  htmlDocPtr doc;
  gsize n;

  if (!html)
    return found;
  n = length < 0 ? strlen (html) : (gsize) length;
  doc = htmlReadMemory (html, (int) MIN (n, G_MAXINT), base_url, NULL,
                        HTML_PARSE_RECOVER | HTML_PARSE_NONET | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING);
  if (!doc)
    return found;
  base = page_base (xmlDocGetRootElement (doc), base_url);
  discover_in (xmlDocGetRootElement (doc), base ? base : base_url, found);
  xmlFreeDoc (doc);
  return found;
}
