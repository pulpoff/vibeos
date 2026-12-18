/* pod-parse: see pod-parse.h */
#include "pod-parse.h"

#include <json-glib/json-glib.h>
#include <libxml/HTMLparser.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <string.h>

/* ---- chapters: JSON ---- */

static int
compare_chapters (gconstpointer a, gconstpointer b)
{
  const PodChapter *x = *(PodChapter *const *) a, *y = *(PodChapter *const *) b;

  return x->start_ms < y->start_ms ? -1 : x->start_ms > y->start_ms;
}

static const char *
member_string (JsonObject *object, const char *name)
{
  JsonNode *node = object ? json_object_get_member (object, name) : NULL;

  if (!node || !JSON_NODE_HOLDS_VALUE (node) || json_node_get_value_type (node) != G_TYPE_STRING)
    return NULL;
  return json_node_get_string (node);
}

/* a string, or a whole number written as one (iTunes' ids are numbers), as a new string */
static char *
member_text (JsonObject *object, const char *name)
{
  JsonNode *node = object ? json_object_get_member (object, name) : NULL;
  const char *s;

  if (!node || !JSON_NODE_HOLDS_VALUE (node))
    return NULL;
  if (json_node_get_value_type (node) == G_TYPE_INT64)
    return g_strdup_printf ("%" G_GINT64_FORMAT, json_node_get_int (node));
  if (json_node_get_value_type (node) != G_TYPE_STRING)
    return NULL;
  s = json_node_get_string (node);
  if (!s)
    return NULL;
  {
    char *copy = g_strstrip (g_strdup (s));

    if (!*copy)
      g_clear_pointer (&copy, g_free);
    return copy;
  }
}

static gboolean
member_number (JsonObject *object, const char *name, double *value)
{
  JsonNode *node = json_object_get_member (object, name);
  GType type;

  if (!node || !JSON_NODE_HOLDS_VALUE (node))
    return FALSE;
  type = json_node_get_value_type (node);
  if (type == G_TYPE_INT64 || type == G_TYPE_DOUBLE)
    {
      *value = json_node_get_double (node);
      return TRUE;
    }
  /* "startTime": "12.5", which some tools write */
  if (type == G_TYPE_STRING)
    {
      const char *s = json_node_get_string (node);
      char *end = NULL;

      if (!s)
        return FALSE;
      *value = g_ascii_strtod (s, &end);
      return end != s && *end == '\0';
    }
  return FALSE;
}

GPtrArray *
pod_chapters_parse_json (const char *data, gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root;
  JsonObject *object;
  JsonArray *list;
  GPtrArray *chapters;

  if (!json_parser_load_from_data (parser, data ? data : "", data ? length : 0, error))
    return NULL;
  root = json_parser_get_root (parser);
  object = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  if (!object || !json_object_has_member (object, "chapters")
      || !JSON_NODE_HOLDS_ARRAY (json_object_get_member (object, "chapters")))
    {
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED, "Not a chapters file");
      return NULL;
    }
  list = json_object_get_array_member (object, "chapters");
  chapters = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_chapter_free);
  for (guint i = 0; i < json_array_get_length (list); i++)
    {
      JsonNode *node = json_array_get_element (list, i);
      JsonObject *entry = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
      JsonNode *toc;
      PodChapter *chapter;
      const char *title;
      double start;

      if (!entry || !member_number (entry, "startTime", &start) || start < 0)
        continue;
      /* a chapter kept out of the table of contents (a picture's change within a chapter) */
      toc = json_object_get_member (entry, "toc");
      if (toc && JSON_NODE_HOLDS_VALUE (toc) && json_node_get_value_type (toc) == G_TYPE_BOOLEAN
          && !json_node_get_boolean (toc))
        continue;
      title = member_string (entry, "title");
      chapter = pod_chapter_new ((gint64) (start * 1000 + 0.5), title ? title : "");
      g_strstrip (chapter->title);
      chapter->url = member_text (entry, "url");
      chapter->image = member_text (entry, "img");
      g_ptr_array_add (chapters, chapter);
    }
  g_ptr_array_sort (chapters, compare_chapters);
  return chapters;
}

/* ---- chapters: ID3v2 ---- */

static guint32
be32 (const guint8 *p)
{
  return ((guint32) p[0] << 24) | ((guint32) p[1] << 16) | ((guint32) p[2] << 8) | p[3];
}

/* a synchsafe integer: seven bits a byte */
static guint32
synchsafe (const guint8 *p)
{
  return ((guint32) (p[0] & 0x7F) << 21) | ((guint32) (p[1] & 0x7F) << 14) | ((guint32) (p[2] & 0x7F) << 7)
         | (p[3] & 0x7F);
}

/* the unsynchronisation scheme undone: every 0xFF 0x00 back to 0xFF */
static GByteArray *
resync (const guint8 *data, gsize length)
{
  GByteArray *out = g_byte_array_sized_new (length);

  for (gsize i = 0; i < length; i++)
    {
      g_byte_array_append (out, &data[i], 1);
      if (data[i] == 0xFF && i + 1 < length && data[i + 1] == 0x00)
        i++;
    }
  return out;
}

/* a text frame's or a field's text in its encoding (0 Latin-1, 1 UTF-16 with a byte order mark, 2 UTF-16BE, 3
 * UTF-8), up to its terminator; `used` gets how many bytes it took, the terminator too */
static char *
id3_text (const guint8 *p, gsize length, int encoding, gsize *used)
{
  gsize end = 0, step = encoding == 1 || encoding == 2 ? 2 : 1;
  const char *charset;
  char *text;

  while (end + step <= length)
    {
      if (step == 1 ? p[end] == 0 : (p[end] == 0 && p[end + 1] == 0))
        break;
      end += step;
    }
  if (used)
    *used = MIN (end + step, length);
  switch (encoding)
    {
    case 0:
      charset = "ISO-8859-1";
      break;
    case 1:
      charset = end >= 2 && p[0] == 0xFE && p[1] == 0xFF ? "UTF-16BE" : "UTF-16LE";
      if (end >= 2 && ((p[0] == 0xFF && p[1] == 0xFE) || (p[0] == 0xFE && p[1] == 0xFF)))
        {
          p += 2;
          end -= 2;
        }
      break;
    case 2:
      charset = "UTF-16BE";
      break;
    case 3:
      charset = "UTF-8";
      break;
    default:
      return NULL;
    }
  if (encoding == 3)
    text = g_utf8_make_valid ((const char *) p, end);
  else
    text = g_convert ((const char *) p, end, "UTF-8", charset, NULL, NULL, NULL);
  if (text)
    g_strstrip (text);
  return text;
}

