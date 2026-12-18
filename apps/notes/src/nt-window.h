/* The app's window: the main screen (the notes of the view chosen in the drawer, in a staggered grid or a list, the
 * search bar over them and the bar of new notes under them), the drawer, and the pages opened over them (the
 * editor, a label's picker, a drawing, Settings). On a window 600 dp wide or more (a tablet, a turned phone that wide)
 * the editor opens as a card in the middle of the screen over the notes, as a tablet's notes app does; narrower, as
 * a page of its own.
 *
 * Every part reaches it from any widget inside it. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"
#include "nt-query.h"

G_BEGIN_DECLS

GtkWidget *nt_window_new          (NtApp *app);

/* opens the note in the editor */
void       nt_window_open_note    (GtkWidget *any, NtNote *note);
/* a new note of that kind, opened */
void       nt_window_new_note     (GtkWidget *any, NtNewKind kind);
/* the drawer's views */
void       nt_window_show_view    (GtkWidget *any, NtView view, const char *label_id);
void       nt_window_show_settings (GtkWidget *any);
void       nt_window_show_edit_labels (GtkWidget *any);
/* a page over everything (its bar's back closes it: nt_window_pop) */
void       nt_window_push         (GtkWidget *any, GtkWidget *page);
void       nt_window_pop          (GtkWidget *any);
/* a message at the foot, with an action (NULL for none) */
typedef void (*NtSnackAction) (gpointer data);
void       nt_window_snackbar     (GtkWidget *any, const char *text, const char *action, NtSnackAction cb,
                                   gpointer data);
/* the main screen's overlay (the search goes over it, under the pages opened from it) */
GtkOverlay *nt_window_get_home    (GtkWidget *any);
/* whether the editor opens as a card (a wide window) */
gboolean   nt_window_is_wide      (GtkWidget *any);
/* the state given in NT_START, for pictures of the screens (nt-main.c) */
void       nt_window_start        (GtkWidget *window, const char *start);

G_END_DECLS
