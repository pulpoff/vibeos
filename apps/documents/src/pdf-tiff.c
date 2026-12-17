/* pdf-tiff: TIFF files (pdf-backend.h), every page of them (a scanned or faxed document is one file of many pages),
 * through libtiff. A page's size comes from its pixels and its resolution, so that a fax's pages, finer one way than
 * the other, keep their shape; without a resolution a pixel is a point. A page drawn is read whole, as libtiff's
 * RGBA interface gives it (any photometric, bit depth or compression it knows); the last one is kept. */
#include "pdf-backend.h"

#include <tiffio.h>

/* pages larger than this are not read (a 100-megapixel page is 400 MB decoded) */
#define PIXELS_MAX (100 * 1000 * 1000)

typedef struct {
  TIFF *tiff;
  int n_pages;
  double *sizes;                 /* width and height of each page, in points */
  int kept_page;
  GdkPixbuf *kept;
} Tiff;

static void
quiet (const char *module, const char *format, va_list args)
{
  g_autofree char *message = g_strdup_vprintf (format, args);

  g_debug ("libtiff: %s: %s", module ? module : "", message);
}

/* the page's resolution, in pixels to the point, or 1 */
static double
per_point (TIFF *tiff, ttag_t tag)
{
  float resolution = 0;
  guint16 unit = RESUNIT_INCH;
  double dpi;

  if (!TIFFGetField (tiff, tag, &resolution) || resolution <= 0)
    return 1;
  TIFFGetFieldDefaulted (tiff, TIFFTAG_RESOLUTIONUNIT, &unit);
  if (unit == RESUNIT_NONE)
    return 1;
  dpi = unit == RESUNIT_CENTIMETER ? resolution * 2.54 : resolution;
  /* nonsense (or a resolution of 1): pixels */
  return dpi >= 20 && dpi <= 9600 ? dpi / 72 : 1;
}

gpointer
pdf_tiff_open (const char *path, PdfEngineStatus *status)
{
  Tiff *self;
  TIFF *tiff;
  int n;

  TIFFSetWarningHandler (quiet);
  TIFFSetErrorHandler (quiet);
  if (!(tiff = TIFFOpen (path, "r")))
    {
      *status = PDF_ENGINE_NOT_PDF;
      return NULL;
    }
  n = TIFFNumberOfDirectories (tiff);
  if (n < 1)
    {
      TIFFClose (tiff);
      *status = PDF_ENGINE_NOT_PDF;
      return NULL;
    }
  self = g_new0 (Tiff, 1);
  self->tiff = tiff;
  self->n_pages = n;
  self->sizes = g_new0 (double, 2 * n);
  self->kept_page = -1;
  for (int i = 0; i < n; i++)
    {
      guint32 w = 0, h = 0;

      if (TIFFSetDirectory (tiff, i))
        {
          TIFFGetField (tiff, TIFFTAG_IMAGEWIDTH, &w);
          TIFFGetField (tiff, TIFFTAG_IMAGELENGTH, &h);
        }
      /* a page that cannot be read: a blank one, the size of the first */
      self->sizes[2 * i] = w > 0 ? w / per_point (tiff, TIFFTAG_XRESOLUTION) : i > 0 ? self->sizes[0] : 595;
      self->sizes[2 * i + 1] = h > 0 ? h / per_point (tiff, TIFFTAG_YRESOLUTION) : i > 0 ? self->sizes[1] : 842;
    }
  *status = PDF_ENGINE_OK;
  return self;
}

static void
tiff_free (gpointer data)
{
  Tiff *self = data;

  TIFFClose (self->tiff);
  g_clear_object (&self->kept);
  g_free (self->sizes);
  g_free (self);
}

static int
tiff_n_pages (gpointer data)
{
  return ((Tiff *) data)->n_pages;
}

static void
tiff_page_size (gpointer data, int page, double *width, double *height)
{
  Tiff *self = data;

  *width = self->sizes[2 * page];
  *height = self->sizes[2 * page + 1];
}

/* page, as RGB on white (libtiff's alpha is premultiplied: white behind adds 255 - alpha) */
static GdkPixbuf *
decode (Tiff *self, int page)
{
  guint32 w = 0, h = 0, *raster;
  GdkPixbuf *pixbuf;
  guint8 *pixels;
  int stride;

  if (!TIFFSetDirectory (self->tiff, page) || !TIFFGetField (self->tiff, TIFFTAG_IMAGEWIDTH, &w)
      || !TIFFGetField (self->tiff, TIFFTAG_IMAGELENGTH, &h) || w == 0 || h == 0 || (guint64) w * h > PIXELS_MAX)
    return NULL;
  raster = g_try_new (guint32, (gsize) w * h);
  if (!raster)
    return NULL;
  if (!TIFFReadRGBAImageOriented (self->tiff, w, h, raster, ORIENTATION_TOPLEFT, 0)
      || !(pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, w, h)))
    {
      g_free (raster);
      return NULL;
    }
  pixels = gdk_pixbuf_get_pixels (pixbuf);
  stride = gdk_pixbuf_get_rowstride (pixbuf);
  for (guint32 row = 0; row < h; row++)
    {
      const guint32 *s = raster + (gsize) row * w;
      guint8 *d = pixels + (gsize) row * stride;

      for (guint32 col = 0; col < w; col++, s++, d += 3)
        {
          guint behind = 255 - TIFFGetA (*s);

          d[0] = MIN (TIFFGetR (*s) + behind, 255);
          d[1] = MIN (TIFFGetG (*s) + behind, 255);
          d[2] = MIN (TIFFGetB (*s) + behind, 255);
        }
    }
  g_free (raster);
  return pixbuf;
}

static GBytes *
tiff_render (gpointer data, int page, int full_width, int full_height, int x, int y, int width, int height,
             gsize *stride)
{
  Tiff *self = data;

  if (self->kept_page != page)
    {
      g_clear_object (&self->kept);
      self->kept = decode (self, page);
      self->kept_page = self->kept ? page : -1;
    }
  if (!self->kept)
    return NULL;
  return pdf_picture_render (self->kept, full_width, full_height, x, y, width, height, stride);
}

const PdfBackend pdf_tiff_backend = {
  .pictures = TRUE,
  .free = tiff_free,
  .n_pages = tiff_n_pages,
  .page_size = tiff_page_size,
  .render = tiff_render,
};
