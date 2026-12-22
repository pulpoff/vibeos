/* The stores on the fake backend (VIBEGRAM_TDJSON, libvibegram-fake-tdjson): TDLib's client on its thread, the chat
 * lists in their order as chats move, a chat's history in a message list (its runs merged, its days and series), and
 * the main thread never held long by a burst of updates. */
#include "vg-message-list.h"
#include "vg-store.h"
#include "vg-td.h"

#include <glib/gstdio.h>

static VgTd *td;

/* the test's own folder, and what the fake drew in it */
static void
remove_tree (const char *path)
{
  GDir *d = g_dir_open (path, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *child = g_build_filename (path, name, NULL);

      if (g_file_test (child, G_FILE_TEST_IS_DIR) && !g_file_test (child, G_FILE_TEST_IS_SYMLINK))
        remove_tree (child);
      else
        g_unlink (child);
    }
  if (d)
    g_dir_close (d);
  g_rmdir (path);
}

static VgStore *store;
static char *dir;

static void
pump_until (gboolean (*done) (gpointer), gpointer data, guint seconds)
{
  gint64 end = g_get_monotonic_time () + seconds * G_USEC_PER_SEC;

  while (!done (data))
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      g_main_context_iteration (NULL, TRUE);
    }
}

static gboolean
auth_is (gpointer state)
{
  return g_str_equal (vg_store_get_auth (store), state);
}

static void
on_auth (VgStore *s, gpointer data)
{
  if (g_str_equal (vg_store_get_auth (s), "authorizationStateWaitTdlibParameters"))
    {
      JsonObject *req = vg_req ("setTdlibParameters");
      g_autofree char *db = g_build_filename (dir, "td", NULL);

      json_object_set_string_member (req, "database_directory", db);
      json_object_set_string_member (req, "files_directory", db);
      vg_td_send (td, req, NULL, NULL);
    }
}

static void
setup (void)
{
  g_autoptr (GError) error = NULL;

  dir = g_dir_make_tmp ("vg-stores-XXXXXX", &error);
  g_assert_no_error (error);
  g_setenv ("VIBEGRAM_FAKE_DIR", dir, TRUE);
  td = vg_td_new (g_getenv ("VIBEGRAM_TDJSON"), &error);
  g_assert_no_error (error);
  store = vg_store_new (td);
  g_signal_connect (store, "auth-changed", G_CALLBACK (on_auth), NULL);
  vg_td_start (td);
}

/* ---- signing in ---- */

typedef struct {
  char *type;
  int   code;
} Answer;

static void
keep_answer (VgEvent *event, gpointer owner)
{
  Answer *a = g_object_get_data (owner, "answer");

  a->type = g_strdup (event->type);
  a->code = event->error_code;
}

static gboolean
has_answer (gpointer data)
{
  return ((Answer *) data)->type != NULL;
}

static Answer
ask (JsonObject *req)
{
  g_autoptr (GObject) owner = g_object_new (G_TYPE_OBJECT, NULL);
  Answer a = { 0 };

  g_object_set_data (owner, "answer", &a);
  vg_td_send (td, req, keep_answer, owner);
  pump_until (has_answer, &a, 10);
  return a;
}

static void
test_login (void)
{
  JsonObject *req;
  Answer a;

  pump_until (auth_is, "authorizationStateWaitPhoneNumber", 10);
  req = vg_req ("setAuthenticationPhoneNumber");
  json_object_set_string_member (req, "phone_number", "+10000000000");
  a = ask (req);
  g_assert_cmpstr (a.type, ==, "ok");
  g_free (a.type);
  pump_until (auth_is, "authorizationStateWaitCode", 10);
  req = vg_req ("checkAuthenticationCode");
  json_object_set_string_member (req, "code", "11111");
  a = ask (req);
  g_assert_cmpstr (a.type, ==, "error");
  g_assert_cmpint (a.code, ==, 400);
  g_free (a.type);
  req = vg_req ("checkAuthenticationCode");
  json_object_set_string_member (req, "code", "12345");
  a = ask (req);
  g_assert_cmpstr (a.type, ==, "ok");
  g_free (a.type);
  pump_until (auth_is, "authorizationStateReady", 10);
  g_assert_cmpint (vg_store_get_my_id (store), !=, 0);
}

/* ---- the chat list ---- */

static gboolean
list_loaded (gpointer data)
{
  VgChatList *list = data;
  guint n = g_list_model_get_n_items (G_LIST_MODEL (list));

  if (n < 980)
    vg_store_load_more (store, VG_LIST_MAIN);
  return n >= 980;
}

