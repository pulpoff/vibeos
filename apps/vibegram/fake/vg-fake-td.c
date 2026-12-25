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
 *   VIBEGRAM_FAKE_DELAY     milliseconds each answer takes (default 0), as a network would
 *   VIBEGRAM_FAKE_MEDIA_DIR a folder of real photos, videos and sounds (the names in sample_list below): the first
 *                           channel (the 9th chat) is then made of them, in TDLib's shapes (an album, a GIF, a round
 *                           video, voice notes), and downloadFile gives them in pieces as TDLib does
 *   VIBEGRAM_FAKE_RATE      bytes a second those downloads go at (default 0: at once), from downloadFile's offset to
 *                           the end and then the start, each piece told in updateFile as TDLib tells it; and the
 *                           uploads of photos, videos, sounds and files sent (sendMessage, sendMessageAlbum), told in
 *                           updateFile, then updateMessageSendSucceeded. A file whose name has "fail" in it fails
 *                           half way the first time (updateMessageSendFailed), and goes when resendMessages sends it
 *                           again; deleteMessages stops an upload.
 *   VIBEGRAM_FAKE_EMOJI     a Lottie sticker (.tgs): the 4th chat's newest messages are then emoji and what TDLib
 *                           sends for them (emoji_messages below), their animated emoji's stickers that file
 * The second channel (the 19th chat) has a sponsored message (getChatSponsoredMessages): a reportable ad whose link
 * is the 3rd chat's user's (t.me/user2000002, as getInternalLinkType and searchPublicChat read it), and whose report
 * asks for one of two reasons first. */
#include <cairo.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <webp/encode.h>

#define EXPORT __attribute__ ((visibility ("default")))

#define ME          1000000
#define USER_BASE   2000000
#define MEMBER_BASE 3000000
#define N_MEMBERS   48
#define MSG_SHIFT   20        /* server message ids are multiples of 2^20 */

enum { F_AVATAR = 1, F_PHOTO, F_STICKER, F_VOICE, F_DOCUMENT, F_THUMB, F_MEMBER_AVATAR, F_SAMPLE, F_UPLOAD, F_EMOJI };
enum { C_PRIVATE, C_GROUP, C_SUPERGROUP, C_CHANNEL };

typedef struct {
  gint64 id;
  int    kind;
  int    count;               /* generated messages */
  gint64 last_date;
  int    unread, mentions;
  gboolean pinned, muted, archived, has_photo;
  gboolean left;              /* a group or channel the account left (leaveChat), until joinChat */
  gint64 last_read;
  GPtrArray *sent;            /* char *: JSON of messages sent here, newest last */
  GHashTable *edits;          /* message index -> char * new text */
  GHashTable *gone;           /* message index: deleted */
  gboolean made;              /* made by the account (createPrivateChat, createNewBasicGroupChat, ...) */
  char  *title, *first, *last; /* a made chat's title; a made private chat's user's names */
  int    members;             /* a made group's member count */
  gboolean given;             /* told to the app (updateNewChat) */
} Chat;

/* a user importContacts added, who has no chat yet */
typedef struct {
  gint64 id;
  char  *first, *last;
} Person;

#define SPARE_CHATS 32        /* room for the chats the account makes */
#define PERSON_BASE 4000000

static struct {
  GMutex       lock;
  GAsyncQueue *in, *out;
  GThread     *thread;
  char        *last;
  int          n_chats, n_world;      /* n_world: the chats make_world made, the rest are the account's */
  Chat        *chats;
  GPtrArray   *people;        /* Person: the imported */
  char        *db_dir, *files_dir;
  char        *auth;
  int          loaded[3];     /* chats given by loadChats: main, archive, folders */
  gboolean     started, ready_sent;
  gint64       now;
  guint        live_tick;
  int          delay_ms;
  gint64       next_temp;
  GMainContext *context;
  char        *media_dir;     /* VIBEGRAM_FAKE_MEDIA_DIR */
  gint64       rate;          /* VIBEGRAM_FAKE_RATE */
  struct _Sample **samples;   /* the media chat's messages, oldest first (NULL-ended) */
  int          n_samples;
  GPtrArray   *uploads;       /* Upload: the files sent, in order */
  GPtrArray   *listed;        /* Listed: TDLib's list of downloads, oldest first */
  gint64       next_album;
  gboolean     archive_settings[3];   /* archiveChatListSettings: unknown users, unmuted, from folders */
  guint        sessions_gone;         /* the other sessions terminated, a bit each */
  int          sessions_ttl;          /* setInactiveSessionTtl's days, 0: TDLib's 180 */
  char        *my_bio;                /* setBio's, the account's own (none at first) */
  GPtrArray   *folders;               /* Folder: the chat folders, in order */
  int          next_folder;           /* createChatFolder's next id */
} fake;

#define MEDIA_CHAT 8          /* the first channel */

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

static void make_samples (void);
static void folders_init (void);

static void
make_world (void)
{
  const char *env = g_getenv ("VIBEGRAM_FAKE_CHATS");
  int n = env ? atoi (env) : 1000, first = g_getenv ("VIBEGRAM_FAKE_MESSAGES") ? atoi (g_getenv ("VIBEGRAM_FAKE_MESSAGES")) : 5000;

  fake.n_chats = fake.n_world = MAX (n, 1);
  fake.chats = g_new0 (Chat, fake.n_chats + SPARE_CHATS);
  fake.people = g_ptr_array_new ();
  folders_init ();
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
  if (fake.media_dir && fake.n_chats > MEDIA_CHAT)
    {
      Chat *c = &fake.chats[MEDIA_CHAT];

      make_samples ();
      c->count = MAX (fake.n_samples, 1);
      c->unread = 0;
      c->last_read = (gint64) c->count << MSG_SHIFT;
    }
}

