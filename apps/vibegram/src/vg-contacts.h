/* vg-contacts: Telegram's people screens (SPEC A1 §6b; D6).
 *
 *   vg_contacts_page_new      ContactsActivity: the Contacts tab (no back arrow), Contacts from the ⋮ menu, or New
 *                             Message from the chat list's button (New Group and New Channel first). SimpleActionBar
 *                             (the title centred), Search and the sort; the contacts sorted by last seen time or by
 *                             name (with letters); a tap opens the chat. Its button is Create New Contact.
 *   vg_new_group_page_new     GroupCreateActivity, then GroupCreateFinalActivity: the people chosen (a search field,
 *                             their chips, round check boxes), then the group's name; the group made and opened.
 *   vg_new_channel_page_new   ChannelCreateActivity's first step: the name and the description; the channel made and
 *                             opened.
 *   vg_new_contact_present    NewContactBottomSheet: first and last name and the phone number (importContacts). */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VG_CONTACTS_TAB,            /* the bottom bar's Contacts */
  VG_CONTACTS_LIST,           /* the ⋮ menu's Contacts */
  VG_CONTACTS_NEW_MESSAGE,    /* the chat list's button */
} VgContactsMode;

GtkWidget *vg_contacts_page_new    (VgContactsMode mode);
GtkWidget *vg_new_group_page_new   (void);
GtkWidget *vg_new_channel_page_new (void);
void       vg_new_contact_present  (GtkWidget *from);

/* the tests: the page's list (its GtkListView) and its button */
GtkWidget *vg_contacts_page_get_view (GtkWidget *page);
GtkWidget *vg_contacts_page_get_fab  (GtkWidget *page);

G_END_DECLS
