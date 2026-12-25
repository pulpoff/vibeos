/* vg-contacts: Telegram's people screens (vg-contacts.h). ContactsActivity.java:238-344, 548-594, 751-790,
 * 1379-1404; ContactsAdapter.java:405-700; GroupCreateActivity.java:300-345, 640-680, 1117-1139, 1360-1440;
 * GroupCreateFinalActivity.java:329, 480-600, 680-695, 900-940; ChannelCreateActivity.java:405-420, 550-720;
 * NewContactBottomSheet.java:170-240, 800-816, 950-980; GroupCreateSpan.java:90-400. */
#include "vg-contacts.h"

#include "vg-app.h"
#include "vg-avatar.h"
#include "vg-contact-row.h"
#include "vg-draw.h"
#include "vg-format.h"
#include "vg-pages.h"
#include "vg-td.h"
#include "vg-ui.h"
#include "tg/vg-tg-action-bar.h"
#include "tg/vg-tg-fab.h"
#include "tg/vg-tg-icon.h"
#include "tg/vg-tg-lottie.h"
#include "tg/vg-tg-theme.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

/* the FAB over the tab bar: DialogsActivity.MAIN_TABS_HEIGHT + MAIN_TABS_MARGIN (ContactsActivity:221) */
#define TABS_LIFT   64
#define FAB_RIGHT   20
#define FAB_BOTTOM  14
/* MessagesController.maxMegagroupCount, until TDLib's option says */
#define MAX_MEMBERS 200000

enum { ACT_NEW_GROUP, ACT_NEW_CHANNEL };

/* ---- what the lists share ---- */

static gint64
seen_key (const VgUserData *user)
{
  if (!user)
    return 0;
  switch (user->status)
    {
    case VG_STATUS_ONLINE:
    case VG_STATUS_OFFLINE:
      return user->status_time;
    case VG_STATUS_RECENTLY:
      return -100;
    case VG_STATUS_LAST_WEEK:
      return -101;
    case VG_STATUS_LAST_MONTH:
      return -102;
    default:
      return 0;
    }
}

static int
compare_names (gint64 a, gint64 b)
{
  g_autofree char *na = vg_contact_name (a), *nb = vg_contact_name (b);
  g_autofree char *ca = g_utf8_casefold (na, -1), *cb = g_utf8_casefold (nb, -1);

  return g_utf8_collate (ca, cb);
}

/* ContactsAdapter.sortOnlineContacts: the online and those seen at a time first, the latest first, then recently,
 * within a week, within a month, then the rest */
static int
compare_seen (gconstpointer pa, gconstpointer pb)
{
  gint64 a = *(const gint64 *) pa, b = *(const gint64 *) pb;
  gint64 ka = seen_key (vg_store_get_user (vg_app ()->store, a)), kb = seen_key (vg_store_get_user (vg_app ()->store, b));

  if ((ka > 0 && kb > 0) || (ka < 0 && kb < 0))
    {
      if (ka != kb)
        return ka > kb ? -1 : 1;
    }
  else if ((ka < 0 && kb > 0) || (ka == 0 && kb != 0))
    return 1;
  else if ((kb < 0 && ka > 0) || (kb == 0 && ka != 0))
    return -1;
  return compare_names (a, b);
}

static int
compare_by_name (gconstpointer pa, gconstpointer pb)
{
  return compare_names (*(const gint64 *) pa, *(const gint64 *) pb);
}

/* the section a name is in (ContactsController: its first character, upper case; "#" for none) */
static char *
letter_of (gint64 user)
{
  g_autofree char *name = vg_contact_name (user);
  gunichar c = *name ? g_utf8_get_char (name) : 0;
  char buf[8] = { 0 };

  if (!c || !g_unichar_isalpha (c))
    return g_strdup ("#");
  g_unichar_to_utf8 (g_unichar_toupper (c), buf);
  return g_strdup (buf);
}

/* SearchAdapter's local match: the name or a word of it, or the username, starting with the query (casefolded) */
static gboolean
matches (gint64 id, const char *query)
{
  const VgUserData *user = vg_store_get_user (vg_app ()->store, id);
  g_autofree char *name = vg_contact_name (id);
  g_autofree char *folded = g_utf8_casefold (name, -1);
  g_autofree char *spaced = g_strconcat (" ", query, NULL);

  if (!*query)
    return TRUE;
  if (g_str_has_prefix (folded, query) || strstr (folded, spaced))
    return TRUE;
  if (user && user->username)
    {
      g_autofree char *u = g_utf8_casefold (user->username, -1);

      if (g_str_has_prefix (u, query) || (query[0] == '@' && g_str_has_prefix (u, query + 1)))
        return TRUE;
    }
  return FALSE;
}

static gboolean
sort_by_name (void)
{
  return vg_app ()->settings && g_settings_get_boolean (vg_app ()->settings, "contacts-sort-by-name");
}

static void
on_setup (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  gtk_list_item_set_child (item, vg_contact_row_new ());
}

static void
on_bind (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  VgContactItem *it = gtk_list_item_get_item (item);

  vg_contact_row_bind (VG_CONTACT_ROW (gtk_list_item_get_child (item)), it);
  gtk_list_item_set_activatable (item, it->kind == VG_CONTACT_ACTION || it->kind == VG_CONTACT_USER ||
                                       (it->kind == VG_CONTACT_PICK && !it->no_check));
}

static void
on_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  vg_contact_row_unbind (VG_CONTACT_ROW (gtk_list_item_get_child (item)));
}

