/* libvibegram-fake-tdjson: a stand-in for TDLib's JSON library, with the same four functions, that makes up an account
 * instead of talking to any server: for VibeGram's tests, its screenshots and its speed measurements, with no account
 * and no network.
 *
 * It answers the requests VibeGram makes as TDLib would (the subset it uses), from chats and messages generated from
 * their numbers: the same every time, and none of them stored, so that a chat of 5000 messages costs nothing until
 * its pages are asked for. Files (avatars, photos, stickers, voice notes) are drawn when downloadFile asks for them,
 * into VIBEGRAM_FAKE_DIR (default: the files_directory setTdlibParameters gives).
 *
 * The login: any phone number; the code 12345; then, with VIBEGRAM_FAKE_PASSWORD set, that password. A QR login is
 * "scanned" VIBEGRAM_FAKE_QR_DELAY seconds (default 8) after the code shows. Once logged in it says so in the
 * database folder, so the next start is logged in, as TDLib's is.
 *
 *   VIBEGRAM_FAKE_CHATS     chats (default 1000)
 *   VIBEGRAM_FAKE_MESSAGES  messages in the first chat (default 5000); the others have 30 to 430
 *   VIBEGRAM_FAKE_LOGGED_IN 1: logged in from the start
 *   VIBEGRAM_FAKE_LIVE      seconds between messages that come in (0, the default: none); every third one also
 *                           edits a message of the first chat and deletes another
 *   VIBEGRAM_FAKE_DELAY     milliseconds each answer takes (default 0), as a network would */
#include <cairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>
#include <webp/encode.h>

#define EXPORT __attribute__ ((visibility ("default")))

#define ME          1000000
#define USER_BASE   2000000
#define MEMBER_BASE 3000000
#define N_MEMBERS   48
#define MSG_SHIFT   20        /* server message ids are multiples of 2^20 */

enum { F_AVATAR = 1, F_PHOTO, F_STICKER, F_VOICE, F_DOCUMENT, F_THUMB, F_MEMBER_AVATAR };
enum { C_PRIVATE, C_GROUP, C_SUPERGROUP, C_CHANNEL };

typedef struct {
  gint64 id;
  int    kind;
  int    count;               /* generated messages */
  gint64 last_date;
  int    unread, mentions;
  gboolean pinned, muted, archived, has_photo;
  gint64 last_read;
  GPtrArray *sent;            /* char *: JSON of messages sent here, newest last */
  GHashTable *edits;          /* message index -> char * new text */
  GHashTable *gone;           /* message index: deleted */
} Chat;

static struct {
  GMutex       lock;
  GAsyncQueue *in, *out;
  GThread     *thread;
  char        *last;
  int          n_chats;
  Chat        *chats;
  char        *db_dir, *files_dir;
  char        *auth;
  int          loaded[3];     /* chats given by loadChats: main, archive, folders */
  gboolean     started, ready_sent;
  gint64       now;
  guint        live_tick;
  int          delay_ms;
  gint64       next_temp;
  GMainContext *context;
} fake;

/* ---- JSON out ---- */

static void
esc (GString *s, const char *text)
{
  g_string_append_c (s, '"');
  for (const char *p = text; *p; p++)
    {
      unsigned char c = *p;

      if (c == '"' || c == '\\')
        g_string_append_c (s, '\\'), g_string_append_c (s, c);
      else if (c == '\n')
        g_string_append (s, "\\n");
      else if (c < 0x20)
        g_string_append_printf (s, "\\u%04x", c);
      else
        g_string_append_c (s, c);
    }
  g_string_append_c (s, '"');
}

static void
push (GString *s)
{
  g_async_queue_push (fake.out, g_string_free (s, FALSE));
}

static void
answer (gint64 extra, const char *json_body)
{
  GString *s = g_string_new (json_body);

  /* json_body ends with '}': put the extra in before it */
  g_string_truncate (s, s->len - 1);
  g_string_append_printf (s, ",\"@extra\":%" G_GINT64_FORMAT "}", extra);
  push (s);
}

static void
ok (gint64 extra)
{
  answer (extra, "{\"@type\":\"ok\"}");
}

static void
error (gint64 extra, int code, const char *message)
{
  g_autofree char *body = g_strdup_printf ("{\"@type\":\"error\",\"code\":%d,\"message\":\"%s\"}", code, message);

  answer (extra, body);
}

/* ---- the made-up world ---- */

static guint32
hash (guint32 a, guint32 b)
{
  guint32 h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u + (a << 6) + (a >> 2));

  h ^= h >> 16;
  h *= 0x85EBCA6Bu;
  h ^= h >> 13;
  h *= 0xC2B2AE35u;
  h ^= h >> 16;
  return h;
}

static const char *const first_names[] = {
  "Anna", "Boris", "Clara", "David", "Elena", "Farid", "Greta", "Hugo", "Iris", "Jonas", "Kamila", "Leo", "Maya",
  "Nikolai", "Olga", "Pavel", "Quinn", "Rosa", "Sardor", "Tanya", "Umar", "Vera", "Walter", "Xenia", "Yusuf", "Zara",
  "Dilnoza", "Aziz", "Lena", "Marco", "Sofia", "Timur",
};
static const char *const last_names[] = {
  "Novak", "Petrova", "Schmidt", "Karimov", "Rossi", "Ivanova", "Berg", "Lopez", "Weber", "Tashkentova", "Haas",
  "Moreau", "Kowalski", "Jensen", "Brandt", "Usmonov",
};
static const char *const group_words[] = {
  "Hiking", "Book club", "Family", "Neighbours", "Team", "Photography", "Climbing", "Garden", "Chess", "Cooking",
  "Linux phones", "Cycling", "Startup", "Choir", "Football", "Travel", "Coffee", "Study group", "Parents", "Jazz",
};
static const char *const channel_words[] = {
  "Daily News", "Tech Digest", "Weather Today", "Science Notes", "Music Picks", "City Events", "Recipes",
  "Space Updates", "Open Source Weekly", "Art & Design",
};
static const char *const words[] = {
  "the", "a", "we", "you", "it", "is", "was", "will", "be", "going", "meet", "tomorrow", "tonight", "later", "after",
  "work", "lunch", "dinner", "coffee", "train", "station", "photos", "trip", "mountains", "weather", "rain", "sun",
  "great", "nice", "really", "maybe", "sure", "thanks", "sorry", "late", "early", "here", "there", "home", "office",
  "meeting", "project", "plan", "idea", "book", "film", "music", "concert", "tickets", "price", "shop", "market",
  "bread", "cheese", "garden", "flowers", "dog", "cat", "kids", "school", "weekend", "monday", "friday", "time",
  "call", "message", "phone", "laptop", "update", "bug", "fixed", "release", "test", "today", "yesterday", "soon",
  "and", "but", "so", "because", "with", "without", "for", "from", "about", "around", "near", "next", "last",
};
static const char *const emoji[] = { "😀", "👍", "🎉", "❤️", "😂", "🙏", "🔥", "😅", "🤔", "☕", "🌧️", "🏔️" };

static Chat *
chat_by_id (gint64 id)
{
  for (int i = 0; i < fake.n_chats; i++)
    if (fake.chats[i].id == id)
      return &fake.chats[i];
  return NULL;
}

static int
chat_index (Chat *c)
{
  return c - fake.chats;
}

