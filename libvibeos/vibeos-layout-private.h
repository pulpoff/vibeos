/* What VibeosLayout knows that only libvibeos uses: when a window is one of its own.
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

G_END_DECLS