/* a list of VgContactItems in a SpongyScrollView; *view its GtkListView */
static GtkWidget *
list_new (GListStore *store, GtkWidget **view, GCallback activate, gpointer data)
{
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkNoSelection *selection = gtk_no_selection_new (G_LIST_MODEL (g_object_ref (store)));
  GtkWidget *scroll = spongy_scroll_view_new ();

  g_signal_connect (factory, "setup", G_CALLBACK (on_setup), NULL);
  g_signal_connect (factory, "bind", G_CALLBACK (on_bind), NULL);
  g_signal_connect (factory, "unbind", G_CALLBACK (on_unbind), NULL);
  *view = gtk_list_view_new (GTK_SELECTION_MODEL (selection), factory);
  gtk_widget_add_css_class (*view, "vg-contact-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (*view), activate != NULL);
  if (activate)
    g_signal_connect (*view, "activate", activate, data);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), *view);
  gtk_widget_set_vexpand (scroll, TRUE);
  return scroll;
}

/* the contacts (getContacts), ids in `ids`, given to `done` */
typedef void (*ContactsDone) (GArray *ids, gpointer owner);

static void
on_contacts (VgEvent *answer, gpointer owner)
{
  ContactsDone done = g_object_get_data (G_OBJECT (owner), "vg-contacts-done");
  gint64 me = vg_store_get_my_id (vg_app ()->store);
  g_autoptr (GArray) ids = g_array_new (FALSE, FALSE, sizeof (gint64));

  if (answer->ids)
    for (guint i = 0; i < answer->ids->len; i++)
      {
        gint64 id = g_array_index (answer->ids, gint64, i);

        if (id != me)
          g_array_append_val (ids, id);
      }
  if (done)
    done (ids, owner);
}

static void
ask_contacts (GtkWidget *owner, ContactsDone done)
{
  g_object_set_data (G_OBJECT (owner), "vg-contacts-done", done);
  vg_td_send (vg_app ()->td, vg_req ("getContacts"), on_contacts, owner);
}

/* the private chat with `user`, made when TDLib does not have it yet, opened over the pages pushed */
static void
on_private_chat (VgEvent *answer, gpointer owner)
{
  if (answer->chat)
    vg_window_open_chat_alone (owner, answer->chat->id);
  else if (answer->text)
    vg_ui_toast (owner, answer->text);
}

static void
open_user (GtkWidget *from, gint64 user)
{
  JsonObject *req;

  if (vg_store_get_chat (vg_app ()->store, user))
    {
      vg_window_open_chat_alone (from, user);
      return;
    }
  req = vg_req ("createPrivateChat");
  json_object_set_int_member (req, "user_id", user);
  json_object_set_boolean_member (req, "force", FALSE);
  vg_td_send (vg_app ()->td, req, on_private_chat, from);
}

/* a page in an overlay with its FAB at the bottom right */
static GtkWidget *
with_fab (GtkWidget *page, GtkWidget *fab, int lift)
{
  GtkWidget *overlay = gtk_overlay_new ();

  gtk_overlay_set_child (GTK_OVERLAY (overlay), page);
  gtk_widget_set_margin_end (fab, FAB_RIGHT);
  gtk_widget_set_margin_bottom (fab, FAB_BOTTOM + lift);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), fab);
  gtk_widget_add_css_class (overlay, "vg-page");
  return overlay;
}

/* ---- ContactsActivity ---- */

typedef struct {
  VgContactsMode mode;
  GtkWidget  *page, *bar, *sort, *view, *stack, *empty, *fab;
  GListStore *store, *results;
  GArray     *ids;
  gboolean    loaded, by_name;
  GtkWidget  *search, *results_view, *results_stack;
  double      last_y;
} Contacts;

static void
contacts_free (gpointer data)
{
  Contacts *c = data;

  g_clear_object (&c->store);
  g_clear_object (&c->results);
  g_clear_pointer (&c->ids, g_array_unref);
  g_clear_object (&c->search);
  g_free (c);
}

static Contacts *
contacts_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-contacts") : NULL;
}

/* ContactsAdapter's rows: New Group and New Channel (New Message), the header, the contacts */
static void
fill (Contacts *c)
{
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (GArray) sorted = NULL;
  g_autofree char *last = NULL;
  VgContactItem *item;

  if (!c->ids)
    return;
  if (c->mode == VG_CONTACTS_NEW_MESSAGE)
    {
      g_ptr_array_add (items, vg_contact_item_new_action (ACT_NEW_GROUP, "settings_group", _("New Group"), 0xFF1CA5ED,
                                                         0xFF1488E1));
      g_ptr_array_add (items, vg_contact_item_new_action (ACT_NEW_CHANNEL, "settings_channel", _("New Channel"),
                                                         0xFF55CA47, 0xFF27B434));
      g_ptr_array_add (items, vg_contact_item_new (VG_CONTACT_SHADOW));
    }
  /* the Contacts tab's and the ⋮ menu's Invite Friends and Recent calls (needPhonebook) want the phone's address
   * book and a call list, which VibeGram does not have: left out */
  if (c->ids->len)
    {
      item = vg_contact_item_new (VG_CONTACT_HEADER);
      item->text = g_strdup (c->by_name ? _("Sorted by name") : _("Sorted by last seen time"));
      g_ptr_array_add (items, item);
    }
  sorted = g_array_copy (c->ids);
  g_array_sort (sorted, c->by_name ? compare_by_name : compare_seen);
  for (guint i = 0; i < sorted->len; i++)
    {
      gint64 id = g_array_index (sorted, gint64, i);
      g_autofree char *letter = c->by_name ? letter_of (id) : NULL;

      item = vg_contact_item_new_user (VG_CONTACT_USER, id);
      item->by_name = c->by_name;
      /* the letter column: the section's first row shows it */
      if (letter && g_strcmp0 (letter, last) != 0)
        {
          item->text = g_strdup (letter);
          g_free (last);
          last = g_steal_pointer (&letter);
        }
      g_ptr_array_add (items, item);
    }
  g_list_store_splice (c->store, 0, g_list_model_get_n_items (G_LIST_MODEL (c->store)), items->pdata, items->len);
  gtk_stack_set_visible_child (GTK_STACK (c->stack),
                               g_list_model_get_n_items (G_LIST_MODEL (c->store)) ? gtk_widget_get_first_child (c->stack)
                                                                                  : c->empty);
}

