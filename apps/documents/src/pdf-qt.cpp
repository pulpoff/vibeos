/* pdf-qt: PDFs, the backend (pdf-backend.h) that speaks Qt: Qt PDF's QPdfDocument (PDFium inside), its bookmark and
 * link models, and QImage. No QCoreApplication: nothing here needs an event loop (a document in memory is read from a
 * QBuffer, which has all of it at once, so it loads at once as a file does). */
#include "pdf-backend.h"

#include <QtCore/QBuffer>
#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QUrl>
#include <QtGui/QImage>
#include <QtPdf/QPdfBookmarkModel>
#include <QtPdf/QPdfDocument>
#include <QtPdf/QPdfLinkModel>
#include <QtPdf/QPdfSelection>

typedef struct {
  QPdfDocument *doc;
  QBuffer *buffer;               /* a document in memory: its bytes, kept while the document reads them */
  GBytes *bytes;
} Engine;

#define ENGINE(data) (static_cast<Engine *> (data))

static char *
to_utf8 (const QString &s)
{
  QString t = s.trimmed ();

  return t.isEmpty () ? NULL : g_strdup (t.toUtf8 ().constData ());
}

gpointer
pdf_qt_open (const char *path, GBytes *bytes, const char *password, PdfEngineStatus *status)
{
  QPdfDocument *doc = new QPdfDocument (nullptr);
  QBuffer *buffer = NULL;
  QPdfDocument::Error error;

  if (password)
    doc->setPassword (QString::fromUtf8 (password));
  if (bytes)
    {
      gsize size;
      const char *data = static_cast<const char *> (g_bytes_get_data (bytes, &size));

      buffer = new QBuffer (static_cast<QObject *> (nullptr));
      buffer->setData (QByteArray::fromRawData (data, size));
      buffer->open (QIODevice::ReadOnly);
      doc->load (buffer);
      error = doc->status () == QPdfDocument::Status::Ready ? QPdfDocument::Error::None : doc->error ();
      if (error == QPdfDocument::Error::None && doc->status () != QPdfDocument::Status::Ready)
        error = QPdfDocument::Error::InvalidFileFormat;
    }
  else
    error = doc->load (QFile::decodeName (QByteArray (path)));
  switch (error)
    {
    case QPdfDocument::Error::None:
      *status = PDF_ENGINE_OK;
      break;
    case QPdfDocument::Error::FileNotFound:
      *status = PDF_ENGINE_NOT_FOUND;
      break;
    case QPdfDocument::Error::InvalidFileFormat:
      *status = PDF_ENGINE_NOT_PDF;
      break;
    case QPdfDocument::Error::IncorrectPassword:
      *status = PDF_ENGINE_PASSWORD;
      break;
    case QPdfDocument::Error::UnsupportedSecurityScheme:
      *status = PDF_ENGINE_UNSUPPORTED;
      break;
    default:
      *status = PDF_ENGINE_FAILED;
      break;
    }
  if (*status == PDF_ENGINE_OK && doc->pageCount () < 1)
    *status = PDF_ENGINE_NOT_PDF;
  if (*status != PDF_ENGINE_OK)
    {
      delete doc;
      delete buffer;
      return NULL;
    }
  Engine *engine = g_new0 (Engine, 1);
  engine->doc = doc;
  engine->buffer = buffer;
  engine->bytes = bytes ? g_bytes_ref (bytes) : NULL;
  return engine;
}

static void
qt_free (gpointer data)
{
  Engine *engine = ENGINE (data);

  delete engine->doc;
  delete engine->buffer;
  g_clear_pointer (&engine->bytes, g_bytes_unref);
  g_free (engine);
}

static int
qt_n_pages (gpointer data)
{
  return ENGINE (data)->doc->pageCount ();
}

static void
qt_page_size (gpointer data, int page, double *width, double *height)
{
  QSizeF size = ENGINE (data)->doc->pagePointSize (page);

  /* a page that says nothing of its size: A4 */
  *width = size.width () > 0 ? size.width () : 595;
  *height = size.height () > 0 ? size.height () : 842;
}

