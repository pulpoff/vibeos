/* pdf-engine: see pdf-engine.h. The file's first bytes choose the backend (pdf-backend.h); the rest is passed on. */
#include "pdf-backend.h"

#include <archive.h>
#include <archive_entry.h>
#include <string.h>

/* a compressed PDF is read whole into memory: no more than this */
#define UNPACKED_MAX (512 * 1024 * 1024)

struct _PdfEngine {
  const PdfBackend *backend;
  gpointer data;
};

typedef enum {
  KIND_PDF,
  KIND_PACKED,                   /* gzip, bzip2 or xz: a PDF inside, perhaps */
  KIND_TIFF,
  KIND_ARCHIVE,                  /* zip, RAR, 7-Zip, tar: a comic book */
} Kind;

static gboolean
starts (const guint8 *head, gsize length, gsize at, const char *magic, gsize n)
{
  return length >= at + n && memcmp (head + at, magic, n) == 0;
}

static Kind
kind_of (const guint8 *head, gsize length)
{
  /* PDFium finds the header in the first kilobyte, as Acrobat does */
  for (gsize i = 0; i + 5 <= MIN (length, 1024); i++)
    if (memcmp (head + i, "%PDF-", 5) == 0)
      return KIND_PDF;
  if (starts (head, length, 0, "\x1f\x8b", 2) || starts (head, length, 0, "BZh", 3)
      || starts (head, length, 0, "\xfd" "7zXZ\0", 6))
    return KIND_PACKED;
  if (starts (head, length, 0, "II*\0", 4) || starts (head, length, 0, "MM\0*", 4)
      || starts (head, length, 0, "II+\0", 4) || starts (head, length, 0, "MM\0+", 4))
    return KIND_TIFF;
  if (starts (head, length, 0, "PK\3\4", 4) || starts (head, length, 0, "Rar!\x1a\x07", 6)
      || starts (head, length, 0, "7z\xbc\xaf\x27\x1c", 6) || starts (head, length, 257, "ustar", 5))
    return KIND_ARCHIVE;
  /* anything else is PDFium's to refuse */
  return KIND_PDF;
}

/* a file compressed whole: its contents, or NULL */
static GBytes *
unpack (const char *path)
{
  struct archive *a = archive_read_new ();
  struct archive_entry *entry;
  GByteArray *out = NULL;

  archive_read_support_filter_gzip (a);
  archive_read_support_filter_bzip2 (a);
  archive_read_support_filter_xz (a);
  archive_read_support_format_raw (a);
  if (archive_read_open_filename (a, path, 64 * 1024) == ARCHIVE_OK && archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      guint8 chunk[64 * 1024];
      la_ssize_t n;

      out = g_byte_array_new ();
      while ((n = archive_read_data (a, chunk, sizeof chunk)) > 0 && out->len + n <= UNPACKED_MAX)
        g_byte_array_append (out, chunk, n);
      if (n != 0)
        g_clear_pointer (&out, g_byte_array_unref);
    }
  archive_read_free (a);
  return out ? g_byte_array_free_to_bytes (out) : NULL;
}

PdfEngine *
pdf_engine_open (const char *path, const char *password, PdfEngineStatus *status)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GFileInputStream) in = g_file_read (file, NULL, NULL);
  guint8 head[1024];
  gsize length = 0;
  const PdfBackend *backend = &pdf_qt_backend;
  gpointer data = NULL;
  PdfEngine *engine;

  if (!in || !g_input_stream_read_all (G_INPUT_STREAM (in), head, sizeof head, &length, NULL, NULL))
    {
      *status = PDF_ENGINE_NOT_FOUND;
      return NULL;
    }
  g_input_stream_close (G_INPUT_STREAM (in), NULL, NULL);
  switch (kind_of (head, length))
    {
    case KIND_PDF:
      data = pdf_qt_open (path, NULL, password, status);
      break;
    case KIND_PACKED:
      {
        g_autoptr (GBytes) bytes = unpack (path);
        gconstpointer inner = bytes ? g_bytes_get_data (bytes, &length) : NULL;

        if (inner && kind_of (inner, MIN (length, 1024)) == KIND_PDF)
          data = pdf_qt_open (path, bytes, password, status);
        else
          *status = PDF_ENGINE_NOT_PDF;
      }
      break;
    case KIND_TIFF:
      backend = &pdf_tiff_backend;
      data = pdf_tiff_open (path, status);
      break;
    case KIND_ARCHIVE:
      backend = &pdf_comics_backend;
      data = pdf_comics_open (path, status);
      break;
    }
  if (!data)
    return NULL;
  engine = g_new0 (PdfEngine, 1);
  engine->backend = backend;
  engine->data = data;
  return engine;
}

