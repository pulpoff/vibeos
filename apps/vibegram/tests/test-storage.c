/* Settings > Storage and Automatic download (vg-storage.h) in the app on a headless weston (run-ui.sh) on the fake
 * backend, on Wi-Fi (VIBEGRAM_METERED=0):
 *   the keys as optimizeStorage's parameters, and the requests made of them;
 *   the defaults (2 GB, a week; photos in private chats and groups on Wi-Fi, private chats on mobile data; videos and
 *   files never) and what they allow;
 *   scrolling a busy channel with them: what is downloaded (previews only, no photo, video, voice or file), against a
 *   group's scroll (its photos download);
 *   the runs on the fake: the use, by kind; an automatic run (nothing young goes; a file not opened for 8 days does,
 *   a thumbnail too, a part file too); Clear cache (all but thumbnails, avatars and stickers, the size freed);
 *   the settings' groups, their pickers and the limit's slider, without a warning.
 * With VIBEGRAM_TEST_SHOTS=DIR, a picture of the Storage group: DIR/storage-settings.png. */
#include "vg-app.h"
#include "vg-storage.h"
#include "vg-window.h"

#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <utime.h>
#include <vibeos.h>

static GtkWidget *window;
static guint warnings;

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

static void
until (gboolean *done, guint seconds)
{
  gint64 end = g_get_monotonic_time () + seconds * G_USEC_PER_SEC;

  while (!*done)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (20);
    }
}

static void
on_scrolled (gpointer data)
{
  *(gboolean *) data = TRUE;
}

static void
scroll_chat (double seconds, double speed)
{
  g_autofree char *what = g_strdup_printf ("scroll:chat:%g:%g", seconds, speed);
  gboolean done = FALSE;
  int r = vg_window_step (window, what, on_scrolled, &done);

  if (r == -1)
    until (&done, (guint) seconds + 30);
  /* the pictures asked for at the end of it, downloaded */
  pump (1500);
}

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  pump (900);
  g_assert_cmpuint (warnings, ==, 0);
  if (!dir || !*dir)
    return;
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("storage-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("storage: %s\n", path);
}

/* ---- the fake's files: fake-KIND-SEED.EXT (kinds as fake/vg-fake-td.c's F_*) ---- */

enum { F_AVATAR = 1, F_PHOTO, F_STICKER, F_VOICE, F_DOCUMENT, F_THUMB, F_MEMBER_AVATAR, F_SAMPLE, N_KINDS };

static const char *const kind_names[N_KINDS] = {
  "?", "avatars", "photos", "stickers", "voice notes", "files/videos", "thumbnails", "member avatars", "media samples",
};

typedef struct {
  guint  count[N_KINDS];
  gint64 bytes[N_KINDS];
  guint  parts;
  gint64 total, parts_bytes;
} Files;

static const char *
files_dir (void)
{
  return g_getenv ("VIBEGRAM_FAKE_DIR");
}

static Files
count_files (void)
{
  Files f = { 0 };
  GDir *dir = g_dir_open (files_dir (), 0, NULL);
  const char *name;

  while (dir && (name = g_dir_read_name (dir)))
    {
      g_autofree char *path = g_build_filename (files_dir (), name, NULL);
      gboolean part = g_str_has_prefix (name, "part-");
      int kind = 0;
      unsigned seed;
      GStatBuf st;

      if (sscanf (name, part ? "part-%d-%u." : "fake-%d-%u.", &kind, &seed) != 2 || g_stat (path, &st) != 0)
        continue;
      if (part)
        {
          f.parts++;
          f.parts_bytes += st.st_size;
          continue;
        }
      kind = CLAMP (kind, 0, N_KINDS - 1);
      f.count[kind]++;
      f.bytes[kind] += st.st_size;
      f.total += st.st_size;
    }
  if (dir)
    g_dir_close (dir);
  return f;
}