static void
check_order (VgChatList *list)
{
  guint n = g_list_model_get_n_items (G_LIST_MODEL (list));
  gint64 last_order = G_MAXINT64;

  for (guint i = 0; i < n; i++)
    {
      g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (list), i);
      const VgPosition *position = vg_chat_get_position (chat, VG_LIST_MAIN);

      g_assert_nonnull (position);
      g_assert_cmpint (position->order, <=, last_order);
      last_order = position->order;
    }
}

static void
test_chat_list (void)
{
  VgChatList *list = vg_store_get_list (store, VG_LIST_MAIN);
  VgChatList *archive = vg_store_get_list (store, VG_LIST_ARCHIVE);
  g_autoptr (VgChat) first = NULL;
  gint64 t0;

  t0 = g_get_monotonic_time ();
  pump_until (list_loaded, list, 30);
  g_test_message ("980 chats in %.0f ms", (g_get_monotonic_time () - t0) / 1000.0);
  check_order (list);
  /* the first three are pinned */
  first = g_list_model_get_item (G_LIST_MODEL (list), 0);
  g_assert_true (vg_chat_get_position (first, VG_LIST_MAIN)->pinned);
  g_assert_nonnull (first->title);
  g_assert_nonnull (first->last_message);
  /* the archive's 20 */
  vg_store_load_more (store, VG_LIST_ARCHIVE);
  while (g_list_model_get_n_items (G_LIST_MODEL (archive)) < 20)
    g_main_context_iteration (NULL, TRUE);
  {
    double longest;
    guint64 events;

    vg_td_get_stats (td, &longest, &events);
    g_test_message ("%" G_GUINT64_FORMAT " events, the longest batch %.1f ms", events, longest);
    /* a batch is a few milliseconds: the budget, and one event over it at most (generous on a loaded machine) */
    g_assert_cmpfloat (longest, <, 100);
  }
}

static gboolean
moved_to_top (gpointer data)
{
  VgChatList *list = vg_store_get_list (store, VG_LIST_MAIN);
  g_autoptr (VgChat) fourth = g_list_model_get_item (G_LIST_MODEL (list), 3);

  return fourth->id == *(gint64 *) data;
}

static void
test_chat_moves (void)
{
  VgChatList *list = vg_store_get_list (store, VG_LIST_MAIN);
  g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (list), 500);
  gint64 id = chat->id;
  JsonObject *req = vg_req ("sendMessage"), *content, *text;
  guint n = g_list_model_get_n_items (G_LIST_MODEL (list));

  json_object_set_int_member (req, "chat_id", id);
  content = vg_req_child (req, "input_message_content", "inputMessageText");
  text = vg_req_child (content, "text", "formattedText");
  json_object_set_string_member (text, "text", "to the top");
  vg_td_send (td, req, NULL, NULL);
  /* below the three pinned */
  pump_until (moved_to_top, &id, 10);
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (list)), ==, n);
  check_order (list);
  g_assert_cmpstr (chat->last_message->text.text, ==, "to the top");
}

/* ---- updates the fake does not make ---- */

static void
give (const char *json)
{
  g_autoptr (JsonNode) node = json_from_string (json, NULL);
  VgEvent *event;

  g_assert_nonnull (node);
  event = vg_event_new_from_json (node);
  vg_store_handle_event (store, event);
  vg_event_free (event);
}

/* a chat of `kind` below the first ten (the history test's long chat among those) */
static VgChat *
chat_of_kind (VgChatKind kind)
{
  VgChatList *list = vg_store_get_list (store, VG_LIST_MAIN);

  for (guint i = 10; i < g_list_model_get_n_items (G_LIST_MODEL (list)); i++)
    {
      g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (list), i);

      if (chat->kind == kind)
        return chat;   /* the store holds it */
    }
  g_assert_not_reached ();
}

