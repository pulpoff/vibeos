/* NtEditor: a note open: its pictures and drawings, its title, its text or checklist, its recordings, its reminder
 * and labels as chips. Its top bar has back, pin, reminder and archive (unarchive); its foot the + sheet (a photo, a
 * picture, a drawing, a recording, checkboxes), the colour and background sheet, the time it was last edited, undo
 * and redo, and the ⋮ sheet (delete, make a copy, send, labels; for a checklist show or hide its checkboxes, untick
 * every item, delete the ticked ones). A note in the Trash opens to be read only, with Restore and Delete forever.
 *
 * It saves as it is changed (a moment after the last change) and when it closes; a note left empty is discarded.
 * Signals: "closed" (int NtClosed), when it has closed and saved. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

typedef enum {
  NT_CLOSED_KEPT,
  NT_CLOSED_DISCARDED,          /* empty: gone */
  NT_CLOSED_ARCHIVED,
  NT_CLOSED_UNARCHIVED,
  NT_CLOSED_TRASHED,
  NT_CLOSED_RESTORED,
  NT_CLOSED_DELETED,            /* from the Trash, for good */
} NtClosed;

#define NT_TYPE_EDITOR (nt_editor_get_type ())
G_DECLARE_FINAL_TYPE (NtEditor, nt_editor, NT, EDITOR, GtkWidget)

/* `fresh`: a note made just now, focused to be typed in */
GtkWidget *nt_editor_new          (NtApp *app, NtNote *note, gboolean fresh);
NtNote    *nt_editor_get_note     (NtEditor *self);
/* a card in the middle of a wide window (rounded, no back arrow's page) or a page */
void       nt_editor_set_floating (NtEditor *self, gboolean floating);
/* saves and closes: "closed" */
void       nt_editor_close        (NtEditor *self);
/* what a new note was made for: its checklist, a drawing, a recording, a picture or a photo started at once */
void       nt_editor_begin        (NtEditor *self, NtNewKind kind);
/* the note was changed elsewhere (another program): shown again */
void       nt_editor_reload       (NtEditor *self);
/* for pictures of the screens and the tests: "colors", "plus", "more", "remind", "labels" and "image" (Add image)
 * open those; "gallery" asks the Gallery for pictures */
void       nt_editor_run_step     (NtEditor *self, const char *step);

G_END_DECLS
