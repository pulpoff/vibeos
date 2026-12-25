/* vg-files: a message's file downloaded, paused, cancelled, opened and saved (vg-files.h). */
#include "vg-files.h"

#include "vg-app.h"
#include "vg-format.h"
#include "vg-storage.h"
#include "vg-td.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>

#define PRIORITY      32          /* asked for: before anything that downloads by itself (TDLib's 1..32) */
#define RESTORE_PAGE  100

/* ---- where a file is ---- */

const VgFileInfo *
vg_files_of (VgMessage *message)
{
  if (message->kind == VG_CONTENT_PHOTO && message->full.id)
    return &message->full;
  return &message->file;
}

static const VgFileInfo *
known (const VgFileInfo *file)
{
  const VgFileInfo *newer = file->id ? vg_store_get_file (vg_app ()->store, file->id) : NULL;

  return newer ? newer : file;
}

static gboolean
here (const VgFileInfo *file)
{
  return file->complete && file->path && *file->path && g_file_test (file->path, G_FILE_TEST_EXISTS);
}

VgFileState
vg_files_state (VgMessage *message, double *progress)
{
  const VgFileInfo *file = vg_files_of (message), *f = known (file);
  gint64 size = f->size > 0 ? f->size : file->size;
  gboolean paused = FALSE, listed = file->id && vg_store_get_download (vg_app ()->store, file->id, &paused);

  if (progress)
    *progress = size > 0 ? CLAMP ((double) f->downloaded / size, 0, 1) : 0;
  if (here (f))
    {
      if (progress)
        *progress = 1;
      return VG_FILE_DONE;
    }
  /* in the list and not paused: downloading, or waiting for its turn */
  if ((listed && !paused) || (!listed && f->active))
    return VG_FILE_DOWNLOADING;
  if (listed || f->downloaded > 0)
    return VG_FILE_PAUSED;
  return VG_FILE_REMOTE;
}

/* ---- the list of downloads ---- */

/* requests whose answer needs the file's id: a carrier for it, alive until the answer */
static GPtrArray *in_flight;

static GObject *
carrier_new (int file_id)
{
  GObject *carrier = g_object_new (G_TYPE_OBJECT, NULL);

  if (!in_flight)
    in_flight = g_ptr_array_new_with_free_func (g_object_unref);
  g_object_set_data (carrier, "vg-file-id", GINT_TO_POINTER (file_id));
  g_ptr_array_add (in_flight, carrier);
  return carrier;
}

static void
on_added (VgEvent *answer, gpointer owner)
{
  int file_id = GPOINTER_TO_INT (g_object_get_data (owner, "vg-file-id"));

  if (g_str_equal (answer->type, "error"))
    {
      /* a file TDLib keeps out of its list (a secret chat's): downloaded all the same, though not after a restart */
      vg_store_set_download (vg_app ()->store, file_id, FALSE, FALSE);
      vg_media_download (vg_app ()->media, file_id, PRIORITY);
    }
  g_ptr_array_remove (in_flight, owner);
}

void
vg_files_download (GtkWidget *from, VgMessage *message)
{
  VgStore *store = vg_app ()->store;
  const VgFileInfo *file = vg_files_of (message);
  VgStorage *storage = vg_storage_get_default ();
  gboolean paused = FALSE;
  JsonObject *req;

  if (!file->id || !vg_app ()->td)
    return;
  if (vg_store_get_download (store, file->id, &paused) && paused)
    {
      req = vg_req ("toggleDownloadIsPaused");
      json_object_set_int_member (req, "file_id", file->id);
      json_object_set_boolean_member (req, "is_paused", FALSE);
      vg_td_send (vg_app ()->td, req, NULL, NULL);
    }
  else
    {
      req = vg_req ("addFileToDownloads");
      json_object_set_int_member (req, "file_id", file->id);
      json_object_set_int_member (req, "chat_id", message->chat_id);
      json_object_set_int_member (req, "message_id", message->id);
      json_object_set_int_member (req, "priority", PRIORITY);
      vg_td_send (vg_app ()->td, req, on_added, carrier_new (file->id));
    }
  /* shown as downloading at once; TDLib's update says so too */
  vg_store_set_download (store, file->id, TRUE, FALSE);
  if (from && storage && known (file)->size > vg_storage_get_limit (storage))
    vg_ui_toast (from, _("Larger than the storage limit in Settings: save it to Downloads to keep it"));
}

