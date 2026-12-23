/* pdf-mobi: see pdf-mobi.h. The layout of the records: the MobileRead wiki's "MOBI", "PalmDOC" and "KF8" pages. */
#include "pdf-mobi.h"

#include <gio/gio.h>
#include <string.h>

#define NONE            0xffffffffu
#define TEXT_MAX        (256u * 1024 * 1024)    /* a book's text, uncompressed, at most */
#define RECORD_OUT_MAX  (64 * 1024)             /* one text record uncompressed (4096 bytes, as a rule) */
#define HUFF_DEPTH      32
#define TAGS            64

G_DEFINE_QUARK (pdf-mobi-error-quark, pdf_mobi_error)

/* ---- reading numbers ---------------------------------------------------------------------------------------- */

static guint32
be32 (const guint8 *p, gsize length, gsize at)
{
  if (at + 4 > length || at + 4 < at)
    return NONE;
  return (guint32) p[at] << 24 | (guint32) p[at + 1] << 16 | (guint32) p[at + 2] << 8 | p[at + 3];
}

static guint32
be16 (const guint8 *p, gsize length, gsize at)
{
  if (at + 2 > length || at + 2 < at)
    return NONE;
  return (guint32) p[at] << 8 | p[at + 1];
}

/* a number of 7 bits a byte, the last byte marked by its top bit (at most 4 bytes); `*at` moves past it */
static guint32
varlen (const guint8 *p, gsize length, gsize *at)
{
  guint32 value = 0;

  for (int i = 0; i < 4 && *at < length; i++)
    {
      guint8 b = p[(*at)++];

      value = value << 7 | (b & 0x7f);
      if (b & 0x80)
        break;
    }
  return value;
}

/* ---- the database: its records ------------------------------------------------------------------------------ */

typedef struct {
  const guint8 *data;
  gsize length;
  guint n;
  guint32 *starts;               /* n + 1: each record's start, the last the file's end */
} Pdb;

static gboolean
pdb_open (Pdb *pdb, const guint8 *data, gsize length)
{
  guint n = be16 (data, length, 76);

  if (n == NONE || n == 0 || 78 + (gsize) n * 8 > length)
    return FALSE;
  pdb->data = data;
  pdb->length = length;
  pdb->n = n;
  pdb->starts = g_new (guint32, n + 1);
  for (guint i = 0; i < n; i++)
    pdb->starts[i] = be32 (data, length, 78 + (gsize) i * 8);
  pdb->starts[n] = (guint32) MIN (length, G_MAXUINT32);
  /* records go forward, inside the file: one that does not is empty */
  for (guint i = 0; i < n; i++)
    if (pdb->starts[i] > length)
      pdb->starts[i] = pdb->starts[n];
  return TRUE;
}

static const guint8 *
pdb_record (Pdb *pdb, guint index, gsize *length)
{
  guint32 start, end;

  *length = 0;
  if (index >= pdb->n)
    return NULL;
  start = pdb->starts[index];
  end = pdb->starts[index + 1];
  if (end < start || end > pdb->length)
    return NULL;
  *length = end - start;
  return pdb->data + start;
}

/* ---- the headers ------------------------------------------------------------------------------------------------- */

typedef struct {
  guint compression, n_text, encryption;
  guint32 encoding, version, extra_flags;
  guint32 resource_start, huff, n_huff, ncx;
  guint32 fdst, frag, skel;
  char *title;
  char *language;
  GPtrArray *authors;
  guint32 cover, thumbnail, boundary;
} Header;

static void
header_clear (Header *h)
{
  g_free (h->title);
  g_free (h->language);
  g_clear_pointer (&h->authors, g_ptr_array_unref);
}

