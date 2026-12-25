/* vg-profile: ProfileActivity's frame, shared by the account's own profile (vg_profile_page_new) and the chat info
 * pages (vg_chat_info_page_new): the list under the header and the bar, the header (the picture, the name, the status
 * and ProfileActionsView's buttons) giving up its height as the list scrolls and settling when it is let go */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* a ProfileActionsView button: `key` the page's own, its outline and filled icons (vg-tg-icon.h), its label */
typedef struct {
  int         key;
  const char *outline, *filled, *label;
} VgProfileButton;

typedef void (*VgProfileClicked) (GtkWidget *button, int key, gpointer data);

/* the frame (the page itself: a GtkOverlay with "vg-page-bar"); `column` is the list's, to append the rows to after
 * the header's room and the 6 dp row; vg_profile_frame_finish adds the bottom padding row after them */
GtkWidget *vg_profile_frame_new        (GtkWidget **column);
void       vg_profile_frame_finish     (GtkWidget *frame);
/* the padding row measured again (rows shown or hidden) */
void       vg_profile_frame_relayout   (GtkWidget *frame);
GtkWidget *vg_profile_frame_get_bar    (GtkWidget *frame);
GtkWidget *vg_profile_frame_get_list   (GtkWidget *frame);
/* the picture (`chat`'s, unless NULL), the name and the status line */
void       vg_profile_frame_set_face   (GtkWidget *frame, VgChat *chat, const char *name, const char *status);
/* the action row: up to 5 buttons sharing the width; the same set again leaves the row as it is */
void       vg_profile_frame_set_actions (GtkWidget *frame, const VgProfileButton *buttons, guint n,
                                         VgProfileClicked clicked, gpointer data);
GtkWidget *vg_profile_frame_get_action (GtkWidget *frame, int key);
/* where the list shows from under the header (an ItemOptions' scrim's clip) */
double     vg_profile_frame_get_top    (GtkWidget *frame);
void       vg_profile_frame_get_state  (GtkWidget *frame, const char **name, const char **status, double *extra);
/* the list scrolled to `value` dp, the header following and settling as after a finger */
gboolean   vg_profile_frame_scroll     (GtkWidget *frame, double value);

G_END_DECLS
