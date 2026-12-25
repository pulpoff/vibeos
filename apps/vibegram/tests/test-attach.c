/* Sending photos, videos, sounds and files (vg-attach.h) in the app on a headless weston (run-ui.sh) on the fake
 * backend, whose uploads go at VIBEGRAM_FAKE_RATE (150 kB/s with the samples):
 *   the paperclip: in a private chat, and not in a channel the account cannot post in; its menu (Gallery, File, Audio);
 *   the gallery: the Camera's photos and videos, the screenshots and the Pictures and Videos folders, newest first,
 *   hidden and half-written (".pending-") files and others left out; each tile's picture, a video's length on it;
 *   two photos selected and sent with a caption: an album (sendMessageAlbum) of two photos at their sizes, the
 *   caption on the first, the upload's progress told on the way, then both sent;
 *   a video (its size, length, a thumbnail of it, streamable as an MP4), a sound (its length, title and performer
 *   from its tags) and a file (a document), each from the file dialog's pick;
 *   an upload cancelled from its bubble: the message goes and is never sent;
 *   an upload that fails: its reason told, then sent again from its bubble, and sent;
 *   a file over Telegram's limit: Send cannot be pressed, the limit is said, and nothing is sent;
 *   one photo of the gallery alone: a message of its own (sendMessage), not an album;
 *   a photo too long a side for Telegram's photos: sent as a file (a document);
 *   a file sent as a reply: replying to the message chosen;
 *   the fake backend refusing what TDLib refuses: a file straight in the content where TDLib 1.8.72 wants its input
 *   media (inputMessagePhoto.photo an inputPhoto, its photo the InputFile; what the app sent before), a file without
 *   a path, and none ("InputFile is not specified"); each told in the journal by the request's types, as TDLib words
 *   it, without the path;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of the gallery, of a sound picked and of an upload under way in DIR. */
#include "vg-app.h"
#include "vg-attach.h"
#include "vg-json.h"
#include "vg-pages.h"
#include "vg-probe.h"
#include "vg-td.h"
#include "vg-window.h"

#include <fcntl.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <string.h>
#include <unistd.h>
#include <utime.h>
#include <vibeos.h>

#define PRIVATE_CHAT "2000002"
#define MEDIA_CHAT   "-1000000000508"   /* the fake backend's 9th chat: a channel, with the samples */

static GtkWidget *window;
static guint warnings;
static const char *samples;
static GString *journal;    /* the app's "[td]" lines */

static GLogWriterOutput
log_writer (GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
  const char *message = "";

  for (gsize i = 0; i < n_fields; i++)
    if (g_str_equal (fields[i].key, "MESSAGE") && fields[i].length < 0)
      message = fields[i].value;
  /* libvibeos's stylesheet has an @media rule GTK reads from 4.20 on: older ones (a desk's) say so, harmlessly */
  if ((level & G_LOG_LEVEL_WARNING) && gtk_get_minor_version () < 20 && strstr (message, "Unknown @ rule"))
    return G_LOG_WRITER_HANDLED;
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    warnings++;
  if (journal && g_str_has_prefix (message, "[td] "))
    g_string_append_printf (journal, "%s\n", message);
  return g_log_writer_default (level, fields, n_fields, data);
}

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
step (const char *what)
{
  gint64 end = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;

  while (vg_window_step (window, what, NULL, NULL) == 0)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (50);
    }
  pump (150);
}

