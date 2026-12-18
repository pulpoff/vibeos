/* gal-picker: vibeos.Gallery.Picker1, the pick mode for other apps (data/vibeos.Gallery.Picker1.xml).
 *
 * Pick opens a pick window (gal_window_new_pick) for the caller and answers when the user is done, with file://
 * URIs, or document portal ones for a sandboxed caller. The window closes when the caller leaves the bus. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* from the app's dbus_register, so it is there before the name is: a call that starts the Gallery finds it */
gboolean gal_picker_register   (GtkApplication *app, GDBusConnection *connection, const char *path, GError **error);
/* the open picks end (response 2) */
void     gal_picker_unregister (void);

G_END_DECLS