static void
on_contacts_loaded (GArray *ids, gpointer owner)
{
  Contacts *c = contacts_of (owner);

  if (!c)
    return;
  g_clear_pointer (&c->ids, g_array_unref);
  c->ids = g_array_ref (ids);
  c->loaded = TRUE;
  fill (c);
}

static void
update_sort_item (Contacts *c)
{
  GtkWidget *image = c->sort ? vibeos_pressable_get_child (VIBEOS_PRESSABLE (c->sort)) : NULL;
  g_autoptr (VgTgIcon) icon = vg_tg_icon_new (c->by_name ? "msg_contacts_time" : "msg_contacts_name");

  /* the icon is what a tap gives: by name shows the clock, by last seen the letters */
  if (GTK_IS_IMAGE (image) && icon)
    gtk_image_set_from_paintable (GTK_IMAGE (image), GDK_PAINTABLE (icon));
}

static void
on_sort (GtkWidget *item, Contacts *c)
{
  c->by_name = !c->by_name;
  if (vg_app ()->settings)
    g_settings_set_boolean (vg_app ()->settings, "contacts-sort-by-name", c->by_name);
  update_sort_item (c);
  fill (c);
}

static void
on_fab (VgTgFab *fab, Contacts *c)
{
  vg_new_contact_present (c->page);
}

static void
on_activate (GtkListView *view, guint position, Contacts *c)
{
  g_autoptr (VgContactItem) item = g_list_model_get_item (G_LIST_MODEL (gtk_list_view_get_model (view)), position);

  if (!item)
    return;
  if (item->kind == VG_CONTACT_ACTION)
    vg_ui_push (c->page, item->action == ACT_NEW_GROUP ? vg_new_group_page_new () : vg_new_channel_page_new ());
  else if (item->kind == VG_CONTACT_USER)
    open_user (c->page, item->user);
}

/* the FAB: hidden while scrolling down, back when scrolling up (ContactsActivity's onScrolled) */
static void
on_scrolled (GtkAdjustment *adjustment, Contacts *c)
{
  double y = gtk_adjustment_get_value (adjustment), dy = y - c->last_y;

  if (c->search)
    return;
  if (y <= 0)
    vg_tg_fab_set_shown (VG_TG_FAB (c->fab), TRUE, TRUE);
  else if (dy > 1)
    vg_tg_fab_set_shown (VG_TG_FAB (c->fab), FALSE, TRUE);
  else if (dy < -1)
    vg_tg_fab_set_shown (VG_TG_FAB (c->fab), TRUE, TRUE);
  c->last_y = y;
}

/* ---- its search ---- */

static void
on_search_changed (GtkWidget *search, const char *text, Contacts *c)
{
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);
  g_autofree char *query = g_utf8_casefold (g_strstrip (g_strdup (text ? text : "")), -1);
  g_autoptr (GArray) sorted = NULL;

  if (c->ids && *query)
    {
      sorted = g_array_copy (c->ids);
      g_array_sort (sorted, compare_by_name);
      for (guint i = 0; i < sorted->len; i++)
        if (matches (g_array_index (sorted, gint64, i), query))
          g_ptr_array_add (items, vg_contact_item_new_user (VG_CONTACT_USER, g_array_index (sorted, gint64, i)));
    }
  g_list_store_splice (c->results, 0, g_list_model_get_n_items (G_LIST_MODEL (c->results)), items->pdata, items->len);
  gtk_stack_set_visible_child_name (GTK_STACK (c->results_stack), !*query ? "none" : items->len ? "list" : "empty");
}

static void
on_search_closed (GtkWidget *search, Contacts *c)
{
  g_clear_object (&c->search);
  vg_tg_fab_set_shown (VG_TG_FAB (c->fab), TRUE, TRUE);
}

static void
on_search (GtkWidget *item, Contacts *c)
{
  GtkWidget *list, *empty;

  if (c->search)
    return;
  /* "Search Contacts", or "Search people by username" with no contacts (ContactsActivity:1379) */
  c->search = g_object_ref_sink (vibeos_search_view_new (c->ids && c->ids->len ? _("Search Contacts")
                                                                                : _("Search people by username")));
  c->results = c->results ? c->results : g_list_store_new (VG_TYPE_CONTACT_ITEM);
  g_list_store_remove_all (c->results);
  list = list_new (c->results, &c->results_view, G_CALLBACK (on_activate), c);
  empty = vg_ui_empty_state ("vg-search-symbolic", _("No results"), _("Try a new search."));
  c->results_stack = gtk_stack_new ();
  gtk_stack_add_named (GTK_STACK (c->results_stack), gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), "none");
  gtk_stack_add_named (GTK_STACK (c->results_stack), list, "list");
  gtk_stack_add_named (GTK_STACK (c->results_stack), empty, "empty");
  vibeos_search_view_set_content (VIBEOS_SEARCH_VIEW (c->search), c->results_stack);
  g_signal_connect (c->search, "search-changed", G_CALLBACK (on_search_changed), c);
  g_signal_connect (c->search, "closed", G_CALLBACK (on_search_closed), c);
  /* hidden while searching */
  vg_tg_fab_set_shown (VG_TG_FAB (c->fab), FALSE, TRUE);
  vibeos_search_view_open (VIBEOS_SEARCH_VIEW (c->search), c->page);
}

