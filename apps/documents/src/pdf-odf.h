/* pdf-odf: an OpenDocument file made an HTML page for MuPDF to lay out as a book's, as pdf-txt.c makes a text file
 * one: ODT (a text), ODS (a spreadsheet: a table for each sheet with something in it), ODP (a presentation: a page
 * for each slide, its text and pictures in their order), and their flat forms (FODT, FODS, FODP: one XML file).
 *
 * What the page keeps: headings (their levels, for the contents), paragraphs, their alignment, indents and page
 * breaks, bold, italic, underlined, struck out, raised and lowered text, sizes relative to the document's own, lists
 * (numbered or not, nested), tables (spans, repeated cells and rows, a spreadsheet's numbers to the right), links,
 * bookmarks, footnotes and endnotes (at the end), pictures (PNG, JPEG, GIF, BMP, TIFF; their width a share of the
 * page's), the language (MuPDF hyphenates by it) and right-to-left paragraphs; the title and author from meta.xml.
 * What it leaves out: fonts and colours (the reader's own), headers and footers, comments, tracked deletions, hidden
 * text, speaker notes, charts and formulas (no picture of them that MuPDF draws), frames' positions.
 *
 * GLib's XML parser and libarchive: no library of the format. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define PDF_ODF_MAX (256 * 1024 * 1024)  /* a file, and its parts unpacked, read at most this long */

typedef struct {
  GBytes *html;                  /* the page */
  GHashTable *files;             /* its pictures, by the names the page gives them: name -> GBytes */
  char *title, *author, *language;
} PdfOdf;

/* the first bytes of a flat OpenDocument file (FODT, FODS, FODP) */
gboolean  pdf_odf_is_flat (const guint8 *head, gsize length);
/* a zip's "mimetype" says a kind this reads (a text, a spreadsheet, a presentation, or a template of one) */
gboolean  pdf_odf_is_readable_type (const char *mimetype);
/* the file at `path`, zipped or flat; NULL with `error` set when it is none of these, or damaged */
PdfOdf   *pdf_odf_read    (const char *path, GError **error);
/* the page of the parts given (the zip's content.xml, styles.xml, meta.xml, or one flat file as `content`; `files`
 * its pictures, name -> GBytes, kept): for pdf_odf_read and the tests */
PdfOdf   *pdf_odf_convert (GBytes *content, GBytes *styles, GBytes *meta, GHashTable *files, GError **error);
void      pdf_odf_free    (PdfOdf *odf);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (PdfOdf, pdf_odf_free)

G_END_DECLS