static void
make_world (void)
{
  const char *env = g_getenv ("VIBEGRAM_FAKE_CHATS");
  int n = env ? atoi (env) : 1000, first = g_getenv ("VIBEGRAM_FAKE_MESSAGES") ? atoi (g_getenv ("VIBEGRAM_FAKE_MESSAGES")) : 5000;

  fake.n_chats = MAX (n, 1);
  fake.chats = g_new0 (Chat, fake.n_chats);
  fake.now = g_get_real_time () / G_USEC_PER_SEC;
  for (int i = 0; i < fake.n_chats; i++)
    {
      Chat *c = &fake.chats[i];
      guint32 h = hash (i, 1);

      switch (i % 10)
        {
        case 6: case 7: c->kind = C_SUPERGROUP; c->id = -1000000000000LL - 500 - i; break;
        case 8: c->kind = C_CHANNEL; c->id = -1000000000000LL - 500 - i; break;
        case 9: c->kind = C_GROUP; c->id = -(400 + i); break;
        default: c->kind = C_PRIVATE; c->id = USER_BASE + i; break;
        }
      c->count = i == 0 ? MAX (first, 1) : 30 + (h % 400);
      c->last_date = fake.now - 120 - (gint64) i * 1500 - (h % 600);
      c->unread = i % 7 == 0 ? 1 + h % 30 : 0;
      c->mentions = c->kind != C_PRIVATE && i % 23 == 0 ? 1 + h % 3 : 0;
      c->pinned = i < 3;
      c->muted = i % 5 == 4;
      c->archived = fake.n_chats > 40 && i >= fake.n_chats - 20;
      c->has_photo = h % 10 < 7;
      c->last_read = (gint64) MAX (c->count - c->unread, 0) << MSG_SHIFT;
      c->sent = g_ptr_array_new_with_free_func (g_free);
      c->edits = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
      c->gone = g_hash_table_new (g_direct_hash, g_direct_equal);
    }
}

static char *
chat_title (Chat *c)
{
  int i = chat_index (c);

  switch (c->kind)
    {
    case C_PRIVATE:
      return g_strdup_printf ("%s %s", first_names[i % G_N_ELEMENTS (first_names)],
                              last_names[(i / 3) % G_N_ELEMENTS (last_names)]);
    case C_CHANNEL:
      return g_strdup_printf ("%s%s", channel_words[(i / 10) % G_N_ELEMENTS (channel_words)],
                              i >= 100 ? " " : "");
    default:
      return g_strdup_printf ("%s %d", group_words[(i / 10) % G_N_ELEMENTS (group_words)], i / 10 + 1);
    }
}

static void
file_json (GString *s, int kind, guint32 seed, gint64 size)
{
  int id = (kind << 24) | (seed & 0xFFFFFF);
  g_autofree char *path = g_strdup_printf ("%s/fake-%d-%u.%s", fake.files_dir, kind, seed & 0xFFFFFF,
                                           kind == F_STICKER ? "webp" : kind == F_VOICE ? "wav"
                                           : kind == F_DOCUMENT ? "txt" : "png");
  gboolean there = g_file_test (path, G_FILE_TEST_EXISTS);

  g_string_append_printf (s, "{\"@type\":\"file\",\"id\":%d,\"size\":%" G_GINT64_FORMAT ",\"expected_size\":%"
                          G_GINT64_FORMAT ",\"local\":{\"@type\":\"localFile\",\"path\":", id, size, size);
  esc (s, there ? path : "");
  g_string_append_printf (s, ",\"can_be_downloaded\":true,\"is_downloading_active\":false,"
                          "\"is_downloading_completed\":%s,\"downloaded_size\":%" G_GINT64_FORMAT "},"
                          "\"remote\":{\"@type\":\"remoteFile\",\"id\":\"fake%d\",\"is_uploading_completed\":true}}",
                          there ? "true" : "false", there ? size : 0, id);
}

static void
user_json (GString *s, gint64 id, const char *first, const char *last, gboolean photo, int status)
{
  g_string_append_printf (s, "{\"@type\":\"user\",\"id\":%" G_GINT64_FORMAT ",\"first_name\":", id);
  esc (s, first);
  g_string_append (s, ",\"last_name\":");
  esc (s, last);
  g_string_append_printf (s, ",\"usernames\":{\"@type\":\"usernames\",\"active_usernames\":[\"user%" G_GINT64_FORMAT
                          "\"]},\"phone_number\":\"\",\"status\":", id);
  if (status == 0)
    g_string_append_printf (s, "{\"@type\":\"userStatusOnline\",\"expires\":%" G_GINT64_FORMAT "}", fake.now + 300);
  else if (status == 1)
    g_string_append_printf (s, "{\"@type\":\"userStatusOffline\",\"was_online\":%" G_GINT64_FORMAT "}",
                            fake.now - 3600 * status);
  else
    g_string_append (s, "{\"@type\":\"userStatusRecently\"}");
  if (photo)
    {
      g_string_append (s, ",\"profile_photo\":{\"@type\":\"profilePhoto\",\"small\":");
      file_json (s, id >= MEMBER_BASE ? F_MEMBER_AVATAR : F_AVATAR, (guint32) (id % 1000000), 9000);
      g_string_append (s, "}");
    }
  g_string_append (s, ",\"type\":{\"@type\":\"userTypeRegular\"}}");
}

static void
update_user (gint64 id, const char *first, const char *last, gboolean photo, int status)
{
  GString *s = g_string_new ("{\"@type\":\"updateUser\",\"user\":");

  user_json (s, id, first, last, photo, status);
  g_string_append_c (s, '}');
  push (s);
}

/* a sentence from the word list: `n` words, the first capitalised, sometimes an emoji at the end */
static void
sentence (GString *s, guint32 h, int n)
{
  for (int w = 0; w < n; w++)
    {
      const char *word = words[hash (h, w) % G_N_ELEMENTS (words)];

      if (w)
        g_string_append_c (s, ' ');
      if (w == 0)
        {
          g_string_append_unichar (s, g_unichar_toupper (word[0]));
          g_string_append (s, word + 1);
        }
      else
        g_string_append (s, word);
    }
  g_string_append_c (s, hash (h, 99) % 4 == 0 ? '?' : '.');
  if (hash (h, 77) % 5 == 0)
    {
      g_string_append_c (s, ' ');
      g_string_append (s, emoji[hash (h, 78) % G_N_ELEMENTS (emoji)]);
    }
}

static guint
utf16_len (const char *text, gsize bytes)
{
  guint n = 0;

  for (const char *p = text; p < text + bytes; p = g_utf8_next_char (p))
    n += g_utf8_get_char (p) >= 0x10000 ? 2 : 1;
  return n;
}

/* a formatted text: some sentences, with a bold word, a link or a mention now and then */
static void
text_json (GString *s, guint32 h, const char *fixed)
{
  g_autoptr (GString) t = g_string_new (fixed);
  GString *e = g_string_new (NULL);
  int len = hash (h, 5) % 10;

  if (!fixed)
    {
      int sentences = len < 4 ? 1 : len < 8 ? 2 : 5;

      if (len == 0)
        g_string_append (t, hash (h, 6) % 2 ? "Ok" : "👍");
      else
        for (int k = 0; k < sentences; k++)
          {
            if (k)
              g_string_append_c (t, ' ');
            sentence (t, hash (h, 10 + k), 3 + hash (h, 20 + k) % 12);
          }
      if (hash (h, 7) % 6 == 0)
        {
          gsize start = t->len;
          guint off;

          g_string_append (t, " https://vibeos.top/news");
          off = utf16_len (t->str, start + 1);
          g_string_append_printf (e, "%s{\"@type\":\"textEntity\",\"offset\":%u,\"length\":23,"
                                  "\"type\":{\"@type\":\"textEntityTypeUrl\"}}", e->len ? "," : "", off);
        }
      if (hash (h, 8) % 5 == 0 && t->len > 6)
        {
          /* the first word in bold */
          const char *space = strchr (t->str, ' ');
          guint n = space ? utf16_len (t->str, space - t->str) : utf16_len (t->str, t->len);

          g_string_append_printf (e, "%s{\"@type\":\"textEntity\",\"offset\":0,\"length\":%u,"
                                  "\"type\":{\"@type\":\"textEntityTypeBold\"}}", e->len ? "," : "", n);
        }
    }
  g_string_append (s, "{\"@type\":\"formattedText\",\"text\":");
  esc (s, t->str);
  g_string_append_printf (s, ",\"entities\":[%s]}", e->str);
  g_string_free (e, TRUE);
}