void
vg_files_pause (VgMessage *message)
{
  VgStore *store = vg_app ()->store;
  const VgFileInfo *file = vg_files_of (message);
  JsonObject *req;

  if (!file->id || !vg_app ()->td)
    return;
  if (vg_store_get_download (store, file->id, NULL))
    {
      req = vg_req ("toggleDownloadIsPaused");
      json_object_set_int_member (req, "file_id", file->id);
      json_object_set_boolean_member (req, "is_paused", TRUE);
      vg_store_set_download (store, file->id, TRUE, TRUE);
    }
  else
    {
      /* one that downloads by itself: stopped, what came of it kept */
      req = vg_req ("cancelDownloadFile");
      json_object_set_int_member (req, "file_id", file->id);
      json_object_set_boolean_member (req, "only_if_pending", FALSE);
    }
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static void drop_saves (int file_id);

void
vg_files_cancel (VgMessage *message)
{
  VgStore *store = vg_app ()->store;
  const VgFileInfo *file = vg_files_of (message);
  JsonObject *req;

  if (!file->id || !vg_app ()->td)
    return;
  drop_saves (file->id);
  if (vg_store_get_download (store, file->id, NULL))
    {
      req = vg_req ("removeFileFromDownloads");
      json_object_set_int_member (req, "file_id", file->id);
      json_object_set_boolean_member (req, "delete_from_cache", TRUE);
      vg_td_send (vg_app ()->td, req, NULL, NULL);
      vg_store_set_download (store, file->id, FALSE, FALSE);
      return;
    }
  req = vg_req ("cancelDownloadFile");
  json_object_set_int_member (req, "file_id", file->id);
  json_object_set_boolean_member (req, "only_if_pending", FALSE);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
  req = vg_req ("deleteFile");
  json_object_set_int_member (req, "file_id", file->id);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

static void
on_restored (VgEvent *answer, gpointer owner)
{
  JsonObject *o = answer->json && JSON_NODE_HOLDS_OBJECT (answer->json) ? json_node_get_object (answer->json) : NULL;
  JsonArray *files = o ? vg_json_array (o, "files") : NULL;
  const char *next = o ? vg_json_string (o, "next_offset") : NULL;
  guint n = files ? json_array_get_length (files) : 0;

  if (!o || g_str_equal (answer->type, "error"))
    return;
  for (guint i = 0; i < n; i++)
    {
      JsonObject *download = json_array_get_object_element (files, i);

      vg_store_set_download (vg_app ()->store, vg_json_int (download, "file_id"), TRUE,
                             vg_json_bool (download, "is_paused"));
    }
  if (n == RESTORE_PAGE && next && *next)
    {
      JsonObject *req = vg_req ("searchFileDownloads");

      json_object_set_string_member (req, "query", "");
      json_object_set_boolean_member (req, "only_active", FALSE);
      json_object_set_boolean_member (req, "only_completed", FALSE);
      json_object_set_string_member (req, "offset", next);
      json_object_set_int_member (req, "limit", RESTORE_PAGE);
      vg_td_send (vg_app ()->td, req, on_restored, NULL);
    }
}

void
vg_files_restore (void)
{
  JsonObject *req;

  if (!vg_app ()->td)
    return;
  req = vg_req ("searchFileDownloads");
  json_object_set_string_member (req, "query", "");
  json_object_set_boolean_member (req, "only_active", FALSE);
  json_object_set_boolean_member (req, "only_completed", FALSE);
  json_object_set_string_member (req, "offset", "");
  json_object_set_int_member (req, "limit", RESTORE_PAGE);
  vg_td_send (vg_app ()->td, req, on_restored, NULL);
}

void
vg_files_activate (GtkWidget *from, VgMessage *message)
{
  switch (vg_files_state (message, NULL))
    {
    case VG_FILE_DONE:
      vg_files_open (from, message);
      break;
    case VG_FILE_DOWNLOADING:
      vg_files_pause (message);
      break;
    default:
      vg_files_download (from, message);
    }
}

/* ---- opening ---- */

static void
on_launched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error);
  /* not the error's text: it has the file's name in it */
  if (error && !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    g_warning ("Could not open the file (%s %d)", g_quark_to_string (error->domain), error->code);
}

void
vg_files_open (GtkWidget *from, VgMessage *message)
{
  const VgFileInfo *f = known (vg_files_of (message));
  g_autoptr (GFile) file = NULL;
  g_autoptr (GtkFileLauncher) launcher = NULL;

  if (!here (f))
    {
      vg_files_download (from, message);
      return;
    }
  file = g_file_new_for_path (f->path);
  launcher = gtk_file_launcher_new (file);
  gtk_file_launcher_launch (launcher, from ? GTK_WINDOW (gtk_widget_get_root (from)) : NULL, NULL, on_launched, NULL);
}

/* ---- saving a copy ---- */

typedef struct {
  int       file_id;
  GFile    *dest;           /* NULL: the Downloads folder, under `name` */
  char     *name;
  GWeakRef  from;           /* where to say it is done */
} Save;

static GPtrArray *pending;  /* Save: waiting for their file to download */
static gulong     file_handler;

static void
save_free (gpointer data)
{
  Save *s = data;

  g_clear_object (&s->dest);
  g_free (s->name);
  g_weak_ref_clear (&s->from);
  g_free (s);
}

static void
on_copied (GObject *source, GAsyncResult *result, gpointer data)
{
  Save *s = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GtkWidget) from = g_weak_ref_get (&s->from);

  if (!g_file_copy_finish (G_FILE (source), result, &error))
    {
      if (from)
        vg_ui_toast (from, _("Could not save the file"));
    }
  else if (from)
    {
      g_autofree char *name = g_file_get_basename (s->dest);
      /* TRANSLATORS: %s is the file's name, as it is in the Downloads folder */
      g_autofree char *text = s->name ? g_strdup_printf (_("Saved to Downloads as %s"), name) : g_strdup (_("Saved"));

      vg_ui_toast (from, text);
    }
  save_free (s);
}