typedef struct {
  int version;                  /* 3 or 4 */
  gboolean unsync;              /* the whole tag unsynchronised (2.4: every frame) */
} Id3;

/* whether a frame, padding or the end is at `pos` */
static gboolean
frame_follows (const guint8 *data, gsize length, gsize pos)
{
  if (pos == length)
    return TRUE;
  if (pos > length)
    return FALSE;
  if (data[pos] == 0)
    return TRUE;
  if (pos + 4 > length)
    return FALSE;
  for (int i = 0; i < 4; i++)
    if (!g_ascii_isupper (data[pos + i]) && !g_ascii_isdigit (data[pos + i]))
      return FALSE;
  return TRUE;
}

/* walks the frames in `data`, calling `frame` with each one's id and body; stops at padding or at the end */
typedef void (*FrameFunc) (const Id3 *tag, const char *id, const guint8 *body, gsize length, gpointer data);

static void
id3_frames (const Id3 *tag, const guint8 *data, gsize length, FrameFunc frame, gpointer user)
{
  gsize pos = 0;

  while (pos + 10 <= length)
    {
      const guint8 *h = data + pos;
      char id[5];
      guint32 size;
      guint8 flags;
      const guint8 *body;
      gsize body_length;
      g_autoptr (GByteArray) undone = NULL;

      if (h[0] == 0)
        break;
      for (int i = 0; i < 4; i++)
        {
          if (!g_ascii_isupper (h[i]) && !g_ascii_isdigit (h[i]))
            return;
          id[i] = (char) h[i];
        }
      id[4] = '\0';
      size = tag->version == 4 ? synchsafe (h + 4) : be32 (h + 4);
      /* ID3v2.4's sizes are synchsafe, but some writers put plain ones there: the plain one is taken when only it
       * leads to another frame, to padding or to the end */
      if (tag->version == 4 && be32 (h + 4) != size && !frame_follows (data, length, pos + 10 + (gsize) size)
          && frame_follows (data, length, pos + 10 + (gsize) be32 (h + 4)))
        size = be32 (h + 4);
      flags = h[9];
      if (size > length - pos - 10)
        return;
      body = h + 10;
      body_length = size;
      pos += 10 + size;
      if (tag->version == 4)
        {
          /* compressed or encrypted: not read */
          if (flags & 0x0C)
            continue;
          if (flags & 0x40)
            {
              if (body_length < 1)
                continue;
              body++;
              body_length--;
            }
          if (flags & 0x01)
            {
              if (body_length < 4)
                continue;
              body += 4;
              body_length -= 4;
            }
          if ((flags & 0x02) || tag->unsync)
            {
              undone = resync (body, body_length);
              body = undone->data;
              body_length = undone->len;
            }
        }
      else
        {
          if (flags & 0xC0)
            continue;
          if (flags & 0x20)
            {
              if (body_length < 1)
                continue;
              body++;
              body_length--;
            }
        }
      frame (tag, id, body, body_length, user);
    }
}

typedef struct {
  char *title, *url;
} ChapterParts;

static void
on_chapter_frame (const Id3 *tag, const char *id, const guint8 *body, gsize length, gpointer data)
{
  ChapterParts *parts = data;

  if (!strcmp (id, "TIT2") && length >= 1 && !parts->title)
    parts->title = id3_text (body + 1, length - 1, body[0], NULL);
  else if (!strcmp (id, "WXXX") && length >= 1 && !parts->url)
    {
      gsize used = 0;
      g_autofree char *description = id3_text (body + 1, length - 1, body[0], &used);

      /* the address after the description, always Latin-1 */
      if (1 + used < length)
        {
          char *url = id3_text (body + 1 + used, length - 1 - used, 0, NULL);

          if (url && *url)
            parts->url = url;
          else
            g_free (url);
        }
    }
}

static void
on_tag_frame (const Id3 *tag, const char *id, const guint8 *body, gsize length, gpointer data)
{
  GPtrArray *chapters = data;
  ChapterParts parts = { 0 };
  Id3 inner = *tag;
  gsize n = 0;
  guint32 start;
  PodChapter *chapter;

  if (strcmp (id, "CHAP"))
    return;
  /* the element id, NUL-terminated, then start and end times and offsets, then the frames inside */
  while (n < length && body[n])
    n++;
  n++;
  if (n + 16 > length)
    return;
  start = be32 (body + n);
  n += 16;
  /* the frame was resynchronised as a whole already */
  inner.unsync = FALSE;
  id3_frames (&inner, body + n, length - n, on_chapter_frame, &parts);
  chapter = pod_chapter_new (start, parts.title ? parts.title : "");
  chapter->url = parts.url;
  g_free (parts.title);
  g_ptr_array_add (chapters, chapter);
}

/* the tag's length, header included (and its footer), from its first ten bytes; 0 when there is no ID3v2 tag */
static gsize
id3_length (const guint8 *data, gsize length)
{
  if (length < 10 || memcmp (data, "ID3", 3) || data[3] == 0xFF || data[4] == 0xFF)
    return 0;
  if ((data[6] | data[7] | data[8] | data[9]) & 0x80)
    return 0;
  return 10 + synchsafe (data + 6) + (data[3] == 4 && (data[5] & 0x10) ? 10 : 0);
}

GPtrArray *
pod_chapters_parse_id3 (const guint8 *data, gsize length)
{
  Id3 tag = { 0 };
  g_autoptr (GByteArray) undone = NULL;
  const guint8 *frames;
  gsize size, n;
  GPtrArray *chapters;

  if (!data || !id3_length (data, length))
    return NULL;
  tag.version = data[3];
  if (tag.version != 3 && tag.version != 4)
    return NULL;
  size = synchsafe (data + 6);
  size = MIN (size, length - 10);
  frames = data + 10;
  n = size;
  tag.unsync = (data[5] & 0x80) != 0;
  /* ID3v2.3 unsynchronises the whole tag, extended header too */
  if (tag.version == 3 && tag.unsync)
    {
      undone = resync (frames, n);
      frames = undone->data;
      n = undone->len;
    }
  if (data[5] & 0x40)
    {
      gsize skip;

      if (n < 4)
        return NULL;
      skip = tag.version == 4 ? synchsafe (frames) : be32 (frames) + 4;
      if (skip > n)
        return NULL;
      frames += skip;
      n -= skip;
    }
  chapters = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_chapter_free);
  id3_frames (&tag, frames, n, on_tag_frame, chapters);
  if (!chapters->len)
    {
      g_ptr_array_unref (chapters);
      return NULL;
    }
  g_ptr_array_sort (chapters, compare_chapters);
  return chapters;
}

