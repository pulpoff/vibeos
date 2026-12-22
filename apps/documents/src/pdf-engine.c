/* pdf-engine: see pdf-engine.h. The file's first bytes choose the backend (pdf-backend.h); the rest is passed on. */
#include "pdf-backend.h"

#include <archive.h>
#include <archive_entry.h>
#include <string.h>

#include "pdf-mobi.h"
#include "pdf-msole.h"
#include "pdf-odf.h"
#include "pdf-txt.h"

/* a compressed PDF, a Kindle book, a FictionBook is read whole into memory: no more than this */
#define UNPACKED_MAX (512 * 1024 * 1024)
#define BOOK_MAX     (256 * 1024 * 1024)

const char *const pdf_reader_fonts[] = { "Google Sans Flex", "Adwaita Sans", "DejaVu Sans", "Nimbus Sans",
                                         "URW Gothic", "Quicksand", "DejaVu Serif", "C059", "P052", "URW Bookman",
                                         NULL };

struct _PdfEngine {
  const PdfBackend *backend;
  gpointer data;
  char *path;
};

typedef enum {
  KIND_PDF,
  KIND_PACKED,                   /* gzip, bzip2 or xz: a PDF inside, perhaps */
  KIND_TIFF,
  KIND_ZIP,                      /* an EPUB, a Word file, an OpenDocument file, XPS, an FBZ, or a comic book */
  KIND_ODF,                      /* a flat OpenDocument file (FODT, FODS, FODP) */
  KIND_MSOLE,                    /* a Word, Excel or PowerPoint file of before 2007 */
  KIND_ARCHIVE,                  /* RAR, 7-Zip, tar: a comic book */
  KIND_MOBI,                     /* a Kindle book */
  KIND_FB2,
  KIND_TEXT,
  KIND_OTHER,                    /* MuPDF's to know (by its contents, or its name: Markdown, SVG, HTML ...) */
} Kind;

static gboolean
starts (const guint8 *head, gsize length, gsize at, const char *magic, gsize n)
{
  return length >= at + n && memcmp (head + at, magic, n) == 0;
}

static gboolean
has_suffix (const char *path, const char *const *suffixes)
{
  g_autofree char *lower = g_ascii_strdown (path ? path : "", -1);

  for (const char *const *s = suffixes; *s; s++)
    if (g_str_has_suffix (lower, *s))
      return TRUE;
  return FALSE;
}