#define WAIT_FOR(cond, seconds)                                                                                       \
  G_STMT_START {                                                                                                      \
    gint64 wait_end = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;                                           \
    while (!(cond))                                                                                                   \
      {                                                                                                               \
        if (g_get_monotonic_time () > wait_end)                                                                       \
          g_error ("%s:%d: still not so after %d s: %s", __FILE__, __LINE__, (int) (seconds), #cond);              \
        pump (20);                                                                                                    \
      }                                                                                                               \
  } G_STMT_END

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  if (!dir || !*dir)
    return;
  pump (600);
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("attach-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("attach: %s\n", path);
}

/* ---- what the store is told ---- */

static struct {
  GPtrArray *pending;         /* VgMessage: outgoing ones not sent yet, as they came */
  GPtrArray *sent;            /* VgMessage: sent */
  GPtrArray *failed;          /* VgMessage: failed */
  GArray    *deleted;         /* gint64 */
  guint      progress;        /* uploads told part way */
} seen;

static void
on_new_message (VgStore *store, VgMessage *m, gpointer data)
{
  if (m->outgoing && m->pending)
    g_ptr_array_add (seen.pending, g_object_ref (m));
}

static void
on_sent (VgStore *store, VgMessage *m, gint64 old_id, gpointer data)
{
  g_ptr_array_add (m->failed ? seen.failed : seen.sent, g_object_ref (m));
}

static void
on_deleted (VgStore *store, gint64 chat, GArray *ids, gboolean permanent, gpointer data)
{
  g_array_append_vals (seen.deleted, ids->data, ids->len);
}

static void
on_file (VgStore *store, int id, gpointer data)
{
  const VgFileInfo *f = vg_store_get_file (store, id);

  if (f && f->uploading && f->uploaded > 0 && f->uploaded < f->size)
    seen.progress++;
}

static gboolean
was_deleted (gint64 id)
{
  for (guint i = 0; i < seen.deleted->len; i++)
    if (g_array_index (seen.deleted, gint64, i) == id)
      return TRUE;
  return FALSE;
}

static VgMessage *
last_sent (void)
{
  return seen.sent->len ? seen.sent->pdata[seen.sent->len - 1] : NULL;
}

/* ---- the widgets ---- */

static GtkWidget *
find_class (GtkWidget *widget, const char *name)
{
  if (gtk_widget_has_css_class (widget, name) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_class (child, name);

      if (found)
        return found;
    }
  return NULL;
}

static void
labels (GtkWidget *widget, GString *out)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget))
    g_string_append_printf (out, "%s|", gtk_label_get_text (GTK_LABEL (widget)));
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    labels (child, out);
}

/* the menu over the window: its rows' labels, "A|B|C|"; NULL when there is none */
static char *
menu_rows (void)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = gtk_widget_get_last_child (GTK_WIDGET (overlay)); child;
       child = gtk_widget_get_prev_sibling (child))
    if (VIBEOS_IS_MENU (child))
      {
        GString *out = g_string_new (NULL);

        labels (child, out);
        return g_string_free (out, FALSE);
      }
  return NULL;
}

static gboolean
page_can_attach (void)
{
  GtkWidget *page = find_class (window, "vg-chat-page");

  return page && vg_chat_page_can_attach (page);
}

static gboolean
sheet_open (void)
{
  VgAttachState st;
  gboolean open = vg_attach_get_state (window, &st);

  vg_attach_state_clear (&st);
  return open;
}

/* the sheet's state: the picked ones read (Send can be pressed), or not */
static gboolean
sheet_ready (void)
{
  VgAttachState st;
  gboolean ready = vg_attach_get_state (window, &st) && st.can_send;

  vg_attach_state_clear (&st);
  return ready;
}

/* ---- the files ---- */

static char *
home_file (const char *dir, const char *name)
{
  g_autofree char *folder = g_build_filename (g_get_home_dir (), dir, NULL);

  g_mkdir_with_parents (folder, 0700);
  return g_build_filename (folder, name, NULL);
}

/* a sample copied to `dir`/`name` in the home, its modification time `age` seconds ago */
static char *
put (const char *sample, const char *dir, const char *name, int age)
{
  g_autofree char *from = g_build_filename (samples, sample, NULL), *data = NULL;
  char *to = home_file (dir, name);
  gsize len;
  struct utimbuf times;

  g_assert_true (g_file_get_contents (from, &data, &len, NULL));
  g_assert_true (g_file_set_contents (to, data, len, NULL));
  times.actime = times.modtime = time (NULL) - age;
  g_assert_cmpint (utime (to, &times), ==, 0);
  return to;
}

