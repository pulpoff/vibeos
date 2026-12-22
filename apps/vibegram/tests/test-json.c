/* TDLib's JSON as VibeGram reads it (vg-json.c, vg-model.c): UTF-16 offsets to UTF-8 bytes, entities, int64 ids as
 * strings, requests, and the events made of updates and answers. */
#include "vg-json.h"
#include "vg-model.h"

#include <string.h>

static JsonNode *
parse (const char *text)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  g_autoptr (GError) error = NULL;

  g_assert_true (json_parser_load_from_data (parser, text, -1, &error));
  g_assert_no_error (error);
  return json_node_ref (json_parser_get_root (parser));
}

static void
test_utf16 (void)
{
  /* "a😀b" : a (1 unit), the emoji (2 units, 4 bytes), b */
  const char *s = "a\xF0\x9F\x98\x80" "b";
  /* Cyrillic: 2 bytes, 1 unit each */
  const char *r = "\xD0\x9F\xD1\x80\xD0\xB8";

  g_assert_cmpuint (vg_utf16_length (s, strlen (s)), ==, 4);
  g_assert_cmpuint (vg_utf8_offset (s, strlen (s), 0), ==, 0);
  g_assert_cmpuint (vg_utf8_offset (s, strlen (s), 1), ==, 1);
  g_assert_cmpuint (vg_utf8_offset (s, strlen (s), 3), ==, 5);
  g_assert_cmpuint (vg_utf8_offset (s, strlen (s), 4), ==, 6);
  /* past the end: the end */
  g_assert_cmpuint (vg_utf8_offset (s, strlen (s), 40), ==, 6);
  g_assert_cmpuint (vg_utf16_length (r, strlen (r)), ==, 3);
  g_assert_cmpuint (vg_utf8_offset (r, strlen (r), 2), ==, 4);
}

static void
test_entities (void)
{
  /* "😀 bold link": bold at units 3..7, a text link at 8..12 */
  g_autoptr (JsonNode) node = parse ("{\"@type\":\"formattedText\",\"text\":\"\xF0\x9F\x98\x80 bold link\","
                                     "\"entities\":[{\"@type\":\"textEntity\",\"offset\":3,\"length\":4,"
                                     "\"type\":{\"@type\":\"textEntityTypeBold\"}},"
                                     "{\"@type\":\"textEntity\",\"offset\":8,\"length\":4,"
                                     "\"type\":{\"@type\":\"textEntityTypeTextUrl\",\"url\":\"https://vibeos.top\"}},"
                                     "{\"@type\":\"textEntity\",\"offset\":0,\"length\":2,"
                                     "\"type\":{\"@type\":\"textEntityTypeCustomEmoji\",\"custom_emoji_id\":\"5\"}}]}");
  VgText text = { 0 };

  vg_text_init_from_json (&text, json_node_get_object (node));
  g_assert_cmpstr (text.text, ==, "\xF0\x9F\x98\x80 bold link");
  /* the custom emoji is not one VibeGram draws: left out */
  g_assert_cmpuint (text.n_entities, ==, 2);
  g_assert_cmpint (text.entities[0].kind, ==, VG_ENTITY_BOLD);
  g_assert_cmpuint (text.entities[0].start, ==, 5);
  g_assert_cmpuint (text.entities[0].end, ==, 9);
  g_assert_cmpint (text.entities[1].kind, ==, VG_ENTITY_TEXT_URL);
  g_assert_cmpuint (text.entities[1].start, ==, 10);
  g_assert_cmpuint (text.entities[1].end, ==, 14);
  g_assert_cmpstr (text.entities[1].url, ==, "https://vibeos.top");
  vg_text_clear (&text);
}

