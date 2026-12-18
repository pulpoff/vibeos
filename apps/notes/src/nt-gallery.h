/* nt-gallery: pictures picked in the Gallery, by its pick mode (vibeos.Gallery.Picker1 on vibeos.Gallery,
 * docs/developer/app-interfaces.md). GIO only: the tests run it against a Gallery of their own. */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* asks the Gallery for pictures, several when `multiple`, with `activation_token` (or NULL) so that its window comes
 * to the front. It answers when the user is done: no timeout */
void       nt_gallery_pick        (GDBusConnection *bus, gboolean multiple, const char *activation_token,
                                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data);
/* the files picked (paths, newest first), none when the user cancelled; NULL with `error` when the Gallery could not
 * be asked (not there, or one without the pick mode) */
GPtrArray *nt_gallery_pick_finish (GAsyncResult *result, GError **error);

G_END_DECLS
