/* vg-chat-list-page: the chat list (vg-pages.h).
 *
 * A GtkListView of VgChatRow over the store's VgChatList, so that only the rows on screen exist, whatever the number
 * of chats: the main list with the archive's row at its top, a folder's (its tab), or the archive. More chats are
 * asked for from TDLib as the end comes near. A tap opens the chat; a long press offers pin, mute, archive, read and
 * lock. The magnifier opens the search: chats by name at once, messages a moment after the typing stops. */
#include "vg-pages.h"

#include "vg-chat-row.h"
#include "vg-format.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef struct {
  GtkWidget   *page, *bar, *tabs, *view, *scroll, *empty, *stack;
  int          list;          /* VG_LIST_MAIN (with the tabs) or VG_LIST_ARCHIVE */
  int          shown;         /* the list shown: the main one, a folder */
  GListStore  *archive_row;   /* 0 or 1 VgChat: the archive's row */
  VgChat      *archive;
  VgChatList  *archive_list;
  GtkWidget   *search, *search_box;
  guint        search_chats_id, search_messages_id;
  GPtrArray   *search_rows;
  guint        search_seq;
  GtkWidget   *more;
} Page;

static Page *
page_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-chat-list-page");
}

/* ---- the archive's row ---- */

static void
update_archive (Page *p)
{
  guint n = g_list_model_get_n_items (G_LIST_MODEL (p->archive_list));
  GString *titles = g_string_new (NULL);
  int unread = 0;

  for (guint i = 0; i < n && i < 40; i++)
    {
      g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (p->archive_list), i);

      if (i < 4)
        g_string_append_printf (titles, "%s%s", i ? ", " : "", chat->title);
      if (chat->unread_count > 0 || chat->marked_unread)
        unread++;
      if (i == 0)
        {
          g_set_object (&p->archive->last_message, chat->last_message);
          g_clear_pointer (&p->archive->time_text, g_free);
        }
    }
  g_free (p->archive->preview_text);
  p->archive->preview_text = g_string_free (titles, FALSE);
  p->archive->unread_count = unread;
  g_signal_emit_by_name (p->archive, "changed");
  if (n > 0 && g_list_model_get_n_items (G_LIST_MODEL (p->archive_row)) == 0)
    g_list_store_append (p->archive_row, p->archive);
  else if (n == 0 && g_list_model_get_n_items (G_LIST_MODEL (p->archive_row)) > 0)
    g_list_store_remove_all (p->archive_row);
}

static void
on_archive_changed (GListModel *model, guint position, guint removed, guint added, Page *p)
{
  /* only the first rows say anything: their titles and the newest time */
  if (position < 40)
    update_archive (p);
}

/* ---- the list ---- */

static void
update_empty (Page *p)
{
  GListModel *model = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (p->view)));
  gboolean empty = g_list_model_get_n_items (model) == 0;

  gtk_stack_set_visible_child (GTK_STACK (p->stack), empty ? p->empty : p->scroll);
}

static void
on_items_changed (GListModel *model, guint position, guint removed, guint added, Page *p)
{
  update_empty (p);
}

static void
show_list (Page *p, int list)
{
  GtkNoSelection *selection;
  GListModel *model;

  p->shown = list;
  if (list == VG_LIST_MAIN)
    {
      GListStore *parts = g_list_store_new (G_TYPE_LIST_MODEL);

      g_list_store_append (parts, p->archive_row);
      g_list_store_append (parts, vg_store_get_list (vg_app ()->store, VG_LIST_MAIN));
      model = G_LIST_MODEL (gtk_flatten_list_model_new (G_LIST_MODEL (parts)));
    }
  else
    model = g_object_ref (G_LIST_MODEL (vg_store_get_list (vg_app ()->store, list)));
  selection = gtk_no_selection_new (model);
  /* the selection lives in the view, which goes before Page does */
  g_signal_connect (selection, "items-changed", G_CALLBACK (on_items_changed), p);
  gtk_list_view_set_model (GTK_LIST_VIEW (p->view), GTK_SELECTION_MODEL (selection));
  g_object_unref (selection);
  update_empty (p);
  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (p->scroll), 0);
}

