/* Which notes a screen shows, and in what order: the Notes, Reminders, a label's, Archive and Trash screens, and the
 * search (its text, a colour, a label, a kind of note). No GTK. */
#pragma once

#include "nt-store.h"

G_BEGIN_DECLS

typedef enum {
  NT_VIEW_NOTES,        /* not archived, not in the Trash: the pinned ones first */
  NT_VIEW_REMINDERS,    /* with a reminder, not in the Trash: the upcoming ones, the soonest first, then the ones
                         * whose time has passed (sent), the latest first */
  NT_VIEW_LABEL,        /* with the label, not in the Trash: pinned, then the others, then the archived */
  NT_VIEW_ARCHIVE,      /* archived, not in the Trash */
  NT_VIEW_TRASH,        /* in the Trash: the latest thrown away first */
  NT_VIEW_SEARCH,       /* not in the Trash, archived too, matching the filter */
} NtView;

/* a kind of note, as the search offers them */
typedef enum {
  NT_KIND_ANY,
  NT_KIND_REMINDERS,
  NT_KIND_LISTS,
  NT_KIND_IMAGES,
  NT_KIND_DRAWINGS,
  NT_KIND_RECORDINGS,
  NT_KIND_URLS,
  NT_N_KINDS
} NtKind;

typedef struct {
  NtView      view;
  const char *label;    /* NT_VIEW_LABEL's label, and the search's (NULL: any) */
  const char *text;     /* the search's words: every one in the title, text, items or labels, case and accents aside */
  int         color;    /* the search's colour, or -1 */
  NtKind      kind;
  gint64      now;      /* the time the reminders are ordered at (seconds), 0 for the clock's */
} NtQuery;

#define NT_QUERY_INIT { NT_VIEW_NOTES, NULL, NULL, -1, NT_KIND_ANY, 0 }

gboolean    nt_query_matches   (const NtQuery *query, NtStore *store, const NtNote *note);
/* the notes the query shows, in order (NtNote, the store's) */
GPtrArray  *nt_query_run       (const NtQuery *query, NtStore *store);
/* whether the search's words are all in `haystack`, ignoring case and accents */
gboolean    nt_text_matches    (const char *haystack, const char *words);
/* the note is of that kind */
gboolean    nt_note_is_kind    (const NtNote *note, NtKind kind);
/* where a view puts the line between the pinned notes and the others (NT_VIEW_NOTES, NT_VIEW_LABEL): how many of
 * `notes` are pinned at its start */
guint       nt_query_pinned    (const NtQuery *query, GPtrArray *notes);
/* where the Reminders screen puts the line between the upcoming reminders and the sent ones: how many of `notes` (as
 * nt_query_run ordered them) are upcoming */
guint       nt_query_upcoming  (const NtQuery *query, GPtrArray *notes);

G_END_DECLS
