/* vg-attach: the paperclip's menu, the gallery, the picked files' sheet and the requests that send them
 * (vg-attach.h). */
#include "vg-attach.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-format.h"
#include "vg-probe.h"
#include "vg-td.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

/* Telegram's limits: a file of 4000 parts of 512 KiB (8000 with Premium); a photo of 10 MB, its sides 10000 px
 * together and one at most 20 times the other */
#define LIMIT          (4000 * 524288LL)
#define LIMIT_PREMIUM  (8000 * 524288LL)
#define PHOTO_BYTES    (10 * 1000 * 1000LL)
#define PHOTO_SIDES    10000
#define PHOTO_RATIO    20
#define ALBUM_MAX      10         /* an album's items */
#define SELECT_MAX     20         /* a gallery's selection: two albums */
#define LARGE          (100 * 1000 * 1000LL)
#define SCAN_MAX       3000       /* the gallery's newest */
#define SCAN_DEPTH     4
#define TILE           104        /* dp: the narrowest tile (a phone's 360 dp make three columns) */
#define ROW_PICTURE    56         /* dp: a picked item's picture */
#define THUMB          320        /* px: a video's thumbnail, as Telegram's */

/* ---- an item: a file on the device ---- */

typedef enum { ITEM_PHOTO, ITEM_VIDEO, ITEM_AUDIO, ITEM_DOCUMENT } ItemKind;

#define VG_TYPE_ATTACH_ITEM (vg_attach_item_get_type ())
G_DECLARE_FINAL_TYPE (VgAttachItem, vg_attach_item, VG, ATTACH_ITEM, GObject)

struct _VgAttachItem {
  GObject  parent;
  char    *path, *name;
  gint64   mtime, size;
  ItemKind kind;
  int      order;                 /* its place among those selected, from 1; 0: not selected */
  /* read on a worker before it is sent (probe_item), then only on the main thread */
  gboolean probed, readable, as_document;
  int      width, height, duration;
  char    *title, *performer;
  char    *thumb;                 /* a video's frame, a JPEG in the cache */
  int      thumb_width, thumb_height;
};

G_DEFINE_FINAL_TYPE (VgAttachItem, vg_attach_item, G_TYPE_OBJECT)

static void
vg_attach_item_finalize (GObject *object)
{
  VgAttachItem *self = VG_ATTACH_ITEM (object);

  g_free (self->path);
  g_free (self->name);
  g_free (self->title);
  g_free (self->performer);
  g_free (self->thumb);
  G_OBJECT_CLASS (vg_attach_item_parent_class)->finalize (object);
}

static void
vg_attach_item_class_init (VgAttachItemClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_attach_item_finalize;
}

static void
vg_attach_item_init (VgAttachItem *self)
{
}

static gboolean
has_extension (const char *name, const char *const *extensions)
{
  const char *dot = strrchr (name, '.');
  g_autofree char *ext = dot ? g_ascii_strdown (dot + 1, -1) : NULL;

  return ext && g_strv_contains (extensions, ext);
}

static const char *const photo_extensions[] = { "jpg", "jpeg", "png", "webp", NULL };
static const char *const video_extensions[] = { "mp4", "m4v", "mov", "webm", "mkv", "3gp", NULL };
static const char *const audio_extensions[] = { "mp3", "ogg", "oga", "opus", "m4a", "aac", "flac", "wav", NULL };

static ItemKind
kind_for (const char *name, VgAttachKind sheet)
{
  if (sheet == VG_ATTACH_FILE)
    return ITEM_DOCUMENT;
  if (sheet == VG_ATTACH_AUDIO)
    return ITEM_AUDIO;
  if (has_extension (name, photo_extensions))
    return ITEM_PHOTO;
  if (has_extension (name, video_extensions))
    return ITEM_VIDEO;
  return ITEM_DOCUMENT;
}

/* `path`, or NULL when it is not a file there */
static VgAttachItem *
item_new (const char *path, VgAttachKind sheet)
{
  GStatBuf st;
  VgAttachItem *item;

  if (g_stat (path, &st) != 0 || !S_ISREG (st.st_mode))
    return NULL;
  item = g_object_new (VG_TYPE_ATTACH_ITEM, NULL);
  item->path = g_strdup (path);
  item->name = g_path_get_basename (path);
  item->mtime = st.st_mtime;
  item->size = st.st_size;
  item->kind = kind_for (item->name, sheet);
  return item;
}

gint64
vg_attach_limit (void)
{
  VgStore *store = vg_app ()->store;
  const VgUserData *me = vg_store_get_user (store, vg_store_get_my_id (store));

  return me && me->premium ? LIMIT_PREMIUM : LIMIT;
}

/* "Too large to send: …" for an item over the limit, else NULL */
static char *
too_large (VgAttachItem *item)
{
  g_autofree char *limit = NULL;

  if (item->size <= vg_attach_limit ())
    return NULL;
  limit = vg_format_size (vg_attach_limit ());
  /* TRANSLATORS: %s is Telegram's largest file, "2.1 GB" */
  return g_strdup_printf (_("Too large to send: Telegram takes files up to %s"), limit);
}

/* ---- reading an item before it is sent: on a worker ---- */

static void
probe_item (VgAttachItem *item)
{
  GStatBuf st;

  if (item->probed)
    return;
  item->probed = TRUE;
  item->readable = g_stat (item->path, &st) == 0 && S_ISREG (st.st_mode) && g_access (item->path, R_OK) == 0;
  if (!item->readable)
    return;
  item->size = st.st_size;
  switch (item->kind)
    {
    case ITEM_PHOTO:
      {
        gboolean ok = vg_probe_picture (item->path, &item->width, &item->height);
        int longer = MAX (item->width, item->height), shorter = MAX (MIN (item->width, item->height), 1);

        /* what Telegram takes as a photo; else the picture goes as a file, as it is */
        item->as_document = !ok || item->size > PHOTO_BYTES || item->width + item->height > PHOTO_SIDES ||
                            longer > PHOTO_RATIO * shorter;
      }
      break;
    case ITEM_VIDEO:
      {
        g_autoptr (GdkTexture) frame = vg_probe_video (item->path, THUMB, &item->width, &item->height,
                                                       &item->duration, NULL);

        if (!frame)
          {
            /* GStreamer cannot read it: sent as the file it is */
            item->as_document = TRUE;
            break;
          }
        {
          g_autofree char *dir = g_build_filename (vg_app ()->cache_dir, "attach", NULL);
          g_autofree char *key = g_strdup_printf ("%s:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, item->path,
                                                  item->mtime, item->size);
          g_autofree char *sum = g_compute_checksum_for_string (G_CHECKSUM_SHA1, key, -1);
          g_autofree char *name = g_strconcat (sum, ".jpg", NULL);
          g_autofree char *thumb = g_build_filename (dir, name, NULL);

          g_mkdir_with_parents (dir, 0700);
          if (vg_probe_write_jpeg (frame, thumb, 80, NULL))
            {
              item->thumb = g_steal_pointer (&thumb);
              item->thumb_width = gdk_texture_get_width (frame);
              item->thumb_height = gdk_texture_get_height (frame);
            }
        }
      }
      break;
    case ITEM_AUDIO:
      g_free (item->title);
      g_free (item->performer);
      item->as_document = !vg_probe_audio (item->path, &item->duration, &item->title, &item->performer);
      break;
    case ITEM_DOCUMENT:
      break;
    }
}