static void
on_setup (GtkSignalListItemFactory *factory, GtkListItem *item, Page *p)
{
  gtk_list_item_set_child (item, vg_chat_row_new ());
}

static void
on_bind (GtkSignalListItemFactory *factory, GtkListItem *item, Page *p)
{
  vg_chat_row_bind (VG_CHAT_ROW (gtk_list_item_get_child (item)), gtk_list_item_get_item (item), p->shown);
}

static void
on_unbind (GtkSignalListItemFactory *factory, GtkListItem *item, Page *p)
{
  vg_chat_row_unbind (VG_CHAT_ROW (gtk_list_item_get_child (item)));
}

static void
on_activate (GtkListView *view, guint position, Page *p)
{
  GListModel *model = G_LIST_MODEL (gtk_list_view_get_model (view));
  g_autoptr (VgChat) chat = g_list_model_get_item (model, position);

  if (!chat)
    return;
  if (!chat->id)
    vg_window_open_archive (p->page);
  else
    vg_window_open_chat (p->page, chat->id, 0, NULL);
}

static void
on_scrolled (GtkAdjustment *adjustment, Page *p)
{
  double value = gtk_adjustment_get_value (adjustment), page = gtk_adjustment_get_page_size (adjustment);

  if (value + page * 3 >= gtk_adjustment_get_upper (adjustment))
    vg_store_load_more (vg_app ()->store, p->shown);
}

/* ---- a chat's menu ---- */

typedef struct {
  Page   *page;
  gint64  chat;
} ChatAction;

static ChatAction *
chat_action (Page *p, VgChat *chat)
{
  /* kept with the page: a menu's items take a pointer that outlives the menu */
  ChatAction *a = g_new0 (ChatAction, 1);

  a->page = p;
  a->chat = chat->id;
  g_object_set_data_full (G_OBJECT (p->page), "vg-chat-action", a, g_free);
  return a;
}

static JsonObject *
list_json (int list)
{
  JsonObject *o = json_object_new ();

  if (list == VG_LIST_MAIN)
    json_object_set_string_member (o, "@type", "chatListMain");
  else if (list == VG_LIST_ARCHIVE)
    json_object_set_string_member (o, "@type", "chatListArchive");
  else
    {
      json_object_set_string_member (o, "@type", "chatListFolder");
      json_object_set_int_member (o, "chat_folder_id", list);
    }
  return o;
}

static void
on_done (VgEvent *answer, gpointer owner)
{
  if (g_str_equal (answer->type, "error"))
    vg_ui_toast (owner, answer->text && *answer->text ? answer->text : _("That did not work"));
}

static void
act_pin (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);
  const VgPosition *pos = chat ? vg_chat_get_position (chat, a->page->shown) : NULL;
  JsonObject *req = vg_req ("toggleChatIsPinned");

  json_object_set_object_member (req, "chat_list", list_json (a->page->shown));
  json_object_set_int_member (req, "chat_id", a->chat);
  json_object_set_boolean_member (req, "is_pinned", !(pos && pos->pinned));
  vg_td_send (vg_app ()->td, req, on_done, a->page->page);
}

static void
act_mute (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);

  if (chat)
    vg_td_send (vg_app ()->td, vg_chat_mute_request (chat, !vg_chat_is_muted (chat)), on_done, a->page->page);
}

static void
act_archive (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);
  gboolean archived = chat && vg_chat_get_position (chat, VG_LIST_ARCHIVE);
  JsonObject *req = vg_req ("addChatToList");

  json_object_set_int_member (req, "chat_id", a->chat);
  json_object_set_object_member (req, "chat_list", list_json (archived ? VG_LIST_MAIN : VG_LIST_ARCHIVE));
  vg_td_send (vg_app ()->td, req, on_done, a->page->page);
}