/* the most of a tag read from a file: a tag with large pictures in its chapters is still read whole */
#define ID3_MAX (32 * 1024 * 1024)

GPtrArray *
pod_chapters_read_file (const char *path)
{
  guint8 header[10];
  g_autofree guint8 *tag = NULL;
  gsize length;
  FILE *file;
  GPtrArray *chapters = NULL;

  file = path ? fopen (path, "rb") : NULL;
  if (!file)
    return NULL;
  if (fread (header, 1, 10, file) == 10 && (length = id3_length (header, 10)) && length <= ID3_MAX)
    {
      tag = g_malloc (length);
      memcpy (tag, header, 10);
      if (fread (tag + 10, 1, length - 10, file) == length - 10)
        chapters = pod_chapters_parse_id3 (tag, length);
    }
  fclose (file);
  return chapters;
}

/* ---- OPML ---- */

void
pod_opml_entry_free (PodOpmlEntry *entry)
{
  if (!entry)
    return;
  g_free (entry->title);
  g_free (entry->url);
  g_free (entry->html_url);
  g_free (entry);
}

/* an attribute whatever the case of its name (xmlUrl, xmlurl, XMLURL); trimmed, NULL when empty */
static char *
opml_attr (xmlNode *node, const char *name)
{
  for (xmlAttr *a = node->properties; a; a = a->next)
    if (!g_ascii_strcasecmp ((const char *) a->name, name))
      {
        xmlChar *value = xmlNodeGetContent ((xmlNode *) a);
        char *copy = value ? g_strstrip (g_strdup ((const char *) value)) : NULL;

        if (value)
          xmlFree (value);
        if (copy && !*copy)
          g_clear_pointer (&copy, g_free);
        return copy;
      }
  return NULL;
}

static void
opml_outlines (xmlNode *node, GPtrArray *entries)
{
  for (; node; node = node->next)
    {
      g_autofree char *type = NULL;
      char *url;

      if (node->type != XML_ELEMENT_NODE || g_ascii_strcasecmp ((const char *) node->name, "outline"))
        continue;
      url = opml_attr (node, "xmlUrl");
      type = opml_attr (node, "type");
      /* a feed: type "rss" or none ("atom" too, which a few apps write); not "link" or "include" */
      if (url && type && g_ascii_strcasecmp (type, "rss") && g_ascii_strcasecmp (type, "atom"))
        g_clear_pointer (&url, g_free);
      if (url)
        {
          PodOpmlEntry *entry = g_new0 (PodOpmlEntry, 1);

          entry->url = url;
          entry->title = opml_attr (node, "text");
          if (!entry->title)
            entry->title = opml_attr (node, "title");
          entry->html_url = opml_attr (node, "htmlUrl");
          g_ptr_array_add (entries, entry);
        }
      /* a folder's podcasts */
      opml_outlines (node->children, entries);
    }
}

GPtrArray *
pod_opml_parse (const char *data, gssize length, GError **error)
{
  xmlDoc *doc;
  xmlNode *root;
  GPtrArray *entries;
  gsize n;
  const char *start = data;

  if (!data)
    {
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML, "Not an OPML file");
      return NULL;
    }
  n = length < 0 ? strlen (data) : (gsize) length;
  if (n >= 3 && (guchar) start[0] == 0xEF && (guchar) start[1] == 0xBB && (guchar) start[2] == 0xBF)
    {
      start += 3;
      n -= 3;
    }
  while (n && g_ascii_isspace (*start))
    {
      start++;
      n--;
    }
  doc = n && *start == '<' ? xmlReadMemory (start, (int) MIN (n, G_MAXINT), NULL, NULL,
                                            XML_PARSE_RECOVER | XML_PARSE_NONET | XML_PARSE_NOERROR
                                            | XML_PARSE_NOWARNING | XML_PARSE_NOCDATA)
                           : NULL;
  root = doc ? xmlDocGetRootElement (doc) : NULL;
  if (!root)
    {
      if (doc)
        xmlFreeDoc (doc);
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_XML, "Not an OPML file: it cannot be read as XML");
      return NULL;
    }
  if (g_ascii_strcasecmp ((const char *) root->name, "opml"))
    {
      xmlFreeDoc (doc);
      g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED, "Not an OPML file");
      return NULL;
    }
  entries = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_opml_entry_free);
  for (xmlNode *child = root->children; child; child = child->next)
    if (child->type == XML_ELEMENT_NODE && !g_ascii_strcasecmp ((const char *) child->name, "body"))
      opml_outlines (child->children, entries);
  xmlFreeDoc (doc);
  return entries;
}

/* text for an attribute: control characters (which XML 1.0 cannot carry) dropped, the rest escaped */
static char *
xml_attr_text (const char *text)
{
  g_autofree char *clean = g_utf8_make_valid (text ? text : "", -1);

  for (char *p = clean; *p; p++)
    if ((guchar) *p < 0x20)
      *p = ' ';
  return g_markup_escape_text (clean, -1);
}

/* RFC 822 in English, whatever the language */
static char *
rfc822 (gint64 when)
{
  static const char *const days[] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
  static const char *const months[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
                                        "Nov", "Dec" };
  g_autoptr (GDateTime) dt = g_date_time_new_from_unix_utc (when);

  if (!dt)
    return g_strdup ("");
  return g_strdup_printf ("%s, %02d %s %04d %02d:%02d:%02d +0000", days[g_date_time_get_day_of_week (dt) - 1],
                          g_date_time_get_day_of_month (dt), months[g_date_time_get_month (dt) - 1],
                          g_date_time_get_year (dt), g_date_time_get_hour (dt), g_date_time_get_minute (dt),
                          g_date_time_get_second (dt));
}