/* the thumbnails of videos sent more than a week ago */
static void
prune_thumbs (void)
{
  g_autofree char *dir = g_build_filename (vg_app ()->cache_dir, "attach", NULL);
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  gint64 old = g_get_real_time () / G_USEC_PER_SEC - 7 * 24 * 3600;
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *path = g_build_filename (dir, name, NULL);
      GStatBuf st;

      if (g_str_has_suffix (name, ".jpg") && g_stat (path, &st) == 0 && st.st_mtime < old)
        g_unlink (path);
    }
}

static void
probe_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  GPtrArray *items = data;

  for (guint i = 0; i < items->len && !g_cancellable_is_cancelled (cancel); i++)
    probe_item (items->pdata[i]);
  prune_thumbs ();
  g_task_return_boolean (task, TRUE);
}

/* ---- the requests ---- */

static JsonObject *
input_file (JsonObject *parent, const char *member, const char *path)
{
  JsonObject *file = vg_req_child (parent, member, "inputFileLocal");

  json_object_set_string_member (file, "path", path);
  return file;
}

/* TDLib's input media (1.8.72's): the file and what goes with it in an object of their own, named as the content's
 * member and holding the file under that name again (inputMessagePhoto.photo is an inputPhoto, its photo the
 * InputFile); the file straight in the content's member is no InputFile there ("InputFile is not specified") */
static JsonObject *
input_media (JsonObject *content, const char *member, const char *type, const char *path)
{
  JsonObject *media = vg_req_child (content, member, type);

  input_file (media, member, path);
  return media;
}

static void
set_caption (JsonObject *content, const char *caption)
{
  JsonObject *text = vg_req_child (content, "caption", "formattedText");

  json_object_set_string_member (text, "text", caption ? caption : "");
  json_object_set_array_member (text, "entities", json_array_new ());
}

/* the item as TDLib's InputMessageContent: sent as the file it is */
static JsonObject *
content_for (VgAttachItem *item, const char *caption)
{
  ItemKind kind = item->as_document ? ITEM_DOCUMENT : item->kind;
  JsonObject *content, *media;

  switch (kind)
    {
    case ITEM_PHOTO:
      content = vg_req ("inputMessagePhoto");
      media = input_media (content, "photo", "inputPhoto", item->path);
      json_object_set_int_member (media, "width", item->width);
      json_object_set_int_member (media, "height", item->height);
      break;
    case ITEM_VIDEO:
      content = vg_req ("inputMessageVideo");
      media = input_media (content, "video", "inputVideo", item->path);
      if (item->thumb && *item->thumb)
        {
          JsonObject *thumb = vg_req_child (media, "thumbnail", "inputThumbnail");

          input_file (thumb, "thumbnail", item->thumb);
          json_object_set_int_member (thumb, "width", item->thumb_width);
          json_object_set_int_member (thumb, "height", item->thumb_height);
        }
      json_object_set_int_member (media, "duration", item->duration);
      json_object_set_int_member (media, "width", item->width);
      json_object_set_int_member (media, "height", item->height);
      /* an MP4 plays as it downloads (its index first or not: TDLib and the clients read either) */
      json_object_set_boolean_member (media, "supports_streaming",
                                      has_extension (item->name, (const char *[]) { "mp4", "m4v", "mov", NULL }));
      break;
    case ITEM_AUDIO:
      content = vg_req ("inputMessageAudio");
      media = input_media (content, "audio", "inputAudio", item->path);
      json_object_set_int_member (media, "duration", item->duration);
      json_object_set_string_member (media, "title", item->title ? item->title : "");
      json_object_set_string_member (media, "performer", item->performer ? item->performer : "");
      break;
    default:
      content = vg_req ("inputMessageDocument");
      input_media (content, "document", "inputDocument", item->path);
      break;
    }
  set_caption (content, caption);
  return content;
}

static void
on_sent (VgEvent *answer, gpointer owner)
{
  if (g_str_equal (answer->type, "error"))
    vg_ui_toast (owner, answer->text && *answer->text ? answer->text : _("The message was not sent"));
}

static void
set_reply (JsonObject *req, gint64 reply_to)
{
  if (reply_to)
    {
      JsonObject *reply = vg_req_child (req, "reply_to", "inputMessageReplyToMessage");

      json_object_set_int_member (reply, "message_id", reply_to);
    }
}

/* the items, in their order: the photos and videos in albums of ten at most (one alone as a message), the rest each
 * a message of its own; the caption on the first, and the reply too */
static void
send_items (GtkWidget *owner, GPtrArray *items, const char *caption, gint64 chat_id, gint64 reply_to)
{
  g_autoptr (GPtrArray) album = g_ptr_array_new ();
  g_autoptr (GPtrArray) single = g_ptr_array_new ();
  gboolean first = TRUE;

  for (guint i = 0; i < items->len; i++)
    {
      VgAttachItem *item = items->pdata[i];

      if (!item->as_document && (item->kind == ITEM_PHOTO || item->kind == ITEM_VIDEO))
        g_ptr_array_add (album, item);
      else
        g_ptr_array_add (single, item);
    }
  for (guint at = 0; at < album->len; at += ALBUM_MAX)
    {
      guint n = MIN (ALBUM_MAX, album->len - at);
      JsonObject *req = vg_req (n == 1 ? "sendMessage" : "sendMessageAlbum");

      json_object_set_int_member (req, "chat_id", chat_id);
      if (first)
        set_reply (req, reply_to);
      if (n == 1)
        json_object_set_object_member (req, "input_message_content",
                                       content_for (album->pdata[at], first ? caption : NULL));
      else
        {
          JsonArray *contents = json_array_sized_new (n);

          for (guint i = 0; i < n; i++)
            json_array_add_object_element (contents, content_for (album->pdata[at + i],
                                                                  first && i == 0 ? caption : NULL));
          json_object_set_array_member (req, "input_message_contents", contents);
        }
      vg_td_send (vg_app ()->td, req, on_sent, owner);
      first = FALSE;
    }
  for (guint i = 0; i < single->len; i++)
    {
      JsonObject *req = vg_req ("sendMessage");

      json_object_set_int_member (req, "chat_id", chat_id);
      if (first)
        set_reply (req, reply_to);
      json_object_set_object_member (req, "input_message_content", content_for (single->pdata[i],
                                                                                first ? caption : NULL));
      vg_td_send (vg_app ()->td, req, on_sent, owner);
      first = FALSE;
    }
}

