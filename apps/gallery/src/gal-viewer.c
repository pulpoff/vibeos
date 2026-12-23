/* GalViewer (gal-viewer.h). */
#include "gal-viewer.h"
#include "gal-dates.h"
#include "gal-thumb.h"
#include "gal-zoom.h"

#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <vibeos.h>

#define PLAY_SIZE     64.0     /* dp: the round play button on a video */
#define FULL_MAX      8192     /* px: the most a photo is decoded at, zoomed in */
#define KEEP_AROUND   2        /* photos kept decoded either side of the current one */

typedef enum {
  LEVEL_NONE,
  LEVEL_PREVIEW,     /* the x-large thumbnail from the cache, 512 px: at once */
  LEVEL_SCREEN,      /* the screen's size */
  LEVEL_FULL,        /* its own size (up to FULL_MAX), for zooming in */
} Level;

typedef struct {
  GalMedia     *media;
  GdkTexture   *texture;
  Level         level, loading;
  int           long_side;      /* what the screen level was decoded for */
  int           width, height;  /* the photo's own size, upright; 0 until known */
  gboolean      failed, preview_tried;
  GCancellable *cancel;
} Slot;

struct _GalViewer {
  GtkWidget   parent;
  GPtrArray  *media;
  GalZoom     zoom;
  GHashTable *slots;            /* path -> Slot */

  GtkWidget  *top, *bottom, *title, *subtitle, *more, *share, *delete, *details;
  gboolean    bars;
  double      bars_shown;       /* 0 … 1 */
  VibeosAnim *bars_anim;

  GtkGesture *drag, *swipe, *pinch, *click;
  double      swipe_vx, swipe_vy;
  gboolean    swiped;
  gboolean    moved;            /* the finger down (or the last one) went past the slop, or pinched: no tap */
  gboolean    tap_ok;           /* the press is the viewer's (not on a bar) */
  gboolean    double_tapped;    /* the press was a double tap's second */
  guint       tap_timeout;
  double      tap_x, tap_y;
  guint       tick;
  double      pointer_x, pointer_y;
  double      wheel;            /* the wheel's turns toward a page */
};

G_DEFINE_FINAL_TYPE (GalViewer, gal_viewer, GTK_TYPE_WIDGET)

enum { SIG_CLOSE, SIG_INDEX_CHANGED, SIG_ACTION, N_SIGNALS };
static guint signals[N_SIGNALS];

static double
now_ms (void)
{
  return g_get_monotonic_time () / 1000.0;
}

static GalMedia *
item (GalViewer *self, int index)
{
  return self->media && index >= 0 && index < (int) self->media->len ? self->media->pdata[index] : NULL;
}

/* ---- decoding ---------------------------------------------------------------------------------------------------- */

static void
slot_free (Slot *slot)
{
  if (slot->cancel)
    g_cancellable_cancel (slot->cancel);
  g_clear_object (&slot->cancel);
  g_clear_object (&slot->texture);
  gal_media_unref (slot->media);
  g_free (slot);
}

typedef struct {
  char      *path;
  gint64     mtime;
  gboolean   video;
  Level      level;
  int        long_side;
  GdkTexture *texture;
  int        width, height;
} Job;

static void
job_free (Job *job)
{
  g_free (job->path);
  g_clear_object (&job->texture);
  g_free (job);
}

static GdkTexture *
texture_for (GdkPixbuf *pixbuf)
{
  int stride = gdk_pixbuf_get_rowstride (pixbuf), h = gdk_pixbuf_get_height (pixbuf);
  gsize size = (gsize) stride * (h - 1) + gdk_pixbuf_get_width (pixbuf) * gdk_pixbuf_get_n_channels (pixbuf);
  g_autoptr(GBytes) bytes = g_bytes_new_with_free_func (gdk_pixbuf_read_pixels (pixbuf), size, g_object_unref,
                                                        g_object_ref (pixbuf));

  return gdk_memory_texture_new (gdk_pixbuf_get_width (pixbuf), h,
                                 gdk_pixbuf_get_has_alpha (pixbuf) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes,
                                 stride);
}

static void
decode_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Job *job = data;
  g_autoptr(GdkPixbuf) pixbuf = NULL;
  g_autoptr(GError) error = NULL;

  if (job->level == LEVEL_PREVIEW)
    {
      /* a video's picture is its thumbnail, made now if need be (the system's thumbnailer) */
      if (job->video)
        pixbuf = gal_thumb_get (job->path, job->mtime, TRUE, cancellable, NULL);
      else
        pixbuf = gal_thumb_lookup (job->path, job->mtime);
    }
  else
    pixbuf = gal_thumb_load_image (job->path, job->long_side, &job->width, &job->height, &error);
  if (pixbuf && !g_cancellable_is_cancelled (cancellable))
    job->texture = texture_for (pixbuf);
  g_task_return_boolean (task, job->texture != NULL);
}

static void request (GalViewer *self, Slot *slot, Level level);
static void ensure_loaded (GalViewer *self);

