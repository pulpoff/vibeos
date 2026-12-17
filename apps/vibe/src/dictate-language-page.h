/* dictate-language-page: Settings › Language. A radio row for each language Vibe can hear and speak, the one in use
 * checked, with what of it is on the phone under it ("On the phone", "Downloaded, 63.2 MB", or what it lacks). A tap
 * chooses one: the window downloads what it lacks first, if the user wants it (dictate-download-dialog.h). Models, at
 * each row's end, opens the language's speech recognisers and voices (dictate-models-page.h), where one of each is
 * chosen, downloaded or removed. */
#pragma once

#include "dictate-settings.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* the page, for hooks->pages; `hooks` is copied (its settings and talk are referenced) */
GtkWidget *dictate_language_page_new     (GtkWidget *window, const DictateSettingsHooks *hooks);
/* its rows again, and the open language's models': the language in use or what is on the phone changed */
void       dictate_language_page_refresh (GtkWidget *page);

G_END_DECLS