static gint64
message_date (Chat *c, int k)
{
  gint64 date = c->last_date;

  /* back from the newest: 2 to 50 minutes between them, a day's gap now and then */
  for (int j = c->count - 1; j > k; j--)
    date -= 120 + hash (chat_index (c), j) % 3000 + (hash (chat_index (c), j + 7) % 40 == 0 ? 86400 : 0);
  return date;
}

/* message `k` (0: the oldest) of chat `c`, as TDLib's JSON */
static void
message_json (GString *s, Chat *c, int k, gint64 date)
{
  int i = chat_index (c);
  guint32 h = hash (i * 7919 + 1, k);
  gint64 id = (gint64) (k + 1) << MSG_SHIFT;
  gboolean outgoing = c->kind != C_CHANNEL && h % 100 < 35;
  int r = hash (h, 1) % 100;
  const char *edited = g_hash_table_lookup (c->edits, GINT_TO_POINTER (k));

  g_string_append_printf (s, "{\"@type\":\"message\",\"id\":%" G_GINT64_FORMAT ",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"sender_id\":", id, c->id);
  if (c->kind == C_CHANNEL)
    g_string_append_printf (s, "{\"@type\":\"messageSenderChat\",\"chat_id\":%" G_GINT64_FORMAT "}", c->id);
  else
    g_string_append_printf (s, "{\"@type\":\"messageSenderUser\",\"user_id\":%" G_GINT64_FORMAT "}",
                            outgoing ? ME : c->kind == C_PRIVATE ? c->id : MEMBER_BASE + hash (h, 2) % N_MEMBERS);
  g_string_append_printf (s, ",\"is_outgoing\":%s,\"is_channel_post\":%s,\"date\":%" G_GINT64_FORMAT
                          ",\"edit_date\":%d", outgoing ? "true" : "false", c->kind == C_CHANNEL ? "true" : "false",
                          date, edited ? (int) date + 60 : 0);
  if (k > 3 && hash (h, 3) % 100 < 14 && c->kind != C_CHANNEL)
    g_string_append_printf (s, ",\"reply_to\":{\"@type\":\"messageReplyToMessage\",\"chat_id\":%" G_GINT64_FORMAT
                            ",\"message_id\":%" G_GINT64_FORMAT "}", c->id,
                            (gint64) (k - 1 - (int) (hash (h, 4) % 3) + 1) << MSG_SHIFT);
  if (hash (h, 9) % 100 < 5)
    {
      if (hash (h, 10) % 2)
        g_string_append_printf (s, ",\"forward_info\":{\"@type\":\"messageForwardInfo\",\"date\":%" G_GINT64_FORMAT
                                ",\"origin\":{\"@type\":\"messageOriginChannel\",\"chat_id\":%" G_GINT64_FORMAT
                                ",\"message_id\":1048576,\"author_signature\":\"\"}}", date - 3600,
                                fake.chats[8 % fake.n_chats].id);
      else
        g_string_append_printf (s, ",\"forward_info\":{\"@type\":\"messageForwardInfo\",\"date\":%" G_GINT64_FORMAT
                                ",\"origin\":{\"@type\":\"messageOriginHiddenUser\",\"sender_name\":\"Old Friend\"}}",
                                date - 7200);
    }
  g_string_append (s, ",\"content\":");
  if (edited)
    {
      g_string_append (s, "{\"@type\":\"messageText\",\"text\":");
      text_json (s, h, edited);
      g_string_append_c (s, '}');
    }
  else if (k == 0 && c->kind != C_PRIVATE)
    {
      g_autofree char *title = chat_title (c);

      g_string_append (s, c->kind == C_GROUP ? "{\"@type\":\"messageBasicGroupChatCreate\",\"member_user_ids\":[],"
                                               "\"title\":" : "{\"@type\":\"messageSupergroupChatCreate\",\"title\":");
      esc (s, title);
      g_string_append_c (s, '}');
    }
  else if (r < 10)
    {
      int w = 800, hgt = 400 + hash (h, 11) % 800;

      g_string_append (s, "{\"@type\":\"messagePhoto\",\"photo\":{\"@type\":\"photo\",\"has_stickers\":false,"
                          "\"sizes\":[{\"@type\":\"photoSize\",\"type\":\"m\",\"photo\":");
      file_json (s, F_THUMB, h & 0xFFFFFF, 12000);
      g_string_append_printf (s, ",\"width\":320,\"height\":%d,\"progressive_sizes\":[]},"
                                 "{\"@type\":\"photoSize\",\"type\":\"x\",\"photo\":", hgt * 320 / w);
      file_json (s, F_PHOTO, h & 0xFFFFFF, 90000);
      g_string_append_printf (s, ",\"width\":%d,\"height\":%d,\"progressive_sizes\":[]}]},\"caption\":", w, hgt);
      text_json (s, h, hash (h, 12) % 3 ? "" : NULL);
      g_string_append (s, ",\"show_caption_above_media\":false,\"has_spoiler\":false,\"is_secret\":false}");
    }
  else if (r < 14)
    {
      g_string_append (s, "{\"@type\":\"messageSticker\",\"sticker\":{\"@type\":\"sticker\",\"id\":\"1\","
                          "\"set_id\":\"1\",\"width\":512,\"height\":512,\"emoji\":");
      esc (s, emoji[hash (h, 13) % G_N_ELEMENTS (emoji)]);
      g_string_append (s, ",\"format\":{\"@type\":\"stickerFormatWebp\"},\"full_type\":{\"@type\":"
                          "\"stickerFullTypeRegular\"},\"sticker\":");
      file_json (s, F_STICKER, hash (h, 14) % 6, 20000);
      g_string_append (s, "},\"is_premium\":false}");
    }
  else if (r < 19)
    {
      guint8 wave[63];
      g_autofree char *b64 = NULL;

      for (guint j = 0; j < sizeof wave; j++)
        wave[j] = hash (h, 100 + j);
      b64 = g_base64_encode (wave, sizeof wave);
      g_string_append_printf (s, "{\"@type\":\"messageVoiceNote\",\"voice_note\":{\"@type\":\"voiceNote\","
                              "\"duration\":%u,\"waveform\":\"%s\",\"mime_type\":\"audio/x-wav\",\"voice\":",
                              2 + hash (h, 15) % 40, b64);
      file_json (s, F_VOICE, hash (h, 16) % 4, 64000);
      g_string_append_printf (s, "},\"caption\":{\"@type\":\"formattedText\",\"text\":\"\",\"entities\":[]},"
                              "\"is_listened\":%s}", k < c->count - 3 ? "true" : "false");
    }
  else if (r < 22)
    {
      g_string_append_printf (s, "{\"@type\":\"messageVideo\",\"video\":{\"@type\":\"video\",\"duration\":%u,"
                              "\"width\":1280,\"height\":720,\"file_name\":\"clip.mp4\",\"mime_type\":\"video/mp4\","
                              "\"thumbnail\":{\"@type\":\"thumbnail\",\"format\":{\"@type\":\"thumbnailFormatJpeg\"},"
                              "\"width\":320,\"height\":180,\"file\":", 5 + hash (h, 17) % 300);
      file_json (s, F_THUMB, (h >> 3) & 0xFFFFFF, 9000);
      g_string_append (s, "},\"video\":");
      file_json (s, F_DOCUMENT, (h >> 5) & 0xFFFFFF, 4800000);
      g_string_append (s, "},\"caption\":");
      text_json (s, h, hash (h, 18) % 2 ? "" : NULL);
      g_string_append (s, ",\"show_caption_above_media\":false,\"has_spoiler\":false,\"is_secret\":false,"
                          "\"alternative_videos\":[],\"storyboards\":[],\"start_timestamp\":0}");
    }
  else if (r < 25)
    {
      g_string_append (s, "{\"@type\":\"messageDocument\",\"document\":{\"@type\":\"document\",\"file_name\":");
      esc (s, hash (h, 19) % 2 ? "Report 2026.pdf" : "notes.txt");
      g_string_append (s, ",\"mime_type\":\"application/pdf\",\"document\":");
      file_json (s, F_DOCUMENT, (h >> 7) & 0xFFFFFF, 12000 + hash (h, 20) % 5000000);
      g_string_append (s, "},\"caption\":{\"@type\":\"formattedText\",\"text\":\"\",\"entities\":[]}}");
    }
  else if (r < 27 && c->kind == C_SUPERGROUP)
    g_string_append_printf (s, "{\"@type\":\"messageChatAddMembers\",\"member_user_ids\":[%d]}",
                            MEMBER_BASE + (int) (hash (h, 21) % N_MEMBERS));
  else
    {
      g_string_append (s, "{\"@type\":\"messageText\",\"text\":");
      text_json (s, h, NULL);
      g_string_append (s, "}");
    }
  g_string_append_c (s, '}');
}