static void
print_growth (const char *what, const Files *before, const Files *after)
{
  g_print ("storage: %s: %" G_GINT64_FORMAT " bytes before, %" G_GINT64_FORMAT " after (+%" G_GINT64_FORMAT ")\n",
           what, before->total, after->total, after->total - before->total);
  for (int k = 1; k < N_KINDS; k++)
    if (after->count[k] != before->count[k] || after->bytes[k] != before->bytes[k])
      g_print ("storage:   %-15s +%u files, +%" G_GINT64_FORMAT " bytes\n", kind_names[k],
               after->count[k] - before->count[k], after->bytes[k] - before->bytes[k]);
}

/* a file's last opening and change set `days` ago */
static void
age (const char *name, int days)
{
  g_autofree char *path = g_build_filename (files_dir (), name, NULL);
  struct utimbuf times;

  times.actime = times.modtime = time (NULL) - days * 86400;
  g_assert_cmpint (utime (path, &times), ==, 0);
}

/* the first file of `kind` here, by name */
static char *
first_of (int kind)
{
  GDir *dir = g_dir_open (files_dir (), 0, NULL);
  g_autofree char *prefix = g_strdup_printf ("fake-%d-", kind);
  const char *name;
  char *found = NULL;

  while (dir && !found && (name = g_dir_read_name (dir)))
    if (g_str_has_prefix (name, prefix))
      found = g_strdup (name);
  if (dir)
    g_dir_close (dir);
  return found;
}

static gboolean
exists (const char *name)
{
  g_autofree char *path = g_build_filename (files_dir (), name, NULL);

  return g_file_test (path, G_FILE_TEST_EXISTS);
}

/* ---- the keys as optimizeStorage's parameters ---- */

static void
check_mapping (void)
{
  VgStorageParams p;
  gint64 held[] = { -1000000000508LL, 2000001 };
  JsonObject *req;
  JsonArray *a;

  vg_storage_params (2, "1-week", &p);
  g_assert_cmpint (p.size, ==, G_GINT64_CONSTANT (2000000000));
  g_assert_cmpint (p.ttl, ==, 7 * 86400);
  g_assert_cmpint (p.immunity_delay, ==, 3600);
  vg_storage_params (10, "forever", &p);
  g_assert_cmpint (p.size, ==, G_GINT64_CONSTANT (10000000000));
  /* never: not -1, which TDLib reads as its 23 hours */
  g_assert_cmpint (p.ttl, ==, G_MAXINT32);
  vg_storage_params (0, "3-days", &p);
  g_assert_cmpint (p.size, ==, G_GINT64_CONSTANT (1000000000));
  g_assert_cmpint (p.ttl, ==, 3 * 86400);
  vg_storage_params (99, "1-month", &p);
  g_assert_cmpint (p.size, ==, G_GINT64_CONSTANT (10000000000));
  g_assert_cmpint (p.ttl, ==, 30 * 86400);
  vg_storage_params (3, "3-months", &p);
  g_assert_cmpint (p.ttl, ==, 90 * 86400);
  g_assert_cmpint (vg_storage_keep_seconds ("soon"), ==, 7 * 86400);
  g_assert_cmpint (vg_storage_keep_seconds (NULL), ==, 7 * 86400);

  /* the automatic run's media request */
  vg_storage_params (2, "1-week", &p);
  req = vg_storage_optimize_request (&p, FALSE, held, G_N_ELEMENTS (held), FALSE);
  g_assert_cmpstr (json_object_get_string_member (req, "@type"), ==, "optimizeStorage");
  g_assert_cmpint (json_object_get_int_member (req, "size"), ==, G_GINT64_CONSTANT (2000000000));
  g_assert_cmpint (json_object_get_int_member (req, "ttl"), ==, 7 * 86400);
  g_assert_cmpint (json_object_get_int_member (req, "count"), ==, -1);
  g_assert_cmpint (json_object_get_int_member (req, "immunity_delay"), ==, 3600);
  g_assert_cmpuint (json_array_get_length (json_object_get_array_member (req, "file_types")), ==, 0);
  g_assert_cmpuint (json_array_get_length (json_object_get_array_member (req, "chat_ids")), ==, 0);
  a = json_object_get_array_member (req, "exclude_chat_ids");
  g_assert_cmpuint (json_array_get_length (a), ==, 2);
  g_assert_cmpint (json_array_get_int_element (a, 0), ==, -1000000000508LL);
  g_assert_cmpint (json_array_get_int_element (a, 1), ==, 2000001);
  g_assert_false (json_object_get_boolean_member (req, "return_deleted_file_statistics"));
  g_assert_cmpint (json_object_get_int_member (req, "chat_limit"), ==, 0);
  json_object_unref (req);

  /* its second request: thumbnails, avatars and stickers, a tenth of the limit */
  req = vg_storage_optimize_request (&p, TRUE, NULL, 0, FALSE);
  g_assert_cmpint (json_object_get_int_member (req, "size"), ==, G_GINT64_CONSTANT (200000000));
  a = json_object_get_array_member (req, "file_types");
  g_assert_cmpuint (json_array_get_length (a), ==, 3);
  g_assert_cmpstr (json_object_get_string_member (json_array_get_object_element (a, 0), "@type"), ==,
                   "fileTypeThumbnail");
  g_assert_cmpstr (json_object_get_string_member (json_array_get_object_element (a, 1), "@type"), ==,
                   "fileTypeProfilePhoto");
  g_assert_cmpstr (json_object_get_string_member (json_array_get_object_element (a, 2), "@type"), ==,
                   "fileTypeSticker");
  json_object_unref (req);

  /* Clear cache's */
  vg_storage_clear_params (&p);
  req = vg_storage_optimize_request (&p, FALSE, NULL, 0, TRUE);
  g_assert_cmpint (json_object_get_int_member (req, "size"), ==, 0);
  g_assert_cmpint (json_object_get_int_member (req, "ttl"), ==, 0);
  g_assert_cmpint (json_object_get_int_member (req, "immunity_delay"), ==, 0);
  g_assert_true (json_object_get_boolean_member (req, "return_deleted_file_statistics"));
  json_object_unref (req);
}