static void
save_now (Save *s, const char *path)
{
  g_autoptr (GFile) source = g_file_new_for_path (path);
  GFileCopyFlags flags = G_FILE_COPY_OVERWRITE;

  if (!s->dest)
    {
      g_autofree char *dir = vg_files_downloads_dir (), *to = NULL;

      g_mkdir_with_parents (dir, 0755);
      to = vg_files_unique_path (dir, s->name);
      s->dest = g_file_new_for_path (to);
      /* a name not taken a moment ago: still not to be written over */
      flags = G_FILE_COPY_NONE;
    }
  g_file_copy_async (source, s->dest, flags, G_PRIORITY_DEFAULT, NULL, NULL, NULL, on_copied, s);
}

static void
on_file_changed (VgStore *store, int id, gpointer data)
{
  for (guint i = 0; pending && i < pending->len;)
    {
      Save *s = pending->pdata[i];
      const VgFileInfo *f = s->file_id == id ? vg_store_get_file (store, id) : NULL;

      if (f && here (f))
        {
          g_ptr_array_steal_index (pending, i);
          save_now (s, f->path);
          continue;
        }
      i++;
    }
}

static void
drop_saves (int file_id)
{
  for (guint i = 0; pending && i < pending->len;)
    if (((Save *) pending->pdata[i])->file_id == file_id)
      g_ptr_array_remove_index (pending, i);
    else
      i++;
}