/* the language of a MOBI header's locale (the MobileRead wiki's list, the main language of each) */
static const char *
locale_language (guint id)
{
  static const struct { guint id; const char *code; } languages[] = {
    { 1, "ar" }, { 2, "bg" }, { 3, "ca" }, { 4, "zh" }, { 5, "cs" }, { 6, "da" }, { 7, "de" }, { 8, "el" },
    { 9, "en" }, { 10, "es" }, { 11, "fi" }, { 12, "fr" }, { 13, "he" }, { 14, "hu" }, { 15, "is" }, { 16, "it" },
    { 17, "ja" }, { 18, "ko" }, { 19, "nl" }, { 20, "no" }, { 21, "pl" }, { 22, "pt" }, { 24, "ro" }, { 25, "ru" },
    { 26, "hr" }, { 27, "sk" }, { 28, "sq" }, { 29, "sv" }, { 30, "th" }, { 31, "tr" }, { 32, "ur" }, { 33, "id" },
    { 34, "uk" }, { 35, "be" }, { 36, "sl" }, { 37, "et" }, { 38, "lv" }, { 39, "lt" }, { 41, "fa" }, { 42, "vi" },
    { 43, "hy" }, { 44, "az" }, { 45, "eu" }, { 47, "mk" }, { 54, "af" }, { 55, "ka" }, { 57, "hi" }, { 62, "ms" },
    { 63, "kk" }, { 65, "sw" }, { 69, "bn" }, { 73, "ta" }, { 82, "cy" }, { 83, "gl" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (languages); i++)
    if (languages[i].id == id)
      return languages[i].code;
  return NULL;
}

/* text of the book's encoding, as UTF-8 */
static char *
decode (const guint8 *p, gsize n, guint32 encoding)
{
  if (encoding == 65001)
    return g_utf8_make_valid ((const char *) p, n);
  {
    g_autofree char *latin = g_convert ((const char *) p, n, "UTF-8", "WINDOWS-1252", NULL, NULL, NULL);

    return latin ? g_steal_pointer (&latin) : g_utf8_make_valid ((const char *) p, n);
  }
}

static gboolean
read_header (const guint8 *r, gsize n, Header *h)
{
  guint32 length;

  memset (h, 0, sizeof *h);
  h->authors = g_ptr_array_new_with_free_func (g_free);
  h->cover = h->thumbnail = h->boundary = NONE;
  h->compression = be16 (r, n, 0);
  h->n_text = be16 (r, n, 8);
  h->encryption = be16 (r, n, 12);
  if (h->compression == NONE || h->n_text == NONE)
    return FALSE;
  if (n < 20 || memcmp (r + 16, "MOBI", 4) != 0)
    {
      /* PalmDOC: text and nothing else */
      h->encoding = 1252;
      h->resource_start = h->huff = h->ncx = h->fdst = h->frag = h->skel = NONE;
      return TRUE;
    }
  length = be32 (r, n, 20);
  if (length == NONE)
    return FALSE;
  /* the fields past the header's own length are not there */
#define FIELD(at) ((at) + 4 <= 16 + (gsize) length ? be32 (r, n, at) : NONE)
  h->encoding = FIELD (28);
  h->version = FIELD (36);
  h->resource_start = FIELD (108);
  h->huff = FIELD (112);
  h->n_huff = FIELD (116);
  h->fdst = h->version != NONE && h->version >= 8 ? FIELD (192) : NONE;
  h->ncx = FIELD (244);
  h->frag = h->version != NONE && h->version >= 8 ? FIELD (248) : NONE;
  h->skel = h->version != NONE && h->version >= 8 ? FIELD (252) : NONE;
  h->extra_flags = 16 + (gsize) length >= 244 ? be16 (r, n, 242) : 0;
  if (h->extra_flags == NONE)
    h->extra_flags = 0;
  if (h->encoding != 65001)
    h->encoding = 1252;
  {
    guint32 offset = FIELD (84), size = FIELD (88), locale = FIELD (92);

    if (offset != NONE && size != NONE && offset < n && size <= n - offset && size > 0)
      h->title = decode (r + offset, size, h->encoding);
    if (locale != NONE && locale_language (locale & 0xff))
      h->language = g_strdup (locale_language (locale & 0xff));
  }
  /* EXTH: the metadata */
  if (FIELD (128) != NONE && (FIELD (128) & 0x40))
    {
      gsize at = 16 + (gsize) length;
      guint32 count = be32 (r, n, at + 8);

      if (at + 12 <= n && memcmp (r + at, "EXTH", 4) == 0 && count != NONE)
        {
          at += 12;
          for (guint32 i = 0; i < count && at + 8 <= n; i++)
            {
              guint32 type = be32 (r, n, at), size = be32 (r, n, at + 4);
              const guint8 *data = r + at + 8;
              gsize data_size;

              if (size < 8 || size > n - at)
                break;
              data_size = size - 8;
              switch (type)
                {
                case 100:
                  g_ptr_array_add (h->authors, decode (data, data_size, h->encoding));
                  break;
                case 503:
                  g_free (h->title);
                  h->title = decode (data, data_size, h->encoding);
                  break;
                case 524:
                  g_free (h->language);
                  h->language = decode (data, data_size, h->encoding);
                  break;
                case 121:
                  h->boundary = data_size == 4 ? be32 (data, 4, 0) : NONE;
                  break;
                case 201:
                  h->cover = data_size == 4 ? be32 (data, 4, 0) : NONE;
                  break;
                case 202:
                  h->thumbnail = data_size == 4 ? be32 (data, 4, 0) : NONE;
                  break;
                default:
                  break;
                }
              at += size;
            }
        }
    }
#undef FIELD
  return TRUE;
}

/* ---- the text: its records, uncompressed --------------------------------------------------------------------- */

/* PalmDOC's LZ77: literals, runs copied from back in the record's own output, a space and a letter in one byte */
static void
palmdoc (const guint8 *in, gsize n, GByteArray *out)
{
  gsize start = out->len;

  for (gsize i = 0; i < n && out->len - start < RECORD_OUT_MAX;)
    {
      guint8 c = in[i++];

      if (c == 0 || (c >= 0x09 && c <= 0x7f))
        g_byte_array_append (out, &c, 1);
      else if (c <= 0x08)
        {
          gsize k = MIN ((gsize) c, n - i);

          g_byte_array_append (out, in + i, k);
          i += k;
        }
      else if (c <= 0xbf)
        {
          guint pair, distance, count;

          if (i >= n)
            break;
          pair = (guint) c << 8 | in[i++];
          distance = (pair & 0x3fff) >> 3;
          count = (pair & 7) + 3;
          if (distance == 0 || distance > out->len - start)
            break;
          for (guint k = 0; k < count; k++)
            {
              guint8 b = out->data[out->len - distance];

              g_byte_array_append (out, &b, 1);
            }
        }
      else
        {
          guint8 pair[2] = { ' ', c ^ 0x80 };

          g_byte_array_append (out, pair, 2);
        }
    }
}

typedef struct {
  guint8 codelen;
  gboolean term;
  guint64 maxcode;
} Code;

typedef struct {
  const guint8 *data;            /* in its CDIC record */
  gsize length;
  gboolean done;                 /* the phrase is plain text (else it is itself compressed) */
  GBytes *unpacked;
  gboolean busy;
} Phrase;

typedef struct {
  Code dict1[256];
  guint64 mincode[33], maxcode[33];
  GArray *phrases;               /* of Phrase */
} Huff;

static void
huff_free (Huff *h)
{
  if (!h)
    return;
  for (guint i = 0; h->phrases && i < h->phrases->len; i++)
    g_clear_pointer (&g_array_index (h->phrases, Phrase, i).unpacked, g_bytes_unref);
  g_clear_pointer (&h->phrases, g_array_unref);
  g_free (h);
}

static Huff *
huff_new (Pdb *pdb, guint first, guint count)
{
  Huff *h = g_new0 (Huff, 1);
  gsize n;
  const guint8 *r = pdb_record (pdb, first, &n);
  guint32 off1, off2;

  h->phrases = g_array_new (FALSE, TRUE, sizeof (Phrase));
  if (!r || n < 16 || memcmp (r, "HUFF", 4) != 0)
    goto bad;
  off1 = be32 (r, n, 8);
  off2 = be32 (r, n, 12);
  if (off1 == NONE || off2 == NONE || off1 > n || n - off1 < 256 * 4 || off2 > n || n - off2 < 64 * 4)
    goto bad;
  for (guint i = 0; i < 256; i++)
    {
      guint32 v = be32 (r, n, off1 + i * 4);
      Code *c = &h->dict1[i];

      c->codelen = v & 0x1f;
      c->term = (v & 0x80) != 0;
      if (c->codelen == 0)
        goto bad;
      c->maxcode = (((guint64) (v >> 8) + 1) << (32 - c->codelen)) - 1;
    }
  h->mincode[0] = 0;
  h->maxcode[0] = G_MAXUINT32;
  for (guint len = 1; len <= 32; len++)
    {
      guint64 lo = be32 (r, n, off2 + (len - 1) * 8), hi = be32 (r, n, off2 + (len - 1) * 8 + 4);

      h->mincode[len] = lo << (32 - len);
      h->maxcode[len] = ((hi + 1) << (32 - len)) - 1;
    }
  for (guint i = 1; i < count; i++)
    {
      const guint8 *c = pdb_record (pdb, first + i, &n);
      guint32 phrases, bits, limit;

      if (!c || n < 16 || memcmp (c, "CDIC", 4) != 0)
        goto bad;
      phrases = be32 (c, n, 8);
      bits = be32 (c, n, 12);
      if (phrases == NONE || bits > 31 || phrases < h->phrases->len)
        goto bad;
      limit = MIN ((guint32) 1 << bits, phrases - h->phrases->len);
      for (guint32 k = 0; k < limit; k++)
        {
          guint32 off = be16 (c, n, 16 + (gsize) k * 2), blen;
          Phrase p = { 0 };

          if (off == NONE)
            goto bad;
          blen = be16 (c, n, 16 + (gsize) off);
          if (blen == NONE || 18 + (gsize) off + (blen & 0x7fff) > n)
            goto bad;
          p.data = c + 18 + off;
          p.length = blen & 0x7fff;
          p.done = (blen & 0x8000) != 0;
          g_array_append_val (h->phrases, p);
        }
    }
  return h;
bad:
  huff_free (h);
  return NULL;
}

static guint64
be64 (const guint8 *p)
{
  guint64 v = 0;

  for (int i = 0; i < 8; i++)
    v = v << 8 | p[i];
  return v;
}

static gboolean
huff_unpack (Huff *h, const guint8 *data, gsize n, GByteArray *out, int depth)
{
  g_autofree guint8 *buf = NULL;
  gint64 bits_left = (gint64) n * 8;
  gsize pos = 0;
  guint64 x;
  int have = 32;

  if (depth > HUFF_DEPTH)
    return FALSE;
  buf = g_malloc0 (n + 8);
  memcpy (buf, data, n);
  x = be64 (buf);
  for (;;)
    {
      guint64 code, maxcode, r;
      guint codelen;
      Phrase *p;

      if (have <= 0)
        {
          pos += 4;
          if (pos + 8 > n + 8)
            break;
          x = be64 (buf + pos);
          have += 32;
        }
      code = (x >> have) & 0xffffffffu;
      codelen = h->dict1[code >> 24].codelen;
      maxcode = h->dict1[code >> 24].maxcode;
      if (!h->dict1[code >> 24].term)
        {
          while (codelen < 32 && code < h->mincode[codelen])
            codelen++;
          maxcode = h->maxcode[codelen];
        }
      have -= codelen;
      bits_left -= codelen;
      if (bits_left < 0)
        break;
      r = (maxcode - code) >> (32 - codelen);
      if (r >= h->phrases->len)
        return FALSE;
      p = &g_array_index (h->phrases, Phrase, r);
      if (p->done)
        g_byte_array_append (out, p->data, p->length);
      else
        {
          if (!p->unpacked)
            {
              g_autoptr (GByteArray) inner = g_byte_array_new ();

              /* a phrase made of itself: damaged */
              if (p->busy)
                return FALSE;
              p->busy = TRUE;
              if (!huff_unpack (h, p->data, p->length, inner, depth + 1))
                return FALSE;
              p->busy = FALSE;
              p = &g_array_index (h->phrases, Phrase, r);
              p->unpacked = g_byte_array_free_to_bytes (g_steal_pointer (&inner));
            }
          g_byte_array_append (out, g_bytes_get_data (p->unpacked, NULL), g_bytes_get_size (p->unpacked));
        }
      if (out->len > TEXT_MAX)
        return FALSE;
    }
  return TRUE;
}

/* the size of the extra data at a text record's end, which is no text: entries the header's flags name (each with
 * its size at its end, backwards), then a multibyte character's tail */
static gsize
trailing (const guint8 *r, gsize n, guint32 flags)
{
  gsize cut = 0;

  for (guint32 f = flags >> 1; f; f >>= 1)
    if (f & 1)
      {
        guint32 value = 0;
        int shift = 0;
        gsize at = n - cut;

        while (at > 0)
          {
            guint8 b = r[--at];

            value |= (guint32) (b & 0x7f) << shift;
            shift += 7;
            if ((b & 0x80) || shift >= 28)
              break;
          }
        cut += MIN (value, n - cut);
      }
  if ((flags & 1) && cut < n)
    cut += MIN ((gsize) (r[n - cut - 1] & 3) + 1, n - cut);
  return cut;
}

/* the book's text, from the text records after `base` (its header's record) */
static GByteArray *
read_text (Pdb *pdb, guint base, Header *h, GError **error)
{
  g_autoptr (GByteArray) text = g_byte_array_new ();
  Huff *huff = NULL;

  if (h->encryption != 0)
    {
      g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_DRM, "the book is protected");
      return NULL;
    }
  if (h->compression == 17480)
    {
      if (h->huff == NONE || h->n_huff == NONE || h->n_huff < 1 || (gsize) base + h->huff >= pdb->n
          || !(huff = huff_new (pdb, base + h->huff, MIN (h->n_huff, pdb->n - base - h->huff))))
        {
          g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "a damaged Huffman dictionary");
          return NULL;
        }
    }
  else if (h->compression != 1 && h->compression != 2)
    {
      g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "unknown compression %u", h->compression);
      return NULL;
    }
  for (guint i = 1; i <= h->n_text; i++)
    {
      gsize n;
      const guint8 *r = pdb_record (pdb, base + i, &n);

      if (!r)
        break;
      n -= trailing (r, n, h->extra_flags);
      if (h->compression == 1)
        g_byte_array_append (text, r, MIN (n, RECORD_OUT_MAX));
      else if (h->compression == 2)
        palmdoc (r, n, text);
      else if (!huff_unpack (huff, r, n, text, 0))
        {
          huff_free (huff);
          g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "damaged text");
          return NULL;
        }
      if (text->len > TEXT_MAX)
        break;
    }
  huff_free (huff);
  if (text->len == 0)
    {
      g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "no text");
      return NULL;
    }
  return g_steal_pointer (&text);
}