/* a sound with its tags, made here: Opus in Ogg */
static char *
tagged_song (void)
{
  char *path = home_file ("Music", "song.ogg");
  g_autofree char *line = g_strdup_printf ("audiotestsrc num-buffers=130 freq=550 ! audioconvert ! audioresample ! "
                                           "taginject tags=\"title=\\\"Test Song\\\",artist=\\\"Test Band\\\"\" ! "
                                           "opusenc ! oggmux ! filesink location=\"%s\"", path);
  g_autoptr (GError) error = NULL;
  g_autoptr (GstElement) pipeline = gst_parse_launch (line, &error);
  g_autoptr (GstBus) bus = NULL;
  g_autoptr (GstMessage) message = NULL;

  g_assert_no_error (error);
  bus = gst_element_get_bus (pipeline);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  message = gst_bus_timed_pop_filtered (bus, 20 * GST_SECOND, GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  g_assert_nonnull (message);
  g_assert_cmpint (GST_MESSAGE_TYPE (message), ==, GST_MESSAGE_EOS);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  return path;
}

/* ---- the checks ---- */

static void
check_button (void)
{
  /* a channel the account does not own: no composer, no paperclip */
  step ("chat:id=" MEDIA_CHAT);
  pump (1500);
  g_assert_nonnull (find_class (window, "vg-chat-page"));
  g_assert_false (page_can_attach ());
  step ("back");
  pump (600);
  /* a private chat: there */
  step ("chat:id=" PRIVATE_CHAT);
  WAIT_FOR (page_can_attach (), 10);
  g_assert_nonnull (find_class (window, "vg-attach"));
}

static void
check_menu (void)
{
  g_autofree char *rows = NULL;

  step ("chatpage:attach");
  pump (400);
  rows = menu_rows ();
  g_assert_nonnull (rows);
  g_assert_nonnull (strstr (rows, "Gallery|"));
  g_assert_nonnull (strstr (rows, "File|"));
  g_assert_nonnull (strstr (rows, "Audio|"));
  step ("dismiss");
  pump (600);
}

static void
check_gallery (const char *video, const char *screenshot, const char *photo, const char *old_video)
{
  VgAttachState st;
  guint pending = seen.pending->len, sent = seen.sent->len, progress = seen.progress;
  VgMessage *first, *second;

  step ("chatpage:attach:gallery");
  WAIT_FOR (vg_attach_get_state (window, &st) && st.items == 4 && st.pictures >= 4 && st.durations >= 2
            ? (vg_attach_state_clear (&st), TRUE) : (vg_attach_state_clear (&st), FALSE), 20);
  g_assert_true (vg_attach_get_state (window, &st));
  /* newest first; the hidden, the half-written and the text file left out */
  g_assert_cmpstr (st.paths[0], ==, video);
  g_assert_cmpstr (st.paths[1], ==, screenshot);
  g_assert_cmpstr (st.paths[2], ==, photo);
  g_assert_cmpstr (st.paths[3], ==, old_video);
  g_assert_null (st.paths[4]);
  g_assert_cmpuint (st.selected, ==, 0);
  g_assert_false (st.can_send);
  vg_attach_state_clear (&st);
  shot ("gallery");

  /* the screenshot and the photo, in that order, with a caption */
  step ("attach:select:1");
  step ("attach:select:2");
  g_assert_true (vg_attach_get_state (window, &st));
  g_assert_cmpuint (st.selected, ==, 2);
  g_assert_true (st.can_send);
  g_assert_true (g_str_has_prefix (st.note, "2 items, "));
  vg_attach_state_clear (&st);
  /* a tap again takes one out, and back */
  step ("attach:select:2");
  g_assert_true (vg_attach_get_state (window, &st));
  g_assert_cmpuint (st.selected, ==, 1);
  vg_attach_state_clear (&st);
  step ("attach:select:2");
  step ("attach:caption:Two pictures");
  step ("attach:send");
  WAIT_FOR (!sheet_open (), 10);

  /* an album: two pending photos, then their upload, then both sent, in order, the caption on the first */
  WAIT_FOR (seen.pending->len >= pending + 2, 10);
  first = seen.pending->pdata[pending];
  second = seen.pending->pdata[pending + 1];
  g_assert_cmpint (first->kind, ==, VG_CONTENT_PHOTO);
  g_assert_cmpint (second->kind, ==, VG_CONTENT_PHOTO);
  g_assert_cmpint (first->album_id, !=, 0);
  g_assert_cmpint (first->album_id, ==, second->album_id);
  shot ("uploading");
  WAIT_FOR (seen.sent->len >= sent + 2, 30);
  g_assert_cmpuint (seen.progress, >, progress);
  first = seen.sent->pdata[sent];
  second = seen.sent->pdata[sent + 1];
  g_assert_cmpint (first->kind, ==, VG_CONTENT_PHOTO);
  g_assert_cmpint (first->width, ==, 1200);
  g_assert_cmpint (first->height, ==, 900);
  g_assert_cmpstr (first->text.text, ==, "Two pictures");
  g_assert_cmpint (second->width, ==, 2560);
  g_assert_cmpint (second->height, ==, 1440);
  g_assert_cmpstr (second->text.text, ==, "");
  g_assert_cmpint (first->album_id, ==, second->album_id);
  g_assert_false (first->pending);
}

static void
check_video (const char *video)
{
  g_autofree char *pick = g_strconcat ("chatpage:pick:media:", video, NULL);
  guint sent = seen.sent->len;
  VgMessage *m;
  int w = 0, h = 0;

  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  step ("attach:send");
  WAIT_FOR (seen.sent->len > sent, 30);
  m = last_sent ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_VIDEO);
  g_assert_cmpint (m->width, ==, 640);
  g_assert_cmpint (m->height, ==, 360);
  g_assert_cmpint (m->duration, ==, 4);
  g_assert_true (m->streamable);
  g_assert_cmpstr (m->file_name, ==, "VID_20261222_101500.mp4");
  /* its thumbnail: a frame of it, a JPEG of 320 px at most */
  g_assert_cmpint (m->thumb.id, !=, 0);
  g_assert_true (g_file_test (m->thumb.path, G_FILE_TEST_EXISTS));
  g_assert_true (vg_probe_picture (m->thumb.path, &w, &h));
  g_assert_cmpint (MAX (w, h), <=, 320);
  g_assert_cmpint (w * 360, ==, h * 640);
}

