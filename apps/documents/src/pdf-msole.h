/* pdf-msole: an Office file of before 2007 (Word's .doc, Excel's .xls, PowerPoint's .ppt: OLE2 compound files) made an
 * HTML page by catdoc's tools, in a process of their own (they read the old formats in C; the reader is not in it),
 * with a time limit: catdoc (a document's text, its paragraphs), xls2csv (each sheet a table), catppt (the slides'
 * text). Only text: no pictures, no bold or italic, a table in Word as lines. The page as pdf-txt.c makes a text's (its
 * encoding, its language, right to left), a sheet as pdf-odf.c makes one. Without catdoc installed: not opened. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define PDF_MSOLE_ERROR (pdf_msole_error_quark ())
GQuark pdf_msole_error_quark (void);

typedef enum {
  PDF_MSOLE_ERROR_FORMAT,        /* not one of these, or damaged */
  PDF_MSOLE_ERROR_NO_READER,     /* catdoc is not installed */
} PdfMsoleError;

typedef enum {
  PDF_MSOLE_NONE,
  PDF_MSOLE_WORD,
  PDF_MSOLE_EXCEL,
  PDF_MSOLE_POWERPOINT,
} PdfMsoleKind;

/* an OLE2 compound file's first bytes */
gboolean      pdf_msole_recognize (const guint8 *head, gsize length);
/* what it is, by the streams in it ("WordDocument", "Workbook" ...), else by its name */
PdfMsoleKind  pdf_msole_kind      (const char *path);
/* the page; NULL with `error` set */
GBytes       *pdf_msole_to_html   (const char *path, GError **error);
/* a spreadsheet's CSV (sheets apart by a form feed, as xls2csv writes them) as tables, `title` the page's */
GBytes       *pdf_msole_csv_to_html (const char *csv, gsize length, const char *title);

G_END_DECLS
