/* What the user chose in Info's Settings (InfoPrefs, info-tabs.h), kept in a key file in the user's data directory
 * (~/.local/share/vibeos-info/settings.ini): the temperature unit, and whether the GPU's rows, the CPU's load and the
 * sensors are read. */
#pragma once

#include "info-tabs.h"

G_BEGIN_DECLS

void     info_prefs_defaults (InfoPrefs *prefs);
/* the file's settings over the defaults; FALSE (and the defaults) when there is none or it cannot be read */
gboolean info_prefs_load     (InfoPrefs *prefs, const char *path);
/* written whole, replacing the file in one step */
gboolean info_prefs_save     (const InfoPrefs *prefs, const char *path, GError **error);
/* the user's file */
char    *info_prefs_path     (void);

G_END_DECLS
