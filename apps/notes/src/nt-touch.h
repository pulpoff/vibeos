/* Text fields in a page that scrolls, for a finger: a swipe that starts on a field scrolls the page, a tap places the
 * cursor (or focuses the field, its cursor at the end). The Contacts editor's way (apps/contacts/src/ct-editor.c,
 * where its reasons are written down): GtkText and GtkTextView claim a touch as it lands and as it moves, which would
 * cancel the scroll view's drag; their two handlers are held while a finger is down and the tap is done here. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* `editable` (a GtkText or a GtkTextView) inside `area` (it, or a box round it that the finger lands on) */
void nt_touch_field (GtkWidget *area, GtkWidget *editable);

G_END_DECLS