/* the name a copy gets: the file's own, else one of its kind and date ("photo_2026-12-23_10-30-00.jpg") */
static char *
save_name (VgMessage *message, const char *path)
{
  const char *ext = path ? strrchr (path, '.') : NULL;
  const char *kind = message->kind == VG_CONTENT_PHOTO ? "photo"
                     : message->kind == VG_CONTENT_VIDEO || message->kind == VG_CONTENT_ANIMATION ? "video"
                     : message->kind == VG_CONTENT_AUDIO || message->kind == VG_CONTENT_VOICE ? "audio" : "file";
  g_autoptr (GDateTime) when = g_date_time_new_from_unix_local (message->date);
  g_autofree char *date = when ? g_date_time_format (when, "%Y-%m-%d_%H-%M-%S") : g_strdup ("");

  if (message->file_name && *message->file_name)
    return g_strdup (message->file_name);
  if (ext && (strchr (ext, '/') || strlen (ext) > 6))
    ext = NULL;
  return g_strdup_printf ("%s_%s%s", kind, date, ext ? ext : "");
}

static void
save (GtkWidget *from, VgMessage *message, GFile *dest)
{
  const VgFileInfo *file = vg_files_of (message), *f = known (file);
  Save *s;

  if (!file->id)
    return;
  s = g_new0 (Save, 1);
  s->file_id = file->id;
  s->dest = dest ? g_object_ref (dest) : NULL;
  s->name = dest ? NULL : save_name (message, f->path);
  g_weak_ref_init (&s->from, from);
  if (here (f))
    {
      save_now (s, f->path);
      return;
    }
  if (!pending)
    pending = g_ptr_array_new_with_free_func (save_free);
  if (!file_handler)
    file_handler = g_signal_connect (vg_app ()->store, "file-changed", G_CALLBACK (on_file_changed), NULL);
  g_ptr_array_add (pending, s);
  if (vg_files_state (message, NULL) != VG_FILE_DOWNLOADING)
    vg_files_download (from, message);
  if (from)
    vg_ui_toast (from, _("Saving once it has downloaded"));
}

void
vg_files_save_to (GtkWidget *from, VgMessage *message, GFile *dest)
{
  save (from, message, dest);
}

void
vg_files_save_to_downloads (GtkWidget *from, VgMessage *message)
{
  save (from, message, NULL);
}

typedef struct {
  GWeakRef   from;
  VgMessage *message;
} SaveAs;

static void
on_save_as (GObject *source, GAsyncResult *result, gpointer data)
{
  SaveAs *a = data;
  g_autoptr (GFile) dest = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_autoptr (GtkWidget) from = g_weak_ref_get (&a->from);

  if (dest)
    save (from, a->message, dest);
  g_weak_ref_clear (&a->from);
  g_object_unref (a->message);
  g_free (a);
}

void
vg_files_save_as (GtkWidget *from, VgMessage *message)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autofree char *name = save_name (message, known (vg_files_of (message))->path);
  g_autofree char *dir = vg_files_downloads_dir ();
  g_autoptr (GFile) folder = g_file_new_for_path (dir);
  SaveAs *a = g_new0 (SaveAs, 1);

  g_weak_ref_init (&a->from, from);
  a->message = g_object_ref (message);
  gtk_file_dialog_set_title (dialog, _("Save as"));
  gtk_file_dialog_set_initial_name (dialog, name);
  if (g_file_test (dir, G_FILE_TEST_IS_DIR))
    gtk_file_dialog_set_initial_folder (dialog, folder);
  gtk_file_dialog_save (dialog, from ? GTK_WINDOW (gtk_widget_get_root (from)) : NULL, NULL, on_save_as, a);
}

guint
vg_files_pending_saves (void)
{
  return pending ? pending->len : 0;
}

/* ---- names and types ---- */

char *
vg_files_downloads_dir (void)
{
  const char *xdg = g_get_user_special_dir (G_USER_DIRECTORY_DOWNLOAD);

  if (xdg && *xdg && g_strcmp0 (xdg, g_get_home_dir ()) != 0)
    return g_strdup (xdg);
  return g_build_filename (g_get_home_dir (), "Downloads", NULL);
}

