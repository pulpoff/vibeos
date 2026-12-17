/* dictate-dev-page: Settings › Making apps. The Vibe Dev mode switch (dev-mode), turned on only once devd's text on
 * what it means has been shown and agreed to; where the Vibe developer tools are not installed, the way to them in
 * Software instead. While it is on: the coding agent (dictate-agent-page.h) and the projects (the window's). */
#pragma once

#include "dictate-agent-page.h"

#include <gtk/gtk.h>
#include <vibeos.h>

G_BEGIN_DECLS

/* the page, for `pages`; `show_card` and `open_projects` are the window's, with `data` */
GtkWidget *dictate_dev_page_new    (GtkWidget *window, VibeosPageStack *pages, GSettings *settings,
                                    DictateAgentShowCard show_card, void (*open_projects) (gpointer data),
                                    gpointer data);
/* the first page's line for it: "Off", "On · Codex", "Needs the Vibe developer tools" */
char      *dictate_dev_summary     (GSettings *settings);

G_END_DECLS