static void
check_audio (void)
{
  g_autofree char *song = tagged_song ();
  g_autofree char *pick = g_strconcat ("chatpage:pick:audio:", song, NULL);
  guint sent = seen.sent->len;
  VgMessage *m;

  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  shot ("audio");
  step ("attach:send");
  WAIT_FOR (seen.sent->len > sent, 30);
  m = last_sent ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_AUDIO);
  g_assert_cmpint (m->duration, ==, 3);
  g_assert_cmpstr (m->file_name, ==, "Test Band – Test Song");
}

static void
check_document (void)
{
  g_autofree char *notes = home_file ("Documents", "notes.txt");
  g_autofree char *pick = g_strconcat ("chatpage:pick:file:", notes, NULL);
  guint sent = seen.sent->len;
  VgMessage *m;

  g_assert_true (g_file_set_contents (notes, "A list of things to take.\n", -1, NULL));
  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  step ("attach:caption:the list");
  step ("attach:send");
  WAIT_FOR (seen.sent->len > sent, 30);
  m = last_sent ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_DOCUMENT);
  g_assert_cmpstr (m->file_name, ==, "notes.txt");
  g_assert_cmpstr (m->text.text, ==, "the list");
}

static void
check_cancel (const char *big)
{
  g_autofree char *pick = g_strconcat ("chatpage:pick:media:", big, NULL);
  guint pending = seen.pending->len, sent = seen.sent->len;
  gint64 id;
  const VgFileInfo *f;

  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  step ("attach:send");
  WAIT_FOR (seen.pending->len > pending, 10);
  id = ((VgMessage *) seen.pending->pdata[pending])->id;
  /* part way up (3 MB at 150 kB/s): then cancelled, as its ring's X does */
  WAIT_FOR ((f = vg_store_get_file (vg_app ()->store, ((VgMessage *) seen.pending->pdata[pending])->file.id)) &&
            f->uploaded > 0, 10);
  step ("chatpage:cancel:0");
  WAIT_FOR (was_deleted (id), 10);
  /* and never sent */
  pump (2500);
  g_assert_cmpuint (seen.sent->len, ==, sent);
}

