/* The Files app as the file chooser of every app: it exports org.freedesktop.impl.portal.FileChooser, the backend
 * xdg-desktop-portal calls for GtkFileDialog (and every other app's "Open", "Save" and "Select folder"), so that they
 * show a Files window (fm-picker.h) in place of GNOME's. The portal finds it by its .portal file
 * (data/vibeos.Files.portal) and the preference in data/vibeos-portals.conf. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* exports the backend on the application's session bus connection; @settings is what the app's windows are made with */
void fm_portal_init (GtkApplication *app, GSettings *settings);

G_END_DECLS
