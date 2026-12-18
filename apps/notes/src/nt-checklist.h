/* NtChecklist: the editor's checklist. Each item a row: a handle to drag it to another place (or right, to put it
 * under the one above, and left again), its box, its text, and × while it is being typed in; "+ List item" after
 * them; with ticked items moved down, a fold "3 ticked items" and the ticked ones under it.
 *
 * Enter makes the next item (the text after the cursor goes with it), Backspace at the start of an item joins it to
 * the one above. Signal "changed" (guint undo_group) after each change to the note's items. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

#define NT_TYPE_CHECKLIST (nt_checklist_get_type ())
G_DECLARE_FINAL_TYPE (NtChecklist, nt_checklist, NT, CHECKLIST, GtkWidget)

GtkWidget *nt_checklist_new         (NtApp *app, NtNote *note);
/* the note's items shown again (undo, another program) */
void       nt_checklist_reload      (NtChecklist *self);
/* the first empty item focused, or a new one added */
void       nt_checklist_focus_new   (NtChecklist *self);
void       nt_checklist_set_editable (NtChecklist *self, gboolean editable);

G_END_DECLS
