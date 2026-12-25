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
/* a chat opened from a page pushed over the list (New Message, New Group), those pages gone: Telegram's
 * destroyAfterSelect and removeSelfFromStack */
void       vg_window_open_chat_alone (GtkWidget *from, gint64 chat_id);
/* the settings, over everything */
void       vg_window_open_settings (GtkWidget *from);
/* the archive's list, in the list's pane */
void       vg_window_open_archive  (GtkWidget *from);
/* the ⋮ menu's Settings and About, the last items on every page's menu */
void       vg_window_menu_common   (GtkWidget *from, gpointer menu);

/* ---- the pages ---- */

/* the chat list: the main one (with its folders as tabs and the archive's row) or the archive */
GtkWidget *vg_chat_list_page_new   (int list);
void       vg_chat_list_page_start (GtkWidget *page, const char *what);
/* Back: the search closed, if it is open (TRUE) */
gboolean   vg_chat_list_page_back  (GtkWidget *page);
/* the speed test's driver: the list's scroller */
GtkWidget *vg_chat_list_page_get_scroller (GtkWidget *page);
/* the swipe between folders, for the tests */
typedef struct {
  int       tab, list;        /* the folder shown: its tab, its list */
  double    shift;            /* the pages moved in a swipe: 0 at rest, 0.5 halfway to the next */
  int       left, right;      /* the lists of the panes beside, made in a swipe; G_MININT for none */
  gboolean  settling;         /* let go, going on or back */
  guint     rows;             /* the shown list's */
  double    line, line_width; /* the line under the tabs */
} VgListSwipe;
gboolean   vg_chat_list_page_get_swipe (GtkWidget *page, VgListSwipe *state);

/* a chat; `message` the one to show first (0: the first unread, or the end) */
GtkWidget *vg_chat_page_new        (gint64 chat_id, gint64 message);
gint64     vg_chat_page_get_chat   (GtkWidget *page);
GtkWidget *vg_chat_page_get_scroller (GtkWidget *page);
void       vg_chat_page_start      (GtkWidget *page, const char *what);
/* the Nth newest file (a document) loaded in the chat, or NULL (the tests) */
VgMessage *vg_chat_page_get_file   (GtkWidget *page, int n);
/* a channel's sponsored message (the tests): shown under the newest, seen (viewMessages sent), its id and label, the
 * clicks and the reports sent. FALSE while none shows */
typedef struct {
  gboolean    shown, viewed;
  gint64      id;
  const char *label;
  guint       clicks, reports;
} VgSponsoredState;
gboolean   vg_chat_page_get_sponsored (GtkWidget *page, VgSponsoredState *state);
/* the composer's paperclip is there: the user may write in the chat (the tests) */
gboolean   vg_chat_page_can_attach (GtkWidget *page);
/* a chat's info, from its header (ProfileActivity for another user, a bot, a group or a channel): the picture, the
 * name, the status and the action row; the number, the bio or description and the @username or link; the shared
 * photos and videos, files and links */
GtkWidget *vg_chat_info_page_new   (gint64 chat_id);
/* the tests: tab:N, mute, leave (without asking), join, action:KEY (a tap on that button of the action row: message,
 * mute, call, video, join, discuss, share, leave), row:phone|about|username (a tap on the row), scroll:DP, more (the
 * next page of the tab open), media:N (the Nth in the grid, full screen), file:N, copy (the username or link); FALSE
 * when it cannot be done yet */
gboolean   vg_chat_info_page_start (GtkWidget *page, const char *what);

typedef struct {
  gint64    chat_id;
  char     *title, *status, *username, *about;
  gboolean  notifications;
  int       member;           /* -1: not a group or channel; 0: not in it; 1: in it */
  int       tab;
  guint     shared[3];        /* the photos and videos, files and links loaded */
  gboolean  complete[3];      /* all of them */
  gboolean  loading;
  char     *actions;          /* the action row's keys, "message,mute" */
  char     *rows;             /* the rows' texts as shown, "|" between them */
  gboolean  folded;           /* the bio or description shows three lines and "more" */
  double    extra;            /* the header's extra height (226 dp whole, 0 folded away) */
} VgChatInfoState;

gboolean   vg_chat_info_get_state  (GtkWidget *page, VgChatInfoState *state);
void       vg_chat_info_state_clear (VgChatInfoState *state);

/* signing in: the phone number, the code, the password, the QR code; follows the authorization state itself */
GtkWidget *vg_login_new            (void);
void       vg_login_start          (GtkWidget *login, const char *what);

GtkWidget *vg_settings_page_new    (void);
void       vg_settings_page_open   (GtkWidget *page, const char *what);
/* the account's page (UserInfoActivity: the name, the bio, the number and the username) */
GtkWidget *vg_settings_account_page_new (void);
/* a new profile picture chosen from the files, sent as setProfilePhoto */
void       vg_settings_choose_photo (GtkWidget *from);

/* the Profile tab: the account's own profile (ProfileActivity, my_profile), and VIBEGRAM_START's profile:WHAT on it
 * (set-photo, edit-info, settings, row:N for a row's menu, more for the ⋮ menu, scroll:DP) */
GtkWidget *vg_profile_page_new     (void);
gboolean   vg_profile_page_start   (GtkWidget *page, const char *what);

/* what the Profile tab shows, for the tests: the strings are the page's own */
typedef struct {
  const char *name, *status;
  double      extra;            /* the header's extra height: 226 dp whole, 74 with the action row alone, 0 */
  const char *rows[3];          /* the rows shown, in order: the number, the bio, the username */
  guint       n_rows;
  gboolean    more;             /* the bar's ⋮ */
} VgProfileState;

gboolean   vg_profile_get_state    (GtkWidget *page, VgProfileState *state);

/* the PIN pad: `check` asks for the PIN (then `done` with TRUE); otherwise a new PIN is chosen and repeated */
typedef void (*VgLockDone) (gboolean ok, gpointer data);
GtkWidget *vg_lock_page_new        (gboolean check, const char *title, VgLockDone done, gpointer data,
                                    GDestroyNotify destroy);

G_END_DECLS