/* messages of `c` from `from` (0: the newest), newest first, at most `limit`, `offset` (<= 0) newer ones first */
static int
history (GString *s, Chat *c, gint64 from, int offset, int limit)
{
  /* all ids, newest first: the sent ones (after the generated), then the generated */
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));
  int start = 0, n = 0;

  for (int j = c->sent->len - 1; j >= 0; j--)
    {
      gint64 id = ((gint64) (c->count + 1 + j)) << MSG_SHIFT;
      g_array_append_val (ids, id);
    }
  for (int k = c->count - 1; k >= 0; k--)
    {
      gint64 id = (gint64) (k + 1) << MSG_SHIFT;

      if (!g_hash_table_contains (c->gone, GINT_TO_POINTER (k)))
        g_array_append_val (ids, id);
    }
  /* as TDLib: offset 0 starts after from_message_id (older than it); a negative one takes it and -offset - 1 newer */
  if (from)
    {
      while (start < (int) ids->len && g_array_index (ids, gint64, start) > from)
        start++;
      if (start < (int) ids->len && g_array_index (ids, gint64, start) == from)
        start++;
    }
  start = MAX (start + offset, 0);
  for (int j = start; j < (int) ids->len && n < limit; j++, n++)
    {
      gint64 id = g_array_index (ids, gint64, j);
      int k = (id >> MSG_SHIFT) - 1;

      if (n)
        g_string_append_c (s, ',');
      if (k >= c->count)
        g_string_append (s, c->sent->pdata[k - c->count]);
      else
        message_json (s, c, k, message_date (c, k));
    }
  g_array_unref (ids);
  return n;
}

static void
last_message_json (GString *s, Chat *c)
{
  if (c->sent->len)
    g_string_append (s, c->sent->pdata[c->sent->len - 1]);
  else
    message_json (s, c, c->count - 1, c->last_date);
}

static gint64
chat_order (Chat *c)
{
  gint64 date = c->sent->len ? fake.now + c->sent->len : c->last_date;

  return c->pinned ? ((gint64) 1 << 62) - chat_index (c) : (date << 20) | (chat_index (c) & 0xFFFFF);
}

/* in folder 1 ("People": the first 200 chats' private ones) or 2 ("Channels") */
static gboolean
in_folder (Chat *c, int folder)
{
  return folder == 1 ? c->kind == C_PRIVATE && chat_index (c) < 200 && !c->archived
                     : c->kind == C_CHANNEL && !c->archived;
}

static void
positions_json (GString *s, Chat *c)
{
  gint64 order = chat_order (c);

  g_string_append_printf (s, "[{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"%s\"},\"order\":\"%" G_GINT64_FORMAT
                          "\",\"is_pinned\":%s}", c->archived ? "chatListArchive" : "chatListMain", order,
                          c->pinned ? "true" : "false");
  for (int f = 1; f <= 2; f++)
    if (in_folder (c, f))
      g_string_append_printf (s, ",{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"chatListFolder\","
                              "\"chat_folder_id\":%d},\"order\":\"%" G_GINT64_FORMAT "\",\"is_pinned\":false}", f,
                              order);
  g_string_append_c (s, ']');
}

static void
chat_json (GString *s, Chat *c)
{
  g_autofree char *title = chat_title (c);
  int i = chat_index (c);

  g_string_append_printf (s, "{\"@type\":\"chat\",\"id\":%" G_GINT64_FORMAT ",\"type\":", c->id);
  switch (c->kind)
    {
    case C_PRIVATE:
      g_string_append_printf (s, "{\"@type\":\"chatTypePrivate\",\"user_id\":%" G_GINT64_FORMAT "}", c->id);
      break;
    case C_GROUP:
      g_string_append_printf (s, "{\"@type\":\"chatTypeBasicGroup\",\"basic_group_id\":%d}", 400 + i);
      break;
    default:
      g_string_append_printf (s, "{\"@type\":\"chatTypeSupergroup\",\"supergroup_id\":%d,\"is_channel\":%s}",
                              500 + i, c->kind == C_CHANNEL ? "true" : "false");
    }
  g_string_append (s, ",\"title\":");
  esc (s, title);
  if (c->has_photo)
    {
      g_string_append (s, ",\"photo\":{\"@type\":\"chatPhotoInfo\",\"small\":");
      file_json (s, F_AVATAR, i, 9000);
      g_string_append (s, ",\"big\":");
      file_json (s, F_AVATAR, i, 9000);
      g_string_append (s, ",\"has_animation\":false,\"is_personal\":false}");
    }
  g_string_append_printf (s, ",\"permissions\":{\"@type\":\"chatPermissions\",\"can_send_basic_messages\":%s},"
                          "\"last_message\":", c->kind == C_CHANNEL ? "false" : "true");
  last_message_json (s, c);
  g_string_append (s, ",\"positions\":");
  positions_json (s, c);
  g_string_append_printf (s, ",\"unread_count\":%d,\"last_read_inbox_message_id\":%" G_GINT64_FORMAT
                          ",\"last_read_outbox_message_id\":%" G_GINT64_FORMAT ",\"unread_mention_count\":%d,"
                          "\"is_marked_as_unread\":false,\"notification_settings\":{\"@type\":"
                          "\"chatNotificationSettings\",\"use_default_mute_for\":%s,\"mute_for\":%d}}",
                          c->unread, c->last_read, (gint64) (c->count - 2) << MSG_SHIFT, c->mentions,
                          c->muted ? "false" : "true", c->muted ? 2147483647 : 0);
}