/* ---- resources -------------------------------------------------------------------------------------------------- */

static const char *
resource_kind (const guint8 *p, gsize n)
{
  if (n >= 3 && p[0] == 0xff && p[1] == 0xd8 && p[2] == 0xff)
    return "jpg";
  if (n >= 8 && memcmp (p, "\x89PNG\r\n\x1a\n", 8) == 0)
    return "png";
  if (n >= 6 && (memcmp (p, "GIF87a", 6) == 0 || memcmp (p, "GIF89a", 6) == 0))
    return "gif";
  if (n >= 2 && memcmp (p, "BM", 2) == 0)
    return "bmp";
  if (n >= 4 && memcmp (p, "FONT", 4) == 0)
    return "font";
  return NULL;
}

/* a FONT record's font: its first bytes XORed with a key, then zlib-compressed, as the flags say */
static GBytes *
read_font (const guint8 *r, gsize n)
{
  guint32 flags = be32 (r, n, 8), start = be32 (r, n, 12), key_length = be32 (r, n, 16), key_start = be32 (r, n, 20);
  g_autofree guint8 *font = NULL;
  gsize size;

  if (flags == NONE || start == NONE || start > n)
    return NULL;
  size = n - start;
  font = g_memdup2 (r + start, size);
  if ((flags & 2) && key_length != NONE && key_length > 0 && key_start != NONE && key_start <= n
      && key_length <= n - key_start)
    {
      gsize span = MIN ((gsize) (key_length == 16 ? 1024 : 1040), size);

      for (gsize i = 0; i < span; i++)
        font[i] ^= r[key_start + i % key_length];
    }
  if (flags & 1)
    {
      g_autoptr (GConverter) z = G_CONVERTER (g_zlib_decompressor_new (G_ZLIB_COMPRESSOR_FORMAT_ZLIB));
      g_autoptr (GByteArray) out = g_byte_array_new ();
      gsize read = 0, written = 0, in_at = 0;
      guint8 chunk[16384];

      for (;;)
        {
          GConverterResult result = g_converter_convert (z, font + in_at, size - in_at, chunk, sizeof chunk,
                                                         G_CONVERTER_INPUT_AT_END, &read, &written, NULL);

          if (result == G_CONVERTER_ERROR)
            return NULL;
          in_at += read;
          g_byte_array_append (out, chunk, written);
          if (result == G_CONVERTER_FINISHED || out->len > 64 * 1024 * 1024 || (read == 0 && written == 0))
            break;
        }
      return g_byte_array_free_to_bytes (g_steal_pointer (&out));
    }
  return g_bytes_new_take (g_steal_pointer (&font), size);
}

typedef struct {
  Pdb *pdb;
  guint32 resource_start;
  GHashTable *files;             /* name -> GBytes */
  GHashTable *names;             /* resource index -> its file's name (owned by files' keys) */
} Book;

/* the file of resource `index` (from 0), added to the book's files on its first use; NULL when there is none */
static const char *
resource (Book *b, guint32 index)
{
  const char *name = g_hash_table_lookup (b->names, GUINT_TO_POINTER (index + 1));
  const guint8 *r;
  const char *kind;
  gsize n;
  char *file;
  GBytes *bytes;

  if (name)
    return name;
  if (b->resource_start == NONE || index > G_MAXUINT32 - b->resource_start)
    return NULL;
  r = pdb_record (b->pdb, b->resource_start + index, &n);
  if (!r || !(kind = resource_kind (r, n)))
    return NULL;
  if (g_str_equal (kind, "font"))
    {
      const guint8 *data;
      gsize size;

      if (!(bytes = read_font (r, n)))
        return NULL;
      data = g_bytes_get_data (bytes, &size);
      file = g_strdup_printf ("res%05u.%s", index + 1, size >= 4 && memcmp (data, "OTTO", 4) == 0 ? "otf" : "ttf");
    }
  else
    {
      bytes = g_bytes_new_static (r, n);
      file = g_strdup_printf ("res%05u.%s", index + 1, kind);
    }
  g_hash_table_insert (b->files, file, bytes);
  g_hash_table_insert (b->names, GUINT_TO_POINTER (index + 1), file);
  return file;
}

