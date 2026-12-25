/* vg-archive: the archive's own screens, as Telegram Android's (SPEC A1 §9): from the archive's ⋮, Archive Settings
 * (ArchiveSettingsActivity: TDLib's archiveChatListSettings) and How does it work? (ArchiveHelp, a sheet; it also
 * opens by itself the first time a non-empty archive opens, and fills an empty archive's list without its button). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vg_archive_settings_new  (void);
/* the sheet, over `from`'s window */
void       vg_archive_help_present  (GtkWidget *from);
/* the same column without Got it, for an empty archive */
GtkWidget *vg_archive_help_new      (void);
/* the archive opened: the sheet the first time, unless it is empty (Telegram's "archivehint") */
void       vg_archive_opened        (GtkWidget *page, gboolean empty);

G_END_DECLS