void
vg_attach_cancel (gint64 chat_id, gint64 message_id)
{
  /* TDLib stops the upload of a message not sent yet when it is deleted */
  JsonObject *req = vg_req ("deleteMessages");

  json_object_set_int_member (req, "chat_id", chat_id);
  vg_req_ids (req, "message_ids", &message_id, 1);
  json_object_set_boolean_member (req, "revoke", TRUE);
  vg_td_send (vg_app ()->td, req, NULL, NULL);
}

void
vg_attach_retry (GtkWidget *from, gint64 chat_id, gint64 message_id)
{
  /* the failed message goes, and a new one is sent in its place */
  JsonObject *req = vg_req ("resendMessages");

  json_object_set_int_member (req, "chat_id", chat_id);
  vg_req_ids (req, "message_ids", &message_id, 1);
  vg_td_send (vg_app ()->td, req, on_sent, from);
}

/* ---- a sheet: the gallery, or the files picked ---- */

typedef struct {
  GtkWidget    *sheet;
  GWeakRef      page;
  VgAttachSent  sent;
  gint64        chat_id, reply_to;
  VgAttachKind  kind;
  gboolean      gallery;
  GListStore   *items;            /* VgAttachItem */
  GPtrArray    *selected;         /* VgAttachItem: the gallery's, in the order tapped; the picked: all of them */
  GPtrArray    *pictures;         /* the widgets showing an item's picture (tiles, rows' pictures) */
  GCancellable *cancel;
  GtkWidget    *stack, *grid, *empty, *loading, *rows, *caption, *send, *note;
  gboolean      preparing;        /* the items read before they are sent */
  char         *note_text;
  double        scale;            /* the page's device pixels a px */
} Attach;

static void
attach_free (gpointer data)
{
  Attach *a = data;

  g_cancellable_cancel (a->cancel);
  g_object_unref (a->cancel);
  g_weak_ref_clear (&a->page);
  g_clear_object (&a->items);
  g_ptr_array_unref (a->selected);
  g_ptr_array_unref (a->pictures);
  g_free (a->note_text);
  g_free (a);
}

static Attach *
attach_of (GtkWidget *sheet)
{
  return sheet ? g_object_get_data (G_OBJECT (sheet), "vg-attach") : NULL;
}

/* the sheet open over `window`, if any */
static Attach *
attach_in (GtkWidget *window)
{
  GtkOverlay *overlay = window ? vibeos_window_get_overlay (window) : NULL;

  for (GtkWidget *child = overlay ? gtk_widget_get_last_child (GTK_WIDGET (overlay)) : NULL; child;
       child = gtk_widget_get_prev_sibling (child))
    if (attach_of (child))
      return attach_of (child);
  return NULL;
}

/* ---- a picture of an item (a tile of the gallery, a picked one's) ---- */

#define VG_TYPE_ATTACH_PICTURE (vg_attach_picture_get_type ())
G_DECLARE_FINAL_TYPE (VgAttachPicture, vg_attach_picture, VG, ATTACH_PICTURE, GtkWidget)

struct _VgAttachPicture {
  GtkWidget      parent;
  VgAttachItem  *item;
  GdkTexture    *texture;
  VgMediaHandle *handle;
  gboolean       tile;            /* a gallery's: square, its selection drawn on it */
  int            size;            /* the texture's size asked for, px */
  GPtrArray     *registry;        /* the sheet's pictures (a reference): it is in it while it is alive */
  PangoLayout   *length, *number; /* a video's length; its number among those selected */
  int            shown_number;
};

G_DEFINE_FINAL_TYPE (VgAttachPicture, vg_attach_picture, GTK_TYPE_WIDGET)

static void
on_picture (GdkTexture *texture, gpointer data)
{
  VgAttachPicture *self = data;

  self->handle = NULL;
  g_set_object (&self->texture, texture);
  if (self->length)
    {
      int duration = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (texture), "vg-duration"));
      g_autofree char *text = duration > 0 ? vg_format_duration (duration) : NULL;

      pango_layout_set_text (self->length, text ? text : "", -1);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
picture_unbind (VgAttachPicture *self)
{
  vg_media_cancel (&self->handle);
  g_clear_object (&self->texture);
  g_clear_object (&self->item);
}

static void
picture_bind (VgAttachPicture *self, VgAttachItem *item)
{
  GdkTexture *texture;

  picture_unbind (self);
  self->item = g_object_ref (item);
  self->shown_number = -1;
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  item->kind == ITEM_VIDEO ? _("Video") : _("Photo"), -1);
  if (item->kind != ITEM_PHOTO && item->kind != ITEM_VIDEO)
    return;
  /* the newest asked for first (vg-media.h): the tiles on screen */
  texture = vg_media_get_local (vg_app ()->media, item->path, item->mtime, item->kind == ITEM_VIDEO, self->size,
                                on_picture, self, &self->handle);
  if (texture)
    self->texture = g_object_ref (texture);
  if (self->length)
    {
      int duration = texture ? GPOINTER_TO_INT (g_object_get_data (G_OBJECT (texture), "vg-duration")) : 0;
      g_autofree char *text = duration > 0 ? vg_format_duration (duration) : NULL;

      pango_layout_set_text (self->length, text ? text : "", -1);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_attach_picture_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgAttachPicture *self = VG_ATTACH_PICTURE (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  double radius = self->tile ? 0 : 10;
  GdkRGBA empty = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), white = vibeos_color (VIBEOS_WHITE);
  GdkRGBA scrim = { 0, 0, 0, 0.45 };
  int order = self->item ? self->item->order : 0;

  if (self->texture)
    vg_draw_picture (snapshot, self->texture, 0, 0, w, h, radius);
  else
    vg_draw_rect (snapshot, 0, 0, w, h, radius, &empty);
  if (!self->item)
    return;
  if (self->item->kind == ITEM_VIDEO)
    {
      if (self->tile && self->length && *pango_layout_get_text (self->length))
        {
          int lw, lh;

          vg_draw_size (self->length, &lw, &lh);
          vg_draw_rect (snapshot, 6, h - lh - 10, lw + 12, lh + 4, (lh + 4) / 2.0, &scrim);
          vg_draw_text (snapshot, self->length, 12, h - lh - 8, &white);
        }
      else if (!self->tile)
        vg_draw_icon (snapshot, widget, "vg-play-symbolic", w / 2 - 8, h / 2 - 8, 16, &white);
    }
  if (!self->tile)
    return;
  if (order)
    {
      /* selected: dimmed, and its number in the order tapped */
      GdkRGBA dim = { 0, 0, 0, 0.25 }, primary = vibeos_color (VIBEOS_PRIMARY), on = vibeos_color (VIBEOS_ON_PRIMARY);
      int lw, lh;

      if (order != self->shown_number)
        {
          g_autofree char *number = g_strdup_printf ("%d", order);

          pango_layout_set_text (self->number, number, -1);
          self->shown_number = order;
        }
      gtk_snapshot_append_color (snapshot, &dim, &GRAPHENE_RECT_INIT (0, 0, w, h));
      vg_draw_rect (snapshot, w - 32, 6, 26, 26, 13, &white);
      vg_draw_rect (snapshot, w - 30, 8, 22, 22, 11, &primary);
      vg_draw_size (self->number, &lw, &lh);
      vg_draw_text (snapshot, self->number, w - 19 - lw / 2.0, 19 - lh / 2.0, &on);
    }
  else
    {
      /* a ring: it can be selected */
      GdkRGBA shade = { 0, 0, 0, 0.2 };

      vg_draw_rect (snapshot, w - 32, 6, 26, 26, 13, &shade);
      vg_draw_ring (snapshot, w - 19, 19, 11, 2, 1, &white);
    }
}