/* ---- the defaults ---- */

static void
check_defaults (void)
{
  GSettings *settings = vg_app ()->settings;
  static const char *const wifi[] = { "groups", "never", "never" }, *const mobile[] = { "private", "never", "never" };

  g_assert_cmpint (g_settings_get_int (settings, "storage-limit-gb"), ==, 2);
  {
    g_autofree char *keep = g_settings_get_string (settings, "keep-media");

    g_assert_cmpstr (keep, ==, "1-week");
  }
  for (int m = 0; m < VG_AUTO_N_MEDIA; m++)
    {
      g_autofree char *w = g_settings_get_string (settings, vg_storage_auto_key (m, FALSE));
      g_autofree char *d = g_settings_get_string (settings, vg_storage_auto_key (m, TRUE));

      g_assert_cmpstr (w, ==, wifi[m]);
      g_assert_cmpstr (d, ==, mobile[m]);
    }
  g_assert_false (vg_storage_metered ());

  /* photos: private chats and groups on Wi-Fi, private chats on mobile data; channels never */
  g_assert_true (vg_storage_auto_download (settings, VG_CHAT_PRIVATE, VG_AUTO_PHOTOS, 90000));
  g_assert_true (vg_storage_auto_download (settings, VG_CHAT_SECRET, VG_AUTO_PHOTOS, 90000));
  g_assert_true (vg_storage_auto_download (settings, VG_CHAT_GROUP, VG_AUTO_PHOTOS, 90000));
  g_assert_true (vg_storage_auto_download (settings, VG_CHAT_SUPERGROUP, VG_AUTO_PHOTOS, 90000));
  g_assert_false (vg_storage_auto_download (settings, VG_CHAT_CHANNEL, VG_AUTO_PHOTOS, 90000));
  g_assert_true (vg_storage_auto_allows (VG_AUTO_PRIVATE, VG_CHAT_PRIVATE, VG_AUTO_PHOTOS, 90000, TRUE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_PRIVATE, VG_CHAT_SUPERGROUP, VG_AUTO_PHOTOS, 90000, TRUE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_PRIVATE, VG_CHAT_CHANNEL, VG_AUTO_PHOTOS, 90000, TRUE));
  /* videos and files: never, anywhere */
  for (VgChatKind c = VG_CHAT_PRIVATE; c <= VG_CHAT_SECRET; c++)
    {
      g_assert_false (vg_storage_auto_download (settings, c, VG_AUTO_VIDEOS, 1000000));
      g_assert_false (vg_storage_auto_download (settings, c, VG_AUTO_FILES, 10000));
    }
  /* turned on: within their sizes, less on mobile data, none of a size not known */
  g_assert_true (vg_storage_auto_allows (VG_AUTO_ALL, VG_CHAT_CHANNEL, VG_AUTO_VIDEOS, 20000000, FALSE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_ALL, VG_CHAT_CHANNEL, VG_AUTO_VIDEOS, 20000001, FALSE));
  g_assert_true (vg_storage_auto_allows (VG_AUTO_ALL, VG_CHAT_CHANNEL, VG_AUTO_VIDEOS, 5000000, TRUE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_ALL, VG_CHAT_CHANNEL, VG_AUTO_VIDEOS, 5000001, TRUE));
  g_assert_true (vg_storage_auto_allows (VG_AUTO_GROUPS, VG_CHAT_GROUP, VG_AUTO_FILES, 10000000, FALSE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_GROUPS, VG_CHAT_GROUP, VG_AUTO_FILES, 2000001, TRUE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_ALL, VG_CHAT_PRIVATE, VG_AUTO_VIDEOS, 0, FALSE));
  g_assert_true (vg_storage_auto_allows (VG_AUTO_ALL, VG_CHAT_PRIVATE, VG_AUTO_PHOTOS, 0, TRUE));
  g_assert_false (vg_storage_auto_allows (VG_AUTO_NEVER, VG_CHAT_PRIVATE, VG_AUTO_PHOTOS, 1, FALSE));
  g_assert_cmpint (vg_storage_auto_level ("bogus"), ==, VG_AUTO_NEVER);
}

