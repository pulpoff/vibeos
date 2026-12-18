/* Labels: the page that edits them (create, rename, delete), and the picker that puts them on notes. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

/* "Edit labels": a field to create one at the top, then each label to rename or delete */
GtkWidget *nt_labels_edit_page  (NtApp *app);
/* the labels of `notes` (NtNote): a search field that also creates ("Create "x""), each label with a box ticked on
 * all of them, dashed on some. `changed` runs after each change (the notes are saved). */
GtkWidget *nt_labels_picker     (NtApp *app, GPtrArray *notes, GCallback changed, gpointer data);

G_END_DECLS