static void
on_decoded (GObject *source, GAsyncResult *result, gpointer data)
{
  GalViewer *self;
  Job *job = g_task_get_task_data (G_TASK (result));
  Slot *slot;
  gboolean ok = g_task_propagate_boolean (G_TASK (result), NULL);

  if (g_cancellable_is_cancelled (g_task_get_cancellable (G_TASK (result))))
    return;
  self = GAL_VIEWER (source);
  slot = g_hash_table_lookup (self->slots, job->path);
  if (!slot)
    return;
  slot->loading = LEVEL_NONE;
  g_clear_object (&slot->cancel);
  if (ok && job->level >= slot->level)
    {
      g_set_object (&slot->texture, job->texture);
      slot->level = job->level;
      if (job->level == LEVEL_SCREEN)
        slot->long_side = job->long_side;
      if (job->width > 0)
        {
          slot->width = job->width;
          slot->height = job->height;
        }
    }
  else if (!ok && job->level == LEVEL_PREVIEW)
    {
      /* no thumbnail in the cache: the screen's size next; a video has nothing else */
      slot->preview_tried = TRUE;
      slot->failed = slot->media->video;
    }
  else if (!ok)
    slot->failed = !slot->texture;
  if (ok && job->level == LEVEL_PREVIEW)
    slot->preview_tried = TRUE;
  /* the photo's own size, or the preview's shape until it is known */
  if (item (self, self->zoom.index) == slot->media)
    {
      if (slot->width > 0)
        gal_zoom_set_image_size (&self->zoom, slot->width, slot->height);
      else if (slot->texture)
        gal_zoom_set_image_size (&self->zoom, gdk_texture_get_width (slot->texture),
                                 gdk_texture_get_height (slot->texture));
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
  ensure_loaded (self);
}

static void
request (GalViewer *self, Slot *slot, Level level)
{
  g_autoptr(GTask) task = NULL;
  Job *job;

  if (slot->loading >= level || (slot->loading && level != LEVEL_FULL))
    return;
  if (slot->cancel)
    g_cancellable_cancel (slot->cancel);
  g_clear_object (&slot->cancel);
  slot->cancel = g_cancellable_new ();
  slot->loading = level;
  job = g_new0 (Job, 1);
  job->path = g_strdup (slot->media->path);
  job->mtime = slot->media->mtime;
  job->video = slot->media->video;
  job->level = level;
  if (level == LEVEL_SCREEN)
    {
      double scale = vibeos_device_scale (GTK_WIDGET (self));
      int w = gtk_widget_get_width (GTK_WIDGET (self)), h = gtk_widget_get_height (GTK_WIDGET (self));

      /* the long side of the screen either way up: a turn needs no new decode */
      job->long_side = (int) ceil (MAX (MAX (w, h), 360) * scale);
    }
  else
    job->long_side = FULL_MAX;
  task = g_task_new (self, slot->cancel, on_decoded, NULL);
  g_task_set_task_data (task, job, (GDestroyNotify) job_free);
  g_task_set_priority (task, level == LEVEL_PREVIEW ? G_PRIORITY_HIGH : G_PRIORITY_DEFAULT);
  g_task_run_in_thread (task, decode_thread);
}

static Slot *
slot_for (GalViewer *self, GalMedia *media)
{
  Slot *slot = g_hash_table_lookup (self->slots, media->path);

  if (slot && slot->media->mtime != media->mtime)
    {
      /* the file changed: decoded again */
      g_hash_table_remove (self->slots, media->path);
      slot = NULL;
    }
  if (!slot)
    {
      slot = g_new0 (Slot, 1);
      slot->media = gal_media_ref (media);
      g_hash_table_insert (self->slots, slot->media->path, slot);
    }
  return slot;
}

/* the current photo and its neighbours decoded, the screen's size first, the current one's at its own size when
 * zoomed past what the screen's shows; the others let go */
static void
ensure_loaded (GalViewer *self)
{
  int index = self->zoom.index;
  g_autoptr(GHashTable) keep = g_hash_table_new (g_str_hash, g_str_equal);
  GHashTableIter iter;
  gpointer key, value;
  int order[] = { 0, 1, -1, 2, -2 };

  if (!self->media || !gtk_widget_get_mapped (GTK_WIDGET (self)))
    return;
  for (guint o = 0; o < G_N_ELEMENTS (order); o++)
    {
      GalMedia *m = item (self, index + order[o]);
      Slot *slot;

      if (!m)
        continue;
      slot = slot_for (self, m);
      g_hash_table_add (keep, m->path);
      if (slot->failed)
        continue;
      if (slot->level < LEVEL_PREVIEW && !slot->preview_tried && !slot->loading)
        request (self, slot, LEVEL_PREVIEW);
      else if (m->video || abs (order[o]) > 1)
        continue;
      else if (slot->level < LEVEL_SCREEN && !slot->loading)
        request (self, slot, LEVEL_SCREEN);
      else if (order[o] == 0 && slot->level == LEVEL_SCREEN && slot->texture && !slot->loading)
        {
          /* zoomed past the decoded picture's own pixels: the photo's */
          double shown = gal_zoom_fit_scale (&self->zoom) * self->zoom.zoom * vibeos_device_scale (GTK_WIDGET (self));
          double have = (double) gdk_texture_get_width (slot->texture) / MAX (self->zoom.image_w, 1);

          if (shown > have * 1.1 && slot->width > gdk_texture_get_width (slot->texture))
            request (self, slot, LEVEL_FULL);
        }
    }
  g_hash_table_iter_init (&iter, self->slots);
  while (g_hash_table_iter_next (&iter, &key, &value))
    if (!g_hash_table_contains (keep, key))
      g_hash_table_iter_remove (&iter);
    else if (((Slot *) value)->level == LEVEL_FULL && item (self, index) && strcmp (key, item (self, index)->path))
      {
        /* a full-size photo no longer in front goes back to the screen's size */
        Slot *slot = value;

        g_clear_object (&slot->texture);
        slot->level = LEVEL_NONE;
      }
}

/* ---- the bars ---------------------------------------------------------------------------------------------------- */

static void
update_title (GalViewer *self)
{
  GalMedia *m = item (self, self->zoom.index);
  g_autofree char *date = m ? gal_format_date (m->taken) : NULL;
  g_autofree char *time = m ? gal_format_time (m->taken) : NULL;
  g_autofree char *label = NULL;

  gtk_label_set_text (GTK_LABEL (self->title), date ? date : "");
  gtk_label_set_text (GTK_LABEL (self->subtitle), time ? time : "");
  if (m)
    {
      /* TRANSLATORS: the photo shown, for screen readers: "Photo, Dec 9, 2026, 14:05" */
      label = g_strdup_printf (m->video ? _("Video, %s, %s") : _("Photo, %s, %s"), date, time);
      gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    }
}

static void
on_bars_anim (VibeosAnim *anim, double value, gpointer data)
{
  GalViewer *self = data;

  self->bars_shown = value;
  gtk_widget_set_opacity (self->top, value);
  gtk_widget_set_opacity (self->bottom, value);
  gtk_widget_set_visible (self->top, value > 0);
  gtk_widget_set_visible (self->bottom, value > 0);
}

void
gal_viewer_set_bars_visible (GalViewer *self, gboolean visible)
{
  if (self->bars == !!visible)
    return;
  self->bars = !!visible;
  gtk_widget_set_can_target (self->top, visible);
  gtk_widget_set_can_target (self->bottom, visible);
  if (gtk_widget_get_mapped (GTK_WIDGET (self)))
    vibeos_anim_start (self->bars_anim, self->bars_shown, visible ? 1 : 0, 150, 0, SPONGY_FAST_OUT_SLOW_IN);
  else
    on_bars_anim (self->bars_anim, visible ? 1 : 0, self);
}

static void
emit_action (GalViewer *self, const char *name)
{
  g_signal_emit (self, signals[SIG_ACTION], 0, name);
}

static void
on_back_clicked (GtkWidget *button, GalViewer *self)
{
  g_signal_emit (self, signals[SIG_CLOSE], 0);
}

static void
on_share_clicked (GtkWidget *button, GalViewer *self)
{
  emit_action (self, "share");
}

static void
on_delete_clicked (GtkWidget *button, GalViewer *self)
{
  emit_action (self, "delete");
}

static void
on_details_clicked (GtkWidget *button, GalViewer *self)
{
  emit_action (self, "details");
}

static void
menu_wallpaper (gpointer data)
{
  emit_action (data, "wallpaper");
}

static void
menu_details (gpointer data)
{
  emit_action (data, "details");
}

static void
menu_play (gpointer data)
{
  emit_action (data, "play");
}

static void
on_more_clicked (GtkWidget *button, GalViewer *self)
{
  VibeosMenu *menu = vibeos_menu_new ();
  GalMedia *m = item (self, self->zoom.index);

  if (!m)
    return;
  if (m->video)
    vibeos_menu_append (menu, _("Play in Video Player"), menu_play, self);
  else
    vibeos_menu_append (menu, _("Set as wallpaper"), menu_wallpaper, self);
  vibeos_menu_append (menu, _("Details"), menu_details, self);
  vibeos_menu_present (menu, button);
}

/* a button of the bottom bar: its glyph over its label */
static GtkWidget *
bar_button (const char *icon, const char *label, GCallback clicked, GalViewer *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *text = gtk_label_new (label);
  GtkWidget *button;

  gtk_image_set_pixel_size (GTK_IMAGE (image), 24);
  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (text, "gal-viewer-button-label");
  gtk_widget_add_css_class (text, "vibeos-label-medium");
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), text);
  button = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 16);
  gtk_widget_add_css_class (button, "gal-viewer-button");
  /* three in 336 dp: the width of the narrowest phone, less its margins */
  gtk_widget_set_size_request (button, 112, -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_signal_connect (button, "clicked", clicked, self);
  return button;
}

