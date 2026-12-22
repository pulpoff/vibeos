/* VgAvatar: a chat's round picture as a widget of its own (the chat's header), its initials until the picture is
 * there. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

#define VG_TYPE_AVATAR (vg_avatar_get_type ())
G_DECLARE_FINAL_TYPE (VgAvatar, vg_avatar, VG, AVATAR, GtkWidget)

GtkWidget *vg_avatar_new      (int size);
void       vg_avatar_set_chat (VgAvatar *self, VgChat *chat);

G_END_DECLS