char *
pod_opml_write (GPtrArray *entries, gint64 now)
{
  GString *out = g_string_new ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<opml version=\"2.0\">\n  <head>\n"
                               "    <title>Podcasts</title>\n");
  g_autofree char *date = rfc822 (now);

  g_string_append_printf (out, "    <dateCreated>%s</dateCreated>\n  </head>\n  <body>\n", date);
  for (guint i = 0; entries && i < entries->len; i++)
    {
      PodOpmlEntry *entry = entries->pdata[i];
      g_autofree char *title = NULL, *url = NULL;

      if (!entry->url)
        continue;
      title = xml_attr_text (entry->title ? entry->title : entry->url);
      url = xml_attr_text (entry->url);
      g_string_append_printf (out, "    <outline type=\"rss\" text=\"%s\" title=\"%s\" xmlUrl=\"%s\"", title, title,
                              url);
      if (entry->html_url)
        {
          g_autofree char *html = xml_attr_text (entry->html_url);

          g_string_append_printf (out, " htmlUrl=\"%s\"", html);
        }
      g_string_append (out, "/>\n");
    }
  g_string_append (out, "  </body>\n</opml>\n");
  return g_string_free (out, FALSE);
}

/* ---- show notes ---- */

typedef struct {
  GString  *out;
  gboolean  markup;             /* Pango markup, or the text alone */
  gboolean  times;              /* times made links */
  int       link;               /* inside a link: no other made */
  int       pre;                /* inside <pre>: its spaces and lines kept */
  int       pending;            /* line breaks owed before the next text: 1 a line, 2 a paragraph */
  gboolean  space;              /* a space owed before the next text */
  gboolean  any;                /* text written already */
  int       list_depth;
} Notes;

static GRegex *
time_regex (void)
{
  static gsize once;
  static GRegex *regex;

  if (g_once_init_enter (&once))
    {
      /* "12:34", "1:02:03", "(01:02:03)": not part of a longer number or time, nor followed by a letter
       * ("10:30am") */
      regex = g_regex_new ("(?<![0-9:])([0-9]{1,2}):([0-9]{2})(?::([0-9]{2}))?(?![0-9:]|[[:alpha:]])", 0, 0, NULL);
      g_once_init_leave (&once, 1);
    }
  return regex;
}

static GRegex *
url_regex (void)
{
  static gsize once;
  static GRegex *regex;

  if (g_once_init_enter (&once))
    {
      regex = g_regex_new ("https?://[^\\s<>\"]+", G_REGEX_CASELESS, 0, NULL);
      g_once_init_leave (&once, 1);
    }
  return regex;
}

static void
put_escaped (Notes *notes, const char *text, gssize length)
{
  if (notes->markup)
    {
      g_autofree char *escaped = g_markup_escape_text (text, length);

      g_string_append (notes->out, escaped);
    }
  else
    g_string_append_len (notes->out, text, length);
}

/* owed breaks and spaces, before text */
static void
flush (Notes *notes)
{
  if (notes->any && notes->pending)
    {
      int have = 0;

      for (gssize i = (gssize) notes->out->len - 1; i >= 0 && notes->out->str[i] == '\n'; i--)
        have++;
      for (int i = have; i < notes->pending; i++)
        g_string_append_c (notes->out, '\n');
      notes->space = FALSE;
    }
  else if (notes->any && notes->space && notes->out->len && notes->out->str[notes->out->len - 1] != '\n'
           && notes->out->str[notes->out->len - 1] != ' ')
    g_string_append_c (notes->out, ' ');
  notes->pending = 0;
  notes->space = FALSE;
}

static void
put_link (Notes *notes, const char *href, const char *text, gssize length)
{
  if (notes->markup)
    {
      g_autofree char *escaped = g_markup_escape_text (href, -1);

      g_string_append_printf (notes->out, "<a href=\"%s\">", escaped);
      put_escaped (notes, text, length);
      g_string_append (notes->out, "</a>");
    }
  else
    g_string_append_len (notes->out, text, length);
}

/* a piece of text without times or addresses in it, or one where they stay as they are */
static void
put_plain (Notes *notes, const char *text, gsize length)
{
  if (notes->markup && notes->times && !notes->link)
    {
      g_autoptr (GMatchInfo) match = NULL;
      g_autofree char *piece = g_strndup (text, length);
      gsize done = 0;

      g_regex_match (time_regex (), piece, 0, &match);
      while (g_match_info_matches (match))
        {
          int start, end;
          g_autofree char *a = g_match_info_fetch (match, 1), *b = g_match_info_fetch (match, 2);
          g_autofree char *c = g_match_info_fetch (match, 3);
          gint64 h = 0, m, s;

          g_match_info_fetch_pos (match, 0, &start, &end);
          if (c && *c)
            {
              h = g_ascii_strtoll (a, NULL, 10);
              m = g_ascii_strtoll (b, NULL, 10);
              s = g_ascii_strtoll (c, NULL, 10);
            }
          else
            {
              m = g_ascii_strtoll (a, NULL, 10);
              s = g_ascii_strtoll (b, NULL, 10);
            }
          if (m < 60 && s < 60)
            {
              g_autofree char *href = g_strdup_printf (POD_SEEK_SCHEME "%" G_GINT64_FORMAT,
                                                      ((h * 60 + m) * 60 + s) * 1000);

              put_escaped (notes, piece + done, start - done);
              put_link (notes, href, piece + start, end - start);
              done = end;
            }
          g_match_info_next (match, NULL);
        }
      put_escaped (notes, piece + done, strlen (piece) - done);
    }
  else
    put_escaped (notes, text, length);
}

/* text: addresses written out made links (outside links), times too */
static void
put_text (Notes *notes, const char *text)
{
  g_autoptr (GMatchInfo) match = NULL;
  gsize done = 0, length = strlen (text);

  if (!notes->markup || notes->link)
    {
      put_plain (notes, text, length);
      return;
    }
  g_regex_match (url_regex (), text, 0, &match);
  while (g_match_info_matches (match))
    {
      int start, end;

      g_match_info_fetch_pos (match, 0, &start, &end);
      /* the sentence's full stop, a closing bracket or a comma after an address are not part of it */
      while (end > start && strchr (".,;:!?)]'", text[end - 1]))
        end--;
      if (end > start + 8)
        {
          g_autofree char *href = g_strndup (text + start, end - start);

          put_plain (notes, text + done, start - done);
          put_link (notes, href, text + start, end - start);
          done = end;
        }
      g_match_info_next (match, NULL);
    }
  put_plain (notes, text + done, length - done);
}