static GtkSizeRequestMode
vg_attach_picture_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
vg_attach_picture_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                           int *minimum_baseline, int *natural_baseline)
{
  VgAttachPicture *self = VG_ATTACH_PICTURE (widget);
  int side = self->tile ? TILE : ROW_PICTURE;

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = side;
      *natural = self->tile ? TILE + 16 : side;
    }
  else
    /* square: as tall as it is wide */
    *minimum = *natural = self->tile && for_size > 0 ? for_size : side;
}

static void
vg_attach_picture_dispose (GObject *object)
{
  VgAttachPicture *self = VG_ATTACH_PICTURE (object);

  picture_unbind (self);
  if (self->registry)
    {
      g_ptr_array_remove (self->registry, self);
      g_clear_pointer (&self->registry, g_ptr_array_unref);
    }
  g_clear_object (&self->length);
  g_clear_object (&self->number);
  G_OBJECT_CLASS (vg_attach_picture_parent_class)->dispose (object);
}

static void
vg_attach_picture_class_init (VgAttachPictureClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_attach_picture_dispose;
  widget_class->snapshot = vg_attach_picture_snapshot;
  widget_class->measure = vg_attach_picture_measure;
  widget_class->get_request_mode = vg_attach_picture_request_mode;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void
vg_attach_picture_init (VgAttachPicture *self)
{
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

static GtkWidget *
picture_new (Attach *a, gboolean tile)
{
  VgAttachPicture *self = g_object_new (VG_TYPE_ATTACH_PICTURE, NULL);

  self->tile = tile;
  /* to a few sizes, so that the cache keeps one of each picture */
  self->size = ((int) ((tile ? TILE + 24 : ROW_PICTURE) * a->scale) + 127) / 128 * 128;
  if (tile)
    {
      self->length = vg_draw_layout (GTK_WIDGET (self), 12, 500);
      self->number = vg_draw_layout (GTK_WIDGET (self), 13, 600);
    }
  self->registry = g_ptr_array_ref (a->pictures);
  g_ptr_array_add (a->pictures, self);
  return GTK_WIDGET (self);
}

/* ---- the line over Send, and Send ---- */

static void
update_bottom (Attach *a)
{
  GString *note = g_string_new (NULL);
  gint64 total = 0;
  gboolean can = a->selected->len > 0 && !a->preparing;
  g_autofree char *error = NULL;

  for (guint i = 0; i < a->selected->len; i++)
    {
      VgAttachItem *item = a->selected->pdata[i];

      total += item->size;
      if (!error)
        error = too_large (item);
      if (!a->gallery && (!item->probed || !item->readable))
        can = FALSE;
      if (!a->gallery && item->probed && !item->readable && !error)
        error = g_strdup (_("This file cannot be read"));
    }
  if (error)
    can = FALSE;
  if (a->preparing || (!a->gallery && a->selected->len && !error && !can))
    g_string_append (note, _("Preparing…"));
  else if (error)
    g_string_append (note, error);
  else if (a->selected->len)
    {
      g_autofree char *size = vg_format_size (total);

      /* TRANSLATORS: what is about to be sent: "3 items, 4.2 MB" */
      g_string_append_printf (note, g_dngettext (NULL, "%u item, %s", "%u items, %s", a->selected->len),
                              a->selected->len, size);
      if (total >= LARGE)
        g_string_append_printf (note, "\n%s", _("Large files upload while VibeGram is open"));
    }
  g_free (a->note_text);
  a->note_text = g_string_free (note, FALSE);
  gtk_label_set_text (GTK_LABEL (a->note), a->note_text);
  gtk_widget_set_visible (a->note, *a->note_text != '\0');
  if (error)
    gtk_widget_add_css_class (a->note, "vg-attach-error");
  else
    gtk_widget_remove_css_class (a->note, "vg-attach-error");
  gtk_widget_set_sensitive (a->send, can);
}

static void
redraw_pictures (Attach *a)
{
  for (guint i = 0; i < a->pictures->len; i++)
    gtk_widget_queue_draw (a->pictures->pdata[i]);
}

static void row_details (GtkWidget *row);

static void
on_probed (GObject *source, GAsyncResult *result, gpointer data)
{
  Attach *a = attach_of (GTK_WIDGET (source));
  g_autoptr (GError) error = NULL;
  g_autoptr (GtkWidget) page = NULL;
  g_autofree char *caption = NULL;
  gboolean send = GPOINTER_TO_INT (data);

  if (!g_task_propagate_boolean (G_TASK (result), &error) || !a)
    return;
  a->preparing = FALSE;
  if (!send)
    {
      /* the picked: their sizes, lengths and titles now */
      for (GtkWidget *row = gtk_widget_get_first_child (a->rows); row; row = gtk_widget_get_next_sibling (row))
        row_details (row);
      update_bottom (a);
      return;
    }
  for (guint i = 0; i < a->selected->len; i++)
    {
      VgAttachItem *item = a->selected->pdata[i];
      g_autofree char *large = too_large (item);

      if (large || !item->readable)
        {
          vg_ui_toast (a->sheet, large ? large : _("This file cannot be read"));
          update_bottom (a);
          return;
        }
    }
  caption = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (a->caption))));
  page = g_weak_ref_get (&a->page);
  send_items (page ? page : a->sheet, a->selected, *caption ? caption : NULL, a->chat_id, a->reply_to);
  if (page && a->sent)
    a->sent (page);
  vibeos_sheet_close (VIBEOS_SHEET (a->sheet));
}

