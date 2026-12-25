/* vg-folders: Settings' Chat Folders, as Telegram Android 13.4.6 has them:
 *
 *   Folders (FiltersSetupActivity)          the hint with its Lottie; the recommended folders (TDLib's
 *                                           getRecommendedChatFolders) with Add; the folders, All Chats where the
 *                                           account has it, each with ⋮ (Edit, Delete), and Create New Folder.
 *   New Folder, a folder (FilterCreateActivity)  its name (12 characters at most, what is left counted); the chat types
 *                                           and the chats it includes, then those it excludes (five shown of eight
 *                                           or more, the rest behind Show N More Chats), each taken off after an
 *                                           alert; Delete Folder; Create or Save in the bar, there only while it
 *                                           would do something; Back with changes asks first.
 *   Include Chats, Exclude Chats (UsersSelectActivity TYPE_FILTER)  the chosen as spans over the list, a search field
 *                                           after them; the chat types, then the chats (each with the folders it
 *                                           is in); ✓ hands them to the folder.
 *
 * Telegram's drag reordering, tags and their colours, and share links are left out. The chat list's folder tabs follow
 * the folders as TDLib changes them (updateChatFolders). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

GtkWidget *vg_folders_page_new  (void);
/* Settings' (vg_settings_page_open) folders (this page) and folders-new (its New Folder over it), pushed from
 * `page`; FALSE for anything else */
gboolean   vg_folders_page_open (GtkWidget *page, const char *what);

/* the tests' steps (vg_window_step "folders:STEP"), on the folders' page on top of `window`, its editor or its
 * picker: tap:KEY and hold:KEY (a row, a button: suggested:N's add:N, folder:ID and its menu:ID, create; in:add,
 * in:type:NAME, in:chat:ID, in:more, out:..., delete), name:TEXT (the editor's name typed), done (Create or Save),
 * pick:type:NAME or pick:chat:ID (a picker row tapped), search:TEXT, ok (the picker's ✓). FALSE when it cannot be
 * done yet. */
gboolean   vg_folders_step      (GtkWidget *window, const char *what);
/* what the page on top shows, a line a row (the tests): "title:...", "done:1", "suggested:NAME", "folder:ID:NAME",
 * "in:chat:ID:NAME:STATUS", "span:chat:ID", "row:type:NAME:1" ...; NULL when it is none of them */
char      *vg_folders_describe  (GtkWidget *window);

G_END_DECLS
