/* The search: a page over the notes with the field at the top. Before anything is typed or picked it offers kinds
 * of note (reminders, lists, pictures, drawings, recordings, links), the labels and the colours; a pick or the words
 * typed show the notes that match, in the main screen's grid. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

void nt_search_open (GtkWidget *parent, NtApp *app);

G_END_DECLS