/* the items read (sizes, lengths, a video's frame), then sent when `send` */
static void
probe (Attach *a, gboolean send)
{
  g_autoptr (GTask) task = g_task_new (a->sheet, a->cancel, on_probed, GINT_TO_POINTER (send));
  GPtrArray *items = g_ptr_array_new_with_free_func (g_object_unref);

  for (guint i = 0; i < a->selected->len; i++)
    g_ptr_array_add (items, g_object_ref (a->selected->pdata[i]));
  g_task_set_task_data (task, items, (GDestroyNotify) g_ptr_array_unref);
  a->preparing = TRUE;
  update_bottom (a);
  g_task_run_in_thread (task, probe_thread);
}

static void
on_send (GtkWidget *button, Attach *a)
{
  if (!a->selected->len || a->preparing)
    return;
  probe (a, TRUE);
}

static void
on_closed (GtkWidget *sheet, Attach *a)
{
  g_cancellable_cancel (a->cancel);
}

/* the caption and Send under the sheet's content */
static GtkWidget *
bottom_new (Attach *a)
{
  GtkWidget *bar = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);

  gtk_widget_add_css_class (bar, "vg-attach-bar");
  a->note = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (a->note), 0);
  gtk_label_set_wrap (GTK_LABEL (a->note), TRUE);
  gtk_widget_add_css_class (a->note, "vg-attach-note");
  gtk_widget_set_visible (a->note, FALSE);
  gtk_box_append (GTK_BOX (bar), a->note);
  a->caption = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (a->caption), _("Add a caption"));
  gtk_widget_add_css_class (a->caption, "vg-attach-caption");
  gtk_widget_set_hexpand (a->caption, TRUE);
  gtk_box_append (GTK_BOX (row), a->caption);
  a->send = vg_ui_icon_button ("vg-send-symbolic", _("Send"));
  gtk_widget_add_css_class (a->send, "vg-send");
  gtk_widget_set_sensitive (a->send, FALSE);
  g_signal_connect (a->send, "clicked", G_CALLBACK (on_send), a);
  gtk_box_append (GTK_BOX (row), a->send);
  gtk_box_append (GTK_BOX (bar), row);
  return bar;
}

static Attach *
attach_new (GtkWidget *page, const char *title, VgAttachKind kind, gboolean gallery, gint64 chat_id,
            gint64 reply_to, VgAttachSent sent)
{
  Attach *a = g_new0 (Attach, 1);

  a->sheet = vibeos_sheet_new (title);
  gtk_widget_add_css_class (a->sheet, "vg-attach-sheet");
  g_weak_ref_init (&a->page, page);
  a->scale = MAX (vibeos_device_scale (page), 1);
  a->sent = sent;
  a->chat_id = chat_id;
  a->reply_to = reply_to;
  a->kind = kind;
  a->gallery = gallery;
  a->items = g_list_store_new (VG_TYPE_ATTACH_ITEM);
  a->selected = g_ptr_array_new_with_free_func (g_object_unref);
  /* shared with the pictures, which take themselves out of it as they go */
  a->pictures = g_ptr_array_new ();
  a->cancel = g_cancellable_new ();
  g_object_set_data_full (G_OBJECT (a->sheet), "vg-attach", a, attach_free);
  g_signal_connect (a->sheet, "closed", G_CALLBACK (on_closed), a);
  return a;
}

/* ---- the gallery ---- */

typedef struct {
  char  *path;
  gint64 mtime;
} Found;

static int
by_newest (gconstpointer a, gconstpointer b)
{
  const VgAttachItem *x = *(VgAttachItem **) a, *y = *(VgAttachItem **) b;

  return x->mtime < y->mtime ? 1 : x->mtime > y->mtime ? -1 : g_strcmp0 (x->path, y->path);
}

static void
scan_dir (const char *dir, int depth, GPtrArray *found, GHashTable *seen, GCancellable *cancel)
{
  g_autoptr (GDir) d = g_dir_open (dir, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d)) && !g_cancellable_is_cancelled (cancel))
    {
      g_autofree char *path = NULL;

      /* hidden ones, and the Camera's half-written ".pending-" files, left out */
      if (name[0] == '.')
        continue;
      path = g_build_filename (dir, name, NULL);
      if (g_file_test (path, G_FILE_TEST_IS_DIR))
        {
          if (depth > 0 && !g_file_test (path, G_FILE_TEST_IS_SYMLINK) && g_hash_table_add (seen, g_strdup (path)))
            scan_dir (path, depth - 1, found, seen, cancel);
        }
      else if (has_extension (name, photo_extensions) || has_extension (name, video_extensions))
        {
          VgAttachItem *item = item_new (path, VG_ATTACH_MEDIA);

          if (item && item->size > 0)
            g_ptr_array_add (found, item);
          else if (item)
            g_object_unref (item);
        }
    }
}

/* the user's Pictures and Videos (with the Camera's folders and Screenshots inside them), XDG's or $HOME's */
static char **
gallery_roots (void)
{
  GPtrArray *roots = g_ptr_array_new ();
  const GUserDirectory dirs[] = { G_USER_DIRECTORY_PICTURES, G_USER_DIRECTORY_VIDEOS };
  const char *fallbacks[] = { "Pictures", "Videos" };

  for (guint i = 0; i < G_N_ELEMENTS (dirs); i++)
    {
      const char *dir = g_get_user_special_dir (dirs[i]);

      /* XDG's Pictures is $HOME when it is not set up: not the whole home */
      if (!dir || g_str_equal (dir, g_get_home_dir ()))
        g_ptr_array_add (roots, g_build_filename (g_get_home_dir (), fallbacks[i], NULL));
      else
        g_ptr_array_add (roots, g_strdup (dir));
    }
  g_ptr_array_add (roots, NULL);
  return (char **) g_ptr_array_free (roots, FALSE);
}

static void
scan_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  g_auto (GStrv) roots = gallery_roots ();
  g_autoptr (GHashTable) seen = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  GPtrArray *found = g_ptr_array_new_with_free_func (g_object_unref);

  for (char **r = roots; *r; r++)
    if (g_hash_table_add (seen, g_strdup (*r)))
      scan_dir (*r, SCAN_DEPTH, found, seen, cancel);
  g_ptr_array_sort (found, by_newest);
  if (found->len > SCAN_MAX)
    g_ptr_array_set_size (found, SCAN_MAX);
  g_task_return_pointer (task, found, (GDestroyNotify) g_ptr_array_unref);
}