static void
add_file (Book *b, const char *name, GString *text)
{
  gsize size = text->len;

  g_hash_table_insert (b->files, g_strdup (name), g_bytes_new_take (g_string_free (text, FALSE), size));
}

/* ---- the KF8 indexes ------------------------------------------------------------------------------------------- */

typedef struct {
  char *name;
  GArray *tags[TAGS];            /* of guint32: each tag's values */
} Entry;

typedef struct {
  GPtrArray *entries;            /* of Entry */
  GHashTable *cncx;              /* offset -> its string */
} Index;

static void
entry_free (Entry *e)
{
  g_free (e->name);
  for (int i = 0; i < TAGS; i++)
    if (e->tags[i])
      g_array_unref (e->tags[i]);
  g_free (e);
}

static void
index_clear (Index *x)
{
  g_clear_pointer (&x->entries, g_ptr_array_unref);
  g_clear_pointer (&x->cncx, g_hash_table_unref);
}

static guint32
tag_value (Entry *e, guint tag, guint i)
{
  return tag < TAGS && e->tags[tag] && i < e->tags[tag]->len ? g_array_index (e->tags[tag], guint32, i) : NONE;
}

static int
bits_set (guint32 x)
{
  int count = 0;

  for (; x; x >>= 1)
    count += x & 1;
  return count;
}

static int
zeros_at_end (guint32 x)
{
  int count = 0;

  if (!x)
    return 0;
  while (!(x & 1))
    {
      x >>= 1;
      count++;
    }
  return count;
}

/* the index whose header is record `first` (from the book's base); FALSE when it is damaged */
static gboolean
read_index (Pdb *pdb, guint first, guint32 encoding, Index *x)
{
  gsize n;
  const guint8 *r = pdb_record (pdb, first, &n);
  guint32 length, n_records, n_cncx, tagx_length, n_control;
  const guint8 *tagx;
  gsize tagx_size;
  guint n_tags;

  x->entries = g_ptr_array_new_with_free_func ((GDestroyNotify) entry_free);
  x->cncx = g_hash_table_new_full (NULL, NULL, NULL, g_free);
  if (!r || n < 56 || memcmp (r, "INDX", 4) != 0)
    return FALSE;
  length = be32 (r, n, 4);
  n_records = be32 (r, n, 24);
  n_cncx = be32 (r, n, 52);
  if (length == NONE || length > n || n_records == NONE || n_records > pdb->n || n_cncx == NONE || n_cncx > pdb->n)
    return FALSE;
  tagx = r + length;
  tagx_size = n - length;
  if (tagx_size < 12 || memcmp (tagx, "TAGX", 4) != 0)
    return FALSE;
  tagx_length = be32 (tagx, tagx_size, 4);
  n_control = be32 (tagx, tagx_size, 8);
  if (tagx_length == NONE || tagx_length < 12 || tagx_length > tagx_size || n_control == NONE || n_control > 16)
    return FALSE;
  n_tags = (tagx_length - 12) / 4;

  /* the strings */
  for (guint i = 0; i < n_cncx; i++)
    {
      gsize cn;
      const guint8 *c = pdb_record (pdb, first + n_records + 1 + i, &cn);

      for (gsize pos = 0; c && pos < cn;)
        {
          gsize at = pos;
          guint32 size = varlen (c, cn, &pos);

          if (size > cn - pos)
            break;
          g_hash_table_insert (x->cncx, GUINT_TO_POINTER (i * 0x10000 + at),
                               decode (c + pos, size, encoding));
          pos += size;
        }
    }

  for (guint i = 0; i < n_records; i++)
    {
      gsize rn;
      const guint8 *rec = pdb_record (pdb, first + 1 + i, &rn);
      guint32 idxt, count;

      if (!rec || rn < 28 || memcmp (rec, "INDX", 4) != 0)
        return FALSE;
      idxt = be32 (rec, rn, 20);
      count = be32 (rec, rn, 24);
      if (idxt == NONE || count == NONE || idxt > rn)
        return FALSE;
      for (guint32 j = 0; j < count; j++)
        {
          guint32 offset = be16 (rec, rn, idxt + 4 + (gsize) j * 2);
          guint name_length;
          gsize start, pos, control_at;
          Entry *e;
          struct { guint tag, count, bytes, n_values; gboolean by_bytes; } found[TAGS];
          guint n_found = 0;

          if (offset == NONE || offset >= rn)
            return FALSE;
          name_length = rec[offset];
          if ((gsize) offset + 1 + name_length > rn)
            return FALSE;
          e = g_new0 (Entry, 1);
          e->name = g_strndup ((const char *) rec + offset + 1, name_length);
          g_ptr_array_add (x->entries, e);
          start = (gsize) offset + 1 + name_length;
          pos = start + n_control;
          control_at = 0;
          for (guint t = 0; t < n_tags && n_found < TAGS; t++)
            {
              const guint8 *tx = tagx + 12 + t * 4;
              guint tag = tx[0], n_values = tx[1], mask = tx[2], end = tx[3];
              guint value;

              if (end & 1)
                {
                  control_at++;
                  continue;
                }
              if (start + control_at >= rn)
                return FALSE;
              value = rec[start + control_at] & mask;
              if (value == mask && bits_set (mask) > 1)
                {
                  found[n_found].tag = tag;
                  found[n_found].by_bytes = TRUE;
                  found[n_found].bytes = varlen (rec, rn, &pos);
                  found[n_found].n_values = n_values;
                  n_found++;
                }
              else if (value != 0 || mask == 0)
                {
                  found[n_found].tag = tag;
                  found[n_found].by_bytes = FALSE;
                  found[n_found].count = value == mask ? 1 : value >> zeros_at_end (mask);
                  found[n_found].n_values = n_values;
                  n_found++;
                }
            }
          for (guint t = 0; t < n_found; t++)
            {
              GArray *values = g_array_new (FALSE, FALSE, sizeof (guint32));

              if (found[t].by_bytes)
                for (gsize used = 0; used < found[t].bytes && pos < rn;)
                  {
                    gsize before = pos;
                    guint32 v = varlen (rec, rn, &pos);

                    g_array_append_val (values, v);
                    used += pos - before;
                  }
              else
                for (guint k = 0; k < found[t].count * found[t].n_values && k < 1024 && pos < rn; k++)
                  {
                    guint32 v = varlen (rec, rn, &pos);

                    g_array_append_val (values, v);
                  }
              if (found[t].tag < TAGS && !e->tags[found[t].tag])
                e->tags[found[t].tag] = values;
              else
                g_array_unref (values);
            }
        }
    }
  return TRUE;
}

/* ---- the contents (NCX) ------------------------------------------------------------------------------------------ */

typedef struct {
  char *label;
  char *href;
  int parent;
} Point;

static void
write_points (GString *s, GPtrArray *points, int parent, int depth, int *order)
{
  for (guint i = 0; i < points->len; i++)
    {
      Point *p = points->pdata[i];
      g_autofree char *label = NULL, *href = NULL;

      if (p->parent != parent || depth > 16)
        continue;
      label = g_markup_escape_text (p->label ? p->label : "", -1);
      href = g_markup_escape_text (p->href, -1);
      (*order)++;
      g_string_append_printf (s, "<navPoint id=\"n%d\" playOrder=\"%d\"><navLabel><text>%s</text></navLabel>"
                              "<content src=\"%s\"/>", *order, *order, label, href);
      write_points (s, points, (int) i, depth + 1, order);
      g_string_append (s, "</navPoint>\n");
    }
}