/* ---- scrolling ---- */

/* the `nth` chat of `kind` in the list (0: the first) */
static VgChat *
chat_of_kind (VgChatKind kind, guint nth)
{
  GListModel *list = G_LIST_MODEL (vg_store_get_list (vg_app ()->store, VG_LIST_MAIN));

  for (guint i = 0; i < g_list_model_get_n_items (list); i++)
    {
      g_autoptr (VgChat) chat = g_list_model_get_item (list, i);

      if (chat->kind == kind && nth-- == 0)
        return g_steal_pointer (&chat);
    }
  return NULL;
}

static Files
scroll_through (VgChat *chat, const char *what)
{
  g_autofree char *open = g_strdup_printf ("chat:id=%" G_GINT64_FORMAT, chat->id);
  Files before, after;

  pump (500);
  before = count_files ();
  step (open);
  pump (1500);
  /* from its newest up, 3000 px a second for 6 seconds: its first hundred messages or more */
  scroll_chat (6, 3000);
  after = count_files ();
  {
    g_autofree char *label = g_strdup_printf ("%s \"%s\"", what, chat->title);

    print_growth (label, &before, &after);
  }
  step ("back");
  for (int k = 0; k < N_KINDS; k++)
    {
      after.count[k] -= before.count[k];
      after.bytes[k] -= before.bytes[k];
    }
  after.total -= before.total;
  after.parts -= before.parts;
  return after;
}

static void
add_growth (Files *sum, const Files *grew)
{
  for (int k = 0; k < N_KINDS; k++)
    {
      sum->count[k] += grew->count[k];
      sum->bytes[k] += grew->bytes[k];
    }
  sum->total += grew->total;
  sum->parts += grew->parts;
}