static void
test_updates (void)
{
  VgChatList *list = vg_store_get_list (store, VG_LIST_MAIN);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (list));
  VgChat *chat = chat_of_kind (VG_CHAT_PRIVATE), *channel, *group;
  gint64 order = vg_chat_get_position (chat, VG_LIST_MAIN)->order;
  g_autofree char *json = NULL;
  g_autoptr (JsonObject) req = NULL;
  JsonObject *settings;

  /* a last message's positions are all the chat's: one not among them is left (no updateChatPosition follows) */
  json = g_strdup_printf ("{\"@type\":\"updateChatLastMessage\",\"chat_id\":%" G_GINT64_FORMAT ",\"positions\":[]}",
                          chat->id);
  give (json);
  g_assert_cmpint (vg_chat_list_find (list, chat), ==, -1);
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (list)), ==, n - 1);
  /* and a draft's put it back */
  g_free (json);
  json = g_strdup_printf ("{\"@type\":\"updateChatDraftMessage\",\"chat_id\":%" G_GINT64_FORMAT ",\"positions\":"
                          "[{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"chatListMain\"},\"order\":\"%"
                          G_GINT64_FORMAT "\",\"is_pinned\":false}]}", chat->id, order);
  give (json);
  g_assert_cmpint (vg_chat_list_find (list, chat), >=, 0);
  g_assert_cmpuint (g_list_model_get_n_items (G_LIST_MODEL (list)), ==, n);
  check_order (list);

  /* who may write: anyone in a private chat; a channel's members not, its creator yes, and not once gone */
  g_assert_true (chat->can_send);
  channel = chat_of_kind (VG_CHAT_CHANNEL);
  g_assert_false (channel->can_send);
  g_free (json);
  json = g_strdup_printf ("{\"@type\":\"updateSupergroup\",\"supergroup\":{\"@type\":\"supergroup\",\"id\":%"
                          G_GINT64_FORMAT ",\"member_count\":3,\"is_channel\":true,\"status\":{\"@type\":"
                          "\"chatMemberStatusCreator\",\"is_member\":true}}}", channel->type_id);
  give (json);
  g_assert_true (channel->can_send);
  g_free (json);
  json = g_strdup_printf ("{\"@type\":\"updateSupergroup\",\"supergroup\":{\"@type\":\"supergroup\",\"id\":%"
                          G_GINT64_FORMAT ",\"member_count\":3,\"is_channel\":true,\"status\":{\"@type\":"
                          "\"chatMemberStatusLeft\"}}}", channel->type_id);
  give (json);
  g_assert_false (channel->can_send);
  /* a group's members as its permissions say */
  group = chat_of_kind (VG_CHAT_GROUP);
  g_assert_true (group->can_send);
  g_free (json);
  json = g_strdup_printf ("{\"@type\":\"updateChatPermissions\",\"chat_id\":%" G_GINT64_FORMAT ",\"permissions\":"
                          "{\"@type\":\"chatPermissions\",\"can_send_basic_messages\":false}}", group->id);
  give (json);
  g_assert_false (group->can_send);

  /* muting keeps the chat's other notification settings */
  g_free (json);
  json = g_strdup_printf ("{\"@type\":\"updateChatNotificationSettings\",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"notification_settings\":{\"@type\":\"chatNotificationSettings\",\"use_default_mute_for\":"
                          "true,\"mute_for\":0,\"use_default_sound\":false,\"sound_id\":\"77\",\"use_default_show_preview\":"
                          "false,\"show_preview\":false}}", chat->id);
  give (json);
  req = vg_chat_mute_request (chat, TRUE);
  settings = json_object_get_object_member (req, "notification_settings");
  g_assert_cmpstr (json_object_get_string_member (req, "@type"), ==, "setChatNotificationSettings");
  g_assert_cmpstr (json_object_get_string_member (settings, "@type"), ==, "chatNotificationSettings");
  g_assert_false (json_object_get_boolean_member (settings, "use_default_mute_for"));
  g_assert_cmpint (json_object_get_int_member (settings, "mute_for"), ==, G_MAXINT32);
  g_assert_false (json_object_get_boolean_member (settings, "use_default_sound"));
  g_assert_cmpstr (json_object_get_string_member (settings, "sound_id"), ==, "77");
  g_assert_false (json_object_get_boolean_member (settings, "use_default_show_preview"));
}

/* ---- a chat's history ---- */

typedef struct {
  VgMessageList *list;
  gboolean       done;
  guint          got;
} Page;

static void
on_page (VgEvent *answer, gpointer owner)
{
  Page *page = g_object_get_data (owner, "page");

  page->got = answer->messages ? answer->messages->len : 0;
  if (answer->messages)
    vg_message_list_add (page->list, answer->messages);
  page->done = TRUE;
}

static gboolean
page_done (gpointer data)
{
  return ((Page *) data)->done;
}

static guint
load (VgMessageList *list, gint64 chat, gint64 from, int offset, int limit)
{
  g_autoptr (GObject) owner = g_object_new (G_TYPE_OBJECT, NULL);
  JsonObject *req = vg_req ("getChatHistory");
  Page page = { list, FALSE, 0 };

  g_object_set_data (owner, "page", &page);
  json_object_set_int_member (req, "chat_id", chat);
  json_object_set_int_member (req, "from_message_id", from);
  json_object_set_int_member (req, "offset", offset);
  json_object_set_int_member (req, "limit", limit);
  vg_td_send (td, req, on_page, owner);
  pump_until (page_done, &page, 10);
  return page.got;
}

static guint changes;

static void
on_items_changed (GListModel *model, guint position, guint removed, guint added, gpointer data)
{
  changes++;
}