static void
on_map (GtkWidget *page, Contacts *c)
{
  /* the list as it is now: someone added in New Contact, or seen since */
  ask_contacts (page, on_contacts_loaded);
}

GtkWidget *
vg_contacts_page_new (VgContactsMode mode)
{
  Contacts *c = g_new0 (Contacts, 1);
  GtkWidget *body, *scroll, *box;
  const char *title = mode == VG_CONTACTS_NEW_MESSAGE ? _("New Message") : _("Contacts");

  c->mode = mode;
  c->by_name = sort_by_name ();
  c->store = g_list_store_new (VG_TYPE_CONTACT_ITEM);
  scroll = list_new (c->store, &c->view, G_CALLBACK (on_activate), c);
  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (scroll)), "value-changed",
                    G_CALLBACK (on_scrolled), c);
  c->empty = vg_ui_empty_state ("vg-contacts-symbolic", _("No contacts yet"), NULL);
  c->stack = gtk_stack_new ();
  gtk_stack_add_child (GTK_STACK (c->stack), scroll);
  gtk_stack_add_child (GTK_STACK (c->stack), c->empty);
  body = c->stack;
  box = vg_ui_page_new (title, mode != VG_CONTACTS_TAB, body, &c->bar);
  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (c->bar), TRUE);
  g_signal_connect (vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (c->bar), "outline_header_search",
                                               _("Search Contacts")), "clicked", G_CALLBACK (on_search), c);
  c->sort = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (c->bar), "msg_contacts_name", _("Change sorting"));
  g_signal_connect (c->sort, "clicked", G_CALLBACK (on_sort), c);
  update_sort_item (c);
  /* Create New Contact: write_contacts_fab_icon (44) at its last frame */
  c->fab = vg_tg_fab_new (NULL, "write_contacts_fab_icon", 44, _("Create New Contact"));
  g_signal_connect (c->fab, "clicked", G_CALLBACK (on_fab), c);
  c->page = with_fab (box, c->fab, mode == VG_CONTACTS_TAB ? TABS_LIFT : 0);
  g_object_set_data_full (G_OBJECT (c->page), "vg-contacts", c, contacts_free);
  g_signal_connect (c->page, "map", G_CALLBACK (on_map), c);
  return c->page;
}

GtkWidget *
vg_contacts_page_get_view (GtkWidget *page)
{
  Contacts *c = contacts_of (page);

  if (c)
    return c->search && c->results_view ? c->results_view : c->view;
  return g_object_get_data (G_OBJECT (page), "vg-contacts-view");
}

GtkWidget *
vg_contacts_page_get_fab (GtkWidget *page)
{
  Contacts *c = contacts_of (page);

  return c ? c->fab : g_object_get_data (G_OBJECT (page), "vg-contacts-fab");
}

/* ---- GroupCreateActivity: the people ---- */

typedef struct {
  GtkWidget  *page, *bar, *view, *chips, *chips_scroll, *entry, *fab;
  GListStore *store;
  GArray     *ids, *chosen;
  int         max;
} Pick;

static void
pick_free (gpointer data)
{
  Pick *k = data;

  g_clear_object (&k->store);
  g_clear_pointer (&k->ids, g_array_unref);
  g_clear_pointer (&k->chosen, g_array_unref);
  g_free (k);
}

static gboolean
is_chosen (Pick *k, gint64 id)
{
  for (guint i = 0; i < k->chosen->len; i++)
    if (g_array_index (k->chosen, gint64, i) == id)
      return TRUE;
  return FALSE;
}

/* "up to 200000 members", "2 of 200000 selected" (updateHint) */
static void
update_hint (Pick *k)
{
  g_autofree char *text = NULL;

  if (!k->chosen->len)
    {
      g_autofree char *members = g_strdup_printf (ngettext ("%d member", "%d members", k->max), k->max);

      text = g_strdup_printf (_("up to %s"), members);
    }
  else
    /* MembersCountSelected: the same in every form Telegram's languages have */
    text = g_strdup_printf (_("%d of %d selected"), k->chosen->len, k->max);
  vg_tg_action_bar_set_subtitle (VG_TG_ACTION_BAR (k->bar), text);
}

/* GraySectionCell letters, GroupCreateUserCell rows; searching: the matches only */
static void
pick_fill (Pick *k)
{
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);
  g_autofree char *query = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (k->entry)), -1);
  g_autofree char *last = NULL;
  g_autoptr (GArray) sorted = NULL;

  if (!k->ids)
    return;
  g_strstrip (query);
  sorted = g_array_copy (k->ids);
  g_array_sort (sorted, compare_by_name);
  for (guint i = 0; i < sorted->len; i++)
    {
      gint64 id = g_array_index (sorted, gint64, i);
      VgContactItem *item;

      if (*query && !matches (id, query))
        continue;
      if (!*query)
        {
          g_autofree char *letter = letter_of (id);

          if (g_strcmp0 (letter, last) != 0)
            {
              item = vg_contact_item_new (VG_CONTACT_SECTION);
              item->text = g_strdup (letter);
              g_ptr_array_add (items, item);
              g_free (last);
              last = g_steal_pointer (&letter);
            }
        }
      item = vg_contact_item_new_user (VG_CONTACT_PICK, id);
      item->checked = is_chosen (k, id);
      g_ptr_array_add (items, item);
    }
  g_list_store_splice (k->store, 0, g_list_model_get_n_items (G_LIST_MODEL (k->store)), items->pdata, items->len);
}

