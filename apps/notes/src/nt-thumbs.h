/* Pictures for the cards and the editor, read in a thread at about the size they are shown, and kept (the last few
 * dozen) for the next time the same file is asked for at that size. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef void (*NtThumbReady) (GdkTexture *texture, gpointer data);

/* `ready` runs in the main thread with the picture (NULL when it could not be read), at once when it was kept;
 * `cancellable` stops it (the card went). The picture is at most `size` px on its longer side (0: as it is). */
void nt_thumb_load  (const char *path, int size, GCancellable *cancellable, NtThumbReady ready, gpointer data);
/* forgets the pictures of `path` (it changed: a drawing drawn on again) */
void nt_thumb_forget (const char *path);
/* a picture's size, read from its header (FALSE when it is not one) */
gboolean nt_thumb_size (const char *path, int *width, int *height);

G_END_DECLS