static void
new_chat (Chat *c)
{
  GString *s;
  int i = chat_index (c);

  if (c->kind == C_PRIVATE)
    update_user (c->id, first_names[i % G_N_ELEMENTS (first_names)],
                 last_names[(i / 3) % G_N_ELEMENTS (last_names)], c->has_photo, i % 3);
  else if (c->kind != C_GROUP)
    {
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateSupergroup\",\"supergroup\":{\"@type\":\"supergroup\","
                              "\"id\":%d,\"member_count\":%u,\"is_channel\":%s,\"status\":{\"@type\":"
                              "\"chatMemberStatusMember\",\"member_since_date\":0}}}", 500 + i,
                              12 + hash (i, 3) % 20000, c->kind == C_CHANNEL ? "true" : "false");
      push (s);
    }
  else
    {
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateBasicGroup\",\"basic_group\":{\"@type\":\"basicGroup\","
                              "\"id\":%d,\"member_count\":%u,\"status\":{\"@type\":\"chatMemberStatusMember\","
                              "\"member_since_date\":0}}}", 400 + i, 3 + hash (i, 3) % 40);
      push (s);
    }
  s = g_string_new ("{\"@type\":\"updateNewChat\",\"chat\":");
  chat_json (s, c);
  g_string_append_c (s, '}');
  push (s);
}

/* ---- the authorization ---- */

static void
set_auth (const char *state, const char *body)
{
  GString *s = g_string_new (NULL);

  g_free (fake.auth);
  fake.auth = g_strdup (state);
  g_string_append_printf (s, "{\"@type\":\"updateAuthorizationState\",\"authorization_state\":{\"@type\":\"%s\"%s%s}}",
                          state, body ? "," : "", body ? body : "");
  push (s);
}

static char *
marker (void)
{
  return g_build_filename (fake.db_dir, "fake-logged-in", NULL);
}

static void
ready (void)
{
  g_autofree char *mark = marker ();
  GString *s;

  g_mkdir_with_parents (fake.db_dir, 0700);
  g_file_set_contents (mark, "", 0, NULL);
  push (g_string_new ("{\"@type\":\"updateOption\",\"name\":\"my_id\",\"value\":{\"@type\":\"optionValueInteger\","
                      "\"value\":\"1000000\"}}"));
  update_user (ME, "Pat", "Example", FALSE, 0);
  for (int m = 0; m < N_MEMBERS; m++)
    update_user (MEMBER_BASE + m, first_names[(m + 5) % G_N_ELEMENTS (first_names)],
                 last_names[(m + 2) % G_N_ELEMENTS (last_names)], m % 3 != 0, m % 3);
  for (int k = 0; k < 3; k++)
    {
      static const char *const scopes[] = { "notificationSettingsScopePrivateChats",
                                            "notificationSettingsScopeGroupChats",
                                            "notificationSettingsScopeChannelChats" };
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateScopeNotificationSettings\",\"scope\":{\"@type\":\"%s\"},"
                              "\"notification_settings\":{\"@type\":\"scopeNotificationSettings\",\"mute_for\":0,"
                              "\"show_preview\":true}}", scopes[k]);
      push (s);
    }
  push (g_string_new ("{\"@type\":\"updateChatFolders\",\"chat_folders\":["
                      "{\"@type\":\"chatFolderInfo\",\"id\":1,\"name\":{\"@type\":\"chatFolderName\",\"text\":"
                      "{\"@type\":\"formattedText\",\"text\":\"People\",\"entities\":[]}}},"
                      "{\"@type\":\"chatFolderInfo\",\"id\":2,\"name\":{\"@type\":\"chatFolderName\",\"text\":"
                      "{\"@type\":\"formattedText\",\"text\":\"Channels\",\"entities\":[]}}}],"
                      "\"main_chat_list_position\":0,\"are_tags_enabled\":false}"));
  set_auth ("authorizationStateReady", NULL);
  push (g_string_new ("{\"@type\":\"updateConnectionState\",\"state\":{\"@type\":\"connectionStateReady\"}}"));
  fake.ready_sent = TRUE;
}

static gboolean
qr_scanned (gpointer data)
{
  g_mutex_lock (&fake.lock);
  if (g_strcmp0 (fake.auth, "authorizationStateWaitOtherDeviceConfirmation") == 0)
    ready ();
  g_mutex_unlock (&fake.lock);
  return G_SOURCE_REMOVE;
}

/* ---- files ---- */

static void
draw_png (const char *path, int kind, guint32 seed)
{
  int w = kind == F_PHOTO ? 800 : kind == F_THUMB ? 320 : 160, h = kind == F_PHOTO ? 400 + seed % 800 : kind == F_THUMB ? 200 + seed % 300 : 160;
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_RGB24, w, h);
  cairo_t *cr = cairo_create (surface);
  cairo_pattern_t *pattern = cairo_pattern_create_linear (0, 0, w, h);
  double hue = (seed % 360) / 360.0;

  cairo_pattern_add_color_stop_rgb (pattern, 0, 0.3 + 0.6 * fabs (sin (hue * 6.28)), 0.4 + 0.5 * fabs (cos (hue * 5)), 0.8);
  cairo_pattern_add_color_stop_rgb (pattern, 1, 0.1, 0.2 + 0.5 * hue, 0.4 + 0.4 * fabs (sin (hue * 3)));
  cairo_set_source (cr, pattern);
  cairo_paint (cr);
  for (int k = 0; k < 6; k++)
    {
      cairo_set_source_rgba (cr, 1, 1, 1, 0.12 + 0.05 * k);
      cairo_arc (cr, hash (seed, k) % w, hash (seed, k + 10) % h, 10 + hash (seed, k + 20) % (w / 3), 0, 2 * G_PI);
      cairo_fill (cr);
    }
  cairo_pattern_destroy (pattern);
  cairo_destroy (cr);
  cairo_surface_write_to_png (surface, path);
  cairo_surface_destroy (surface);
}

static void
draw_sticker (const char *path, guint32 seed)
{
  int size = 512;
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, size, size);
  cairo_t *cr = cairo_create (surface);
  guint8 *rgba, *data = cairo_image_surface_get_data (surface), *out = NULL;
  int stride = cairo_image_surface_get_stride (surface);
  size_t len;

  cairo_set_source_rgb (cr, 0.95, 0.75 - 0.1 * (seed % 3), 0.2 + 0.15 * (seed % 4));
  cairo_arc (cr, 256, 256, 220, 0, 2 * G_PI);
  cairo_fill (cr);
  cairo_set_source_rgb (cr, 0.2, 0.15, 0.1);
  cairo_arc (cr, 180, 210, 28, 0, 2 * G_PI);
  cairo_arc (cr, 332, 210, 28, 0, 2 * G_PI);
  cairo_fill (cr);
  cairo_set_line_width (cr, 22);
  cairo_arc (cr, 256, 280, 110, 0.15 * G_PI, 0.85 * G_PI);
  cairo_stroke (cr);
  cairo_destroy (cr);
  cairo_surface_flush (surface);
  /* cairo's premultiplied BGRA to WebP's plain RGBA */
  rgba = g_malloc (size * size * 4);
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++)
      {
        guint8 *p = data + y * stride + x * 4, *q = rgba + (y * size + x) * 4;
        guint a = p[3];

        q[0] = a ? p[2] * 255 / a : 0;
        q[1] = a ? p[1] * 255 / a : 0;
        q[2] = a ? p[0] * 255 / a : 0;
        q[3] = a;
      }
  len = WebPEncodeRGBA (rgba, size, size, size * 4, 80, &out);
  if (len)
    g_file_set_contents (path, (const char *) out, len, NULL);
  WebPFree (out);
  g_free (rgba);
  cairo_surface_destroy (surface);
}

