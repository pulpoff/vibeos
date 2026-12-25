/* VgStore, VgChat and VgChatList (vg-store.h). */
#include "vg-store.h"

#include <glib/gi18n.h>
#include <string.h>

/* ---- VgChat ---- */

G_DEFINE_FINAL_TYPE (VgChat, vg_chat, G_TYPE_OBJECT)

static guint chat_changed_signal;

static void
vg_chat_finalize (GObject *object)
{
  VgChat *self = VG_CHAT (object);

  g_free (self->title);
  vg_file_info_clear (&self->photo);
  g_clear_pointer (&self->photo_mini, g_bytes_unref);
  g_clear_object (&self->last_message);
  g_array_unref (self->positions);
  g_clear_pointer (&self->notify, json_object_unref);
  g_free (self->action);
  g_free (self->time_text);
  g_free (self->preview_text);
  G_OBJECT_CLASS (vg_chat_parent_class)->finalize (object);
}

static void
vg_chat_class_init (VgChatClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_chat_finalize;
  chat_changed_signal = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 0);
}

static void
vg_chat_init (VgChat *self)
{
  self->positions = g_array_new (FALSE, TRUE, sizeof (VgPosition));
}

const VgPosition *
vg_chat_get_position (VgChat *chat, int list)
{
  for (guint i = 0; i < chat->positions->len; i++)
    {
      const VgPosition *p = &g_array_index (chat->positions, VgPosition, i);

      if (p->list == list)
        return p->order ? p : NULL;
    }
  return NULL;
}

static gint64
chat_order (VgChat *chat, int list)
{
  const VgPosition *p = vg_chat_get_position (chat, list);

  return p ? p->order : 0;
}

/* ---- VgChatList ---- */

struct _VgChatList {
  GObject    parent;
  int        list;
  GPtrArray *chats;           /* VgChat, by order, highest first */
  gboolean   complete, loading;
};

static GType
chat_list_item_type (GListModel *model)
{
  return VG_TYPE_CHAT;
}

static guint
chat_list_n_items (GListModel *model)
{
  return VG_CHAT_LIST (model)->chats->len;
}

static gpointer
chat_list_item (GListModel *model, guint position)
{
  VgChatList *self = VG_CHAT_LIST (model);

  return position < self->chats->len ? g_object_ref (self->chats->pdata[position]) : NULL;
}

static void
chat_list_model_init (GListModelInterface *iface)
{
  iface->get_item_type = chat_list_item_type;
  iface->get_n_items = chat_list_n_items;
  iface->get_item = chat_list_item;
}

G_DEFINE_FINAL_TYPE_WITH_CODE (VgChatList, vg_chat_list, G_TYPE_OBJECT,
                               G_IMPLEMENT_INTERFACE (G_TYPE_LIST_MODEL, chat_list_model_init))

static void
vg_chat_list_finalize (GObject *object)
{
  g_ptr_array_unref (VG_CHAT_LIST (object)->chats);
  G_OBJECT_CLASS (vg_chat_list_parent_class)->finalize (object);
}

static void
vg_chat_list_class_init (VgChatListClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_chat_list_finalize;
}

static void
vg_chat_list_init (VgChatList *self)
{
  self->chats = g_ptr_array_new_with_free_func (g_object_unref);
}

int
vg_chat_list_get_list (VgChatList *self)
{
  return self->list;
}

gboolean
vg_chat_list_is_complete (VgChatList *self)
{
  return self->complete;
}

/* (order, id) before (other's): higher orders first, then higher ids */
static gboolean
before (gint64 order, gint64 id, gint64 other_order, gint64 other_id)
{
  return order > other_order || (order == other_order && id > other_id);
}

/* the index (order, id) has or would have */
static guint
lower_bound (VgChatList *self, gint64 order, gint64 id)
{
  guint lo = 0, hi = self->chats->len;

  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;
      VgChat *c = self->chats->pdata[mid];

      if (before (chat_order (c, self->list), c->id, order, id))
        lo = mid + 1;
      else
        hi = mid;
    }
  return lo;
}

int
vg_chat_list_find (VgChatList *self, VgChat *chat)
{
  gint64 order = chat_order (chat, self->list);
  guint i = lower_bound (self, order, chat->id);

  if (order && i < self->chats->len && self->chats->pdata[i] == chat)
    return i;
  /* not where its order says: look through (an order changed before the list was told) */
  for (i = 0; i < self->chats->len; i++)
    if (self->chats->pdata[i] == chat)
      return i;
  return -1;
}