static void
gstring_free (gpointer s)
{
  g_string_free (s, TRUE);
}

static void
point_free (Point *p)
{
  g_free (p->label);
  g_free (p->href);
  g_free (p);
}

/* ---- the EPUB's own files ---------------------------------------------------------------------------------------- */

static void
write_package (Book *b, Header *h, guint n_parts, GPtrArray *points)
{
  GString *opf = g_string_new (NULL), *ncx = g_string_new (NULL);
  g_autofree char *title = g_markup_escape_text (h->title ? h->title : "", -1);
  int order = 0;

  add_file (b, "META-INF/container.xml",
            g_string_new ("<?xml version=\"1.0\"?>\n<container version=\"1.0\" "
                          "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
                          "<rootfile full-path=\"content.opf\" media-type=\"application/oebps-package+xml\"/>"
                          "</rootfiles></container>\n"));
  g_string_append_printf (opf, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<package xmlns=\"http://www.idpf.org/2007/opf\" "
                          "version=\"2.0\"><metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
                          "<dc:title>%s</dc:title>", title);
  for (guint i = 0; i < h->authors->len; i++)
    {
      g_autofree char *author = g_markup_escape_text (h->authors->pdata[i], -1);

      g_string_append_printf (opf, "<dc:creator>%s</dc:creator>", author);
    }
  if (h->language)
    {
      g_autofree char *language = g_markup_escape_text (h->language, -1);

      g_string_append_printf (opf, "<dc:language>%s</dc:language>", language);
    }
  g_string_append (opf, "</metadata><manifest><item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>");
  for (guint i = 0; i < n_parts; i++)
    g_string_append_printf (opf, "<item id=\"p%u\" href=\"part%04u.html\" media-type=\"application/xhtml+xml\"/>", i, i);
  g_string_append (opf, "</manifest><spine toc=\"ncx\">");
  for (guint i = 0; i < n_parts; i++)
    g_string_append_printf (opf, "<itemref idref=\"p%u\"/>", i);
  g_string_append (opf, "</spine></package>\n");
  add_file (b, "content.opf", opf);

  g_string_append_printf (ncx, "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" "
                          "version=\"2005-1\"><docTitle><text>%s</text></docTitle><navMap>\n", title);
  write_points (ncx, points, -1, 0, &order);
  g_string_append (ncx, "</navMap></ncx>\n");
  add_file (b, "toc.ncx", ncx);
}

/* a book's text as XHTML or HTML of UTF-8 (a declaration of another encoding taken out: it is UTF-8 now) */
static GString *
part_text (const guint8 *p, gsize n, guint32 encoding)
{
  g_autofree char *text = decode (p, n, encoding);
  GString *s = g_string_new (text);

  if (g_str_has_prefix (s->str, "<?xml"))
    {
      const char *end = strstr (s->str, "?>");

      if (end)
        g_string_erase (s, 0, end + 2 - s->str);
    }
  return s;
}

/* ---- KF8 ----------------------------------------------------------------------------------------------------------- */

typedef struct {
  guint32 insert, start, length;
} Frag;

typedef struct {
  guint32 n_frags, start, length;
  guint32 begin, end;            /* the part's text in the raw text's offsets: its skeleton to its last fragment */
} Skel;

static guint32
base32 (const char *s, gsize n)
{
  guint32 v = 0;

  for (gsize i = 0; i < n; i++)
    {
      char c = g_ascii_toupper (s[i]);
      int d = c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'V' ? c - 'A' + 10 : -1;

      if (d < 0)
        break;
      v = v * 32 + d;
    }
  return v;
}

typedef struct {
  guint part;
  gsize at;                      /* in the part's text as put together */
  char *id;
} Anchor;

/* the part a position of the raw text is in, and where in it */
static gboolean
locate (GArray *skels, guint32 pos, guint *part, gsize *at)
{
  for (guint i = 0; i < skels->len; i++)
    {
      Skel *s = &g_array_index (skels, Skel, i);

      if (pos >= s->begin && pos < s->end)
        {
          *part = i;
          *at = pos - s->begin;
          return TRUE;
        }
    }
  return FALSE;
}

/* the id an anchor at `pos` (a kindle:pos target) gets, made once: "kp<pos>" */
static const char *
anchor_for (GHashTable *anchors, GArray *skels, GArray *frags, guint32 fid, guint32 off, guint *part)
{
  Frag *f;
  guint32 pos;
  gsize at;
  Anchor *a;

  if (fid >= frags->len)
    return NULL;
  f = &g_array_index (frags, Frag, fid);
  if (off > G_MAXUINT32 - f->insert)
    return NULL;
  pos = f->insert + off;
  if (!locate (skels, pos, part, &at))
    return NULL;
  a = g_hash_table_lookup (anchors, GUINT_TO_POINTER (pos));
  if (!a)
    {
      a = g_new0 (Anchor, 1);
      a->part = *part;
      a->at = at;
      a->id = g_strdup_printf ("kp%u", pos);
      g_hash_table_insert (anchors, GUINT_TO_POINTER (pos), a);
    }
  return a->id;
}

static void
anchor_free (Anchor *a)
{
  g_free (a->id);
  g_free (a);
}

/* `text` with each kindle: URI made a file's name: kindle:embed:XXXX (a resource), kindle:flow:XXXX (a stylesheet or
 * another flow), kindle:pos:fid:XXXX:off:YYYY (a place in a part) */
static void
replace_uris (Book *b, GString *text, GArray *skels, GArray *frags, GHashTable *anchors, GPtrArray *flow_names,
              gboolean in_part)
{
  GString *out = g_string_sized_new (text->len);
  const char *p = text->str, *end = text->str + text->len;

  while (p < end)
    {
      const char *k = g_strstr_len (p, end - p, "kindle:");
      const char *q;
      g_autofree char *name = NULL;

      if (!k)
        {
          g_string_append_len (out, p, end - p);
          break;
        }
      g_string_append_len (out, p, k - p);
      q = k + 7;
      if (g_str_has_prefix (q, "embed:") || g_str_has_prefix (q, "flow:"))
        {
          gboolean embed = *q == 'e';
          const char *id = q + (embed ? 6 : 5), *e = id;
          guint32 index;

          while (e < end && g_ascii_isalnum (*e))
            e++;
          index = base32 (id, e - id);
          /* "?mime=..." after it goes too */
          if (e < end && *e == '?')
            while (e < end && *e != '"' && *e != '\'' && *e != ')' && !g_ascii_isspace (*e))
              e++;
          if (embed && index > 0)
            name = g_strdup (resource (b, index - 1));
          else if (!embed && index < flow_names->len && flow_names->pdata[index])
            name = g_strdup (flow_names->pdata[index]);
          g_string_append (out, name ? name : "missing");
          p = e;
          continue;
        }
      if (g_str_has_prefix (q, "pos:fid:"))
        {
          const char *fid = q + 8, *e = fid, *off;
          guint32 f, o;
          guint part = 0;
          const char *id;

          while (e < end && g_ascii_isalnum (*e))
            e++;
          f = base32 (fid, e - fid);
          if (e + 5 <= end && g_str_has_prefix (e, ":off:"))
            {
              off = e + 5;
              e = off;
              while (e < end && g_ascii_isalnum (*e))
                e++;
              o = base32 (off, e - off);
            }
          else
            o = 0;
          id = anchor_for (anchors, skels, frags, f, o, &part);
          if (id)
            g_string_append_printf (out, "part%04u.html#%s", part, id);
          else
            g_string_append (out, in_part ? "#" : "missing");
          p = e;
          continue;
        }
      g_string_append (out, "kindle:");
      p = q;
    }
  g_string_assign (text, out->str);
  g_string_free (out, TRUE);
}