/* ---- frames ------------------------------------------------------------------------------------------------------ */

static void handle (GalViewer *self, GalZoomResult result);

static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  GalViewer *self = GAL_VIEWER (widget);
  GalZoomResult result = gal_zoom_tick (&self->zoom, gdk_frame_clock_get_frame_time (clock) / 1000.0);

  gtk_widget_queue_draw (widget);
  if (!(result & GAL_ZOOM_ANIMATING))
    {
      self->tick = 0;
      handle (self, result);
      return G_SOURCE_REMOVE;
    }
  handle (self, result);
  return G_SOURCE_CONTINUE;
}

static void
animate (GalViewer *self)
{
  if (!self->tick && gal_zoom_is_animating (&self->zoom))
    self->tick = gtk_widget_add_tick_callback (GTK_WIDGET (self), on_tick, NULL, NULL);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
handle (GalViewer *self, GalZoomResult result)
{
  if (result & GAL_ZOOM_INDEX_CHANGED)
    {
      GalMedia *m = item (self, self->zoom.index);
      Slot *slot = m ? g_hash_table_lookup (self->slots, m->path) : NULL;

      /* the new photo's size, if it is decoded already */
      if (slot && slot->width > 0)
        gal_zoom_set_image_size (&self->zoom, slot->width, slot->height);
      else if (slot && slot->texture)
        gal_zoom_set_image_size (&self->zoom, gdk_texture_get_width (slot->texture),
                                 gdk_texture_get_height (slot->texture));
      update_title (self);
      ensure_loaded (self);
      g_signal_emit (self, signals[SIG_INDEX_CHANGED], 0);
    }
  if (result & GAL_ZOOM_DETAILS)
    emit_action (self, "details");
  if (result & GAL_ZOOM_CLOSE)
    g_signal_emit (self, signals[SIG_CLOSE], 0);
  if (!gal_zoom_is_animating (&self->zoom))
    ensure_loaded (self);
}

/* ---- drawing ----------------------------------------------------------------------------------------------------- */

static void
page_rect (GalViewer *self, int k, graphene_rect_t *rect, Slot **slot_out)
{
  GalMedia *m = item (self, self->zoom.index + k);
  Slot *slot = m ? g_hash_table_lookup (self->slots, m->path) : NULL;
  double iw = 0, ih = 0, x, y, w, h;

  if (slot && slot->width > 0)
    {
      iw = slot->width;
      ih = slot->height;
    }
  else if (slot && slot->texture)
    {
      iw = gdk_texture_get_width (slot->texture);
      ih = gdk_texture_get_height (slot->texture);
    }
  if (k == 0 && self->zoom.image_w > 0)
    {
      iw = self->zoom.image_w;
      ih = self->zoom.image_h;
    }
  gal_zoom_page_rect (&self->zoom, k, iw, ih, &x, &y, &w, &h);
  graphene_rect_init (rect, x, y, w, h);
  if (slot_out)
    *slot_out = slot;
}

static void
gal_viewer_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GalViewer *self = GAL_VIEWER (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA black = { 0, 0, 0, 1 - gal_zoom_dismiss_progress (&self->zoom) };
  graphene_rect_t view = GRAPHENE_RECT_INIT (0, 0, w, h);
  double scale = vibeos_device_scale (widget);

  gtk_snapshot_append_color (snapshot, &black, &view);
  gtk_snapshot_push_clip (snapshot, &view);
  for (int k = -1; k <= 1; k++)
    {
      GalMedia *m = item (self, self->zoom.index + k);
      graphene_rect_t rect;
      Slot *slot;

      if (!m)
        continue;
      page_rect (self, k, &rect, &slot);
      if (!graphene_rect_intersection (&rect, &view, NULL))
        continue;
      if (slot && slot->texture)
        {
          /* a picture larger than it shows is filtered with its mipmaps, so a zoomed-out 12 MP photo does not
           * shimmer */
          gboolean down = gdk_texture_get_width (slot->texture) > rect.size.width * scale * 1.5;

          gtk_snapshot_append_scaled_texture (snapshot, slot->texture,
                                              down ? GSK_SCALING_FILTER_TRILINEAR : GSK_SCALING_FILTER_LINEAR, &rect);
        }
      else if (slot && slot->failed)
        {
          GdkRGBA grey = { 1, 1, 1, 0.5 };

          vibeos_snapshot_icon (snapshot, widget, "gal-broken-symbolic", rect.origin.x + rect.size.width / 2 - 32,
                                rect.origin.y + rect.size.height / 2 - 32, 64, &grey);
        }
      if (m->video)
        {
          /* the play button, in the middle of the video's picture */
          double cx = rect.origin.x + rect.size.width / 2, cy = rect.origin.y + rect.size.height / 2;
          GdkRGBA disc = { 0, 0, 0, 0.45 }, white = { 1, 1, 1, 1 };
          GskRoundedRect circle;

          gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT (cx - PLAY_SIZE / 2, cy - PLAY_SIZE / 2,
                                                                         PLAY_SIZE, PLAY_SIZE), PLAY_SIZE / 2);
          gtk_snapshot_push_rounded_clip (snapshot, &circle);
          gtk_snapshot_append_color (snapshot, &disc, &circle.bounds);
          gtk_snapshot_pop (snapshot);
          vibeos_snapshot_icon (snapshot, widget, "gal-play-symbolic", cx - 18, cy - 18, 36, &white);
        }
    }
  gtk_snapshot_pop (snapshot);
  /* the bars fade with the pull down too */
  if (self->bars_shown > 0)
    {
      gtk_snapshot_push_opacity (snapshot, 1 - gal_zoom_dismiss_progress (&self->zoom));
      gtk_widget_snapshot_child (widget, self->top, snapshot);
      gtk_widget_snapshot_child (widget, self->bottom, snapshot);
      gtk_snapshot_pop (snapshot);
    }
}