static void
act_read (gpointer data)
{
  ChatAction *a = data;
  VgChat *chat = vg_store_get_chat (vg_app ()->store, a->chat);
  JsonObject *req;

  if (!chat)
    return;
  if (chat->unread_count > 0 || chat->marked_unread)
    {
      /* asked for: so even in ghost mode */
      if (chat->last_message)
        {
          gint64 id = chat->last_message->id;

          req = vg_req ("viewMessages");
          json_object_set_int_member (req, "chat_id", chat->id);
          vg_req_ids (req, "message_ids", &id, 1);
          json_object_set_boolean_member (req, "force_read", TRUE);
          vg_td_send (vg_app ()->td, req, NULL, NULL);
        }
      if (chat->marked_unread)
        {
          req = vg_req ("toggleChatIsMarkedAsUnread");
          json_object_set_int_member (req, "chat_id", chat->id);
          json_object_set_boolean_member (req, "is_marked_as_unread", FALSE);
          vg_td_send (vg_app ()->td, req, NULL, NULL);
        }
    }
  else
    {
      req = vg_req ("toggleChatIsMarkedAsUnread");
      json_object_set_int_member (req, "chat_id", chat->id);
      json_object_set_boolean_member (req, "is_marked_as_unread", TRUE);
      vg_td_send (vg_app ()->td, req, on_done, a->page->page);
    }
}

static void
pin_chosen (gboolean ok, gpointer data)
{
  ChatAction *a = data;

  if (ok)
    vg_lock_set_locked (vg_app ()->lock, a->chat, TRUE);
}

static void
unlock_checked (gboolean ok, gpointer data)
{
  ChatAction *a = data;

  if (ok)
    vg_lock_set_locked (vg_app ()->lock, a->chat, FALSE);
}

static ChatAction *
action_copy (ChatAction *a)
{
  return g_memdup2 (a, sizeof *a);
}

static void
act_lock (gpointer data)
{
  ChatAction *a = data;
  VgLock *lock = vg_app ()->lock;

  if (vg_lock_is_locked (lock, a->chat) && vg_lock_has_pin (lock))
    vg_ui_push (a->page->page, vg_lock_page_new (TRUE, _("Unlock chat"), unlock_checked, action_copy (a), g_free));
  else if (vg_lock_has_pin (lock))
    vg_lock_set_locked (lock, a->chat, TRUE);
  else
    vg_ui_push (a->page->page, vg_lock_page_new (FALSE, _("Choose a PIN"), pin_chosen, action_copy (a), g_free));
}

static void
chat_menu (Page *p, VgChat *chat, GtkWidget *anchor)
{
  VibeosMenu *menu = vibeos_menu_new ();
  ChatAction *a = chat_action (p, chat);
  const VgPosition *pos = vg_chat_get_position (chat, p->shown);
  gboolean archived = vg_chat_get_position (chat, VG_LIST_ARCHIVE) != NULL;
  gboolean locked = vg_lock_is_locked (vg_app ()->lock, chat->id) && vg_lock_has_pin (vg_app ()->lock);

  vibeos_menu_append (menu, pos && pos->pinned ? _("Unpin") : _("Pin"), act_pin, a);
  vibeos_menu_append (menu, vg_chat_is_muted (chat) ? _("Unmute") : _("Mute"), act_mute, a);
  vibeos_menu_append (menu, archived ? _("Unarchive") : _("Archive"), act_archive, a);
  vibeos_menu_append (menu, chat->unread_count > 0 || chat->marked_unread ? _("Mark as read") : _("Mark as unread"),
                      act_read, a);
  vibeos_menu_append (menu, locked ? _("Unlock chat") : _("Lock chat"), act_lock, a);
  vibeos_menu_present (menu, anchor);
}

static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, Page *p)
{
  GtkWidget *picked = gtk_widget_pick (p->view, x, y, GTK_PICK_DEFAULT);
  GtkWidget *row = picked ? gtk_widget_get_ancestor (picked, VG_TYPE_CHAT_ROW) : NULL;
  VgChat *chat = row ? vg_chat_row_get_chat (VG_CHAT_ROW (row)) : NULL;

  if (!chat || !chat->id)
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  chat_menu (p, chat, row);
}

/* ---- the folders ---- */

static void
on_tab (GtkWidget *tabs, int index, gpointer data)
{
  Page *p = data;
  GArray *folders = vg_store_get_folders (vg_app ()->store);

  show_list (p, index == 0 || index > (int) folders->len ? VG_LIST_MAIN
                                                         : g_array_index (folders, VgFolder, index - 1).id);
}

