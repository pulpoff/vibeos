/* pdf-style: how a book's text looks in the reader (its settings: the Text sheet's, kept in GSettings), made the style
 * sheet MuPDF lays the book out with over the book's own (PdfReflow's css), and the page it is laid out to in a view.
 *
 * The reader's choices win over the book's (they are !important): the font, the line spacing, justified or ragged
 * paragraphs, hyphenation; the margins are the page's own (@page), the book's body margins dropped. The book's own
 * font stays where none is chosen; a monospaced passage (code) keeps a monospaced font. Plain C: no GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define PDF_STYLE_MIN_SIZE      12
#define PDF_STYLE_MAX_SIZE      40
#define PDF_STYLE_DEFAULT_SIZE  18

typedef enum {
  PDF_MARGINS_NARROW,
  PDF_MARGINS_NORMAL,
  PDF_MARGINS_WIDE,
} PdfMargins;

typedef enum {
  PDF_SPACING_COMPACT,
  PDF_SPACING_NORMAL,
  PDF_SPACING_RELAXED,
  PDF_SPACING_LOOSE,
} PdfSpacing;

typedef struct {
  int size;                      /* the text's size, px (1 em) */
  const char *font;              /* a family (pdf-engine.h's pdf_reader_fonts), or NULL / "" for the book's own */
  PdfMargins margins;
  PdfSpacing spacing;
  gboolean justify;              /* paragraphs justified, else ragged (flush with where the line starts) */
  gboolean hyphenate;            /* words broken at the line's end, by the book's language */
} PdfTextStyle;

/* the style sheet for `style` */
char *pdf_style_css   (const PdfTextStyle *style);
/* the page a book is laid out to in a view `width` x `height` px with `top` and `bottom` kept for bars, one page or
 * two side by side (`spreads`): what pdf-layout.c shows at its own size, fitted (PDF_LAYOUT_GAP round it) */
void  pdf_style_page  (double width, double height, double top, double bottom, gboolean spreads, double *page_width,
                       double *page_height);
/* a book laid out to `old_width` x `old_height` needs laying out again for a view that now takes `width` x `height`:
 * another width, a page that would no longer fit, or one much shorter than the room (a rotation, the keyboard). A
 * little more room (full screen, the status bar gone) leaves it as it is. */
gboolean pdf_style_page_changed (double old_width, double old_height, double width, double height);

G_END_DECLS