char *
vg_files_unique_path (const char *dir, const char *name)
{
  g_autofree char *base = g_path_get_basename (name && *name ? name : "file");
  const char *dot;
  g_autofree char *stem = NULL;
  const char *ext;
  char *path;

  if (g_str_equal (base, ".") || g_str_equal (base, "..") || g_str_equal (base, G_DIR_SEPARATOR_S))
    {
      g_free (base);
      base = g_strdup ("file");
    }
  /* a name that starts with its only dot (".profile") has no extension */
  dot = strrchr (base, '.');
  stem = dot && dot != base ? g_strndup (base, dot - base) : g_strdup (base);
  ext = dot && dot != base ? dot : "";
  path = g_build_filename (dir, base, NULL);
  for (int n = 1; g_file_test (path, G_FILE_TEST_EXISTS) && n < 100000; n++)
    {
      g_autofree char *other = g_strdup_printf ("%s (%d)%s", stem, n, ext);

      g_free (path);
      path = g_build_filename (dir, other, NULL);
    }
  return path;
}

static const struct {
  const char *icon;
  const char *extensions;     /* ;-separated, with ; at both ends */
  const char *mime;           /* a MIME type's start */
} types[] = {
  { "vg-file-pdf-symbolic", ";pdf;", "application/pdf" },
  { "vg-file-zipper-symbolic", ";zip;rar;7z;tar;gz;tgz;xz;bz2;zst;lz;apk;deb;rpm;", "application/zip" },
  { "vg-file-word-symbolic", ";doc;docx;odt;rtf;", "application/msword" },
  { "vg-file-excel-symbolic", ";xls;xlsx;ods;csv;tsv;", "application/vnd.ms-excel" },
  { "vg-file-powerpoint-symbolic", ";ppt;pptx;odp;key;", "application/vnd.ms-powerpoint" },
  { "vg-file-image-symbolic", ";jpg;jpeg;png;gif;webp;heic;heif;avif;bmp;svg;tif;tiff;", "image/" },
  { "vg-file-video-symbolic", ";mp4;mkv;webm;mov;avi;m4v;3gp;wmv;", "video/" },
  { "vg-file-audio-symbolic", ";mp3;ogg;oga;opus;flac;wav;m4a;aac;wma;", "audio/" },
  { "vg-file-code-symbolic", ";c;h;cc;cpp;hpp;py;js;ts;json;xml;html;htm;css;sh;rs;go;java;kt;rb;php;lua;yml;"
                             "yaml;toml;ini;", NULL },
  { "vg-file-lines-symbolic", ";txt;md;log;epub;fb2;mobi;", "text/" },
};

static char *
extension_of (const char *name)
{
  const char *dot = name ? strrchr (name, '.') : NULL;

  if (!dot || dot == name || !dot[1] || strchr (dot, '/') || strlen (dot + 1) > 5)
    return NULL;
  for (const char *p = dot + 1; *p; p++)
    if (!g_ascii_isalnum (*p))
      return NULL;
  return g_ascii_strdown (dot + 1, -1);
}

const char *
vg_files_type_icon (const char *name, const char *mime)
{
  g_autofree char *ext = extension_of (name);
  g_autofree char *key = ext ? g_strdup_printf (";%s;", ext) : NULL;

  for (guint i = 0; key && i < G_N_ELEMENTS (types); i++)
    if (strstr (types[i].extensions, key))
      return types[i].icon;
  for (guint i = 0; mime && i < G_N_ELEMENTS (types); i++)
    if (types[i].mime && g_str_has_prefix (mime, types[i].mime))
      return types[i].icon;
  return "vg-file-symbolic";
}

char *
vg_files_type_label (const char *name)
{
  g_autofree char *ext = extension_of (name);

  return ext ? g_ascii_strup (ext, -1) : NULL;
}
