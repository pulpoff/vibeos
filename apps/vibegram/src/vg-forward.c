/* vg-forward: the chat a message is forwarded to, and the forward (vg-forward.h). */
#include "vg-forward.h"

#include "vg-app.h"
#include "vg-avatar.h"
#include "vg-td.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

typedef struct {
  GtkWidget        *sheet, *entry, *view, *empty;
  GtkCustomFilter  *filter;
  GtkFilterListModel *filtered;
  GWeakRef          from;
  gint64            chat_id, message_id;
  char             *query;           /* casefolded, "" for all */
  gboolean          done;            /* forwarded: the sheet closing, a second tap not sent again */
} Forward;

static void
forward_free (gpointer data)
{
  Forward *f = data;

  g_clear_object (&f->filtered);
  g_weak_ref_clear (&f->from);
  g_free (f->query);
  g_free (f);
}

static Forward *
forward_of (GtkWidget *sheet)
{
  return sheet ? g_object_get_data (G_OBJECT (sheet), "vg-forward") : NULL;
}

/* the chats a forward may go to: those the account can write in, whose names have the search in them */
static gboolean
keep (gpointer item, gpointer data)
{
  Forward *f = data;
  VgChat *chat = item;
  g_autofree char *title = NULL;

  if (!chat->can_send)
    return FALSE;
  if (!*f->query)
    return TRUE;
  title = g_utf8_casefold (chat->title ? chat->title : "", -1);
  return strstr (title, f->query) != NULL;
}

static void
update_empty (Forward *f)
{
  gtk_widget_set_visible (f->empty, g_list_model_get_n_items (G_LIST_MODEL (f->filtered)) == 0);
}

static void
on_search (GtkEditable *entry, Forward *f)
{
  g_free (f->query);
  f->query = g_utf8_casefold (gtk_editable_get_text (entry), -1);
  gtk_filter_changed (GTK_FILTER (f->filter), GTK_FILTER_CHANGE_DIFFERENT);
  update_empty (f);
}

typedef struct {
  GWeakRef from;
  char    *title;
} Sent;

static void
on_forwarded (VgEvent *answer, gpointer owner)
{
  Sent *s = g_object_get_data (owner, "vg-forward-sent");
  g_autoptr (GtkWidget) from = g_weak_ref_get (&s->from);
  /* TRANSLATORS: %s is the chat's name */
  g_autofree char *text = g_str_equal (answer->type, "error") ? g_strdup (_("Could not forward the message"))
                                                              : g_strdup_printf (_("Forwarded to %s"), s->title);

  if (from)
    vg_ui_toast (from, text);
  g_object_unref (owner);
}

static void
sent_free (gpointer data)
{
  Sent *s = data;

  g_weak_ref_clear (&s->from);
  g_free (s->title);
  g_free (s);
}

static void
forward_to (Forward *f, VgChat *chat)
{
  g_autoptr (GtkWidget) from = g_weak_ref_get (&f->from);
  JsonObject *req = vg_req ("forwardMessages");
  GObject *carrier;
  Sent *s;

  if (f->done)
    {
      json_object_unref (req);
      return;
    }
  f->done = TRUE;
  carrier = g_object_new (G_TYPE_OBJECT, NULL);
  s = g_new0 (Sent, 1);
  json_object_set_int_member (req, "chat_id", chat->id);
  json_object_set_int_member (req, "from_chat_id", f->chat_id);
  vg_req_ids (req, "message_ids", &f->message_id, 1);
  json_object_set_boolean_member (req, "send_copy", FALSE);
  json_object_set_boolean_member (req, "remove_caption", FALSE);
  g_weak_ref_init (&s->from, from);
  s->title = g_strdup (chat->title);
  g_object_set_data_full (carrier, "vg-forward-sent", s, sent_free);
  /* the carrier lives until the answer, which drops it */
  vg_td_send (vg_app ()->td, req, on_forwarded, carrier);
  vibeos_sheet_close (VIBEOS_SHEET (f->sheet));
}

static void
on_activate (GtkListView *view, guint position, Forward *f)
{
  g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (f->filtered), position);

  if (chat)
    forward_to (f, chat);
}

static void
setup_row (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *avatar = vg_avatar_new (40), *title = gtk_label_new (NULL);

  gtk_widget_add_css_class (row, "vg-forward-row");
  gtk_label_set_xalign (GTK_LABEL (title), 0);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (title, TRUE);
  gtk_box_append (GTK_BOX (row), avatar);
  gtk_box_append (GTK_BOX (row), title);
  g_object_set_data (G_OBJECT (row), "vg-avatar", avatar);
  g_object_set_data (G_OBJECT (row), "vg-title", title);
  gtk_list_item_set_child (item, row);
}

