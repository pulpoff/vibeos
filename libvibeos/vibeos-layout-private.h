/* What VibeosLayout knows that only libvibeos uses: the screen's own class, whatever the window's size.
 *
 * Private to libvibeos: not installed. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the states in which a window is not one of its own: it fills the screen or a part of it the shell gave it */
#define VIBEOS_LAYOUT_NOT_FLOATING                                                                                    \
  (GDK_TOPLEVEL_STATE_MAXIMIZED | GDK_TOPLEVEL_STATE_FULLSCREEN | GDK_TOPLEVEL_STATE_TILED |                         \
   GDK_TOPLEVEL_STATE_TOP_TILED | GDK_TOPLEVEL_STATE_RIGHT_TILED | GDK_TOPLEVEL_STATE_BOTTOM_TILED |                 \
   GDK_TOPLEVEL_STATE_LEFT_TILED)

/* whether the monitor `window` is on (the first one before it is on any) is a tablet's: its smallest side 600 dp or
 * more, as the device class has it for a window in full screen; VIBEOS_LAYOUT's phone or tablet overrides it */
gboolean vibeos_layout_screen_is_tablet (GtkWindow *window);

G_END_DECLS
