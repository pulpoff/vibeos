/* PdfReader: a document being read. The pages (PdfView) under a bar that a tap hides, with the screen's status bar
 * (full screen) and the page number; the search in the bar's place; the contents and bookmarks in a sheet on a phone,
 * in a pane beside the pages on a tablet on its side; Text view, Go to page, Properties, a link's question. Where the
 * reader is, is kept in the recent files as it moves. The layout follows the window: two pages side by side on a wide
 * one, and the same page and line after a turn or a resize. */
#pragma once

#include "pdf-doc.h"
#include "pdf-shell.h"
#include "pdf-view.h"

G_BEGIN_DECLS

#define PDF_TYPE_READER (pdf_reader_get_type ())
G_DECLARE_FINAL_TYPE (PdfReader, pdf_reader, PDF, READER, GtkWidget)

/* `doc` loaded; `place` where to start (NULL: the first page) */
GtkWidget *pdf_reader_new          (PdfShell *shell, PdfDoc *doc, const char *uri, const char *name,
                                    const PdfPlace *place);
PdfView   *pdf_reader_get_view     (PdfReader *self);
const char *pdf_reader_get_uri     (PdfReader *self);
/* Back: the search closes, full screen ends, the document closes, in that order; FALSE when nothing was left */
gboolean   pdf_reader_back         (PdfReader *self);
/* for the tests: the search run as if typed, the contents shown, full screen */
void       pdf_reader_search       (PdfReader *self, const char *text);
gboolean   pdf_reader_is_searching (PdfReader *self);
int        pdf_reader_count_hits   (PdfReader *self);
gboolean   pdf_reader_search_done  (PdfReader *self);
void       pdf_reader_show_contents (PdfReader *self);
void       pdf_reader_set_immersive (PdfReader *self, gboolean immersive);
gboolean   pdf_reader_get_immersive (PdfReader *self);
gboolean   pdf_reader_contents_docked (PdfReader *self);
/* the place kept now, in the recent files */
void       pdf_reader_keep_place   (PdfReader *self);

G_END_DECLS