static char *
chat_title (Chat *c)
{
  int i = chat_index (c);

  if (c->title)
    return g_strdup (c->title);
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
                                           : kind == F_DOCUMENT ? "txt" : kind == F_EMOJI ? "tgs" : "png");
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
  /* the account's own number: one of Ofcom's for drama (020 7946 0xxx) */
  g_string_append_printf (s, ",\"usernames\":{\"@type\":\"usernames\",\"active_usernames\":[\"user%" G_GINT64_FORMAT
                          "\"]},\"phone_number\":\"%s\",\"status\":", id, id == ME ? "442079460000" : "");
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
  /* the contacts (getContacts'): the first 80 chats' private ones but every fourth, and the imported */
  {
    Chat *c = chat_by_id (id);
    int i = c ? chat_index (c) : -1;
    gboolean contact = (i >= 0 && i < MIN (fake.n_world, 80) && c->kind == C_PRIVATE && i % 4 != 3) ||
                       (id >= PERSON_BASE && id < PERSON_BASE + 100000);

    g_string_append_printf (s, ",\"is_contact\":%s", contact ? "true" : "false");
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

/* a plain formatted text */
static void
caption_json (GString *s, const char *text)
{
  g_string_append (s, "{\"@type\":\"formattedText\",\"text\":");
  esc (s, text);
  g_string_append (s, ",\"entities\":[]}");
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

/* ---- a chat of real media (VIBEGRAM_FAKE_MEDIA_DIR) ---- */

enum { M_TEXT, M_PHOTO, M_VIDEO, M_ANIMATION, M_VIDEO_NOTE, M_VOICE, M_AUDIO, M_DOCUMENT };

/* one of the media chat's messages, and its file's download */
typedef struct _Sample {
  const char *name;           /* in the media folder; for M_TEXT, the text */
  int         kind, width, height, duration;
  gint64      album;
  gboolean    streaming;      /* a video's supports_streaming */
  const char *mime;
  const char *file_name;      /* a document's name (its sample file is any of the others) */
  /* the download: which pieces are here, from where it goes, whether it goes */
  int         index;
  gint64      size;
  guint8     *have;           /* a byte a piece */
  int         n_pieces;
  gint64      offset;
  gboolean    active, complete;
  GSource    *timer;
  gint64      credit;         /* the bytes the rate allows and no piece has used yet */
} Sample;

#define PIECE (64 * 1024)

static const Sample sample_list[] = {
  { "Photos, an album, videos, a GIF, a round video message, voice messages and a song, for VibeGram's viewer.",
    M_TEXT },
  { "photo-2560x1440.jpg", M_PHOTO, 2560, 1440 },
  { "photo-6000x4000.jpg", M_PHOTO, 6000, 4000 },
  { "photo-tall-1080x5000.jpg", M_PHOTO, 1080, 5000 },
  { "photo-1200x900.png", M_PHOTO, 1200, 900, 0, 7001 },
  { "photo-tiny-90.jpg", M_PHOTO, 90, 90, 0, 7001 },
  { "photo-2560x1440.jpg", M_PHOTO, 2560, 1440, 0, 7001 },
  { "video-h264.mp4", M_VIDEO, 1280, 720, 8, 0, TRUE, "video/mp4" },
  { "video-h264-moov-end.mp4", M_VIDEO, 1280, 720, 8, 0, FALSE, "video/mp4" },
  { "video-1080.mp4", M_VIDEO, 1920, 1080, 20, 0, TRUE, "video/mp4" },
  { "video.webm", M_VIDEO, 960, 540, 6, 0, TRUE, "video/webm" },
  { "video-hevc.mp4", M_VIDEO, 1280, 720, 6, 0, TRUE, "video/mp4" },
  { "gif.mp4", M_ANIMATION, 480, 270, 3, 0, TRUE, "video/mp4" },
  { "round.mp4", M_VIDEO_NOTE, 384, 384, 5, 0, TRUE, "video/mp4" },
  { "voice.ogg", M_VOICE, 0, 0, 6, 0, FALSE, "audio/ogg" },
  { "voice.ogg", M_VOICE, 0, 0, 6, 0, FALSE, "audio/ogg" },
  { "audio.mp3", M_AUDIO, 0, 0, 10, 0, FALSE, "audio/mpeg" },
  /* files, the newest messages: downloaded into the list of downloads, paused, resumed, cancelled, saved */
  { "video.webm", M_DOCUMENT, 0, 0, 0, 0, FALSE, "application/zip", "Project files.zip" },
  { "photo-6000x4000.jpg", M_DOCUMENT, 0, 0, 0, 0, FALSE, "application/pdf", "Manual.pdf" },
  { "photo-1200x900.png", M_DOCUMENT, 0, 0, 0, 0, FALSE,
    "application/vnd.openxmlformats-officedocument.wordprocessingml.document", "Letter.docx" },
  { "photo-tiny-90.jpg", M_DOCUMENT, 0, 0, 0, 0, FALSE, "text/plain", "notes.txt" },
};

/* the samples whose files are in the folder, in order */
static void
make_samples (void)
{
  GPtrArray *list = g_ptr_array_new ();

  for (guint i = 0; i < G_N_ELEMENTS (sample_list); i++)
    {
      g_autofree char *path = sample_list[i].kind == M_TEXT ? NULL
                              : g_build_filename (fake.media_dir, sample_list[i].name, NULL);
      Sample *sample;
      GStatBuf st;

      if (path && (g_stat (path, &st) != 0 || st.st_size <= 0))
        continue;
      sample = g_new0 (Sample, 1);
      *sample = sample_list[i];
      sample->index = list->len;
      if (path)
        {
          sample->size = st.st_size;
          sample->n_pieces = (st.st_size + PIECE - 1) / PIECE;
          sample->have = g_new0 (guint8, sample->n_pieces);
        }
      g_ptr_array_add (list, sample);
    }
  fake.n_samples = list->len;
  g_ptr_array_add (list, NULL);
  fake.samples = (Sample **) g_ptr_array_free (list, FALSE);
}

static gboolean
is_media_chat (Chat *c)
{
  return fake.samples && chat_index (c) == MEDIA_CHAT;
}

static const char *
sample_ext (Sample *sample)
{
  const char *dot = strrchr (sample->file_name ? sample->file_name : sample->name, '.');

  return dot ? dot + 1 : "bin";
}

/* where the sample's file is, whole or in pieces (TDLib keeps a file being downloaded under another name) */
static char *
sample_path (Sample *sample, gboolean part)
{
  return g_strdup_printf ("%s/%s-%d-%d.%s", fake.files_dir, part ? "part" : "fake", F_SAMPLE, sample->index,
                          sample_ext (sample));
}

static gint64
sample_have (Sample *sample)
{
  gint64 n = 0;

  for (int i = 0; i < sample->n_pieces; i++)
    if (sample->have[i])
      n += i == sample->n_pieces - 1 ? sample->size - (gint64) i * PIECE : PIECE;
  return n;
}

/* the bytes here in one run from the download's offset */
static gint64
sample_prefix (Sample *sample)
{
  gint64 n = 0;
  int i = sample->offset / PIECE;

  if (sample->complete)
    return sample->size - sample->offset;
  for (; i < sample->n_pieces && sample->have[i]; i++)
    n = MIN ((gint64) (i + 1) * PIECE, sample->size) - sample->offset;
  return MAX (n, 0);
}

static void
sample_file_json (GString *s, Sample *sample)
{
  int id = (F_SAMPLE << 24) | sample->index;
  gint64 have = sample_have (sample);
  g_autofree char *path = have ? sample_path (sample, !sample->complete) : g_strdup ("");

  g_string_append_printf (s, "{\"@type\":\"file\",\"id\":%d,\"size\":%" G_GINT64_FORMAT ",\"expected_size\":%"
                          G_GINT64_FORMAT ",\"local\":{\"@type\":\"localFile\",\"path\":", id, sample->size,
                          sample->size);
  esc (s, path);
  g_string_append_printf (s, ",\"can_be_downloaded\":true,\"can_be_deleted\":true,\"is_downloading_active\":%s,"
                          "\"is_downloading_completed\":%s,\"download_offset\":%" G_GINT64_FORMAT
                          ",\"downloaded_prefix_size\":%" G_GINT64_FORMAT ",\"downloaded_size\":%" G_GINT64_FORMAT "},"
                          "\"remote\":{\"@type\":\"remoteFile\",\"id\":\"sample%d\",\"is_uploading_completed\":true}}",
                          sample->active ? "true" : "false", sample->complete ? "true" : "false", sample->offset,
                          sample_prefix (sample), have, id);
}

static void
sample_update (Sample *sample)
{
  GString *s = g_string_new ("{\"@type\":\"updateFile\",\"file\":");

  sample_file_json (s, sample);
  g_string_append_c (s, '}');
  push (s);
}

/* the next piece the download wants: from its offset to the end, then from the start; -1 when all are here */
static int
sample_next_piece (Sample *sample)
{
  int from = sample->offset / PIECE;

  for (int k = 0; k < sample->n_pieces; k++)
    {
      int i = (from + k) % sample->n_pieces;

      if (!sample->have[i])
        return i;
    }
  return -1;
}

/* pieces copied into the part file, at their places; TRUE while there are more */
static gboolean
sample_copy (Sample *sample, gint64 budget)
{
  g_autofree char *from = g_build_filename (fake.media_dir, sample->name, NULL);
  g_autofree char *to = sample_path (sample, TRUE);
  FILE *in = fopen (from, "rb"), *out;
  int piece;

  g_mkdir_with_parents (fake.files_dir, 0700);
  out = fopen (to, g_file_test (to, G_FILE_TEST_EXISTS) ? "r+b" : "w+b");
  if (!in || !out)
    {
      if (in)
        fclose (in);
      if (out)
        fclose (out);
      return FALSE;
    }
  do
    {
      char buffer[PIECE];
      size_t n;

      piece = sample_next_piece (sample);
      if (piece < 0)
        break;
      fseek (in, (long) piece * PIECE, SEEK_SET);
      n = fread (buffer, 1, PIECE, in);
      fseek (out, (long) piece * PIECE, SEEK_SET);
      fwrite (buffer, 1, n, out);
      sample->have[piece] = TRUE;
      budget -= PIECE;
    }
  while (budget > 0);
  fclose (in);
  fclose (out);
  if (sample_next_piece (sample) >= 0)
    return TRUE;
  /* all here: under its own name, as TDLib moves a finished file */
  {
    g_autofree char *whole = sample_path (sample, FALSE);

    g_rename (to, whole);
  }
  sample->complete = TRUE;
  sample->active = FALSE;
  sample->offset = 0;
  return FALSE;
}

static void listed_done (Sample *sample);

static gboolean
sample_tick (gpointer data)
{
  Sample *sample = data;
  gboolean more;

  g_mutex_lock (&fake.lock);
  /* a piece once the rate has allowed its bytes: rates below a piece a tick (1.6 MB/s) are kept too */
  sample->credit += MAX (fake.rate / 25, 1);
  if (sample->active && sample->credit >= PIECE)
    {
      gint64 pieces = sample->credit / PIECE;

      sample->credit -= pieces * PIECE;
      more = sample_copy (sample, pieces * PIECE);
      sample_update (sample);
      if (sample->complete)
        listed_done (sample);
    }
  else
    more = sample->active;
  if (!more)
    {
      sample->active = FALSE;
      sample->timer = NULL;
    }
  g_mutex_unlock (&fake.lock);
  return more ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

/* downloadFile of a sample: from `offset` on (TDLib's download_offset); at once without VIBEGRAM_FAKE_RATE */
static void
sample_download (gint64 extra, Sample *sample, gint64 offset)
{
  GString *s;

  if (sample->complete)
    {
      g_autofree char *whole = sample_path (sample, FALSE);

      /* deleted behind TDLib's back: TDLib finds its file gone and downloads it again */
      if (!g_file_test (whole, G_FILE_TEST_EXISTS))
        {
          memset (sample->have, 0, sample->n_pieces);
          sample->complete = FALSE;
          sample->offset = 0;
        }
    }
  if (!sample->complete)
    {
      sample->offset = CLAMP (offset, 0, MAX (sample->size - 1, 0));
      sample->active = TRUE;
      if (fake.rate <= 0)
        {
          sample_copy (sample, G_MAXINT64);
          listed_done (sample);
        }
      else if (!sample->timer)
        {
          sample->timer = g_timeout_source_new (40);
          g_source_set_callback (sample->timer, sample_tick, sample, NULL);
          g_source_attach (sample->timer, fake.context);
          g_source_unref (sample->timer);
        }
    }
  sample_update (sample);
  if (extra)
    {
      s = g_string_new (NULL);
      sample_file_json (s, sample);
      answer (extra, s->str);
      g_string_free (s, TRUE);
    }
}

static void
sample_cancel (Sample *sample)
{
  if (sample->timer)
    {
      g_source_destroy (sample->timer);
      sample->timer = NULL;
    }
  if (sample->active)
    {
      sample->active = FALSE;
      sample_update (sample);
    }
}

/* a sample deleted (deleteFile, optimizeStorage): downloaded again when asked */
static void
sample_delete (Sample *sample)
{
  g_autofree char *part = sample_path (sample, TRUE), *whole = sample_path (sample, FALSE);

  sample_cancel (sample);
  g_unlink (part);
  g_unlink (whole);
  memset (sample->have, 0, sample->n_pieces);
  sample->complete = FALSE;
  sample->offset = 0;
  sample_update (sample);
}

static Sample *
sample_of_file (int id)
{
  int index = id & 0xFFFFFF;

  return id >> 24 == F_SAMPLE && index < fake.n_samples ? fake.samples[index] : NULL;
}

static void caption_json (GString *s, const char *text);

/* the media chat's message content */
static void
sample_content_json (GString *s, Sample *sample, guint32 h, int k)
{
  switch (sample->kind)
    {
    case M_PHOTO:
      g_string_append (s, "{\"@type\":\"messagePhoto\",\"photo\":{\"@type\":\"photo\",\"has_stickers\":false,"
                          "\"sizes\":[{\"@type\":\"photoSize\",\"type\":\"m\",\"photo\":");
      file_json (s, F_THUMB, h & 0xFFFFFF, 12000);
      g_string_append_printf (s, ",\"width\":320,\"height\":%d,\"progressive_sizes\":[]},"
                                 "{\"@type\":\"photoSize\",\"type\":\"y\",\"photo\":",
                              sample->height * 320 / MAX (sample->width, 1));
      sample_file_json (s, sample);
      g_string_append_printf (s, ",\"width\":%d,\"height\":%d,\"progressive_sizes\":[]}]},\"caption\":",
                              sample->width, sample->height);
      caption_json (s, sample->name);
      g_string_append (s, ",\"show_caption_above_media\":false,\"has_spoiler\":false,\"is_secret\":false}");
      break;
    case M_VIDEO:
    case M_ANIMATION:
      {
        const char *key = sample->kind == M_VIDEO ? "video" : "animation";

        g_string_append_printf (s, "{\"@type\":\"message%s\",\"%s\":{\"@type\":\"%s\",\"duration\":%d,"
                                "\"width\":%d,\"height\":%d,\"file_name\":", sample->kind == M_VIDEO ? "Video"
                                : "Animation", key, key, sample->duration, sample->width, sample->height);
        esc (s, sample->name);
        g_string_append (s, ",\"mime_type\":");
        esc (s, sample->mime);
        if (sample->kind == M_VIDEO)
          g_string_append_printf (s, ",\"has_stickers\":false,\"supports_streaming\":%s",
                                  sample->streaming ? "true" : "false");
        g_string_append_printf (s, ",\"thumbnail\":{\"@type\":\"thumbnail\",\"format\":{\"@type\":"
                                "\"thumbnailFormatJpeg\"},\"width\":320,\"height\":%d,\"file\":",
                                sample->height * 320 / MAX (sample->width, 1));
        file_json (s, F_THUMB, (h >> 3) & 0xFFFFFF, 9000);
        g_string_append_printf (s, "},\"%s\":", key);
        sample_file_json (s, sample);
        g_string_append (s, "},\"caption\":");
        caption_json (s, sample->name);
        g_string_append (s, ",\"show_caption_above_media\":false,\"has_spoiler\":false,\"is_secret\":false}");
      }
      break;
    case M_VIDEO_NOTE:
      g_string_append_printf (s, "{\"@type\":\"messageVideoNote\",\"video_note\":{\"@type\":\"videoNote\","
                              "\"duration\":%d,\"waveform\":\"\",\"length\":%d,\"thumbnail\":{\"@type\":"
                              "\"thumbnail\",\"format\":{\"@type\":\"thumbnailFormatJpeg\"},\"width\":240,"
                              "\"height\":240,\"file\":", sample->duration, sample->width);
      file_json (s, F_THUMB, (h >> 3) & 0xFFFFFF, 9000);
      g_string_append (s, "},\"video\":");
      sample_file_json (s, sample);
      g_string_append (s, "},\"is_viewed\":false,\"is_secret\":false}");
      break;
    case M_VOICE:
      {
        guint8 wave[63];
        g_autofree char *b64 = NULL;

        for (guint j = 0; j < sizeof wave; j++)
          wave[j] = hash (h, 100 + j);
        b64 = g_base64_encode (wave, sizeof wave);
        g_string_append_printf (s, "{\"@type\":\"messageVoiceNote\",\"voice_note\":{\"@type\":\"voiceNote\","
                                "\"duration\":%d,\"waveform\":\"%s\",\"mime_type\":\"audio/ogg\",\"voice\":",
                                sample->duration, b64);
        sample_file_json (s, sample);
        g_string_append (s, "},\"caption\":{\"@type\":\"formattedText\",\"text\":\"\",\"entities\":[]},"
                            "\"is_listened\":false}");
      }
      break;
    case M_AUDIO:
      g_string_append_printf (s, "{\"@type\":\"messageAudio\",\"audio\":{\"@type\":\"audio\",\"duration\":%d,"
                              "\"title\":\"Test tone\",\"performer\":\"VibeGram\",\"file_name\":",
                              sample->duration);
      esc (s, sample->name);
      g_string_append (s, ",\"mime_type\":");
      esc (s, sample->mime);
      g_string_append (s, ",\"album_cover_thumbnail\":null,\"external_album_covers\":[],\"audio\":");
      sample_file_json (s, sample);
      g_string_append (s, "},\"caption\":{\"@type\":\"formattedText\",\"text\":\"\",\"entities\":[]}}");
      break;
    case M_DOCUMENT:
      g_string_append (s, "{\"@type\":\"messageDocument\",\"document\":{\"@type\":\"document\",\"file_name\":");
      esc (s, sample->file_name);
      g_string_append (s, ",\"mime_type\":");
      esc (s, sample->mime);
      g_string_append (s, ",\"document\":");
      sample_file_json (s, sample);
      g_string_append (s, "},\"caption\":{\"@type\":\"formattedText\",\"text\":\"\",\"entities\":[]}}");
      break;
    default:
      g_string_append (s, "{\"@type\":\"messageText\",\"text\":");
      caption_json (s, sample->name);
      g_string_append (s, "}");
    }
}

/* with VIBEGRAM_FAKE_EMOJI, the 4th chat's newest messages, oldest first: what TDLib sends for emoji. A text of one
 * emoji Telegram has no animation for, of three, of an emoji with words; animated emoji (messageAnimatedEmoji)
 * whose sticker downloads, whose sticker never comes, and with none; a dice thrown; a game */
#define EMOJI_CHAT    3
#define EMOJI_STALLED 2
static const char *const emoji_messages[] = {
  "{\"@type\":\"messageText\",\"text\":{\"@type\":\"formattedText\",\"text\":\"\U0001F9FF\",\"entities\":[]}}",
  "{\"@type\":\"messageText\",\"text\":{\"@type\":\"formattedText\",\"text\":\"\U0001F600\U0001F603\U0001F604\","
  "\"entities\":[]}}",
  "{\"@type\":\"messageText\",\"text\":{\"@type\":\"formattedText\",\"text\":\"See you soon \U0001F44B\","
  "\"entities\":[]}}",
  "@1\u2764\uFE0F",
  "@2\U0001F525",
  "@0\U0001F642",
  "{\"@type\":\"messageDice\",\"initial_state\":null,\"final_state\":null,\"emoji\":\"\U0001F3B2\",\"value\":4,"
  "\"success_animation_frame_number\":0}",
  "{\"@type\":\"messageGame\",\"via_bot_user_id\":0,\"game\":{\"@type\":\"game\",\"id\":\"5\",\"short_name\":"
  "\"blocks\",\"title\":\"Falling Blocks\",\"text\":{\"@type\":\"formattedText\",\"text\":\"\",\"entities\":[]},"
  "\"description\":\"Stack the blocks before they reach the top.\",\"photo\":{\"@type\":\"photo\",\"has_stickers\":"
  "false,\"minithumbnail\":null,\"sizes\":[]},\"animation\":null}}",
};

/* the content of emoji message `i`: "@N" and an emoji is an animated emoji, its sticker the file N (1 downloads,
 * EMOJI_STALLED never does, 0: no sticker) */
static void
emoji_content_json (GString *s, guint i)
{
  const char *m = emoji_messages[i];
  int sticker;

  if (*m != '@')
    {
      g_string_append (s, m);
      return;
    }
  sticker = m[1] - '0';
  g_string_append (s, "{\"@type\":\"messageAnimatedEmoji\",\"animated_emoji\":{\"@type\":\"animatedEmoji\","
                      "\"sticker\":");
  if (sticker)
    {
      g_string_append (s, "{\"@type\":\"sticker\",\"id\":\"77\",\"set_id\":\"0\",\"width\":512,\"height\":512,"
                          "\"emoji\":");
      esc (s, m + 2);
      g_string_append (s, ",\"format\":{\"@type\":\"stickerFormatTgs\"},\"full_type\":{\"@type\":"
                          "\"stickerFullTypeRegular\"},\"thumbnail\":null,\"sticker\":");
      file_json (s, F_EMOJI, sticker, 9000);
      g_string_append_c (s, '}');
    }
  else
    g_string_append (s, "null");
  g_string_append (s, ",\"sticker_width\":512,\"sticker_height\":512,\"fitzpatrick_type\":0,\"sound\":null,"
                      "\"is_regular_emoji\":false},\"emoji\":");
  esc (s, m + 2);
  g_string_append_c (s, '}');
}

static gboolean
is_emoji_message (Chat *c, int k, guint *i)
{
  int first = c->count - (int) G_N_ELEMENTS (emoji_messages);

  if (!g_getenv ("VIBEGRAM_FAKE_EMOJI") || chat_index (c) != EMOJI_CHAT || k < first || k >= c->count)
    return FALSE;
  *i = k - first;
  return TRUE;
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
  guint emoji_index;
  gboolean emoji_message = is_emoji_message (c, k, &emoji_index);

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
  if (k > 3 && hash (h, 3) % 100 < 14 && c->kind != C_CHANNEL && !emoji_message)
    g_string_append_printf (s, ",\"reply_to\":{\"@type\":\"messageReplyToMessage\",\"chat_id\":%" G_GINT64_FORMAT
                            ",\"message_id\":%" G_GINT64_FORMAT "}", c->id,
                            (gint64) (k - 1 - (int) (hash (h, 4) % 3) + 1) << MSG_SHIFT);
  if (hash (h, 9) % 100 < 5 && !emoji_message)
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
  if (is_media_chat (c) && k < fake.n_samples && fake.samples[k]->album)
    g_string_append_printf (s, ",\"media_album_id\":\"%" G_GINT64_FORMAT "\"", fake.samples[k]->album);
  g_string_append (s, ",\"content\":");
  if (emoji_message)
    emoji_content_json (s, emoji_index);
  else if (is_media_chat (c) && k < fake.n_samples && !edited)
    sample_content_json (s, fake.samples[k], h, k);
  else if (edited)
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
/* all of a chat's message ids, newest first: the sent ones (after the generated), then the generated */
static GArray *
chat_ids (Chat *c)
{
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));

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
  return ids;
}

/* the message `id` of `c` (one of chat_ids') */
static void
message_at (GString *s, Chat *c, gint64 id)
{
  int k = (id >> MSG_SHIFT) - 1;

  if (k >= c->count)
    g_string_append (s, c->sent->pdata[k - c->count]);
  else
    message_json (s, c, k, message_date (c, k));
}

static int
history (GString *s, Chat *c, gint64 from, int offset, int limit)
{
  GArray *ids = chat_ids (c);
  int start = 0, n = 0;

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
      if (n)
        g_string_append_c (s, ',');
      message_at (s, c, g_array_index (ids, gint64, j));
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

/* ---- the chat folders ---- */

/* a folder: the two made up at first (People: the first 200 chats' private ones; Channels) by their own rule until
 * edited, the others (createChatFolder, editChatFolder) by their chatFolder's, as TDLib reckons them */
typedef struct {
  int       id;
  char     *name;
  gboolean  rules;              /* in it by the rules below, not the made-up ones' */
  gboolean  contacts, non_contacts, groups, channels, bots, ex_muted, ex_read, ex_archived;
  GArray   *pinned, *included, *excluded;   /* gint64 */
  int       color;
} Folder;

static void
folder_free (gpointer data)
{
  Folder *f = data;

  g_free (f->name);
  g_array_unref (f->pinned);
  g_array_unref (f->included);
  g_array_unref (f->excluded);
  g_free (f);
}

static Folder *
folder_new (int id, const char *name)
{
  Folder *f = g_new0 (Folder, 1);

  f->id = id;
  f->name = g_strdup (name);
  f->color = -1;
  f->pinned = g_array_new (FALSE, FALSE, sizeof (gint64));
  f->included = g_array_new (FALSE, FALSE, sizeof (gint64));
  f->excluded = g_array_new (FALSE, FALSE, sizeof (gint64));
  return f;
}

/* People and Channels, as the account has them at first */
static void
folders_init (void)
{
  Folder *f;

  fake.folders = g_ptr_array_new_with_free_func (folder_free);
  fake.next_folder = 3;
  f = folder_new (1, "People");
  f->contacts = f->non_contacts = f->ex_archived = TRUE;
  g_ptr_array_add (fake.folders, f);
  f = folder_new (2, "Channels");
  f->channels = f->ex_archived = TRUE;
  g_ptr_array_add (fake.folders, f);
}

static Folder *
folder_by_id (int id)
{
  for (guint i = 0; fake.folders && i < fake.folders->len; i++)
    if (((Folder *) fake.folders->pdata[i])->id == id)
      return fake.folders->pdata[i];
  return NULL;
}

static gboolean
has_id (GArray *ids, gint64 id)
{
  for (guint i = 0; i < ids->len; i++)
    if (g_array_index (ids, gint64, i) == id)
      return TRUE;
  return FALSE;
}

static gboolean is_contact (int i);

/* the chat in the folder: People's and Channels' made-up rule, or TDLib's: the pinned and the included always, the
 * excluded never, else by its type, unless muted, read or archived where the folder leaves those out */
static gboolean
in_folder (Chat *c, int folder)
{
  Folder *f = folder_by_id (folder);
  gboolean type;

  if (!f)
    return FALSE;
  if (!f->rules)
    return folder == 1 ? c->kind == C_PRIVATE && chat_index (c) < 200 && !c->archived
                       : c->kind == C_CHANNEL && !c->archived;
  if (has_id (f->pinned, c->id) || has_id (f->included, c->id))
    return TRUE;
  if (has_id (f->excluded, c->id))
    return FALSE;
  if ((f->ex_archived && c->archived) || (f->ex_muted && c->muted) || (f->ex_read && c->unread <= 0))
    return FALSE;
  switch (c->kind)
    {
    case C_PRIVATE: type = is_contact (chat_index (c)) ? f->contacts : f->non_contacts; break;
    case C_CHANNEL: type = f->channels; break;
    default:        type = f->groups; break;
    }
  return type;
}

static void
ids_json (GString *s, GArray *ids)
{
  g_string_append_c (s, '[');
  for (guint i = 0; i < ids->len; i++)
    g_string_append_printf (s, "%s%" G_GINT64_FORMAT, i ? "," : "", g_array_index (ids, gint64, i));
  g_string_append_c (s, ']');
}

static void
folder_name_json (GString *s, const char *name)
{
  g_string_append (s, "{\"@type\":\"chatFolderName\",\"text\":{\"@type\":\"formattedText\",\"text\":");
  esc (s, name);
  g_string_append (s, ",\"entities\":[]},\"animate_custom_emoji\":true}");
}

/* getChatFolder's chatFolder */
static void
folder_json (GString *s, Folder *f)
{
  g_string_append (s, "{\"@type\":\"chatFolder\",\"name\":");
  folder_name_json (s, f->name);
  g_string_append_printf (s, ",\"color_id\":%d,\"is_shareable\":false,\"pinned_chat_ids\":", f->color);
  ids_json (s, f->pinned);
  g_string_append (s, ",\"included_chat_ids\":");
  ids_json (s, f->included);
  g_string_append (s, ",\"excluded_chat_ids\":");
  ids_json (s, f->excluded);
  g_string_append_printf (s, ",\"exclude_muted\":%s,\"exclude_read\":%s,\"exclude_archived\":%s,"
                          "\"include_contacts\":%s,\"include_non_contacts\":%s,\"include_bots\":%s,"
                          "\"include_groups\":%s,\"include_channels\":%s}",
                          f->ex_muted ? "true" : "false", f->ex_read ? "true" : "false",
                          f->ex_archived ? "true" : "false", f->contacts ? "true" : "false",
                          f->non_contacts ? "true" : "false", f->bots ? "true" : "false",
                          f->groups ? "true" : "false", f->channels ? "true" : "false");
}

static void
folder_info_json (GString *s, Folder *f)
{
  g_string_append_printf (s, "{\"@type\":\"chatFolderInfo\",\"id\":%d,\"name\":", f->id);
  folder_name_json (s, f->name);
  g_string_append_printf (s, ",\"color_id\":%d,\"is_shareable\":false,\"has_my_invite_links\":false}", f->color);
}

static void
folders_update (void)
{
  GString *s = g_string_new ("{\"@type\":\"updateChatFolders\",\"chat_folders\":[");

  for (guint i = 0; i < fake.folders->len; i++)
    {
      if (i)
        g_string_append_c (s, ',');
      folder_info_json (s, fake.folders->pdata[i]);
    }
  g_string_append (s, "],\"main_chat_list_position\":0,\"are_tags_enabled\":false}");
  push (s);
}

/* updateUnreadMessageCount and updateUnreadChatCount for the main list, the archive and the two folders, as TDLib
 * keeps them over all the chats (loaded or not) */
static void
unread_counts (void)
{
  for (int k = 0; k < 2 + (int) fake.folders->len; k++)
    {
      int messages = 0, unmuted_messages = 0, chats = 0, unmuted_chats = 0, total = 0;
      int folder = k >= 2 ? ((Folder *) fake.folders->pdata[k - 2])->id : 0;
      g_autofree char *list = k == 0 ? g_strdup ("{\"@type\":\"chatListMain\"}")
                            : k == 1 ? g_strdup ("{\"@type\":\"chatListArchive\"}")
                            : g_strdup_printf ("{\"@type\":\"chatListFolder\",\"chat_folder_id\":%d}", folder);
      GString *s;

      for (int i = 0; i < fake.n_chats; i++)
        {
          Chat *c = &fake.chats[i];
          gboolean in = k == 0 ? !c->archived && !c->left : k == 1 ? c->archived && !c->left
                                                                   : !c->left && in_folder (c, folder);

          if (!in)
            continue;
          total++;
          if (c->unread <= 0)
            continue;
          messages += c->unread;
          chats++;
          if (!c->muted)
            {
              unmuted_messages += c->unread;
              unmuted_chats++;
            }
        }
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateUnreadMessageCount\",\"chat_list\":%s,\"unread_count\":%d,"
                              "\"unread_unmuted_count\":%d}", list, messages, unmuted_messages);
      push (s);
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateUnreadChatCount\",\"chat_list\":%s,\"total_count\":%d,"
                              "\"unread_count\":%d,\"unread_unmuted_count\":%d,\"marked_as_unread_count\":0,"
                              "\"marked_as_unread_unmuted_count\":0}", list, total, chats, unmuted_chats);
      push (s);
    }
}

static void
positions_json (GString *s, Chat *c)
{
  gint64 order = c->left ? 0 : chat_order (c);

  g_string_append_printf (s, "[{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"%s\"},\"order\":\"%" G_GINT64_FORMAT
                          "\",\"is_pinned\":%s}", c->archived ? "chatListArchive" : "chatListMain", order,
                          c->pinned ? "true" : "false");
  for (guint k = 0; k < fake.folders->len; k++)
    {
      Folder *f = fake.folders->pdata[k];

      if (in_folder (c, f->id))
        g_string_append_printf (s, ",{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"chatListFolder\","
                                "\"chat_folder_id\":%d},\"order\":\"%" G_GINT64_FORMAT "\",\"is_pinned\":%s}",
                                f->id, order, has_id (f->pinned, c->id) ? "true" : "false");
    }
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

/* a public group's or channel's username: the channels and every other supergroup */
static char *
group_username (Chat *c)
{
  int i = chat_index (c);

  if (c->made)
    return NULL;
  if (c->kind == C_CHANNEL || (c->kind == C_SUPERGROUP && i % 20 == 6))
    return g_strdup_printf ("%s_%d", c->kind == C_CHANNEL ? "news" : "group", i);
  return NULL;
}

static guint
member_count (Chat *c)
{
  int i = chat_index (c);

  if (c->made)
    return c->members;
  return c->kind == C_GROUP ? 3 + hash (i, 3) % 40 : 12 + hash (i, 3) % 20000;
}

/* the supergroup or the basic group of a chat, as getSupergroup and getBasicGroup give it */
static void
group_json (GString *s, Chat *c)
{
  int i = chat_index (c);
  g_autofree char *username = group_username (c);
  const char *status = c->left ? "{\"@type\":\"chatMemberStatusLeft\"}"
                     : c->made ? "{\"@type\":\"chatMemberStatusCreator\",\"custom_title\":\"\",\"is_anonymous\":false,"
                                 "\"is_member\":true}"
                               : "{\"@type\":\"chatMemberStatusMember\",\"member_since_date\":0}";

  if (c->kind == C_GROUP)
    {
      g_string_append_printf (s, "{\"@type\":\"basicGroup\",\"id\":%d,\"member_count\":%u,\"status\":%s,"
                              "\"is_active\":true,\"upgraded_to_supergroup_id\":0}", 400 + i, member_count (c),
                              status);
      return;
    }
  g_string_append_printf (s, "{\"@type\":\"supergroup\",\"id\":%d,", 500 + i);
  if (username)
    g_string_append_printf (s, "\"usernames\":{\"@type\":\"usernames\",\"active_usernames\":[\"%s\"],"
                            "\"disabled_usernames\":[],\"editable_username\":\"%s\"},", username, username);
  g_string_append_printf (s, "\"member_count\":%u,\"is_channel\":%s,\"status\":%s}", member_count (c),
                          c->kind == C_CHANNEL ? "true" : "false", status);
}

static void
group_update (Chat *c)
{
  GString *s = g_string_new (NULL);

  g_string_append_printf (s, "{\"@type\":\"%s\",\"%s\":", c->kind == C_GROUP ? "updateBasicGroup"
                          : "updateSupergroup", c->kind == C_GROUP ? "basic_group" : "supergroup");
  group_json (s, c);
  g_string_append_c (s, '}');
  push (s);
}

static void
new_chat (Chat *c)
{
  GString *s;
  int i = chat_index (c);

  if (c->kind == C_PRIVATE && c->first)
    update_user (c->id, c->first, c->last, FALSE, 2);
  else if (c->kind == C_PRIVATE)
    update_user (c->id, first_names[i % G_N_ELEMENTS (first_names)],
                 last_names[(i / 3) % G_N_ELEMENTS (last_names)], c->has_photo, i % 3);
  else
    group_update (c);
  c->given = TRUE;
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

static void downloads_resume (void);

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
  folders_update ();
  unread_counts ();
  set_auth ("authorizationStateReady", NULL);
  push (g_string_new ("{\"@type\":\"updateConnectionState\",\"state\":{\"@type\":\"connectionStateReady\"}}"));
  fake.ready_sent = TRUE;
  downloads_resume ();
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

static void upload_download (gint64 extra, int id);

static void
download (gint64 extra, int id, gint64 offset)
{
  int kind = id >> 24;
  guint32 seed = id & 0xFFFFFF;
  g_autofree char *path = g_strdup_printf ("%s/fake-%d-%u.%s", fake.files_dir, kind, seed,
                                           kind == F_STICKER ? "webp" : kind == F_VOICE ? "wav"
                                           : kind == F_DOCUMENT ? "txt" : kind == F_EMOJI ? "tgs" : "png");
  GString *s;

  if (sample_of_file (id))
    {
      sample_download (extra, sample_of_file (id), offset);
      return;
    }
  if (kind == F_UPLOAD)
    {
      /* a file sent from here: it is here already */
      upload_download (extra, id);
      return;
    }
  if (kind == F_EMOJI && seed == EMOJI_STALLED)
    {
      /* a sticker that downloads for ever: its file as it is, not there yet */
      if (extra)
        {
          s = g_string_new (NULL);
          file_json (s, kind, seed, 9000);
          answer (extra, s->str);
          g_string_free (s, TRUE);
        }
      return;
    }
  g_mkdir_with_parents (fake.files_dir, 0700);
  if (!g_file_test (path, G_FILE_TEST_EXISTS))
    switch (kind)
      {
      case F_EMOJI:
        {
          g_autofree char *tgs = NULL;
          gsize len;

          if (g_getenv ("VIBEGRAM_FAKE_EMOJI") && g_file_get_contents (g_getenv ("VIBEGRAM_FAKE_EMOJI"), &tgs, &len,
                                                                     NULL))
            g_file_set_contents (path, tgs, len, NULL);
        }
        break;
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
  unread_counts ();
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

/* ---- the chat folders' requests ---- */

static void
read_ids (GArray *ids, JsonObject *o, const char *name)
{
  JsonArray *a = o && json_object_has_member (o, name) ? json_object_get_array_member (o, name) : NULL;

  g_array_set_size (ids, 0);
  for (guint i = 0; a && i < json_array_get_length (a); i++)
    {
      gint64 id = json_node_get_int (json_array_get_element (a, i));

      g_array_append_val (ids, id);
    }
}

/* a chatFolder of a request into `f`; FALSE (and `f` as it was) when TDLib would refuse it */
static gboolean
read_folder (Folder *f, JsonObject *o, const char **why)
{
  JsonObject *name = member (member (o, "name"), "text");
  const char *text = str (name, "text");
  g_autoptr (GArray) included = g_array_new (FALSE, FALSE, sizeof (gint64));
  g_autoptr (GArray) pinned = g_array_new (FALSE, FALSE, sizeof (gint64));
  gboolean types[5];
  static const char *const type_names[] = { "include_contacts", "include_non_contacts", "include_groups",
                                            "include_channels", "include_bots" };
  gboolean any = FALSE;

  read_ids (included, o, "included_chat_ids");
  read_ids (pinned, o, "pinned_chat_ids");
  for (int k = 0; k < 5; k++)
    any |= types[k] = json_object_get_boolean_member_with_default (o, type_names[k], FALSE);
  if (!*text || g_utf8_strlen (text, -1) > 12)
    {
      *why = "Invalid folder name";
      return FALSE;
    }
  if (!any && !included->len && !pinned->len)
    {
      *why = "Folder must contain at least 1 chat";
      return FALSE;
    }
  g_free (f->name);
  f->name = g_strdup (text);
  f->rules = TRUE;
  f->contacts = types[0], f->non_contacts = types[1], f->groups = types[2], f->channels = types[3];
  f->bots = types[4];
  f->ex_muted = json_object_get_boolean_member_with_default (o, "exclude_muted", FALSE);
  f->ex_read = json_object_get_boolean_member_with_default (o, "exclude_read", FALSE);
  f->ex_archived = json_object_get_boolean_member_with_default (o, "exclude_archived", FALSE);
  f->color = (int) json_object_get_int_member_with_default (o, "color_id", -1);
  g_array_set_size (f->included, 0);
  g_array_append_vals (f->included, included->data, included->len);
  g_array_set_size (f->pinned, 0);
  g_array_append_vals (f->pinned, pinned->data, pinned->len);
  read_ids (f->excluded, o, "excluded_chat_ids");
  return TRUE;
}

/* which of the chats the app has are in folder `id`, a bit each */
static guint8 *
folder_members (int id)
{
  guint8 *in = g_new0 (guint8, fake.n_chats);

  for (int i = 0; i < fake.n_chats; i++)
    in[i] = fake.chats[i].given && !fake.chats[i].left && in_folder (&fake.chats[i], id);
  return in;
}

/* the chats that came into folder `id` or left it, as TDLib tells them (updateChatPosition, order 0 when out) */
static void
folder_moves (int id, const guint8 *was)
{
  g_autofree guint8 *now = folder_members (id);
  Folder *f = folder_by_id (id);

  for (int i = 0; i < fake.n_chats; i++)
    if (now[i] != (was ? was[i] : 0))
      {
        Chat *c = &fake.chats[i];
        GString *s = g_string_new (NULL);

        g_string_append_printf (s, "{\"@type\":\"updateChatPosition\",\"chat_id\":%" G_GINT64_FORMAT ",\"position\":"
                                "{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"chatListFolder\","
                                "\"chat_folder_id\":%d},\"order\":\"%" G_GINT64_FORMAT "\",\"is_pinned\":%s}}",
                                c->id, id, now[i] ? chat_order (c) : 0,
                                now[i] && f && has_id (f->pinned, c->id) ? "true" : "false");
        push (s);
      }
}

static void
get_chat_folder (gint64 extra, JsonObject *req)
{
  Folder *f = folder_by_id ((int) json_object_get_int_member_with_default (req, "chat_folder_id", 0));
  GString *s;

  if (!f)
    {
      error (extra, 400, "Chat folder not found");
      return;
    }
  s = g_string_new (NULL);
  folder_json (s, f);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

/* createChatFolder and editChatFolder: the folder kept, the folders told, its chats moved, its info answered */
static void
save_chat_folder (gint64 extra, JsonObject *req, gboolean create)
{
  Folder *f = create ? folder_new (fake.next_folder, "")
                     : folder_by_id ((int) json_object_get_int_member_with_default (req, "chat_folder_id", 0));
  g_autofree guint8 *was = NULL;
  const char *why = NULL;
  GString *s;

  if (!f)
    {
      error (extra, 400, "Chat folder not found");
      return;
    }
  if (create && fake.folders->len >= 10)
    {
      folder_free (f);
      error (extra, 400, "CHAT_FOLDERS_TOO_MUCH");
      return;
    }
  was = create ? NULL : folder_members (f->id);
  if (!read_folder (f, member (req, "folder"), &why))
    {
      if (create)
        folder_free (f);
      error (extra, 400, why);
      return;
    }
  if (create)
    {
      fake.next_folder++;
      g_ptr_array_add (fake.folders, f);
    }
  folders_update ();
  folder_moves (f->id, was);
  unread_counts ();
  s = g_string_new (NULL);
  folder_info_json (s, f);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
delete_chat_folder (gint64 extra, JsonObject *req)
{
  Folder *f = folder_by_id ((int) json_object_get_int_member_with_default (req, "chat_folder_id", 0));
  g_autofree guint8 *was = NULL;
  int id;

  if (!f)
    {
      error (extra, 400, "Chat folder not found");
      return;
    }
  id = f->id;
  was = folder_members (id);
  g_ptr_array_remove (fake.folders, f);
  folders_update ();
  folder_moves (id, was);
  ok (extra);
}

/* getRecommendedChatFolders: the server's two suggestions, but those the account has by name */
static void
recommended_chat_folders (gint64 extra)
{
  static const struct { const char *name, *description; gboolean all, ex_read; } suggested[] = {
    { "Unread", "New messages from all chats.", TRUE, TRUE },
    { "Personal", "Only messages from personal chats.", FALSE, FALSE },
  };
  GString *s = g_string_new ("{\"@type\":\"recommendedChatFolders\",\"chat_folders\":[");
  int n = 0;

  for (guint k = 0; k < G_N_ELEMENTS (suggested); k++)
    {
      Folder *f = folder_new (0, suggested[k].name);
      gboolean have = FALSE;

      for (guint i = 0; i < fake.folders->len; i++)
        have |= g_str_equal (((Folder *) fake.folders->pdata[i])->name, suggested[k].name);
      f->contacts = f->non_contacts = TRUE;
      f->groups = f->channels = f->bots = suggested[k].all;
      f->ex_read = suggested[k].ex_read;
      f->ex_archived = !suggested[k].all;
      if (!have)
        {
          g_string_append (s, n++ ? ",{\"@type\":\"recommendedChatFolder\",\"folder\":"
                                  : "{\"@type\":\"recommendedChatFolder\",\"folder\":");
          folder_json (s, f);
          g_string_append (s, ",\"description\":");
          esc (s, suggested[k].description);
          g_string_append_c (s, '}');
        }
      folder_free (f);
    }
  g_string_append (s, "]}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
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
        if (in_folder (&fake.chats[i], folder) && !fake.chats[i].given && !fake.chats[i].made)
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

      /* the account's own chats were given when they were made */
      if (c->made)
        continue;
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

/* ---- files sent: uploaded at VIBEGRAM_FAKE_RATE ---- */

typedef struct {
  Chat    *chat;
  int      file_id, thumb_id;
  char    *path, *thumb, *name, *mime, *type;    /* type: photo, video, audio, document, voice_note, video_note */
  char    *waveform;            /* a voice note's, base64 */
  gint64   size, thumb_size, uploaded;
  int      width, height, duration, thumb_width, thumb_height;
  gboolean streaming, fail, failed, up, done, gone;   /* up: all of it uploaded, its album's others not yet */
  char    *title, *performer, *caption;
  gint64   reply_to, album, date;
  gint64   id;                  /* the message's: temporary while it is sent, then its own */
  GSource *timer;
} Upload;

static int
upload_new_file_id (void)
{
  static int n;

  return (F_UPLOAD << 24) | ++n;
}

static gint64
next_message_id (Chat *c)
{
  return ((gint64) (c->count + 1 + c->sent->len)) << MSG_SHIFT;
}

static Upload *
upload_of_file (int id)
{
  for (guint i = 0; fake.uploads && i < fake.uploads->len; i++)
    {
      Upload *u = fake.uploads->pdata[i];

      if (u->file_id == id || (u->thumb_id && u->thumb_id == id))
        return u;
    }
  return NULL;
}

static Upload *
upload_of_message (Chat *c, gint64 id)
{
  for (guint i = 0; fake.uploads && i < fake.uploads->len; i++)
    {
      Upload *u = fake.uploads->pdata[i];

      if (u->chat == c && u->id == id && !u->done && !u->gone)
        return u;
    }
  return NULL;
}

static void
local_file_json (GString *s, int id, const char *path, gint64 size, gint64 uploaded, gboolean uploading,
                 gboolean uploaded_all)
{
  g_string_append_printf (s, "{\"@type\":\"file\",\"id\":%d,\"size\":%" G_GINT64_FORMAT ",\"expected_size\":%"
                          G_GINT64_FORMAT ",\"local\":{\"@type\":\"localFile\",\"path\":", id, size, size);
  esc (s, path);
  g_string_append_printf (s, ",\"can_be_downloaded\":true,\"can_be_deleted\":false,\"is_downloading_active\":false,"
                          "\"is_downloading_completed\":true,\"download_offset\":0,\"downloaded_prefix_size\":%"
                          G_GINT64_FORMAT ",\"downloaded_size\":%" G_GINT64_FORMAT "},\"remote\":{\"@type\":"
                          "\"remoteFile\",\"id\":\"%s%d\",\"unique_id\":\"\",\"is_uploading_active\":%s,"
                          "\"is_uploading_completed\":%s,\"uploaded_size\":%" G_GINT64_FORMAT "}}", size, size,
                          uploaded_all ? "upload" : "", uploaded_all ? id : 0, uploading ? "true" : "false",
                          uploaded_all ? "true" : "false", uploaded);
}

static void
upload_file_json (GString *s, Upload *u)
{
  local_file_json (s, u->file_id, u->path, u->size, u->uploaded, u->timer != NULL, u->up || u->done);
}

static void
upload_content_json (GString *s, Upload *u)
{
  if (g_str_equal (u->type, "photo"))
    {
      g_string_append (s, "{\"@type\":\"messagePhoto\",\"photo\":{\"@type\":\"photo\",\"has_stickers\":false,"
                          "\"sizes\":[{\"@type\":\"photoSize\",\"type\":\"i\",\"photo\":");
      upload_file_json (s, u);
      g_string_append_printf (s, ",\"width\":%d,\"height\":%d,\"progressive_sizes\":[]}]}", u->width, u->height);
    }
  else if (g_str_equal (u->type, "video"))
    {
      g_string_append_printf (s, "{\"@type\":\"messageVideo\",\"video\":{\"@type\":\"video\",\"duration\":%d,"
                              "\"width\":%d,\"height\":%d,\"file_name\":", u->duration, u->width, u->height);
      esc (s, u->name);
      g_string_append (s, ",\"mime_type\":");
      esc (s, u->mime);
      g_string_append_printf (s, ",\"has_stickers\":false,\"supports_streaming\":%s", u->streaming ? "true" : "false");
      if (u->thumb_id)
        {
          g_string_append_printf (s, ",\"thumbnail\":{\"@type\":\"thumbnail\",\"format\":{\"@type\":"
                                  "\"thumbnailFormatJpeg\"},\"width\":%d,\"height\":%d,\"file\":", u->thumb_width,
                                  u->thumb_height);
          local_file_json (s, u->thumb_id, u->thumb, u->thumb_size, u->thumb_size, FALSE, TRUE);
          g_string_append_c (s, '}');
        }
      g_string_append (s, ",\"video\":");
      upload_file_json (s, u);
      g_string_append_c (s, '}');
    }
  else if (g_str_equal (u->type, "voice_note"))
    {
      g_string_append_printf (s, "{\"@type\":\"messageVoiceNote\",\"voice_note\":{\"@type\":\"voiceNote\","
                              "\"duration\":%d,\"waveform\":", u->duration);
      esc (s, u->waveform);
      g_string_append (s, ",\"mime_type\":\"audio/ogg\",\"voice\":");
      upload_file_json (s, u);
      g_string_append (s, "},\"is_listened\":false");
    }
  else if (g_str_equal (u->type, "video_note"))
    {
      g_string_append_printf (s, "{\"@type\":\"messageVideoNote\",\"video_note\":{\"@type\":\"videoNote\","
                              "\"duration\":%d,\"waveform\":\"\",\"length\":%d,\"thumbnail\":null,\"video\":",
                              u->duration, u->width);
      upload_file_json (s, u);
      g_string_append (s, "},\"is_viewed\":false,\"is_secret\":false}");
      return;
    }
  else if (g_str_equal (u->type, "audio"))
    {
      g_string_append_printf (s, "{\"@type\":\"messageAudio\",\"audio\":{\"@type\":\"audio\",\"duration\":%d,"
                              "\"title\":", u->duration);
      esc (s, u->title);
      g_string_append (s, ",\"performer\":");
      esc (s, u->performer);
      g_string_append (s, ",\"file_name\":");
      esc (s, u->name);
      g_string_append (s, ",\"mime_type\":");
      esc (s, u->mime);
      g_string_append (s, ",\"album_cover_thumbnail\":null,\"external_album_covers\":[],\"audio\":");
      upload_file_json (s, u);
      g_string_append_c (s, '}');
    }
  else
    {
      g_string_append (s, "{\"@type\":\"messageDocument\",\"document\":{\"@type\":\"document\",\"file_name\":");
      esc (s, u->name);
      g_string_append (s, ",\"mime_type\":");
      esc (s, u->mime);
      g_string_append (s, ",\"document\":");
      upload_file_json (s, u);
      g_string_append_c (s, '}');
    }
  g_string_append (s, ",\"caption\":");
  caption_json (s, u->caption);
  if (!g_str_equal (u->type, "audio") && !g_str_equal (u->type, "document") && !g_str_equal (u->type, "voice_note"))
    g_string_append (s, ",\"show_caption_above_media\":false,\"has_spoiler\":false,\"is_secret\":false");
  g_string_append_c (s, '}');
}

/* the message, with its sending state (NULL: sent) */
static char *
upload_message_json (Upload *u, const char *state)
{
  GString *m = g_string_new (NULL);

  g_string_append_printf (m, "{\"@type\":\"message\",\"id\":%" G_GINT64_FORMAT ",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"sender_id\":{\"@type\":\"messageSenderUser\",\"user_id\":%d},\"is_outgoing\":true,"
                          "\"date\":%" G_GINT64_FORMAT ",\"edit_date\":0", u->id, u->chat->id, ME, u->date);
  if (state)
    g_string_append_printf (m, ",\"sending_state\":%s", state);
  if (u->album)
    g_string_append_printf (m, ",\"media_album_id\":\"%" G_GINT64_FORMAT "\"", u->album);
  if (u->reply_to)
    g_string_append_printf (m, ",\"reply_to\":{\"@type\":\"messageReplyToMessage\",\"chat_id\":%" G_GINT64_FORMAT
                            ",\"message_id\":%" G_GINT64_FORMAT "}", u->chat->id, u->reply_to);
  g_string_append (m, ",\"content\":");
  upload_content_json (m, u);
  g_string_append_c (m, '}');
  return g_string_free (m, FALSE);
}

#define PENDING "{\"@type\":\"messageSendingStatePending\",\"sending_id\":1}"

static void
upload_update (Upload *u)
{
  GString *s = g_string_new ("{\"@type\":\"updateFile\",\"file\":");

  upload_file_json (s, u);
  g_string_append_c (s, '}');
  push (s);
}

static void
push_update (const char *type, const char *member, const char *json, const char *rest)
{
  GString *s = g_string_new (NULL);

  g_string_append_printf (s, "{\"@type\":\"%s\",\"%s\":%s%s}", type, member, json, rest ? rest : "");
  push (s);
}

static void
upload_stop (Upload *u)
{
  if (u->timer)
    {
      g_source_destroy (u->timer);
      u->timer = NULL;
    }
}

/* up and sent: the message has its own id */
static void
upload_succeed (Upload *u)
{
  g_autofree char *rest = g_strdup_printf (",\"old_message_id\":%" G_GINT64_FORMAT, u->id);
  char *message;

  u->done = TRUE;
  upload_update (u);
  u->id = next_message_id (u->chat);
  message = upload_message_json (u, NULL);
  g_ptr_array_add (u->chat->sent, message);
  push_update ("updateMessageSendSucceeded", "message", message, rest);
  chat_changed_last (u->chat);
}

/* an album goes once all of its files are up (TDLib sends it as one), in its order */
static void
album_flush (gint64 album)
{
  for (guint i = 0; i < fake.uploads->len; i++)
    {
      Upload *u = fake.uploads->pdata[i];

      if (u->album == album && !u->gone && !u->done && !u->up)
        return;
    }
  for (guint i = 0; i < fake.uploads->len; i++)
    {
      Upload *u = fake.uploads->pdata[i];

      if (u->album == album && !u->gone && !u->done)
        upload_succeed (u);
    }
}

static gboolean
upload_tick (gpointer data)
{
  Upload *u = data;
  gboolean more = TRUE;

  g_mutex_lock (&fake.lock);
  u->uploaded = fake.rate > 0 ? MIN (u->size, u->uploaded + MAX (fake.rate / 25, 1)) : u->size;
  if (u->fail && u->uploaded >= u->size / 2)
    {
      /* half way: it fails, as a lost connection would make it, under another temporary id */
      g_autofree char *rest = g_strdup_printf (",\"old_message_id\":%" G_GINT64_FORMAT ",\"error\":{\"@type\":"
                                               "\"error\",\"code\":400,\"message\":\"Upload failed\"}", u->id);
      g_autofree char *message = NULL;

      u->timer = NULL;
      u->fail = FALSE;
      u->failed = TRUE;
      upload_update (u);
      u->id = next_message_id (u->chat) + 1 + fake.next_temp++;
      message = upload_message_json (u, "{\"@type\":\"messageSendingStateFailed\",\"error\":{\"@type\":\"error\","
                                        "\"code\":400,\"message\":\"Upload failed\"},\"can_retry\":true,"
                                        "\"need_another_sender\":false,\"need_another_reply_quote\":false,"
                                        "\"need_drop_reply\":false,\"required_paid_message_star_count\":0,"
                                        "\"retry_after\":0}");
      push_update ("updateMessageSendFailed", "message", message, rest);
      more = FALSE;
    }
  else if (u->uploaded >= u->size)
    {
      u->timer = NULL;
      u->up = TRUE;
      if (u->album)
        {
          upload_update (u);
          album_flush (u->album);
        }
      else
        upload_succeed (u);
      more = FALSE;
    }
  else
    upload_update (u);
  g_mutex_unlock (&fake.lock);
  return more ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static void
upload_start (Upload *u)
{
  u->uploaded = 0;
  u->failed = FALSE;
  u->up = FALSE;
  u->timer = g_timeout_source_new (fake.rate > 0 ? 40 : 1);
  g_source_set_callback (u->timer, upload_tick, u, NULL);
  g_source_attach (u->timer, fake.context);
  g_source_unref (u->timer);
}

static const char *
mime_of (const char *name)
{
  static const char *const table[][2] = {
    { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".png", "image/png" }, { ".webp", "image/webp" },
    { ".mp4", "video/mp4" }, { ".m4v", "video/mp4" }, { ".mov", "video/quicktime" }, { ".webm", "video/webm" },
    { ".mkv", "video/x-matroska" }, { ".mp3", "audio/mpeg" }, { ".ogg", "audio/ogg" }, { ".opus", "audio/ogg" },
    { ".m4a", "audio/mp4" }, { ".flac", "audio/flac" }, { ".wav", "audio/x-wav" }, { ".txt", "text/plain" },
    { ".pdf", "application/pdf" },
  };
  g_autofree char *lower = g_ascii_strdown (name, -1);

  for (guint i = 0; i < G_N_ELEMENTS (table); i++)
    if (g_str_has_suffix (lower, table[i][0]))
      return table[i][1];
  return "application/octet-stream";
}

static gint64
file_size (const char *path)
{
  GStatBuf st;

  return path && g_stat (path, &st) == 0 && S_ISREG (st.st_mode) ? st.st_size : -1;
}

/* TDLib's InputFile, `media`'s member `name`, as FileManager::get_input_file_id takes it: absent or null, or a local
 * file without a path, it "is not specified"; the path, or NULL and `why` */
static const char *
input_file_path (JsonObject *media, const char *name, const char **why)
{
  JsonNode *node = media && json_object_has_member (media, name) ? json_object_get_member (media, name) : NULL;
  JsonObject *file = node && JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
  JsonNode *path = file && json_object_has_member (file, "path") ? json_object_get_member (file, "path") : NULL;
  const char *type = file ? json_object_get_string_member_with_default (file, "@type", "") : NULL;

  if (!file)
    *why = "InputFile is not specified";
  else if (!type || !g_str_equal (type, "inputFileLocal"))
    *why = "Bad request";   /* inputFileId, inputFileRemote and inputFileGenerated: the app sends none */
  else if (!path || !JSON_NODE_HOLDS_VALUE (path) || json_node_get_value_type (path) != G_TYPE_STRING
           || !*json_node_get_string (path))
    *why = "InputFile is not specified";
  else
    return json_node_get_string (path);
  return NULL;
}

/* an upload of the InputMessageContent `content`, its pending message pushed (updateNewMessage) and returned; NULL
 * with `why` when TDLib would refuse it. Read as TDLib 1.8.72 reads it: the file and its details in the content's
 * input media (inputMessagePhoto.photo an inputPhoto, its photo the InputFile; the same for the video, the audio, the
 * document, the voice note and the video note), whose "@type" TDLib does not look at; the caption in the content */
static char *
upload_new (Chat *c, JsonObject *content, gint64 reply_to, gint64 album, const char **why)
{
  const char *type = str (content, "@type");
  const char *kind = g_str_equal (type, "inputMessagePhoto") ? "photo"
                     : g_str_equal (type, "inputMessageVideo") ? "video"
                     : g_str_equal (type, "inputMessageAudio") ? "audio"
                     : g_str_equal (type, "inputMessageDocument") ? "document"
                     : g_str_equal (type, "inputMessageVoiceNote") ? "voice_note"
                     : g_str_equal (type, "inputMessageVideoNote") ? "video_note" : NULL;
  JsonObject *media = kind ? member (content, kind) : NULL;
  JsonObject *thumb = member (media, "thumbnail"), *caption = member (content, "caption");
  const char *path, *thumb_path, *ignored;
  Upload *u;
  char *pending;

  *why = NULL;
  if (!kind)
    {
      *why = "Bad request";
      return NULL;
    }
  if (!(path = input_file_path (media, kind, why)))
    return NULL;
  if (file_size (path) <= 0)
    {
      *why = "Can't open the file";
      return NULL;
    }
  /* Telegram's limit, as TDLib's check before an upload */
  if (file_size (path) > 4000 * 524288LL)
    {
      *why = "File is too big";
      return NULL;
    }
  u = g_new0 (Upload, 1);
  u->chat = c;
  u->type = g_strdup (kind);
  u->path = g_strdup (path);
  u->name = g_path_get_basename (path);
  u->mime = g_strdup (mime_of (u->name));
  u->size = file_size (path);
  u->file_id = upload_new_file_id ();
  u->width = json_object_get_int_member_with_default (media, "width", 0);
  u->height = json_object_get_int_member_with_default (media, "height", 0);
  u->duration = json_object_get_int_member_with_default (media, "duration", 0);
  u->waveform = g_strdup (str (media, "waveform"));
  if (g_str_equal (kind, "video_note"))
    u->width = u->height = json_object_get_int_member_with_default (media, "length", 0);
  u->streaming = json_object_get_boolean_member_with_default (media, "supports_streaming", FALSE);
  u->title = g_strdup (str (media, "title"));
  u->performer = g_strdup (str (media, "performer"));
  u->caption = g_strdup (caption ? str (caption, "text") : "");
  u->reply_to = reply_to;
  u->album = album;
  u->fail = strstr (u->name, "fail") != NULL;
  /* a thumbnail TDLib cannot take is left out ("Ignore thumbnail file"), not the message */
  if ((thumb_path = input_file_path (thumb, "thumbnail", &ignored)) && file_size (thumb_path) > 0)
    {
      u->thumb = g_strdup (thumb_path);
      u->thumb_size = file_size (u->thumb);
      u->thumb_width = json_object_get_int_member_with_default (thumb, "width", 0);
      u->thumb_height = json_object_get_int_member_with_default (thumb, "height", 0);
      u->thumb_id = upload_new_file_id ();
    }
  fake.now = g_get_real_time () / G_USEC_PER_SEC;
  u->date = fake.now;
  u->id = next_message_id (c) + 1 + fake.next_temp++;
  if (!fake.uploads)
    fake.uploads = g_ptr_array_new ();
  g_ptr_array_add (fake.uploads, u);
  upload_start (u);
  pending = upload_message_json (u, PENDING);
  push_update ("updateNewMessage", "message", pending, NULL);
  return pending;
}

static void
send_media (gint64 extra, Chat *c, JsonObject *content, gint64 reply_to)
{
  const char *why;
  g_autofree char *pending = upload_new (c, content, reply_to, 0, &why);

  if (!pending)
    error (extra, 400, why);
  else
    answer (extra, pending);
}

static void
send_album (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  JsonArray *contents = json_object_has_member (req, "input_message_contents")
                        ? json_object_get_array_member (req, "input_message_contents") : NULL;
  JsonObject *reply = member (req, "reply_to");
  gint64 reply_to = reply ? json_object_get_int_member_with_default (reply, "message_id", 0) : 0;
  guint n = contents ? json_array_get_length (contents) : 0;
  g_autoptr (GString) s = g_string_new (NULL);
  gint64 album = 7100000 + ++fake.next_album;

  if (!c || n < 2 || n > 10)
    {
      error (extra, 400, "Bad request");
      return;
    }
  g_string_append_printf (s, "{\"@type\":\"messages\",\"total_count\":%u,\"messages\":[", n);
  for (guint i = 0; i < n; i++)
    {
      const char *why;
      g_autofree char *pending = upload_new (c, json_array_get_object_element (contents, i), i ? 0 : reply_to,
                                             album, &why);

      if (!pending)
        {
          error (extra, 400, why);
          return;
        }
      if (i)
        g_string_append_c (s, ',');
      g_string_append (s, pending);
    }
  g_string_append (s, "]}");
  answer (extra, s->str);
}

static GArray *
message_ids (JsonObject *req)
{
  JsonArray *ids = json_object_has_member (req, "message_ids") ? json_object_get_array_member (req, "message_ids")
                                                                 : NULL;
  GArray *out = g_array_new (FALSE, FALSE, sizeof (gint64));

  for (guint i = 0; ids && i < json_array_get_length (ids); i++)
    {
      gint64 id = json_array_get_int_element (ids, i);

      g_array_append_val (out, id);
    }
  return out;
}

static void
push_deleted (Chat *c, gint64 id)
{
  GString *s = g_string_new (NULL);

  g_string_append_printf (s, "{\"@type\":\"updateDeleteMessages\",\"chat_id\":%" G_GINT64_FORMAT ",\"message_ids\":[%"
                          G_GINT64_FORMAT "],\"is_permanent\":true,\"from_cache\":false}", c->id, id);
  push (s);
}

/* deleteMessages: an upload's message stops it and goes; the others are left to the generated history */
static void
delete_messages (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  g_autoptr (GArray) ids = message_ids (req);

  for (guint i = 0; c && i < ids->len; i++)
    {
      Upload *u = upload_of_message (c, g_array_index (ids, gint64, i));

      if (!u)
        continue;
      upload_stop (u);
      u->gone = TRUE;
      push_deleted (c, u->id);
      if (u->album)
        album_flush (u->album);
    }
  ok (extra);
}

/* resendMessages: each failed one goes, and is sent again as a new message */
static void
resend_messages (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  g_autoptr (GArray) ids = message_ids (req);
  g_autoptr (GString) s = g_string_new (NULL);
  guint n = 0;

  for (guint i = 0; c && i < ids->len; i++)
    {
      Upload *u = upload_of_message (c, g_array_index (ids, gint64, i));
      g_autofree char *pending = NULL;

      if (!u || !u->failed)
        continue;
      push_deleted (c, u->id);
      u->id = next_message_id (c) + 1 + fake.next_temp++;
      upload_start (u);
      pending = upload_message_json (u, PENDING);
      push_update ("updateNewMessage", "message", pending, NULL);
      g_string_append_printf (s, "%s%s", n++ ? "," : "", pending);
    }
  if (!n)
    {
      error (extra, 400, "Messages can't be resent");
      return;
    }
  g_string_prepend (s, "{\"@type\":\"messages\",\"total_count\":0,\"messages\":[");
  g_string_append (s, "]}");
  answer (extra, s->str);
}

static void
upload_download (gint64 extra, int id)
{
  Upload *u = upload_of_file (id);
  GString *s = g_string_new (NULL);

  if (!u)
    {
      error (extra, 404, "Not Found");
      g_string_free (s, TRUE);
      return;
    }
  if (id == u->thumb_id)
    local_file_json (s, u->thumb_id, u->thumb, u->thumb_size, u->thumb_size, FALSE, TRUE);
  else
    upload_file_json (s, u);
  if (extra)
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

  if (c && content && !g_str_equal (str (content, "@type"), "inputMessageText"))
    {
      send_media (extra, c, content, reply_to);
      return;
    }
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
  unread_counts ();
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateChatReadInbox\",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"last_read_inbox_message_id\":%" G_GINT64_FORMAT ",\"unread_count\":%d}", c->id, top,
                          c->unread);
  push (s);
}

/* addChatToList (the main list or the archive) and toggleChatIsPinned: the chat's place in the lists, as TDLib moves
 * it; toggleChatIsMarkedAsUnread: its mark */
static void
position_update (Chat *c, gboolean archive, gint64 order, gboolean pinned)
{
  GString *s = g_string_new (NULL);

  g_string_append_printf (s, "{\"@type\":\"updateChatPosition\",\"chat_id\":%" G_GINT64_FORMAT ",\"position\":"
                          "{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"%s\"},\"order\":\"%" G_GINT64_FORMAT
                          "\",\"is_pinned\":%s}}", c->id, archive ? "chatListArchive" : "chatListMain", order,
                          pinned ? "true" : "false");
  push (s);
}

static void
add_to_list (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  gboolean archive = g_str_equal (str (member (req, "chat_list"), "@type"), "chatListArchive");

  if (!c)
    {
      error (extra, 400, "CHAT_NOT_FOUND");
      return;
    }
  if (c->archived != archive)
    {
      position_update (c, c->archived, 0, FALSE);
      c->archived = archive;
      c->pinned = FALSE;
      position_update (c, archive, c->left ? 0 : chat_order (c), FALSE);
    }
  ok (extra);
}

/* ---- contacts, and the chats the account makes ---- */

/* the account's contacts: the users of the first 80 chats' private ones, but every fourth, then the imported */
static gboolean
is_contact (int i)
{
  return i < MIN (fake.n_world, 80) && fake.chats[i].kind == C_PRIVATE && i % 4 != 3;
}

static Person *
person_by_id (gint64 id)
{
  for (guint k = 0; k < fake.people->len; k++)
    if (((Person *) fake.people->pdata[k])->id == id)
      return fake.people->pdata[k];
  return NULL;
}

static void
get_contacts (gint64 extra)
{
  GString *s = g_string_new ("{\"@type\":\"users\",\"total_count\":0,\"user_ids\":[");
  int n = 0;

  /* TDLib gives every user before their id */
  for (int i = 0; i < fake.n_world; i++)
    if (is_contact (i))
      {
        update_user (fake.chats[i].id, first_names[i % G_N_ELEMENTS (first_names)],
                     last_names[(i / 3) % G_N_ELEMENTS (last_names)], fake.chats[i].has_photo, i % 3);
        g_string_append_printf (s, "%s%" G_GINT64_FORMAT, n++ ? "," : "", fake.chats[i].id);
      }
  for (guint k = 0; k < fake.people->len; k++)
    {
      Person *p = fake.people->pdata[k];

      update_user (p->id, p->first, p->last, FALSE, 2);
      g_string_append_printf (s, "%s%" G_GINT64_FORMAT, n++ ? "," : "", p->id);
    }
  g_string_append (s, "]}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

/* importContacts: a number of 7 digits or more is on Telegram (a new user), a shorter one is not (0) */
static void
import_contacts (gint64 extra, JsonObject *req)
{
  JsonArray *contacts = json_object_has_member (req, "contacts") ? json_object_get_array_member (req, "contacts")
                                                                  : NULL;
  GString *s = g_string_new ("{\"@type\":\"importedContacts\",\"user_ids\":[");
  guint n = contacts ? json_array_get_length (contacts) : 0;

  for (guint k = 0; k < n; k++)
    {
      JsonObject *contact = json_array_get_object_element (contacts, k);
      const char *phone = str (contact, "phone_number");
      int digits = 0;
      gint64 id = 0;

      for (const char *q = phone; *q; q++)
        digits += g_ascii_isdigit (*q);
      if (digits >= 7)
        {
          Person *p = g_new0 (Person, 1);

          p->id = id = PERSON_BASE + fake.people->len;
          p->first = g_strdup (str (contact, "first_name"));
          p->last = g_strdup (str (contact, "last_name"));
          g_ptr_array_add (fake.people, p);
          update_user (p->id, p->first, p->last, FALSE, 2);
        }
      g_string_append_printf (s, "%s%" G_GINT64_FORMAT, k ? "," : "", id);
    }
  g_string_append (s, "],\"importer_count\":[");
  for (guint k = 0; k < n; k++)
    g_string_append_printf (s, "%s0", k ? "," : "");
  g_string_append (s, "]}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

/* a chat the account makes, given at once (updateNewChat) and in no list loadChats gives later */
static Chat *
make_chat (int kind, const char *title)
{
  Chat *c;
  int i;

  if (fake.n_chats >= fake.n_world + SPARE_CHATS)
    return NULL;
  i = fake.n_chats++;
  c = &fake.chats[i];
  c->kind = kind;
  c->id = kind == C_PRIVATE ? 0 : kind == C_GROUP ? -(400 + i) : -1000000000000LL - 500 - i;
  c->count = 1;
  c->last_date = fake.now;
  c->last_read = (gint64) c->count << MSG_SHIFT;
  c->made = TRUE;
  c->title = g_strdup (title);
  c->members = 1;
  c->sent = g_ptr_array_new_with_free_func (g_free);
  c->edits = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  c->gone = g_hash_table_new (g_direct_hash, g_direct_equal);
  return c;
}

static void
create_private_chat (gint64 extra, JsonObject *req)
{
  gint64 user = json_object_get_int_member_with_default (req, "user_id", 0);
  Chat *c = chat_by_id (user);
  GString *s;

  if (!c)
    {
      Person *p = person_by_id (user);
      g_autofree char *title = p ? g_strdup_printf ("%s%s%s", p->first, *p->last ? " " : "", p->last) : NULL;

      if (!p || !(c = make_chat (C_PRIVATE, title)))
        {
          error (extra, 400, "USER_ID_INVALID");
          return;
        }
      c->id = user;
      c->first = g_strdup (p->first);
      c->last = g_strdup (p->last);
      new_chat (c);
    }
  else if (!c->made && chat_index (c) >= fake.loaded[c->archived ? 1 : 0])
    {
      /* not given yet: given now, and not again by loadChats */
      c->made = TRUE;
      new_chat (c);
    }
  s = g_string_new (NULL);
  chat_json (s, c);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
create_group (gint64 extra, JsonObject *req, gboolean basic)
{
  const char *title = str (req, "title");
  g_autofree char *stripped = g_strstrip (g_strdup (title));
  gboolean channel = !basic && json_object_get_boolean_member_with_default (req, "is_channel", FALSE);
  Chat *c;
  GString *s;

  if (!*stripped)
    {
      error (extra, 400, "CHAT_TITLE_EMPTY");
      return;
    }
  if (!(c = make_chat (basic ? C_GROUP : channel ? C_CHANNEL : C_SUPERGROUP, title)))
    {
      error (extra, 400, "CHANNELS_TOO_MUCH");
      return;
    }
  if (basic && json_object_has_member (req, "user_ids"))
    c->members += json_array_get_length (json_object_get_array_member (req, "user_ids"));
  new_chat (c);
  s = g_string_new (NULL);
  if (basic)
    g_string_append_printf (s, "{\"@type\":\"createdBasicGroupChat\",\"chat_id\":%" G_GINT64_FORMAT
                            ",\"failed_to_add_members\":{\"@type\":\"failedToAddMembers\","
                            "\"failed_to_add_members\":[]}}", c->id);
  else
    chat_json (s, c);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
toggle_pinned (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);

  if (!c)
    {
      error (extra, 400, "CHAT_NOT_FOUND");
      return;
    }
  c->pinned = json_object_get_boolean_member_with_default (req, "is_pinned", FALSE);
  position_update (c, c->archived, c->left ? 0 : chat_order (c), c->pinned);
  ok (extra);
}

static void
toggle_marked_unread (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  GString *s;

  ok (extra);
  if (!c)
    return;
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateChatIsMarkedAsUnread\",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"is_marked_as_unread\":%s}", c->id,
                          json_object_get_boolean_member_with_default (req, "is_marked_as_unread", FALSE) ? "true"
                                                                                                         : "false");
  push (s);
}

/* ---- sponsored messages: the second channel's ad, its report, and the links it opens ---- */

#define SPONSORED_CHAT 18     /* the second channel */
#define SPONSORED_ID   7      /* no server message's (those are multiples of 2^20): viewMessages leaves it be */

static void
sponsored_messages (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);

  if (!c || chat_index (c) != SPONSORED_CHAT)
    {
      answer (extra, "{\"@type\":\"sponsoredMessages\",\"messages\":[],\"messages_between\":0}");
      return;
    }
  {
    g_autofree char *body = g_strdup_printf (
      "{\"@type\":\"sponsoredMessages\",\"messages\":[{\"@type\":\"sponsoredMessage\",\"message_id\":%d,"
      "\"is_recommended\":false,\"can_be_reported\":true,\"content\":{\"@type\":\"messageText\",\"text\":"
      "{\"@type\":\"formattedText\",\"text\":\"Plans, recipes and bus times for the week, every Monday. Join "
      "readers who start their week with it.\",\"entities\":[]}},\"sponsor\":{\"@type\":\"advertisementSponsor\","
      "\"url\":\"https://t.me/user2000002\",\"photo\":null,\"info\":\"Test Advertiser Ltd.\"},"
      "\"title\":\"Weekly Planner\",\"button_text\":\"View Channel\",\"accent_color_id\":5,"
      "\"background_custom_emoji_id\":\"0\",\"additional_info\":\"A made-up ad for the tests\"}],"
      "\"messages_between\":0}", SPONSORED_ID);

    answer (extra, body);
  }
}

static void
report_sponsored (gint64 extra, JsonObject *req)
{
  /* the reasons first, then thanks */
  if (!*str (req, "option_id"))
    answer (extra, "{\"@type\":\"reportSponsoredResultOptionRequired\",\"title\":\"Report Ad\",\"options\":["
                   "{\"@type\":\"reportOption\",\"id\":\"MQ==\",\"text\":\"I don't like it\"},"
                   "{\"@type\":\"reportOption\",\"id\":\"Mg==\",\"text\":\"Illegal content\"}]}");
  else
    answer (extra, "{\"@type\":\"reportSponsoredResultOk\"}");
}

/* t.me/NAME: a public chat */
static void
internal_link_type (gint64 extra, JsonObject *req)
{
  const char *link = str (req, "link"), *at = strstr (link, "t.me/");
  g_autofree char *body = NULL;

  if (!at || !at[5])
    {
      error (extra, 400, "Link is not internal");
      return;
    }
  body = g_strdup_printf ("{\"@type\":\"internalLinkTypePublicChat\",\"chat_username\":\"%s\",\"draft_text\":"
                          "\"\",\"open_profile\":false}", at + 5);
  answer (extra, body);
}

/* userNNN: the private chat with user NNN; news_N, group_N: that chat */
static void
search_public_chat (gint64 extra, JsonObject *req)
{
  const char *name = str (req, "username");
  Chat *c = NULL;
  GString *s;

  if (g_str_has_prefix (name, "user"))
    c = chat_by_id (g_ascii_strtoll (name + 4, NULL, 10));
  else if (g_str_has_prefix (name, "news_") || g_str_has_prefix (name, "group_"))
    {
      int i = atoi (strchr (name, '_') + 1);

      c = i >= 0 && i < fake.n_chats ? &fake.chats[i] : NULL;
    }
  if (!c)
    {
      error (extra, 400, "USERNAME_NOT_OCCUPIED");
      return;
    }
  s = g_string_new (NULL);
  chat_json (s, c);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

/* ---- a chat's info: a user's bio, a group's description, its shared media, joining, leaving and muting ---- */

static Chat *
chat_of_group (gint64 id, gboolean basic)
{
  gint64 i = id - (basic ? 400 : 500);
  Chat *c;

  if (i < 0 || i >= fake.n_chats)
    return NULL;
  c = &fake.chats[i];
  return (c->kind == C_GROUP) == basic && c->kind != C_PRIVATE ? c : NULL;
}

/* getUserFullInfo, getBasicGroupFullInfo, getSupergroupFullInfo, getBasicGroup, getSupergroup */
static void
chat_info (gint64 extra, JsonObject *req, const char *type)
{
  GString *s = g_string_new (NULL), *text = g_string_new (NULL);
  gboolean user = g_str_equal (type, "getUserFullInfo");
  gboolean basic = g_str_equal (type, "getBasicGroupFullInfo") || g_str_equal (type, "getBasicGroup");
  Chat *c = user ? chat_by_id (json_object_get_int_member_with_default (req, "user_id", 0))
                 : chat_of_group (json_object_get_int_member_with_default (req, basic ? "basic_group_id"
                                                                                       : "supergroup_id", 0), basic);

  if (!c || (user && c->kind != C_PRIVATE))
    {
      /* a group's members: no bio; the account's own as setBio left it */
      if (user)
        {
          gboolean mine = json_object_get_int_member_with_default (req, "user_id", 0) == ME;

          g_string_append (s, "{\"@type\":\"userFullInfo\",\"bio\":");
          caption_json (s, mine && fake.my_bio ? fake.my_bio : "");
          g_string_append (s, ",\"group_in_common_count\":0}");
          answer (extra, s->str);
        }
      else
        error (extra, 400, "Chat not found");
      g_string_free (s, TRUE);
      g_string_free (text, TRUE);
      return;
    }
  /* every other one says something about itself; every fourth group or channel at length, in paragraphs (blank lines
   * run together on its info page), so that its info page folds it */
  if (chat_index (c) % 2 == 0)
    sentence (text, hash (chat_index (c), 40), 6 + hash (chat_index (c), 41) % 10);
  if (!user && chat_index (c) % 4 == 0)
    {
      g_string_append (text, "\n\n\n");
      sentence (text, hash (chat_index (c), 42), 14);
      g_string_append (text, " ");
      sentence (text, hash (chat_index (c), 43), 12);
      g_string_append (text, "\n");
      sentence (text, hash (chat_index (c), 44), 10);
    }
  if (g_str_equal (type, "getBasicGroup") || g_str_equal (type, "getSupergroup"))
    group_json (s, c);
  else if (user)
    {
      g_string_append (s, "{\"@type\":\"userFullInfo\",\"bio\":");
      caption_json (s, text->str);
      g_string_append (s, ",\"has_private_calls\":true,\"group_in_common_count\":0}");
    }
  else
    {
      g_string_append_printf (s, "{\"@type\":\"%s\",\"description\":", basic ? "basicGroupFullInfo"
                              : "supergroupFullInfo");
      esc (s, text->str);
      g_string_append_printf (s, ",\"member_count\":%u,\"members\":[]}", member_count (c));
    }
  answer (extra, s->str);
  g_string_free (s, TRUE);
  g_string_free (text, TRUE);
}

/* searchChatMessages' filters, by the message's content (and its text's links) */
static gboolean
filter_matches (const char *json, const char *filter)
{
  if (g_str_equal (filter, "searchMessagesFilterPhotoAndVideo"))
    return strstr (json, "\"content\":{\"@type\":\"messagePhoto\"") ||
           strstr (json, "\"content\":{\"@type\":\"messageVideo\"");
  if (g_str_equal (filter, "searchMessagesFilterDocument"))
    return strstr (json, "\"content\":{\"@type\":\"messageDocument\"") != NULL;
  if (g_str_equal (filter, "searchMessagesFilterAudio"))
    return strstr (json, "\"content\":{\"@type\":\"messageAudio\"") != NULL;
  if (g_str_equal (filter, "searchMessagesFilterUrl"))
    return strstr (json, "textEntityTypeUrl") || strstr (json, "textEntityTypeTextUrl");
  return FALSE;
}

static void
search_chat_messages (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  const char *filter = str (member (req, "filter"), "@type");
  gint64 from = json_object_get_int_member_with_default (req, "from_message_id", 0), last = 0;
  int limit = CLAMP (json_object_get_int_member_with_default (req, "limit", 20), 1, 100), n = 0, total = 0;
  gboolean more = FALSE;
  GString *s, *found;
  GArray *ids;

  if (!c)
    {
      error (extra, 400, "Chat not found");
      return;
    }
  ids = chat_ids (c);
  found = g_string_new (NULL);
  for (guint j = 0; j < ids->len; j++)
    {
      gint64 id = g_array_index (ids, gint64, j);
      GString *m = g_string_new (NULL);

      message_at (m, c, id);
      if (filter_matches (m->str, filter))
        {
          total++;
          if (from && id >= from)
            ;
          else if (n < limit)
            {
              g_string_append_printf (found, "%s%s", n++ ? "," : "", m->str);
              last = id;
            }
          else
            more = TRUE;
        }
      g_string_free (m, TRUE);
    }
  g_array_unref (ids);
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"foundChatMessages\",\"total_count\":%d,\"messages\":[%s],"
                          "\"next_from_message_id\":%" G_GINT64_FORMAT "}", total, found->str, more ? last : 0);
  answer (extra, s->str);
  g_string_free (s, TRUE);
  g_string_free (found, TRUE);
}

/* joinChat, leaveChat: the group's status, and its place in the main list (none once left) */
static void
join_or_leave (gint64 extra, JsonObject *req, gboolean join)
{
  Chat *c = req_chat (req);
  GString *s;

  if (!c || c->kind == C_PRIVATE)
    {
      error (extra, 400, "CHAT_INVALID");
      return;
    }
  if (c->left != !join)
    {
      c->left = !join;
      group_update (c);
      s = g_string_new (NULL);
      g_string_append_printf (s, "{\"@type\":\"updateChatPosition\",\"chat_id\":%" G_GINT64_FORMAT ",\"position\":"
                              "{\"@type\":\"chatPosition\",\"list\":{\"@type\":\"%s\"},\"order\":\"%"
                              G_GINT64_FORMAT "\",\"is_pinned\":%s}}", c->id,
                              c->archived ? "chatListArchive" : "chatListMain", c->left ? 0 : chat_order (c),
                              c->pinned && !c->left ? "true" : "false");
      push (s);
    }
  ok (extra);
}

static void
set_notifications (gint64 extra, JsonObject *req)
{
  Chat *c = req_chat (req);
  JsonObject *settings = member (req, "notification_settings");
  GString *s;
  gboolean use_default;
  gint64 mute_for;

  ok (extra);
  if (!c || !settings)
    return;
  use_default = json_object_get_boolean_member_with_default (settings, "use_default_mute_for", TRUE);
  mute_for = json_object_get_int_member_with_default (settings, "mute_for", 0);
  c->muted = !use_default && mute_for > 0;
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateChatNotificationSettings\",\"chat_id\":%" G_GINT64_FORMAT
                          ",\"notification_settings\":{\"@type\":\"chatNotificationSettings\","
                          "\"use_default_mute_for\":%s,\"mute_for\":%d}}", c->id, c->muted ? "false" : "true",
                          c->muted ? G_MAXINT32 : 0);
  push (s);
}

/* ---- TDLib's list of downloads (addFileToDownloads, toggleDownloadIsPaused, removeFileFromDownloads,
 * searchFileDownloads): the media chat's files, kept in the database folder as TDLib keeps its list, with the pieces
 * of each that had come, and resumed at the next start but for those paused. A made-up file (not a sample) comes at
 * once and is not listed ---- */

typedef struct {
  Sample  *sample;
  gint64   added, completed;
  gboolean paused;
} Listed;

static Listed *
listed_of (Sample *sample)
{
  for (guint i = 0; sample && fake.listed && i < fake.listed->len; i++)
    if (((Listed *) fake.listed->pdata[i])->sample == sample)
      return fake.listed->pdata[i];
  return NULL;
}

static int
sample_file_id (Sample *sample)
{
  return (F_SAMPLE << 24) | sample->index;
}

static void
counts_json (GString *s)
{
  int active = 0, paused = 0, done = 0;

  for (guint i = 0; fake.listed && i < fake.listed->len; i++)
    {
      Listed *l = fake.listed->pdata[i];

      if (l->sample->complete)
        done++;
      else if (l->paused)
        paused++;
      else
        active++;
    }
  g_string_append_printf (s, "{\"@type\":\"downloadedFileCounts\",\"active_count\":%d,\"paused_count\":%d,"
                          "\"completed_count\":%d}", active, paused, done);
}

static void
file_download_json (GString *s, Listed *l)
{
  Chat *c = &fake.chats[MEDIA_CHAT];
  int k = l->sample->index;

  g_string_append_printf (s, "{\"@type\":\"fileDownload\",\"file_id\":%d,\"message\":", sample_file_id (l->sample));
  message_json (s, c, k, message_date (c, k));
  g_string_append_printf (s, ",\"add_date\":%" G_GINT64_FORMAT ",\"complete_date\":%" G_GINT64_FORMAT
                          ",\"is_paused\":%s}", l->added, l->completed, l->paused ? "true" : "false");
}

static void
download_update (Listed *l)
{
  GString *s = g_string_new (NULL);

  g_string_append_printf (s, "{\"@type\":\"updateFileDownload\",\"file_id\":%d,\"complete_date\":%"
                          G_GINT64_FORMAT ",\"is_paused\":%s,\"counts\":", sample_file_id (l->sample), l->completed,
                          l->paused ? "true" : "false");
  counts_json (s);
  g_string_append_c (s, '}');
  push (s);
}

static char *
downloads_path (void)
{
  return g_build_filename (fake.db_dir, "fake-downloads.ini", NULL);
}

static void
downloads_save (void)
{
  g_autoptr (GKeyFile) keys = g_key_file_new ();
  g_autofree char *path = NULL;

  if (!fake.db_dir)
    return;
  for (guint i = 0; fake.listed && i < fake.listed->len; i++)
    {
      Listed *l = fake.listed->pdata[i];
      g_autofree char *group = g_strdup_printf ("sample %d", l->sample->index);
      g_autofree char *pieces = g_malloc0 (l->sample->n_pieces + 1);

      for (int k = 0; k < l->sample->n_pieces; k++)
        pieces[k] = l->sample->have[k] ? '1' : '0';
      g_key_file_set_int64 (keys, group, "added", l->added);
      g_key_file_set_int64 (keys, group, "completed", l->completed);
      g_key_file_set_boolean (keys, group, "paused", l->paused);
      g_key_file_set_string (keys, group, "pieces", pieces);
    }
  path = downloads_path ();
  g_mkdir_with_parents (fake.db_dir, 0700);
  g_key_file_save_to_file (keys, path, NULL);
}

/* at setTdlibParameters: the list, and the pieces of its files that are on disk */
static void
downloads_load (void)
{
  g_autoptr (GKeyFile) keys = g_key_file_new ();
  g_autofree char *path = downloads_path ();
  g_auto (GStrv) groups = NULL;

  if (!fake.listed)
    fake.listed = g_ptr_array_new_with_free_func (g_free);
  g_ptr_array_set_size (fake.listed, 0);
  if (!fake.samples || !g_key_file_load_from_file (keys, path, G_KEY_FILE_NONE, NULL))
    return;
  groups = g_key_file_get_groups (keys, NULL);
  for (char **group = groups; *group; group++)
    {
      int index = g_str_has_prefix (*group, "sample ") ? atoi (*group + 7) : -1;
      Sample *sample = index >= 0 && index < fake.n_samples ? fake.samples[index] : NULL;
      g_autofree char *pieces = sample ? g_key_file_get_string (keys, *group, "pieces", NULL) : NULL;
      g_autofree char *part = sample ? sample_path (sample, TRUE) : NULL;
      g_autofree char *whole = sample ? sample_path (sample, FALSE) : NULL;
      Listed *l;

      if (!sample || !sample->have || listed_of (sample))
        continue;
      l = g_new0 (Listed, 1);
      l->sample = sample;
      l->added = g_key_file_get_int64 (keys, *group, "added", NULL);
      l->completed = g_key_file_get_int64 (keys, *group, "completed", NULL);
      l->paused = g_key_file_get_boolean (keys, *group, "paused", NULL);
      memset (sample->have, 0, sample->n_pieces);
      sample->complete = FALSE;
      sample->offset = 0;
      if (g_file_test (whole, G_FILE_TEST_EXISTS))
        {
          memset (sample->have, 1, sample->n_pieces);
          sample->complete = TRUE;
        }
      else if (pieces && g_file_test (part, G_FILE_TEST_EXISTS))
        for (int k = 0; k < sample->n_pieces && pieces[k]; k++)
          sample->have[k] = pieces[k] == '1';
      g_ptr_array_add (fake.listed, l);
    }
}

/* at the start, signed in: what was downloading goes on */
static void
downloads_resume (void)
{
  for (guint i = 0; fake.listed && i < fake.listed->len; i++)
    {
      Listed *l = fake.listed->pdata[i];

      if (!l->paused && !l->sample->complete)
        sample_download (0, l->sample, 0);
    }
}

static void
listed_done (Sample *sample)
{
  Listed *l = listed_of (sample);

  if (!l || l->completed || !sample->complete)
    return;
  l->completed = g_get_real_time () / G_USEC_PER_SEC;
  download_update (l);
  downloads_save ();
}

static void
add_to_downloads (gint64 extra, JsonObject *req)
{
  int id = json_object_get_int_member_with_default (req, "file_id", 0);
  Sample *sample = sample_of_file (id);
  Listed *l;
  GString *s;

  if (!sample)
    {
      download (extra, id, 0);
      return;
    }
  l = listed_of (sample);
  if (!l)
    {
      if (!fake.listed)
        fake.listed = g_ptr_array_new_with_free_func (g_free);
      l = g_new0 (Listed, 1);
      l->sample = sample;
      l->added = g_get_real_time () / G_USEC_PER_SEC;
      g_ptr_array_add (fake.listed, l);
      s = g_string_new ("{\"@type\":\"updateFileAddedToDownloads\",\"file_download\":");
      file_download_json (s, l);
      g_string_append (s, ",\"counts\":");
      counts_json (s);
      g_string_append_c (s, '}');
      push (s);
    }
  else if (l->paused)
    {
      l->paused = FALSE;
      download_update (l);
    }
  sample_download (extra, sample, 0);
  listed_done (sample);
  downloads_save ();
}

static void
toggle_paused (gint64 extra, JsonObject *req)
{
  Sample *sample = sample_of_file (json_object_get_int_member_with_default (req, "file_id", 0));
  Listed *l = listed_of (sample);
  gboolean paused = json_object_get_boolean_member_with_default (req, "is_paused", FALSE);

  if (!l)
    {
      error (extra, 400, "File not found in the download list");
      return;
    }
  if (l->paused != paused)
    {
      l->paused = paused;
      if (paused)
        sample_cancel (sample);
      else if (!sample->complete)
        sample_download (0, sample, 0);
      download_update (l);
      downloads_save ();
    }
  ok (extra);
}

static void
remove_from_downloads (gint64 extra, JsonObject *req)
{
  Sample *sample = sample_of_file (json_object_get_int_member_with_default (req, "file_id", 0));
  Listed *l = listed_of (sample);
  GString *s;

  if (!l)
    {
      error (extra, 404, "Not Found");
      return;
    }
  g_ptr_array_remove (fake.listed, l);
  sample_cancel (sample);
  if (json_object_get_boolean_member_with_default (req, "delete_from_cache", FALSE))
    sample_delete (sample);
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateFileRemovedFromDownloads\",\"file_id\":%d,\"counts\":",
                          sample_file_id (sample));
  counts_json (s);
  g_string_append_c (s, '}');
  push (s);
  downloads_save ();
  ok (extra);
}

static void
search_downloads (gint64 extra, JsonObject *req)
{
  gboolean only_active = json_object_get_boolean_member_with_default (req, "only_active", FALSE);
  gboolean only_completed = json_object_get_boolean_member_with_default (req, "only_completed", FALSE);
  GString *s = g_string_new ("{\"@type\":\"foundFileDownloads\",\"total_counts\":");
  int n = 0;

  counts_json (s);
  g_string_append (s, ",\"files\":[");
  /* newest first, as TDLib lists them */
  for (int i = fake.listed ? (int) fake.listed->len - 1 : -1; i >= 0; i--)
    {
      Listed *l = fake.listed->pdata[i];

      if ((only_active && l->sample->complete) || (only_completed && !l->sample->complete))
        continue;
      if (n++)
        g_string_append_c (s, ',');
      file_download_json (s, l);
    }
  g_string_append (s, "],\"next_offset\":\"\"}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

/* forwardMessages: each message again in the chat, sent by the account, with where it came from (its content, its
 * files, as it was) */
static void
forward_messages (gint64 extra, JsonObject *req)
{
  Chat *to = req_chat (req);
  Chat *from = chat_by_id (json_object_get_int_member_with_default (req, "from_chat_id", 0));
  JsonArray *ids = json_object_has_member (req, "message_ids") ? json_object_get_array_member (req, "message_ids")
                                                                : NULL;
  GString *s;
  int n = 0;

  if (!to || !from || !ids)
    {
      error (extra, 400, "Chat not found");
      return;
    }
  s = g_string_new ("{\"@type\":\"messages\",\"total_count\":0,\"messages\":[");
  fake.now = g_get_real_time () / G_USEC_PER_SEC;
  for (guint j = 0; j < json_array_get_length (ids); j++)
    {
      gint64 id = json_array_get_int_element (ids, j), new_id = ((gint64) (to->count + 1 + to->sent->len)) << MSG_SHIFT;
      int k = (id >> MSG_SHIFT) - 1;
      GString *orig = g_string_new (NULL), *m, *update;
      const char *content;

      if (k < 0 || k >= from->count + (int) from->sent->len)
        {
          g_string_free (orig, TRUE);
          continue;
        }
      message_at (orig, from, id);
      /* the content is the message's last member */
      content = strstr (orig->str, ",\"content\":");
      if (!content)
        {
          g_string_free (orig, TRUE);
          continue;
        }
      m = g_string_new (NULL);
      g_string_append_printf (m, "{\"@type\":\"message\",\"id\":%" G_GINT64_FORMAT ",\"chat_id\":%" G_GINT64_FORMAT
                              ",\"sender_id\":{\"@type\":\"messageSenderUser\",\"user_id\":%d},\"is_outgoing\":true,"
                              "\"date\":%" G_GINT64_FORMAT ",\"edit_date\":0,\"forward_info\":{\"@type\":"
                              "\"messageForwardInfo\",\"date\":%" G_GINT64_FORMAT ",\"origin\":", new_id, to->id, ME,
                              fake.now, k < from->count ? message_date (from, k) : fake.now);
      if (from->kind == C_CHANNEL)
        g_string_append_printf (m, "{\"@type\":\"messageOriginChannel\",\"chat_id\":%" G_GINT64_FORMAT
                                ",\"message_id\":%" G_GINT64_FORMAT ",\"author_signature\":\"\"}}", from->id, id);
      else
        g_string_append_printf (m, "{\"@type\":\"messageOriginUser\",\"sender_user_id\":%" G_GINT64_FORMAT "}}",
                                from->kind == C_PRIVATE ? from->id : (gint64) MEMBER_BASE);
      g_string_append (m, content);
      g_string_free (orig, TRUE);
      g_string_append_printf (s, "%s%s", n++ ? "," : "", m->str);
      update = g_string_new ("{\"@type\":\"updateNewMessage\",\"message\":");
      g_string_append (update, m->str);
      g_string_append_c (update, '}');
      g_ptr_array_add (to->sent, g_string_free (m, FALSE));
      push (update);
    }
  g_string_append (s, "]}");
  answer (extra, s->str);
  g_string_free (s, TRUE);
  if (n)
    chat_changed_last (to);
}

/* ---- storage: optimizeStorage, getStorageStatistics and getStorageStatisticsFast over the files downloaded here, as
 * TDLib's StorageManager and FileGcWorker do them (td_api.tl 1.8.72). The fake does not know a file's chat: chat_ids
 * and exclude_chat_ids are not looked at ---- */

typedef struct {
  char    *path;
  int      id;              /* the file's id: its kind << 24 | its seed */
  gboolean part;            /* a download not finished (a sample's part file) */
  gint64   size;
  gint64   atime, mtime;    /* seconds */
} Stored;

static void
stored_free (gpointer data)
{
  Stored *f = data;

  g_free (f->path);
  g_free (f);
}

/* TDLib's file type of a file here */
static const char *
stored_type (const Stored *f)
{
  Sample *sample;

  switch (f->id >> 24)
    {
    case F_AVATAR:
    case F_MEMBER_AVATAR:
      return "fileTypeProfilePhoto";
    case F_PHOTO:
      return "fileTypePhoto";
    case F_STICKER:
    case F_EMOJI:
      return "fileTypeSticker";
    case F_VOICE:
      return "fileTypeVoiceNote";
    case F_THUMB:
      return "fileTypeThumbnail";
    case F_SAMPLE:
      sample = sample_of_file (f->id);
      if (sample && sample->kind == M_PHOTO)
        return "fileTypePhoto";
      if (sample && (sample->kind == M_VIDEO || sample->kind == M_ANIMATION || sample->kind == M_VIDEO_NOTE))
        return "fileTypeVideo";
      if (sample && sample->kind == M_VOICE)
        return "fileTypeVoiceNote";
      if (sample && sample->kind == M_AUDIO)
        return "fileTypeAudio";
      return "fileTypeDocument";
    default:
      return "fileTypeDocument";
    }
}

/* the files downloaded: fake-KIND-SEED.EXT, and part-KIND-SEED.EXT for a download under way */
static GPtrArray *
stored_files (void)
{
  GPtrArray *files = g_ptr_array_new_with_free_func (stored_free);
  GDir *dir = fake.files_dir ? g_dir_open (fake.files_dir, 0, NULL) : NULL;
  const char *name;

  while (dir && (name = g_dir_read_name (dir)))
    {
      gboolean part = g_str_has_prefix (name, "part-");
      int kind = 0;
      unsigned seed = 0;
      GStatBuf st;
      Stored *f;
      g_autofree char *path = NULL;

      if (sscanf (name, part ? "part-%d-%u." : "fake-%d-%u.", &kind, &seed) != 2)
        continue;
      path = g_build_filename (fake.files_dir, name, NULL);
      if (g_stat (path, &st) != 0 || !S_ISREG (st.st_mode))
        continue;
      f = g_new0 (Stored, 1);
      f->path = g_steal_pointer (&path);
      f->id = (kind << 24) | (seed & 0xFFFFFF);
      f->part = part;
      f->size = st.st_size;
      f->atime = st.st_atime;
      f->mtime = st.st_mtime;
      g_ptr_array_add (files, f);
    }
  if (dir)
    g_dir_close (dir);
  return files;
}

/* storageStatistics of `files`, all in one entry of chat 0 (the fake knows no file's chat) */
static void
statistics_json (GString *s, GPtrArray *files)
{
  g_autoptr (GHashTable) sizes = g_hash_table_new (g_str_hash, g_str_equal);
  g_autoptr (GHashTable) counts = g_hash_table_new (g_str_hash, g_str_equal);
  GHashTableIter iter;
  gpointer type, size;
  gint64 total = 0;
  gboolean first = TRUE;

  for (guint i = 0; i < files->len; i++)
    {
      Stored *f = files->pdata[i];
      const char *t = stored_type (f);

      /* sizes as gint64 in a pointer: the files are small */
      g_hash_table_insert (sizes, (gpointer) t,
                           GSIZE_TO_POINTER (GPOINTER_TO_SIZE (g_hash_table_lookup (sizes, t)) + (gsize) f->size));
      g_hash_table_insert (counts, (gpointer) t, GINT_TO_POINTER (GPOINTER_TO_INT (g_hash_table_lookup (counts, t)) + 1));
      total += f->size;
    }
  g_string_append_printf (s, "{\"@type\":\"storageStatistics\",\"size\":%" G_GINT64_FORMAT ",\"count\":%u,\"by_chat\":[",
                          total, files->len);
  if (files->len)
    {
      g_string_append_printf (s, "{\"@type\":\"storageStatisticsByChat\",\"chat_id\":0,\"size\":%" G_GINT64_FORMAT
                              ",\"count\":%u,\"by_file_type\":[", total, files->len);
      g_hash_table_iter_init (&iter, sizes);
      while (g_hash_table_iter_next (&iter, &type, &size))
        {
          g_string_append_printf (s, "%s{\"@type\":\"storageStatisticsByFileType\",\"file_type\":{\"@type\":\"%s\"},"
                                  "\"size\":%" G_GSIZE_FORMAT ",\"count\":%d}", first ? "" : ",", (char *) type,
                                  GPOINTER_TO_SIZE (size), GPOINTER_TO_INT (g_hash_table_lookup (counts, type)));
          first = FALSE;
        }
      g_string_append (s, "]}");
    }
  g_string_append (s, "]}");
}

/* a file deleted: TDLib's updateFile with no local copy (FileManager::on_file_unlink) */
static void
stored_unlinked (Stored *f)
{
  Sample *sample = sample_of_file (f->id);
  GString *s;

  g_unlink (f->path);
  if (sample)
    {
      /* its pieces are gone with it */
      memset (sample->have, 0, sample->n_pieces);
      sample->complete = FALSE;
      sample->active = FALSE;
      sample_update (sample);
      return;
    }
  s = g_string_new (NULL);
  g_string_append_printf (s, "{\"@type\":\"updateFile\",\"file\":{\"@type\":\"file\",\"id\":%d,\"size\":%"
                          G_GINT64_FORMAT ",\"expected_size\":%" G_GINT64_FORMAT ",\"local\":{\"@type\":\"localFile\","
                          "\"path\":\"\",\"can_be_downloaded\":true,\"can_be_deleted\":false,"
                          "\"is_downloading_active\":false,\"is_downloading_completed\":false,\"download_offset\":0,"
                          "\"downloaded_prefix_size\":0,\"downloaded_size\":0},\"remote\":{\"@type\":\"remoteFile\","
                          "\"id\":\"fake%d\",\"is_uploading_completed\":true}}}", f->id, f->size, f->size, f->id);
  push (s);
}

static gint
by_atime (gconstpointer a, gconstpointer b)
{
  const Stored *x = *(Stored **) a, *y = *(Stored **) b;

  return x->atime < y->atime ? -1 : x->atime > y->atime;
}

/* ---- the account's sessions (Settings > Devices): this one, and three others with documentation addresses ---- */

static const struct {
  gint64      id;
  const char *device, *platform, *system, *app, *version, *place, *ip;
  gint64      ago;
} sessions[] = {
  { 7001, "VibeOS", "", "", "VibeGram", "0.3.0", "London, United Kingdom", "203.0.113.5", 0 },
  { 7002, "iPhone 15", "iOS", "17.5", "Telegram iOS", "11.2", "London, United Kingdom", "203.0.113.24", 5 * 3600 },
  { 7003, "MacBook Pro", "macOS", "14.5", "Telegram macOS", "11.1", "Berlin, Germany", "198.51.100.7", 2 * 86400 },
  { 7004, "Chrome 126", "Windows", "10", "Telegram Web", "2.1 Z", "Madrid, Spain", "203.0.113.90", 9 * 86400 },
};

static void
active_sessions (gint64 extra)
{
  GString *s = g_string_new ("{\"@type\":\"sessions\",\"sessions\":[");

  for (guint i = 0; i < G_N_ELEMENTS (sessions); i++)
    {
      if (i > 0 && (fake.sessions_gone & (1u << i)))
        continue;
      if (s->str[s->len - 1] != '[')
        g_string_append_c (s, ',');
      g_string_append_printf (s, "{\"@type\":\"session\",\"id\":\"%" G_GINT64_FORMAT "\",\"is_current\":%s,"
                              "\"is_password_pending\":false,\"is_unconfirmed\":false,\"device_model\":",
                              sessions[i].id, i == 0 ? "true" : "false");
      esc (s, sessions[i].device);
      g_string_append (s, ",\"platform\":");
      esc (s, sessions[i].platform);
      g_string_append (s, ",\"system_version\":");
      esc (s, sessions[i].system);
      g_string_append (s, ",\"application_name\":");
      esc (s, sessions[i].app);
      g_string_append (s, ",\"application_version\":");
      esc (s, sessions[i].version);
      g_string_append (s, ",\"location\":");
      esc (s, sessions[i].place);
      g_string_append (s, ",\"ip_address\":");
      esc (s, sessions[i].ip);
      g_string_append_printf (s, ",\"log_in_date\":%" G_GINT64_FORMAT ",\"last_active_date\":%" G_GINT64_FORMAT "}",
                              fake.now - 30 * 86400, fake.now - sessions[i].ago);
    }
  g_string_append_printf (s, "],\"inactive_session_ttl_days\":%d}", fake.sessions_ttl ? fake.sessions_ttl : 180);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
terminate_session (gint64 extra, JsonObject *req)
{
  JsonNode *node = json_object_get_member (req, "session_id");
  gint64 id = !node ? 0 : json_node_get_value_type (node) == G_TYPE_STRING
                            ? g_ascii_strtoll (json_node_get_string (node), NULL, 10) : json_node_get_int (node);

  if (id == sessions[0].id)
    {
      error (extra, 400, "Can't terminate the current session");
      return;
    }
  for (guint i = 1; i < G_N_ELEMENTS (sessions); i++)
    if (sessions[i].id == id && !(fake.sessions_gone & (1u << i)))
      {
        fake.sessions_gone |= 1u << i;
        ok (extra);
        return;
      }
  error (extra, 404, "Session not found");
}

static void
optimize_storage (gint64 extra, JsonObject *req)
{
  /* TDLib's defaults for -1 (FileGcParameters): its options storage_max_files_size and so on */
  gint64 size = json_object_get_int_member_with_default (req, "size", -1);
  gint64 ttl = json_object_get_int_member_with_default (req, "ttl", -1);
  gint64 count = json_object_get_int_member_with_default (req, "count", -1);
  gint64 immunity = json_object_get_int_member_with_default (req, "immunity_delay", -1);
  JsonArray *types = json_object_has_member (req, "file_types") ? json_object_get_array_member (req, "file_types")
                                                                 : NULL;
  gboolean deleted = json_object_get_boolean_member_with_default (req, "return_deleted_file_statistics", FALSE);
  g_autoptr (GPtrArray) files = stored_files ();
  g_autoptr (GPtrArray) kept = g_ptr_array_new ();
  g_autoptr (GPtrArray) candidates = g_ptr_array_new ();
  g_autoptr (GPtrArray) removed = g_ptr_array_new ();
  gint64 now = g_get_real_time () / G_USEC_PER_SEC, over;
  GString *s;

  if (size < 0)
    size = (gint64) 100 << 20;
  if (ttl < 0)
    ttl = 23 * 3600;
  if (count < 0)
    count = 40000;
  if (immunity < 0)
    immunity = 3600;
  for (guint i = 0; i < files->len; i++)
    {
      Stored *f = files->pdata[i];
      const char *t = stored_type (f);
      gboolean wanted;

      if (!types || !json_array_get_length (types))
        /* TDLib keeps these unless they are asked for */
        wanted = !g_str_equal (t, "fileTypeThumbnail") && !g_str_equal (t, "fileTypeProfilePhoto") &&
                 !g_str_equal (t, "fileTypeSticker") && !g_str_equal (t, "fileTypeWallpaper");
      else
        {
          wanted = FALSE;
          for (guint j = 0; j < json_array_get_length (types); j++)
            wanted |= g_str_equal (t, str (json_array_get_object_element (types, j), "@type"));
        }
      if (!wanted || f->mtime > now - immunity)
        g_ptr_array_add (kept, f);
      else if (f->atime < now - ttl)
        g_ptr_array_add (removed, f);
      else
        g_ptr_array_add (candidates, f);
    }
  /* the opened longest ago go until the rest is under the size and the count */
  g_ptr_array_sort (candidates, by_atime);
  over = -size;
  for (guint i = 0; i < candidates->len; i++)
    over += ((Stored *) candidates->pdata[i])->size;
  for (guint i = 0; i < candidates->len; i++)
    {
      Stored *f = candidates->pdata[i];

      if (over > 0 || candidates->len - i > (guint) count)
        {
          g_ptr_array_add (removed, f);
          over -= f->size;
        }
      else
        g_ptr_array_add (kept, f);
    }
  for (guint i = 0; i < removed->len; i++)
    stored_unlinked (removed->pdata[i]);
  s = g_string_new (NULL);
  statistics_json (s, deleted ? removed : kept);
  answer (extra, s->str);
  g_string_free (s, TRUE);
}

static void
storage_statistics (gint64 extra, gboolean fast)
{
  g_autoptr (GPtrArray) files = stored_files ();
  GString *s = g_string_new (NULL);
  gint64 total = 0;
  guint n = 0;

  if (fast)
    {
      /* TDLib's running count: files downloaded whole (a part counts once a scan has seen it) */
      for (guint i = 0; i < files->len; i++)
        if (!((Stored *) files->pdata[i])->part)
          {
            total += ((Stored *) files->pdata[i])->size;
            n++;
          }
      g_string_append_printf (s, "{\"@type\":\"storageStatisticsFast\",\"files_size\":%" G_GINT64_FORMAT
                              ",\"file_count\":%u,\"database_size\":0,\"language_pack_database_size\":0,"
                              "\"log_size\":0}", total, n);
    }
  else
    statistics_json (s, files);
  answer (extra, s->str);
  g_string_free (s, TRUE);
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
      downloads_load ();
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
      downloads_save ();
      if (g_str_equal (type, "logOut") && mark)
        g_unlink (mark);
      set_auth (g_str_equal (type, "logOut") ? "authorizationStateLoggingOut" : "authorizationStateClosing", NULL);
      set_auth ("authorizationStateClosed", NULL);
      /* a new client's first request starts again from the parameters, as TDLib's does */
      fake.started = FALSE;
    }
  else if (g_str_equal (type, "loadChats"))
    load_chats (extra, req);
  else if (g_str_equal (type, "getChatFolder"))
    get_chat_folder (extra, req);
  else if (g_str_equal (type, "createChatFolder") || g_str_equal (type, "editChatFolder"))
    save_chat_folder (extra, req, g_str_equal (type, "createChatFolder"));
  else if (g_str_equal (type, "deleteChatFolder"))
    delete_chat_folder (extra, req);
  else if (g_str_equal (type, "getRecommendedChatFolders"))
    recommended_chat_folders (extra);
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
  else if (g_str_equal (type, "sendMessageAlbum"))
    send_album (extra, req);
  else if (g_str_equal (type, "deleteMessages"))
    delete_messages (extra, req);
  else if (g_str_equal (type, "resendMessages"))
    resend_messages (extra, req);
  else if (g_str_equal (type, "viewMessages"))
    view_messages (extra, req);
  else if (g_str_equal (type, "addChatToList"))
    add_to_list (extra, req);
  else if (g_str_equal (type, "getContacts"))
    get_contacts (extra);
  else if (g_str_equal (type, "importContacts"))
    import_contacts (extra, req);
  else if (g_str_equal (type, "createPrivateChat"))
    create_private_chat (extra, req);
  else if (g_str_equal (type, "createNewBasicGroupChat") || g_str_equal (type, "createNewSupergroupChat"))
    create_group (extra, req, g_str_equal (type, "createNewBasicGroupChat"));
  else if (g_str_equal (type, "toggleChatIsPinned"))
    toggle_pinned (extra, req);
  else if (g_str_equal (type, "toggleChatIsMarkedAsUnread"))
    toggle_marked_unread (extra, req);
  else if (g_str_equal (type, "getChatSponsoredMessages"))
    sponsored_messages (extra, req);
  else if (g_str_equal (type, "clickChatSponsoredMessage"))
    ok (extra);
  else if (g_str_equal (type, "reportChatSponsoredMessage"))
    report_sponsored (extra, req);
  else if (g_str_equal (type, "getInternalLinkType"))
    internal_link_type (extra, req);
  else if (g_str_equal (type, "searchPublicChat"))
    search_public_chat (extra, req);
  else if (g_str_equal (type, "downloadFile"))
    download (extra, json_object_get_int_member_with_default (req, "file_id", 0),
              json_object_get_int_member_with_default (req, "offset", 0));
  else if (g_str_equal (type, "cancelDownloadFile") &&
           sample_of_file (json_object_get_int_member_with_default (req, "file_id", 0)))
    {
      sample_cancel (sample_of_file (json_object_get_int_member_with_default (req, "file_id", 0)));
      ok (extra);
    }
  else if (g_str_equal (type, "deleteFile") &&
           sample_of_file (json_object_get_int_member_with_default (req, "file_id", 0)))
    {
      sample_delete (sample_of_file (json_object_get_int_member_with_default (req, "file_id", 0)));
      ok (extra);
    }
  else if (g_str_equal (type, "searchChats"))
    search_chats (extra, req);
  else if (g_str_equal (type, "searchChatsOnServer"))
    answer (extra, "{\"@type\":\"chats\",\"total_count\":0,\"chat_ids\":[]}");
  else if (g_str_equal (type, "searchMessages"))
    search_messages (extra, req);
  else if (g_str_equal (type, "getUserFullInfo") || g_str_equal (type, "getBasicGroupFullInfo") ||
           g_str_equal (type, "getSupergroupFullInfo") || g_str_equal (type, "getBasicGroup") ||
           g_str_equal (type, "getSupergroup"))
    chat_info (extra, req, type);
  else if (g_str_equal (type, "addFileToDownloads"))
    add_to_downloads (extra, req);
  else if (g_str_equal (type, "toggleDownloadIsPaused"))
    toggle_paused (extra, req);
  else if (g_str_equal (type, "removeFileFromDownloads"))
    remove_from_downloads (extra, req);
  else if (g_str_equal (type, "searchFileDownloads"))
    search_downloads (extra, req);
  else if (g_str_equal (type, "forwardMessages"))
    forward_messages (extra, req);
  else if (g_str_equal (type, "searchChatMessages"))
    search_chat_messages (extra, req);
  else if (g_str_equal (type, "joinChat") || g_str_equal (type, "leaveChat"))
    join_or_leave (extra, req, g_str_equal (type, "joinChat"));
  else if (g_str_equal (type, "setChatNotificationSettings"))
    set_notifications (extra, req);
  else if (g_str_equal (type, "getOption") &&
           g_str_equal (str (req, "name"), "can_archive_and_mute_new_chats_from_unknown_users"))
    answer (extra, "{\"@type\":\"optionValueBoolean\",\"value\":false}");
  else if (g_str_equal (type, "getOption"))
    answer (extra, "{\"@type\":\"optionValueString\",\"value\":\"1.8.72-fake\"}");
  else if (g_str_equal (type, "getArchiveChatListSettings"))
    {
      g_autofree char *body = g_strdup_printf ("{\"@type\":\"archiveChatListSettings\","
                                               "\"archive_and_mute_new_chats_from_unknown_users\":%s,"
                                               "\"keep_unmuted_chats_archived\":%s,"
                                               "\"keep_chats_from_folders_archived\":%s}",
                                               fake.archive_settings[0] ? "true" : "false",
                                               fake.archive_settings[1] ? "true" : "false",
                                               fake.archive_settings[2] ? "true" : "false");

      answer (extra, body);
    }
  else if (g_str_equal (type, "setArchiveChatListSettings"))
    {
      JsonObject *o = json_object_get_object_member (req, "settings");

      /* the unknown users' only where the option allows it, as the server does */
      if (o && json_object_get_boolean_member_with_default (o, "archive_and_mute_new_chats_from_unknown_users", FALSE))
        error (extra, 400, "PREMIUM_ACCOUNT_REQUIRED");
      else
        {
          fake.archive_settings[1] = o && json_object_get_boolean_member_with_default (o, "keep_unmuted_chats_archived",
                                                                                      FALSE);
          fake.archive_settings[2] = o && json_object_get_boolean_member_with_default (o,
                                                                                      "keep_chats_from_folders_archived",
                                                                                      FALSE);
          ok (extra);
        }
    }
  else if (g_str_equal (type, "optimizeStorage"))
    optimize_storage (extra, req);
  else if (g_str_equal (type, "getActiveSessions"))
    active_sessions (extra);
  else if (g_str_equal (type, "terminateSession"))
    terminate_session (extra, req);
  else if (g_str_equal (type, "terminateAllOtherSessions"))
    {
      fake.sessions_gone = ~0u;
      ok (extra);
    }
  else if (g_str_equal (type, "setInactiveSessionTtl"))
    {
      fake.sessions_ttl = (int) json_object_get_int_member_with_default (req, "inactive_session_ttl_days", 180);
      ok (extra);
    }
  else if (g_str_equal (type, "setBio"))
    {
      g_free (fake.my_bio);
      fake.my_bio = g_strdup (str (req, "bio"));
      ok (extra);
    }
  else if (g_str_equal (type, "setName"))
    {
      update_user (ME, str (req, "first_name"), str (req, "last_name"), FALSE, 0);
      ok (extra);
    }
  else if (g_str_equal (type, "getStorageStatistics"))
    storage_statistics (extra, FALSE);
  else if (g_str_equal (type, "getStorageStatisticsFast"))
    storage_statistics (extra, TRUE);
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
      fake.media_dir = g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR") && *g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR")
                       ? g_strdup (g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR")) : NULL;
      fake.rate = g_getenv ("VIBEGRAM_FAKE_RATE") ? g_ascii_strtoll (g_getenv ("VIBEGRAM_FAKE_RATE"), NULL, 10) : 0;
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
