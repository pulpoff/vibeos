/* The Text sheet: how a book's text looks (pdf-style.h), from the reader's menu. Its size (a step smaller or larger),
 * its font (the book's own, or one of the system's fonts that Settings offers and the language's letters are in), the
 * margins, the line spacing, justified or ragged paragraphs, hyphenation. Each change is kept at once (GSettings) and
 * the book is laid out again behind the sheet, on the same words. */
#pragma once

#include "pdf-shell.h"
#include "pdf-style.h"

G_BEGIN_DECLS

/* the sheet over the window `parent` is in */
void      pdf_text_sheet_present (PdfShell *shell, GtkWidget *parent);
/* the style the settings say (`font` the shell's own string: freed with `style_font`) */
void      pdf_text_style_read    (PdfShell *shell, PdfTextStyle *style, char **style_font);
/* the families of pdf_reader_fonts installed, with the letters of the user's language */
GPtrArray *pdf_text_fonts        (void);

G_END_DECLS