static void
on_pick_loaded (GArray *ids, gpointer owner)
{
  Pick *k = g_object_get_data (G_OBJECT (owner), "vg-pick");

  if (!k)
    return;
  g_clear_pointer (&k->ids, g_array_unref);
  k->ids = g_array_ref (ids);
  pick_fill (k);
}

static void toggle (Pick *k, gint64 id);

/* GroupCreateSpan: a 32 dp pill of windowBackgroundWhiteBlackText at 5 %, the avatar 32, the name 14 at 41, 8 */
typedef struct {
  Pick  *pick;
  gint64 user;
} Chip;

static void
on_chip (GtkWidget *button, Chip *chip)
{
  toggle (chip->pick, chip->user);
}

static GtkWidget *
chip_new (Pick *k, gint64 id)
{
  g_autofree char *name = vg_contact_name (id);
  VgChat *chat = vg_store_get_chat (vg_app ()->store, id);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 9), *label = gtk_label_new (name), *button, *avatar;
  Chip *chip = g_new0 (Chip, 1);

  avatar = vg_avatar_new (32);
  if (chat)
    vg_avatar_set_chat (VG_AVATAR (avatar), chat);
  gtk_box_append (GTK_BOX (box), avatar);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 14);
  gtk_widget_add_css_class (label, "vg-chip-name");
  gtk_box_append (GTK_BOX (box), label);
  button = vibeos_pressable_new (box);
  gtk_widget_add_css_class (button, "vg-chip");
  chip->pick = k;
  chip->user = id;
  g_object_set_data_full (G_OBJECT (button), "vg-chip", chip, g_free);
  g_signal_connect (button, "clicked", G_CALLBACK (on_chip), chip);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return button;
}

static void
update_chips (Pick *k)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (k->chips)))
    gtk_flow_box_remove (GTK_FLOW_BOX (k->chips), child);
  for (guint i = 0; i < k->chosen->len; i++)
    gtk_flow_box_append (GTK_FLOW_BOX (k->chips), chip_new (k, g_array_index (k->chosen, gint64, i)));
  gtk_widget_set_visible (k->chips_scroll, k->chosen->len > 0);
}

static void
toggle (Pick *k, gint64 id)
{
  GListModel *model = G_LIST_MODEL (k->store);
  gboolean on = !is_chosen (k, id);

  if (on)
    g_array_append_val (k->chosen, id);
  else
    for (guint i = 0; i < k->chosen->len; i++)
      if (g_array_index (k->chosen, gint64, i) == id)
        {
          g_array_remove_index (k->chosen, i);
          break;
        }
  for (guint i = 0; i < g_list_model_get_n_items (model); i++)
    {
      g_autoptr (VgContactItem) item = g_list_model_get_item (model, i);

      if (item->kind == VG_CONTACT_PICK && item->user == id)
        item->checked = on;
    }
  /* the rows shown: their boxes animated */
  for (GtkWidget *w = gtk_widget_get_first_child (k->view); w; w = gtk_widget_get_next_sibling (w))
    {
      GtkWidget *row = gtk_widget_get_first_child (w);

      if (row && VG_IS_CONTACT_ROW (row) && vg_contact_row_get_item (VG_CONTACT_ROW (row)) &&
          vg_contact_row_get_item (VG_CONTACT_ROW (row))->user == id)
        vg_contact_row_update_check (VG_CONTACT_ROW (row), TRUE);
    }
  update_chips (k);
  update_hint (k);
  /* a person chosen from a search: the search ends (GroupCreateActivity clears the field) */
  if (on && *gtk_editable_get_text (GTK_EDITABLE (k->entry)))
    gtk_editable_set_text (GTK_EDITABLE (k->entry), "");
}

static void
on_pick_activate (GtkListView *view, guint position, Pick *k)
{
  g_autoptr (VgContactItem) item = g_list_model_get_item (G_LIST_MODEL (gtk_list_view_get_model (view)), position);

  if (item && item->kind == VG_CONTACT_PICK)
    toggle (k, item->user);
}

static void
on_pick_query (GtkEditable *entry, Pick *k)
{
  pick_fill (k);
}

static GtkWidget *group_final_new (GArray *chosen);

static void
on_pick_next (VgTgFab *fab, Pick *k)
{
  vg_ui_push (k->page, group_final_new (k->chosen));
}

static void
on_max (VgEvent *answer, gpointer owner)
{
  Pick *k = g_object_get_data (G_OBJECT (owner), "vg-pick");
  JsonObject *o = answer->json ? json_node_get_object (answer->json) : NULL;

  if (k && o && g_str_equal (answer->type, "optionValueInteger") && vg_json_int (o, "value") > 0)
    {
      k->max = (int) vg_json_int (o, "value");
      update_hint (k);
    }
}