static void
notes_text (Notes *notes, const char *content)
{
  GString *collapsed;
  const char *p;

  if (notes->pre)
    {
      if (!*content)
        return;
      flush (notes);
      put_text (notes, content);
      notes->any = TRUE;
      return;
    }
  /* runs of whitespace are one space; at a line's start, none */
  collapsed = g_string_new (NULL);
  for (p = content; *p; p++)
    {
      if (g_ascii_isspace (*p))
        {
          if (!collapsed->len)
            notes->space = TRUE;
          else if (collapsed->str[collapsed->len - 1] != ' ')
            g_string_append_c (collapsed, ' ');
        }
      else
        g_string_append_c (collapsed, *p);
    }
  if (collapsed->len)
    {
      gboolean trailing = collapsed->str[collapsed->len - 1] == ' ';

      if (trailing)
        g_string_truncate (collapsed, collapsed->len - 1);
      flush (notes);
      put_text (notes, collapsed->str);
      notes->any = TRUE;
      notes->space = trailing;
    }
  g_string_free (collapsed, TRUE);
}

static void
notes_break (Notes *notes, int level)
{
  if (!notes->markup)
    level = MIN (level, 1);
  notes->pending = MAX (notes->pending, level);
}

static gboolean
name_is (xmlNode *node, const char *const *names)
{
  for (; *names; names++)
    if (!g_ascii_strcasecmp ((const char *) node->name, *names))
      return TRUE;
  return FALSE;
}

static void notes_nodes (Notes *notes, xmlNode *node);

static void
notes_inline (Notes *notes, xmlNode *node, const char *tag)
{
  if (notes->markup)
    {
      flush (notes);
      g_string_append_printf (notes->out, "<%s>", tag);
    }
  notes_nodes (notes, node->children);
  if (notes->markup)
    g_string_append_printf (notes->out, "</%s>", tag);
}

static void
notes_element (Notes *notes, xmlNode *node)
{
  static const char *const dropped[] = { "script", "style", "head", "title", "noscript", "iframe", "object", "embed",
                                         "svg", "template", "img", "video", "audio", "form", "button", "select",
                                         "input", "textarea", "canvas", "map", "math", NULL };
  static const char *const paragraphs[] = { "p", "div", "blockquote", "section", "article", "header", "footer",
                                            "table", "figure", "dl", "address", "aside", "nav", "main", NULL };
  static const char *const headings[] = { "h1", "h2", "h3", "h4", "h5", "h6", NULL };
  static const char *const bold[] = { "b", "strong", NULL };
  static const char *const italic[] = { "i", "em", "cite", "dfn", "var", NULL };
  static const char *const struck[] = { "s", "strike", "del", NULL };
  static const char *const mono[] = { "code", "tt", "kbd", "samp", NULL };
  static const char *const lines[] = { "tr", "dt", "dd", "figcaption", "caption", NULL };
  const char *name = (const char *) node->name;

  if (name_is (node, dropped))
    return;
  if (!g_ascii_strcasecmp (name, "br"))
    {
      /* a line ends at once, so that two breaks in a row leave a blank line; within a paragraph's break already
       * owed, nothing more */
      if (notes->any && !notes->pending)
        {
          if (notes->markup || notes->out->str[notes->out->len - 1] != '\n')
            g_string_append_c (notes->out, '\n');
          notes->space = FALSE;
        }
      return;
    }
  if (!g_ascii_strcasecmp (name, "hr"))
    {
      notes_break (notes, 2);
      return;
    }
  if (name_is (node, headings))
    {
      notes_break (notes, 2);
      notes_inline (notes, node, "b");
      notes_break (notes, 2);
      return;
    }
  if (name_is (node, paragraphs))
    {
      notes_break (notes, 2);
      notes_nodes (notes, node->children);
      notes_break (notes, 2);
      return;
    }
  if (!g_ascii_strcasecmp (name, "ul") || !g_ascii_strcasecmp (name, "ol"))
    {
      notes_break (notes, notes->list_depth ? 1 : 2);
      notes->list_depth++;
      notes_nodes (notes, node->children);
      notes->list_depth--;
      notes_break (notes, notes->list_depth ? 1 : 2);
      return;
    }
  if (!g_ascii_strcasecmp (name, "li"))
    {
      notes_break (notes, 1);
      flush (notes);
      if (notes->markup)
        {
          for (int i = 1; i < notes->list_depth; i++)
            g_string_append (notes->out, "    ");
          g_string_append (notes->out, "• ");
          notes->any = TRUE;
        }
      notes_nodes (notes, node->children);
      notes_break (notes, 1);
      return;
    }
  if (!g_ascii_strcasecmp (name, "pre"))
    {
      notes_break (notes, 2);
      notes->pre++;
      if (notes->markup)
        notes_inline (notes, node, "tt");
      else
        notes_nodes (notes, node->children);
      notes->pre--;
      notes_break (notes, 2);
      return;
    }
  if (name_is (node, lines))
    {
      notes_break (notes, 1);
      notes_nodes (notes, node->children);
      notes_break (notes, 1);
      return;
    }
  if (!g_ascii_strcasecmp (name, "td") || !g_ascii_strcasecmp (name, "th"))
    {
      notes->space = TRUE;
      notes_nodes (notes, node->children);
      notes->space = TRUE;
      return;
    }
  if (!g_ascii_strcasecmp (name, "a"))
    {
      xmlChar *raw = xmlGetProp (node, (const xmlChar *) "href");
      g_autofree char *href = raw ? g_strstrip (g_strdup ((const char *) raw)) : NULL;

      if (raw)
        xmlFree (raw);
      if (!notes->markup || notes->link || !href
          || (g_ascii_strncasecmp (href, "http://", 7) && g_ascii_strncasecmp (href, "https://", 8)
              && g_ascii_strncasecmp (href, "mailto:", 7)))
        {
          notes_nodes (notes, node->children);
          return;
        }
      {
        g_autofree char *escaped = g_markup_escape_text (href, -1);
        gsize mark;

        flush (notes);
        mark = notes->out->len;
        g_string_append_printf (notes->out, "<a href=\"%s\">", escaped);
        notes->link++;
        notes_nodes (notes, node->children);
        notes->link--;
        /* a link with no text (around a picture): the address is its text */
        if (notes->out->len == mark + strlen ("<a href=\"\">") + strlen (escaped))
          g_string_append (notes->out, escaped);
        g_string_append (notes->out, "</a>");
        notes->any = TRUE;
      }
      return;
    }
  if (name_is (node, bold))
    notes_inline (notes, node, "b");
  else if (name_is (node, italic))
    notes_inline (notes, node, "i");
  else if (!g_ascii_strcasecmp (name, "u") || !g_ascii_strcasecmp (name, "ins"))
    notes_inline (notes, node, "u");
  else if (name_is (node, struck))
    notes_inline (notes, node, "s");
  else if (name_is (node, mono))
    notes_inline (notes, node, "tt");
  else if (!g_ascii_strcasecmp (name, "sup"))
    notes_inline (notes, node, "sup");
  else if (!g_ascii_strcasecmp (name, "sub"))
    notes_inline (notes, node, "sub");
  else
    /* anything else (span, font, html, body, a tag the parser did not know): its content */
    notes_nodes (notes, node->children);
}

