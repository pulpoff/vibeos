/* Files received in a chat (vg-files.h) in the app on a headless weston (run-ui.sh) on the fake backend, whose media
 * chat has four files at its end, downloaded at VIBEGRAM_FAKE_RATE (150 kB/s with the samples):
 *   each file's type icon by its name (a PDF's, an archive's, a Word document's, a text's), and a name made free in
 *   a folder ("notes (1).txt");
 *   a download from the file's bubble into TDLib's list of downloads: a tap starts it, a tap pauses it (it stays
 *   where it was), a tap goes on;
 *   one cancelled: out of the list, nothing of it kept;
 *   one downloaded, saved to Downloads (twice: the second under a free name) and saved as a path the file dialog
 *   would give, the copies the file's bytes;
 *   Save to Downloads of one not downloaded: it downloads, then the copy is made;
 *   one forwarded to a private chat, picked in the forward sheet by a search of its name: there with its origin;
 *   two files picked at once and sent, each a message;
 *   then the app ends with one download paused and one under way, and starts again (the test runs itself again,
 *   VIBEGRAM_TEST_PHASE=2): the one under way goes on by itself and ends, the paused one is still paused with what
 *   it had, and goes on from its bubble to its end;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of the files' bubbles, of a message's menu and of the forward sheet. */
#include "vg-app.h"
#include "vg-attach.h"
#include "vg-files.h"
#include "vg-forward.h"
#include "vg-pages.h"
#include "vg-window.h"

#include <glib/gstdio.h>
#include <string.h>
#include <vibeos.h>

#define MEDIA_CHAT   "-1000000000508"   /* the fake backend's 9th chat: a channel, with the samples */
#define PRIVATE_CHAT "2000002"          /* Clara Novak */

/* the media chat's files, newest first (vg-fake-td.c's sample_list) */
enum { NOTES, LETTER, MANUAL, ZIP };

static GtkWidget *window;
static guint warnings;
static const char *samples;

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
  file = g_strdup_printf ("files-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("files: %s\n", path);
}

static void
on_activate (GApplication *app)
{
}