static void
test_requests (void)
{
  g_autoptr (JsonObject) req = vg_req ("viewMessages");
  JsonObject *child;
  gint64 ids[] = { 1048576, G_GINT64_CONSTANT (9007199254740993) };
  g_autofree char *text = NULL;

  json_object_set_int_member (req, "chat_id", G_GINT64_CONSTANT (-1001234567890));
  vg_req_ids (req, "message_ids", ids, 2);
  child = vg_req_child (req, "source", "messageSourceChatHistory");
  g_assert_nonnull (child);
  text = vg_req_to_string (req);
  g_assert_nonnull (strstr (text, "\"@type\":\"viewMessages\""));
  g_assert_nonnull (strstr (text, "\"source\":{\"@type\":\"messageSourceChatHistory\"}"));
  /* a 64-bit id beyond a double's integers, whole */
  g_assert_nonnull (strstr (text, "9007199254740993"));
}

static void
test_message_event (void)
{
  g_autoptr (JsonNode) node = parse (
    "{\"@type\":\"updateNewMessage\",\"message\":{\"@type\":\"message\",\"id\":3145728,"
    "\"sender_id\":{\"@type\":\"messageSenderUser\",\"user_id\":42},\"chat_id\":-100777,\"is_outgoing\":false,"
    "\"date\":1766150000,\"edit_date\":0,"
    "\"reply_to\":{\"@type\":\"messageReplyToMessage\",\"chat_id\":-100777,\"message_id\":2097152},"
    "\"content\":{\"@type\":\"messageText\",\"text\":{\"@type\":\"formattedText\",\"text\":\"hello\",\"entities\":[]}}}}");
  VgEvent *event = vg_event_new_from_json (node);

  g_assert_cmpint (event->kind, ==, VG_EVENT_NEW_MESSAGE);
  g_assert_nonnull (event->message);
  g_assert_cmpint (event->message->id, ==, 3145728);
  g_assert_cmpint (event->message->chat_id, ==, -100777);
  g_assert_cmpint (event->message->sender_id, ==, 42);
  g_assert_false (event->message->sender_is_chat);
  g_assert_cmpint (event->message->reply_to_id, ==, 2097152);
  g_assert_cmpint (event->message->kind, ==, VG_CONTENT_TEXT);
  g_assert_cmpstr (event->message->text.text, ==, "hello");
  vg_event_free (event);
}

static void
test_photo_event (void)
{
  /* the size to show: the smallest at least vg_model_photo_target wide, else the largest */
  g_autoptr (JsonNode) node = parse (
    "{\"@type\":\"updateNewMessage\",\"message\":{\"@type\":\"message\",\"id\":1048576,"
    "\"sender_id\":{\"@type\":\"messageSenderChat\",\"chat_id\":-1005},\"chat_id\":-1005,\"is_outgoing\":true,"
    "\"is_channel_post\":true,\"date\":1766150000,"
    "\"content\":{\"@type\":\"messagePhoto\",\"photo\":{\"@type\":\"photo\",\"sizes\":["
    "{\"@type\":\"photoSize\",\"type\":\"s\",\"width\":90,\"height\":60,\"photo\":{\"@type\":\"file\",\"id\":1,"
    "\"size\":1000,\"expected_size\":1000,\"local\":{\"path\":\"\",\"is_downloading_completed\":false},"
    "\"remote\":{\"id\":\"x\"}}},"
    "{\"@type\":\"photoSize\",\"type\":\"y\",\"width\":1280,\"height\":853,\"photo\":{\"@type\":\"file\",\"id\":3,"
    "\"size\":90000,\"expected_size\":90000,\"local\":{\"path\":\"/tmp/p.jpg\",\"is_downloading_completed\":true},"
    "\"remote\":{\"id\":\"z\"}}},"
    "{\"@type\":\"photoSize\",\"type\":\"x\",\"width\":800,\"height\":533,\"photo\":{\"@type\":\"file\",\"id\":2,"
    "\"size\":40000,\"expected_size\":40000,\"local\":{\"path\":\"\",\"is_downloading_completed\":false},"
    "\"remote\":{\"id\":\"y\"}}}]},"
    "\"caption\":{\"@type\":\"formattedText\",\"text\":\"a caption\",\"entities\":[]}}}}");
  VgEvent *event = vg_event_new_from_json (node);
  VgMessage *m = event->message;

  g_assert_cmpint (m->kind, ==, VG_CONTENT_PHOTO);
  g_assert_true (m->sender_is_chat);
  g_assert_true (m->outgoing);
  g_assert_cmpint (m->file.id, ==, 3);
  g_assert_true (m->file.complete);
  g_assert_cmpstr (m->file.path, ==, "/tmp/p.jpg");
  g_assert_cmpint (m->width, ==, 1280);
  g_assert_cmpint (m->height, ==, 853);
  g_assert_cmpstr (m->text.text, ==, "a caption");
  vg_event_free (event);
}