static void
notes_nodes (Notes *notes, xmlNode *node)
{
  for (; node; node = node->next)
    {
      if (node->type == XML_TEXT_NODE || node->type == XML_CDATA_SECTION_NODE)
        {
          if (node->content)
            notes_text (notes, (const char *) node->content);
        }
      else if (node->type == XML_ELEMENT_NODE)
        notes_element (notes, node);
    }
}

/* whether `text` has tags in it: "<p>", "</b>", "<br/>"; else it is text, its line breaks meant */
static gboolean
has_tags (const char *text)
{
  for (const char *p = strchr (text, '<'); p; p = strchr (p + 1, '<'))
    if ((g_ascii_isalpha (p[1]) || (p[1] == '/' && g_ascii_isalpha (p[2])) || p[1] == '!') && strchr (p, '>'))
      return TRUE;
  return FALSE;
}

/* text without tags: its line breaks kept (blank lines as paragraphs), its runs of spaces one, entities as they are */
static void
notes_plain (Notes *notes, const char *text)
{
  g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
  int blank = 0;

  for (int i = 0; lines[i]; i++)
    {
      g_strstrip (lines[i]);
      if (!*lines[i])
        {
          blank++;
          continue;
        }
      if (notes->any)
        notes_break (notes, blank ? 2 : 1);
      blank = 0;
      notes_text (notes, lines[i]);
    }
}

static char *
notes_run (const char *html, gboolean markup, gboolean times)
{
  Notes notes = { 0 };
  g_autofree char *valid = g_utf8_make_valid (html ? html : "", -1);
  char *result;
  gsize end;

  notes.out = g_string_new (NULL);
  notes.markup = markup;
  notes.times = times;
  /* carriage returns as line ends */
  g_strdelimit (valid, "\r", '\n');
  if (!has_tags (valid))
    {
      /* entities ("&amp;") in text without tags are still entities */
      if (strchr (valid, '&'))
        {
          g_autofree char *wrapped = g_strconcat ("<pre>", valid, "</pre>", NULL);
          htmlDocPtr doc = htmlReadMemory (wrapped, (int) strlen (wrapped), NULL, "UTF-8",
                                           HTML_PARSE_RECOVER | HTML_PARSE_NONET | HTML_PARSE_NOERROR
                                           | HTML_PARSE_NOWARNING);
          xmlChar *decoded = doc ? xmlNodeGetContent (xmlDocGetRootElement (doc)) : NULL;

          notes_plain (&notes, decoded ? (const char *) decoded : valid);
          if (decoded)
            xmlFree (decoded);
          if (doc)
            xmlFreeDoc (doc);
        }
      else
        notes_plain (&notes, valid);
    }
  else
    {
      htmlDocPtr doc = htmlReadMemory (valid, (int) strlen (valid), NULL, "UTF-8",
                                       HTML_PARSE_RECOVER | HTML_PARSE_NONET | HTML_PARSE_NOERROR
                                       | HTML_PARSE_NOWARNING);

      if (doc)
        {
          notes_nodes (&notes, doc->children);
          xmlFreeDoc (doc);
        }
    }
  /* no breaks or spaces left at the end */
  end = notes.out->len;
  while (end && (notes.out->str[end - 1] == '\n' || notes.out->str[end - 1] == ' '))
    end--;
  g_string_truncate (notes.out, end);
  result = g_string_free (notes.out, FALSE);
  return result;
}

char *
pod_html_to_markup (const char *html, gboolean times)
{
  return notes_run (html, TRUE, times);
}

char *
pod_html_to_text (const char *html)
{
  return notes_run (html, FALSE, FALSE);
}

/* ---- search ---- */

char *
pod_search_feed_key (const char *url)
{
  g_autofree char *normal = pod_normalize_feed_url (url);
  const char *s = normal ? normal : url, *rest = strstr (s, "://");
  char *key = g_ascii_strdown (rest ? rest + 3 : s, -1);
  gsize n = strlen (key);

  while (n > 0 && key[n - 1] == '/')
    key[--n] = '\0';
  return key;
}

/* a title compared: its letters and digits alone, case and accents aside ("The Daily" and "the daily!") */
static char *
title_key (const char *title)
{
  g_autofree char *folded = NULL, *normal = NULL;
  GString *key = g_string_new (NULL);

  if (!title)
    return g_string_free (key, FALSE);
  folded = g_utf8_casefold (title, -1);
  normal = g_utf8_normalize (folded, -1, G_NORMALIZE_ALL);
  for (const char *p = normal; p && *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (g_unichar_isalnum (c))
        g_string_append_unichar (key, c);
    }
  return g_string_free (key, FALSE);
}

GArray *
pod_search_merge (GPtrArray *const *lists, guint n)
{
  GArray *out = g_array_new (FALSE, FALSE, sizeof (PodSearchPick));
  g_autoptr (GHashTable) feeds = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GHashTable) titles = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  g_autoptr (GHashTable) ids = g_hash_table_new (g_str_hash, g_str_equal);

  /* the titles of the podcasts with a feed, each with the first list that has it */
  for (guint l = 0; l < n; l++)
    for (guint i = 0; lists[l] && i < lists[l]->len; i++)
      {
        PodSearchResult *r = lists[l]->pdata[i];
        char *title = r->feed_url ? title_key (r->title) : NULL;

        if (title && *title && !g_hash_table_contains (titles, title))
          g_hash_table_insert (titles, title, GUINT_TO_POINTER (l + 1));
        else
          g_free (title);
      }
  for (guint l = 0; l < n; l++)
    for (guint i = 0; lists[l] && i < lists[l]->len; i++)
      {
        PodSearchResult *r = lists[l]->pdata[i];
        g_autofree char *title = title_key (r->title);
        guint first = *title ? GPOINTER_TO_UINT (g_hash_table_lookup (titles, title)) : 0;
        PodSearchPick pick = { l, i };

        if (!r->feed_url)
          {
            /* Apple's alone: unless another directory has it with a feed */
            if (first || !r->itunes_id || g_hash_table_contains (ids, r->itunes_id))
              continue;
            g_hash_table_add (ids, r->itunes_id);
          }
        else
          {
            char *key = pod_search_feed_key (r->feed_url);

            /* the same feed listed twice; or the podcast an earlier directory lists, here an older listing of it */
            if (g_hash_table_contains (feeds, key) || (first && first - 1 < l))
              {
                g_free (key);
                continue;
              }
            g_hash_table_add (feeds, key);
          }
        g_array_append_val (out, pick);
      }
  return out;
}