static void
gal_viewer_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
                    int *nat_base)
{
  GalViewer *self = GAL_VIEWER (widget);
  int tm, bm;

  /* (the bars' minimum, so GTK knows; the viewer fills what it is given) */
  gtk_widget_measure (self->top, orientation, -1, &tm, NULL, NULL, NULL);
  gtk_widget_measure (self->bottom, orientation, -1, &bm, NULL, NULL, NULL);
  *min = orientation == GTK_ORIENTATION_HORIZONTAL ? MAX (tm, bm) : tm + bm;
  *nat = *min;
}

static void
gal_viewer_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GalViewer *self = GAL_VIEWER (widget);
  int th, bh;

  gtk_widget_measure (self->top, GTK_ORIENTATION_VERTICAL, width, NULL, &th, NULL, NULL);
  gtk_widget_measure (self->bottom, GTK_ORIENTATION_VERTICAL, width, NULL, &bh, NULL, NULL);
  gtk_widget_size_allocate (self->top, &(GtkAllocation) { 0, 0, width, th }, -1);
  gtk_widget_size_allocate (self->bottom, &(GtkAllocation) { 0, height - bh, width, bh }, -1);
  /* a turn or a resize: the same photo, its zoom kept inside the new edges */
  gal_zoom_set_viewport (&self->zoom, width, height);
  ensure_loaded (self);
}