GtkWidget *
vg_new_group_page_new (void)
{
  Pick *k = g_new0 (Pick, 1);
  GtkWidget *box, *body, *field, *icon, *scroll;
  JsonObject *req;

  k->max = MAX_MEMBERS;
  k->chosen = g_array_new (FALSE, FALSE, sizeof (gint64));
  k->store = g_list_store_new (VG_TYPE_CONTACT_ITEM);
  body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  /* FragmentSearchField: the pill, 40 dp r 20, in a 48 dp row */
  field = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (field, "vg-tg-search-pill");
  icon = vg_tg_icon_image ("outline_header_search", 24);
  gtk_widget_add_css_class (icon, "vg-tg-search-pill-icon");
  gtk_box_append (GTK_BOX (field), icon);
  k->entry = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (k->entry), _("Search for people..."));
  gtk_widget_set_hexpand (k->entry, TRUE);
  gtk_box_append (GTK_BOX (field), k->entry);
  g_signal_connect (k->entry, "changed", G_CALLBACK (on_pick_query), k);
  gtk_box_append (GTK_BOX (body), field);
  /* the chosen: FragmentSpansContainer, at most 144 dp before it scrolls */
  k->chips = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (k->chips), GTK_SELECTION_NONE);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (k->chips), 6);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (k->chips), 6);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (k->chips), 20);
  gtk_widget_add_css_class (k->chips, "vg-chips");
  k->chips_scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (k->chips_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (k->chips_scroll), 144);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (k->chips_scroll), TRUE);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (k->chips_scroll), k->chips);
  gtk_widget_set_visible (k->chips_scroll, FALSE);
  gtk_box_append (GTK_BOX (body), k->chips_scroll);
  scroll = list_new (k->store, &k->view, G_CALLBACK (on_pick_activate), k);
  gtk_box_append (GTK_BOX (body), scroll);
  box = vg_ui_page_new (_("New Group"), TRUE, body, &k->bar);
  update_hint (k);
  /* Next: BackDrawable turned to point on */
  k->fab = vg_tg_fab_new ("tg-arrow-forward", NULL, 24, _("Next"));
  g_signal_connect (k->fab, "clicked", G_CALLBACK (on_pick_next), k);
  k->page = with_fab (box, k->fab, 0);
  g_object_set_data_full (G_OBJECT (k->page), "vg-pick", k, pick_free);
  g_object_set_data (G_OBJECT (k->page), "vg-contacts-view", k->view);
  g_object_set_data (G_OBJECT (k->page), "vg-contacts-fab", k->fab);
  g_object_set_data (G_OBJECT (k->page), "vg-contacts-entry", k->entry);
  ask_contacts (k->page, on_pick_loaded);
  req = vg_req ("getOption");
  json_object_set_string_member (req, "name", "supergroup_size_max");
  vg_td_send (vg_app ()->td, req, on_max, k->page);
  return k->page;
}

/* ---- GroupCreateFinalActivity and ChannelCreateActivity: the name ---- */

typedef struct {
  GtkWidget  *page, *name, *description, *fab;
  GArray     *members;          /* NULL: a channel */
  GListStore *store;
  gboolean    busy;
} Final;

static void
final_free (gpointer data)
{
  Final *f = data;

  g_clear_pointer (&f->members, g_array_unref);
  g_clear_object (&f->store);
  g_free (f);
}

/* the 64 dp placeholder: AvatarDrawable.setInfo (5) (avatar_backgroundBlue) and the camera Lottie's first frame;
 * VibeGram sets no photo here (yet) */
#define VG_TYPE_NEW_AVATAR (vg_new_avatar_get_type ())
G_DECLARE_FINAL_TYPE (VgNewAvatar, vg_new_avatar, VG, NEW_AVATAR, GtkWidget)

struct _VgNewAvatar {
  GtkWidget   parent;
  VgTgLottie *camera;
};

G_DEFINE_FINAL_TYPE (VgNewAvatar, vg_new_avatar, GTK_TYPE_WIDGET)

static void
vg_new_avatar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                       int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 64;
}

static void
vg_new_avatar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgNewAvatar *self = VG_NEW_AVATAR (widget);
  GdkRGBA top = vg_tg_color (VG_TG_AVATAR_BACKGROUND_BLUE), bottom = vg_tg_color (VG_TG_AVATAR_BACKGROUND2_BLUE);
  GdkRGBA white = { 1, 1, 1, 1 };
  GskColorStop stops[2] = { { 0, top }, { 1, bottom } };
  GskRoundedRect circle;

  gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT (0, 0, 64, 64), 32);
  gtk_snapshot_push_rounded_clip (snapshot, &circle);
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (0, 0, 64, 64), &GRAPHENE_POINT_INIT (0, 0),
                                       &GRAPHENE_POINT_INIT (0, 64), stops, 2);
  gtk_snapshot_pop (snapshot);
  if (self->camera)
    {
      /* the editor's Lottie, 60 dp in the 64 */
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (2, 2));
      gtk_symbolic_paintable_snapshot_symbolic (GTK_SYMBOLIC_PAINTABLE (self->camera), snapshot, 60, 60, &white, 1);
      gtk_snapshot_restore (snapshot);
    }
}

static void
vg_new_avatar_dispose (GObject *object)
{
  g_clear_object (&VG_NEW_AVATAR (object)->camera);
  G_OBJECT_CLASS (vg_new_avatar_parent_class)->dispose (object);
}

static void
vg_new_avatar_class_init (VgNewAvatarClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_new_avatar_dispose;
  widget_class->measure = vg_new_avatar_measure;
  widget_class->snapshot = vg_new_avatar_snapshot;
}

static void
vg_new_avatar_init (VgNewAvatar *self)
{
  self->camera = vg_tg_lottie_new_from_resource ("/vibeos/VibeGram/tg/lottie/camera.json", 60);
  if (self->camera)
    vg_tg_lottie_set_symbolic (self->camera, TRUE);
  gtk_widget_set_halign (GTK_WIDGET (self), GTK_ALIGN_START);
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_START);
}

static void
on_created (VgEvent *answer, gpointer owner)
{
  Final *f = g_object_get_data (G_OBJECT (owner), "vg-final");
  gint64 chat = answer->chat ? answer->chat->id : answer->chat_id;

  if (f)
    f->busy = FALSE;
  if (chat)
    vg_window_open_chat_alone (owner, chat);
  else if (answer->text)
    vg_ui_toast (owner, answer->text);
}