static void
on_scanned (GObject *source, GAsyncResult *result, gpointer data)
{
  Attach *a = attach_of (GTK_WIDGET (source));
  g_autoptr (GPtrArray) found = g_task_propagate_pointer (G_TASK (result), NULL);

  if (!found || !a)
    return;
  g_list_store_splice (a->items, 0, 0, found->pdata, found->len);
  gtk_stack_set_visible_child (GTK_STACK (a->stack), found->len ? a->grid : a->empty);
}

static void
toggle (Attach *a, VgAttachItem *item)
{
  if (item->order)
    {
      g_ptr_array_remove (a->selected, item);
      item->order = 0;
      for (guint i = 0; i < a->selected->len; i++)
        ((VgAttachItem *) a->selected->pdata[i])->order = i + 1;
    }
  else
    {
      g_autofree char *large = too_large (item);

      if (large)
        {
          vg_ui_toast (a->sheet, large);
          return;
        }
      if (a->selected->len >= SELECT_MAX)
        {
          vg_ui_toast (a->sheet, _("Up to 20 at a time"));
          return;
        }
      g_ptr_array_add (a->selected, g_object_ref (item));
      item->order = a->selected->len;
    }
  redraw_pictures (a);
  update_bottom (a);
}

static void
on_tile_activate (GtkGridView *grid, guint position, Attach *a)
{
  g_autoptr (VgAttachItem) item = g_list_model_get_item (G_LIST_MODEL (a->items), position);

  if (item && !a->preparing)
    toggle (a, item);
}

static void
on_tile_setup (GtkSignalListItemFactory *factory, GtkListItem *list_item, Attach *a)
{
  gtk_list_item_set_child (list_item, picture_new (a, TRUE));
}

static void
on_tile_bind (GtkSignalListItemFactory *factory, GtkListItem *list_item, Attach *a)
{
  picture_bind (VG_ATTACH_PICTURE (gtk_list_item_get_child (list_item)), gtk_list_item_get_item (list_item));
}

static void
on_tile_unbind (GtkSignalListItemFactory *factory, GtkListItem *list_item, Attach *a)
{
  picture_unbind (VG_ATTACH_PICTURE (gtk_list_item_get_child (list_item)));
}

static void
on_browse_picked (GObject *source, GAsyncResult *result, gpointer data)
{
  GWeakRef *ref = data;
  g_autoptr (GtkWidget) sheet = g_weak_ref_get (ref);
  g_autoptr (GListModel) files = gtk_file_dialog_open_multiple_finish (GTK_FILE_DIALOG (source), result, NULL);
  Attach *a = attach_of (sheet);
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);
  g_autoptr (GtkWidget) page = NULL;

  g_weak_ref_clear (ref);
  g_free (ref);
  if (!files || !a || !(page = g_weak_ref_get (&a->page)))
    return;
  for (guint i = 0; i < g_list_model_get_n_items (files); i++)
    {
      g_autoptr (GFile) file = g_list_model_get_item (files, i);
      char *path = g_file_get_path (file);

      if (path)
        g_ptr_array_add (paths, path);
    }
  g_ptr_array_add (paths, NULL);
  if (paths->len > 1)
    {
      vg_attach_picked (page, VG_ATTACH_MEDIA, (const char *const *) paths->pdata, a->chat_id, a->reply_to,
                        a->sent);
      vibeos_sheet_close (VIBEOS_SHEET (a->sheet));
    }
}

static GtkFileFilter *
filter_new (const char *name, const char *const *types, const char *const *const *extensions)
{
  GtkFileFilter *filter = gtk_file_filter_new ();

  gtk_file_filter_set_name (filter, name);
  for (const char *const *t = types; *t; t++)
    gtk_file_filter_add_mime_type (filter, *t);
  for (const char *const *const *list = extensions; list && *list; list++)
    for (const char *const *e = *list; *e; e++)
      gtk_file_filter_add_suffix (filter, *e);
  return filter;
}

static void
dialog_filter (GtkFileDialog *dialog, GtkFileFilter *filter)
{
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, filter);
}

static void
on_browse (GtkWidget *button, Attach *a)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) filter = filter_new (_("Photos and videos"), (const char *[]) { "image/*", "video/*", NULL },
                                                 (const char *const *const[]) { photo_extensions, video_extensions,
                                                                                NULL });
  GWeakRef *ref = g_new0 (GWeakRef, 1);

  g_weak_ref_init (ref, a->sheet);
  gtk_file_dialog_set_title (dialog, _("Photos and videos"));
  dialog_filter (dialog, filter);
  gtk_file_dialog_open_multiple (dialog, GTK_WINDOW (gtk_widget_get_root (a->sheet)), NULL, on_browse_picked, ref);
}