static void
update_tabs (Page *p)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);
  int selected = 0;

  vg_tabs_clear (p->tabs);
  gtk_widget_set_visible (p->tabs, folders->len > 0);
  if (!folders->len)
    {
      if (p->shown != VG_LIST_MAIN)
        show_list (p, VG_LIST_MAIN);
      return;
    }
  vg_tabs_append (p->tabs, _("All chats"));
  for (guint i = 0; i < folders->len; i++)
    {
      VgFolder *folder = &g_array_index (folders, VgFolder, i);

      vg_tabs_append (p->tabs, folder->name);
      if (folder->id == p->shown)
        selected = i + 1;
    }
  vg_tabs_set_selected (p->tabs, selected);
  if (selected == 0 && p->shown != VG_LIST_MAIN)
    show_list (p, VG_LIST_MAIN);
}

/* ---- search ---- */

static void
search_clear (Page *p)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (p->search_box)))
    gtk_box_remove (GTK_BOX (p->search_box), child);
}

static void
on_result_pressed (GtkGestureClick *gesture, int n, double x, double y, Page *p)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  VgChat *chat = vg_chat_row_get_chat (VG_CHAT_ROW (row));
  gint64 *id = g_object_get_data (G_OBJECT (row), "vg-message");
  gint64 message = id ? *id : 0;

  if (!chat)
    return;
  vibeos_search_view_close (VIBEOS_SEARCH_VIEW (p->search));
  vg_window_open_chat (p->page, chat->id, message, NULL);
}

static GtkWidget *
result_row (Page *p, VgChat *chat, VgMessage *message)
{
  GtkWidget *row = vg_chat_row_new ();
  GtkGesture *click = gtk_gesture_click_new ();

  if (message)
    {
      vg_chat_row_bind_message (VG_CHAT_ROW (row), chat, message);
      g_object_set_data_full (G_OBJECT (row), "vg-message", g_memdup2 (&message->id, sizeof message->id), g_free);
    }
  else
    vg_chat_row_bind (VG_CHAT_ROW (row), chat, VG_LIST_MAIN);
  g_signal_connect (click, "released", G_CALLBACK (on_result_pressed), p);
  gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (click));
  gtk_widget_set_cursor_from_name (row, "pointer");
  return row;
}

static GtkWidget *
section_label (const char *text)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_add_css_class (label, "vg-search-section");
  return label;
}

static void
on_found_chats (VgEvent *answer, gpointer owner)
{
  Page *p = page_of (owner);

  if (!p || !p->search || GPOINTER_TO_UINT (g_object_get_data (owner, "vg-search-seq")) != p->search_seq)
    return;
  if (!answer->ids || !answer->ids->len)
    return;
  {
    GtkWidget *label = section_label (_("Chats"));

    gtk_box_prepend (GTK_BOX (p->search_box), label);
    for (guint i = 0; i < answer->ids->len; i++)
      {
        VgChat *chat = vg_store_get_chat (vg_app ()->store, g_array_index (answer->ids, gint64, i));

        if (chat)
          {
            GtkWidget *row = result_row (p, chat, NULL);

            gtk_box_insert_child_after (GTK_BOX (p->search_box), row, label);
            label = row;
          }
      }
  }
}

static void
on_found_messages (VgEvent *answer, gpointer owner)
{
  Page *p = page_of (owner);

  if (!p || !p->search || GPOINTER_TO_UINT (g_object_get_data (owner, "vg-search-seq")) != p->search_seq)
    return;
  if (!answer->messages || !answer->messages->len)
    return;
  gtk_box_append (GTK_BOX (p->search_box), section_label (_("Messages")));
  for (guint i = 0; i < answer->messages->len; i++)
    {
      VgMessage *m = answer->messages->pdata[i];
      VgChat *chat = vg_store_get_chat (vg_app ()->store, m->chat_id);

      if (chat && !(vg_lock_is_locked (vg_app ()->lock, chat->id) && vg_lock_has_pin (vg_app ()->lock)))
        gtk_box_append (GTK_BOX (p->search_box), result_row (p, chat, m));
    }
}

static gboolean
search_messages (gpointer data)
{
  Page *p = data;
  const char *text = vibeos_search_view_get_text (VIBEOS_SEARCH_VIEW (p->search));
  JsonObject *req = vg_req ("searchMessages");

  p->search_messages_id = 0;
  json_object_set_string_member (req, "query", text);
  json_object_set_string_member (req, "offset", "");
  json_object_set_int_member (req, "limit", 30);
  vg_td_send (vg_app ()->td, req, on_found_messages, p->page);
  return G_SOURCE_REMOVE;
}