/* the chat moved within the list, or into or out of it: `old_order` its order before (0: it was not in it) */
static void
chat_list_moved (VgChatList *self, VgChat *chat, gint64 old_order)
{
  gint64 order = chat_order (chat, self->list);
  int from = -1;
  guint to;

  if (old_order)
    {
      guint i = lower_bound (self, old_order, chat->id);

      from = i < self->chats->len && self->chats->pdata[i] == chat ? (int) i : -1;
      if (from < 0)
        for (i = 0; i < self->chats->len; i++)
          if (self->chats->pdata[i] == chat)
            {
              from = i;
              break;
            }
    }
  if (from >= 0)
    {
      VgChat *c = g_ptr_array_steal_index (self->chats, from);

      if (!order)
        {
          g_object_unref (c);
          g_list_model_items_changed (G_LIST_MODEL (self), from, 1, 0);
          return;
        }
      to = lower_bound (self, order, chat->id);
      g_ptr_array_insert (self->chats, to, c);
      if ((int) to == from)
        return;   /* in its place still: its row draws the change itself */
      /* one change over the rows from where it was to where it is: the list view keeps those rows' widgets (they
       * are the same chats) and its place on screen. A removal and an insertion apart can leave GTK 4.18's list
       * view, when the removed row is one it tracks (the one at the top as it scrolls), with a tile it trips on. */
      g_list_model_items_changed (G_LIST_MODEL (self), MIN ((guint) from, to), ABS ((int) to - from) + 1,
                                  ABS ((int) to - from) + 1);
      return;
    }
  if (!order)
    return;
  to = lower_bound (self, order, chat->id);
  g_ptr_array_insert (self->chats, to, g_object_ref (chat));
  g_list_model_items_changed (G_LIST_MODEL (self), to, 0, 1);
}

/* ---- VgStore ---- */

/* a list's unread counts: messages (unmuted, all), chats (unmuted, all) */
typedef struct {
  guint counts[4];
} Unread;

struct _VgStore {
  GObject     parent;

  VgTd       *td;
  char       *auth;
  JsonNode   *auth_json;
  char       *connection;
  gint64      my_id;

  GHashTable *chats;          /* gint64 id -> VgChat */
  GHashTable *lists;          /* int list -> VgChatList */
  GHashTable *users;          /* gint64 -> VgUserData */
  GHashTable *groups;         /* gint64 basic group id -> member count + 1 */
  GHashTable *supergroups;    /* gint64 -> member count + 1 */
  GHashTable *group_sends;    /* gint64 basic group id -> the user's status: may write (1), not (0), as members (-1); + 2 */
  GHashTable *supergroup_sends;
  GHashTable *files;          /* int -> VgFileInfo */
  GHashTable *downloads;      /* int file id -> in TDLib's list of downloads: 1, or 2 when paused there */
  GArray     *folders;        /* VgFolder */
  int         main_position;  /* updateChatFolders' main_chat_list_position */
  GHashTable *unread;         /* int list -> Unread */
  int         scope_mute[3];  /* private, groups, channels */
  guint       action_timer;
};

enum {
  SIG_AUTH, SIG_CONNECTION, SIG_FOLDERS, SIG_CHAT, SIG_USER, SIG_FILE, SIG_NEW_MESSAGE, SIG_SENT, SIG_CONTENT,
  SIG_EDITED, SIG_DELETED, SIG_READ, SIG_UNREAD, SIG_UPDATE, N_SIGNALS
};
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (VgStore, vg_store, G_TYPE_OBJECT)

static void
folder_clear (gpointer data)
{
  g_free (((VgFolder *) data)->name);
}

static void
file_free (gpointer data)
{
  vg_file_info_clear (data);
  g_free (data);
}

static void
vg_store_finalize (GObject *object)
{
  VgStore *self = VG_STORE (object);

  g_clear_handle_id (&self->action_timer, g_source_remove);
  g_hash_table_unref (self->chats);
  g_hash_table_unref (self->lists);
  g_hash_table_unref (self->users);
  g_hash_table_unref (self->groups);
  g_hash_table_unref (self->supergroups);
  g_hash_table_unref (self->group_sends);
  g_hash_table_unref (self->supergroup_sends);
  g_hash_table_unref (self->files);
  g_hash_table_unref (self->downloads);
  g_array_unref (self->folders);
  g_hash_table_unref (self->unread);
  g_clear_pointer (&self->auth_json, json_node_unref);
  g_free (self->auth);
  g_free (self->connection);
  g_clear_object (&self->td);
  G_OBJECT_CLASS (vg_store_parent_class)->finalize (object);
}