static char *
qt_page_label (gpointer data, int page)
{
  QString label = ENGINE (data)->doc->pageLabel (page);

  if (label.isEmpty () || label == QString::number (page + 1))
    return NULL;
  return to_utf8 (label);
}

static char *
qt_metadata (gpointer data, PdfMeta field)
{
  static const QPdfDocument::MetaDataField fields[] = {
    QPdfDocument::MetaDataField::Title, QPdfDocument::MetaDataField::Author, QPdfDocument::MetaDataField::Subject,
    QPdfDocument::MetaDataField::Keywords, QPdfDocument::MetaDataField::Creator,
    QPdfDocument::MetaDataField::Producer,
  };

  return to_utf8 (ENGINE (data)->doc->metaData (fields[field]).toString ());
}

static GDateTime *
qt_date (gpointer data, gboolean modified)
{
  QDateTime when = ENGINE (data)->doc->metaData (modified ? QPdfDocument::MetaDataField::ModificationDate
                                                   : QPdfDocument::MetaDataField::CreationDate).toDateTime ();

  if (!when.isValid ())
    return NULL;
  return g_date_time_new_from_unix_utc (when.toSecsSinceEpoch ());
}

static void
free_image (gpointer data)
{
  delete static_cast<QImage *> (data);
}

static GBytes *
qt_render (gpointer data, int page, int full_width, int full_height, int x, int y, int width, int height,
           gsize *stride)
{
  QPdfDocumentRenderOptions options;

  if (width < 1 || height < 1 || full_width < 1 || full_height < 1)
    return NULL;
  options.setRenderFlags (QPdfDocumentRenderOptions::RenderFlag::Annotations);
  if (x != 0 || y != 0 || width != full_width || height != full_height)
    {
      options.setScaledSize (QSize (full_width, full_height));
      options.setScaledClipRect (QRect (x, y, width, height));
    }
  QImage image = ENGINE (data)->doc->render (page, QSize (width, height), options);
  if (image.isNull ())
    return NULL;
  if (image.format () != QImage::Format_ARGB32_Premultiplied)
    image.convertTo (QImage::Format_ARGB32_Premultiplied);
  /* PDFium draws on a transparent picture: on paper, white shows where nothing is drawn (premultiplied, white behind
   * a pixel adds 255 - alpha to each channel) */
  for (int row = 0; row < image.height (); row++)
    {
      guint8 *p = image.scanLine (row);

      for (int col = 0; col < image.width (); col++, p += 4)
        if (p[3] != 255)
          {
            guint8 behind = 255 - p[3];

            p[0] += behind;
            p[1] += behind;
            p[2] += behind;
            p[3] = 255;
          }
    }
  QImage *kept = new QImage (std::move (image));
  *stride = kept->bytesPerLine ();
  return g_bytes_new_with_free_func (kept->constBits (), kept->sizeInBytes (), free_image, kept);
}

static gunichar *
qt_page_chars (gpointer data, int page, gsize *length)
{
  QString text = ENGINE (data)->doc->getAllText (page).text ();
  gsize n = text.size ();
  gunichar *chars = g_new0 (gunichar, n + 1);

  for (gsize i = 0; i < n; i++)
    {
      char16_t u = text.at (i).unicode ();

      if (QChar::isHighSurrogate (u) && i + 1 < n && QChar::isLowSurrogate (text.at (i + 1).unicode ()))
        {
          chars[i] = QChar::surrogateToUcs4 (u, text.at (i + 1).unicode ());
          chars[++i] = 0;
        }
      else if (QChar::isSurrogate (u))
        chars[i] = 0xFFFD;
      else
        chars[i] = u;
    }
  *length = n;
  return chars;
}

static char *
qt_page_text (gpointer data, int page)
{
  return g_strdup (ENGINE (data)->doc->getAllText (page).text ().toUtf8 ().constData ());
}

