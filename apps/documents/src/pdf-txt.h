/* pdf-txt: a plain text file made an HTML page for MuPDF to lay out as a book's: its encoding found (a byte order
 * mark, UTF-8, else uchardet's guess: Windows-1251 and KOI8 for Cyrillic, Windows-1255 for Hebrew ...), then
 *
 *  - prose (a story, notes): paragraphs where the text has them (an empty line between them, or an indented first
 *    line), the lines wrapped at a fixed width inside them joined again, short lines (verse, addresses) kept;
 *  - anything else (a log, a table, code, a file whose name says it is one): as it is, in a monospaced font, long lines
 *    wrapped.
 *
 * The page's language is the text's when its letters tell (Ukrainian, Russian, Hebrew), else the user's for Latin
 * letters: MuPDF hyphenates by it. Hebrew and Arabic text runs right to left. Plain GLib and uchardet: no GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define PDF_TXT_MAX (32 * 1024 * 1024)   /* a text file read at most this long */

/* the HTML for `data` (`length` bytes, the file named `name`); NULL with `error` set when it is no text */
GBytes   *pdf_txt_to_html   (const guint8 *data, gsize length, const char *name, GError **error);
/* the text of `data` as UTF-8, its encoding found as above (`*encoding` gets its name, not to be freed) */
char     *pdf_txt_decode    (const guint8 *data, gsize length, const char **encoding);
/* a file name that says it is text (.txt, .log, .csv ...), and whether that kind is monospaced */
gboolean  pdf_txt_is_text_name (const char *name, gboolean *monospaced);
/* the first bytes of a file look like text (no NUL, few control characters, valid UTF-8 or a legacy encoding) */
gboolean  pdf_txt_looks_like_text (const guint8 *head, gsize length);

G_END_DECLS
