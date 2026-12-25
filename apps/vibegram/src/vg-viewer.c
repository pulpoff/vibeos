/* vg-viewer: a chat's photos and videos, full screen (vg-viewer.h). */
#include "vg-viewer.h"

#include "vg-app.h"
#include "vg-format.h"
#include "vg-player.h"
#include "vg-storage.h"
#include "vg-ui.h"
#include "vg-voice.h"

#include <glib/gi18n.h>
#include <math.h>
#include <stdlib.h>
#include <vibeos.h>

/* a photo's full picture, at most this on its longer side (Telegram's photos are at most 2560) */
#define FULL_SIZE    2560
#define MAX_ZOOM     6.0
#define DOUBLE_ZOOM  2.5
#define GAP          24       /* between the pictures while swiping */
#define ANIMATION_MS 220

typedef struct _Viewer Viewer;

/* a picture asked for: it finds its item when it comes, wherever the item moved meanwhile */
typedef struct {
  Viewer        *viewer;
  VgMediaHandle *handle;
} Load;

typedef struct {
  guint          index;       /* G_MAXUINT: none */
  GdkTexture    *full;        /* the photo, or the video's still */
  GdkTexture    *preview;     /* the tiny preview, until `full` is there */
  Load          *load;
  gboolean       failed;      /* the picture could not be had */
} Item;

#define VG_TYPE_STAGE (vg_stage_get_type ())
G_DECLARE_FINAL_TYPE (VgStage, vg_stage, VG, STAGE, GtkWidget)

struct _VgStage {
  GtkWidget parent;
  Viewer   *viewer;
};

G_DEFINE_FINAL_TYPE (VgStage, vg_stage, GTK_TYPE_WIDGET)

struct _Viewer {
  GtkWidget  *page, *stage, *top, *bottom, *caption, *counter, *controls;
  GtkWidget  *play, *time, *scale, *duration, *fullscreen, *spinner, *error;
  GtkWidget  *window;         /* weak */
  GPtrArray  *messages;
  guint       index;
  Item        items[3];       /* the previous, the current, the next */
  VgPlayer   *player;         /* the current item's, a video's */
  GdkPaintable *paintable;    /* the player's, watched for its frames */
  gboolean    chrome, fullscreened, seeking, syncing;
  double      seek_to;
  guint       seek_id;
  /* the current picture's zoom: scale and the move after it, over the picture fitted in the stage */
  double      zoom, tx, ty;
  double      zoom_start, tx_start, ty_start, focus_x, focus_y;
  /* a drag: sideways (a swipe), down (to close) or moving the zoomed picture */
  enum { DRAG_NONE, DRAG_PAN, DRAG_SWIPE, DRAG_DISMISS } drag;
  double      swipe, dismiss;
  /* an animation of swipe and dismiss (and the zoom) to their targets */
  guint       tick;
  gint64      anim_start;
  double      swipe_from, swipe_to, dismiss_from, zoom_from, zoom_to, tx_from, tx_to, ty_from, ty_to;
  int         anim_step;      /* after it: -1 the previous, +1 the next, 2 close, 0 nothing */
  guint       tap_id;
  gint64      held_chat;      /* its files stay while it is open (Settings > Storage's runs leave them) */
};

static void show_index (Viewer *v, guint index);
static void update_controls (Viewer *v);

static VgMessage *
message_at (Viewer *v, guint index)
{
  return index < v->messages->len ? v->messages->pdata[index] : NULL;
}

static gboolean
is_video (VgMessage *m)
{
  return m && (m->kind == VG_CONTENT_VIDEO || m->kind == VG_CONTENT_ANIMATION || m->kind == VG_CONTENT_VIDEO_NOTE);
}

gboolean
vg_viewer_can_show (VgMessage *m)
{
  return m && !m->deleted && (m->kind == VG_CONTENT_PHOTO || is_video (m)) && m->file.id;
}

/* ---- the items' pictures ---- */

static void
item_clear (Item *item)
{
  if (item->load)
    {
      vg_media_cancel (&item->load->handle);
      g_clear_pointer (&item->load, g_free);
    }
  g_clear_object (&item->full);
  g_clear_object (&item->preview);
  item->failed = FALSE;
  item->index = G_MAXUINT;
}

static void
on_picture (GdkTexture *texture, gpointer data)
{
  Load *load = data;
  Viewer *v = load->viewer;

  /* the media frees the handle after this */
  load->handle = NULL;
  for (int i = 0; i < 3; i++)
    if (v->items[i].load == load)
      {
        Item *item = &v->items[i];

        item->load = NULL;
        if (texture)
          g_set_object (&item->full, texture);
        else
          item->failed = TRUE;
        if (i == 1)
          update_controls (v);
        gtk_widget_queue_draw (v->stage);
        break;
      }
  g_free (load);
}