static gboolean
search_chats (gpointer data)
{
  Page *p = data;
  const char *text = vibeos_search_view_get_text (VIBEOS_SEARCH_VIEW (p->search));
  JsonObject *req = vg_req ("searchChats");

  p->search_chats_id = 0;
  json_object_set_string_member (req, "query", text);
  json_object_set_int_member (req, "limit", 20);
  vg_td_send (vg_app ()->td, req, on_found_chats, p->page);
  return G_SOURCE_REMOVE;
}

static void
on_search_changed (GtkWidget *view, const char *text, Page *p)
{
  g_clear_handle_id (&p->search_chats_id, g_source_remove);
  g_clear_handle_id (&p->search_messages_id, g_source_remove);
  p->search_seq++;
  g_object_set_data (G_OBJECT (p->page), "vg-search-seq", GUINT_TO_POINTER (p->search_seq));
  search_clear (p);
  if (!text || !*text)
    return;
  p->search_chats_id = g_timeout_add (150, search_chats, p);
  p->search_messages_id = g_timeout_add (600, search_messages, p);
}

static void
on_search_closed (GtkWidget *view, Page *p)
{
  g_clear_handle_id (&p->search_chats_id, g_source_remove);
  g_clear_handle_id (&p->search_messages_id, g_source_remove);
  p->search_seq++;
  g_object_set_data (G_OBJECT (p->page), "vg-search-seq", GUINT_TO_POINTER (p->search_seq));
  g_clear_object (&p->search);
}

static void
on_search (GtkWidget *button, Page *p)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  if (p->search)
    return;
  p->search = g_object_ref_sink (vibeos_search_view_new (_("Search chats and messages")));
  p->search_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (p->search_box, "vg-search-results");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), p->search_box);
  vibeos_search_view_set_content (VIBEOS_SEARCH_VIEW (p->search), scroll);
  g_signal_connect (p->search, "search-changed", G_CALLBACK (on_search_changed), p);
  g_signal_connect (p->search, "search-activated", G_CALLBACK (on_search_changed), p);
  g_signal_connect (p->search, "closed", G_CALLBACK (on_search_closed), p);
  vibeos_search_view_open (VIBEOS_SEARCH_VIEW (p->search), p->page);
}

gboolean
vg_chat_list_page_back (GtkWidget *page)
{
  Page *p = g_object_get_data (G_OBJECT (page), "vg-chat-list-page");

  if (!p || !p->search)
    return FALSE;
  vibeos_search_view_close (VIBEOS_SEARCH_VIEW (p->search));
  return TRUE;
}

/* ---- the menu ---- */

static void
menu_settings (gpointer data)
{
  vg_window_open_settings (((Page *) data)->page);
}

static void
menu_archive (gpointer data)
{
  vg_window_open_archive (((Page *) data)->page);
}

static void
on_more (GtkWidget *button, Page *p)
{
  VibeosMenu *menu = vibeos_menu_new ();

  if (p->list == VG_LIST_MAIN)
    vibeos_menu_append (menu, _("Archived chats"), menu_archive, p);
  vibeos_menu_append (menu, _("Settings"), menu_settings, p);
  vg_window_menu_common (p->page, menu);
  vibeos_menu_present (menu, button);
}

/* ---- the page ---- */

static void
page_free (gpointer data)
{
  Page *p = data;

  g_clear_handle_id (&p->search_chats_id, g_source_remove);
  g_clear_handle_id (&p->search_messages_id, g_source_remove);
  if (p->archive_list)
    g_signal_handlers_disconnect_by_data (p->archive_list, p);
  g_signal_handlers_disconnect_by_data (vg_app ()->store, p);
  g_clear_object (&p->archive_row);
  g_clear_object (&p->archive);
  g_clear_object (&p->search);
  g_free (p);
}

