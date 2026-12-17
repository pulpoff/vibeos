/* PdfLibrary: the first page. The file read last, to go on with ("Continue reading": its cover, where it was left);
 * the files read lately, each with its cover, its page and when it was read, to open again or take off the list
 * (with Undo); the PDFs in Documents and Download; and Open, which asks for a file. On a narrow window the files are
 * rows; on a wide one (a tablet, a phone on its side) they are covers in a grid, as many across as fit. */
#pragma once

#include "pdf-shell.h"

G_BEGIN_DECLS

#define PDF_TYPE_LIBRARY (pdf_library_get_type ())
G_DECLARE_FINAL_TYPE (PdfLibrary, pdf_library, PDF, LIBRARY, GtkWidget)

GtkWidget *pdf_library_new     (PdfShell *shell);
/* shows the recent files again (after one was read, a setting changed) */
void       pdf_library_refresh (PdfLibrary *self);
/* the file chooser, for Open */
void       pdf_library_choose  (PdfLibrary *self);
/* the PDFs found on the phone so far (for the tests): the scan is over when `done` */
guint      pdf_library_count_found (PdfLibrary *self, gboolean *done);

G_END_DECLS