/* the item's picture: at once from the cache, else later (on_ready) */
static void
item_load (Viewer *v, int slot, guint index)
{
  Item *item = &v->items[slot];
  VgMessage *m = message_at (v, index);
  const VgFileInfo *file;
  GdkTexture *texture;

  if (item->index == index)
    return;
  item_clear (item);
  item->index = index;
  if (!m)
    return;
  if (m->minithumb)
    g_set_object (&item->preview, vg_media_mini (vg_app ()->media, m->minithumb));
  if (m->kind == VG_CONTENT_PHOTO)
    file = m->full.id ? &m->full : &m->file;
  else
    file = m->thumb.id ? &m->thumb : NULL;
  if (!file)
    return;
  item->load = g_new0 (Load, 1);
  item->load->viewer = v;
  texture = vg_media_get (vg_app ()->media, file, m->kind == VG_CONTENT_PHOTO ? FULL_SIZE : 0, VG_MEDIA_PICTURE + 4,
                          on_picture, item->load, &item->load->handle);
  if (texture)
    g_set_object (&item->full, texture);
  if (item->load && !item->load->handle)
    g_clear_pointer (&item->load, g_free);
}

/* ---- the stage: the pictures drawn, zoomed and swiped ---- */

static GdkPaintable *
item_paintable (Viewer *v, int slot, gboolean *is_preview)
{
  Item *item = &v->items[slot];

  if (is_preview)
    *is_preview = FALSE;
  if (slot == 1 && v->paintable && gdk_paintable_get_intrinsic_width (v->paintable) > 0)
    return v->paintable;
  if (item->full)
    return GDK_PAINTABLE (item->full);
  if (is_preview)
    *is_preview = TRUE;
  return item->preview ? GDK_PAINTABLE (item->preview) : NULL;
}

/* where a picture of aspect `ratio` fits in w x h */
static graphene_rect_t
fit (double ratio, double w, double h)
{
  double pw = w, ph = ratio > 0 ? w / ratio : h;

  if (ph > h)
    {
      ph = h;
      pw = h * ratio;
    }
  return GRAPHENE_RECT_INIT ((w - pw) / 2, (h - ph) / 2, pw, ph);
}

static double
ratio_of (Viewer *v, int slot)
{
  GdkPaintable *p = item_paintable (v, slot, NULL);
  VgMessage *m = message_at (v, v->items[slot].index);
  double ratio = p ? gdk_paintable_get_intrinsic_aspect_ratio (p) : 0;

  if (ratio <= 0 && m && m->width > 0 && m->height > 0)
    ratio = (double) m->width / m->height;
  return ratio > 0 ? ratio : 1;
}

static void
draw_slot (Viewer *v, GtkSnapshot *snapshot, int slot, double x, double w, double h, gboolean current)
{
  gboolean preview;
  GdkPaintable *p = item_paintable (v, slot, &preview);
  graphene_rect_t r = fit (ratio_of (v, slot), w, h);

  if (!p)
    return;
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x, current ? v->dismiss : 0));
  if (current)
    {
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (v->tx, v->ty));
      gtk_snapshot_scale (snapshot, v->zoom, v->zoom);
    }
  if (GDK_IS_TEXTURE (p))
    gtk_snapshot_append_scaled_texture (snapshot, GDK_TEXTURE (p),
                                        preview ? GSK_SCALING_FILTER_LINEAR : GSK_SCALING_FILTER_TRILINEAR, &r);
  else
    {
      gtk_snapshot_translate (snapshot, &r.origin);
      gdk_paintable_snapshot (p, snapshot, r.size.width, r.size.height);
    }
  gtk_snapshot_restore (snapshot);
}

static void
vg_stage_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  Viewer *v = VG_STAGE (widget)->viewer;
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA black = { 0, 0, 0, 1 };

  if (!v)
    return;
  /* the dark behind it fades as a swipe down takes the picture away */
  black.alpha = CLAMP (1 - fabs (v->dismiss) / (h * 0.8), 0.3, 1);
  gtk_snapshot_append_color (snapshot, &black, &GRAPHENE_RECT_INIT (0, 0, w, h));
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h));
  if (v->swipe > 0 && v->index > 0)
    draw_slot (v, snapshot, 0, v->swipe - w - GAP, w, h, FALSE);
  if (v->swipe < 0 && v->index + 1 < v->messages->len)
    draw_slot (v, snapshot, 2, v->swipe + w + GAP, w, h, FALSE);
  draw_slot (v, snapshot, 1, v->swipe, w, h, TRUE);
  gtk_snapshot_pop (snapshot);
}

static void
vg_stage_class_init (VgStageClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = vg_stage_snapshot;
}

static void
vg_stage_init (VgStage *self)
{
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
}

/* ---- the zoom ---- */

