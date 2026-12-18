/* Settings: new items at the foot of a checklist, ticked items moved down, the theme, and the reminders' default
 * morning, afternoon and evening times. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

GtkWidget *nt_settings_page (NtApp *app);

G_END_DECLS
