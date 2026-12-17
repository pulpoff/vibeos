/* pdf-text: a page's text as Text view shows it: its lines joined again into paragraphs, so that it wraps to the
 * phone's width in the system's font size.
 *
 * A PDF keeps lines, not paragraphs. A line ends its paragraph when the next one is empty, starts a list item (a
 * bullet, "1.", "a)"), or when it is clearly shorter than the page's long lines and ends a sentence (a paragraph's
 * last line, a heading). A word broken at a line's end with a hyphen PDFium marks as a break (or a soft hyphen) is
 * joined again; a line ending in a real hyphen ("well-") goes on without a space. Plain GLib. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* `text` as pdf_engine_page_text () gives it ("\r\n" between lines); paragraphs one to a line, "\n" between them.
 * Empty for a page with no text. */
char *pdf_text_reflow (const char *text);

G_END_DECLS