static void
vg_store_class_init (VgStoreClass *klass)
{
  GType type = G_TYPE_FROM_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = vg_store_finalize;
  signals[SIG_AUTH] = g_signal_new ("auth-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIG_CONNECTION] = g_signal_new ("connection-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                          G_TYPE_NONE, 0);
  signals[SIG_FOLDERS] = g_signal_new ("folders-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 0);
  signals[SIG_CHAT] = g_signal_new ("chat-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                    VG_TYPE_CHAT);
  signals[SIG_USER] = g_signal_new ("user-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                    G_TYPE_INT64);
  signals[SIG_FILE] = g_signal_new ("file-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                    G_TYPE_INT);
  signals[SIG_NEW_MESSAGE] = g_signal_new ("new-message", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                           G_TYPE_NONE, 1, VG_TYPE_MESSAGE);
  signals[SIG_SENT] = g_signal_new ("message-sent", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2,
                                    VG_TYPE_MESSAGE, G_TYPE_INT64);
  signals[SIG_CONTENT] = g_signal_new ("message-content", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 3, G_TYPE_INT64, G_TYPE_INT64, VG_TYPE_MESSAGE);
  signals[SIG_EDITED] = g_signal_new ("message-edited", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE,
                                      3, G_TYPE_INT64, G_TYPE_INT64, G_TYPE_INT64);
  signals[SIG_DELETED] = g_signal_new ("messages-deleted", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 3, G_TYPE_INT64, G_TYPE_ARRAY, G_TYPE_BOOLEAN);
  signals[SIG_READ] = g_signal_new ("chat-read", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1,
                                    VG_TYPE_CHAT);
  signals[SIG_UNREAD] = g_signal_new ("unread-changed", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE,
                                      1, G_TYPE_INT);
  /* an update the store keeps nothing of (updateCall, updateNewCallSignalingData: the calls, src/call): its type
   * and its JSON object */
  signals[SIG_UPDATE] = g_signal_new ("update", type, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2,
                                      G_TYPE_STRING, G_TYPE_POINTER);
}

static void
vg_store_init (VgStore *self)
{
  self->chats = g_hash_table_new_full (g_int64_hash, g_int64_equal, NULL, g_object_unref);
  self->lists = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_object_unref);
  self->users = g_hash_table_new_full (g_int64_hash, g_int64_equal, NULL, (GDestroyNotify) vg_user_data_free);
  self->groups = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->supergroups = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->group_sends = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->supergroup_sends = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  self->files = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, file_free);
  self->downloads = g_hash_table_new (g_direct_hash, g_direct_equal);
  self->folders = g_array_new (FALSE, TRUE, sizeof (VgFolder));
  self->unread = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  g_array_set_clear_func (self->folders, folder_clear);
  self->auth = g_strdup ("");
  self->connection = g_strdup ("");
}

void
vg_store_reset (VgStore *self)
{
  g_hash_table_remove_all (self->lists);
  g_hash_table_remove_all (self->chats);
  g_hash_table_remove_all (self->users);
  g_hash_table_remove_all (self->groups);
  g_hash_table_remove_all (self->supergroups);
  g_hash_table_remove_all (self->group_sends);
  g_hash_table_remove_all (self->supergroup_sends);
  g_hash_table_remove_all (self->files);
  g_hash_table_remove_all (self->downloads);
  g_array_set_size (self->folders, 0);
  self->main_position = 0;
  g_hash_table_remove_all (self->unread);
  self->my_id = 0;
  g_signal_emit (self, signals[SIG_FOLDERS], 0);
}

VgTd *
vg_store_get_td (VgStore *self)
{
  return self->td;
}

const char *
vg_store_get_auth (VgStore *self)
{
  return self->auth;
}

JsonObject *
vg_store_get_auth_json (VgStore *self)
{
  return self->auth_json && JSON_NODE_HOLDS_OBJECT (self->auth_json) ? json_node_get_object (self->auth_json) : NULL;
}

gint64
vg_store_get_my_id (VgStore *self)
{
  return self->my_id;
}

const char *
vg_store_get_connection (VgStore *self)
{
  return self->connection;
}

VgChat *
vg_store_get_chat (VgStore *self, gint64 id)
{
  return g_hash_table_lookup (self->chats, &id);
}

GArray *
vg_store_get_folders (VgStore *self)
{
  return self->folders;
}

int
vg_store_get_main_position (VgStore *self)
{
  return MIN (self->main_position, (int) self->folders->len);
}

guint
vg_store_get_unread (VgStore *self, int list, gboolean chats, gboolean unmuted)
{
  Unread *u = g_hash_table_lookup (self->unread, GINT_TO_POINTER (list));

  return u ? u->counts[(chats ? 2 : 0) + (unmuted ? 0 : 1)] : 0;
}

const VgUserData *
vg_store_get_user (VgStore *self, gint64 id)
{
  return g_hash_table_lookup (self->users, &id);
}

char *
vg_store_user_name (VgStore *self, gint64 id)
{
  const VgUserData *user = vg_store_get_user (self, id);

  if (!user)
    return g_strdup ("");
  if (user->deleted)
    return g_strdup (_("Deleted account"));
  if (*user->last_name)
    return g_strdup_printf ("%s %s", user->first_name, user->last_name);
  return g_strdup (user->first_name);
}

char *
vg_store_sender_name (VgStore *self, VgMessage *message, gboolean full)
{
  if (message->sender_is_chat)
    {
      VgChat *chat = vg_store_get_chat (self, message->sender_id);

      return g_strdup (chat ? chat->title : "");
    }
  if (!full)
    {
      const VgUserData *user = vg_store_get_user (self, message->sender_id);

      if (user && !user->deleted && *user->first_name)
        return g_strdup (user->first_name);
    }
  return vg_store_user_name (self, message->sender_id);
}

int
vg_store_member_count (VgStore *self, VgChat *chat)
{
  gpointer count;

  if (chat->kind == VG_CHAT_GROUP)
    count = g_hash_table_lookup (self->groups, &chat->type_id);
  else if (chat->kind == VG_CHAT_SUPERGROUP || chat->kind == VG_CHAT_CHANNEL)
    count = g_hash_table_lookup (self->supergroups, &chat->type_id);
  else
    return -1;
  return count ? GPOINTER_TO_INT (count) - 1 : -1;
}

const VgFileInfo *
vg_store_get_file (VgStore *self, int id)
{
  return id ? g_hash_table_lookup (self->files, GINT_TO_POINTER (id)) : NULL;
}

void
vg_store_update_file (VgStore *self, VgFileInfo *file)
{
  const VgFileInfo *newer = vg_store_get_file (self, file->id);

  if (newer && newer != file && (newer->complete || newer->downloaded > file->downloaded || !*file->path))
    {
      g_free (file->path);
      vg_file_info_copy (file, newer);
    }
}

int
vg_store_scope_mute (VgStore *self, VgChatKind kind)
{
  switch (kind)
    {
    case VG_CHAT_PRIVATE:
    case VG_CHAT_SECRET:
      return self->scope_mute[0];
    case VG_CHAT_CHANNEL:
      return self->scope_mute[2];
    default:
      return self->scope_mute[1];
    }
}

gboolean
vg_chat_is_muted (VgChat *chat)
{
  /* the store fills default_mute's value in mute_for when the scope changes (scope_changed) */
  return chat->mute_for > 0;
}

JsonObject *
vg_chat_mute_request (VgChat *chat, gboolean mute)
{
  JsonObject *req = vg_req ("setChatNotificationSettings");
  JsonObject *settings = vg_req_child (req, "notification_settings", "chatNotificationSettings");
  /* every setting TDLib leaves at false when it is missing: the defaults when the chat's own are not known */
  static const char *const defaults[] = {
    "use_default_sound", "use_default_show_preview", "use_default_mute_stories", "use_default_story_sound",
    "use_default_show_story_poster", "use_default_disable_pinned_message_notifications",
    "use_default_disable_mention_notifications",
  };

  json_object_set_int_member (req, "chat_id", chat->id);
  if (chat->notify)
    {
      JsonObjectIter iter;
      const char *name;
      JsonNode *value;

      json_object_iter_init (&iter, chat->notify);
      while (json_object_iter_next (&iter, &name, &value))
        if (!g_str_equal (name, "@type"))
          json_object_set_member (settings, name, json_node_copy (value));
    }
  else
    for (guint i = 0; i < G_N_ELEMENTS (defaults); i++)
      json_object_set_boolean_member (settings, defaults[i], TRUE);
  json_object_set_boolean_member (settings, "use_default_mute_for", FALSE);
  json_object_set_int_member (settings, "mute_for", mute ? G_MAXINT32 : 0);
  return req;
}

/* ---- chat lists ---- */

static void
on_load_chats (VgEvent *answer, gpointer owner)
{
  VgChatList *list = owner;

  list->loading = FALSE;
  /* 404: every chat of the list is known */
  if (g_str_equal (answer->type, "error") && answer->error_code == 404)
    list->complete = TRUE;
}

void
vg_store_load_more (VgStore *self, int list)
{
  VgChatList *model = vg_store_get_list (self, list);
  JsonObject *req, *chat_list;

  if (model->complete || model->loading || !g_str_equal (self->auth, "authorizationStateReady"))
    return;
  model->loading = TRUE;
  req = vg_req ("loadChats");
  if (list == VG_LIST_MAIN)
    vg_req_child (req, "chat_list", "chatListMain");
  else if (list == VG_LIST_ARCHIVE)
    vg_req_child (req, "chat_list", "chatListArchive");
  else
    {
      chat_list = vg_req_child (req, "chat_list", "chatListFolder");
      json_object_set_int_member (chat_list, "chat_folder_id", list);
    }
  json_object_set_int_member (req, "limit", 100);
  vg_td_send (self->td, req, on_load_chats, model);
}

static int
compare_in_list (gconstpointer a, gconstpointer b, gpointer data)
{
  VgChat *x = *(VgChat **) a, *y = *(VgChat **) b;
  int list = GPOINTER_TO_INT (data);

  if (x == y)
    return 0;
  return before (chat_order (x, list), x->id, chat_order (y, list), y->id) ? -1 : 1;
}

VgChatList *
vg_store_get_list (VgStore *self, int list)
{
  VgChatList *model = g_hash_table_lookup (self->lists, GINT_TO_POINTER (list));
  GHashTableIter iter;
  gpointer value;

  if (model)
    return model;
  model = g_object_new (VG_TYPE_CHAT_LIST, NULL);
  model->list = list;
  g_hash_table_insert (self->lists, GINT_TO_POINTER (list), model);
  /* the chats already known to be in it */
  g_hash_table_iter_init (&iter, self->chats);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    if (chat_order (value, list))
      g_ptr_array_add (model->chats, g_object_ref (value));
  g_ptr_array_sort_with_data (model->chats, compare_in_list, GINT_TO_POINTER (list));
  vg_store_load_more (self, list);
  return model;
}

/* sets a chat's position in its list, moving it in that list's model */
static void
set_position (VgStore *self, VgChat *chat, const VgPosition *position)
{
  VgChatList *model = g_hash_table_lookup (self->lists, GINT_TO_POINTER (position->list));
  gint64 old = chat_order (chat, position->list);
  guint i;

  for (i = 0; i < chat->positions->len; i++)
    if (g_array_index (chat->positions, VgPosition, i).list == position->list)
      break;
  if (i == chat->positions->len)
    g_array_append_val (chat->positions, *position);
  else
    g_array_index (chat->positions, VgPosition, i) = *position;
  if (model && (old || position->order))
    chat_list_moved (model, chat, old);
}

/* `positions` all the chat's places, as updateChatLastMessage and updateChatDraftMessage give them (no
 * updateChatPosition follows those): out of a list it is in that is not among them */
static void
set_positions (VgStore *self, VgChat *chat, const VgPosition *positions, guint n_positions)
{
  g_autoptr (GArray) gone = g_array_new (FALSE, TRUE, sizeof (VgPosition));

  for (guint i = 0; i < chat->positions->len; i++)
    {
      const VgPosition *had = &g_array_index (chat->positions, VgPosition, i);
      gboolean kept = had->order == 0;

      for (guint j = 0; j < n_positions && !kept; j++)
        kept = positions[j].list == had->list;
      if (!kept)
        {
          VgPosition out = { .list = had->list };

          g_array_append_val (gone, out);
        }
    }
  for (guint i = 0; i < gone->len; i++)
    set_position (self, chat, &g_array_index (gone, VgPosition, i));
  for (guint i = 0; i < n_positions; i++)
    set_position (self, chat, &positions[i]);
}

static void
chat_changed (VgStore *self, VgChat *chat)
{
  g_signal_emit (chat, chat_changed_signal, 0);
  g_signal_emit (self, signals[SIG_CHAT], 0, chat);
}

static void
set_last_message (VgChat *chat, VgMessage *message)
{
  g_set_object (&chat->last_message, message);
  g_clear_pointer (&chat->time_text, g_free);
  g_clear_pointer (&chat->preview_text, g_free);
}

/* whether the user may write in `chat` now; TRUE when that changed */
static gboolean
update_send (VgStore *self, VgChat *chat)
{
  gboolean send = TRUE;

  if (chat->kind != VG_CHAT_PRIVATE && chat->kind != VG_CHAT_SECRET)
    {
      GHashTable *sends = chat->kind == VG_CHAT_GROUP ? self->group_sends : self->supergroup_sends;
      int status = GPOINTER_TO_INT (g_hash_table_lookup (sends, &chat->type_id)) - 2;

      /* not known yet (TDLib tells of a group before its chat): as a member */
      if (status == -2)
        status = chat->kind == VG_CHAT_CHANNEL ? 0 : -1;
      send = status == -1 ? chat->perm_send : status;
    }
  if (send == chat->can_send)
    return FALSE;
  chat->can_send = send;
  return TRUE;
}

static void
apply_mute (VgStore *self, VgChat *chat, int mute_for, gboolean use_default)
{
  chat->default_mute = use_default;
  chat->mute_for = use_default ? vg_store_scope_mute (self, chat->kind) : mute_for;
}

static void
new_chat (VgStore *self, VgChatData *data)
{
  VgChat *chat = vg_store_get_chat (self, data->id);
  gboolean fresh = chat == NULL;

  if (!chat)
    {
      chat = g_object_new (VG_TYPE_CHAT, NULL);
      chat->id = data->id;
      g_hash_table_insert (self->chats, &chat->id, chat);
    }
  chat->kind = data->kind;
  chat->type_id = data->type_id;
  g_free (chat->title);
  chat->title = g_strdup (data->title);
  vg_file_info_clear (&chat->photo);
  vg_file_info_copy (&chat->photo, &data->photo);
  g_clear_pointer (&chat->photo_mini, g_bytes_unref);
  chat->photo_mini = data->photo_mini ? g_bytes_ref (data->photo_mini) : NULL;
  set_last_message (chat, data->last_message);
  chat->unread_count = data->unread_count;
  chat->unread_mentions = data->unread_mentions;
  chat->last_read_inbox = data->last_read_inbox;
  chat->last_read_outbox = data->last_read_outbox;
  chat->marked_unread = data->marked_unread;
  chat->perm_send = data->can_send;
  update_send (self, chat);
  apply_mute (self, chat, data->mute_for, data->default_mute);
  g_clear_pointer (&chat->notify, json_object_unref);
  chat->notify = data->notify ? json_object_ref (data->notify) : NULL;
  for (guint i = 0; i < data->n_positions; i++)
    set_position (self, chat, &data->positions[i]);
  if (!fresh)
    chat_changed (self, chat);
}

static gboolean
expire_actions (gpointer data)
{
  VgStore *self = data;
  GHashTableIter iter;
  gpointer value;
  gint64 now = g_get_monotonic_time ();
  gboolean more = FALSE;

  g_hash_table_iter_init (&iter, self->chats);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    {
      VgChat *chat = value;

      if (!chat->action)
        continue;
      if (chat->action_until <= now)
        {
          g_clear_pointer (&chat->action, g_free);
          chat_changed (self, chat);
        }
      else
        more = TRUE;
    }
  if (!more)
    self->action_timer = 0;
  return more;
}

static void
scope_changed (VgStore *self, const char *scope, int mute_for)
{
  GHashTableIter iter;
  gpointer value;
  int i = g_str_equal (scope, "notificationSettingsScopePrivateChats") ? 0
          : g_str_equal (scope, "notificationSettingsScopeChannelChats") ? 2 : 1;

  self->scope_mute[i] = mute_for;
  g_hash_table_iter_init (&iter, self->chats);
  while (g_hash_table_iter_next (&iter, NULL, &value))
    {
      VgChat *chat = value;

      if (chat->default_mute)
        chat->mute_for = vg_store_scope_mute (self, chat->kind);
    }
}

static void
set_folders (VgStore *self, VgEvent *event)
{
  g_array_set_size (self->folders, 0);
  self->main_position = CLAMP (event->count, 0, (int) event->folders->len);
  for (guint i = 0; i < event->folders->len; i++)
    {
      VgFolder folder = { g_array_index (event->folders, int, i), g_strdup (event->folder_names->pdata[i]) };

      g_array_append_val (self->folders, folder);
    }
  g_signal_emit (self, signals[SIG_FOLDERS], 0);
}

static void
set_file (VgStore *self, const VgFileInfo *file)
{
  VgFileInfo *copy;

  if (!file->id)
    return;
  copy = g_new0 (VgFileInfo, 1);
  vg_file_info_copy (copy, file);
  g_hash_table_replace (self->files, GINT_TO_POINTER (file->id), copy);
  g_signal_emit (self, signals[SIG_FILE], 0, file->id);
}

gboolean
vg_store_get_download (VgStore *self, int file_id, gboolean *paused)
{
  int state = GPOINTER_TO_INT (g_hash_table_lookup (self->downloads, GINT_TO_POINTER (file_id)));

  if (paused)
    *paused = state == 2;
  return state != 0;
}

void
vg_store_set_download (VgStore *self, int file_id, gboolean listed, gboolean paused)
{
  int state = listed ? (paused ? 2 : 1) : 0;

  if (!file_id || GPOINTER_TO_INT (g_hash_table_lookup (self->downloads, GINT_TO_POINTER (file_id))) == state)
    return;
  if (state)
    g_hash_table_replace (self->downloads, GINT_TO_POINTER (file_id), GINT_TO_POINTER (state));
  else
    g_hash_table_remove (self->downloads, GINT_TO_POINTER (file_id));
  g_signal_emit (self, signals[SIG_FILE], 0, file_id);
}

static void
on_event (VgEvent *event, gpointer data)
{
  vg_store_handle_event (data, event);
}

void
vg_store_handle_event (VgStore *self, VgEvent *event)
{
  VgChat *chat = event->chat_id ? vg_store_get_chat (self, event->chat_id) : NULL;

  switch (event->kind)
    {
    case VG_EVENT_AUTH:
      g_free (self->auth);
      self->auth = g_strdup (event->auth);
      g_clear_pointer (&self->auth_json, json_node_unref);
      self->auth_json = json_object_get_member (json_node_get_object (event->json), "authorization_state");
      if (self->auth_json)
        json_node_ref (self->auth_json);
      if (g_str_equal (self->auth, "authorizationStateReady"))
        {
          /* the lists asked for before: their chats now */
          GHashTableIter iter;
          gpointer key;

          g_hash_table_iter_init (&iter, self->lists);
          while (g_hash_table_iter_next (&iter, &key, NULL))
            vg_store_load_more (self, GPOINTER_TO_INT (key));
        }
      g_signal_emit (self, signals[SIG_AUTH], 0);
      break;
    case VG_EVENT_OPTION:
      if (g_str_equal (event->text, "my_id"))
        self->my_id = event->id;
      break;
    case VG_EVENT_UNREAD:
      {
        Unread *u = g_hash_table_lookup (self->unread, GINT_TO_POINTER ((int) event->chat_id));

        if (!u)
          {
            u = g_new0 (Unread, 1);
            g_hash_table_insert (self->unread, GINT_TO_POINTER ((int) event->chat_id), u);
          }
        u->counts[event->flag ? 2 : 0] = MAX (0, event->count);
        u->counts[event->flag ? 3 : 1] = (guint) MAX (0, event->time);
        g_signal_emit (self, signals[SIG_UNREAD], 0, (int) event->chat_id);
      }
      break;
    case VG_EVENT_CONNECTION:
      g_free (self->connection);
      self->connection = g_strdup (event->text);
      g_signal_emit (self, signals[SIG_CONNECTION], 0);
      break;
    case VG_EVENT_NEW_CHAT:
      new_chat (self, event->chat);
      break;
    case VG_EVENT_CHAT_TITLE:
      if (chat)
        {
          g_free (chat->title);
          chat->title = g_strdup (event->text);
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_PHOTO:
      if (chat)
        {
          vg_file_info_clear (&chat->photo);
          vg_file_info_copy (&chat->photo, &event->file);
          g_clear_pointer (&chat->photo_mini, g_bytes_unref);
          chat->photo_mini = event->bytes ? g_bytes_ref (event->bytes) : NULL;
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_LAST_MESSAGE:
      if (chat)
        {
          set_last_message (chat, event->message);
          set_positions (self, chat, event->positions, event->n_positions);
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_DRAFT:
      if (chat)
        set_positions (self, chat, event->positions, event->n_positions);
      break;
    case VG_EVENT_CHAT_POSITION:
      if (chat && event->n_positions)
        {
          set_position (self, chat, &event->positions[0]);
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_READ_INBOX:
      if (chat)
        {
          chat->last_read_inbox = event->id;
          chat->unread_count = event->count;
          chat_changed (self, chat);
          g_signal_emit (self, signals[SIG_READ], 0, chat);
        }
      break;
    case VG_EVENT_CHAT_READ_OUTBOX:
      if (chat)
        {
          chat->last_read_outbox = event->id;
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_MENTIONS:
      if (chat)
        {
          chat->unread_mentions = event->count;
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_MARKED_UNREAD:
      if (chat)
        {
          chat->marked_unread = event->flag;
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_CHAT_NOTIFY:
      if (chat)
        {
          JsonObject *settings = vg_json_object (json_node_get_object (event->json), "notification_settings");

          apply_mute (self, chat, event->count, event->flag);
          g_clear_pointer (&chat->notify, json_object_unref);
          chat->notify = settings ? json_object_ref (settings) : NULL;
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_SCOPE_NOTIFY:
      scope_changed (self, event->text, event->count);
      break;
    case VG_EVENT_CHAT_ACTION:
      if (chat)
        {
          g_clear_pointer (&chat->action, g_free);
          if (!g_str_equal (event->text, "chatActionCancel"))
            {
              chat->action = g_strdup (event->text);
              chat->action_sender = event->id;
              chat->action_until = g_get_monotonic_time () + 6 * G_USEC_PER_SEC;
              if (!self->action_timer)
                self->action_timer = g_timeout_add_seconds (1, expire_actions, self);
            }
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_USER:
      {
        gint64 id = event->user->id;

        g_hash_table_replace (self->users, &event->user->id, event->user);
        event->user = NULL;
        g_signal_emit (self, signals[SIG_USER], 0, id);
      }
      break;
    case VG_EVENT_USER_STATUS:
      {
        VgUserData *user = g_hash_table_lookup (self->users, &event->id);

        if (user)
          {
            user->status = event->status;
            user->status_time = event->time;
            g_signal_emit (self, signals[SIG_USER], 0, event->id);
          }
      }
      break;
    case VG_EVENT_GROUP:
      {
        GHashTable *sends = event->flag ? self->group_sends : self->supergroup_sends;
        gboolean changed = GPOINTER_TO_INT (g_hash_table_lookup (sends, &event->id)) != event->send + 2;
        GHashTableIter iter;
        VgChat *each;

        g_hash_table_replace (event->flag ? self->groups : self->supergroups, g_memdup2 (&event->id, sizeof event->id),
                              GINT_TO_POINTER (event->count + 1));
        g_hash_table_replace (sends, g_memdup2 (&event->id, sizeof event->id), GINT_TO_POINTER (event->send + 2));
        /* its chat (the user made an admin, restricted, gone): only when the status changed, not for each new count */
        g_hash_table_iter_init (&iter, self->chats);
        while (changed && g_hash_table_iter_next (&iter, NULL, (gpointer *) &each))
          if (each->type_id == event->id && (each->kind == VG_CHAT_GROUP) == event->flag &&
              each->kind != VG_CHAT_PRIVATE && each->kind != VG_CHAT_SECRET && update_send (self, each))
            chat_changed (self, each);
      }
      break;
    case VG_EVENT_CHAT_PERMISSIONS:
      if (chat)
        {
          chat->perm_send = event->flag;
          if (update_send (self, chat))
            chat_changed (self, chat);
        }
      break;
    case VG_EVENT_NEW_MESSAGE:
      g_signal_emit (self, signals[SIG_NEW_MESSAGE], 0, event->message);
      break;
    case VG_EVENT_MESSAGE_SENT:
      g_signal_emit (self, signals[SIG_SENT], 0, event->message, event->id);
      break;
    case VG_EVENT_MESSAGE_CONTENT:
      g_signal_emit (self, signals[SIG_CONTENT], 0, event->chat_id, event->id, event->message);
      if (chat && chat->last_message && chat->last_message->id == event->id)
        {
          VgMessage *last = chat->last_message;
          VgMessage *with = event->message;

          /* the preview follows the new content */
          vg_text_clear (&last->text);
          vg_text_copy (&last->text, &with->text);
          last->kind = with->kind;
          g_clear_pointer (&chat->preview_text, g_free);
          chat_changed (self, chat);
        }
      break;
    case VG_EVENT_MESSAGE_EDITED:
      g_signal_emit (self, signals[SIG_EDITED], 0, event->chat_id, event->id, event->time);
      break;
    case VG_EVENT_MESSAGES_DELETED:
      g_signal_emit (self, signals[SIG_DELETED], 0, event->chat_id, event->ids, event->flag);
      break;
    case VG_EVENT_FILE:
      set_file (self, &event->file);
      break;
    case VG_EVENT_FOLDERS:
      set_folders (self, event);
      break;
    case VG_EVENT_DOWNLOAD:
      vg_store_set_download (self, event->id, event->count, event->flag);
      break;
    case VG_EVENT_OTHER:
      if (event->type && event->json && JSON_NODE_HOLDS_OBJECT (event->json))
        g_signal_emit (self, signals[SIG_UPDATE], 0, event->type, json_node_get_object (event->json));
      break;
    case VG_EVENT_ANSWER:
      break;
    }
}

VgStore *
vg_store_new (VgTd *td)
{
  VgStore *self = g_object_new (VG_TYPE_STORE, NULL);

  self->td = g_object_ref (td);
  vg_td_set_handler (td, on_event, self);
  return self;
}