/* ---- touch ------------------------------------------------------------------------------------------------------- */

static gboolean
on_bar (GalViewer *self, double x, double y)
{
  GtkWidget *picked = gtk_widget_pick (GTK_WIDGET (self), x, y, GTK_PICK_DEFAULT);

  return self->bars && picked && picked != GTK_WIDGET (self);
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, GalViewer *self)
{
  self->tap_ok = FALSE;
  self->double_tapped = FALSE;
  if (on_bar (self, x, y))
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  self->tap_ok = TRUE;
  self->swiped = FALSE;
  self->moved = FALSE;
  gal_zoom_drag_begin (&self->zoom, x, y, now_ms ());
  /* a strip caught on its way: what it changed */
  handle (self, gal_zoom_tick (&self->zoom, now_ms ()) & GAL_ZOOM_INDEX_CHANGED);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, GalViewer *self)
{
  gal_zoom_drag_update (&self->zoom, dx, dy, now_ms ());
  /* a drag past the slop is the viewer's: no tap, nothing under it */
  if (self->zoom.mode != GAL_DRAG_UNDECIDED && self->zoom.mode != GAL_DRAG_NONE)
    {
      self->moved = TRUE;
      g_clear_handle_id (&self->tap_timeout, g_source_remove);
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_swipe (GtkGestureSwipe *gesture, double vx, double vy, GalViewer *self)
{
  self->swipe_vx = vx;
  self->swipe_vy = vy;
  self->swiped = TRUE;
}

static void tap (GalViewer *self, double x, double y);

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, GalViewer *self)
{
  double vx = 0, vy = 0, x0 = 0, y0 = 0;
  gboolean tapped = self->tap_ok && !self->moved && !self->double_tapped;

  /* the speed at the let-go: from the swipe gesture, before or after it has seen the release */
  if (!gtk_gesture_swipe_get_velocity (GTK_GESTURE_SWIPE (self->swipe), &vx, &vy) && self->swiped)
    {
      vx = self->swipe_vx;
      vy = self->swipe_vy;
    }
  handle (self, gal_zoom_drag_end (&self->zoom, vx, vy, now_ms ()));
  animate (self);
  /* a finger that never went past the slop: a tap (GtkGestureClick would have lost one that slid 5 dp) */
  self->tap_ok = FALSE;
  if (tapped && gtk_gesture_drag_get_start_point (gesture, &x0, &y0))
    tap (self, x0 + dx, y0 + dy);
}

static void
on_pinch_begin (GtkGesture *gesture, GdkEventSequence *sequence, GalViewer *self)
{
  double cx, cy;

  if (!gtk_gesture_get_bounding_box_center (gesture, &cx, &cy))
    return;
  g_clear_handle_id (&self->tap_timeout, g_source_remove);
  self->moved = TRUE;
  gal_zoom_pinch_begin (&self->zoom, cx, cy, now_ms ());
  gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_CLAIMED);
  handle (self, gal_zoom_tick (&self->zoom, now_ms ()) & GAL_ZOOM_INDEX_CHANGED);
}