GPtrArray *
pod_search_find (GPtrArray *const *lists, guint n, const char *title, const char *author)
{
  GPtrArray *out = g_ptr_array_new ();
  g_autofree char *want = title_key (title), *by = title_key (author);
  g_autoptr (GHashTable) feeds = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);

  if (!*want)
    return out;
  for (guint l = 0; l < n; l++)
    for (guint i = 0; lists[l] && i < lists[l]->len; i++)
      {
        PodSearchResult *r = lists[l]->pdata[i];
        g_autofree char *title_of = NULL, *key = NULL;

        if (!r->feed_url)
          continue;
        title_of = title_key (r->title);
        if (strcmp (title_of, want))
          continue;
        /* by someone else: another podcast of that title. The names are compared as words ("France Inter" is
         * "France Inter (podcast@radiofrance.com)"); a web address, as gpodder.net gives for no author, says nothing */
        if (*by && r->author && !strstr (r->author, "://"))
          {
            g_autofree char *theirs = title_key (r->author);

            if (*theirs && !strstr (theirs, by) && !strstr (by, theirs))
              continue;
          }
        key = pod_search_feed_key (r->feed_url);
        if (g_hash_table_contains (feeds, key))
          continue;
        g_hash_table_add (feeds, g_steal_pointer (&key));
        g_ptr_array_add (out, r);
      }
  return out;
}

void
pod_search_result_free (PodSearchResult *result)
{
  if (!result)
    return;
  g_free (result->title);
  g_free (result->author);
  g_free (result->feed_url);
  g_free (result->image);
  g_free (result->itunes_id);
  g_free (result);
}

static char *
escaped (const char *term, const char *allowed)
{
  g_autofree char *trimmed = g_strstrip (g_strdup (term ? term : ""));

  return g_uri_escape_string (trimmed, allowed, FALSE);
}

char *
pod_search_itunes_url (const char *term)
{
  g_autofree char *q = escaped (term, NULL);

  return g_strconcat ("https://itunes.apple.com/search?media=podcast&term=", q, NULL);
}

char *
pod_search_itunes_lookup_url (const char *ids)
{
  g_autofree char *q = escaped (ids, ",");

  return g_strconcat ("https://itunes.apple.com/lookup?id=", q, NULL);
}

char *
pod_search_itunes_top_url (const char *country, guint limit)
{
  char cc[3] = "us";

  if (country && g_ascii_isalpha (country[0]) && g_ascii_isalpha (country[1]) && !country[2])
    {
      cc[0] = g_ascii_tolower (country[0]);
      cc[1] = g_ascii_tolower (country[1]);
    }
  limit = CLAMP (limit, 1, 200);
  return g_strdup_printf ("https://itunes.apple.com/%s/rss/toppodcasts/limit=%u/explicit=true/json", cc, limit);
}

char *
pod_search_fyyd_url (const char *term)
{
  g_autofree char *q = escaped (term, NULL);

  return g_strconcat ("https://api.fyyd.de/0.2/search/podcast?title=", q, "&count=50", NULL);
}

char *
pod_search_gpodder_url (const char *term)
{
  g_autofree char *q = escaped (term, NULL);

  return g_strconcat ("https://gpodder.net/search.json?q=", q, NULL);
}

static JsonNode *
load_json (JsonParser *parser, const char *json, gssize length, GError **error)
{
  JsonNode *root;

  if (!json_parser_load_from_data (parser, json ? json : "", json ? length : 0, error))
    return NULL;
  root = json_parser_get_root (parser);
  /* an empty answer reads as JSON with nothing in it */
  if (!root)
    g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED, "An empty answer");
  return root;
}

static GPtrArray *
results_new (void)
{
  return g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
}

static void
wrong_answer (GError **error, const char *service)
{
  g_set_error (error, POD_FEED_ERROR, POD_FEED_ERROR_NOT_FEED, "Not an answer from %s", service);
}

GPtrArray *
pod_search_parse_itunes (const char *json, gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = load_json (parser, json, length, error);
  JsonObject *object = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  JsonNode *list = object ? json_object_get_member (object, "results") : NULL;
  JsonArray *array;
  GPtrArray *results;

  if (!root)
    return NULL;
  if (!list || !JSON_NODE_HOLDS_ARRAY (list))
    {
      wrong_answer (error, "iTunes");
      return NULL;
    }
  array = json_node_get_array (list);
  results = results_new ();
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *node = json_array_get_element (array, i);
      JsonObject *entry = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
      PodSearchResult *result;
      char *feed = member_text (entry, "feedUrl");
      char *id = member_text (entry, "collectionId");

      /* one without a feed is Apple's alone: kept by its id, for the app to say so */
      if (!feed && !id)
        continue;
      result = g_new0 (PodSearchResult, 1);
      result->feed_url = feed;
      result->itunes_id = id;
      result->title = member_text (entry, "collectionName");
      if (!result->title)
        result->title = member_text (entry, "trackName");
      result->author = member_text (entry, "artistName");
      result->image = member_text (entry, "artworkUrl600");
      if (!result->image)
        result->image = member_text (entry, "artworkUrl100");
      if (!result->image)
        result->image = member_text (entry, "artworkUrl60");
      g_ptr_array_add (results, result);
    }
  return results;
}

/* {"label": "..."}'s label */
static char *
label_of (JsonObject *object, const char *name)
{
  JsonNode *node = object ? json_object_get_member (object, name) : NULL;

  if (!node || !JSON_NODE_HOLDS_OBJECT (node))
    return NULL;
  return member_text (json_node_get_object (node), "label");
}

