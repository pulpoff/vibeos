/* Chapters: Podcasting 2.0's JSON chapters (one kept out of the contents, a start written as text, one without a
 * start), and ID3v2 CHAP frames in tags built here byte by byte: ID3v2.3 with an extended header and the whole tag
 * unsynchronised, titles in Latin-1 and UTF-16, a link in WXXX; ID3v2.4 with synchsafe sizes, an extended header,
 * frames unsynchronised, a UTF-8 title, a picture inside a chapter and padding; read from a file too; and tags that
 * are not there, of another version, or cut short. */
#include <glib/gstdio.h>
#include <string.h>

#include "pod-parse.h"

static void
test_json (void)
{
  g_autofree char *path = g_build_filename (g_getenv ("POD_TEST_DATA"), "chapters.json", NULL);
  g_autofree char *data = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) chapters = NULL;
  PodChapter *c;
  gsize length;

  g_assert_true (g_file_get_contents (path, &data, &length, NULL));
  chapters = pod_chapters_parse_json (data, length, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (chapters->len, ==, 3);
  c = chapters->pdata[0];
  g_assert_cmpint (c->start_ms, ==, 0);
  g_assert_cmpstr (c->title, ==, "Intro");
  g_assert_null (c->url);
  c = chapters->pdata[1];
  g_assert_cmpint (c->start_ms, ==, 125500);
  g_assert_cmpstr (c->title, ==, "Second");
  g_assert_cmpstr (c->url, ==, "https://example.com/two");
  g_assert_cmpstr (c->image, ==, "https://example.com/two.jpg");
  c = chapters->pdata[2];
  g_assert_cmpint (c->start_ms, ==, 300000);
  g_assert_cmpstr (c->title, ==, "Written as text");
}