static Kind
kind_of (const guint8 *head, gsize length, const char *path)
{
  static const char *const pdf_names[] = { ".pdf", ".ai", NULL };
  g_autofree char *base = path ? g_path_get_basename (path) : NULL;

  /* the header in the first kilobyte, as Acrobat finds it */
  for (gsize i = 0; i + 5 <= MIN (length, 1024); i++)
    if (memcmp (head + i, "%PDF-", 5) == 0)
      return KIND_PDF;
  if (starts (head, length, 0, "\x1f\x8b", 2) || starts (head, length, 0, "BZh", 3)
      || starts (head, length, 0, "\xfd" "7zXZ\0", 6))
    return KIND_PACKED;
  if (starts (head, length, 0, "II*\0", 4) || starts (head, length, 0, "MM\0*", 4)
      || starts (head, length, 0, "II+\0", 4) || starts (head, length, 0, "MM\0+", 4))
    return KIND_TIFF;
  if (starts (head, length, 0, "PK\3\4", 4))
    return KIND_ZIP;
  if (starts (head, length, 0, "Rar!\x1a\x07", 6) || starts (head, length, 0, "7z\xbc\xaf\x27\x1c", 6)
      || starts (head, length, 257, "ustar", 5))
    return KIND_ARCHIVE;
  if (pdf_msole_recognize (head, length))
    return KIND_MSOLE;
  if (pdf_mobi_recognize (head, length))
    return KIND_MOBI;
  if (pdf_odf_is_flat (head, length))
    return KIND_ODF;
  if (g_strstr_len ((const char *) head, MIN (length, 1024), "<FictionBook"))
    return KIND_FB2;
  /* a name that says text; or none at all (a README) and text in it */
  if (pdf_txt_is_text_name (base, NULL) || (base && !strchr (base, '.') && pdf_txt_looks_like_text (head, length)))
    return KIND_TEXT;
  /* a damaged PDF is MuPDF's to try to repair, or to refuse */
  if (has_suffix (path, pdf_names))
    return KIND_PDF;
  return KIND_OTHER;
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

/* what a zip file is, by what is in it; an FBZ's book read out into `*fb2` */
typedef enum {
  ZIP_COMICS,
  ZIP_EPUB,
  ZIP_XPS,
  ZIP_WORD,
  ZIP_EXCEL,
  ZIP_POWERPOINT,
  ZIP_FBZ,
  ZIP_ODF,                       /* an OpenDocument text, spreadsheet or presentation */
  ZIP_OTHER,                     /* an OpenDocument drawing or formula, a jar ...: nothing this reads */
} ZipKind;

static ZipKind
zip_kind (const char *path, GBytes **fb2)
{
  struct archive *a = archive_read_new ();
  struct archive_entry *entry;
  ZipKind kind = ZIP_COMICS;
  gboolean types = FALSE, word = FALSE, excel = FALSE, powerpoint = FALSE, xps = FALSE, opendocument = FALSE;
  gboolean readable = FALSE;
  char *fb2_name = NULL;

  archive_read_support_format_zip (a);
  if (archive_read_open_filename (a, path, 64 * 1024) != ARCHIVE_OK)
    {
      archive_read_free (a);
      return ZIP_COMICS;
    }
  while (archive_read_next_header (a, &entry) == ARCHIVE_OK)
    {
      const char *name = archive_entry_pathname (entry);

      if (!name)
        continue;
      if (g_str_equal (name, "mimetype"))
        {
          char type[128] = "";
          la_ssize_t n = archive_read_data (a, type, sizeof type - 1);

          type[MAX (n, 0)] = 0;
          g_strstrip (type);
          if (g_str_equal (type, "application/epub+zip"))
            kind = ZIP_EPUB;
          else if (g_str_has_prefix (type, "application/vnd.oasis.opendocument"))
            {
              opendocument = TRUE;
              readable = pdf_odf_is_readable_type (type);
            }
        }
      else if (g_str_equal (name, "META-INF/container.xml") && kind == ZIP_COMICS)
        kind = ZIP_EPUB;
      else if (g_str_equal (name, "[Content_Types].xml"))
        types = TRUE;
      else if (g_str_equal (name, "word/document.xml"))
        word = TRUE;
      else if (g_str_equal (name, "xl/workbook.xml"))
        excel = TRUE;
      else if (g_str_equal (name, "ppt/presentation.xml"))
        powerpoint = TRUE;
      else if (g_str_has_suffix (name, ".fdseq") || g_str_has_suffix (name, ".fpage"))
        xps = TRUE;
      else if (!fb2_name && g_str_has_suffix (name, ".fb2") && archive_entry_size (entry) < BOOK_MAX)
        {
          GByteArray *out = g_byte_array_new ();
          guint8 chunk[64 * 1024];
          la_ssize_t n;

          fb2_name = g_strdup (name);
          while ((n = archive_read_data (a, chunk, sizeof chunk)) > 0 && out->len + n <= BOOK_MAX)
            g_byte_array_append (out, chunk, n);
          *fb2 = g_byte_array_free_to_bytes (out);
        }
    }
  archive_read_free (a);
  if (kind == ZIP_EPUB)
    ;
  else if (opendocument)
    kind = readable ? ZIP_ODF : ZIP_OTHER;
  else if (xps)
    kind = ZIP_XPS;
  else if (types && word)
    kind = ZIP_WORD;
  else if (types && excel)
    kind = ZIP_EXCEL;
  else if (types && powerpoint)
    kind = ZIP_POWERPOINT;
  else if (fb2_name)
    kind = ZIP_FBZ;
  if (kind != ZIP_FBZ && *fb2)
    g_clear_pointer (fb2, g_bytes_unref);
  g_free (fb2_name);
  return kind;
}

static GBytes *
read_whole (const char *path, gsize max)
{
  g_autoptr (GMappedFile) map = g_mapped_file_new (path, FALSE, NULL);

  if (!map || g_mapped_file_get_length (map) > max)
    return NULL;
  return g_mapped_file_get_bytes (map);
}

static gpointer
open_mupdf (const char *path, Kind kind, ZipKind zip, GBytes *fb2, const char *password, PdfEngineStatus *status)
{
  PdfSource source = { .path = path };
  g_autoptr (GBytes) bytes = NULL;
  g_autoptr (PdfMobi) mobi = NULL;
  g_autoptr (PdfOdf) odf = NULL;
  g_autoptr (GError) error = NULL;

  if (kind == KIND_ODF || (kind == KIND_ZIP && zip == ZIP_ODF))
    {
      if (!(odf = pdf_odf_read (path, &error)))
        {
          g_debug ("pdf: %s: %s", path, error->message);
          *status = PDF_ENGINE_NOT_PDF;
          return NULL;
        }
      /* its pictures by the names the page gives them */
      source.bytes = odf->html;
      source.files = g_hash_table_size (odf->files) ? odf->files : NULL;
      source.title = odf->title;
      source.author = odf->author;
      source.magic = "text/html";
      return pdf_mupdf_open (&source, password, status);
    }
  switch (kind)
    {
    case KIND_PDF:
      source.magic = "application/pdf";
      break;
    case KIND_PACKED:
      {
        gsize length;
        gconstpointer inner;

        bytes = unpack (path);
        inner = bytes ? g_bytes_get_data (bytes, &length) : NULL;
        if (!inner || kind_of (inner, MIN (length, 1024), NULL) != KIND_PDF)
          {
            *status = PDF_ENGINE_NOT_PDF;
            return NULL;
          }
        source.bytes = bytes;
        source.magic = "application/pdf";
        break;
      }
    case KIND_MOBI:
      {
        gsize length;
        gconstpointer data;

        if (!(bytes = read_whole (path, BOOK_MAX)))
          {
            *status = PDF_ENGINE_NOT_FOUND;
            return NULL;
          }
        data = g_bytes_get_data (bytes, &length);
        if (!(mobi = pdf_mobi_read (data, length, &error)))
          {
            g_debug ("pdf: %s: %s", path, error->message);
            *status = g_error_matches (error, PDF_MOBI_ERROR, PDF_MOBI_ERROR_DRM) ? PDF_ENGINE_UNSUPPORTED
                                                                                    : PDF_ENGINE_NOT_PDF;
            return NULL;
          }
        source.files = mobi->files;
        source.cover = mobi->cover;
        source.title = mobi->title;
        source.author = mobi->author;
        source.magic = "application/epub+zip";
        break;
      }
    case KIND_FB2:
      if (!(bytes = read_whole (path, BOOK_MAX)))
        {
          *status = PDF_ENGINE_NOT_FOUND;
          return NULL;
        }
      source.bytes = bytes;
      source.magic = "application/x-fictionbook+xml";
      break;
    case KIND_TEXT:
      {
        gsize length;
        gconstpointer data;

        if (!(bytes = read_whole (path, PDF_TXT_MAX)))
          {
            *status = g_file_test (path, G_FILE_TEST_IS_REGULAR) ? PDF_ENGINE_NOT_PDF : PDF_ENGINE_NOT_FOUND;
            return NULL;
          }
        data = g_bytes_get_data (bytes, &length);
        g_autoptr (GBytes) html = pdf_txt_to_html (data, length, path, &error);
        if (!html)
          {
            *status = PDF_ENGINE_NOT_PDF;
            return NULL;
          }
        g_bytes_unref (bytes);
        bytes = g_steal_pointer (&html);
        source.bytes = bytes;
        source.magic = "text/html";
        break;
      }
    case KIND_MSOLE:
      if (!(bytes = pdf_msole_to_html (path, &error)))
        {
          g_debug ("pdf: %s: %s", path, error->message);
          *status = g_error_matches (error, PDF_MSOLE_ERROR, PDF_MSOLE_ERROR_NO_READER) ? PDF_ENGINE_UNSUPPORTED
                                                                                         : PDF_ENGINE_NOT_PDF;
          return NULL;
        }
      source.bytes = bytes;
      source.magic = "text/html";
      break;
    case KIND_ZIP:
      switch (zip)
        {
        case ZIP_EPUB:
          source.magic = "application/epub+zip";
          break;
        case ZIP_XPS:
          source.magic = "application/vnd.ms-xpsdocument";
          break;
        case ZIP_WORD:
          source.magic = "application/vnd.openxmlformats-officedocument.wordprocessingml.document";
          break;
        case ZIP_EXCEL:
          source.magic = "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet";
          break;
        case ZIP_POWERPOINT:
          source.magic = "application/vnd.openxmlformats-officedocument.presentationml.presentation";
          break;
        case ZIP_FBZ:
          source.bytes = fb2;
          source.magic = "application/x-fictionbook+xml";
          break;
        default:
          *status = PDF_ENGINE_NOT_PDF;
          return NULL;
        }
      break;
    default:
      /* MuPDF knows it by its contents, or by its name */
      source.magic = path;
      break;
    }
  return pdf_mupdf_open (&source, password, status);
}

PdfEngine *
pdf_engine_open (const char *path, const char *password, PdfEngineStatus *status)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GFileInputStream) in = g_file_read (file, NULL, NULL);
  guint8 head[1024];
  gsize length = 0;
  const PdfBackend *backend = &pdf_mupdf_backend;
  gpointer data = NULL;
  PdfEngine *engine;
  Kind kind;
  ZipKind zip = ZIP_OTHER;
  g_autoptr (GBytes) fb2 = NULL;

  if (!in || !g_input_stream_read_all (G_INPUT_STREAM (in), head, sizeof head, &length, NULL, NULL))
    {
      *status = PDF_ENGINE_NOT_FOUND;
      return NULL;
    }
  g_input_stream_close (G_INPUT_STREAM (in), NULL, NULL);
  kind = kind_of (head, length, path);
  /* a zip of pictures (or of anything else MuPDF does not know) is a comic book */
  if (kind == KIND_ZIP && (zip = zip_kind (path, &fb2)) == ZIP_COMICS)
    kind = KIND_ARCHIVE;
  switch (kind)
    {
    case KIND_TIFF:
      backend = &pdf_tiff_backend;
      data = pdf_tiff_open (path, status);
      break;
    case KIND_ARCHIVE:
      backend = &pdf_comics_backend;
      data = pdf_comics_open (path, status);
      break;
    default:
      data = open_mupdf (path, kind, zip, fb2, password, status);
      break;
    }
  if (!data)
    return NULL;
  engine = g_new0 (PdfEngine, 1);
  engine->backend = backend;
  engine->data = data;
  engine->path = g_strdup (path);
  return engine;
}