/* every kindle:pos target in `text` given its anchor */
static void
find_targets (GString *text, GArray *skels, GArray *frags, GHashTable *anchors)
{
  const char *p = text->str, *end = text->str + text->len;

  while ((p = g_strstr_len (p, end - p, "kindle:pos:fid:")))
    {
      const char *fid = p + 15, *e = fid, *off;
      guint32 f, o = 0;
      guint part;

      while (e < end && g_ascii_isalnum (*e))
        e++;
      f = base32 (fid, e - fid);
      if (e + 5 <= end && g_str_has_prefix (e, ":off:"))
        {
          off = e + 5;
          e = off;
          while (e < end && g_ascii_isalnum (*e))
            e++;
          o = base32 (off, e - off);
        }
      anchor_for (anchors, skels, frags, f, o, &part);
      p = e;
    }
}

/* `<a id="ID"></a>` put into the part's text at `at`, where a tag starts (or after the tag `at` is in) */
static void
insert_anchor (GString *text, gsize at, const char *id)
{
  g_autofree char *tag = g_strdup_printf ("<a id=\"%s\"></a>", id);
  const char *lt, *gt;

  at = MIN (at, text->len);
  lt = strchr (text->str + at, '<');
  gt = strchr (text->str + at, '>');
  /* inside a tag: after it */
  if (gt && (!lt || gt < lt))
    at = gt + 1 - text->str;
  /* a closing tag, or the document's own tags: no anchor goes there, but before the next opening one */
  else if (lt)
    at = lt - text->str;
  g_string_insert (text, at, tag);
}

static int
by_place (gconstpointer a, gconstpointer b)
{
  const Anchor *x = *(Anchor *const *) a, *y = *(Anchor *const *) b;

  if (x->part != y->part)
    return x->part < y->part ? -1 : 1;
  return x->at < y->at ? 1 : x->at > y->at ? -1 : 0;   /* last first: inserting one keeps the others' places */
}

static gboolean
read_kf8 (Book *b, guint base, Header *h, GByteArray *raw, GPtrArray *points, guint *n_parts, GError **error)
{
  Pdb *pdb = b->pdb;
  Index skel_index = { 0 }, frag_index = { 0 }, ncx = { 0 };
  g_autoptr (GArray) skels = g_array_new (FALSE, TRUE, sizeof (Skel));
  g_autoptr (GArray) frags = g_array_new (FALSE, TRUE, sizeof (Frag));
  g_autoptr (GArray) flows = g_array_new (FALSE, TRUE, sizeof (guint32));   /* start, end pairs */
  g_autoptr (GPtrArray) flow_names = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GPtrArray) parts = g_ptr_array_new_with_free_func (gstring_free);
  g_autoptr (GHashTable) anchors = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) anchor_free);
  g_autoptr (GPtrArray) sorted = NULL;
  guint32 text_end = raw->len, fi = 0;
  gboolean ok = FALSE;

  /* the flows: the first the parts' text, then stylesheets and the like */
  if (h->fdst != NONE && (gsize) base + h->fdst < pdb->n)
    {
      gsize n;
      const guint8 *r = pdb_record (pdb, base + h->fdst, &n);
      guint32 start = be32 (r, n, 4), count = be32 (r, n, 8);

      if (r && n >= 12 && memcmp (r, "FDST", 4) == 0 && start != NONE && count != NONE && count < 100000)
        for (guint32 i = 0; i < count; i++)
          {
            guint32 a = be32 (r, n, start + (gsize) i * 8), z = be32 (r, n, start + (gsize) i * 8 + 4);

            if (a == NONE || z == NONE || a > z || z > raw->len)
              break;
            g_array_append_val (flows, a);
            g_array_append_val (flows, z);
          }
    }
  if (flows->len >= 2)
    text_end = g_array_index (flows, guint32, 1);
  g_ptr_array_add (flow_names, NULL);
  for (guint i = 1; i < flows->len / 2; i++)
    {
      guint32 a = g_array_index (flows, guint32, 2 * i), z = g_array_index (flows, guint32, 2 * i + 1);
      gboolean css = TRUE;

      /* a flow is CSS, or an SVG picture */
      for (guint32 k = a; k < z && k < a + 64; k++)
        if (raw->data[k] == '<')
          {
            css = FALSE;
            break;
          }
      g_ptr_array_add (flow_names, g_strdup_printf ("flow%04u.%s", i, css ? "css" : "svg"));
    }

  if (h->skel == NONE || h->frag == NONE || !read_index (pdb, base + h->skel, h->encoding, &skel_index)
      || !read_index (pdb, base + h->frag, h->encoding, &frag_index))
    {
      g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "KF8 without its indexes");
      goto out;
    }
  for (guint i = 0; i < frag_index.entries->len; i++)
    {
      Entry *e = frag_index.entries->pdata[i];
      Frag f = { (guint32) g_ascii_strtoull (e->name, NULL, 10), tag_value (e, 6, 0), tag_value (e, 6, 1) };

      g_array_append_val (frags, f);
    }
  for (guint i = 0; i < skel_index.entries->len; i++)
    {
      Entry *e = skel_index.entries->pdata[i];
      Skel s = { tag_value (e, 1, 0), tag_value (e, 6, 0), tag_value (e, 6, 1), 0, 0 };
      guint32 length;

      if (s.n_frags == NONE || s.start == NONE || s.length == NONE || s.start > text_end
          || s.length > text_end - s.start || s.n_frags > frags->len - fi)
        {
          g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "a damaged skeleton");
          goto out;
        }
      length = s.length;
      for (guint k = 0; k < s.n_frags; k++)
        {
          Frag *f = &g_array_index (frags, Frag, fi + k);

          if (f->length == NONE || f->length > text_end || length > text_end - f->length)
            {
              g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "a damaged fragment");
              goto out;
            }
          length += f->length;
        }
      if (length > text_end - s.start)
        {
          g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "a part past the text");
          goto out;
        }
      s.begin = s.start;
      s.end = s.start + length;
      g_array_append_val (skels, s);
      fi += s.n_frags;
    }

  /* the parts: each skeleton with its fragments put in */
  fi = 0;
  for (guint i = 0; i < skels->len; i++)
    {
      Skel *s = &g_array_index (skels, Skel, i);
      GString *part = g_string_new_len ((const char *) raw->data + s->start, s->length);
      guint32 base_at = s->start + s->length;

      for (guint k = 0; k < s->n_frags; k++, fi++)
        {
          Frag *f = &g_array_index (frags, Frag, fi);
          gsize insert = f->insert >= s->start ? f->insert - s->start : 0;

          insert = MIN (insert, part->len);
          /* never into the middle of a tag (a damaged table): after it */
          {
            const char *lt = memchr (part->str + insert, '<', part->len - insert);
            const char *gt = memchr (part->str + insert, '>', part->len - insert);

            if (gt && (!lt || gt < lt))
              insert = gt + 1 - part->str;
          }
          g_string_insert_len (part, insert, (const char *) raw->data + base_at, f->length);
          base_at += f->length;
        }
      g_ptr_array_add (parts, part);
    }
  *n_parts = parts->len;

  /* the contents: the NCX's entries, each a place (a fragment and an offset in it) */
  if (h->ncx != NONE && (gsize) base + h->ncx < pdb->n && read_index (pdb, base + h->ncx, h->encoding, &ncx))
    for (guint i = 0; i < ncx.entries->len; i++)
      {
        Entry *e = ncx.entries->pdata[i];
        Point *p = g_new0 (Point, 1);
        guint32 label = tag_value (e, 3, 0), parent = tag_value (e, 21, 0);
        guint part = 0;
        const char *id = anchor_for (anchors, skels, frags, tag_value (e, 6, 0), tag_value (e, 6, 1), &part);

        p->label = g_strdup (label != NONE ? g_hash_table_lookup (ncx.cncx, GUINT_TO_POINTER (label)) : "");
        if (!p->label)
          p->label = g_strdup ("");
        p->href = id ? g_strdup_printf ("part%04u.html#%s", part, id) : g_strdup ("part0000.html");
        p->parent = parent != NONE && parent < ncx.entries->len ? (int) parent : -1;
        g_ptr_array_add (points, p);
      }

  /* the places the parts' links go to (the NCX's are known already), each an anchor put into its part where the
   * raw text has it, before anything changes the parts' lengths: the last of a part first, so that putting one in
   * keeps the places of those before it */
  for (guint i = 0; i < parts->len; i++)
    find_targets (parts->pdata[i], skels, frags, anchors);
  sorted = g_hash_table_get_values_as_ptr_array (anchors);
  g_ptr_array_sort (sorted, by_place);
  for (guint i = 0; i < sorted->len; i++)
    {
      Anchor *a = sorted->pdata[i];

      insert_anchor (parts->pdata[a->part], a->at, a->id);
    }
  /* then the links in the parts and the flows made ordinary ones */
  for (guint i = 0; i < parts->len; i++)
    replace_uris (b, parts->pdata[i], skels, frags, anchors, flow_names, TRUE);
  for (guint i = 1; i < flow_names->len; i++)
    {
      guint32 a = g_array_index (flows, guint32, 2 * i), z = g_array_index (flows, guint32, 2 * i + 1);
      GString *flow = part_text (raw->data + a, z - a, h->encoding);

      replace_uris (b, flow, skels, frags, anchors, flow_names, FALSE);
      add_file (b, flow_names->pdata[i], flow);
    }
  for (guint i = 0; i < parts->len; i++)
    {
      g_autofree char *name = g_strdup_printf ("part%04u.html", i);
      GString *part = parts->pdata[i];
      g_autofree char *text = decode ((const guint8 *) part->str, part->len, h->encoding);

      add_file (b, name, part_text ((const guint8 *) text, strlen (text), 65001));
    }
  ok = TRUE;
