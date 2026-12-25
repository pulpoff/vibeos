/* vg-about: VibeGram's About sheet and the ⋮ menu's last items.
 *
 * Its own sheet, in the look of libvibeos's (the icon, the name, the version in a pill), so that it says what
 * VibeGram is and what it is under rather than VibeOS's release and licence: VibeGram's version, that it is an
 * unofficial Telegram client, its licence (GPL-3.0-or-later) and its source code, and what it is made with (TDLib
 * first). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* where VibeGram's source code is, as the About sheet links it */
#define VG_SOURCE_URL  "https://vibeos.top/apt/sources/vibegram/"
#define VG_LICENCE_URL "https://www.gnu.org/licenses/gpl-3.0.html"
#define VG_ISSUES_URL  "https://github.com/pulpoff/vibeos/issues"

void vg_about_present (GtkWidget *from);
/* the ⋮ menu's Settings and About, its last items on every screen (there is no Exit) */
void vg_about_menu_append (gpointer menu, GtkWidget *from);

G_END_DECLS
