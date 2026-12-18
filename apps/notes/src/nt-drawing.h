/* A drawing: a page with the canvas, pen, marker, highlighter and eraser, their colours and sizes, undo and redo.
 * Its strokes are kept beside the picture, so it can be drawn on again; the picture (PNG) is what the note shows.
 * It is saved as it is drawn (a moment after each stroke) and as the page goes. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

/* `attachment` NULL: a new drawing on `note`. `done` (a void (*) (gpointer)) runs with `owner` when the page goes,
 * the drawing saved on the note (or nothing added when a new one was left empty); `owner` (a GObject) is kept till
 * then */
GtkWidget *nt_drawing_page (NtApp *app, NtNote *note, NtAttachment *attachment, GCallback done, gpointer owner);

/* the strokes (their JSON) drawn on a white page of their size into `path` (PNG), for tests and for the page */
gboolean   nt_drawing_render (const char *strokes_json, const char *path, GError **error);

G_END_DECLS