static void
on_pinch_changed (GtkGestureZoom *gesture, double scale, GalViewer *self)
{
  double cx, cy;

  if (!gtk_gesture_get_bounding_box_center (GTK_GESTURE (gesture), &cx, &cy))
    return;
  if (!self->zoom.pinching)
    gal_zoom_pinch_begin (&self->zoom, cx, cy, now_ms ());
  gal_zoom_pinch_update (&self->zoom, scale, cx, cy, now_ms ());
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_pinch_end (GtkGesture *gesture, GdkEventSequence *sequence, GalViewer *self)
{
  if (!self->zoom.pinching)
    return;
  gal_zoom_pinch_end (&self->zoom, now_ms ());
  animate (self);
  ensure_loaded (self);
}

/* where the play button is, on a video */
static gboolean
on_play (GalViewer *self, double x, double y)
{
  GalMedia *m = item (self, self->zoom.index);
  graphene_rect_t rect;

  if (!m || !m->video)
    return FALSE;
  page_rect (self, 0, &rect, NULL);
  return hypot (x - (rect.origin.x + rect.size.width / 2), y - (rect.origin.y + rect.size.height / 2))
         <= PLAY_SIZE / 2 + 12;
}

static gboolean
on_tap_timeout (gpointer data)
{
  GalViewer *self = data;

  self->tap_timeout = 0;
  gal_viewer_set_bars_visible (self, !self->bars);
  return G_SOURCE_REMOVE;
}

static void
on_click_pressed (GtkGestureClick *gesture, int n, double x, double y, GalViewer *self)
{
  if (on_bar (self, x, y))
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  if (n == 2 && !self->moved)
    {
      /* a double tap: no single tap for either half */
      self->double_tapped = TRUE;
      g_clear_handle_id (&self->tap_timeout, g_source_remove);
      if (on_play (self, x, y))
        return;
      gal_zoom_double_tap (&self->zoom, x, y, now_ms ());
      animate (self);
    }
}

/* a single tap: the play button's, or the bars shown or hidden once it is clear no second tap follows */
static void
tap (GalViewer *self, double x, double y)
{
  int delay = 300;

  if (on_play (self, x, y))
    {
      emit_action (self, "play");
      return;
    }
  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-double-click-time", &delay, NULL);
  g_clear_handle_id (&self->tap_timeout, g_source_remove);
  self->tap_x = x;
  self->tap_y = y;
  self->tap_timeout = g_timeout_add (MIN (delay, 300), on_tap_timeout, self);
}

static void
on_motion (GtkEventControllerMotion *motion, double x, double y, GalViewer *self)
{
  self->pointer_x = x;
  self->pointer_y = y;
}

static gboolean
on_scroll (GtkEventControllerScroll *controller, double dx, double dy, GalViewer *self)
{
  GdkModifierType mods = gtk_event_controller_get_current_event_state (GTK_EVENT_CONTROLLER (controller));
  gboolean wheel = gtk_event_controller_scroll_get_unit (controller) == GDK_SCROLL_UNIT_WHEEL;
  double x = self->pointer_x, y = self->pointer_y;

  if (mods & GDK_CONTROL_MASK)
    {
      /* Ctrl and the wheel: zoom around the pointer */
      double step = wheel ? dy : dy / 10;

      gal_zoom_zoom_by (&self->zoom, pow (1.25, -step), x, y, now_ms ());
      animate (self);
      ensure_loaded (self);
      return TRUE;
    }
  if (self->zoom.zoom > 1.01)
    {
      /* zoomed: the wheel pans, as a drag would */
      double mx, my, k = wheel ? 60 : 1;

      gal_zoom_pan_limits (&self->zoom, self->zoom.zoom, &mx, &my);
      self->zoom.pan_x = CLAMP (self->zoom.pan_x - dx * k, -mx, mx);
      self->zoom.pan_y = CLAMP (self->zoom.pan_y - dy * k, -my, my);
      gtk_widget_queue_draw (GTK_WIDGET (self));
      return TRUE;
    }
  /* fitted: a turn of the wheel (or a long enough swipe of a touchpad) is a page */
  self->wheel += (fabs (dx) > fabs (dy) ? dx : dy) / (wheel ? 1 : 80);
  if (fabs (self->wheel) >= 1)
    {
      int direction = self->wheel > 0 ? 1 : -1;

      self->wheel = 0;
      if (gal_zoom_go (&self->zoom, direction, now_ms ()))
        animate (self);
    }
  return TRUE;
}

static void
on_scroll_end (GtkEventControllerScroll *controller, GalViewer *self)
{
  self->wheel = 0;
}

static gboolean
on_key (GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, GalViewer *self)
{
  double cx = gtk_widget_get_width (GTK_WIDGET (self)) / 2.0, cy = gtk_widget_get_height (GTK_WIDGET (self)) / 2.0;
  gboolean rtl = gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL;

  switch (keyval)
    {
    case GDK_KEY_Right:
    case GDK_KEY_Left:
      if (state & (GDK_ALT_MASK | GDK_CONTROL_MASK))
        return FALSE;
      if (gal_zoom_go (&self->zoom, (keyval == GDK_KEY_Right) != rtl ? 1 : -1, now_ms ()))
        animate (self);
      return TRUE;
    case GDK_KEY_Page_Down:
    case GDK_KEY_Page_Up:
      if (gal_zoom_go (&self->zoom, keyval == GDK_KEY_Page_Down ? 1 : -1, now_ms ()))
        animate (self);
      return TRUE;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
      gal_zoom_zoom_by (&self->zoom, 1.5, cx, cy, now_ms ());
      animate (self);
      ensure_loaded (self);
      return TRUE;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
      gal_zoom_zoom_by (&self->zoom, 1 / 1.5, cx, cy, now_ms ());
      animate (self);
      return TRUE;
    case GDK_KEY_0:
    case GDK_KEY_KP_0:
      if (self->zoom.zoom > 1.01)
        {
          gal_zoom_double_tap (&self->zoom, cx, cy, now_ms ());
          animate (self);
        }
      return TRUE;
    case GDK_KEY_Delete:
      emit_action (self, "delete");
      return TRUE;
    case GDK_KEY_space:
    case GDK_KEY_Return:
      if (item (self, self->zoom.index) && item (self, self->zoom.index)->video)
        emit_action (self, "play");
      else
        gal_viewer_set_bars_visible (self, !self->bars);
      return TRUE;
    default:
      return FALSE;
    }
}

/* ---- the API ----------------------------------------------------------------------------------------------------- */

static void
gal_viewer_map (GtkWidget *widget)
{
  GTK_WIDGET_CLASS (gal_viewer_parent_class)->map (widget);
  ensure_loaded (GAL_VIEWER (widget));
}

static void
gal_viewer_dispose (GObject *object)
{
  GalViewer *self = GAL_VIEWER (object);

  g_clear_handle_id (&self->tap_timeout, g_source_remove);
  g_clear_pointer (&self->bars_anim, vibeos_anim_free);
  g_clear_pointer (&self->top, gtk_widget_unparent);
  g_clear_pointer (&self->bottom, gtk_widget_unparent);
  g_clear_pointer (&self->slots, g_hash_table_unref);
  g_clear_pointer (&self->media, g_ptr_array_unref);
  G_OBJECT_CLASS (gal_viewer_parent_class)->dispose (object);
}

static void
gal_viewer_class_init (GalViewerClass *klass)
{
  GtkWidgetClass *wc = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = gal_viewer_dispose;
  wc->snapshot = gal_viewer_snapshot;
  wc->measure = gal_viewer_measure;
  wc->size_allocate = gal_viewer_size_allocate;
  wc->map = gal_viewer_map;
  gtk_widget_class_set_css_name (wc, "gal-viewer");
  gtk_widget_class_set_accessible_role (wc, GTK_ACCESSIBLE_ROLE_IMG);
  signals[SIG_CLOSE] = g_signal_new ("close", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                     G_TYPE_NONE, 0);
  signals[SIG_INDEX_CHANGED] = g_signal_new ("index-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                             NULL, NULL, G_TYPE_NONE, 0);
  signals[SIG_ACTION] = g_signal_new ("action", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void
gal_viewer_init (GalViewer *self)
{
  GtkWidget *widget = GTK_WIDGET (self), *back, *titles;
  GtkEventController *controller;

  gal_zoom_init (&self->zoom);
  self->slots = g_hash_table_new_full (g_str_hash, g_str_equal, NULL, (GDestroyNotify) slot_free);
  gtk_widget_set_focusable (widget, TRUE);
  gtk_widget_set_overflow (widget, GTK_OVERFLOW_HIDDEN);

  /* the top bar: back, when it was taken, the menu */
  self->top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_add_css_class (self->top, "gal-viewer-top");
  back = vibeos_icon_button_new ("gal-back-symbolic");
  /* 48 dp square, in the middle of the bar's height, as a top bar's buttons */
  gtk_widget_set_valign (back, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  g_signal_connect (back, "clicked", G_CALLBACK (on_back_clicked), self);
  /* the title every bar has (vibeos-top-bar-title) where every bar has it after its back arrow
   * (VIBEOS_TOP_BAR_TITLE_BACK_X: after the bar's 4 dp, back's 48 and the box's 4), the time under it */
  titles = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_valign (titles, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (titles, TRUE);
  gtk_widget_set_margin_start (titles, VIBEOS_TOP_BAR_TITLE_BACK_X - 4 - 48 - 4);
  self->title = gtk_label_new (NULL);
  self->subtitle = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->title, "gal-viewer-title");
  gtk_widget_add_css_class (self->title, "vibeos-top-bar-title");
  gtk_widget_add_css_class (self->subtitle, "gal-viewer-subtitle");
  gtk_widget_add_css_class (self->subtitle, "vibeos-body-medium");
  gtk_label_set_xalign (GTK_LABEL (self->title), 0);
  gtk_label_set_xalign (GTK_LABEL (self->subtitle), 0);
  gtk_label_set_ellipsize (GTK_LABEL (self->title), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (titles), self->title);
  gtk_box_append (GTK_BOX (titles), self->subtitle);
  self->more = vibeos_icon_button_new ("vibeos-more-symbolic");
  gtk_widget_add_css_class (self->more, "vibeos-top-bar-end");
  gtk_widget_set_valign (self->more, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (self->more, "clicked", G_CALLBACK (on_more_clicked), self);
  gtk_box_append (GTK_BOX (self->top), back);
  gtk_box_append (GTK_BOX (self->top), titles);
  gtk_box_append (GTK_BOX (self->top), self->more);
  gtk_widget_set_parent (self->top, widget);

  /* the bottom bar: Share, Delete, Details, across a phone, together in the middle of anything wider */
  {
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

    self->bottom = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (self->bottom, "gal-viewer-bottom");
    gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
    gtk_widget_set_halign (row, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand (row, TRUE);
    self->share = bar_button ("gal-share-symbolic", _("Share"), G_CALLBACK (on_share_clicked), self);
    self->delete = bar_button ("gal-delete-symbolic", _("Delete"), G_CALLBACK (on_delete_clicked), self);
    self->details = bar_button ("gal-info-symbolic", _("Details"), G_CALLBACK (on_details_clicked), self);
    gtk_box_append (GTK_BOX (row), self->share);
    gtk_box_append (GTK_BOX (row), self->delete);
    gtk_box_append (GTK_BOX (row), self->details);
    gtk_box_append (GTK_BOX (self->bottom), row);
    gtk_widget_set_parent (self->bottom, widget);
  }
  self->bars = TRUE;
  self->bars_shown = 1;
  self->bars_anim = vibeos_anim_new (widget, on_bars_anim, self);

  /* touch: one gesture group, so that a finger the drag follows is the pinch's first one too */
  self->drag = gtk_gesture_drag_new ();
  g_signal_connect (self->drag, "drag-begin", G_CALLBACK (on_drag_begin), self);
  g_signal_connect (self->drag, "drag-update", G_CALLBACK (on_drag_update), self);
  g_signal_connect (self->drag, "drag-end", G_CALLBACK (on_drag_end), self);
  self->swipe = gtk_gesture_swipe_new ();
  g_signal_connect (self->swipe, "swipe", G_CALLBACK (on_swipe), self);
  self->pinch = gtk_gesture_zoom_new ();
  g_signal_connect (self->pinch, "begin", G_CALLBACK (on_pinch_begin), self);
  g_signal_connect (self->pinch, "scale-changed", G_CALLBACK (on_pinch_changed), self);
  g_signal_connect (self->pinch, "end", G_CALLBACK (on_pinch_end), self);
  g_signal_connect (self->pinch, "cancel", G_CALLBACK (on_pinch_end), self);
  self->click = gtk_gesture_click_new ();
  g_signal_connect (self->click, "pressed", G_CALLBACK (on_click_pressed), self);
  /* the swipe first: it has measured the let-go's speed before the drag ends */
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (self->swipe));
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (self->drag));
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (self->pinch));
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (self->click));
  gtk_gesture_group (self->drag, self->swipe);
  gtk_gesture_group (self->drag, self->pinch);
  gtk_gesture_group (self->drag, self->click);

  controller = gtk_event_controller_motion_new ();
  g_signal_connect (controller, "motion", G_CALLBACK (on_motion), self);
  gtk_widget_add_controller (widget, controller);
  controller = gtk_event_controller_scroll_new (GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  g_signal_connect (controller, "scroll", G_CALLBACK (on_scroll), self);
  g_signal_connect (controller, "scroll-end", G_CALLBACK (on_scroll_end), self);
  gtk_widget_add_controller (widget, controller);
  controller = gtk_event_controller_key_new ();
  g_signal_connect (controller, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (widget, controller);
}

GtkWidget *
gal_viewer_new (void)
{
  return g_object_new (GAL_TYPE_VIEWER, NULL);
}

void
gal_viewer_set_media (GalViewer *self, GPtrArray *media, int index)
{
  g_clear_pointer (&self->media, g_ptr_array_unref);
  self->media = media ? g_ptr_array_ref (media) : NULL;
  gal_zoom_set_count (&self->zoom, media ? media->len : 0);
  gal_zoom_set_index (&self->zoom, index);
  if (self->tick)
    gtk_widget_remove_tick_callback (GTK_WIDGET (self), self->tick);
  self->tick = 0;
  handle (self, GAL_ZOOM_INDEX_CHANGED);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
gal_viewer_update_media (GalViewer *self, GPtrArray *media)
{
  GalMedia *current = item (self, self->zoom.index);
  int index = self->zoom.index;
  gboolean same = FALSE;

  for (guint i = 0; current && media && i < media->len; i++)
    if (!strcmp (((GalMedia *) media->pdata[i])->path, current->path))
      {
        index = i;
        same = TRUE;
        break;
      }
  g_ptr_array_ref (media);
  g_clear_pointer (&self->media, g_ptr_array_unref);
  self->media = media;
  gal_zoom_set_count (&self->zoom, media->len);
  if (same)
    {
      /* the same photo at another place: where it was, as it was, a gesture or a slide going on as it was (the
       * strip's offsets are from the current photo, wherever it is in the list) */
      self->zoom.index = index;
      ensure_loaded (self);
      update_title (self);
    }
  else
    {
      gal_zoom_set_index (&self->zoom, MIN (index, (int) media->len - 1));
      handle (self, GAL_ZOOM_INDEX_CHANGED);
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

GPtrArray *
gal_viewer_get_media (GalViewer *self)
{
  return self->media;
}

int
gal_viewer_get_index (GalViewer *self)
{
  return self->zoom.index;
}

GalMedia *
gal_viewer_get_current (GalViewer *self)
{
  return item (self, self->zoom.index);
}

gboolean
gal_viewer_get_photo_bounds (GalViewer *self, graphene_rect_t *bounds)
{
  if (!item (self, self->zoom.index))
    return FALSE;
  page_rect (self, 0, bounds, NULL);
  return TRUE;
}
