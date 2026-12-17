/* The details of a photo or a video, in a sheet: when it was taken, the file (its name, kind, size in pixels and
 * bytes, and folder), the camera and its settings, where it was taken, and its description, as its EXIF says. */
#pragma once

#include <gtk/gtk.h>
#include "gal-media.h"

G_BEGIN_DECLS

/* the sheet over the window `parent` is in */
GtkWidget *gal_details_present (GtkWidget *parent, GalMedia *media);
/* its rows' texts, title and summary in turn, for the tests (a NULL-terminated array) */
char     **gal_details_lines   (GalMedia *media);

G_END_DECLS
