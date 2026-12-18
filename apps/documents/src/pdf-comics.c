/* pdf-comics: comic book archives (pdf-backend.h). A CBZ is a zip of pictures, a CBR a RAR, a CB7 a 7-Zip and a CBT a
 * tar: the pages are the pictures in it, in the order of their paths as Files sorts names ("page 2" before "page 10"),
 * so that a book in folders by chapter keeps its chapters together. libarchive reads them (BSD-2-Clause), gdk-pixbuf decodes the pictures (JPEG, PNG,
 * GIF, WebP, TIFF, BMP: the loaders installed).
 *
 * Opening reads each picture's first bytes for its size; a page drawn reads its picture whole, and the last few are
 * kept decoded (a page is drawn whole, then in parts when zoomed). A picture's pixel is a point. */
#include "pdf-backend.h"

#include <archive.h>
#include <archive_entry.h>
#include <string.h>

/* a picture larger than this is not a page (and not read whole into memory) */
#define PICTURE_MAX (128 * 1024 * 1024)
/* its size is in its first bytes: no more are read for it when opening */
#define PROBE_MAX (1024 * 1024)
#define KEPT 3

typedef struct {
  char *name;
  char *key;                     /* for the order */
  int width, height;
} Picture;

typedef struct {
  char *path;
  GArray *pictures;              /* of Picture, in reading order */
  int kept_page[KEPT];
  GdkPixbuf *kept[KEPT];         /* the last pictures decoded, the newest first */
} Comics;

static void
picture_clear (gpointer data)
{
  Picture *p = data;

  g_free (p->name);
  g_free (p->key);
}

static struct archive *
archive_open (const char *path)
{
  struct archive *a = archive_read_new ();

  archive_read_support_filter_all (a);
  archive_read_support_format_zip (a);
  archive_read_support_format_rar (a);
  archive_read_support_format_rar5 (a);
  archive_read_support_format_7zip (a);
  archive_read_support_format_tar (a);
  if (archive_read_open_filename (a, path, 64 * 1024) != ARCHIVE_OK)
    {
      archive_read_free (a);
      return NULL;
    }
  return a;
}

/* a name that can be a page: a picture's, not hidden, not macOS's resource forks */
static gboolean
is_picture_name (const char *name)
{
  static const char *const ends[] = { ".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".tif", ".tiff", NULL };
  g_autofree char *lower = g_ascii_strdown (name, -1);
  const char *base = strrchr (lower, '/');

  base = base ? base + 1 : lower;
  if (base[0] == '.' || g_str_has_prefix (lower, "__macosx/") || strstr (lower, "/__macosx/"))
    return FALSE;
  for (guint i = 0; ends[i]; i++)
    if (g_str_has_suffix (lower, ends[i]))
      return TRUE;
  return FALSE;
}

static void
on_size_prepared (GdkPixbufLoader *loader, int width, int height, gpointer data)
{
  int *size = data;

  size[0] = width;
  size[1] = height;
}

/* the size of the picture the archive is at, from its first bytes */
static gboolean
probe (struct archive *a, int *width, int *height)
{
  g_autoptr (GdkPixbufLoader) loader = gdk_pixbuf_loader_new ();
  int size[2] = { 0, 0 };
  guint8 chunk[16 * 1024];
  la_ssize_t n;
  gsize read = 0;

  g_signal_connect (loader, "size-prepared", G_CALLBACK (on_size_prepared), size);
  while (size[0] == 0 && read < PROBE_MAX && (n = archive_read_data (a, chunk, sizeof chunk)) > 0)
    {
      read += n;
      if (!gdk_pixbuf_loader_write (loader, chunk, n, NULL))
        break;
    }
  gdk_pixbuf_loader_close (loader, NULL);
  *width = size[0];
  *height = size[1];
  return size[0] > 0 && size[1] > 0;
}

static int
picture_order (gconstpointer a, gconstpointer b)
{
  return strcmp (((const Picture *) a)->key, ((const Picture *) b)->key);
}

gpointer
pdf_comics_open (const char *path, PdfEngineStatus *status)
{
  struct archive *a = archive_open (path);
  struct archive_entry *entry;
  Comics *self;
  GArray *pictures;
  int r;

  if (!a)
    {
      *status = PDF_ENGINE_NOT_FOUND;
      return NULL;
    }
  pictures = g_array_new (FALSE, TRUE, sizeof (Picture));
  g_array_set_clear_func (pictures, picture_clear);
  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK || r == ARCHIVE_WARN)
    {
      const char *name = archive_entry_pathname_utf8 (entry);
      Picture p = { 0 };

      if (!name)
        name = archive_entry_pathname (entry);
      if (!name || archive_entry_filetype (entry) != AE_IFREG || !is_picture_name (name))
        continue;
      if (archive_entry_is_encrypted (entry))
        {
          g_array_unref (pictures);
          archive_read_free (a);
          *status = PDF_ENGINE_UNSUPPORTED;
          return NULL;
        }
      if (archive_entry_size_is_set (entry) && archive_entry_size (entry) > PICTURE_MAX)
        continue;
      if (!probe (a, &p.width, &p.height))
        continue;
      p.name = g_strdup (name);
      p.key = g_utf8_collate_key_for_filename (name, -1);
      g_array_append_val (pictures, p);
    }
  archive_read_free (a);
  if (pictures->len == 0)
    {
      g_array_unref (pictures);
      *status = PDF_ENGINE_NOT_PDF;
      return NULL;
    }
  g_array_sort (pictures, picture_order);
  self = g_new0 (Comics, 1);
  self->path = g_strdup (path);
  self->pictures = pictures;
  for (int i = 0; i < KEPT; i++)
    self->kept_page[i] = -1;
  *status = PDF_ENGINE_OK;
  return self;
}