/* the move kept so that the zoomed picture covers what it can of the stage, and is centred where it is smaller */
static void
clamp_pan (Viewer *v, double *tx, double *ty, double zoom)
{
  double w = gtk_widget_get_width (v->stage), h = gtk_widget_get_height (v->stage);
  graphene_rect_t r = fit (ratio_of (v, 1), w, h);
  double x0 = r.origin.x * zoom, y0 = r.origin.y * zoom, pw = r.size.width * zoom, ph = r.size.height * zoom;

  if (pw <= w)
    *tx = (w - pw) / 2 - x0;
  else
    *tx = CLAMP (*tx, w - pw - x0, -x0);
  if (ph <= h)
    *ty = (h - ph) / 2 - y0;
  else
    *ty = CLAMP (*ty, h - ph - y0, -y0);
}

/* zoomed to `zoom` with the point under (fx, fy) kept there */
static void
zoom_at (Viewer *v, double zoom, double fx, double fy, double base_zoom, double base_tx, double base_ty)
{
  double qx = (fx - base_tx) / base_zoom, qy = (fy - base_ty) / base_zoom;

  zoom = CLAMP (zoom, 1, MAX_ZOOM);
  v->tx = fx - qx * zoom;
  v->ty = fy - qy * zoom;
  v->zoom = zoom;
  clamp_pan (v, &v->tx, &v->ty, zoom);
  gtk_widget_queue_draw (v->stage);
}

static void
reset_zoom (Viewer *v)
{
  v->zoom = 1;
  v->tx = v->ty = 0;
}

/* ---- the animation: the swipe, the swipe down and the zoom to their targets ---- */

static double
ease (double t)
{
  return 1 - pow (1 - t, 3);
}

static void close_viewer (Viewer *v);

/* the animation at time `now` (µs); FALSE once it is over */
static gboolean
anim_frame (Viewer *v, gint64 now)
{
  double t = MIN (1, (now - v->anim_start) / (ANIMATION_MS * 1000.0));
  double e = ease (t);

  v->swipe = v->swipe_from + (v->swipe_to - v->swipe_from) * e;
  v->dismiss = v->dismiss_from * (1 - e);
  v->zoom = v->zoom_from + (v->zoom_to - v->zoom_from) * e;
  v->tx = v->tx_from + (v->tx_to - v->tx_from) * e;
  v->ty = v->ty_from + (v->ty_to - v->ty_from) * e;
  gtk_widget_queue_draw (v->stage);
  if (t < 1)
    return TRUE;
  v->swipe = v->dismiss = 0;
  if (v->anim_step == -1 || v->anim_step == 1)
    {
      int step = v->anim_step;

      v->anim_step = 0;
      show_index (v, v->index + step);
    }
  return FALSE;
}

static gboolean
on_tick (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  Viewer *v = data;

  if (anim_frame (v, gdk_frame_clock_get_frame_time (clock)))
    return G_SOURCE_CONTINUE;
  v->tick = 0;
  return G_SOURCE_REMOVE;
}

static gboolean
animations_enabled (GtkWidget *widget)
{
  gboolean enabled = TRUE;

  g_object_get (gtk_widget_get_settings (widget), "gtk-enable-animations", &enabled, NULL);
  return enabled;
}

static void
animate (Viewer *v, double swipe_to, double zoom_to, double tx_to, double ty_to, int step)
{
  if (v->tick)
    {
      gtk_widget_remove_tick_callback (v->stage, v->tick);
      v->tick = 0;
    }
  v->swipe_from = v->swipe;
  v->swipe_to = swipe_to;
  v->dismiss_from = v->dismiss;
  v->zoom_from = v->zoom;
  v->zoom_to = zoom_to;
  v->tx_from = v->tx;
  v->tx_to = tx_to;
  v->ty_from = v->ty;
  v->ty_to = ty_to;
  v->anim_step = step;
  if (!gtk_widget_get_mapped (v->stage) || !gtk_widget_get_frame_clock (v->stage) || !animations_enabled (v->stage))
    {
      /* at once, at its end */
      v->anim_start = 0;
      anim_frame (v, ANIMATION_MS * 1000);
      return;
    }
  v->anim_start = gdk_frame_clock_get_frame_time (gtk_widget_get_frame_clock (v->stage));
  v->tick = gtk_widget_add_tick_callback (v->stage, on_tick, v, NULL);
}

static void
go (Viewer *v, int step)
{
  double w = gtk_widget_get_width (v->stage) + GAP;

  if ((step < 0 && v->index == 0) || (step > 0 && v->index + 1 >= v->messages->len))
    {
      animate (v, 0, v->zoom, v->tx, v->ty, 0);
      return;
    }
  animate (v, step > 0 ? -w : w, v->zoom, v->tx, v->ty, step);
}

