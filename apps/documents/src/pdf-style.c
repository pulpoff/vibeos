/* pdf-style: see pdf-style.h */
#include "pdf-style.h"

#include "pdf-layout.h"

#define ROOM_SLACK 1.25  /* the room this much taller than the page: laid out again */

static const double margin_em[] = { 0.6, 1.4, 2.6 };          /* each side's margin, ems */
static const double spacing[] = { 1.2, 1.4, 1.6, 1.85 };       /* line heights */

char *
pdf_style_css (const PdfTextStyle *style)
{
  GString *css = g_string_new (NULL);
  int margins = CLAMP ((int) style->margins, PDF_MARGINS_NARROW, PDF_MARGINS_WIDE);
  int lines = CLAMP ((int) style->spacing, PDF_SPACING_COMPACT, PDF_SPACING_LOOSE);
  double side = margin_em[margins];
  char number[G_ASCII_DTOSTR_BUF_SIZE], top[G_ASCII_DTOSTR_BUF_SIZE], height[G_ASCII_DTOSTR_BUF_SIZE];

  /* the page's margins, a little less at the top and the bottom than at the sides; the book's own (the body's, a
   * FictionBook's) dropped, so the reader's are what shows */
  g_ascii_formatd (number, sizeof number, "%.2f", side);
  g_ascii_formatd (top, sizeof top, "%.2f", MAX (side * 0.75, 0.5));
  g_string_append_printf (css, "@page{margin:%sem %sem !important}", top, number);
  g_string_append (css, "body,FictionBook{margin:0 !important;padding:0 !important}");
  g_ascii_formatd (height, sizeof height, "%.2f", spacing[lines]);
  g_string_append_printf (css, "p,li,dd,dt,blockquote,div,td,v,text-author{line-height:%s !important}", height);
  if (style->font && *style->font)
    {
      g_autofree char *family = g_strdup (style->font);

      /* a family's name inside quotes: never one, but a quote or a backslash in it would end them */
      g_strdelimit (family, "\"\\;{}", ' ');
      g_string_append_printf (css, "body,body *,FictionBook,FictionBook *{font-family:\"%s\" !important}", family);
      g_string_append (css, "pre,pre *,code,kbd,samp,tt{font-family:monospace !important}");
    }
  /* paragraphs only: a centred heading or verse keeps its place. Ragged is "left", which MuPDF turns into the right
   * in a right-to-left paragraph (Hebrew): where its lines start (it knows no "start") */
  g_string_append_printf (css, "p{text-align:%s !important}", style->justify ? "justify" : "left");
  g_string_append_printf (css, "*{hyphens:%s !important}", style->hyphenate ? "auto" : "manual");
  return g_string_free (css, FALSE);
}

void
pdf_style_page (double width, double height, double top, double bottom, gboolean spreads, double *page_width,
                double *page_height)
{
  double g = PDF_LAYOUT_GAP;

  *page_width = spreads ? (width - 3 * g) / 2 : width - 2 * g;
  *page_height = height - top - bottom - 2 * g;
  /* never smaller than a page can be laid out to */
  *page_width = MAX (*page_width, 120);
  *page_height = MAX (*page_height, 160);
}

gboolean
pdf_style_page_changed (double old_width, double old_height, double width, double height)
{
  return ABS (width - old_width) > 0.5 || height < old_height - 0.5 || height > old_height * ROOM_SLACK;
}