void
pdf_engine_free (PdfEngine *engine)
{
  if (!engine)
    return;
  engine->backend->free (engine->data);
  g_free (engine->path);
  g_free (engine);
}

gboolean
pdf_engine_is_pictures (PdfEngine *engine)
{
  return engine->backend->pictures;
}

gboolean
pdf_engine_is_reflowable (PdfEngine *engine)
{
  return engine->backend->reflowable && engine->backend->reflowable (engine->data);
}

gboolean
pdf_engine_is_right_to_left (PdfEngine *engine)
{
  return engine->backend->right_to_left && engine->backend->right_to_left (engine->data);
}

void
pdf_engine_layout (PdfEngine *engine, const PdfReflow *reflow)
{
  if (engine->backend->layout && pdf_engine_is_reflowable (engine))
    engine->backend->layout (engine->data, reflow);
}

GArray *
pdf_engine_chapters (PdfEngine *engine)
{
  GArray *first;
  int zero = 0;

  if (engine->backend->chapters && pdf_engine_is_reflowable (engine))
    return engine->backend->chapters (engine->data);
  first = g_array_new (FALSE, FALSE, sizeof (int));
  g_array_append_val (first, zero);
  return first;
}

GBytes *
pdf_engine_render_cover (PdfEngine *engine, int width, int *height, gsize *stride)
{
  g_autoptr (GBytes) file = engine->backend->cover ? engine->backend->cover (engine->data, engine->path) : NULL;
  g_autoptr (GdkPixbufLoader) loader = NULL;
  GdkPixbuf *pixbuf;
  gsize size;
  const guint8 *data;
  int pw, ph;

  if (!file || width < 1)
    return NULL;
  data = g_bytes_get_data (file, &size);
  loader = gdk_pixbuf_loader_new ();
  if (!gdk_pixbuf_loader_write (loader, data, size, NULL) | !gdk_pixbuf_loader_close (loader, NULL))
    return NULL;
  pixbuf = gdk_pixbuf_loader_get_pixbuf (loader);
  if (!pixbuf || (pw = gdk_pixbuf_get_width (pixbuf)) < 1 || (ph = gdk_pixbuf_get_height (pixbuf)) < 1)
    return NULL;
  *height = MAX (1, (int) ((double) width * ph / pw + 0.5));
  return pdf_picture_render (pixbuf, width, *height, 0, 0, width, *height, stride);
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
  /* 0xAARRGGBB words (cairo's ARGB32), as a page is drawn, on white */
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