static void
check_scrolling (void)
{
  g_autoptr (VgChat) group = chat_of_kind (VG_CHAT_SUPERGROUP, 0);
  g_autoptr (VgChat) first = chat_of_kind (VG_CHAT_CHANNEL, 0);
  Files sum = { 0 }, grew;

  g_assert_nonnull (first);
  g_assert_nonnull (group);
  /* three channels with the defaults: previews (thumbnails), avatars and stickers; no photo, video, voice note or
   * file */
  for (guint i = 0; i < 3; i++)
    {
      g_autoptr (VgChat) channel = chat_of_kind (VG_CHAT_CHANNEL, i);

      g_assert_nonnull (channel);
      grew = scroll_through (channel, "channel");
      add_growth (&sum, &grew);
    }
  g_print ("storage: three channels scrolled with the defaults: +%" G_GINT64_FORMAT " bytes: thumbnails %u (%"
           G_GINT64_FORMAT " bytes), stickers %u (%" G_GINT64_FORMAT "), avatars %u (%" G_GINT64_FORMAT "), photos %u, "
           "voice notes %u, files and videos %u, media samples %u, part files %u\n", sum.total, sum.count[F_THUMB],
           sum.bytes[F_THUMB], sum.count[F_STICKER], sum.bytes[F_STICKER], sum.count[F_AVATAR] + sum.count[F_MEMBER_AVATAR],
           sum.bytes[F_AVATAR] + sum.bytes[F_MEMBER_AVATAR], sum.count[F_PHOTO], sum.count[F_VOICE],
           sum.count[F_DOCUMENT], sum.count[F_SAMPLE], sum.parts);
  g_assert_cmpuint (sum.count[F_THUMB], >, 0);
  g_assert_cmpuint (sum.count[F_PHOTO], ==, 0);
  g_assert_cmpuint (sum.count[F_VOICE], ==, 0);
  g_assert_cmpuint (sum.count[F_DOCUMENT], ==, 0);
  g_assert_cmpuint (sum.count[F_SAMPLE], ==, 0);
  g_assert_cmpuint (sum.parts, ==, 0);
  g_assert_cmpint (sum.total, ==, sum.bytes[F_THUMB] + sum.bytes[F_AVATAR] + sum.bytes[F_MEMBER_AVATAR] +
                                      sum.bytes[F_STICKER]);

  /* the first channel again with its photos on: what the rule saved */
  g_settings_set_string (vg_app ()->settings, "download-photos-wifi", "all");
  grew = scroll_through (first, "the first channel again, photos on in channels");
  g_settings_reset (vg_app ()->settings, "download-photos-wifi");
  g_assert_cmpuint (grew.count[F_PHOTO], >, 0);
  g_assert_cmpuint (grew.count[F_VOICE], ==, 0);
  g_assert_cmpuint (grew.count[F_DOCUMENT], ==, 0);

  /* a group's photos download by themselves (on Wi-Fi): the rule is the chat's kind, not downloads broken */
  grew = scroll_through (group, "group");
  g_assert_cmpuint (grew.count[F_PHOTO], >, 0);
  g_assert_cmpuint (grew.count[F_VOICE], ==, 0);
  g_assert_cmpuint (grew.count[F_DOCUMENT], ==, 0);
  g_assert_cmpuint (warnings, ==, 0);
}

/* ---- the runs on the fake ---- */

typedef struct {
  gboolean       done;
  VgStorageUsage usage;
  gboolean       known;
  gint64         freed;
} Wait;

static void
on_usage (const VgStorageUsage *usage, gpointer owner)
{
  Wait *w = g_object_get_data (owner, "wait");

  w->known = usage != NULL;
  if (usage)
    w->usage = *usage;
  w->done = TRUE;
}

static void
on_cleared (gint64 freed, gpointer owner)
{
  Wait *w = g_object_get_data (owner, "wait");

  w->freed = freed;
  w->done = TRUE;
}

static Wait
usage (gboolean exact)
{
  g_autoptr (GObject) owner = g_object_new (G_TYPE_OBJECT, NULL);
  Wait w = { 0 };

  g_object_set_data (owner, "wait", &w);
  vg_storage_get_usage (vg_storage_get_default (), exact, on_usage, owner);
  until (&w.done, 20);
  g_assert_true (w.known);
  return w;
}