static void
test_json_errors (void)
{
  GError *error = NULL;
  g_autoptr (GPtrArray) empty = NULL;

  g_assert_null (pod_chapters_parse_json ("{\"version\": \"1.2.0\"}", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_chapters_parse_json ("[1, 2]", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  g_assert_null (pod_chapters_parse_json ("not json at all", -1, &error));
  g_assert_nonnull (error);
  g_clear_error (&error);
  empty = pod_chapters_parse_json ("{\"chapters\": []}", -1, &error);
  g_assert_no_error (error);
  g_assert_cmpuint (empty->len, ==, 0);
}

/* ---- tags built byte by byte ---- */

static void
put_be32 (GByteArray *a, guint32 v)
{
  guint8 b[4] = { v >> 24, v >> 16, v >> 8, v };

  g_byte_array_append (a, b, 4);
}

static void
put_synchsafe (GByteArray *a, guint32 v)
{
  guint8 b[4] = { (v >> 21) & 0x7F, (v >> 14) & 0x7F, (v >> 7) & 0x7F, v & 0x7F };

  g_byte_array_append (a, b, 4);
}

static void
put_bytes (GByteArray *a, const void *data, gsize length)
{
  g_byte_array_append (a, data, length);
}

/* the unsynchronisation scheme: a zero after every 0xFF */
static GByteArray *
unsync (const guint8 *data, gsize length)
{
  GByteArray *out = g_byte_array_new ();
  static const guint8 zero = 0;

  for (gsize i = 0; i < length; i++)
    {
      g_byte_array_append (out, &data[i], 1);
      if (data[i] == 0xFF)
        g_byte_array_append (out, &zero, 1);
    }
  return out;
}

/* a frame: its id, size (synchsafe in 2.4), flags and body; `unsynced` unsynchronises the body (2.4) */
static void
put_frame (GByteArray *a, int version, const char *id, GByteArray *body, gboolean unsynced)
{
  g_autoptr (GByteArray) data = unsynced ? unsync (body->data, body->len) : g_byte_array_ref (body);
  guint8 flags[2] = { 0, unsynced ? 0x02 : 0 };

  put_bytes (a, id, 4);
  if (version == 4)
    put_synchsafe (a, data->len);
  else
    put_be32 (a, data->len);
  put_bytes (a, flags, 2);
  put_bytes (a, data->data, data->len);
}

/* a text frame: the encoding byte, then the text as given */
static GByteArray *
text_body (guint8 encoding, const void *text, gsize length)
{
  GByteArray *body = g_byte_array_new ();

  put_bytes (body, &encoding, 1);
  put_bytes (body, text, length);
  return body;
}

/* a CHAP frame's body: its element id, start and end, the offsets unused, then its frames */
static GByteArray *
chap_body (const char *element, guint32 start, guint32 end, GByteArray *frames)
{
  GByteArray *body = g_byte_array_new ();

  put_bytes (body, element, strlen (element) + 1);
  put_be32 (body, start);
  put_be32 (body, end);
  put_be32 (body, 0xFFFFFFFF);
  put_be32 (body, 0xFFFFFFFF);
  put_bytes (body, frames->data, frames->len);
  return body;
}

/* ID3v2.3: an extended header, a TXXX first, two chapters (a Latin-1 title with a link, a UTF-16 one), the whole
 * tag unsynchronised */
static GByteArray *
make_v23 (void)
{
  g_autoptr (GByteArray) frames = g_byte_array_new ();
  g_autoptr (GByteArray) sub1 = g_byte_array_new (), sub2 = g_byte_array_new ();
  g_autoptr (GByteArray) t1 = NULL, t2 = NULL, w = g_byte_array_new (), txxx = NULL;
  g_autoptr (GByteArray) c1 = NULL, c2 = NULL, body = NULL;
  GByteArray *tag = g_byte_array_new ();
  static const guint8 utf16[] = { 0xFF, 0xFE, 'I', 0, 'n', 0, 't', 0, 'r', 0, 'o', 0, ' ', 0, 0x03, 0x26, 0, 0 };
  static const guint8 wxxx[] = { 0, 'l', 'i', 'n', 'k', 0, 'h', 't', 't', 'p', 's', ':', '/', '/', 'e', 'x', 'a',
                                 'm', 'p', 'l', 'e', '.', 'c', 'o', 'm', '/', 'z', 'w', 'e', 'i' };
  static const guint8 ext[] = { 0, 0, 0, 6, 0, 0, 0, 0, 0, 0 };
  static const guint8 header[] = { 'I', 'D', '3', 3, 0, 0x80 | 0x40 };

  txxx = text_body (0, "note\0value", 10);
  put_frame (frames, 3, "TXXX", txxx, FALSE);
  t2 = text_body (0, "Zwei\xe4\xff", 6);
  put_frame (sub2, 3, "TIT2", t2, FALSE);
  put_bytes (w, wxxx, sizeof wxxx);
  put_frame (sub2, 3, "WXXX", w, FALSE);
  c2 = chap_body ("ch2", 90000, 120000, sub2);
  put_frame (frames, 3, "CHAP", c2, FALSE);
  t1 = text_body (1, utf16, sizeof utf16);
  put_frame (sub1, 3, "TIT2", t1, FALSE);
  c1 = chap_body ("ch1", 0, 90000, sub1);
  put_frame (frames, 3, "CHAP", c1, FALSE);

  body = g_byte_array_new ();
  put_bytes (body, ext, sizeof ext);
  put_bytes (body, frames->data, frames->len);
  {
    g_autoptr (GByteArray) synced = unsync (body->data, body->len);

    put_bytes (tag, header, sizeof header);
    put_synchsafe (tag, synced->len);
    put_bytes (tag, synced->data, synced->len);
  }
  return tag;
}

/* ID3v2.4: an extended header, a chapter whose start has 0xFF in it with its frame unsynchronised, a UTF-8 title,
 * a picture among its frames, a second chapter, then padding */
static GByteArray *
make_v24 (void)
{
  g_autoptr (GByteArray) frames = g_byte_array_new ();
  g_autoptr (GByteArray) sub1 = g_byte_array_new (), sub2 = g_byte_array_new ();
  g_autoptr (GByteArray) t1 = NULL, t2 = NULL, apic = g_byte_array_new (), c1 = NULL, c2 = NULL;
  GByteArray *tag = g_byte_array_new ();
  static const guint8 picture[] = { 0, 'i', 'm', 'a', 'g', 'e', '/', 'p', 'n', 'g', 0, 3, 0, 0x89, 'P', 'N', 'G',
                                    0xFF, 0xE0, 0xFF, 0x00 };
  static const guint8 ext[] = { 0, 0, 0, 6, 1, 0 };
  static const guint8 header[] = { 'I', 'D', '3', 4, 0, 0x40 };
  static const guint8 padding[64] = { 0 };

  put_bytes (apic, picture, sizeof picture);
  put_frame (sub1, 4, "APIC", apic, FALSE);
  t1 = text_body (3, "Ünsync", strlen ("Ünsync"));
  put_frame (sub1, 4, "TIT2", t1, FALSE);
  c1 = chap_body ("a", 0x0001FFE0, 0x0002FFFF, sub1);
  put_frame (frames, 4, "CHAP", c1, TRUE);
  t2 = text_body (3, "Start\0", 6);
  put_frame (sub2, 4, "TIT2", t2, FALSE);
  c2 = chap_body ("b", 0, 0x0001FFE0, sub2);
  put_frame (frames, 4, "CHAP", c2, FALSE);

  put_bytes (tag, header, sizeof header);
  put_synchsafe (tag, sizeof ext + frames->len + sizeof padding);
  put_bytes (tag, ext, sizeof ext);
  put_bytes (tag, frames->data, frames->len);
  put_bytes (tag, padding, sizeof padding);
  return tag;
}

static void
check_v23 (GPtrArray *chapters)
{
  PodChapter *c;

  g_assert_nonnull (chapters);
  g_assert_cmpuint (chapters->len, ==, 2);
  c = chapters->pdata[0];
  g_assert_cmpint (c->start_ms, ==, 0);
  g_assert_cmpstr (c->title, ==, "Intro ☃");
  g_assert_null (c->url);
  c = chapters->pdata[1];
  g_assert_cmpint (c->start_ms, ==, 90000);
  g_assert_cmpstr (c->title, ==, "Zweiäÿ");
  g_assert_cmpstr (c->url, ==, "https://example.com/zwei");
}

static void
test_id3_v23 (void)
{
  g_autoptr (GByteArray) tag = make_v23 ();
  g_autoptr (GPtrArray) chapters = pod_chapters_parse_id3 (tag->data, tag->len);

  check_v23 (chapters);
}

static void
test_id3_v24 (void)
{
  g_autoptr (GByteArray) tag = make_v24 ();
  g_autoptr (GPtrArray) chapters = pod_chapters_parse_id3 (tag->data, tag->len);
  PodChapter *c;

  g_assert_nonnull (chapters);
  g_assert_cmpuint (chapters->len, ==, 2);
  c = chapters->pdata[0];
  g_assert_cmpint (c->start_ms, ==, 0);
  g_assert_cmpstr (c->title, ==, "Start");
  c = chapters->pdata[1];
  g_assert_cmpint (c->start_ms, ==, 0x0001FFE0);
  g_assert_cmpstr (c->title, ==, "Ünsync");
}

/* a frame whose size is a plain number, not synchsafe */
static void
put_plain_frame (GByteArray *a, const char *id, GByteArray *body)
{
  static const guint8 no_flags[2] = { 0 };

  put_bytes (a, id, 4);
  put_be32 (a, body->len);
  put_bytes (a, no_flags, 2);
  put_bytes (a, body->data, body->len);
}

/* ID3v2.4 as some writers make it, the frames' sizes plain numbers rather than synchsafe */
static void
test_id3_plain_sizes (void)
{
  g_autoptr (GByteArray) sub1 = g_byte_array_new (), sub2 = g_byte_array_new (), picture = g_byte_array_new ();
  g_autoptr (GByteArray) frames = g_byte_array_new (), tag = g_byte_array_new ();
  g_autoptr (GByteArray) title1 = text_body (3, "Plain", 5), title2 = text_body (3, "After", 5);
  g_autoptr (GByteArray) chap1 = NULL, chap2 = NULL;
  g_autoptr (GPtrArray) chapters = NULL;
  static const guint8 header[] = { 'I', 'D', '3', 4, 0, 0 };
  guint8 bytes[200];

  /* a picture of 200 bytes (0xC8, which read as synchsafe is 72), in a chapter of 244 (0xF4, as synchsafe 116) */
  memset (bytes, 0xAB, sizeof bytes);
  put_bytes (picture, bytes, sizeof bytes);
  put_plain_frame (sub1, "TIT2", title1);
  put_plain_frame (sub1, "APIC", picture);
  chap1 = chap_body ("p", 5000, 9000, sub1);
  put_plain_frame (frames, "CHAP", chap1);
  put_plain_frame (sub2, "TIT2", title2);
  chap2 = chap_body ("q", 9000, 12000, sub2);
  put_plain_frame (frames, "CHAP", chap2);
  put_bytes (tag, header, sizeof header);
  put_synchsafe (tag, frames->len);
  put_bytes (tag, frames->data, frames->len);

  chapters = pod_chapters_parse_id3 (tag->data, tag->len);
  g_assert_nonnull (chapters);
  g_assert_cmpuint (chapters->len, ==, 2);
  g_assert_cmpint (((PodChapter *) chapters->pdata[0])->start_ms, ==, 5000);
  g_assert_cmpstr (((PodChapter *) chapters->pdata[0])->title, ==, "Plain");
  g_assert_cmpint (((PodChapter *) chapters->pdata[1])->start_ms, ==, 9000);
  g_assert_cmpstr (((PodChapter *) chapters->pdata[1])->title, ==, "After");
}

static void
test_id3_file (void)
{
  g_autoptr (GByteArray) tag = make_v23 ();
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) chapters = NULL;
  g_autofree char *path = NULL;
  static const guint8 audio[] = { 0xFF, 0xFB, 0x90, 0x64, 0, 0, 0, 0 };
  int fd = g_file_open_tmp ("pod-chapters-XXXXXX.mp3", &path, &error);
  FILE *file;

  g_assert_no_error (error);
  file = fdopen (fd, "wb");
  fwrite (tag->data, 1, tag->len, file);
  fwrite (audio, 1, sizeof audio, file);
  fclose (file);
  chapters = pod_chapters_read_file (path);
  check_v23 (chapters);
  g_unlink (path);
  g_assert_null (pod_chapters_read_file (path));
}

static void
test_id3_none (void)
{
  static const guint8 mp3[] = { 0xFF, 0xFB, 0x90, 0x64, 0, 0, 0, 0, 0, 0, 0, 0 };
  static const guint8 v22[] = { 'I', 'D', '3', 2, 0, 0, 0, 0, 0, 10, 'T', 'T', '2', 0, 0, 2, 0, 'x', 0, 0 };
  static const guint8 no_chapters[] = { 'I', 'D', '3', 3, 0, 0, 0, 0, 0, 12, 'T', 'I', 'T', '2', 0, 0, 0, 2, 0, 0,
                                        0, 'x' };
  g_autoptr (GByteArray) tag = make_v24 ();

  g_assert_null (pod_chapters_parse_id3 (mp3, sizeof mp3));
  g_assert_null (pod_chapters_parse_id3 (v22, sizeof v22));
  g_assert_null (pod_chapters_parse_id3 (no_chapters, sizeof no_chapters));
  g_assert_null (pod_chapters_parse_id3 (NULL, 0));
  /* cut short anywhere: never more than it has, never a crash */
  for (guint cut = 0; cut < tag->len; cut++)
    {
      GPtrArray *chapters = pod_chapters_parse_id3 (tag->data, cut);

      if (chapters)
        {
          g_assert_cmpuint (chapters->len, <=, 2);
          g_ptr_array_unref (chapters);
        }
    }
  /* a frame claiming more than the tag holds */
  tag->data[10 + 6 + 4] = 0x7F;
  {
    GPtrArray *chapters = pod_chapters_parse_id3 (tag->data, tag->len);

    if (chapters)
      g_ptr_array_unref (chapters);
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/chapters/json", test_json);
  g_test_add_func ("/chapters/json-errors", test_json_errors);
  g_test_add_func ("/chapters/id3-v2.3", test_id3_v23);
  g_test_add_func ("/chapters/id3-v2.4", test_id3_v24);
  g_test_add_func ("/chapters/id3-plain-sizes", test_id3_plain_sizes);
  g_test_add_func ("/chapters/id3-file", test_id3_file);
  g_test_add_func ("/chapters/id3-none", test_id3_none);
  return g_test_run ();
}