static void
on_done (VgTgFab *fab, Final *f)
{
  g_autofree char *title = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (f->name))));
  JsonObject *req;

  if (f->busy)
    return;
  if (!*title)
    {
      /* Telegram shakes the field and buzzes: the field takes the focus */
      gtk_widget_grab_focus (f->name);
      gtk_widget_error_bell (f->name);
      return;
    }
  if (f->members && f->members->len)
    {
      req = vg_req ("createNewBasicGroupChat");
      vg_req_ids (req, "user_ids", (const gint64 *) f->members->data, f->members->len);
      json_object_set_string_member (req, "title", title);
      json_object_set_int_member (req, "message_auto_delete_time", 0);
    }
  else
    {
      /* a group of no one yet, or a channel: a supergroup (MessagesController.createChat makes a megagroup then) */
      req = vg_req ("createNewSupergroupChat");
      json_object_set_string_member (req, "title", title);
      json_object_set_boolean_member (req, "is_forum", FALSE);
      json_object_set_boolean_member (req, "is_channel", f->members == NULL);
      json_object_set_string_member (req, "description",
                                     f->description ? gtk_editable_get_text (GTK_EDITABLE (f->description)) : "");
      json_object_set_int_member (req, "message_auto_delete_time", 0);
      json_object_set_boolean_member (req, "for_import", FALSE);
    }
  f->busy = TRUE;
  vg_td_send (vg_app ()->td, req, on_created, f->page);
}

static void
on_name_activate (GtkWidget *entry, Final *f)
{
  on_done (VG_TG_FAB (f->fab), f);
}

/* the avatar and the name field (x 96, the field's line under it) */
static GtkWidget *
name_row (Final *f, const char *hint)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);

  gtk_widget_add_css_class (row, "vg-new-chat-head");
  gtk_box_append (GTK_BOX (row), g_object_new (VG_TYPE_NEW_AVATAR, NULL));
  f->name = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (f->name), hint);
  gtk_widget_add_css_class (f->name, "vg-tg-line-field");
  gtk_widget_add_css_class (f->name, "vg-tg-name-field");
  gtk_widget_set_hexpand (f->name, TRUE);
  gtk_widget_set_valign (f->name, GTK_ALIGN_CENTER);
  g_signal_connect (f->name, "activate", G_CALLBACK (on_name_activate), f);
  gtk_box_append (GTK_BOX (row), f->name);
  return row;
}

static void
on_final_map (GtkWidget *page, Final *f)
{
  gtk_widget_grab_focus (f->name);
}

static GtkWidget *
group_final_new (GArray *chosen)
{
  Final *f = g_new0 (Final, 1);
  GtkWidget *body, *box, *scroll, *view;
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);

  f->members = g_array_copy (chosen);
  f->store = g_list_store_new (VG_TYPE_CONTACT_ITEM);
  body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (body), name_row (f, _("Enter group name")));
  /* the auto-delete row (Auto-Delete Messages, Off) is not here yet */
  g_ptr_array_add (items, vg_contact_item_new (VG_CONTACT_SHADOW));
  if (f->members->len)
    {
      VgContactItem *item = vg_contact_item_new (VG_CONTACT_HEADER);

      item->text = g_strdup_printf (ngettext ("%d member", "%d members", f->members->len), f->members->len);
      g_ptr_array_add (items, item);
      for (guint i = 0; i < f->members->len; i++)
        {
          item = vg_contact_item_new_user (VG_CONTACT_PICK, g_array_index (f->members, gint64, i));
          item->no_check = TRUE;
          item->pad = 3;
          g_ptr_array_add (items, item);
        }
    }
  g_list_store_splice (f->store, 0, 0, items->pdata, items->len);
  scroll = list_new (f->store, &view, NULL, NULL);
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (view), FALSE);
  gtk_box_append (GTK_BOX (body), scroll);
  box = vg_ui_page_new (_("New Group"), TRUE, body, NULL);
  f->fab = vg_tg_fab_new ("checkbig", NULL, 0, _("Done"));
  g_signal_connect (f->fab, "clicked", G_CALLBACK (on_done), f);
  f->page = with_fab (box, f->fab, 0);
  g_object_set_data_full (G_OBJECT (f->page), "vg-final", f, final_free);
  g_object_set_data (G_OBJECT (f->page), "vg-contacts-view", view);
  g_object_set_data (G_OBJECT (f->page), "vg-contacts-fab", f->fab);
  g_object_set_data (G_OBJECT (f->page), "vg-contacts-entry", f->name);
  g_signal_connect (f->page, "map", G_CALLBACK (on_final_map), f);
  return f->page;
}

static void
on_channel_done (GtkWidget *item, Final *f)
{
  on_done (VG_TG_FAB (f->fab), f);
}

GtkWidget *
vg_new_channel_page_new (void)
{
  Final *f = g_new0 (Final, 1);
  GtkWidget *body, *box, *bar, *done, *help;

  body = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (body, "vg-new-channel");
  gtk_box_append (GTK_BOX (body), name_row (f, _("Channel name")));
  /* the description: 18 sp, 24 dp from the sides, 18 under the name */
  f->description = gtk_text_new ();
  gtk_text_set_placeholder_text (GTK_TEXT (f->description), _("Description (optional)"));
  gtk_widget_add_css_class (f->description, "vg-tg-line-field");
  gtk_widget_add_css_class (f->description, "vg-tg-description-field");
  gtk_box_append (GTK_BOX (body), f->description);
  help = gtk_label_new (_("You can provide an optional description for your channel."));
  gtk_label_set_wrap (GTK_LABEL (help), TRUE);
  gtk_label_set_xalign (GTK_LABEL (help), 0);
  gtk_widget_add_css_class (help, "vg-new-channel-help");
  gtk_box_append (GTK_BOX (body), help);
  box = vg_ui_page_new (_("New Channel"), TRUE, body, &bar);
  /* ChannelCreateActivity's Done is the bar's (ic_ab_done, 56 dp wide) */
  done = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (bar), "ic_ab_done", _("Done"));
  g_signal_connect (done, "clicked", G_CALLBACK (on_channel_done), f);
  f->fab = vg_tg_fab_new ("checkbig", NULL, 0, _("Done"));
  gtk_widget_set_visible (f->fab, FALSE);
  f->page = with_fab (box, f->fab, 0);
  g_object_set_data_full (G_OBJECT (f->page), "vg-final", f, final_free);
  g_object_set_data (G_OBJECT (f->page), "vg-contacts-entry", f->name);
  g_object_set_data (G_OBJECT (f->page), "vg-contacts-done", done);
  g_signal_connect (f->page, "map", G_CALLBACK (on_final_map), f);
  return f->page;
}