/* ---- the gestures ---- */

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, Viewer *v)
{
  if (v->tick)
    {
      gtk_widget_remove_tick_callback (v->stage, v->tick);
      v->tick = 0;
      if (v->anim_step)
        {
          int step = v->anim_step;

          v->swipe = v->dismiss = 0;
          v->anim_step = 0;
          if (step == 1 || step == -1)
            show_index (v, v->index + step);
        }
    }
  v->drag = DRAG_NONE;
  v->tx_start = v->tx;
  v->ty_start = v->ty;
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, Viewer *v)
{
  double w = gtk_widget_get_width (v->stage);

  if (v->drag == DRAG_NONE)
    {
      if (hypot (dx, dy) < 12)
        return;
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      if (v->zoom > 1.01)
        v->drag = DRAG_PAN;
      else if (fabs (dx) > fabs (dy))
        v->drag = DRAG_SWIPE;
      else
        v->drag = DRAG_DISMISS;
    }
  switch (v->drag)
    {
    case DRAG_PAN:
      v->tx = v->tx_start + dx;
      v->ty = v->ty_start + dy;
      clamp_pan (v, &v->tx, &v->ty, v->zoom);
      break;
    case DRAG_SWIPE:
      /* past the first or the last: it gives a little, as a list's end does */
      if ((dx > 0 && v->index == 0) || (dx < 0 && v->index + 1 >= v->messages->len))
        dx = dx / (1 + fabs (dx) / (w * 0.25)) * 0.5;
      v->swipe = dx;
      break;
    case DRAG_DISMISS:
      v->dismiss = dy;
      break;
    default:
      break;
    }
  gtk_widget_queue_draw (v->stage);
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, Viewer *v)
{
  double w = gtk_widget_get_width (v->stage), h = gtk_widget_get_height (v->stage);

  switch (v->drag)
    {
    case DRAG_SWIPE:
      if (dx < -w / 5)
        go (v, 1);
      else if (dx > w / 5)
        go (v, -1);
      else
        animate (v, 0, v->zoom, v->tx, v->ty, 0);
      break;
    case DRAG_DISMISS:
      if (fabs (dy) > MIN (160, h / 5))
        close_viewer (v);
      else
        animate (v, 0, v->zoom, v->tx, v->ty, 0);
      break;
    default:
      break;
    }
  v->drag = DRAG_NONE;
}

static void
on_zoom_begin (GtkGesture *gesture, GdkEventSequence *sequence, Viewer *v)
{
  double x, y;

  v->drag = DRAG_NONE;
  v->swipe = v->dismiss = 0;
  v->zoom_start = v->zoom;
  v->tx_start = v->tx;
  v->ty_start = v->ty;
  gtk_gesture_get_bounding_box_center (gesture, &x, &y);
  v->focus_x = x;
  v->focus_y = y;
}

static void
on_zoom_changed (GtkGestureZoom *gesture, double scale, Viewer *v)
{
  zoom_at (v, v->zoom_start * scale, v->focus_x, v->focus_y, v->zoom_start, v->tx_start, v->ty_start);
}

static void
set_chrome (Viewer *v, gboolean shown)
{
  v->chrome = shown;
  gtk_widget_set_visible (v->top, shown);
  gtk_widget_set_visible (v->bottom, shown);
}

static gboolean
on_single_tap (gpointer data)
{
  Viewer *v = data;

  v->tap_id = 0;
  set_chrome (v, !v->chrome);
  return G_SOURCE_REMOVE;
}

static void
toggle_zoom (Viewer *v, double x, double y)
{
  if (v->zoom > 1.01)
    animate (v, 0, 1, 0, 0, 0);
  else
    {
      double qx = x / 1, qy = y / 1, tx = x - qx * DOUBLE_ZOOM, ty = y - qy * DOUBLE_ZOOM;

      clamp_pan (v, &tx, &ty, DOUBLE_ZOOM);
      animate (v, 0, DOUBLE_ZOOM, tx, ty, 0);
    }
}

static void
on_released (GtkGestureClick *click, int n, double x, double y, Viewer *v)
{
  if (v->drag != DRAG_NONE)
    return;
  g_clear_handle_id (&v->tap_id, g_source_remove);
  if (n == 2)
    toggle_zoom (v, x, y);
  else if (n == 1)
    v->tap_id = g_timeout_add (260, on_single_tap, v);
}

static gboolean
on_scroll (GtkEventControllerScroll *scroll, double dx, double dy, Viewer *v)
{
  GdkModifierType state = gtk_event_controller_get_current_event_state (GTK_EVENT_CONTROLLER (scroll));
  double x = gtk_widget_get_width (v->stage) / 2, y = gtk_widget_get_height (v->stage) / 2;

  if (state & GDK_CONTROL_MASK)
    {
      zoom_at (v, v->zoom * (dy < 0 ? 1.25 : 0.8), x, y, v->zoom, v->tx, v->ty);
      return TRUE;
    }
  return FALSE;
}