static void
open_gallery (GtkWidget *page, gint64 chat_id, gint64 reply_to, VgAttachSent sent)
{
  Attach *a = attach_new (page, _("Gallery"), VG_ATTACH_MEDIA, TRUE, chat_id, reply_to, sent);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8), *label, *browse, *grid;
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  g_autoptr (GTask) task = NULL;

  /* the newest photos and videos, and a way to others */
  gtk_widget_add_css_class (top, "vg-attach-top");
  label = gtk_label_new (_("Photos and videos"));
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_widget_add_css_class (label, "vg-attach-heading");
  gtk_box_append (GTK_BOX (top), label);
  browse = gtk_button_new_with_label (_("Browse files…"));
  gtk_widget_add_css_class (browse, "flat");
  gtk_widget_add_css_class (browse, "vg-attach-browse");
  g_signal_connect (browse, "clicked", G_CALLBACK (on_browse), a);
  gtk_box_append (GTK_BOX (top), browse);
  gtk_box_append (GTK_BOX (box), top);

  g_signal_connect (factory, "setup", G_CALLBACK (on_tile_setup), a);
  g_signal_connect (factory, "bind", G_CALLBACK (on_tile_bind), a);
  g_signal_connect (factory, "unbind", G_CALLBACK (on_tile_unbind), a);
  grid = gtk_grid_view_new (GTK_SELECTION_MODEL (gtk_no_selection_new (G_LIST_MODEL (g_object_ref (a->items)))),
                            factory);
  gtk_grid_view_set_min_columns (GTK_GRID_VIEW (grid), 3);
  gtk_grid_view_set_max_columns (GTK_GRID_VIEW (grid), 8);
  gtk_grid_view_set_single_click_activate (GTK_GRID_VIEW (grid), TRUE);
  gtk_widget_add_css_class (grid, "vg-attach-grid");
  g_signal_connect (grid, "activate", G_CALLBACK (on_tile_activate), a);
  /* the grid's scroller: what the stack shows once the gallery is read */
  a->grid = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (a->grid), grid);
  a->empty = vg_ui_empty_state ("vg-gallery-symbolic", _("No photos or videos"),
                                _("Photos and videos from the camera, screenshots and your Pictures and Videos "
                                  "folders show here"));
  a->loading = gtk_spinner_new ();
  gtk_spinner_set_spinning (GTK_SPINNER (a->loading), TRUE);
  gtk_widget_set_size_request (a->loading, 32, 32);
  gtk_widget_set_halign (a->loading, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (a->loading, GTK_ALIGN_CENTER);
  a->stack = gtk_stack_new ();
  gtk_stack_add_child (GTK_STACK (a->stack), a->loading);
  gtk_stack_add_child (GTK_STACK (a->stack), a->grid);
  gtk_stack_add_child (GTK_STACK (a->stack), a->empty);
  gtk_widget_set_vexpand (a->stack, TRUE);
  gtk_box_append (GTK_BOX (box), a->stack);
  gtk_box_append (GTK_BOX (box), bottom_new (a));
  update_bottom (a);

  vibeos_sheet_set_content (VIBEOS_SHEET (a->sheet), box);
  vibeos_sheet_set_full_height (VIBEOS_SHEET (a->sheet), TRUE);
  vibeos_sheet_set_content_width (VIBEOS_SHEET (a->sheet), 600);
  vibeos_sheet_present (VIBEOS_SHEET (a->sheet), page);
  task = g_task_new (a->sheet, a->cancel, on_scanned, NULL);
  g_task_run_in_thread (task, scan_thread);
}

/* ---- the files picked ---- */

/* a picked item's row: its picture or an icon, its name, its size and what was read of it */
static void
row_details (GtkWidget *row)
{
  VgAttachItem *item = g_object_get_data (G_OBJECT (row), "vg-attach-item");
  GtkWidget *details = g_object_get_data (G_OBJECT (row), "vg-attach-details");
  GString *line = g_string_new (NULL);
  g_autofree char *size = vg_format_size (item->size);

  g_string_append (line, size);
  if (item->probed && item->duration > 0 && !item->as_document)
    {
      g_autofree char *length = vg_format_duration (item->duration);

      g_string_append_printf (line, " · %s", length);
    }
  if (item->probed && item->kind == ITEM_AUDIO && !item->as_document && (*item->title || *item->performer))
    g_string_append_printf (line, " · %s%s%s", item->performer, *item->performer && *item->title ? " – " : "",
                            item->title);
  if (item->probed && item->kind == ITEM_PHOTO && item->as_document)
    g_string_append_printf (line, " · %s", _("sent as a file"));
  gtk_label_set_text (GTK_LABEL (details), line->str);
  g_string_free (line, TRUE);
}

static GtkWidget *
row_new (Attach *a, VgAttachItem *item)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2), *name, *details;

  gtk_widget_add_css_class (row, "vg-attach-row");
  if (item->kind == ITEM_PHOTO || item->kind == ITEM_VIDEO)
    {
      GtkWidget *picture = picture_new (a, FALSE);

      picture_bind (VG_ATTACH_PICTURE (picture), item);
      gtk_box_append (GTK_BOX (row), picture);
    }
  else
    {
      GtkWidget *icon = gtk_image_new_from_icon_name (item->kind == ITEM_AUDIO ? "vg-music-symbolic"
                                                                                : "vg-file-symbolic");

      gtk_image_set_pixel_size (GTK_IMAGE (icon), 20);
      gtk_widget_set_size_request (icon, ROW_PICTURE, ROW_PICTURE);
      gtk_widget_add_css_class (icon, "vg-attach-icon");
      gtk_box_append (GTK_BOX (row), icon);
    }
  name = gtk_label_new (item->name);
  gtk_label_set_xalign (GTK_LABEL (name), 0);
  gtk_label_set_ellipsize (GTK_LABEL (name), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_add_css_class (name, "vg-attach-name");
  details = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (details), 0);
  gtk_label_set_ellipsize (GTK_LABEL (details), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (details, "vg-attach-details");
  gtk_box_append (GTK_BOX (texts), name);
  gtk_box_append (GTK_BOX (texts), details);
  gtk_widget_set_valign (texts, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (texts, TRUE);
  gtk_box_append (GTK_BOX (row), texts);
  g_object_set_data_full (G_OBJECT (row), "vg-attach-item", g_object_ref (item), g_object_unref);
  g_object_set_data (G_OBJECT (row), "vg-attach-details", details);
  row_details (row);
  return row;
}

void
vg_attach_picked (GtkWidget *page, VgAttachKind kind, const char *const *paths, gint64 chat_id, gint64 reply_to,
                  VgAttachSent sent)
{
  const char *title = kind == VG_ATTACH_FILE ? _("Send a file")
                      : kind == VG_ATTACH_AUDIO ? _("Send audio") : _("Send photos and videos");
  Attach *a;
  GtkWidget *box, *scroll;

  if (!paths || !paths[0] || !gtk_widget_get_root (page))
    return;
  a = attach_new (page, title, kind, FALSE, chat_id, reply_to, sent);
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  a->rows = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (a->rows, "vg-attach-rows");
  for (const char *const *p = paths; *p; p++)
    {
      g_autoptr (VgAttachItem) item = item_new (*p, kind);

      if (!item)
        continue;
      g_list_store_append (a->items, item);
      g_ptr_array_add (a->selected, g_object_ref (item));
      gtk_box_append (GTK_BOX (a->rows), row_new (a, item));
    }
  if (!a->selected->len)
    {
      vg_ui_toast (page, _("This file cannot be read"));
      g_object_ref_sink (a->sheet);
      g_object_unref (a->sheet);
      return;
    }
  scroll = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
  gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 340);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), a->rows);
  gtk_box_append (GTK_BOX (box), scroll);
  gtk_box_append (GTK_BOX (box), bottom_new (a));
  vibeos_sheet_set_content (VIBEOS_SHEET (a->sheet), box);
  vibeos_sheet_set_content_width (VIBEOS_SHEET (a->sheet), 480);
  vibeos_sheet_present (VIBEOS_SHEET (a->sheet), page);
  /* read at once: the lengths, the titles, whether each can go */
  probe (a, FALSE);
}

/* ---- the menu and its entries ---- */

typedef struct {
  GWeakRef     page;
  gint64       chat_id, reply_to;
  VgAttachSent sent;
  VgAttachKind kind;
} Open;

