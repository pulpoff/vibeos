/* pdf-mobi: a Kindle book (MOBI, AZW, AZW3: DRM-free) turned into the files of an EPUB, for MuPDF's EPUB reader.
 *
 * MuPDF reads only the old MOBI text compressed the PalmDOC way, as one long page with no contents. This reads both
 * kinds of book Amazon's format holds: MOBI 6 (HTML in one piece, split here into chapters at its page breaks, its
 * "filepos" links and pictures made ordinary ones) and KF8, the newer one inside an AZW3 file or after the MOBI 6
 * part of a "combo" file (the chapters put back together from their skeletons and fragments, their stylesheets,
 * pictures, fonts and "kindle:pos" links made files and links of the EPUB), compressed either way (PalmDOC or
 * Huffman/CDIC), with the contents from the book's NCX index, its title, author, language and cover.
 *
 * The files are those an EPUB's zip would hold: META-INF/container.xml, content.opf, toc.ncx, the chapters
 * (part0000.html, ...), their stylesheets (flow0001.css, ...) and resources (res00001.jpg, ...). Plain GLib (and
 * zlib's format through GIO, for fonts): no MuPDF here. Every offset and length read from the file is checked: a
 * damaged book is an error, never a read outside it. Written from the format as the MobileRead wiki describes it,
 * with foliate-js's reader (MIT) as the reference for KF8's indexes. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define PDF_MOBI_ERROR (pdf_mobi_error_quark ())
GQuark pdf_mobi_error_quark (void);

typedef enum {
  PDF_MOBI_ERROR_FORMAT,         /* not a Kindle book, or a damaged one */
  PDF_MOBI_ERROR_DRM,            /* protected (DRM): it cannot be read */
} PdfMobiError;

typedef struct {
  GHashTable *files;             /* name -> GBytes */
  char *title, *author, *language;
  GBytes *cover;                 /* the cover picture's file (JPEG, PNG, GIF), or NULL */
  gboolean kf8;                  /* it was the KF8 part that was read */
} PdfMobi;

/* TRUE when `head` (at least 68 bytes of a file) is a MOBI or PalmDOC book's */
gboolean  pdf_mobi_recognize (const guint8 *head, gsize length);
PdfMobi  *pdf_mobi_read      (const guint8 *data, gsize length, GError **error);
void      pdf_mobi_free      (PdfMobi *mobi);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (PdfMobi, pdf_mobi_free)

G_END_DECLS