static gboolean
on_key (GtkEventControllerKey *key, guint keyval, guint keycode, GdkModifierType state, Viewer *v)
{
  switch (keyval)
    {
    case GDK_KEY_Left:
      if (state & GDK_ALT_MASK)
        return FALSE;
      go (v, gtk_widget_get_direction (v->page) == GTK_TEXT_DIR_RTL ? 1 : -1);
      return TRUE;
    case GDK_KEY_Right:
      go (v, gtk_widget_get_direction (v->page) == GTK_TEXT_DIR_RTL ? -1 : 1);
      return TRUE;
    case GDK_KEY_space:
      if (v->player)
        vg_player_toggle (v->player);
      return v->player != NULL;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
      zoom_at (v, v->zoom * 1.5, gtk_widget_get_width (v->stage) / 2.0, gtk_widget_get_height (v->stage) / 2.0,
               v->zoom, v->tx, v->ty);
      return TRUE;
    case GDK_KEY_minus:
      zoom_at (v, v->zoom / 1.5, gtk_widget_get_width (v->stage) / 2.0, gtk_widget_get_height (v->stage) / 2.0,
               v->zoom, v->tx, v->ty);
      return TRUE;
    default:
      return FALSE;
    }
}

/* ---- the player ---- */

static void
on_paintable_changed (GdkPaintable *paintable, Viewer *v)
{
  gtk_widget_queue_draw (v->stage);
}

static void
watch_paintable (Viewer *v)
{
  GdkPaintable *paintable = v->player ? vg_player_get_paintable (v->player) : NULL;

  if (paintable == v->paintable)
    return;
  if (v->paintable)
    {
      g_signal_handlers_disconnect_by_data (v->paintable, v);
      g_clear_object (&v->paintable);
    }
  if (paintable)
    {
      v->paintable = g_object_ref (paintable);
      g_signal_connect (paintable, "invalidate-contents", G_CALLBACK (on_paintable_changed), v);
      g_signal_connect (paintable, "invalidate-size", G_CALLBACK (on_paintable_changed), v);
    }
}

static void
on_player_changed (gpointer data)
{
  Viewer *v = data;

  watch_paintable (v);
  update_controls (v);
}

static void
stop_player (Viewer *v)
{
  if (v->paintable)
    {
      g_signal_handlers_disconnect_by_data (v->paintable, v);
      g_clear_object (&v->paintable);
    }
  g_clear_pointer (&v->player, vg_player_free);
}

/* an icon button's glyph (VibeOS's icon buttons are a pressable around an image) */
static void
set_icon (GtkWidget *button, const char *icon)
{
  for (GtkWidget *child = gtk_widget_get_first_child (button); child; child = gtk_widget_get_first_child (child))
    if (GTK_IS_IMAGE (child))
      {
        if (g_strcmp0 (gtk_image_get_icon_name (GTK_IMAGE (child)), icon) != 0)
          gtk_image_set_from_icon_name (GTK_IMAGE (child), icon);
        return;
      }
}

