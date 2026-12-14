/* The Terminal's Settings, a page over the terminal (⋮ ▸ Settings): the background, the ANSI colours, the font and
 * its size, each a row that opens a list to pick from. What is picked is stored at once (the keys of
 * vibeos.Terminal), and the terminal follows (term_view_set_settings). */
#pragma once

#include <gio/gio.h>
#include <vibeos.h>

G_BEGIN_DECLS

/* opens the page over the others in @pages; with no GSettings (a build tree without the schema) there is none */
void term_settings_open (VibeosPageStack *pages, GSettings *settings);

G_END_DECLS