static void
write_wav (const char *path, guint32 seed)
{
  int rate = 8000, seconds = 3, n = rate * seconds;
  GString *s = g_string_sized_new (44 + n * 2);
  guint32 v32;
  guint16 v16;

#define PUT32(x) (v32 = GUINT32_TO_LE (x), g_string_append_len (s, (char *) &v32, 4))
#define PUT16(x) (v16 = GUINT16_TO_LE (x), g_string_append_len (s, (char *) &v16, 2))
  g_string_append (s, "RIFF");
  PUT32 (36 + n * 2);
  g_string_append (s, "WAVEfmt ");
  PUT32 (16); PUT16 (1); PUT16 (1); PUT32 (rate); PUT32 (rate * 2); PUT16 (2); PUT16 (16);
  g_string_append (s, "data");
  PUT32 (n * 2);
  for (int k = 0; k < n; k++)
    PUT16 ((guint16) (gint16) (3000 * sin (2 * G_PI * (300 + 50 * (seed % 5)) * k / rate) * (k % 4000 < 3000)));
  g_file_set_contents (path, s->str, s->len, NULL);
  g_string_free (s, TRUE);
}

static void
download (gint64 extra, int id)
{
  int kind = id >> 24;
  guint32 seed = id & 0xFFFFFF;
  g_autofree char *path = g_strdup_printf ("%s/fake-%d-%u.%s", fake.files_dir, kind, seed,
                                           kind == F_STICKER ? "webp" : kind == F_VOICE ? "wav"
                                           : kind == F_DOCUMENT ? "txt" : "png");
  GString *s;

  g_mkdir_with_parents (fake.files_dir, 0700);
  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    switch (kind)
      {
      case F_STICKER:
        draw_sticker (path, seed);
        break;
      case F_VOICE:
        write_wav (path, seed);
        break;
      case F_DOCUMENT:
        g_file_set_contents (path, "A file made up by VibeGram's fake backend.\n", -1, NULL);
        break;
      default:
        draw_png (path, kind, seed);
      }
  s = g_string_new ("{\"@type\":\"updateFile\",\"file\":");
  file_json (s, kind, seed, 9000);
  g_string_append_c (s, '}');
  push (s);
  if (extra)
    {
      s = g_string_new (NULL);
      file_json (s, kind, seed, 9000);
      answer (extra, s->str);
      g_string_free (s, TRUE);
    }
}

/* ---- live messages ---- */

static void
chat_changed_last (Chat *c)
{
  GString *s = g_string_new (NULL);

  g_string_append_printf (s, "{\"@type\":\"updateChatLastMessage\",\"chat_id\":%" G_GINT64_FORMAT ",\"last_message\":",
                          c->id);
  last_message_json (s, c);
  g_string_append (s, ",\"positions\":");
  positions_json (s, c);
  g_string_append_c (s, '}');
  push (s);
}

static void
add_message (Chat *c, const char *text, gboolean outgoing, gint64 reply_to, gint64 *id_out)
{
  gint64 id = ((gint64) (c->count + 1 + c->sent->len)) << MSG_SHIFT;
  GString *m = g_string_new (NULL);

  fake.now = g_get_real_time () / G_USEC_PER_SEC;
  g_string_append_printf (m, "{\"@type\":\"message\",\"id\":%" G_GINT64_FORMAT ",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"sender_id\":{\"@type\":\"messageSenderUser\",\"user_id\":%" G_GINT64_FORMAT "},"
                          "\"is_outgoing\":%s,\"date\":%" G_GINT64_FORMAT ",\"edit_date\":0", id, c->id,
                          outgoing ? ME : c->kind == C_PRIVATE ? c->id : MEMBER_BASE + 1,
                          outgoing ? "true" : "false", fake.now);
  if (reply_to)
    g_string_append_printf (m, ",\"reply_to\":{\"@type\":\"messageReplyToMessage\",\"chat_id\":%" G_GINT64_FORMAT
                            ",\"message_id\":%" G_GINT64_FORMAT "}", c->id, reply_to);
  g_string_append (m, ",\"content\":{\"@type\":\"messageText\",\"text\":{\"@type\":\"formattedText\",\"text\":");
  esc (m, text);
  g_string_append (m, ",\"entities\":[]}}}");
  g_ptr_array_add (c->sent, g_string_free (m, FALSE));
  if (id_out)
    *id_out = id;
}

static gboolean
live_tick (gpointer data)
{
  Chat *c;
  GString *s;
  int pick;
  g_autoptr (GString) text = g_string_new (NULL);

  g_mutex_lock (&fake.lock);
  if (!fake.ready_sent)
    {
      g_mutex_unlock (&fake.lock);
      return G_SOURCE_CONTINUE;
    }
  fake.live_tick++;
  pick = hash (fake.live_tick, 3) % MIN (fake.n_chats, 12);
  c = &fake.chats[pick];
  sentence (text, hash (fake.live_tick, 4), 4 + fake.live_tick % 8);
  add_message (c, text->str, FALSE, 0, NULL);
  s = g_string_new ("{\"@type\":\"updateNewMessage\",\"message\":");
  g_string_append (s, c->sent->pdata[c->sent->len - 1]);
  g_string_append_c (s, '}');
  push (s);
  chat_changed_last (c);
  c->unread++;
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateChatReadInbox\",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"last_read_inbox_message_id\":%" G_GINT64_FORMAT ",\"unread_count\":%d}", c->id,
                          c->last_read, c->unread);
  push (s);
  if (fake.live_tick % 3 == 0 && fake.chats[0].count > 10)
    {
      /* an edit and a deletion in the first chat, among its newest generated messages */
      Chat *first = &fake.chats[0];
      int k = first->count - 2 - (fake.live_tick / 3) % 5, gone = first->count - 8 - (fake.live_tick / 3) % 5;
      g_autoptr (GString) edited = g_string_new ("Edited: ");

      sentence (edited, hash (fake.live_tick, 9), 6);
      g_hash_table_replace (first->edits, GINT_TO_POINTER (k), g_strdup (edited->str));
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateMessageContent\",\"chat_id\":%" G_GINT64_FORMAT
                              ",\"message_id\":%" G_GINT64_FORMAT ",\"new_content\":{\"@type\":\"messageText\","
                              "\"text\":", first->id, (gint64) (k + 1) << MSG_SHIFT);
      text_json (s, 0, edited->str);
      g_string_append (s, "}}");
      push (s);
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateMessageEdited\",\"chat_id\":%" G_GINT64_FORMAT
                              ",\"message_id\":%" G_GINT64_FORMAT ",\"edit_date\":%" G_GINT64_FORMAT "}", first->id,
                              (gint64) (k + 1) << MSG_SHIFT, fake.now);
      push (s);
      if (!g_hash_table_contains (first->gone, GINT_TO_POINTER (gone)))
        {
          g_hash_table_add (first->gone, GINT_TO_POINTER (gone));
          s = g_string_new (NULL);
          g_string_append_printf (s, "{\"@type\":\"updateDeleteMessages\",\"chat_id\":%" G_GINT64_FORMAT
                                  ",\"message_ids\":[%" G_GINT64_FORMAT "],\"is_permanent\":true,\"from_cache\":false}",
                                  first->id, (gint64) (gone + 1) << MSG_SHIFT);
          push (s);
        }
    }
  g_mutex_unlock (&fake.lock);
  return G_SOURCE_CONTINUE;
}

/* ---- requests ---- */

static Chat *
req_chat (JsonObject *req)
{
  return chat_by_id (json_object_get_int_member_with_default (req, "chat_id", 0));
}