GtkWidget *
vg_chat_list_page_new (int list)
{
  Page *p = g_new0 (Page, 1);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  GtkGesture *long_press = gtk_gesture_long_press_new ();
  GtkWidget *button;

  p->list = p->shown = list;
  p->page = vg_ui_page_new (list == VG_LIST_ARCHIVE ? _("Archived chats") : _("VibeGram"), list == VG_LIST_ARCHIVE,
                            column, &p->bar);
  g_object_set_data_full (G_OBJECT (p->page), "vg-chat-list-page", p, page_free);
  button = vg_ui_bar_action (p->bar, "vg-search-symbolic", _("Search"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_search), p);
  p->more = vg_ui_bar_action (p->bar, "vibeos-more-symbolic", _("More options"));
  g_signal_connect (p->more, "clicked", G_CALLBACK (on_more), p);

  p->tabs = vg_tabs_new (on_tab, p);
  gtk_widget_set_visible (p->tabs, FALSE);
  gtk_box_append (GTK_BOX (column), p->tabs);

  g_signal_connect (factory, "setup", G_CALLBACK (on_setup), p);
  g_signal_connect (factory, "bind", G_CALLBACK (on_bind), p);
  g_signal_connect (factory, "unbind", G_CALLBACK (on_unbind), p);
  p->view = gtk_list_view_new (NULL, factory);
  gtk_widget_add_css_class (p->view, "vg-chat-list");
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (p->view), TRUE);
  g_signal_connect (p->view, "activate", G_CALLBACK (on_activate), p);
  g_signal_connect (long_press, "pressed", G_CALLBACK (on_long_press), p);
  gtk_widget_add_controller (p->view, GTK_EVENT_CONTROLLER (long_press));
  p->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (p->scroll), p->view);
  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll)), "value-changed",
                    G_CALLBACK (on_scrolled), p);
  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (p->scroll)), "changed",
                    G_CALLBACK (on_scrolled), p);
  p->empty = vg_ui_empty_state ("vg-chats-symbolic", list == VG_LIST_ARCHIVE ? _("No archived chats")
                                                                             : _("No chats yet"), NULL);
  p->stack = gtk_stack_new ();
  gtk_stack_add_child (GTK_STACK (p->stack), p->scroll);
  gtk_stack_add_child (GTK_STACK (p->stack), p->empty);
  gtk_widget_set_vexpand (p->stack, TRUE);
  gtk_box_append (GTK_BOX (column), p->stack);

  p->archive_row = g_list_store_new (VG_TYPE_CHAT);
  if (list == VG_LIST_MAIN)
    {
      p->archive = g_object_new (VG_TYPE_CHAT, NULL);
      p->archive->kind = VG_CHAT_CHANNEL;
      p->archive_list = vg_store_get_list (vg_app ()->store, VG_LIST_ARCHIVE);
      g_signal_connect (p->archive_list, "items-changed", G_CALLBACK (on_archive_changed), p);
      update_archive (p);
      g_signal_connect_swapped (vg_app ()->store, "folders-changed", G_CALLBACK (update_tabs), p);
      update_tabs (p);
    }
  show_list (p, list);
  return p->page;
}

GtkWidget *
vg_chat_list_page_get_scroller (GtkWidget *page)
{
  return page_of (page)->scroll;
}

/* VIBEGRAM_START's: tab:N, menu, search:TEXT, chatmenu:N (a row's long press) */
void
vg_chat_list_page_start (GtkWidget *page, const char *what)
{
  Page *p = page_of (page);
  g_auto (GStrv) parts = g_strsplit (what, ":", 2);
  const char *arg = parts[1] ? parts[1] : "";

  if (g_str_equal (parts[0], "tab") && atoi (arg) < (int) vg_tabs_get_count (p->tabs))
    {
      vg_tabs_set_selected (p->tabs, atoi (arg));
      on_tab (p->tabs, atoi (arg), p);
    }
  else if (g_str_equal (parts[0], "menu"))
    on_more (p->more, p);
  else if (g_str_equal (parts[0], "search"))
    {
      on_search (NULL, p);
      vibeos_search_view_set_text (VIBEOS_SEARCH_VIEW (p->search), arg);
    }
  else if (g_str_equal (parts[0], "chatmenu"))
    {
      GListModel *model = G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (p->view)));
      g_autoptr (VgChat) chat = g_list_model_get_item (model, atoi (arg));

      if (chat && chat->id)
        chat_menu (p, chat, p->view);
    }
}