static PodSearchResult *
top_entry (JsonObject *entry)
{
  JsonNode *id = entry ? json_object_get_member (entry, "id") : NULL;
  JsonNode *images = entry ? json_object_get_member (entry, "im:image") : NULL;
  JsonObject *attributes = NULL;
  PodSearchResult *result;
  char *itunes_id;

  if (id && JSON_NODE_HOLDS_OBJECT (id))
    {
      JsonNode *a = json_object_get_member (json_node_get_object (id), "attributes");

      if (a && JSON_NODE_HOLDS_OBJECT (a))
        attributes = json_node_get_object (a);
    }
  itunes_id = member_text (attributes, "im:id");
  if (!itunes_id)
    return NULL;
  result = g_new0 (PodSearchResult, 1);
  result->itunes_id = itunes_id;
  result->title = label_of (entry, "im:name");
  result->author = label_of (entry, "im:artist");
  /* the largest picture is the last */
  if (images && JSON_NODE_HOLDS_ARRAY (images))
    {
      JsonArray *array = json_node_get_array (images);
      guint n = json_array_get_length (array);

      if (n)
        {
          JsonNode *last = json_array_get_element (array, n - 1);

          if (JSON_NODE_HOLDS_OBJECT (last))
            result->image = member_text (json_node_get_object (last), "label");
        }
    }
  return result;
}

GPtrArray *
pod_search_parse_itunes_top (const char *json, gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = load_json (parser, json, length, error);
  JsonObject *object = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  JsonNode *feed = object ? json_object_get_member (object, "feed") : NULL;
  JsonNode *entries;
  GPtrArray *results;

  if (!root)
    return NULL;
  if (!feed || !JSON_NODE_HOLDS_OBJECT (feed))
    {
      wrong_answer (error, "iTunes");
      return NULL;
    }
  results = results_new ();
  entries = json_object_get_member (json_node_get_object (feed), "entry");
  /* one entry alone comes as an object, not in an array */
  if (entries && JSON_NODE_HOLDS_OBJECT (entries))
    {
      PodSearchResult *result = top_entry (json_node_get_object (entries));

      if (result)
        g_ptr_array_add (results, result);
    }
  else if (entries && JSON_NODE_HOLDS_ARRAY (entries))
    {
      JsonArray *array = json_node_get_array (entries);

      for (guint i = 0; i < json_array_get_length (array); i++)
        {
          JsonNode *node = json_array_get_element (array, i);
          PodSearchResult *result = JSON_NODE_HOLDS_OBJECT (node) ? top_entry (json_node_get_object (node)) : NULL;

          if (result)
            g_ptr_array_add (results, result);
        }
    }
  return results;
}

GPtrArray *
pod_search_parse_fyyd (const char *json, gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = load_json (parser, json, length, error);
  JsonObject *object = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  JsonNode *data = object ? json_object_get_member (object, "data") : NULL;
  JsonArray *array;
  GPtrArray *results;

  if (!root)
    return NULL;
  if (!data || !JSON_NODE_HOLDS_ARRAY (data))
    {
      wrong_answer (error, "fyyd");
      return NULL;
    }
  array = json_node_get_array (data);
  results = results_new ();
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *node = json_array_get_element (array, i);
      JsonObject *entry = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
      char *feed = member_text (entry, "xmlURL");
      PodSearchResult *result;

      if (!feed)
        continue;
      result = g_new0 (PodSearchResult, 1);
      result->feed_url = feed;
      result->title = member_text (entry, "title");
      result->author = member_text (entry, "author");
      result->image = member_text (entry, "imgURL");
      g_ptr_array_add (results, result);
    }
  return results;
}

GPtrArray *
pod_search_parse_gpodder (const char *json, gssize length, GError **error)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root = load_json (parser, json, length, error);
  JsonArray *array;
  GPtrArray *results;

  if (!root)
    return NULL;
  if (!JSON_NODE_HOLDS_ARRAY (root))
    {
      wrong_answer (error, "gpodder.net");
      return NULL;
    }
  array = json_node_get_array (root);
  results = results_new ();
  for (guint i = 0; i < json_array_get_length (array); i++)
    {
      JsonNode *node = json_array_get_element (array, i);
      JsonObject *entry = JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
      char *feed = member_text (entry, "url");
      PodSearchResult *result;

      if (!feed)
        continue;
      result = g_new0 (PodSearchResult, 1);
      result->feed_url = feed;
      result->title = member_text (entry, "title");
      result->author = member_text (entry, "author");
      if (!result->author)
        result->author = member_text (entry, "website");
      result->image = member_text (entry, "logo_url");
      if (!result->image)
        result->image = member_text (entry, "scaled_logo_url");
      g_ptr_array_add (results, result);
    }
  return results;
}

/* ---- an address typed in ---- */

char *
pod_normalize_feed_url (const char *url)
{
  static const char *const podcast_schemes[] = { "feed://", "itpc://", "pcast://", "podcast://", NULL };
  g_autofree char *s = NULL;
  g_autoptr (GUri) uri = NULL;
  char *result = NULL;
  const char *sep;

  if (!url)
    return NULL;
  s = g_strstrip (g_strdup (url));
  if (!*s)
    return NULL;
  for (const char *p = s; *p; p++)
    if (g_ascii_isspace (*p))
      return NULL;
  /* feed:https://…, feed:http://… */
  if (!g_ascii_strncasecmp (s, "feed:", 5) && (!g_ascii_strncasecmp (s + 5, "http://", 7)
                                               || !g_ascii_strncasecmp (s + 5, "https://", 8)))
    result = g_strdup (s + 5);
  for (int i = 0; !result && podcast_schemes[i]; i++)
    if (!g_ascii_strncasecmp (s, podcast_schemes[i], strlen (podcast_schemes[i])))
      result = g_strconcat ("https://", s + strlen (podcast_schemes[i]), NULL);
  if (!result)
    {
      sep = strstr (s, "://");
      if (sep)
        {
          /* a scheme: http and https only */
          if (sep - s == 4 && !g_ascii_strncasecmp (s, "http", 4))
            result = g_strconcat ("http", sep, NULL);
          else if (sep - s == 5 && !g_ascii_strncasecmp (s, "https", 5))
            result = g_strconcat ("https", sep, NULL);
          else
            return NULL;
        }
      else
        {
          /* "mailto:…", "javascript:…": a scheme without slashes is not an address of a feed; "host:8080/x" is */
          const char *colon = strchr (s, ':');

          if (colon)
            {
              gboolean port = TRUE;

              for (const char *p = colon + 1; *p && *p != '/' && *p != '?' && *p != '#'; p++)
                if (!g_ascii_isdigit (*p))
                  port = FALSE;
              if (!port || colon[1] == '\0' || colon[1] == '/')
                return NULL;
            }
          result = g_strconcat ("https://", s, NULL);
        }
    }
  uri = g_uri_parse (result, G_URI_FLAGS_NONE, NULL);
  if (!uri || !g_uri_get_host (uri) || !*g_uri_get_host (uri))
    {
      g_free (result);
      return NULL;
    }
  return result;
}