static const char *
str (JsonObject *o, const char *member)
{
  return o ? json_object_get_string_member_with_default (o, member, "") : "";
}

/* an object member, or NULL when it is absent (TDLib's optional fields) */
static JsonObject *
member (JsonObject *object, const char *name)
{
  return object && json_object_has_member (object, name) ? json_object_get_object_member (object, name) : NULL;
}

static void
load_chats (gint64 extra, JsonObject *req)
{
  JsonObject *list = member (req, "chat_list");
  const char *type = str (list, "@type");
  int limit = json_object_get_int_member_with_default (req, "limit", 100), which, given = 0;

  which = g_str_equal (type, "chatListArchive") ? 1 : g_str_equal (type, "chatListFolder") ? 2 : 0;
  if (which == 2)
    {
      /* a folder's chats are among the main list's: send those not sent yet */
      int folder = json_object_get_int_member_with_default (list, "chat_folder_id", 0);

      for (int i = 0; i < fake.n_chats && given < limit; i++)
        if (in_folder (&fake.chats[i], folder) && i >= fake.loaded[0])
          {
            new_chat (&fake.chats[i]);
            given++;
          }
      if (!given)
        error (extra, 404, "Not Found");
      else
        ok (extra);
      return;
    }
  while (fake.loaded[which] < fake.n_chats && given < limit)
    {
      Chat *c = &fake.chats[fake.loaded[which]++];

      if (c->archived != (which == 1) || (which == 0 && (in_folder (c, 1) || in_folder (c, 2)) && FALSE))
        continue;
      new_chat (c);
      given++;
    }
  if (!given)
    error (extra, 404, "Not Found");
  else
    ok (extra);
}

static void
get_history (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  GString *s = g_string_new (NULL);
  int n;

  if (!c)
    {
      error (extra, 400, "Chat not found");
      g_string_free (s, TRUE);
      return;
    }
  g_string_append (s, "{\"@type\":\"messages\",\"total_count\":0,\"messages\":[");
  n = history (s, c, json_object_get_int_member_with_default (req, "from_message_id", 0),
               json_object_get_int_member_with_default (req, "offset", 0),
               MIN (json_object_get_int_member_with_default (req, "limit", 50), 100));
  g_string_append (s, "]}");
  answer (extra, s->str);
  (void) n;
  g_string_free (s, TRUE);
}