void
pdf_engine_free (PdfEngine *engine)
{
  if (!engine)
    return;
  engine->backend->free (engine->data);
  g_free (engine);
}

gboolean
pdf_engine_is_pictures (PdfEngine *engine)
{
  return engine->backend->pictures;
}

int
pdf_engine_n_pages (PdfEngine *engine)
{
  return engine->backend->n_pages (engine->data);
}

void
pdf_engine_page_size (PdfEngine *engine, int page, double *width, double *height)
{
  engine->backend->page_size (engine->data, page, width, height);
}

char *
pdf_engine_page_label (PdfEngine *engine, int page)
{
  return engine->backend->page_label ? engine->backend->page_label (engine->data, page) : NULL;
}

char *
pdf_engine_metadata (PdfEngine *engine, PdfMeta field)
{
  return engine->backend->metadata ? engine->backend->metadata (engine->data, field) : NULL;
}

GDateTime *
pdf_engine_date (PdfEngine *engine, gboolean modified)
{
  return engine->backend->date ? engine->backend->date (engine->data, modified) : NULL;
}

GBytes *
pdf_engine_render (PdfEngine *engine, int page, int full_width, int full_height, int x, int y, int width, int height,
                   gsize *stride)
{
  if (width < 1 || height < 1 || full_width < 1 || full_height < 1)
    return NULL;
  return engine->backend->render (engine->data, page, full_width, full_height, x, y, width, height, stride);
}

gunichar *
pdf_engine_page_chars (PdfEngine *engine, int page, gsize *length)
{
  if (engine->backend->page_chars)
    return engine->backend->page_chars (engine->data, page, length);
  *length = 0;
  return g_new0 (gunichar, 1);
}

char *
pdf_engine_page_text (PdfEngine *engine, int page)
{
  return engine->backend->page_text ? engine->backend->page_text (engine->data, page) : g_strdup ("");
}

GArray *
pdf_engine_text_rects (PdfEngine *engine, int page, int start, int length)
{
  if (engine->backend->text_rects)
    return engine->backend->text_rects (engine->data, page, start, length);
  return g_array_new (FALSE, FALSE, sizeof (PdfRect));
}

GPtrArray *
pdf_engine_outline (PdfEngine *engine)
{
  if (engine->backend->outline)
    return engine->backend->outline (engine->data);
  return g_ptr_array_new ();
}

GPtrArray *
pdf_engine_links (PdfEngine *engine, int page)
{
  if (engine->backend->links)
    return engine->backend->links (engine->data, page);
  return g_ptr_array_new ();
}

/* ---- pictures --------------------------------------------------------------------------------------------------- */

GBytes *
pdf_picture_render (GdkPixbuf *pixbuf, int full_width, int full_height, int x, int y, int width, int height,
                    gsize *stride)
{
  int pw = gdk_pixbuf_get_width (pixbuf), ph = gdk_pixbuf_get_height (pixbuf);
  int n;
  gboolean alpha = gdk_pixbuf_get_has_alpha (pixbuf);
  g_autoptr (GdkPixbuf) part = gdk_pixbuf_new (GDK_COLORSPACE_RGB, alpha, 8, width, height);
  int ps, out_stride = width * 4;
  const guint8 *src;
  guint8 *out;

  if (!part)
    return NULL;
  /* the part of the picture scaled to the full size, its pixels averaged where it shrinks */
  gdk_pixbuf_scale (pixbuf, part, 0, 0, width, height, -x, -y, (double) full_width / pw, (double) full_height / ph,
                    GDK_INTERP_BILINEAR);
  src = gdk_pixbuf_read_pixels (part);
  ps = gdk_pixbuf_get_rowstride (part);
  n = gdk_pixbuf_get_n_channels (part);
  out = g_malloc ((gsize) out_stride * height);
  /* 0xAARRGGBB words, as Qt gives a page (cairo's ARGB32), on white */
  for (int row = 0; row < height; row++)
    {
      const guint8 *s = src + (gsize) row * ps;
      guint32 *d = (guint32 *) (out + (gsize) row * out_stride);

      for (int col = 0; col < width; col++, s += n)
        {
          guint a = alpha ? s[3] : 255, white = 255 * (255 - a) + 127;

          *d++ = 0xff000000u | ((s[0] * a + white) / 255) << 16 | ((s[1] * a + white) / 255) << 8
                 | (s[2] * a + white) / 255;
        }
    }
  *stride = out_stride;
  return g_bytes_new_take (out, (gsize) out_stride * height);
}