static void
test_history (void)
{
  VgChatList *chats = vg_store_get_list (store, VG_LIST_MAIN);
  g_autoptr (VgChat) chat = NULL;
  g_autoptr (VgMessageList) list = NULL;
  guint n, sections = 0;

  /* the long chat: the fake's first, of 5000 messages */
  for (guint i = 0; i < g_list_model_get_n_items (G_LIST_MODEL (chats)) && !chat; i++)
    {
      g_autoptr (VgChat) c = g_list_model_get_item (G_LIST_MODEL (chats), i);

      if (g_str_equal (c->title, vg_store_get_chat (store, c->id)->title) && c->last_message &&
          c->last_message->id >= G_GINT64_CONSTANT (4999) << 20)
        chat = g_object_ref (c);
    }
  g_assert_nonnull (chat);
  list = vg_message_list_new (chat->id);
  g_signal_connect (list, "items-changed", G_CALLBACK (on_items_changed), NULL);
  g_assert_cmpuint (load (list, chat->id, 0, 0, 50), ==, 50);
  /* older pages, as scrolling up asks */
  while (vg_message_list_length (list) < 5000)
    {
      changes = 0;
      if (!load (list, chat->id, vg_message_list_first_id (list), 0, 100))
        break;
      /* a page is one change */
      g_assert_cmpuint (changes, ==, 1);
    }
  n = vg_message_list_length (list);
  g_assert_cmpuint (n, >=, 4990);
  for (guint i = 1; i < n; i++)
    g_assert_cmpint (vg_message_list_get (list, i - 1)->id, <, vg_message_list_get (list, i)->id);
  /* the same page again: nothing new */
  changes = 0;
  load (list, chat->id, vg_message_list_get (list, n / 2)->id, -20, 40);
  g_assert_cmpuint (vg_message_list_length (list), ==, n);
  g_assert_cmpuint (changes, ==, 0);
  /* the days: sections, each one day */
  for (guint i = 0; i < n;)
    {
      guint start, end;

      gtk_section_model_get_section (GTK_SECTION_MODEL (list), i, &start, &end);
      g_assert_cmpuint (start, ==, i);
      g_assert_cmpuint (end, >, start);
      for (guint k = start; k < end; k++)
        g_assert_cmpint (vg_message_day (vg_message_list_get (list, k)), ==,
                         vg_message_day (vg_message_list_get (list, start)));
      if (end < n)
        g_assert_cmpint (vg_message_day (vg_message_list_get (list, end)), !=,
                         vg_message_day (vg_message_list_get (list, start)));
      sections++;
      i = end;
    }
  g_test_message ("%u messages in %u days", n, sections);
  g_assert_cmpuint (sections, >, 10);
  /* the series: a run of one sender's messages starts where the one before is another's */
  for (guint i = 1; i < n; i++)
    {
      VgMessage *a = vg_message_list_get (list, i - 1), *b = vg_message_list_get (list, i);

      if (a->sender_id != b->sender_id || a->kind == VG_CONTENT_SERVICE || b->kind == VG_CONTENT_SERVICE)
        {
          g_assert_true (b->series_first);
          g_assert_true (a->series_last);
        }
    }
  /* removed */
  {
    gint64 ids[] = { vg_message_list_get (list, 10)->id, vg_message_list_get (list, 11)->id };

    vg_message_list_remove (list, ids, 2);
    g_assert_cmpuint (vg_message_list_length (list), ==, n - 2);
    g_assert_cmpint (vg_message_list_find (list, ids[0]), <, 0);
  }
}

int
main (int argc, char **argv)
{
  int result;

  g_test_init (&argc, &argv, NULL);
  g_setenv ("VIBEGRAM_FAKE_CHATS", "1000", TRUE);
  g_setenv ("VIBEGRAM_FAKE_MESSAGES", "5000", TRUE);
  g_unsetenv ("VIBEGRAM_FAKE_LOGGED_IN");
  g_unsetenv ("VIBEGRAM_FAKE_PASSWORD");
  g_unsetenv ("VIBEGRAM_FAKE_LIVE");
  if (!g_getenv ("VIBEGRAM_TDJSON"))
    {
      g_test_skip ("VIBEGRAM_TDJSON (the fake backend) is not set");
      return 77;
    }
  setup ();
  g_test_add_func ("/stores/login", test_login);
  g_test_add_func ("/stores/chat-list", test_chat_list);
  g_test_add_func ("/stores/chat-moves", test_chat_moves);
  g_test_add_func ("/stores/updates", test_updates);
  g_test_add_func ("/stores/history", test_history);
  result = g_test_run ();
  vg_td_close (td);
  g_object_unref (store);
  g_object_unref (td);
  remove_tree (dir);
  g_free (dir);
  return result;
}