static GArray *
qt_text_rects (gpointer data, int page, int start, int length)
{
  GArray *rects = g_array_new (FALSE, FALSE, sizeof (PdfRect));
  QPdfSelection selection = ENGINE (data)->doc->getSelectionAtIndex (page, start, length);

  for (const QPolygonF &polygon : selection.bounds ())
    {
      QRectF r = polygon.boundingRect ();
      PdfRect rect = { r.x (), r.y (), r.width (), r.height () };

      if (r.width () > 0 && r.height () > 0)
        g_array_append_val (rects, rect);
    }
  return rects;
}

static void
outline_item_free (gpointer data)
{
  PdfOutlineItem *item = static_cast<PdfOutlineItem *> (data);

  g_free (item->title);
  g_free (item);
}

static void
outline_walk (QPdfBookmarkModel &model, const QModelIndex &parent, int level, GPtrArray *items)
{
  for (int row = 0; row < model.rowCount (parent); row++)
    {
      QModelIndex index = model.index (row, 0, parent);
      PdfOutlineItem *item = g_new0 (PdfOutlineItem, 1);
      QPointF where = model.data (index, int (QPdfBookmarkModel::Role::Location)).toPointF ();

      item->level = level;
      item->title = to_utf8 (model.data (index, int (QPdfBookmarkModel::Role::Title)).toString ());
      if (!item->title)
        item->title = g_strdup ("");
      item->page = model.data (index, int (QPdfBookmarkModel::Role::Page)).toInt ();
      item->y = where.y () > 0 ? where.y () : -1;
      g_ptr_array_add (items, item);
      if (level < 32)
        outline_walk (model, index, level + 1, items);
    }
}

static GPtrArray *
qt_outline (gpointer data)
{
  GPtrArray *items = g_ptr_array_new_with_free_func (outline_item_free);
  QPdfBookmarkModel model (nullptr);

  model.setDocument (ENGINE (data)->doc);
  outline_walk (model, QModelIndex (), 0, items);
  return items;
}

static void
link_free (gpointer data)
{
  PdfLink *link = static_cast<PdfLink *> (data);

  g_free (link->uri);
  g_free (link);
}

static GPtrArray *
qt_links (gpointer data, int page)
{
  GPtrArray *links = g_ptr_array_new_with_free_func (link_free);
  QPdfLinkModel model (nullptr);

  model.setDocument (ENGINE (data)->doc);
  model.setPage (page);
  for (int row = 0; row < model.rowCount (QModelIndex ()); row++)
    {
      QModelIndex index = model.index (row, 0);
      QRectF r = model.data (index, int (QPdfLinkModel::Role::Rectangle)).toRectF ();
      QUrl url = model.data (index, int (QPdfLinkModel::Role::Url)).toUrl ();
      PdfLink *link = g_new0 (PdfLink, 1);

      link->x = r.x ();
      link->y = r.y ();
      link->width = r.width ();
      link->height = r.height ();
      if (url.isValid () && !url.isEmpty ())
        {
          link->page = -1;
          link->uri = g_strdup (url.toString ().toUtf8 ().constData ());
        }
      else
        {
          QPointF where = model.data (index, int (QPdfLinkModel::Role::Location)).toPointF ();

          link->page = model.data (index, int (QPdfLinkModel::Role::Page)).toInt ();
          link->dest_y = where.y () > 0 ? where.y () : -1;
        }
      if (link->width <= 0 || link->height <= 0 || (!link->uri && link->page < 0))
        {
          link_free (link);
          continue;
        }
      g_ptr_array_add (links, link);
    }
  return links;
}

const PdfBackend pdf_qt_backend = {
  FALSE,
  qt_free,
  qt_n_pages,
  qt_page_size,
  qt_render,
  qt_page_label,
  qt_metadata,
  qt_date,
  qt_page_chars,
  qt_page_text,
  qt_text_rects,
  qt_outline,
  qt_links,
};