static void
comics_free (gpointer data)
{
  Comics *self = data;

  for (int i = 0; i < KEPT; i++)
    g_clear_object (&self->kept[i]);
  g_array_unref (self->pictures);
  g_free (self->path);
  g_free (self);
}

static int
comics_n_pages (gpointer data)
{
  return ((Comics *) data)->pictures->len;
}

static void
comics_page_size (gpointer data, int page, double *width, double *height)
{
  Picture *p = &g_array_index (((Comics *) data)->pictures, Picture, page);

  *width = p->width;
  *height = p->height;
}

/* page's picture, decoded: from the archive again (its entries come in its own order, read on to the one wanted) */
static GdkPixbuf *
decode (Comics *self, int page)
{
  const char *name = g_array_index (self->pictures, Picture, page).name;
  struct archive *a = archive_open (self->path);
  struct archive_entry *entry;
  GdkPixbuf *pixbuf = NULL;
  int r;

  if (!a)
    return NULL;
  while ((r = archive_read_next_header (a, &entry)) == ARCHIVE_OK || r == ARCHIVE_WARN)
    {
      const char *n = archive_entry_pathname_utf8 (entry);

      if (!n)
        n = archive_entry_pathname (entry);
      if (g_strcmp0 (n, name) == 0)
        {
          g_autoptr (GdkPixbufLoader) loader = gdk_pixbuf_loader_new ();
          guint8 chunk[64 * 1024];
          la_ssize_t got;
          gsize read = 0;
          gboolean ok = TRUE;

          while (ok && (got = archive_read_data (a, chunk, sizeof chunk)) > 0 && (read += got) <= PICTURE_MAX)
            ok = gdk_pixbuf_loader_write (loader, chunk, got, NULL);
          if (gdk_pixbuf_loader_close (loader, NULL) && ok && gdk_pixbuf_loader_get_pixbuf (loader))
            pixbuf = g_object_ref (gdk_pixbuf_loader_get_pixbuf (loader));
          break;
        }
    }
  archive_read_free (a);
  return pixbuf;
}

static GdkPixbuf *
picture (Comics *self, int page)
{
  GdkPixbuf *pixbuf;
  int at = KEPT - 1;

  for (int i = 0; i < KEPT; i++)
    if (self->kept_page[i] == page)
      {
        at = i;
        break;
      }
  if (self->kept_page[at] == page)
    pixbuf = self->kept[at];
  else
    {
      if (!(pixbuf = decode (self, page)))
        return NULL;
      g_clear_object (&self->kept[at]);
    }
  /* to the front */
  memmove (self->kept + 1, self->kept, at * sizeof self->kept[0]);
  memmove (self->kept_page + 1, self->kept_page, at * sizeof self->kept_page[0]);
  self->kept[0] = pixbuf;
  self->kept_page[0] = page;
  return pixbuf;
}

static GBytes *
comics_render (gpointer data, int page, int full_width, int full_height, int x, int y, int width, int height,
               gsize *stride)
{
  GdkPixbuf *pixbuf = picture (data, page);

  return pixbuf ? pdf_picture_render (pixbuf, full_width, full_height, x, y, width, height, stride) : NULL;
}

const PdfBackend pdf_comics_backend = {
  .pictures = TRUE,
  .free = comics_free,
  .n_pages = comics_n_pages,
  .page_size = comics_page_size,
  .render = comics_render,
};