static void
bind_row (GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
  VgChat *chat = gtk_list_item_get_item (item);
  GtkWidget *row = gtk_list_item_get_child (item);

  vg_avatar_set_chat (g_object_get_data (G_OBJECT (row), "vg-avatar"), chat);
  gtk_label_set_text (g_object_get_data (G_OBJECT (row), "vg-title"), chat->title);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, chat->title, -1);
}

void
vg_forward_open (GtkWidget *from, gint64 chat_id, gint64 message_id)
{
  Forward *f;
  GtkWidget *box, *scroll;
  GtkListItemFactory *factory;
  GtkNoSelection *selection;

  if (!gtk_widget_get_root (from) || !vg_app ()->td)
    return;
  f = g_new0 (Forward, 1);
  g_weak_ref_init (&f->from, from);
  f->chat_id = chat_id;
  f->message_id = message_id;
  f->query = g_strdup ("");
  f->sheet = vibeos_sheet_new (_("Forward to"));
  gtk_widget_add_css_class (f->sheet, "vg-forward-sheet");
  g_object_set_data_full (G_OBJECT (f->sheet), "vg-forward", f, forward_free);

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  f->entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (f->entry), _("Search"));
  gtk_widget_add_css_class (f->entry, "vg-attach-caption");
  gtk_widget_add_css_class (f->entry, "vg-forward-search");
  g_signal_connect (f->entry, "changed", G_CALLBACK (on_search), f);
  gtk_box_append (GTK_BOX (box), f->entry);

  f->filter = gtk_custom_filter_new (keep, f, NULL);
  f->filtered = gtk_filter_list_model_new (g_object_ref (G_LIST_MODEL (vg_store_get_list (vg_app ()->store,
                                                                                          VG_LIST_MAIN))),
                                           GTK_FILTER (f->filter));
  factory = gtk_signal_list_item_factory_new ();
  g_signal_connect (factory, "setup", G_CALLBACK (setup_row), NULL);
  g_signal_connect (factory, "bind", G_CALLBACK (bind_row), NULL);
  selection = gtk_no_selection_new (g_object_ref (G_LIST_MODEL (f->filtered)));
  f->view = gtk_list_view_new (GTK_SELECTION_MODEL (selection), factory);
  gtk_list_view_set_single_click_activate (GTK_LIST_VIEW (f->view), TRUE);
  gtk_widget_add_css_class (f->view, "vg-forward-list");
  g_signal_connect (f->view, "activate", G_CALLBACK (on_activate), f);
  scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), f->view);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_widget_set_size_request (scroll, -1, 360);
  gtk_box_append (GTK_BOX (box), scroll);
  f->empty = gtk_label_new (_("No chats found"));
  gtk_widget_add_css_class (f->empty, "vg-info-empty");
  gtk_box_append (GTK_BOX (box), f->empty);
  update_empty (f);

  vibeos_sheet_set_content (VIBEOS_SHEET (f->sheet), box);
  vibeos_sheet_set_full_height (VIBEOS_SHEET (f->sheet), TRUE);
  vibeos_sheet_set_content_width (VIBEOS_SHEET (f->sheet), 480);
  vibeos_sheet_present (VIBEOS_SHEET (f->sheet), from);
}

static GtkWidget *
open_sheet (GtkWidget *window)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = overlay ? gtk_widget_get_last_child (GTK_WIDGET (overlay)) : NULL; child;
       child = gtk_widget_get_prev_sibling (child))
    if (forward_of (child))
      return child;
  return NULL;
}

gboolean
vg_forward_step (GtkWidget *window, const char *what)
{
  Forward *f = forward_of (open_sheet (window));

  if (!f || f->done)
    return FALSE;
  if (g_str_has_prefix (what, "search:"))
    gtk_editable_set_text (GTK_EDITABLE (f->entry), what + 7);
  else if (g_str_has_prefix (what, "chat:"))
    {
      VgChat *chat = vg_store_get_chat (vg_app ()->store, g_ascii_strtoll (what + 5, NULL, 10));

      if (!chat || !keep (chat, f))
        return FALSE;
      forward_to (f, chat);
    }
  else
    return FALSE;
  return TRUE;
}

int
vg_forward_count (GtkWidget *window)
{
  Forward *f = forward_of (open_sheet (window));

  return f && !f->done ? (int) g_list_model_get_n_items (G_LIST_MODEL (f->filtered)) : -1;
}