static void
open_free (Open *o)
{
  g_weak_ref_clear (&o->page);
  g_free (o);
}

static Open *
open_new (GtkWidget *page, gint64 chat_id, gint64 reply_to, VgAttachSent sent, VgAttachKind kind)
{
  Open *o = g_new0 (Open, 1);

  g_weak_ref_init (&o->page, page);
  o->chat_id = chat_id;
  o->reply_to = reply_to;
  o->sent = sent;
  o->kind = kind;
  return o;
}

/* one file or more, each sent as a message of its own */
static void
on_file_picked (GObject *source, GAsyncResult *result, gpointer data)
{
  Open *o = data;
  g_autoptr (GListModel) files = gtk_file_dialog_open_multiple_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_autoptr (GtkWidget) page = g_weak_ref_get (&o->page);
  g_autoptr (GPtrArray) paths = g_ptr_array_new_with_free_func (g_free);

  for (guint i = 0; files && i < g_list_model_get_n_items (files); i++)
    {
      g_autoptr (GFile) file = g_list_model_get_item (files, i);
      char *path = g_file_get_path (file);

      if (path)
        g_ptr_array_add (paths, path);
    }
  g_ptr_array_add (paths, NULL);
  if (paths->len > 1 && page)
    vg_attach_picked (page, o->kind, (const char *const *) paths->pdata, o->chat_id, o->reply_to, o->sent);
  open_free (o);
}

static void
pick_file (GtkWidget *page, VgAttachKind kind, gint64 chat_id, gint64 reply_to, VgAttachSent sent)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();

  if (kind == VG_ATTACH_AUDIO)
    {
      g_autoptr (GtkFileFilter) filter = filter_new (_("Audio"), (const char *[]) { "audio/*", NULL },
                                                     (const char *const *const[]) { audio_extensions, NULL });

      gtk_file_dialog_set_title (dialog, _("Audio"));
      dialog_filter (dialog, filter);
    }
  else
    /* any file, with no filter */
    gtk_file_dialog_set_title (dialog, _("File"));
  gtk_file_dialog_open_multiple (dialog, GTK_WINDOW (gtk_widget_get_root (page)), NULL, on_file_picked,
                                 open_new (page, chat_id, reply_to, sent, kind));
}

void
vg_attach_open (GtkWidget *page, const char *entry, gint64 chat_id, gint64 reply_to, VgAttachSent sent)
{
  if (!gtk_widget_get_root (page))
    return;
  if (g_str_equal (entry, "gallery"))
    open_gallery (page, chat_id, reply_to, sent);
  else if (g_str_equal (entry, "file"))
    pick_file (page, VG_ATTACH_FILE, chat_id, reply_to, sent);
  else if (g_str_equal (entry, "audio"))
    pick_file (page, VG_ATTACH_AUDIO, chat_id, reply_to, sent);
}

typedef struct {
  Open       *open;
  const char *entry;
} Row;

static void
menu_row (gpointer data)
{
  Row *row = data;
  g_autoptr (GtkWidget) page = g_weak_ref_get (&row->open->page);

  if (page)
    vg_attach_open (page, row->entry, row->open->chat_id, row->open->reply_to, row->open->sent);
}

static void
rows_free (gpointer data)
{
  Row *rows = data;

  open_free (rows[0].open);
  g_free (rows);
}

void
vg_attach_menu (GtkWidget *anchor, GtkWidget *page, gint64 chat_id, gint64 reply_to, VgAttachSent sent)
{
  VibeosMenu *menu = vibeos_menu_new ();
  Row *rows = g_new0 (Row, 3);
  Open *o = open_new (page, chat_id, reply_to, sent, VG_ATTACH_MEDIA);
  const char *entries[] = { "gallery", "file", "audio" };
  const char *labels[] = { _("Gallery"), _("File"), _("Audio") };

  for (guint i = 0; i < 3; i++)
    {
      rows[i].open = o;
      rows[i].entry = entries[i];
      vibeos_menu_append (menu, labels[i], menu_row, &rows[i]);
    }
  /* the rows' data, as long as the menu */
  g_object_set_data_full (G_OBJECT (menu), "vg-attach-rows", rows, rows_free);
  vibeos_menu_present (menu, anchor);
}

/* ---- the tests ---- */

gboolean
vg_attach_step (GtkWidget *window, const char *what)
{
  Attach *a = attach_in (window);
  g_auto (GStrv) parts = g_strsplit (what, ":", 2);
  const char *arg = parts[1] ? parts[1] : "";

  if (!a)
    return FALSE;
  if (g_str_equal (parts[0], "select"))
    {
      g_autoptr (VgAttachItem) item = g_list_model_get_item (G_LIST_MODEL (a->items), atoi (arg));

      if (!item || !a->gallery)
        return FALSE;
      toggle (a, item);
    }
  else if (g_str_equal (parts[0], "caption"))
    gtk_editable_set_text (GTK_EDITABLE (a->caption), arg);
  else if (g_str_equal (parts[0], "send"))
    {
      if (!gtk_widget_get_sensitive (a->send))
        return FALSE;
      on_send (a->send, a);
    }
  else if (g_str_equal (parts[0], "close"))
    vibeos_sheet_close (VIBEOS_SHEET (a->sheet));
  return TRUE;
}

gboolean
vg_attach_get_state (GtkWidget *window, VgAttachState *state)
{
  Attach *a = attach_in (window);
  guint n;

  memset (state, 0, sizeof *state);
  if (!a)
    return FALSE;
  n = g_list_model_get_n_items (G_LIST_MODEL (a->items));
  state->items = n;
  for (guint i = 0; i < a->pictures->len; i++)
    {
      VgAttachPicture *picture = a->pictures->pdata[i];

      if (!picture->texture || !picture->item)
        continue;
      state->pictures++;
      if (picture->tile && GPOINTER_TO_INT (g_object_get_data (G_OBJECT (picture->texture), "vg-duration")) > 0)
        state->durations++;
    }
  state->selected = a->selected->len;
  state->can_send = gtk_widget_get_sensitive (a->send);
  state->note = g_strdup (a->note_text ? a->note_text : "");
  state->paths = g_new0 (char *, n + 1);
  for (guint i = 0; i < n; i++)
    {
      g_autoptr (VgAttachItem) item = g_list_model_get_item (G_LIST_MODEL (a->items), i);

      state->paths[i] = g_strdup (item->path);
    }
  return TRUE;
}

void
vg_attach_state_clear (VgAttachState *state)
{
  g_clear_pointer (&state->note, g_free);
  g_clear_pointer (&state->paths, g_strfreev);
}
