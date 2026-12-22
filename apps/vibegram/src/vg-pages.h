/* vg-pages: VibeGram's pages, and what the window does for them (vg-window.c). */
#pragma once

#include "vg-app.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* ---- the window's (set on it by vg-window.c, called by the pages) ---- */

/* opens a chat (beside the list on a tablet, over it on a phone), asking for the PIN of a locked one; at `message`
 * when not 0. `from` the row pressed, or NULL */
void       vg_window_open_chat     (GtkWidget *from, gint64 chat_id, gint64 message, GtkWidget *row);
/* the chat open now in `from`'s window, or 0 */
gint64     vg_window_get_open_chat (GtkWidget *from);
/* the settings, over everything */
void       vg_window_open_settings (GtkWidget *from);
/* the archive's list, in the list's pane */
void       vg_window_open_archive  (GtkWidget *from);
/* the ⋮ menu's About and Quit, shared by the pages */
void       vg_window_menu_common   (GtkWidget *from, gpointer menu);

/* ---- the pages ---- */

/* the chat list: the main one (with its folders as tabs and the archive's row) or the archive */
GtkWidget *vg_chat_list_page_new   (int list);
void       vg_chat_list_page_start (GtkWidget *page, const char *what);
/* Back: the search closed, if it is open (TRUE) */
gboolean   vg_chat_list_page_back  (GtkWidget *page);
/* the speed test's driver: the list's scroller */
GtkWidget *vg_chat_list_page_get_scroller (GtkWidget *page);

/* a chat; `message` the one to show first (0: the first unread, or the end) */
GtkWidget *vg_chat_page_new        (gint64 chat_id, gint64 message);
gint64     vg_chat_page_get_chat   (GtkWidget *page);
GtkWidget *vg_chat_page_get_scroller (GtkWidget *page);
void       vg_chat_page_start      (GtkWidget *page, const char *what);

/* signing in: the phone number, the code, the password, the QR code; follows the authorization state itself */
GtkWidget *vg_login_new            (void);
void       vg_login_start          (GtkWidget *login, const char *what);

GtkWidget *vg_settings_page_new    (void);
void       vg_settings_page_open   (GtkWidget *page, const char *what);

/* the PIN pad: `check` asks for the PIN (then `done` with TRUE); otherwise a new PIN is chosen and repeated */
typedef void (*VgLockDone) (gboolean ok, gpointer data);
GtkWidget *vg_lock_page_new        (gboolean check, const char *title, VgLockDone done, gpointer data,
                                    GDestroyNotify destroy);

G_END_DECLS
