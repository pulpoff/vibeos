/* vg-tg-dump: where VibeGram drew what, for the comparison with Telegram (tg/tools/compare.py, SPEC §8).
 *
 * VIBEOS_DUMP lists the widgets; most of Telegram's look is drawn inside a few widgets (a row's avatar, its name, its
 * badges). With VG_LAYOUT_DUMP=FILE in the environment, widgets that draw themselves report each piece as they draw
 * it: its name and its box in the window, in dp. The file (JSON: {"items": [{"id", "what", "x", "y", "w", "h"}]}) is
 * written half a second after the last change, whole (a rename). Without the variable it costs one test. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

gboolean vg_tg_dump_enabled (void);
/* `what` ("tab.icon", "row.avatar") drawn by `widget` at (x, y, w, h) in its own coordinates */
void     vg_tg_dump_rect    (GtkWidget *widget, const char *what, double x, double y, double w, double h);

G_END_DECLS