static void
get_message (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  gint64 id = json_object_get_int_member_with_default (req, "message_id", 0);
  int k = (id >> MSG_SHIFT) - 1;
  GString *s;

  if (!c || k < 0 || k >= c->count + (int) c->sent->len || g_hash_table_contains (c->gone, GINT_TO_POINTER (k)))
    {
      error (extra, 404, "Not Found");
      return;
    }
  s = g_string_new (NULL);
  if (k >= c->count)
    g_string_append (s, c->sent->pdata[k - c->count]);
  else
    message_json (s, c, k, message_date (c, k));
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
send_message (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  JsonObject *content = member (req, "input_message_content");
  JsonObject *text = member (content, "text");
  JsonObject *reply = member (req, "reply_to");
  gint64 reply_to = reply ? json_object_get_int_member_with_default (reply, "message_id", 0) : 0, id, temp;
  GString *s;
  char *pending;

  if (!c || !text)
    {
      error (extra, 400, "Bad request");
      return;
    }
  add_message (c, str (text, "text"), TRUE, reply_to, &id);
  /* first a pending message with a temporary id, then it "arrives" with its own */
  temp = id + 1 + fake.next_temp++;
  pending = g_strdup (c->sent->pdata[c->sent->len - 1]);
  {
    g_autofree char *from = g_strdup_printf ("\"id\":%" G_GINT64_FORMAT ",", id);
    g_autofree char *to = g_strdup_printf ("\"id\":%" G_GINT64_FORMAT ",\"sending_state\":{\"@type\":"
                                           "\"messageSendingStatePending\",\"sending_id\":1},", temp);
    char *at = strstr (pending, from);
    GString *p = g_string_new (NULL);

    g_string_append_len (p, pending, at - pending);
    g_string_append (p, to);
    g_string_append (p, at + strlen (from));
    g_free (pending);
    pending = g_string_free (p, FALSE);
  }
  answer (extra, pending);
  s = g_string_new ("{\"@type\":\"updateNewMessage\",\"message\":");
  g_string_append (s, pending);
  g_string_append_c (s, '}');
  push (s);
  g_free (pending);
  s = g_string_new ("{\"@type\":\"updateMessageSendSucceeded\",\"message\":");
  g_string_append (s, c->sent->pdata[c->sent->len - 1]);
  g_string_append_printf (s, ",\"old_message_id\":%" G_GINT64_FORMAT "}", temp);
  push (s);
  chat_changed_last (c);
}

static void
search_chats (gint64 extra, JsonObject *req)
{
  g_autofree char *query = g_utf8_casefold (str (req, "query"), -1);
  int limit = json_object_get_int_member_with_default (req, "limit", 50), n = 0;
  GString *s = g_string_new ("{\"@type\":\"chats\",\"total_count\":0,\"chat_ids\":[");

  for (int i = 0; i < fake.n_chats && n < limit && *query; i++)
    {
      g_autofree char *title = chat_title (&fake.chats[i]);
      g_autofree char *folded = g_utf8_casefold (title, -1);

      if (strstr (folded, query) && i < MAX (fake.loaded[0], fake.loaded[1]))
        g_string_append_printf (s, "%s%" G_GINT64_FORMAT, n++ ? "," : "", fake.chats[i].id);
    }
  g_string_append (s, "]}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
search_messages (gint64 extra, JsonObject *req)
{
  g_autofree char *query = g_utf8_casefold (str (req, "query"), -1);
  GString *s = g_string_new ("{\"@type\":\"foundMessages\",\"total_count\":0,\"next_offset\":\"\",\"messages\":[");
  int n = 0;

  for (int i = 0; i < MIN (fake.n_chats, 40) && n < 50 && *query; i++)
    {
      Chat *c = &fake.chats[i];

      for (int k = c->count - 1; k >= MAX (0, c->count - 60) && n < 50; k--)
        {
          GString *m = g_string_new (NULL);
          g_autofree char *folded = NULL;

          message_json (m, c, k, message_date (c, k));
          folded = g_utf8_casefold (m->str, -1);
          if (strstr (folded, "\"messagetext\"") && strstr (folded, query))
            {
              g_string_append_printf (s, "%s%s", n++ ? "," : "", m->str);
            }
          g_string_free (m, TRUE);
        }
    }
  g_string_append (s, "]}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
view_messages (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  JsonArray *ids = json_object_get_array_member (req, "message_ids");
  gint64 top = 0;
  GString *s;

  ok (extra);
  if (!c || !ids)
    return;
  for (guint j = 0; j < json_array_get_length (ids); j++)
    top = MAX (top, json_array_get_int_element (ids, j));
  if (top <= c->last_read)
    return;
  c->last_read = top;
  c->unread = 0;
  for (gint64 id = ((gint64) (c->count + c->sent->len)) << MSG_SHIFT; id > top; id -= 1 << MSG_SHIFT)
    c->unread++;
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateChatReadInbox\",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"last_read_inbox_message_id\":%" G_GINT64_FORMAT ",\"unread_count\":%d}", c->id, top,
                          c->unread);
  push (s);
}

static void
handle (JsonObject *req)
{
  const char *type = str (req, "@type");
  gint64 extra = json_object_get_int_member_with_default (req, "@extra", 0);

  if (fake.delay_ms)
    g_usleep (fake.delay_ms * 1000);
  if (!fake.started)
    {
      fake.started = TRUE;
      set_auth ("authorizationStateWaitTdlibParameters", NULL);
    }
  if (g_str_equal (type, "setTdlibParameters"))
    {
      g_autofree char *mark = NULL;

      g_free (fake.db_dir);
      fake.db_dir = g_strdup (str (req, "database_directory"));
      if (!fake.files_dir)
        fake.files_dir = g_strdup (*str (req, "files_directory") ? str (req, "files_directory") : fake.db_dir);
      mark = marker ();
      ok (extra);
      if (g_getenv ("VIBEGRAM_FAKE_LOGGED_IN") || g_file_test (mark, G_FILE_TEST_EXISTS))
        ready ();
      else
        set_auth ("authorizationStateWaitPhoneNumber", NULL);
    }
  else if (g_str_equal (type, "setAuthenticationPhoneNumber"))
    {
      g_autoptr (GString) body = g_string_new ("\"code_info\":{\"@type\":\"authenticationCodeInfo\",\"phone_number\":");

      esc (body, str (req, "phone_number"));
      g_string_append (body, ",\"type\":{\"@type\":\"authenticationCodeTypeTelegramMessage\",\"length\":5},"
                             "\"next_type\":{\"@type\":\"authenticationCodeTypeSms\",\"length\":5},\"timeout\":60}");
      ok (extra);
      set_auth ("authorizationStateWaitCode", body->str);
    }
  else if (g_str_equal (type, "resendAuthenticationCode"))
    ok (extra);
  else if (g_str_equal (type, "checkAuthenticationCode"))
    {
      if (!g_str_equal (str (req, "code"), "12345"))
        error (extra, 400, "PHONE_CODE_INVALID");
      else
        {
          ok (extra);
          if (g_getenv ("VIBEGRAM_FAKE_PASSWORD"))
            set_auth ("authorizationStatePasswordPlaceholder", NULL), set_auth ("authorizationStateWaitPassword",
                      "\"password_hint\":\"the usual\",\"has_recovery_email_address\":false");
          else
            ready ();
        }
    }
  else if (g_str_equal (type, "checkAuthenticationPassword"))
    {
      if (!g_str_equal (str (req, "password"), g_getenv ("VIBEGRAM_FAKE_PASSWORD") ?: ""))
        error (extra, 400, "PASSWORD_HASH_INVALID");
      else
        {
          ok (extra);
          ready ();
        }
    }
  else if (g_str_equal (type, "requestQrCodeAuthentication"))
    {
      const char *delay = g_getenv ("VIBEGRAM_FAKE_QR_DELAY");
      GSource *source = g_timeout_source_new_seconds (delay ? atoi (delay) : 8);

      ok (extra);
      set_auth ("authorizationStateWaitOtherDeviceConfirmation", "\"link\":\"tg://login?token=Tm92YWdyYW0tZmFrZS1"
                                                                 "sb2dpbi10b2tlbi1mb3ItdGVzdHM\"");
      g_source_set_callback (source, qr_scanned, NULL, NULL);
      g_source_attach (source, fake.context);
      g_source_unref (source);
    }
  else if (g_str_equal (type, "logOut") || g_str_equal (type, "close"))
    {
      g_autofree char *mark = fake.db_dir ? marker () : NULL;

      ok (extra);
      if (g_str_equal (type, "logOut") && mark)
        g_unlink (mark);
      set_auth (g_str_equal (type, "logOut") ? "authorizationStateLoggingOut" : "authorizationStateClosing", NULL);
      set_auth ("authorizationStateClosed", NULL);
      /* a new client's first request starts again from the parameters, as TDLib's does */
      fake.started = FALSE;
    }
  else if (g_str_equal (type, "loadChats"))
    load_chats (extra, req);
  else if (g_str_equal (type, "getChatHistory"))
    get_history (extra, req);
  else if (g_str_equal (type, "getMessage") || g_str_equal (type, "getMessageLocally"))
    get_message (extra, req);
  else if (g_str_equal (type, "getChat"))
    {
      Chat *c = req_chat (req);
      GString *s = g_string_new (NULL);

      if (c)
        {
          chat_json (s, c);
          answer (extra, s->str);
        }
      else
        error (extra, 400, "Chat not found");
      g_string_free (s, TRUE);
    }
  else if (g_str_equal (type, "sendMessage"))
    send_message (extra, req);
  else if (g_str_equal (type, "viewMessages"))
    view_messages (extra, req);
  else if (g_str_equal (type, "downloadFile"))
    download (extra, json_object_get_int_member_with_default (req, "file_id", 0));
  else if (g_str_equal (type, "searchChats"))
    search_chats (extra, req);
  else if (g_str_equal (type, "searchChatsOnServer"))
    answer (extra, "{\"@type\":\"chats\",\"total_count\":0,\"chat_ids\":[]}");
  else if (g_str_equal (type, "searchMessages"))
    search_messages (extra, req);
  else if (g_str_equal (type, "getOption"))
    answer (extra, "{\"@type\":\"optionValueString\",\"value\":\"1.8.72-fake\"}");
  else
    /* openChat, closeChat, setOption, sendChatAction, openMessageContent and the rest */
    ok (extra);
}

static gpointer
worker (gpointer data)
{
  g_autoptr (JsonParser) parser = json_parser_new ();

  g_main_context_push_thread_default (fake.context);
  for (;;)
    {
      char *text = g_async_queue_timeout_pop (fake.in, 50000);

      while (g_main_context_iteration (fake.context, FALSE))
        ;
      if (!text)
        continue;
      if (json_parser_load_from_data (parser, text, -1, NULL) && JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
        {
          g_mutex_lock (&fake.lock);
          handle (json_node_get_object (json_parser_get_root (parser)));
          g_mutex_unlock (&fake.lock);
        }
      g_free (text);
    }
  return NULL;
}

/* ---- TDLib's four functions ---- */

EXPORT int
td_create_client_id (void)
{
  static gsize once = 0;

  if (g_once_init_enter (&once))
    {
      const char *live = g_getenv ("VIBEGRAM_FAKE_LIVE"), *delay = g_getenv ("VIBEGRAM_FAKE_DELAY");

      g_mutex_init (&fake.lock);
      fake.in = g_async_queue_new ();
      fake.out = g_async_queue_new ();
      fake.context = g_main_context_new ();
      fake.files_dir = g_getenv ("VIBEGRAM_FAKE_DIR") ? g_strdup (g_getenv ("VIBEGRAM_FAKE_DIR")) : NULL;
      fake.delay_ms = delay ? atoi (delay) : 0;
      make_world ();
      if (live && atoi (live) > 0)
        {
          GSource *source = g_timeout_source_new_seconds (atoi (live));

          g_source_set_callback (source, live_tick, NULL, NULL);
          g_source_attach (source, fake.context);
          g_source_unref (source);
        }
      fake.thread = g_thread_new ("fake-td", worker, NULL);
      g_once_init_leave (&once, 1);
    }
  return 1;
}

EXPORT void
td_send (int client_id, const char *request)
{
  g_async_queue_push (fake.in, g_strdup (request));
}

EXPORT const char *
td_receive (double timeout)
{
  g_clear_pointer (&fake.last, g_free);
  if (!fake.out)
    {
      g_usleep (timeout * G_USEC_PER_SEC);
      return NULL;
    }
  fake.last = g_async_queue_timeout_pop (fake.out, timeout * G_USEC_PER_SEC);
  return fake.last;
}

EXPORT const char *
td_execute (const char *request)
{
  return "{\"@type\":\"ok\"}";
}
