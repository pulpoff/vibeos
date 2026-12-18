/* gal-trash: a photo or video moved to the Recycle Bin (the freedesktop.org trash, which Files shows and empties),
 * and back again for the snackbar's Undo. No GTK. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* moves `path` to the trash (g_file_trash: the home trash, or the trash at the top of the file's own mount) */
gboolean gal_trash_file    (const char *path, GCancellable *cancellable, GError **error);
/* puts back the item trashed most recently from `path`: its file to `path` again, its .trashinfo removed. Fails when
 * the trash has no such item, or something is at `path` now */
gboolean gal_trash_restore (const char *path, GError **error);

G_END_DECLS