static gboolean
same_files (const Files *a, const Files *b)
{
  guint na = a->parts, nb = b->parts;

  for (int k = 0; k < N_KINDS; k++)
    na += a->count[k], nb += b->count[k];
  return na == nb && a->total == b->total && a->parts_bytes == b->parts_bytes;
}

/* the files at rest: the same for a second and a half. What the screens just left asked for (the group's photos, the
 * list's avatars) lands first, so the counts compared below are not a download apart */
static void
settle_files (void)
{
  gint64 end = g_get_monotonic_time () + 30 * G_USEC_PER_SEC;
  Files last = count_files ();
  guint still = 0;

  while (still < 15)
    {
      Files now;

      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (100);
      now = count_files ();
      still = same_files (&now, &last) ? still + 1 : 0;
      last = now;
    }
}

/* the use, asked while nothing landed: the files counted before it was asked and after its answer the same (else
 * again, once they rest); `files` is what it is compared with */
static Wait
usage_at_rest (gboolean exact, Files *files)
{
  for (guint i = 0; i < 10; i++)
    {
      Files before = count_files ();
      Wait w = usage (exact);

      *files = count_files ();
      if (same_files (&before, files))
        return w;
      settle_files ();
    }
  g_assert_not_reached ();
}

/* an automatic run, asked for now (`ask`) or by a change of the settings, done */
static void
run_auto (gboolean ask)
{
  VgStorage *storage = vg_storage_get_default ();
  guint runs = vg_storage_get_runs (storage);
  gint64 end = g_get_monotonic_time () + 30 * G_USEC_PER_SEC;

  if (ask)
    vg_storage_optimize (storage);
  while (vg_storage_get_runs (storage) == runs)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (20);
    }
}

static void
write_file (const char *name, gsize size)
{
  g_autofree char *path = g_build_filename (files_dir (), name, NULL);
  g_autofree char *data = g_malloc0 (size);

  g_assert_true (g_file_set_contents (path, data, size, NULL));
}