static void
start_app (GtkApplication **app)
{
  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  *app = gtk_application_new ("vibeos.VibeGramFilesTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (*app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (*app), NULL, NULL));
  vg_app_setup (*app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);
}

static void
end_app (void)
{
  pump (500);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
}

/* the Nth newest file of the chat open */
static VgMessage *
file_message (int n)
{
  GtkWidget *page = vg_window_get_chat_page (window);

  return page ? vg_chat_page_get_file (page, n) : NULL;
}

static VgFileState
state_of (int n, double *progress)
{
  VgMessage *m = file_message (n);

  g_assert_nonnull (m);
  return vg_files_state (m, progress);
}

static gint64
downloaded (int n)
{
  VgMessage *m = file_message (n);
  const VgFileInfo *f = vg_store_get_file (vg_app ()->store, m->file.id);

  return f ? f->downloaded : m->file.downloaded;
}

static gboolean
listed (int n, gboolean *paused)
{
  return vg_store_get_download (vg_app ()->store, file_message (n)->file.id, paused);
}

static char *
chat_step (const char *what, int n, const char *rest)
{
  return g_strdup_printf ("chatpage:%s:%d%s%s", what, n, rest ? ":" : "", rest ? rest : "");
}

static void
file_step (const char *what, int n)
{
  g_autofree char *s = chat_step (what, n, NULL);

  step (s);
}

/* the file at `path` has the bytes of the sample `sample` */
static gboolean
same_as_sample (const char *path, const char *sample)
{
  g_autofree char *from = g_build_filename (samples, sample, NULL), *a = NULL, *b = NULL;
  gsize la = 0, lb = 0;

  if (!g_file_get_contents (path, &a, &la, NULL) || !g_file_get_contents (from, &b, &lb, NULL))
    return FALSE;
  return la == lb && memcmp (a, b, la) == 0;
}

static void
check_names (void)
{
  g_autofree char *dir = g_build_filename (g_get_home_dir (), "names", NULL);
  g_autofree char *taken = g_build_filename (dir, "notes.txt", NULL), *free_path = NULL, *hidden = NULL;
  g_autofree char *odd = NULL;

  g_assert_cmpstr (vg_files_type_icon ("Manual.pdf", NULL), ==, "vg-file-pdf-symbolic");
  g_assert_cmpstr (vg_files_type_icon ("Project files.ZIP", NULL), ==, "vg-file-zipper-symbolic");
  g_assert_cmpstr (vg_files_type_icon ("Letter.docx", NULL), ==, "vg-file-word-symbolic");
  g_assert_cmpstr (vg_files_type_icon ("notes.txt", NULL), ==, "vg-file-lines-symbolic");
  g_assert_cmpstr (vg_files_type_icon ("noname", "video/mp4"), ==, "vg-file-video-symbolic");
  g_assert_cmpstr (vg_files_type_icon ("archive.unknown", NULL), ==, "vg-file-symbolic");
  {
    g_autofree char *label = vg_files_type_label ("Manual.pdf"), *none = vg_files_type_label ("README");

    g_assert_cmpstr (label, ==, "PDF");
    g_assert_null (none);
  }
  g_mkdir_with_parents (dir, 0700);
  g_assert_true (g_file_set_contents (taken, "x", -1, NULL));
  free_path = vg_files_unique_path (dir, "notes.txt");
  g_assert_true (g_str_has_suffix (free_path, "/notes (1).txt"));
  hidden = vg_files_unique_path (dir, ".profile");
  g_assert_true (g_str_has_suffix (hidden, "/.profile"));
  /* a name with a folder in it keeps only its own */
  odd = vg_files_unique_path (dir, "../../etc/passwd");
  g_assert_true (g_str_has_prefix (odd, dir));
  g_assert_true (g_str_has_suffix (odd, "/passwd"));
}

/* a tap starts a download, a tap pauses it, a tap goes on */
static gint64
check_pause_resume (void)
{
  gboolean paused = FALSE;
  gint64 at;

  g_assert_cmpint (state_of (ZIP, NULL), ==, VG_FILE_REMOTE);
  file_step ("file", ZIP);
  WAIT_FOR (state_of (ZIP, NULL) == VG_FILE_DOWNLOADING && downloaded (ZIP) > 0, 10);
  g_assert_true (listed (ZIP, &paused));
  g_assert_false (paused);
  shot ("downloading");
  file_step ("file", ZIP);
  WAIT_FOR (state_of (ZIP, NULL) == VG_FILE_PAUSED, 5);
  g_assert_true (listed (ZIP, &paused));
  g_assert_true (paused);
  pump (300);
  at = downloaded (ZIP);
  pump (700);
  g_assert_cmpint (downloaded (ZIP), ==, at);
  shot ("paused");
  file_step ("file", ZIP);
  WAIT_FOR (state_of (ZIP, NULL) == VG_FILE_DOWNLOADING && downloaded (ZIP) > at, 10);
  /* paused again, from its menu's Pause download, for the restart */
  file_step ("pause", ZIP);
  WAIT_FOR (state_of (ZIP, NULL) == VG_FILE_PAUSED, 5);
  pump (300);
  g_assert_cmpint (state_of (ZIP, NULL), ==, VG_FILE_PAUSED);
  g_assert_cmpint (downloaded (ZIP), <, file_message (ZIP)->file.size);
  g_print ("files: paused at %" G_GINT64_FORMAT " of %" G_GINT64_FORMAT " bytes\n", downloaded (ZIP),
           file_message (ZIP)->file.size);
  return downloaded (ZIP);
}

static void
check_cancel (void)
{
  gboolean paused;

  file_step ("download", LETTER);
  WAIT_FOR (downloaded (LETTER) > 0, 10);
  file_step ("cancelfile", LETTER);
  WAIT_FOR (state_of (LETTER, NULL) == VG_FILE_REMOTE && downloaded (LETTER) == 0, 5);
  g_assert_false (listed (LETTER, &paused));
}

static void
check_save (void)
{
  g_autofree char *dir = vg_files_downloads_dir ();
  g_autofree char *first = g_build_filename (dir, "notes.txt", NULL);
  g_autofree char *second = g_build_filename (dir, "notes (1).txt", NULL);
  g_autofree char *elsewhere = g_build_filename (g_get_home_dir (), "Documents", "my notes.txt", NULL);
  g_autofree char *letter = g_build_filename (dir, "Letter.docx", NULL);
  g_autofree char *save_as = NULL;

  /* the small one: here at once, opened from then on rather than downloaded */
  file_step ("file", NOTES);
  WAIT_FOR (state_of (NOTES, NULL) == VG_FILE_DONE, 10);
  shot ("done");
  file_step ("save", NOTES);
  WAIT_FOR (same_as_sample (first, "photo-tiny-90.jpg"), 10);
  file_step ("save", NOTES);
  WAIT_FOR (same_as_sample (second, "photo-tiny-90.jpg"), 10);
  g_mkdir_with_parents (g_path_get_dirname (elsewhere), 0700);
  save_as = chat_step ("saveas", NOTES, elsewhere);
  step (save_as);
  WAIT_FOR (same_as_sample (elsewhere, "photo-tiny-90.jpg"), 10);

  /* one not downloaded (the cancelled one): it downloads first, then the copy is made */
  g_assert_cmpint (state_of (LETTER, NULL), ==, VG_FILE_REMOTE);
  file_step ("save", LETTER);
  g_assert_cmpuint (vg_files_pending_saves (), ==, 1);
  WAIT_FOR (state_of (LETTER, NULL) == VG_FILE_DOWNLOADING, 5);
  WAIT_FOR (same_as_sample (letter, "photo-1200x900.png"), 20);
  g_assert_cmpuint (vg_files_pending_saves (), ==, 0);
  g_assert_cmpint (state_of (LETTER, NULL), ==, VG_FILE_DONE);
}

static void
check_forward (void)
{
  VgChat *to = vg_store_get_chat (vg_app ()->store, g_ascii_strtoll (PRIVATE_CHAT, NULL, 10));
  gint64 before;

  g_assert_nonnull (to);
  before = to->last_message ? to->last_message->id : 0;
  step ("chatpage:msgmenu:0");
  shot ("menu");
  step ("dismiss");
  file_step ("forward", NOTES);
  WAIT_FOR (vg_forward_count (window) > 1, 5);
  step ("forward:search:clara nov");
  WAIT_FOR (vg_forward_count (window) >= 1, 5);
  shot ("forward");
  step ("forward:chat:" PRIVATE_CHAT);
  WAIT_FOR (vg_forward_count (window) < 0, 5);
  WAIT_FOR (to->last_message && to->last_message->id != before, 10);
  g_assert_cmpint (to->last_message->kind, ==, VG_CONTENT_DOCUMENT);
  g_assert_cmpstr (to->last_message->file_name, ==, "notes.txt");
  g_assert_cmpint (to->last_message->origin, !=, VG_ORIGIN_NONE);
  g_assert_true (to->last_message->outgoing);
}

static guint documents_sent;

static void
on_sent (VgStore *store, VgMessage *m, gint64 old_id, gpointer data)
{
  if (!m->failed && m->kind == VG_CONTENT_DOCUMENT)
    documents_sent++;
}

/* two files picked at once: each a message */
static void
check_send_several (void)
{
  g_autofree char *a = g_build_filename (g_get_home_dir (), "Documents", "first.txt", NULL);
  g_autofree char *b = g_build_filename (g_get_home_dir (), "Documents", "second.csv", NULL);
  g_autofree char *pick = g_strdup_printf ("chatpage:pick:file:%s,%s", a, b);
  VgAttachState state;

  g_assert_true (g_file_set_contents (a, "one\n", -1, NULL));
  g_assert_true (g_file_set_contents (b, "a,b\n1,2\n", -1, NULL));
  step ("chat:id=" PRIVATE_CHAT);
  WAIT_FOR (vg_chat_page_can_attach (vg_window_get_chat_page (window)), 10);
  step (pick);
  WAIT_FOR (vg_attach_get_state (window, &state) && state.items == 2 && state.can_send, 10);
  vg_attach_state_clear (&state);
  step ("attach:send");
  WAIT_FOR (documents_sent >= 2, 20);
}

static int
phase_one (char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  g_auto (GStrv) env = NULL;
  g_autofree char *zip = NULL, *manual = NULL;
  g_autoptr (GError) error = NULL;
  int zip_id, manual_id, status = 0;
  gint64 zip_at;

  start_app (&app);
  g_signal_connect (vg_app ()->store, "message-sent", G_CALLBACK (on_sent), NULL);
  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (800);

  check_names ();
  step ("chat:id=" MEDIA_CHAT);
  WAIT_FOR (file_message (ZIP) != NULL, 10);
  pump (500);
  shot ("chat");
  g_assert_cmpstr (file_message (ZIP)->file_name, ==, "Project files.zip");
  g_assert_cmpstr (file_message (NOTES)->file_name, ==, "notes.txt");

  zip_at = check_pause_resume ();
  check_cancel ();
  check_save ();
  check_forward ();

  /* the manual's download under way as the app ends */
  step ("chat:id=" MEDIA_CHAT);
  WAIT_FOR (file_message (MANUAL) != NULL, 10);
  zip_id = file_message (ZIP)->file.id;
  manual_id = file_message (MANUAL)->file.id;
  check_send_several ();
  step ("chat:id=" MEDIA_CHAT);
  WAIT_FOR (file_message (MANUAL) != NULL, 10);
  g_assert_cmpint (state_of (MANUAL, NULL), ==, VG_FILE_REMOTE);
  file_step ("file", MANUAL);
  WAIT_FOR (downloaded (MANUAL) > 0, 10);
  g_assert_cmpint (state_of (MANUAL, NULL), ==, VG_FILE_DOWNLOADING);
  g_assert_cmpint (downloaded (ZIP), ==, zip_at);

  g_assert_cmpuint (warnings, ==, 0);
  end_app ();

  /* the app again, in a process of its own, with the same home and the fake's same folders */
  env = g_get_environ ();
  env = g_environ_setenv (env, "VIBEGRAM_TEST_PHASE", "2", TRUE);
  zip = g_strdup_printf ("%d:%" G_GINT64_FORMAT, zip_id, zip_at);
  manual = g_strdup_printf ("%d", manual_id);
  env = g_environ_setenv (env, "VIBEGRAM_TEST_ZIP", zip, TRUE);
  env = g_environ_setenv (env, "VIBEGRAM_TEST_MANUAL", manual, TRUE);
  g_print ("files: the app ends with a download paused and one under way, and starts again\n");
  if (!g_spawn_sync (NULL, (char *[]) { argv[0], NULL }, env, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status,
                     &error))
    g_error ("The second run did not start: %s", error->message);
  if (!g_spawn_check_wait_status (status, &error))
    g_error ("The second run failed: %s", error->message);
  g_print ("files: %u documents sent; a download resumed after the restart, a paused one resumed by hand\n",
           documents_sent);
  return 0;
}

static int
phase_two (void)
{
  g_autoptr (GtkApplication) app = NULL;
  g_auto (GStrv) zip = g_strsplit (g_getenv ("VIBEGRAM_TEST_ZIP"), ":", 2);
  int zip_id = atoi (zip[0]), manual_id = atoi (g_getenv ("VIBEGRAM_TEST_MANUAL"));
  gint64 zip_at = g_ascii_strtoll (zip[1], NULL, 10);
  VgStore *store;
  gboolean paused = FALSE;

  start_app (&app);
  store = vg_app ()->store;
  /* signed in from before */
  step ("ready");
  /* the list as TDLib kept it: the zip paused, the manual not */
  WAIT_FOR (vg_store_get_download (store, zip_id, &paused) && paused, 10);
  WAIT_FOR (vg_store_get_download (store, manual_id, &paused) && !paused, 10);
  /* the manual's download went on by itself, to its end */
  WAIT_FOR (vg_store_get_file (store, manual_id) && vg_store_get_file (store, manual_id)->complete, 30);

  step ("chat:id=" MEDIA_CHAT);
  WAIT_FOR (file_message (ZIP) != NULL, 10);
  pump (500);
  g_assert_cmpint (file_message (ZIP)->file.id, ==, zip_id);
  g_assert_cmpint (state_of (MANUAL, NULL), ==, VG_FILE_DONE);
  g_assert_cmpint (state_of (ZIP, NULL), ==, VG_FILE_PAUSED);
  g_assert_cmpint (downloaded (ZIP), ==, zip_at);
  pump (600);
  g_assert_cmpint (downloaded (ZIP), ==, zip_at);
  shot ("restarted");
  file_step ("file", ZIP);
  WAIT_FOR (state_of (ZIP, NULL) == VG_FILE_DONE, 30);
  g_assert_false (vg_store_get_download (store, zip_id, &paused) && paused);
  g_assert_cmpuint (warnings, ==, 0);
  end_app ();
  return 0;
}

int
main (int argc, char **argv)
{
  samples = g_getenv ("VIBEGRAM_FAKE_MEDIA_DIR");
  if (!samples || !*samples)
    {
      g_print ("files: skipped: no samples (GStreamer's gst-launch-1.0 makes them)\n");
      return 77;
    }
  if (g_strcmp0 (g_getenv ("VIBEGRAM_TEST_PHASE"), "2") == 0)
    return phase_two ();
  return phase_one (argv);
}