static char *
clock_text (double seconds)
{
  int s = (int) MAX (0, seconds);

  return s >= 3600 ? g_strdup_printf ("%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60)
                   : g_strdup_printf ("%d:%02d", s / 60, s % 60);
}

static void
update_controls (Viewer *v)
{
  VgMessage *m = message_at (v, v->index);
  Item *item = &v->items[1];
  gboolean video = is_video (m);
  const char *error = NULL;
  gboolean loading;

  gtk_widget_set_visible (v->controls, video);
  if (video && v->player)
    {
      VgPlayerState state = vg_player_get_state (v->player);
      double duration = vg_player_get_duration (v->player), position = vg_player_get_position (v->player);
      g_autofree char *now = clock_text (position), *all = clock_text (duration > 0 ? duration : m->duration);

      error = vg_player_get_error (v->player);
      loading = state == VG_PLAYER_LOADING;
      set_icon (v->play, vg_player_get_wanted (v->player) && state != VG_PLAYER_ENDED ? "vg-pause-symbolic"
                                                                                     : "vg-play-symbolic");
      gtk_accessible_update_property (GTK_ACCESSIBLE (v->play), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      vg_player_get_wanted (v->player) ? _("Pause") : _("Play"), -1);
      gtk_label_set_text (GTK_LABEL (v->time), now);
      gtk_label_set_text (GTK_LABEL (v->duration), all);
      if (!v->seeking)
        {
          v->syncing = TRUE;
          gtk_range_set_range (GTK_RANGE (v->scale), 0, MAX (duration, 0.1));
          gtk_range_set_value (GTK_RANGE (v->scale), position);
          gtk_range_set_fill_level (GTK_RANGE (v->scale), vg_player_get_downloaded (v->player) * MAX (duration, 0.1));
          v->syncing = FALSE;
        }
    }
  else if (video)
    loading = FALSE;
  else
    {
      loading = !item->full && !item->failed;
      if (item->failed)
        error = _("This photo cannot be shown.");
    }
  gtk_widget_set_visible (v->spinner, loading && !error);
  gtk_spinner_set_spinning (GTK_SPINNER (v->spinner), loading && !error);
  gtk_widget_set_visible (v->error, error != NULL);
  if (error)
    gtk_label_set_text (GTK_LABEL (v->error), error);
}

static void start_player (Viewer *v);

static void
on_play (GtkWidget *button, Viewer *v)
{
  if (v->player)
    vg_player_toggle (v->player);
  else
    start_player (v);
}

static gboolean
seek_now (gpointer data)
{
  Viewer *v = data;

  v->seek_id = 0;
  v->seeking = FALSE;
  if (v->player)
    vg_player_seek (v->player, v->seek_to);
  return G_SOURCE_REMOVE;
}

/* the seek bar moved by its user (not by update_controls): one seek for a drag's moves in a short while */
static gboolean
on_change_value (GtkRange *range, GtkScrollType scroll, double value, Viewer *v)
{
  if (!v->player)
    return TRUE;
  v->seek_to = MAX (value, 0);
  v->seeking = TRUE;
  if (!v->seek_id)
    v->seek_id = g_timeout_add (150, seek_now, v);
  return FALSE;
}

static void
on_fullscreen (GtkWidget *button, Viewer *v)
{
  GtkWindow *window = GTK_WINDOW (gtk_widget_get_root (v->page));

  if (!window)
    return;
  if (gtk_window_is_fullscreen (window))
    {
      gtk_window_unfullscreen (window);
      v->fullscreened = FALSE;
    }
  else
    {
      gtk_window_fullscreen (window);
      v->fullscreened = TRUE;
      set_chrome (v, FALSE);
    }
}

/* ---- the item shown ---- */

/* the current item's video, played from its start */
static void
start_player (Viewer *v)
{
  VgMessage *m = message_at (v, v->index);

  if (v->player || !is_video (m))
    return;
  /* one sound at a time: a voice message playing stops for it */
  if (m->kind != VG_CONTENT_ANIMATION)
    vg_voice_stop (vg_app ()->voice);
  v->player = vg_player_new (vg_app ()->store, &m->file, m->kind == VG_CONTENT_ANIMATION,
                             m->kind == VG_CONTENT_ANIMATION, on_player_changed, v);
  watch_paintable (v);
  update_controls (v);
}

static void
show_index (Viewer *v, guint index)
{
  VgMessage *m;
  Item keep[3];
  g_autofree char *count = NULL, *label = NULL;

  if (index >= v->messages->len)
    return;
  /* the neighbours' pictures moved along rather than loaded again */
  memcpy (keep, v->items, sizeof keep);
  for (int i = 0; i < 3; i++)
    v->items[i] = (Item) { G_MAXUINT, NULL, NULL, NULL, FALSE };
  for (int i = 0; i < 3; i++)
    {
      guint want = index + i - 1;
      gboolean moved = FALSE;

      if (index + i < 1)
        continue;
      for (int j = 0; j < 3; j++)
        if (keep[j].index == want)
          {
            v->items[i] = keep[j];
            keep[j] = (Item) { G_MAXUINT, NULL, NULL, NULL, FALSE };
            moved = TRUE;
            break;
          }
      if (!moved)
        item_load (v, i, want);
    }
  for (int j = 0; j < 3; j++)
    item_clear (&keep[j]);
  if (index == v->index && v->player)
    return;
  v->index = index;
  reset_zoom (v);
  stop_player (v);
  m = message_at (v, index);
  start_player (v);
  gtk_label_set_text (GTK_LABEL (v->caption), m ? m->text.text : "");
  gtk_widget_set_visible (v->caption, m && m->text.text && *m->text.text);
  /* TRANSLATORS: the photo or video shown, of the chat's: "3 of 12" */
  count = g_strdup_printf (_("%u of %u"), index + 1, v->messages->len);
  gtk_label_set_text (GTK_LABEL (v->counter), count);
  gtk_widget_set_visible (v->counter, v->messages->len > 1);
  label = g_strdup_printf ("%s, %s", m && is_video (m) ? _("Video") : _("Photo"), count);
  gtk_accessible_update_property (GTK_ACCESSIBLE (v->stage), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  update_controls (v);
  gtk_widget_queue_draw (v->stage);
}

/* ---- the page ---- */

static void
close_viewer (Viewer *v)
{
  vg_ui_pop (v->page);
}

static void
viewer_free (gpointer data)
{
  Viewer *v = data;

  g_clear_handle_id (&v->tap_id, g_source_remove);
  g_clear_handle_id (&v->seek_id, g_source_remove);
  stop_player (v);
  for (int i = 0; i < 3; i++)
    item_clear (&v->items[i]);
  if (v->window)
    {
      if (v->fullscreened)
        gtk_window_unfullscreen (GTK_WINDOW (v->window));
      if (g_object_get_data (G_OBJECT (v->window), "vg-viewer") == v)
        g_object_set_data (G_OBJECT (v->window), "vg-viewer", NULL);
      g_object_remove_weak_pointer (G_OBJECT (v->window), (gpointer *) &v->window);
    }
  if (v->held_chat && vg_storage_get_default ())
    vg_storage_release (vg_storage_get_default (), v->held_chat);
  g_ptr_array_unref (v->messages);
  g_free (v);
}

static void
on_unrealize (GtkWidget *page, Viewer *v)
{
  /* the page off the window: no sound goes on behind it */
  stop_player (v);
}

static GtkWidget *
control_button (const char *icon, const char *label)
{
  GtkWidget *button = vg_ui_icon_button (icon, label);

  gtk_widget_add_css_class (button, "vg-viewer-button");
  return button;
}

void
vg_viewer_open (GtkWidget *from, const char *title, GPtrArray *messages, guint index)
{
  Viewer *v;
  GtkWidget *overlay, *bar, *box, *row, *center;
  GtkGesture *drag, *zoom, *click;
  GtkEventController *scroll, *key;
  GtkRoot *root = gtk_widget_get_root (from);

  if (!root || !messages || index >= messages->len)
    return;
  v = g_new0 (Viewer, 1);
  v->messages = g_ptr_array_ref (messages);
  v->held_chat = ((VgMessage *) messages->pdata[index])->chat_id;
  if (v->held_chat && vg_storage_get_default ())
    vg_storage_hold (vg_storage_get_default (), v->held_chat);
  v->index = G_MAXUINT;
  v->zoom = 1;
  v->chrome = TRUE;
  for (int i = 0; i < 3; i++)
    v->items[i].index = G_MAXUINT;

  overlay = gtk_overlay_new ();
  v->stage = g_object_new (VG_TYPE_STAGE, NULL);
  VG_STAGE (v->stage)->viewer = v;
  gtk_accessible_update_property (GTK_ACCESSIBLE (v->stage), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Photo"), -1);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), v->stage);

  /* the top: back and the chat's name */
  /* its back arrow pops the page, as every page's does (vg-ui.c) */
  v->top = vg_ui_page_new (title ? title : "", TRUE, NULL, &bar);
  gtk_widget_add_css_class (v->top, "vg-viewer-top");
  gtk_widget_set_valign (v->top, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), v->top);

  /* the middle: loading, or why it cannot be shown */
  center = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  gtk_widget_set_halign (center, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (center, GTK_ALIGN_CENTER);
  gtk_widget_set_can_target (center, FALSE);
  v->spinner = gtk_spinner_new ();
  gtk_widget_set_size_request (v->spinner, 40, 40);
  gtk_widget_add_css_class (v->spinner, "vg-viewer-spinner");
  gtk_box_append (GTK_BOX (center), v->spinner);
  v->error = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (v->error), TRUE);
  gtk_label_set_justify (GTK_LABEL (v->error), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (v->error), 30);
  gtk_widget_add_css_class (v->error, "vg-viewer-error");
  gtk_box_append (GTK_BOX (center), v->error);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), center);

  /* the bottom: the caption, the count, and a video's controls */
  v->bottom = box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_add_css_class (box, "vg-viewer-bottom");
  gtk_widget_set_valign (box, GTK_ALIGN_END);
  v->caption = gtk_label_new (NULL);
  gtk_label_set_wrap (GTK_LABEL (v->caption), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (v->caption), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (v->caption), 4);
  gtk_label_set_ellipsize (GTK_LABEL (v->caption), PANGO_ELLIPSIZE_END);
  gtk_label_set_xalign (GTK_LABEL (v->caption), 0);
  gtk_widget_add_css_class (v->caption, "vg-viewer-caption");
  gtk_box_append (GTK_BOX (box), v->caption);
  v->controls = row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  v->play = control_button ("vg-play-symbolic", _("Play"));
  g_signal_connect (v->play, "clicked", G_CALLBACK (on_play), v);
  gtk_box_append (GTK_BOX (row), v->play);
  v->time = gtk_label_new ("0:00");
  gtk_widget_add_css_class (v->time, "vg-viewer-time");
  gtk_box_append (GTK_BOX (row), v->time);
  v->scale = gtk_scale_new_with_range (GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.1);
  gtk_scale_set_draw_value (GTK_SCALE (v->scale), FALSE);
  gtk_range_set_show_fill_level (GTK_RANGE (v->scale), TRUE);
  gtk_range_set_restrict_to_fill_level (GTK_RANGE (v->scale), FALSE);
  gtk_widget_set_hexpand (v->scale, TRUE);
  gtk_widget_set_valign (v->scale, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (v->scale, "vg-viewer-scale");
  gtk_accessible_update_property (GTK_ACCESSIBLE (v->scale), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Position"), -1);
  g_signal_connect (v->scale, "change-value", G_CALLBACK (on_change_value), v);
  gtk_box_append (GTK_BOX (row), v->scale);
  v->duration = gtk_label_new ("0:00");
  gtk_widget_add_css_class (v->duration, "vg-viewer-time");
  gtk_box_append (GTK_BOX (row), v->duration);
  v->fullscreen = control_button ("vg-fullscreen-symbolic", _("Full screen"));
  g_signal_connect (v->fullscreen, "clicked", G_CALLBACK (on_fullscreen), v);
  gtk_box_append (GTK_BOX (row), v->fullscreen);
  gtk_box_append (GTK_BOX (box), row);
  v->counter = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (v->counter), 0);
  gtk_widget_add_css_class (v->counter, "vg-viewer-counter");
  gtk_box_append (GTK_BOX (box), v->counter);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), box);

  v->page = overlay;
  gtk_widget_add_css_class (overlay, "vg-viewer");
  g_object_set_data_full (G_OBJECT (overlay), "vg-viewer", v, viewer_free);
  g_signal_connect (overlay, "unrealize", G_CALLBACK (on_unrealize), v);
  g_signal_connect (overlay, "destroy", G_CALLBACK (on_unrealize), v);

  drag = gtk_gesture_drag_new ();
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), v);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), v);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), v);
  gtk_widget_add_controller (v->stage, GTK_EVENT_CONTROLLER (drag));
  zoom = gtk_gesture_zoom_new ();
  g_signal_connect (zoom, "begin", G_CALLBACK (on_zoom_begin), v);
  g_signal_connect (zoom, "scale-changed", G_CALLBACK (on_zoom_changed), v);
  gtk_widget_add_controller (v->stage, GTK_EVENT_CONTROLLER (zoom));
  gtk_gesture_group (zoom, drag);
  click = gtk_gesture_click_new ();
  g_signal_connect (click, "released", G_CALLBACK (on_released), v);
  gtk_widget_add_controller (v->stage, GTK_EVENT_CONTROLLER (click));
  scroll = gtk_event_controller_scroll_new (GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
  g_signal_connect (scroll, "scroll", G_CALLBACK (on_scroll), v);
  gtk_widget_add_controller (v->stage, scroll);
  key = gtk_event_controller_key_new ();
  g_signal_connect (key, "key-pressed", G_CALLBACK (on_key), v);
  gtk_widget_add_controller (overlay, key);

  v->window = GTK_WIDGET (root);
  g_object_add_weak_pointer (G_OBJECT (v->window), (gpointer *) &v->window);
  g_object_set_data (G_OBJECT (v->window), "vg-viewer", v);
  show_index (v, index);
  vg_ui_push (from, overlay);
  gtk_widget_grab_focus (v->stage);
}