out:
  index_clear (&skel_index);
  index_clear (&frag_index);
  index_clear (&ncx);
  return ok;
}

/* ---- MOBI 6 ------------------------------------------------------------------------------------------------------ */

static int
by_number (gconstpointer a, gconstpointer b)
{
  guint32 x = *(const guint32 *) a, y = *(const guint32 *) b;

  return x < y ? -1 : x > y;
}

/* the value of a "name=value" attribute of a tag (quoted or not) at `p`, digits only; FALSE when it is none */
static gboolean
attribute_number (const char *p, const char *end, const char *name, guint32 *value, const char **after)
{
  gsize n = strlen (name);
  const char *v;

  if ((gsize) (end - p) < n + 1 || g_ascii_strncasecmp (p, name, n) != 0 || p[n] != '=')
    return FALSE;
  v = p + n + 1;
  while (v < end && (*v == '"' || *v == '\''))
    v++;
  if (v >= end || !g_ascii_isdigit (*v))
    return FALSE;
  *value = 0;
  while (v < end && g_ascii_isdigit (*v))
    {
      if (*value > G_MAXUINT32 / 10)
        return FALSE;
      *value = *value * 10 + (*v - '0');
      v++;
    }
  while (v < end && (*v == '"' || *v == '\''))
    v++;
  *after = v;
  return TRUE;
}

static gboolean
read_mobi6 (Book *b, guint base, Header *h, GByteArray *raw, GPtrArray *points, guint *n_parts)
{
  const char *text = (const char *) raw->data, *end = text + raw->len;
  g_autoptr (GArray) targets = g_array_new (FALSE, FALSE, sizeof (guint32));
  g_autoptr (GArray) breaks = g_array_new (FALSE, FALSE, sizeof (guint32));
  g_autoptr (GString) marked = g_string_sized_new (raw->len + raw->len / 16);
  guint ti = 0, part = 0;
  Index ncx = { 0 };

  /* every filepos= place, and the page breaks */
  for (const char *p = text; p < end; p++)
    {
      guint32 value;
      const char *after;

      if ((*p == 'f' || *p == 'F') && attribute_number (p, end, "filepos", &value, &after))
        g_array_append_val (targets, value);
      else if (*p == '<' && end - p > 14 && (g_ascii_strncasecmp (p, "<mbp:pagebreak", 14) == 0))
        {
          guint32 at = p - text;

          g_array_append_val (breaks, at);
        }
    }
  /* the contents' places too */
  if (h->ncx != NONE && (gsize) base + h->ncx < b->pdb->n && read_index (b->pdb, base + h->ncx, h->encoding, &ncx))
    for (guint i = 0; i < ncx.entries->len; i++)
      {
        guint32 offset = tag_value (ncx.entries->pdata[i], 1, 0);

        if (offset != NONE)
          g_array_append_val (targets, offset);
      }
  g_array_sort (targets, by_number);

  /* the text again with an anchor at each target, split at the page breaks into parts; the parts each start a file
   * with the head of the book's first */
  {
    GPtrArray *parts = g_ptr_array_new ();
    guint bi = 0;
    guint32 last = NONE;
    GHashTable *part_of = g_hash_table_new (NULL, NULL);   /* target -> its part */

    g_ptr_array_add (parts, g_string_new (NULL));
    gboolean in_tag = FALSE;

    for (guint32 at = 0; at <= raw->len; at++)
      {
        /* an anchor never goes inside a tag: after it */
        while (!in_tag && ti < targets->len && g_array_index (targets, guint32, ti) <= at)
          {
            guint32 t = g_array_index (targets, guint32, ti++);

            if (t == last)
              continue;
            last = t;
            g_string_append_printf (parts->pdata[parts->len - 1], "<a id=\"filepos%u\"></a>", t);
            g_hash_table_insert (part_of, GUINT_TO_POINTER (t + 1), GUINT_TO_POINTER (parts->len - 1));
          }
        if (at == raw->len)
          break;
        if (bi < breaks->len && g_array_index (breaks, guint32, bi) == at)
          {
            const char *gt = memchr (text + at, '>', raw->len - at);

            bi++;
            if (gt)
              {
                g_ptr_array_add (parts, g_string_new (NULL));
                /* past the break's tag (the targets in it go to the new part's start) */
                while (ti < targets->len && g_array_index (targets, guint32, ti) <= (guint32) (gt - text))
                  {
                    guint32 t = g_array_index (targets, guint32, ti++);

                    if (t == last)
                      continue;
                    last = t;
                    g_string_append_printf (parts->pdata[parts->len - 1], "<a id=\"filepos%u\"></a>", t);
                    g_hash_table_insert (part_of, GUINT_TO_POINTER (t + 1), GUINT_TO_POINTER (parts->len - 1));
                  }
                at = gt - text;
                continue;
              }
          }
        if (text[at] == '<')
          in_tag = TRUE;
        else if (text[at] == '>')
          in_tag = FALSE;
        g_string_append_c (parts->pdata[parts->len - 1], text[at]);
      }

    /* the links (filepos=) and pictures (recindex=) of each part made ordinary ones */
    for (guint i = 0; i < parts->len; i++)
      {
        GString *in = parts->pdata[i];
        GString *out = g_string_sized_new (in->len + 256);
        const char *p = in->str, *e = in->str + in->len;
        g_autofree char *name = g_strdup_printf ("part%04u.html", i);
        g_autofree char *html = NULL;

        if (i > 0)
          g_string_append (out, "<html><body>");
        while (p < e)
          {
            guint32 value;
            const char *after;

            if ((*p == 'f' || *p == 'F') && p > in->str && g_ascii_isspace (p[-1])
                && attribute_number (p, e, "filepos", &value, &after))
              {
                guint target = GPOINTER_TO_UINT (g_hash_table_lookup (part_of, GUINT_TO_POINTER (value + 1)));

                g_string_append_printf (out, "href=\"part%04u.html#filepos%u\"", target, value);
                p = after;
                continue;
              }
            if ((*p == 'r' || *p == 'R') && p > in->str && g_ascii_isspace (p[-1])
                && attribute_number (p, e, "recindex", &value, &after))
              {
                const char *file = value > 0 ? resource (b, value - 1) : NULL;

                g_string_append_printf (out, "src=\"%s\"", file ? file : "missing");
                p = after;
                continue;
              }
            g_string_append_c (out, *p++);
          }
        html = decode ((const guint8 *) out->str, out->len, h->encoding);
        add_file (b, name, g_string_new (html));
        g_string_free (out, TRUE);
        g_string_free (in, TRUE);
      }
    *n_parts = parts->len;

    for (guint i = 0; ncx.entries && i < ncx.entries->len; i++)
      {
        Entry *e = ncx.entries->pdata[i];
        guint32 offset = tag_value (e, 1, 0), label = tag_value (e, 3, 0), parent = tag_value (e, 21, 0);
        Point *pt;
        const char *title;

        if (offset == NONE)
          continue;
        title = label != NONE ? g_hash_table_lookup (ncx.cncx, GUINT_TO_POINTER (label)) : NULL;
        pt = g_new0 (Point, 1);
        pt->label = g_strdup (title ? title : "");
        part = GPOINTER_TO_UINT (g_hash_table_lookup (part_of, GUINT_TO_POINTER (offset + 1)));
        pt->href = g_strdup_printf ("part%04u.html#filepos%u", part, offset);
        pt->parent = parent != NONE && parent < ncx.entries->len ? (int) parent : -1;
        g_ptr_array_add (points, pt);
      }
    g_hash_table_unref (part_of);
    g_ptr_array_unref (parts);
  }
  index_clear (&ncx);
  return TRUE;
}