static void
check_retry (const char *failing)
{
  g_autofree char *pick = g_strconcat ("chatpage:pick:media:", failing, NULL);
  guint failed = seen.failed->len, sent = seen.sent->len, pending;
  VgMessage *m;

  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  step ("attach:send");
  WAIT_FOR (seen.failed->len > failed, 20);
  m = seen.failed->pdata[failed];
  g_assert_true (m->failed);
  g_assert_cmpstr (m->send_error, ==, "Upload failed");
  g_assert_cmpuint (seen.sent->len, ==, sent);
  /* sent again, as its bubble's button does: the failed one goes, a new one is sent */
  pending = seen.pending->len;
  step ("chatpage:retry:0");
  WAIT_FOR (was_deleted (m->id), 10);
  WAIT_FOR (seen.pending->len > pending, 10);
  WAIT_FOR (seen.sent->len > sent, 20);
  g_assert_cmpint (last_sent ()->kind, ==, VG_CONTENT_PHOTO);
  g_assert_cmpint (last_sent ()->width, ==, 90);
}

static void
check_too_large (void)
{
  g_autofree char *huge = home_file ("Documents", "huge.bin");
  g_autofree char *pick = g_strconcat ("chatpage:pick:file:", huge, NULL);
  guint sent = seen.sent->len, pending = seen.pending->len;
  VgAttachState st;
  int fd;

  /* 2.1 GB, sparse: over the 2000 MiB a file may be (the account is not Premium) */
  g_assert_cmpint (vg_attach_limit (), ==, 4000 * 524288LL);
  fd = g_open (huge, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  g_assert_cmpint (fd, >=, 0);
  g_assert_cmpint (ftruncate (fd, 2100LL * 1000 * 1000), ==, 0);
  close (fd);
  step (pick);
  WAIT_FOR (vg_attach_get_state (window, &st) && strstr (st.note, "Too large")
            ? (vg_attach_state_clear (&st), TRUE) : (vg_attach_state_clear (&st), FALSE), 20);
  g_assert_true (vg_attach_get_state (window, &st));
  g_assert_false (st.can_send);
  g_assert_nonnull (strstr (st.note, "Telegram takes files up to"));
  vg_attach_state_clear (&st);
  /* Send cannot be pressed */
  g_assert_cmpint (vg_window_step (window, "attach:send", NULL, NULL), ==, 0);
  step ("attach:close");
  pump (1500);
  g_assert_cmpuint (seen.sent->len, ==, sent);
  g_assert_cmpuint (seen.pending->len, ==, pending);
  g_unlink (huge);
}

static void
check_single (const char *photo)
{
  VgAttachState st;
  guint pending = seen.pending->len, sent = seen.sent->len;
  VgMessage *m;

  step ("chatpage:attach:gallery");
  WAIT_FOR (vg_attach_get_state (window, &st) && st.items == 4
            ? (vg_attach_state_clear (&st), TRUE) : (vg_attach_state_clear (&st), FALSE), 20);
  g_assert_true (vg_attach_get_state (window, &st));
  g_assert_cmpstr (st.paths[2], ==, photo);
  vg_attach_state_clear (&st);
  step ("attach:select:2");
  step ("attach:send");
  WAIT_FOR (!sheet_open (), 10);
  WAIT_FOR (seen.sent->len > sent, 30);
  g_assert_cmpuint (seen.pending->len, ==, pending + 1);
  m = last_sent ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_PHOTO);
  g_assert_cmpint (m->album_id, ==, 0);
  g_assert_cmpint (m->width, ==, 2560);
  g_assert_cmpint (m->height, ==, 1440);
}

