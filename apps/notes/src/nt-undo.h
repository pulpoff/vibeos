/* The editor's undo and redo: the note's content (nt_note_content_snapshot) after each change, as strings.
 *
 * Changes of one kind close together are one step: typing in a field is undone a burst at a time (a pause of more
 * than NT_UNDO_PAUSE, or another field or kind of change, starts the next step), a check or a colour each a step of
 * its own. No GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define NT_UNDO_PAUSE (1500 * G_TIME_SPAN_MILLISECOND)
#define NT_UNDO_MAX   200

typedef struct _NtUndo NtUndo;

/* with the content as it is when the editor opens */
NtUndo     *nt_undo_new      (const char *state);
void        nt_undo_free     (NtUndo *undo);
/* the content after a change; `group` names the kind (a field's typing: the same group again within NT_UNDO_PAUSE
 * makes the same step; 0 never joins); `now` in µs. The steps undone so far are dropped (no redo after a change). A
 * state equal to the current one is no step. */
void        nt_undo_push     (NtUndo *undo, const char *state, guint group, gint64 now);
/* the state to go back to, or NULL */
const char *nt_undo_undo     (NtUndo *undo);
const char *nt_undo_redo     (NtUndo *undo);
gboolean    nt_undo_can_undo (NtUndo *undo);
gboolean    nt_undo_can_redo (NtUndo *undo);
const char *nt_undo_current  (NtUndo *undo);

G_END_DECLS
