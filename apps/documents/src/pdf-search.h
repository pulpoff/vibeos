/* pdf-search: finding words in a page's characters (pdf_engine_page_chars ()) the way a reader expects: capitals and
 * accents ignored ("cafe" finds "Café", "POLARIS" finds "Polaris"), ligatures and compatibility forms as their
 * letters ("ﬁ" is "fi"), and any run of spaces and line breaks the same as one space, so that words split over two
 * lines are found. Plain GLib: no PDF here. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  int start;                     /* the first character found, an index into the page's characters */
  int length;                    /* how many of them it takes up */
} PdfMatch;

/* a query made ready for pdf_search_find (); NULL when it has nothing to find (empty, or only spaces) */
typedef struct _PdfQuery PdfQuery;

PdfQuery *pdf_query_new  (const char *text);
void      pdf_query_free (PdfQuery *query);

/* every place `query` is found in `chars` (`length` of them; 0 elements are skipped), in order, not overlapping */
GArray   *pdf_search_find (const PdfQuery *query, const gunichar *chars, gsize length);   /* of PdfMatch */

G_DEFINE_AUTOPTR_CLEANUP_FUNC (PdfQuery, pdf_query_free)

G_END_DECLS
