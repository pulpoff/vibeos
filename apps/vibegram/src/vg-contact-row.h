/* vg-contact-row: the rows of Telegram's contact lists, drawn (SPEC A1 §6b).
 *
 * VgContactItem is a row's content in a GListModel; VgContactRow draws one, as the cell Telegram uses for it:
 *   ACTION   TextCell with a colourful icon (setTextAndValueAndColorfulIcon): 50 dp, the 28 dp square r 10 of a
 *            gradient at x 18, the text 16 at x 65
 *   SHADOW   ShadowSectionCell: 12 dp of windowBackgroundGray
 *   HEADER   HeaderCell(windowBackgroundWhiteBlueHeader, 21, 14, 5): 45 dp, 14 Medium at x 21, centred in 14..40
 *   SECTION  GraySectionCell: 32 dp of graySection, 14 Medium graySectionText at x 16; `text2` on the right
 *   USER     ContactsAdapter's UserCell (setCallCellStyle(58), setAvatarPadding(7 or 58, 1)): 56 dp, the avatar 44 at
 *            (7 + p, 6), the name 15 Medium and the status 13 at x 64 + p + 1, y 10 and 32 (online in
 *            telegram_color_text); by name (p 58) the section's letter, 22 Medium windowBackgroundWhiteGrayText4,
 *            centred in the 64 dp column right of 12 dp
 *   PICK     GroupCreateUserCell(1, pad): 58 dp, the avatar 46 at (13 + pad, 6), the name 16 Medium and the status 14 at
 *            x 72 + pad, y 10 and 32, CheckBox2(21) centred at (52 + pad, 45). A chat's (`chat`, UsersSelectActivity's):
 *            its title and picture, `status` in place of the user's (none: the name at 19). A chat type's (`type`,
 *            "contacts" ... "archived"): 50 dp, the type's avatar 38 at (13 + pad, 6), the name at 15, the check box
 *            centred at (44 + pad, 37)
 *   FOLDER   FilterCreateActivity's UserCell(6, 0): 58 dp (59 with its divider), the avatar 46 at (13, 6), the name
 *            16 Medium at x 70, y 10 (19 without a status: a chat type's), the status 15 at 32 in
 *            windowBackgroundWhiteGrayText; a chat (`chat`, `status`) or a chat type (`type`, its name in `text`); the
 *            1 px divider at its foot from 68 dp when `divider` */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VG_CONTACT_ACTION,
  VG_CONTACT_SHADOW,
  VG_CONTACT_HEADER,
  VG_CONTACT_SECTION,
  VG_CONTACT_USER,
  VG_CONTACT_PICK,
  VG_CONTACT_FOLDER,
} VgContactKind;

#define VG_TYPE_CONTACT_ITEM (vg_contact_item_get_type ())
G_DECLARE_FINAL_TYPE (VgContactItem, vg_contact_item, VG, CONTACT_ITEM, GObject)

struct _VgContactItem {
  GObject       parent;
  VgContactKind kind;
  gint64        user;         /* USER, PICK */
  char         *text, *text2; /* ACTION, HEADER, SECTION; USER: the section's letter if it starts one */
  char         *icon;         /* ACTION */
  guint32       top, bottom;  /* ACTION: the gradient, 0xAARRGGBB */
  int           action;       /* ACTION: the page's own number for it */
  gboolean      by_name;      /* USER: the letter column's room */
  gboolean      checked;      /* PICK */
  gboolean      no_check;     /* PICK: GroupCreateUserCell(0, ...), no check box (New Group's members) */
  int           pad;          /* PICK: the cell's padding (3 in New Group's members) */
  gint64        chat;         /* PICK: a chat (any kind) in place of `user` */
  char         *type;         /* PICK: a chat type of a folder's ("contacts", "groups", "muted" ...) */
  char         *status;       /* PICK, FOLDER of a chat: its status line ("" or NULL: none) */
  gboolean      divider;      /* FOLDER: another row under it in its section */
};

VgContactItem *vg_contact_item_new        (VgContactKind kind);
VgContactItem *vg_contact_item_new_action (int action, const char *icon, const char *text, guint32 top,
                                           guint32 bottom);
VgContactItem *vg_contact_item_new_user   (VgContactKind kind, gint64 user);

#define VG_TYPE_CONTACT_ROW (vg_contact_row_get_type ())
G_DECLARE_FINAL_TYPE (VgContactRow, vg_contact_row, VG, CONTACT_ROW, GtkWidget)

GtkWidget     *vg_contact_row_new         (void);
void           vg_contact_row_bind        (VgContactRow *self, VgContactItem *item);
void           vg_contact_row_unbind      (VgContactRow *self);
VgContactItem *vg_contact_row_get_item    (VgContactRow *self);
/* PICK: the check box to the item's `checked`, animated (CheckBoxBase: 200 ms EASE_OUT) */
void           vg_contact_row_update_check (VgContactRow *self, gboolean animate);

/* "Ann Lee" for a user, "" for none */
char          *vg_contact_name            (gint64 user);

/* CheckBox2(21) of GroupCreateUserCell centred on (cx, cy), `progress` 0 (none) to 1 (checked) */
void           vg_contact_draw_check      (GtkSnapshot *snapshot, double cx, double cy, double progress);
/* the avatar of a folder's chat type (AvatarDrawable's AVATAR_TYPE_FILTER_*): its two colours top to bottom and its
 * msg_folders_ icon, white, 24 dp in the middle; FALSE for a type it does not know */
gboolean       vg_contact_draw_type       (GtkSnapshot *snapshot, GtkWidget *widget, const char *type, double x,
                                           double y, double size);

G_END_DECLS