/* a photo of 9000 x 1200, over the 10000 px Telegram's photos may have in their sides: sent as a file */
static void
check_as_document (void)
{
  g_autofree char *wide = home_file ("Downloads", "panorama.png");
  g_autofree char *pick = g_strconcat ("chatpage:pick:media:", wide, NULL);
  g_autoptr (GdkPixbuf) pixbuf = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, 9000, 1200);
  guint sent = seen.sent->len;
  VgMessage *m;

  gdk_pixbuf_fill (pixbuf, 0x4080c0ff);
  g_assert_true (gdk_pixbuf_save (pixbuf, wide, "png", NULL, NULL));
  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  step ("attach:send");
  WAIT_FOR (seen.sent->len > sent, 30);
  m = last_sent ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_DOCUMENT);
  g_assert_cmpstr (m->file_name, ==, "panorama.png");
}

static void
check_reply (void)
{
  g_autofree char *notes = home_file ("Documents", "reply.txt");
  g_autofree char *pick = g_strconcat ("chatpage:pick:file:", notes, NULL);
  guint sent = seen.sent->len;
  gint64 to = last_sent ()->id;
  VgMessage *m;

  g_assert_true (g_file_set_contents (notes, "In answer.\n", -1, NULL));
  /* a reply to the chat's newest message: the file sent last */
  step ("chatpage:reply");
  step (pick);
  WAIT_FOR (sheet_ready (), 20);
  step ("attach:send");
  WAIT_FOR (seen.sent->len > sent, 30);
  m = last_sent ();
  g_assert_cmpint (m->kind, ==, VG_CONTENT_DOCUMENT);
  g_assert_cmpstr (m->file_name, ==, "reply.txt");
  g_assert_cmpint (m->reply_to_id, ==, to);
}

/* ---- the fake backend as strict as TDLib ---- */

static char *refused;

static void
on_refused (VgEvent *answer, gpointer owner)
{
  g_free (refused);
  refused = g_strdup (g_str_equal (answer->type, "error") ? answer->text : answer->type);
}

/* a photo for the private chat: its InputFile as `shape` says (old: the file straight in the content, as the app sent
 * it before; empty: an inputFileLocal without a path; none: no InputFile) */
static void
send_photo (const char *path, const char *shape)
{
  JsonObject *req = vg_req ("sendMessage");
  JsonObject *content = vg_req_child (req, "input_message_content", "inputMessagePhoto");

  json_object_set_int_member (req, "chat_id", g_ascii_strtoll (PRIVATE_CHAT, NULL, 10));
  if (g_str_equal (shape, "old"))
    json_object_set_string_member (vg_req_child (content, "photo", "inputFileLocal"), "path", path);
  else
    {
      JsonObject *media = vg_req_child (content, "photo", "inputPhoto");

      if (g_str_equal (shape, "empty"))
        json_object_set_string_member (vg_req_child (media, "photo", "inputFileLocal"), "path", "");
      else if (g_str_equal (shape, "right"))
        json_object_set_string_member (vg_req_child (media, "photo", "inputFileLocal"), "path", path);
      json_object_set_int_member (media, "width", 1200);
      json_object_set_int_member (media, "height", 900);
    }
  g_clear_pointer (&refused, g_free);
  vg_td_send (vg_app ()->td, req, on_refused, NULL);
  WAIT_FOR (refused, 10);
}

