/* pdf-recent: the files read lately, newest first, and what is kept of each: where it was left (its page and the
 * place on it; a book's position too, pdf-doc.h's, which outlives the book's layout), how many pages it has, its
 * title, its bookmarks (a book's as positions), and whether it is password-protected (then no cover of it is kept). A JSON file, written whole and atomically (a temporary file renamed over it); a file that
 * cannot be read is an empty list, never an error. Plain GLib and json-glib: no GTK.
 *
 * At most PDF_RECENT_MAX files are kept: the oldest go. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define PDF_RECENT_MAX 60

typedef struct {
  char *uri;                     /* the file, as GIO names it */
  char *name;                    /* its display name ("Report.pdf") */
  char *title;                   /* the document's own title, or NULL */
  int page;                      /* where it was left: the page at the top of the view (from 0) */
  double offset;                 /* and how far down that page the view's top was, 0 to 1 */
  int n_pages;                   /* 0: not known */
  gint64 opened;                 /* when it was last opened, seconds since 1970 (UTC) */
  gboolean locked;               /* it needs a password */
  GArray *bookmarks;             /* of int: pages, ascending */
  double position;               /* a book's place (chapter + share through it), -1 for none */
  GArray *marks;                 /* of double: a book's bookmarks, positions, ascending */
} PdfRecentItem;

typedef struct _PdfRecent PdfRecent;

/* the list kept in `path` (read now; nothing there: an empty one) */
PdfRecent     *pdf_recent_new        (const char *path);
void           pdf_recent_free       (PdfRecent *self);
const char    *pdf_recent_get_path   (PdfRecent *self);

/* the items, newest first (the list's own: do not free) */
GPtrArray     *pdf_recent_items      (PdfRecent *self);
PdfRecentItem *pdf_recent_find       (PdfRecent *self, const char *uri);

/* `uri` opened at `now`: first in the list, made if it was not there, its name set */
PdfRecentItem *pdf_recent_touch      (PdfRecent *self, const char *uri, const char *name, gint64 now);
void           pdf_recent_set_place  (PdfRecent *self, const char *uri, int page, double offset);
void           pdf_recent_set_info   (PdfRecent *self, const char *uri, const char *title, int n_pages,
                                      gboolean locked);
/* a book's place, as a position (pdf-doc.h's) */
void           pdf_recent_set_position (PdfRecent *self, const char *uri, double position);
/* a book's bookmark at `position` added; the ones from `from` up to (not with) `to` taken off */
void           pdf_recent_add_mark     (PdfRecent *self, const char *uri, double position);
void           pdf_recent_remove_marks (PdfRecent *self, const char *uri, double from, double to);
/* bookmarks `page` or takes its bookmark off; TRUE when it is bookmarked now. Nothing for a file not in the list */
gboolean       pdf_recent_toggle_bookmark (PdfRecent *self, const char *uri, int page);
gboolean       pdf_recent_has_bookmark    (PdfRecent *self, const char *uri, int page);

/* takes `uri` out of the list and gives it back (NULL: it was not there), with where it was, for an Undo */
PdfRecentItem *pdf_recent_take       (PdfRecent *self, const char *uri, guint *position);
/* puts an item taken back where it was (the list keeps it) */
void           pdf_recent_put_back   (PdfRecent *self, PdfRecentItem *item, guint position);
void           pdf_recent_clear      (PdfRecent *self);

/* writes the list to its file; FALSE with `error` set when that failed */
gboolean       pdf_recent_save       (PdfRecent *self, GError **error);

PdfRecentItem *pdf_recent_item_copy  (const PdfRecentItem *item);
void           pdf_recent_item_free  (PdfRecentItem *item);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (PdfRecentItem, pdf_recent_item_free)

G_END_DECLS