static void
test_deleted_event (void)
{
  g_autoptr (JsonNode) node = parse ("{\"@type\":\"updateDeleteMessages\",\"chat_id\":12,\"message_ids\":[1048576,"
                                     "2097152],\"is_permanent\":true,\"from_cache\":false}");
  g_autoptr (JsonNode) cache = parse ("{\"@type\":\"updateDeleteMessages\",\"chat_id\":12,\"message_ids\":[1048576],"
                                      "\"is_permanent\":false,\"from_cache\":true}");
  VgEvent *event = vg_event_new_from_json (node);

  g_assert_cmpint (event->kind, ==, VG_EVENT_MESSAGES_DELETED);
  g_assert_cmpint (event->chat_id, ==, 12);
  g_assert_cmpuint (event->ids->len, ==, 2);
  g_assert_cmpint (g_array_index (event->ids, gint64, 1), ==, 2097152);
  g_assert_true (event->flag);
  vg_event_free (event);
  event = vg_event_new_from_json (cache);
  g_assert_false (event->flag);
  vg_event_free (event);
}

static void
test_answer (void)
{
  g_autoptr (JsonNode) node = parse ("{\"@type\":\"error\",\"code\":400,\"message\":\"PHONE_CODE_INVALID\","
                                     "\"@extra\":17}");
  g_autoptr (JsonNode) chats = parse ("{\"@type\":\"chats\",\"total_count\":3,\"chat_ids\":[5,-1006,7],"
                                      "\"@extra\":\"18\"}");
  VgEvent *event = vg_event_new_from_json (node);

  g_assert_cmpint (event->kind, ==, VG_EVENT_ANSWER);
  g_assert_cmpint (event->extra, ==, 17);
  g_assert_cmpstr (event->type, ==, "error");
  g_assert_cmpint (event->error_code, ==, 400);
  g_assert_cmpstr (event->text, ==, "PHONE_CODE_INVALID");
  vg_event_free (event);
  event = vg_event_new_from_json (chats);
  g_assert_cmpint (event->extra, ==, 18);
  g_assert_cmpuint (event->ids->len, ==, 3);
  g_assert_cmpint (g_array_index (event->ids, gint64, 1), ==, -1006);
  vg_event_free (event);
}

static void
test_auth (void)
{
  g_autoptr (JsonNode) node = parse ("{\"@type\":\"updateAuthorizationState\",\"authorization_state\":"
                                     "{\"@type\":\"authorizationStateWaitPassword\",\"password_hint\":\"cat\"}}");
  VgEvent *event = vg_event_new_from_json (node);

  g_assert_cmpint (event->kind, ==, VG_EVENT_AUTH);
  g_assert_cmpstr (event->auth, ==, "authorizationStateWaitPassword");
  vg_event_free (event);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/json/utf16", test_utf16);
  g_test_add_func ("/json/entities", test_entities);
  g_test_add_func ("/json/requests", test_requests);
  g_test_add_func ("/json/message", test_message_event);
  g_test_add_func ("/json/photo", test_photo_event);
  g_test_add_func ("/json/deleted", test_deleted_event);
  g_test_add_func ("/json/answer", test_answer);
  g_test_add_func ("/json/auth", test_auth);
  return g_test_run ();
}