static void
check_strict (const char *photo)
{
  guint sent = seen.sent->len;

  journal = g_string_new (NULL);
  send_photo (photo, "old");
  g_assert_cmpstr (refused, ==, "InputFile is not specified");
  g_assert_nonnull (strstr (journal->str, "[td] sendMessage{input_message_content:inputMessagePhoto{photo:"
                                          "inputFileLocal}}: error 400: InputFile is not specified\n"));
  send_photo (photo, "empty");
  g_assert_cmpstr (refused, ==, "InputFile is not specified");
  g_assert_nonnull (strstr (journal->str, "inputMessagePhoto{photo:inputPhoto{photo:inputFileLocal}}}: error 400"));
  send_photo (photo, "none");
  g_assert_cmpstr (refused, ==, "InputFile is not specified");
  /* no path, no file name in the journal */
  g_assert_null (strstr (journal->str, "/"));
  g_assert_null (strstr (journal->str, "IMG_"));
  /* and the right shape is taken */
  send_photo (photo, "right");
  g_assert_cmpstr (refused, ==, "message");
  WAIT_FOR (seen.sent->len > sent, 30);
  g_assert_cmpint (last_sent ()->kind, ==, VG_CONTENT_PHOTO);
  g_string_free (journal, TRUE);
  journal = NULL;
  g_clear_pointer (&refused, g_free);
}

static void
on_activate (GApplication *app)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  g_autofree char *video = NULL, *screenshot = NULL, *photo = NULL, *old_video = NULL, *failing = NULL;
  g_autofree char *hidden = NULL, *half = NULL, *text = NULL;
  VgStore *store;

  samples = g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR");
  if (!samples || !*samples)
    {
      g_print ("attach: skipped: no samples (GStreamer's gst-launch-1.0 makes them)\n");
      return 77;
    }
  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  gst_init (NULL, NULL);
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");

  /* the device's photos and videos: the Camera's, a screenshot, an older video, and those left out */
  video = put ("video-h264.mp4", "Videos/Camera", "VID_20261222_101500.mp4", 10);
  screenshot = put ("photo-1200x900.png", "Pictures/Screenshots", "Screenshot from 2026-12-22.png", 50);
  photo = put ("photo-2560x1440.jpg", "Pictures/Camera", "IMG_20261222_100000.jpg", 100);
  old_video = put ("video-1080.mp4", "Videos", "holiday.mp4", 200);
  hidden = put ("photo-tiny-90.jpg", "Pictures", ".hidden.jpg", 5);
  half = put ("photo-tiny-90.jpg", "Pictures/Camera", ".pending-IMG_1.jpg", 1);
  text = home_file ("Pictures", "notes.txt");
  g_assert_true (g_file_set_contents (text, "not a picture\n", -1, NULL));
  /* one that fails half way (the fake's "fail"), not in the gallery's folders */
  failing = put ("photo-tiny-90.jpg", "Downloads", "upload-fail.jpg", 300);

  app = gtk_application_new ("vibeos.VibeGramAttachTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  store = vg_app ()->store;
  seen.pending = g_ptr_array_new_with_free_func (g_object_unref);
  seen.sent = g_ptr_array_new_with_free_func (g_object_unref);
  seen.failed = g_ptr_array_new_with_free_func (g_object_unref);
  seen.deleted = g_array_new (FALSE, FALSE, sizeof (gint64));
  g_signal_connect (store, "new-message", G_CALLBACK (on_new_message), NULL);
  g_signal_connect (store, "message-sent", G_CALLBACK (on_sent), NULL);
  g_signal_connect (store, "messages-deleted", G_CALLBACK (on_deleted), NULL);
  g_signal_connect (store, "file-changed", G_CALLBACK (on_file), NULL);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1000);

  check_button ();
  check_menu ();
  check_gallery (video, screenshot, photo, old_video);
  check_video (video);
  check_audio ();
  check_document ();
  check_cancel (old_video);
  check_retry (failing);
  check_too_large ();
  check_single (photo);
  check_as_document ();
  check_reply ();
  check_strict (photo);

  pump (500);
  g_assert_cmpuint (warnings, ==, 0);
  g_print ("attach: %u sent, %u failed and sent again, %u progress updates\n", seen.sent->len, seen.failed->len,
           seen.progress);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