/* ---- the book ------------------------------------------------------------------------------------------------------ */

gboolean
pdf_mobi_recognize (const guint8 *head, gsize length)
{
  return length >= 68 && (memcmp (head + 60, "BOOKMOBI", 8) == 0 || memcmp (head + 60, "TEXtREAd", 8) == 0);
}

void
pdf_mobi_free (PdfMobi *mobi)
{
  if (!mobi)
    return;
  g_clear_pointer (&mobi->files, g_hash_table_unref);
  g_free (mobi->title);
  g_free (mobi->author);
  g_free (mobi->language);
  g_clear_pointer (&mobi->cover, g_bytes_unref);
  g_free (mobi);
}

PdfMobi *
pdf_mobi_read (const guint8 *data, gsize length, GError **error)
{
  Pdb pdb = { 0 };
  Header first = { 0 }, kf8 = { 0 }, *h = &first;
  guint base = 0;
  gsize n;
  const guint8 *r;
  g_autoptr (GByteArray) raw = NULL;
  g_autoptr (GPtrArray) points = g_ptr_array_new_with_free_func ((GDestroyNotify) point_free);
  Book book = { 0 };
  PdfMobi *mobi = NULL;
  guint n_parts = 0;
  gboolean ok;

  if (!pdf_mobi_recognize (data, length) || !pdb_open (&pdb, data, length)
      || !(r = pdb_record (&pdb, 0, &n)) || !read_header (r, n, &first))
    {
      g_free (pdb.starts);
      header_clear (&first);
      g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "not a MOBI book");
      return NULL;
    }
  /* a combo file: the KF8 part after the MOBI 6 one, if it can be read */
  if (first.version != NONE && first.version < 8 && first.boundary != NONE && first.boundary > 0
      && first.boundary < pdb.n && (r = pdb_record (&pdb, first.boundary, &n)) && read_header (r, n, &kf8)
      && kf8.version != NONE && kf8.version >= 8)
    {
      h = &kf8;
      base = first.boundary;
      /* the metadata is the first header's when the KF8 one has none */
      if (!h->title && first.title)
        h->title = g_strdup (first.title);
      if (h->authors->len == 0)
        for (guint i = 0; i < first.authors->len; i++)
          g_ptr_array_add (h->authors, g_strdup (first.authors->pdata[i]));
    }
  else
    header_clear (&kf8);

  book.pdb = &pdb;
  /* the pictures are numbered from the first header's first resource, in either part */
  book.resource_start = first.resource_start;
  book.files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_bytes_unref);
  book.names = g_hash_table_new (NULL, NULL);
  if (!(raw = read_text (&pdb, base, h, error)))
    goto out;
  if (h->version != NONE && h->version >= 8)
    ok = read_kf8 (&book, base, h, raw, points, &n_parts, error);
  else
    ok = read_mobi6 (&book, base, h, raw, points, &n_parts);
  if (!ok)
    goto out;
  if (n_parts == 0)
    {
      g_set_error (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_FORMAT, "no text");
      goto out;
    }
  write_package (&book, h, n_parts, points);

  mobi = g_new0 (PdfMobi, 1);
  mobi->kf8 = h->version != NONE && h->version >= 8;
  mobi->title = g_strdup (h->title);
  if (h->authors->len)
    {
      GString *authors = g_string_new (NULL);

      for (guint i = 0; i < h->authors->len; i++)
        g_string_append_printf (authors, "%s%s", i ? ", " : "", (const char *) h->authors->pdata[i]);
      mobi->author = g_string_free (authors, FALSE);
    }
  mobi->language = g_strdup (h->language);
  {
    guint32 cover = first.cover != NONE ? first.cover : first.thumbnail;

    if (h != &first && cover == NONE)
      cover = h->cover != NONE ? h->cover : h->thumbnail;
    if (cover != NONE && book.resource_start != NONE && cover < G_MAXUINT32 - book.resource_start
        && (r = pdb_record (&pdb, book.resource_start + cover, &n)) && resource_kind (r, n)
        && !g_str_equal (resource_kind (r, n), "font"))
      mobi->cover = g_bytes_new (r, n);
  }
  /* the resources point into `data`: copies, so that the files outlive it */
  {
    GHashTableIter iter;
    gpointer key, value;

    mobi->files = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) g_bytes_unref);
    g_hash_table_iter_init (&iter, book.files);
    while (g_hash_table_iter_next (&iter, &key, &value))
      {
        gsize size;
        gconstpointer p = g_bytes_get_data (value, &size);

        g_hash_table_insert (mobi->files, g_strdup (key), g_bytes_new (p, size));
      }
  }
out:
  g_clear_pointer (&book.files, g_hash_table_unref);
  g_clear_pointer (&book.names, g_hash_table_unref);
  g_free (pdb.starts);
  header_clear (&first);
  if (h != &first)
    header_clear (&kf8);
  return mobi;
}