/* ---- VIBEGRAM_START's steps, and the tests' look ---- */

static Viewer *
viewer_of (GtkWidget *window)
{
  return window ? g_object_get_data (G_OBJECT (window), "vg-viewer") : NULL;
}

gboolean
vg_viewer_step (GtkWidget *window, const char *what)
{
  Viewer *v = viewer_of (window);

  if (!v)
    return FALSE;
  if (g_str_equal (what, "next") || g_str_equal (what, "prev"))
    {
      guint index = v->index + (g_str_equal (what, "next") ? 1 : -1);

      if (index < v->messages->len)
        show_index (v, index);
    }
  else if (g_str_equal (what, "zoom"))
    toggle_zoom (v, gtk_widget_get_width (v->stage) / 2.0, gtk_widget_get_height (v->stage) / 2.0);
  else if (g_str_equal (what, "play") && v->player)
    vg_player_play (v->player);
  else if (g_str_equal (what, "pause") && v->player)
    vg_player_pause (v->player);
  else if (g_str_has_prefix (what, "seek:") && v->player)
    vg_player_seek (v->player, g_ascii_strtod (what + 5, NULL));
  else if (g_str_equal (what, "fullscreen"))
    on_fullscreen (NULL, v);
  else if (g_str_equal (what, "chrome"))
    set_chrome (v, !v->chrome);
  else
    return FALSE;
  return TRUE;
}

gboolean
vg_viewer_get_state (GtkWidget *window, guint *index, gboolean *shown, int *player_state, double *position)
{
  Viewer *v = viewer_of (window);

  if (!v)
    return FALSE;
  if (index)
    *index = v->index;
  if (shown)
    *shown = v->player ? v->paintable && gdk_paintable_get_intrinsic_width (v->paintable) > 0
                       : v->items[1].full != NULL;
  if (player_state)
    *player_state = v->player ? (int) vg_player_get_state (v->player) : -1;
  if (position)
    *position = v->player ? vg_player_get_position (v->player) : 0;
  return TRUE;
}