/* ---- NewContactBottomSheet ---- */

typedef struct {
  GtkWidget *sheet, *first, *last, *phone, *under, *button;
  GWeakRef   from;
} NewContact;

static void
new_contact_free (gpointer data)
{
  NewContact *n = data;

  g_weak_ref_clear (&n->from);
  g_free (n);
}

static void
on_imported (VgEvent *answer, gpointer owner)
{
  NewContact *n = g_object_get_data (G_OBJECT (owner), "vg-new-contact");
  gint64 user = answer->ids && answer->ids->len ? g_array_index (answer->ids, gint64, 0) : 0;
  g_autoptr (GtkWidget) from = NULL;

  if (!n)
    return;
  gtk_widget_set_sensitive (n->button, TRUE);
  if (!user)
    {
      /* NewContactPhoneNotOnTelegram, without its Invite (VibeGram sends no SMS) */
      gtk_label_set_text (GTK_LABEL (n->under), answer->text ? answer->text
                                                             : _("This phone number is not on Telegram."));
      gtk_widget_add_css_class (n->under, "vg-error");
      return;
    }
  from = g_weak_ref_get (&n->from);
  vibeos_sheet_close (VIBEOS_SHEET (n->sheet));
  /* the new contact's chat (Telegram opens their profile) */
  if (from)
    open_user (from, user);
}

static void
on_create_contact (GtkWidget *button, NewContact *n)
{
  g_autofree char *first = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (n->first))));
  g_autofree char *phone = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (n->phone))));
  JsonObject *req, *contact;
  JsonArray *contacts;

  if (!*first)
    {
      gtk_widget_grab_focus (n->first);
      gtk_widget_error_bell (n->first);
      return;
    }
  if (!*phone)
    {
      gtk_widget_grab_focus (n->phone);
      gtk_widget_error_bell (n->phone);
      return;
    }
  req = vg_req ("importContacts");
  contacts = json_array_new ();
  contact = json_object_new ();
  json_object_set_string_member (contact, "@type", "importedContact");
  json_object_set_string_member (contact, "phone_number", phone);
  json_object_set_string_member (contact, "first_name", first);
  json_object_set_string_member (contact, "last_name", gtk_editable_get_text (GTK_EDITABLE (n->last)));
  json_array_add_object_element (contacts, contact);
  json_object_set_array_member (req, "contacts", contacts);
  gtk_widget_set_sensitive (n->button, FALSE);
  gtk_label_set_text (GTK_LABEL (n->under), "");
  vg_td_send (vg_app ()->td, req, on_imported, n->sheet);
}

static GtkWidget *
outline_field (const char *hint, GtkInputPurpose purpose)
{
  GtkWidget *entry = gtk_entry_new ();

  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), hint);
  gtk_entry_set_input_purpose (GTK_ENTRY (entry), purpose);
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_widget_add_css_class (entry, "vg-tg-outline-field");
  return entry;
}

void
vg_new_contact_present (GtkWidget *from)
{
  NewContact *n = g_new0 (NewContact, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);

  g_weak_ref_init (&n->from, from);
  gtk_widget_add_css_class (box, "vg-new-contact");
  n->first = outline_field (_("First name (required)"), GTK_INPUT_PURPOSE_NAME);
  gtk_box_append (GTK_BOX (box), n->first);
  n->last = outline_field (_("Last name (optional)"), GTK_INPUT_PURPOSE_NAME);
  gtk_box_append (GTK_BOX (box), n->last);
  n->phone = outline_field (_("Phone number"), GTK_INPUT_PURPOSE_PHONE);
  gtk_editable_set_text (GTK_EDITABLE (n->phone), "+");
  gtk_box_append (GTK_BOX (box), n->phone);
  n->under = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (n->under), TRUE);
  gtk_label_set_xalign (GTK_LABEL (n->under), 0);
  gtk_widget_add_css_class (n->under, "vg-new-contact-under");
  gtk_box_append (GTK_BOX (box), n->under);
  n->button = gtk_button_new_with_label (_("Create Contact"));
  gtk_widget_add_css_class (n->button, "vibeos-filled-button");
  gtk_widget_add_css_class (n->button, "vg-tg-wide-button");
  g_signal_connect (n->button, "clicked", G_CALLBACK (on_create_contact), n);
  g_signal_connect_swapped (n->phone, "activate", G_CALLBACK (on_create_contact), n);
  gtk_box_append (GTK_BOX (box), n->button);
  n->sheet = vibeos_sheet_new (_("New Contact"));
  vibeos_sheet_set_content (VIBEOS_SHEET (n->sheet), box);
  g_object_set_data_full (G_OBJECT (n->sheet), "vg-new-contact", n, new_contact_free);
  vibeos_sheet_present (VIBEOS_SHEET (n->sheet), from);
  gtk_widget_grab_focus (n->first);
}