static void
check_runs (void)
{
  VgStorage *storage = vg_storage_get_default ();
  Files files, after;
  Wait w;
  g_autofree char *photo = NULL, *thumb = NULL, *young_thumb = NULL;
  g_autoptr (GObject) owner = g_object_new (G_TYPE_OBJECT, NULL);
  gint64 deletable;

  g_assert_nonnull (storage);
  /* the start's run, 10 seconds after signing in, came by itself */
  g_assert_cmpuint (vg_storage_get_runs (storage), >=, 1);

  /* the use: the running count, and the scan by kind */
  settle_files ();
  w = usage_at_rest (FALSE, &files);
  g_assert_cmpint (w.usage.total, ==, files.total);
  w = usage_at_rest (TRUE, &files);
  g_assert_cmpint (w.usage.total, ==, files.total + files.parts_bytes);
  g_assert_cmpint (w.usage.photos, ==, files.bytes[F_PHOTO]);
  g_assert_cmpint (w.usage.voice, ==, files.bytes[F_VOICE]);
  g_assert_cmpint (w.usage.other, >=, files.bytes[F_THUMB] + files.bytes[F_AVATAR] + files.bytes[F_STICKER]);
  g_print ("storage: in use %" G_GINT64_FORMAT " bytes: photos %" G_GINT64_FORMAT ", videos %" G_GINT64_FORMAT
           ", voice %" G_GINT64_FORMAT ", files %" G_GINT64_FORMAT ", previews and the rest %" G_GINT64_FORMAT "\n",
           w.usage.total, w.usage.photos, w.usage.videos, w.usage.voice, w.usage.files, w.usage.other);

  /* an automatic run with the defaults: everything is young, nothing goes */
  run_auto (TRUE);
  after = count_files ();
  g_assert_cmpint (after.total, ==, files.total);

  /* not opened for 8 days: a photo, a thumbnail and a part file go (a week); a thumbnail of 2 days stays */
  photo = first_of (F_PHOTO);
  thumb = first_of (F_THUMB);
  g_assert_nonnull (photo);
  g_assert_nonnull (thumb);
  age (photo, 8);
  age (thumb, 8);
  write_file ("part-5-777001.txt", 50000);
  age ("part-5-777001.txt", 8);
  write_file ("fake-6-777002.png", 3000);
  age ("fake-6-777002.png", 2);
  young_thumb = g_strdup ("fake-6-777002.png");
  run_auto (TRUE);
  g_assert_false (exists (photo));
  g_assert_false (exists (thumb));
  g_assert_false (exists ("part-5-777001.txt"));
  g_assert_true (exists (young_thumb));
  g_print ("storage: a run with a week: the photo, the thumbnail and the part file 8 days old went, a thumbnail of 2 "
           "days stayed\n");

  /* Keep media: forever keeps one not opened for 400 days, and the week again lets it go; each change runs by
   * itself once it settles */
  photo = (g_free (photo), first_of (F_PHOTO));
  g_assert_nonnull (photo);
  age (photo, 400);
  g_settings_set_string (vg_app ()->settings, "keep-media", "forever");
  run_auto (FALSE);
  g_assert_true (exists (photo));
  g_settings_set_string (vg_app ()->settings, "keep-media", "1-week");
  run_auto (FALSE);
  g_assert_false (exists (photo));

  /* Clear cache: all but thumbnails, avatars and stickers, the young ones too, and the size freed */
  files = count_files ();
  deletable = files.bytes[F_PHOTO] + files.bytes[F_VOICE] + files.bytes[F_DOCUMENT] + files.bytes[F_SAMPLE];
  g_assert_cmpint (deletable, >, 0);
  w = (Wait) { 0 };
  g_object_set_data (owner, "wait", &w);
  vg_storage_clear (storage, on_cleared, owner);
  until (&w.done, 20);
  g_assert_cmpint (w.freed, ==, deletable);
  after = count_files ();
  g_assert_cmpuint (after.count[F_PHOTO] + after.count[F_VOICE] + after.count[F_DOCUMENT] + after.count[F_SAMPLE], ==,
                    0);
  g_assert_cmpuint (after.count[F_THUMB], ==, files.count[F_THUMB]);
  g_assert_cmpuint (after.count[F_STICKER], ==, files.count[F_STICKER]);
  g_print ("storage: Clear cache freed %" G_GINT64_FORMAT " bytes; %u thumbnails, %u avatars and %u stickers "
           "stayed\n", w.freed, after.count[F_THUMB], after.count[F_AVATAR] + after.count[F_MEMBER_AVATAR],
           after.count[F_STICKER]);
  w = usage_at_rest (FALSE, &after);
  g_assert_cmpint (w.usage.total, ==, after.total);
  g_assert_cmpuint (warnings, ==, 0);
}

/* ---- the settings ---- */

static void
check_settings (void)
{
  step ("settings:storage");
  shot ("settings");
  step ("back");
  step ("settings:keep-media");
  shot ("keep-media");
  step ("back");
  step ("back");
  step ("settings:download-photos-mobile");
  shot ("download-photos-mobile");
  step ("back");
  step ("back");
  step ("settings:storage-limit:5");
  g_assert_cmpint (g_settings_get_int (vg_app ()->settings, "storage-limit-gb"), ==, 5);
  g_assert_cmpint (vg_storage_get_limit (vg_storage_get_default ()), ==, G_GINT64_CONSTANT (5000000000));
  /* the run the change asks for, once it settles */
  run_auto (FALSE);
  step ("back");
  g_settings_reset (vg_app ()->settings, "storage-limit-gb");
  run_auto (FALSE);
  g_assert_cmpuint (warnings, ==, 0);
}

static void
on_activate (GApplication *app, gpointer data)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  app = gtk_application_new ("vibeos.VibeGramStorageTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  check_mapping ();
  check_defaults ();

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1000);

  check_scrolling ();
  /* the start's run, 10 seconds after signing in (the scrolling took longer) */
  if (vg_storage_get_runs (vg_storage_get_default ()) == 0)
    run_auto (FALSE);
  check_runs ();
  check_settings ();

  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (200);
  vg_app_shutdown ();
  return 0;
}
