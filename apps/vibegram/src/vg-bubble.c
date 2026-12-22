/* VgBubble: a message drawn by itself (vg-bubble.h). */
#include "vg-bubble.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-format.h"
#include "vg-frames.h"

#include <glib/gi18n.h>
#include <string.h>
#include <vibeos.h>

static GSList *all_bubbles;   /* to draw again when what is drawn changes (vg_bubble_redraw_all) */

#define SIDE       8          /* the list's inset at both sides */
#define AVATAR     34         /* a sender's avatar beside a group's bubbles */
#define AVATAR_COL (AVATAR + 6)
#define PAD_H      10
#define PAD_V      6
#define RADIUS     16
#define TAIL       5          /* the corner at the sender's side of a run's last bubble */
#define INSET      3          /* a picture's inset in its bubble */
#define TIME_GAP   8
#define TICK       15
#define ICON       14
#define MEDIA_MAX  320
#define STICKER    160
#define ROUND      44         /* a voice note's play button, a file's circle */
#define WAVE_W     180
#define GAP_FIRST  8
#define GAP        2

typedef struct {
  int      width;             /* the widget's width this is for; 0: not laid out */
  guint    text;              /* and VgApp's text_layouts: the text's size and font */
  double   height;
  gboolean bubble;            /* a bubble drawn (not a service line or a sticker alone) */
  double   bx, by, bw, bh;
  double   cx, cw;            /* the content's x and width */
  double   sender_y, forward_y, reply_y, reply_h, media_y, media_x, media_w, media_h, body_y, body_h, text_y;
  double   time_x, time_y, time_w;
  gboolean time_over;         /* drawn over the picture, in a pill */
  double   avatar_y;
} Geo;

struct _VgBubble {
  GtkWidget      parent;
  VgBubbleHost  *host;
  VgMessage     *message;
  gulong         changed_id, file_id;
  Geo            geo;
  PangoLayout   *sender, *forward, *reply_name, *reply_text, *time, *name, *size, *avatar_initials;
  guint          fonts;       /* VgApp's text_layouts the small layouts' fonts were set for */
  GdkTexture    *picture, *avatar;
  VgMediaHandle *picture_handle, *avatar_handle;
  int            picture_size;
  gboolean       pressed;
};

G_DEFINE_FINAL_TYPE (VgBubble, vg_bubble, GTK_TYPE_WIDGET)

static gboolean
outgoing (VgMessage *m)
{
  return m->outgoing && !m->channel_post;
}

static gboolean
is_service (VgMessage *m)
{
  return m->kind == VG_CONTENT_SERVICE;
}

static gboolean
is_sticker (VgMessage *m)
{
  return m->kind == VG_CONTENT_STICKER || m->kind == VG_CONTENT_VIDEO_NOTE;
}

static gboolean
has_picture (VgMessage *m)
{
  return m->kind == VG_CONTENT_PHOTO || m->kind == VG_CONTENT_VIDEO || m->kind == VG_CONTENT_ANIMATION;
}

static gboolean
shows_sender (VgBubble *self)
{
  VgMessage *m = self->message;

  return self->host->show_senders && !outgoing (m) && !is_service (m);
}

/* the file whose picture shows: a photo's, a sticker's; a video's or an animated sticker's still */
static const VgFileInfo *
picture_file (VgMessage *m)
{
  if (m->kind == VG_CONTENT_PHOTO || (m->kind == VG_CONTENT_STICKER && !m->sticker_animated))
    return &m->file;
  if (m->thumb.id)
    return &m->thumb;
  return NULL;
}

/* ---- colours ---- */

static GdkRGBA
fill_color (VgMessage *m)
{
  return vibeos_color (outgoing (m) ? VIBEOS_PRIMARY_CONTAINER : VIBEOS_SURFACE_CONTAINER_HIGH);
}

static GdkRGBA
text_color (VgMessage *m)
{
  return vibeos_color (outgoing (m) ? VIBEOS_ON_PRIMARY_CONTAINER : VIBEOS_ON_SURFACE);
}

static GdkRGBA
accent_color (VgMessage *m)
{
  return vibeos_color (outgoing (m) ? VIBEOS_ON_PRIMARY_CONTAINER : VIBEOS_PRIMARY);
}

static GdkRGBA
meta_color (VgMessage *m)
{
  return outgoing (m) ? vibeos_color_alpha (VIBEOS_ON_PRIMARY_CONTAINER, 0.72) : vibeos_color (VIBEOS_ON_SURFACE_VARIANT);
}

static GdkRGBA
sender_color (gint64 id)
{
  static const VibeosColor colors[] = { VIBEOS_PRIMARY, VIBEOS_TERTIARY, VIBEOS_SECONDARY };

  return vibeos_color (colors[(guint) ((id < 0 ? -id : id) % G_N_ELEMENTS (colors))]);
}

/* ---- the text's layout, kept with the message ---- */

static PangoAttribute *
ranged (PangoAttribute *attr, const VgEntity *e)
{
  attr->start_index = e->start;
  attr->end_index = e->end;
  return attr;
}

static char *
body_text (VgMessage *m)
{
  switch (m->kind)
    {
    case VG_CONTENT_TEXT:
    case VG_CONTENT_PHOTO:
    case VG_CONTENT_VIDEO:
    case VG_CONTENT_ANIMATION:
    case VG_CONTENT_VOICE:
    case VG_CONTENT_AUDIO:
    case VG_CONTENT_DOCUMENT:
      return NULL;            /* the message's own text, with its entities */
    case VG_CONTENT_SERVICE:
      return vg_format_service (vg_app ()->store, m);
    default:
      return vg_format_preview (vg_app ()->store, m);
    }
}

static PangoLayout *
text_layout (VgBubble *self, int width)
{
  VgMessage *m = self->message;
  PangoLayout *layout = m->layout;
  g_autofree char *own = NULL;

  /* made before the text's size or font changed: made again */
  if (layout && m->layout_text != vg_app ()->text_layouts)
    {
      vg_message_invalidate (m);
      layout = NULL;
    }
  if (layout && m->layout_width == width)
    return layout;
  if (!layout)
    {
      PangoAttrList *attrs = pango_attr_list_new ();

      own = body_text (m);
      /* at Settings > Text size (vg-text-size.h) */
      layout = vg_draw_layout_scaled (GTK_WIDGET (self), is_service (m) ? 14 : 16, is_service (m) ? 500 : 400,
                                      vg_app ()->text_scale);
      m->layout_text = vg_app ()->text_layouts;
      pango_layout_set_wrap (layout, PANGO_WRAP_WORD_CHAR);
      if (is_service (m))
        pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
      pango_layout_set_text (layout, own ? own : m->text.text ? m->text.text : "", -1);
      if (!own)
        {
          GdkRGBA link = accent_color (m);
          gsize len = strlen (m->text.text ? m->text.text : "");

          for (guint i = 0; i < m->text.n_entities; i++)
            {
              const VgEntity *e = &m->text.entities[i];

              if (e->end > len || e->start >= e->end)
                continue;
              switch (e->kind)
                {
                case VG_ENTITY_BOLD:
                  pango_attr_list_insert (attrs, ranged (pango_attr_weight_new (vibeos_font_weight (700)), e));
                  break;
                case VG_ENTITY_ITALIC:
                  pango_attr_list_insert (attrs, ranged (pango_attr_style_new (PANGO_STYLE_ITALIC), e));
                  break;
                case VG_ENTITY_UNDERLINE:
                  pango_attr_list_insert (attrs, ranged (pango_attr_underline_new (PANGO_UNDERLINE_SINGLE), e));
                  break;
                case VG_ENTITY_STRIKE:
                  pango_attr_list_insert (attrs, ranged (pango_attr_strikethrough_new (TRUE), e));
                  break;
                case VG_ENTITY_CODE:
                  pango_attr_list_insert (attrs, ranged (pango_attr_family_new ("monospace"), e));
                  break;
                case VG_ENTITY_SPOILER:
                  {
                    GdkRGBA hidden = vibeos_color (VIBEOS_OUTLINE);

                    pango_attr_list_insert (attrs, ranged (pango_attr_background_new (hidden.red * 65535,
                                                                                     hidden.green * 65535,
                                                                                     hidden.blue * 65535), e));
                    pango_attr_list_insert (attrs, ranged (pango_attr_foreground_new (hidden.red * 65535,
                                                                                     hidden.green * 65535,
                                                                                     hidden.blue * 65535), e));
                  }
                  break;
                case VG_ENTITY_QUOTE:
                  pango_attr_list_insert (attrs, ranged (pango_attr_style_new (PANGO_STYLE_ITALIC), e));
                  break;
                case VG_ENTITY_URL:
                case VG_ENTITY_TEXT_URL:
                case VG_ENTITY_MENTION:
                  pango_attr_list_insert (attrs, ranged (pango_attr_foreground_new (link.red * 65535,
                                                                                   link.green * 65535,
                                                                                   link.blue * 65535), e));
                  if (e->kind != VG_ENTITY_MENTION)
                    pango_attr_list_insert (attrs, ranged (pango_attr_underline_new (PANGO_UNDERLINE_SINGLE), e));
                  break;
                }
            }
        }
      else if (m->kind != VG_CONTENT_SERVICE)
        pango_attr_list_insert (attrs, pango_attr_style_new (PANGO_STYLE_ITALIC));
      pango_layout_set_attributes (layout, attrs);
      pango_attr_list_unref (attrs);
      m->layout = layout;
    }
  pango_layout_set_width (layout, width * PANGO_SCALE);
  m->layout_width = width;
  return layout;
}

static gboolean
has_text (VgMessage *m)
{
  if (m->kind == VG_CONTENT_TEXT || m->kind == VG_CONTENT_SERVICE)
    return TRUE;
  if (m->kind == VG_CONTENT_STICKER || m->kind == VG_CONTENT_VIDEO_NOTE)
    return FALSE;
  if (has_picture (m) || m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_AUDIO ||
      m->kind == VG_CONTENT_DOCUMENT)
    return m->text.text && *m->text.text;
  return TRUE;
}

/* ---- the small layouts, set at bind ---- */

/* their sizes: Settings > Text size's, as the message's text has it, but for the avatar's initials */
static void
set_fonts (VgBubble *self)
{
  double s = vg_app ()->text_scale;

  vg_draw_layout_font_scaled (self->sender, 14, 500, s);
  vg_draw_layout_font_scaled (self->forward, 13, 500, s);
  vg_draw_layout_font_scaled (self->reply_name, 13, 500, s);
  vg_draw_layout_font_scaled (self->reply_text, 13, 400, s);
  vg_draw_layout_font_scaled (self->time, 12, 400, s);
  vg_draw_layout_font_scaled (self->name, 15, 500, s);
  vg_draw_layout_font_scaled (self->size, 13, 400, s);
  vg_draw_layout_font (self->avatar_initials, 13, 500);
  self->fonts = vg_app ()->text_layouts;
}

static void
ensure_layouts (VgBubble *self)
{
  if (!self->time)
    {
      self->sender = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->forward = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->reply_name = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->reply_text = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->time = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->name = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->size = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      self->avatar_initials = gtk_widget_create_pango_layout (GTK_WIDGET (self), NULL);
      for (PangoLayout **l = (PangoLayout *[]) { self->sender, self->forward, self->reply_name, self->reply_text,
                                                  self->name, NULL }; *l; l++)
        {
          pango_layout_set_ellipsize (*l, PANGO_ELLIPSIZE_END);
          pango_layout_set_single_paragraph_mode (*l, TRUE);
        }
    }
  if (self->fonts != vg_app ()->text_layouts)
    set_fonts (self);
}

static void
set_reply_texts (VgBubble *self)
{
  VgMessage *m = self->message, *replied;

  if (!m->reply_to_id)
    return;
  replied = self->host->reply (self->host, m);
  if (replied)
    {
      g_autofree char *name = vg_store_sender_name (vg_app ()->store, replied, TRUE);
      g_autofree char *text = vg_format_preview (vg_app ()->store, replied);

      pango_layout_set_text (self->reply_name, name, -1);
      pango_layout_set_text (self->reply_text, text, -1);
    }
  else
    {
      pango_layout_set_text (self->reply_name, _("Reply"), -1);
      pango_layout_set_text (self->reply_text, "…", -1);
    }
}

static void
set_texts (VgBubble *self)
{
  VgMessage *m = self->message;
  VgStore *store = vg_app ()->store;
  GString *time = g_string_new (NULL);

  ensure_layouts (self);
  if (shows_sender (self))
    {
      g_autofree char *name = vg_store_sender_name (store, m, TRUE);
      g_autofree char *initials = vg_format_initials (name);

      pango_layout_set_text (self->sender, name, -1);
      pango_layout_set_text (self->avatar_initials, initials, -1);
    }
  if (m->origin != VG_ORIGIN_NONE)
    {
      g_autofree char *from = NULL, *line = NULL;

      if (m->origin == VG_ORIGIN_USER)
        from = vg_store_user_name (store, m->origin_id);
      else if (m->origin == VG_ORIGIN_CHAT)
        {
          VgChat *chat = vg_store_get_chat (store, m->origin_id);

          from = g_strdup (chat ? chat->title : m->origin_name ? m->origin_name : "");
        }
      else
        from = g_strdup (m->origin_name ? m->origin_name : "");
      /* TRANSLATORS: over a forwarded message; %s is who sent it first */
      line = g_strdup_printf (_("Forwarded from %s"), from);
      pango_layout_set_text (self->forward, line, -1);
    }
  set_reply_texts (self);
  if (!m->time_text)
    m->time_text = vg_format_clock (m->date);
  if (m->deleted)
    g_string_append_printf (time, "%s  ", _("deleted"));
  else if (m->edit_date)
    g_string_append_printf (time, "%s  ", _("edited"));
  g_string_append (time, m->time_text);
  pango_layout_set_text (self->time, time->str, -1);
  g_string_free (time, TRUE);
  if (m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO)
    {
      pango_layout_set_text (self->name, m->file_name && *m->file_name ? m->file_name : _("File"), -1);
    }
  if (m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO || m->kind == VG_CONTENT_VOICE)
    {
      const VgFileInfo *f = vg_store_get_file (store, m->file.id);
      g_autofree char *size = NULL;

      if (m->kind == VG_CONTENT_VOICE)
        size = vg_format_duration (m->duration);
      else if (f && !f->complete && f->downloaded > 0)
        {
          g_autofree char *done = vg_format_size (f->downloaded), *all = vg_format_size (m->file.size);

          /* TRANSLATORS: a download's progress: "1.2 MB of 4.8 MB" */
          size = g_strdup_printf (_("%s of %s"), done, all);
        }
      else
        size = vg_format_size (m->file.size);
      pango_layout_set_text (self->size, size, -1);
    }
}

/* ---- the geometry ---- */

static double
time_block_width (VgBubble *self)
{
  int w;

  vg_draw_size (self->time, &w, NULL);
  return w + (outgoing (self->message) ? 3 + TICK : 0) + (self->message->deleted ? ICON + 3 : 0);
}

static void
lay_out (VgBubble *self, int width)
{
  VgMessage *m = self->message;
  Geo *g = &self->geo;
  double max_w, inner_max, top, y, content_w = 0, avatar_col;
  int tw = 0, th = 0, time_h, w;
  gboolean text = has_text (m);

  if (g->width == width && width > 0 && g->text == vg_app ()->text_layouts)
    return;
  memset (g, 0, sizeof *g);
  g->width = width;
  g->text = vg_app ()->text_layouts;
  ensure_layouts (self);
  /* their whole widths: drawing ellipsizes them to the bubble it laid out last (another message's, or this one's
   * before its reply came), and measured so they would keep it that narrow */
  for (PangoLayout **l = (PangoLayout *[]) { self->sender, self->forward, self->reply_name, self->reply_text,
                                              self->name, NULL }; *l; l++)
    pango_layout_set_width (*l, -1);
  top = m->series_first ? GAP_FIRST : GAP;
  vg_draw_size (self->time, NULL, &time_h);
  g->time_w = time_block_width (self);

  if (is_service (m))
    {
      PangoLayout *layout = text_layout (self, MAX (40, MIN (width - 2 * SIDE - 48, 360) - 24));

      vg_draw_size (layout, &tw, &th);
      g->bw = tw + 24;
      g->bh = th + 10;
      g->bx = (width - g->bw) / 2;
      g->by = top + 2;
      g->text_y = 5;
      g->cx = 12;
      g->height = g->by + g->bh + 4;
      return;
    }

  avatar_col = shows_sender (self) ? AVATAR_COL : 0;
  max_w = MIN (width - 2 * SIDE - avatar_col - 40, 520);
  max_w = MAX (max_w, 120);
  inner_max = max_w - 2 * PAD_H;

  if (is_sticker (m))
    {
      double sw = STICKER, sh = STICKER;

      if (m->width > 0 && m->height > 0 && m->kind == VG_CONTENT_STICKER)
        {
          double scale = STICKER / (double) MAX (m->width, m->height);

          sw = m->width * scale;
          sh = m->height * scale;
        }
      g->media_w = sw;
      g->media_h = sh;
      g->bw = sw;
      g->by = top;
      g->media_y = 0;
      g->bh = sh + (m->reply_to_id ? 0 : 0);
      g->bx = outgoing (m) ? width - SIDE - g->bw : SIDE + avatar_col;
      g->time_over = TRUE;
      g->time_x = g->bw - g->time_w - 8;
      g->time_y = g->bh - time_h - 4;
      g->height = g->by + g->bh;
      g->avatar_y = g->by + g->bh - AVATAR;
      return;
    }

  g->bubble = TRUE;
  y = PAD_V;
  if (has_picture (m))
    {
      double aspect = m->width > 0 && m->height > 0 ? (double) m->height / m->width : 0.75;
      double mw = MIN (max_w, MEDIA_MAX), mh = mw * aspect;

      if (mh > 400)
        {
          mh = 400;
          mw = MAX (160, mh / aspect);
          mw = MIN (mw, MIN (max_w, MEDIA_MAX));
        }
      mh = MAX (mh, 100);
      g->media_w = mw - 2 * INSET;
      g->media_h = mh;
      content_w = mw - 2 * PAD_H;
      inner_max = content_w;
    }
  /* the lines over the content */
  if (shows_sender (self) && m->series_first)
    {
      vg_draw_size (self->sender, &w, NULL);
      g->sender_y = y;
      content_w = MAX (content_w, MIN (w, inner_max));
      vg_draw_size (self->sender, NULL, &th);
      y += th + 2;
    }
  if (m->origin != VG_ORIGIN_NONE)
    {
      vg_draw_size (self->forward, &w, &th);
      g->forward_y = y;
      content_w = MAX (content_w, MIN (w, inner_max));
      y += th + 2;
    }
  if (m->reply_to_id)
    {
      int nw, nh, rw, rh;

      vg_draw_size (self->reply_name, &nw, &nh);
      vg_draw_size (self->reply_text, &rw, &rh);
      g->reply_y = y + 2;
      g->reply_h = nh + rh + 8;
      content_w = MAX (content_w, MIN (MAX (nw, rw) + 12, inner_max));
      content_w = MAX (content_w, MIN (140, inner_max));
      y = g->reply_y + g->reply_h + 4;
    }
  if (has_picture (m))
    {
      g->media_y = y == PAD_V ? INSET : y;
      g->media_x = INSET;
      y = g->media_y + g->media_h + (text ? PAD_V : 0);
    }
  else if (m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO)
    {
      int nw = 0, nh = 0, sw, sh;

      g->body_y = y;
      vg_draw_size (self->size, &sw, &sh);
      /* the row as tall as the round button, or as its lines at a large text size */
      if (m->kind == VG_CONTENT_VOICE)
        {
          content_w = MAX (content_w, MIN (ROUND + 10 + WAVE_W, inner_max));
          g->body_h = MAX (ROUND, sh + 24);   /* the waveform 16 dp at least, over the duration */
        }
      else
        {
          vg_draw_size (self->name, &nw, &nh);
          content_w = MAX (content_w, MIN (ROUND + 10 + MAX (MAX (nw, sw), 120), inner_max));
          g->body_h = MAX (ROUND, nh + sh + 4);
        }
      y += g->body_h + (text ? PAD_V : 0);
    }
  if (text)
    {
      PangoLayout *layout = text_layout (self, (int) inner_max);
      PangoLayoutLine *last;
      PangoRectangle line;
      double last_w;
      int n;

      vg_draw_size (layout, &tw, &th);
      n = pango_layout_get_line_count (layout);
      last = pango_layout_get_line_readonly (layout, n - 1);
      pango_layout_line_get_pixel_extents (last, NULL, &line);
      last_w = line.x + line.width;
      g->text_y = y;
      content_w = MAX (content_w, tw);
      if (last_w + TIME_GAP + g->time_w <= inner_max)
        {
          content_w = MAX (content_w, last_w + TIME_GAP + g->time_w);
          y += th;
          g->time_y = y - time_h;
        }
      else
        {
          content_w = MAX (content_w, g->time_w);
          y += th;
          g->time_y = y;
          y += time_h;
        }
      y += PAD_V;
    }
  else if (has_picture (m))
    {
      g->time_over = TRUE;
      y += INSET;
      g->time_y = g->media_y + g->media_h - time_h - 8;
    }
  else
    {
      /* a voice note or a file: the time on the size's line, at the end */
      g->time_y = g->body_y + g->body_h - time_h;
      y += PAD_V;
    }
  g->cx = PAD_H;
  g->cw = content_w;
  g->bw = has_picture (m) ? g->media_w + 2 * INSET : content_w + 2 * PAD_H;
  g->bh = y;
  g->by = top;
  g->bx = outgoing (m) ? width - SIDE - g->bw : SIDE + avatar_col;
  g->time_x = g->time_over ? g->bw - g->time_w - INSET - 10 : g->cx + g->cw - g->time_w;
  g->height = g->by + g->bh;
  g->avatar_y = g->by + g->bh - AVATAR;
}

/* ---- drawing ---- */

static void
draw_time (VgBubble *self, GtkSnapshot *snapshot, double x, double y, gboolean over)
{
  VgMessage *m = self->message;
  GdkRGBA color = over ? vibeos_color (VIBEOS_WHITE) : meta_color (m);
  int w, h;

  vg_draw_size (self->time, &w, &h);
  if (over)
    {
      GdkRGBA scrim = { 0, 0, 0, 0.45 };

      vg_draw_rect (snapshot, x - 6, y - 2, self->geo.time_w + 12, h + 4, (h + 4) / 2.0, &scrim);
    }
  if (m->deleted)
    {
      GdkRGBA error = vibeos_color (VIBEOS_ERROR);

      vg_draw_icon (snapshot, GTK_WIDGET (self), "vg-trash-symbolic", x, y + (h - ICON) / 2.0, ICON,
                    over ? &color : &error);
      x += ICON + 3;
    }
  vg_draw_text (snapshot, self->time, x, y, &color);
  if (outgoing (m))
    {
      const char *tick = m->failed ? "vg-error-symbolic"
                         : m->pending ? "vg-clock-symbolic"
                         : m->id <= self->host->chat->last_read_outbox ? "vg-check-double-symbolic"
                         : "vg-check-symbolic";

      vg_draw_icon (snapshot, GTK_WIDGET (self), tick, x + w + 3, y + (h - TICK) / 2.0, TICK, &color);
    }
}

static void
draw_waveform (VgBubble *self, GtkSnapshot *snapshot, double x, double y, double w, double h, double progress)
{
  VgMessage *m = self->message;
  GdkRGBA played = accent_color (m), rest = outgoing (m) ? vibeos_color_alpha (VIBEOS_ON_PRIMARY_CONTAINER, 0.35)
                                                          : vibeos_color (VIBEOS_OUTLINE_VARIANT);
  int bars = MAX (1, (int) (w / 4));

  for (int i = 0; i < bars; i++)
    {
      double v = 0.15;

      if (m->n_waveform)
        v = MAX (0.12, m->waveform[i * m->n_waveform / bars] / 31.0);
      vg_draw_rect (snapshot, x + i * 4, y + h - v * h, 2.5, v * h, 1.25, (i + 0.5) / bars <= progress ? &played
                                                                                                    : &rest);
    }
}

static void
draw_bubble (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgBubble *self = VG_BUBBLE (widget);
  VgMessage *m = self->message;
  Geo *g;
  GdkRGBA fill, text, accent, meta;
  int width = gtk_widget_get_width (widget);

  if (!m)
    return;
  lay_out (self, width);
  g = &self->geo;
  fill = fill_color (m);
  text = text_color (m);
  accent = accent_color (m);
  meta = meta_color (m);

  if (self->host->highlight == m->id && g_get_monotonic_time () < self->host->highlight_until)
    {
      GdkRGBA hl = vibeos_color_alpha (VIBEOS_PRIMARY, 0.14);

      gtk_snapshot_append_color (snapshot, &hl, &GRAPHENE_RECT_INIT (0, 0, width, gtk_widget_get_height (widget)));
    }

  if (is_service (m))
    {
      GdkRGBA pill = vibeos_color_alpha (VIBEOS_SURFACE_CONTAINER_HIGHEST, 0.92);
      GdkRGBA on = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);

      vg_draw_rect (snapshot, g->bx, g->by, g->bw, g->bh, MIN (14, g->bh / 2), &pill);
      vg_draw_text (snapshot, m->layout, g->bx + g->cx, g->by + g->text_y, &on);
      return;
    }

  /* a group's sender avatar, by the run's last bubble */
  if (shows_sender (self) && m->series_last)
    vg_draw_avatar (snapshot, SIDE, g->avatar_y, AVATAR, self->avatar, NULL, self->avatar_initials, m->sender_id);

  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (g->bx, g->by));

  if (!g->bubble)
    {
      /* a sticker on its own */
      if (self->picture)
        vg_draw_picture (snapshot, self->picture, 0, 0, g->media_w, g->media_h,
                         m->kind == VG_CONTENT_VIDEO_NOTE ? g->media_w / 2 : 0);
      else if (m->kind == VG_CONTENT_VIDEO_NOTE && m->minithumb)
        vg_draw_picture (snapshot, vg_media_mini (vg_app ()->media, m->minithumb), 0, 0, g->media_w, g->media_h,
                         g->media_w / 2);
      else if (m->emoji)
        {
          PangoLayout *big = vg_draw_layout (widget, 72, 400);
          int ew, eh;

          pango_layout_set_text (big, m->emoji, -1);
          vg_draw_size (big, &ew, &eh);
          vg_draw_text (snapshot, big, (g->media_w - ew) / 2, (g->media_h - eh) / 2, &text);
          g_object_unref (big);
        }
      draw_time (self, snapshot, g->time_x, g->time_y, TRUE);
      gtk_snapshot_restore (snapshot);
      return;
    }

  /* the bubble */
  {
    GskRoundedRect rect;
    graphene_size_t r = GRAPHENE_SIZE_INIT (RADIUS, RADIUS), t = GRAPHENE_SIZE_INIT (TAIL, TAIL);
    gboolean tail = m->series_last;

    gsk_rounded_rect_init (&rect, &GRAPHENE_RECT_INIT (0, 0, g->bw, g->bh), &r, &r,
                           tail && outgoing (m) ? &t : &r, tail && !outgoing (m) ? &t : &r);
    gtk_snapshot_push_rounded_clip (snapshot, &rect);
    gtk_snapshot_append_color (snapshot, &fill, &rect.bounds);
    if (self->pressed)
      {
        GdkRGBA pressed = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.08);

        gtk_snapshot_append_color (snapshot, &pressed, &rect.bounds);
      }
    gtk_snapshot_pop (snapshot);
  }

  if (shows_sender (self) && m->series_first)
    {
      GdkRGBA color = sender_color (m->sender_id);

      pango_layout_set_width (self->sender, g->cw * PANGO_SCALE);
      vg_draw_text (snapshot, self->sender, g->cx, g->sender_y, &color);
    }
  if (m->origin != VG_ORIGIN_NONE)
    {
      pango_layout_set_width (self->forward, g->cw * PANGO_SCALE);
      vg_draw_text (snapshot, self->forward, g->cx, g->forward_y, &accent);
    }
  if (m->reply_to_id)
    {
      GdkRGBA back = outgoing (m) ? vibeos_color_alpha (VIBEOS_ON_PRIMARY_CONTAINER, 0.08)
                                  : vibeos_color_alpha (VIBEOS_PRIMARY, 0.08);
      int nh;

      vg_draw_rect (snapshot, g->cx, g->reply_y, g->cw, g->reply_h, 6, &back);
      vg_draw_rect (snapshot, g->cx, g->reply_y, 3, g->reply_h, 1.5, &accent);
      pango_layout_set_width (self->reply_name, (g->cw - 14) * PANGO_SCALE);
      pango_layout_set_width (self->reply_text, (g->cw - 14) * PANGO_SCALE);
      vg_draw_size (self->reply_name, NULL, &nh);
      vg_draw_text (snapshot, self->reply_name, g->cx + 9, g->reply_y + 4, &accent);
      vg_draw_text (snapshot, self->reply_text, g->cx + 9, g->reply_y + 4 + nh, &text);
    }
  if (has_picture (m))
    {
      GdkTexture *shown = self->picture ? self->picture : vg_media_mini (vg_app ()->media, m->minithumb);
      double radius = RADIUS - INSET;

      if (shown)
        vg_draw_picture (snapshot, shown, g->media_x, g->media_y, g->media_w, g->media_h, radius);
      else
        {
          GdkRGBA empty = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);

          vg_draw_rect (snapshot, g->media_x, g->media_y, g->media_w, g->media_h, radius, &empty);
        }
      if (m->kind != VG_CONTENT_PHOTO)
        {
          GdkRGBA scrim = { 0, 0, 0, 0.45 }, white = vibeos_color (VIBEOS_WHITE);
          double cx = g->media_x + g->media_w / 2, cy = g->media_y + g->media_h / 2;
          g_autofree char *duration = m->kind == VG_CONTENT_VIDEO ? vg_format_duration (m->duration)
                                                                  : g_strdup (_("GIF"));
          PangoLayout *label = vg_draw_layout (widget, 12, 500);
          int lw, lh;

          vg_draw_rect (snapshot, cx - 24, cy - 24, 48, 48, 24, &scrim);
          vg_draw_icon (snapshot, widget, "vg-play-symbolic", cx - 9, cy - 10, 20, &white);
          pango_layout_set_text (label, duration, -1);
          vg_draw_size (label, &lw, &lh);
          vg_draw_rect (snapshot, g->media_x + 8, g->media_y + 8, lw + 12, lh + 4, (lh + 4) / 2.0, &scrim);
          vg_draw_text (snapshot, label, g->media_x + 14, g->media_y + 10, &white);
          g_object_unref (label);
        }
    }
  if (m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO)
    {
      GdkRGBA on = vibeos_color (outgoing (m) ? VIBEOS_PRIMARY_CONTAINER : VIBEOS_ON_PRIMARY);
      GdkRGBA circle = outgoing (m) ? vibeos_color (VIBEOS_ON_PRIMARY_CONTAINER) : vibeos_color (VIBEOS_PRIMARY);
      double progress = 0;
      int state = m->kind == VG_CONTENT_VOICE ? self->host->voice (self->host, m, &progress) : 0;
      const VgFileInfo *f = vg_store_get_file (vg_app ()->store, m->file.id);
      gboolean have = (f && f->complete) || m->file.complete;
      const char *icon = m->kind == VG_CONTENT_VOICE ? (state == 1 ? "vg-pause-symbolic" : "vg-play-symbolic")
                         : have ? "vg-file-symbolic" : "vg-download-symbolic";
      double round_y = g->body_y + (g->body_h - ROUND) / 2;
      int sw, sh;

      vg_draw_rect (snapshot, g->cx, round_y, ROUND, ROUND, ROUND / 2.0, &circle);
      vg_draw_icon (snapshot, widget, icon, g->cx + (ROUND - 18) / 2.0, round_y + (ROUND - 18) / 2.0, 18, &on);
      vg_draw_size (self->size, &sw, &sh);
      if (m->kind == VG_CONTENT_VOICE)
        {
          double ww = MIN (WAVE_W, g->cw - ROUND - 10);

          /* not listened to: a dot after the duration (the time is at the line's end) */
          if (!m->listened && !outgoing (m))
            vg_draw_rect (snapshot, g->cx + ROUND + 10 + sw + 6, g->body_y + g->body_h - sh + sh / 2.0 - 3, 6, 6, 3,
                          &accent);
          draw_waveform (self, snapshot, g->cx + ROUND + 10, g->body_y + 4, ww, g->body_h - sh - 8,
                         state ? progress : 0);
          vg_draw_text (snapshot, self->size, g->cx + ROUND + 10, g->body_y + g->body_h - sh, &meta);
        }
      else
        {
          int nh;

          pango_layout_set_width (self->name, (g->cw - ROUND - 10) * PANGO_SCALE);
          vg_draw_size (self->name, NULL, &nh);
          vg_draw_text (snapshot, self->name, g->cx + ROUND + 10, g->body_y + (g->body_h - nh - sh) / 2.0, &text);
          vg_draw_text (snapshot, self->size, g->cx + ROUND + 10, g->body_y + (g->body_h - nh - sh) / 2.0 + nh,
                        &meta);
        }
    }
  if (has_text (m) && m->layout)
    vg_draw_text (snapshot, m->layout, g->cx, g->text_y, &text);
  draw_time (self, snapshot, g->time_x, g->time_y, g->time_over);
  gtk_snapshot_restore (snapshot);
}

/* ---- size ---- */

static void
vg_bubble_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  gint64 since = g_get_monotonic_time ();

  draw_bubble (widget, snapshot);
  vg_frames_cost (VG_FRAMES_SNAPSHOT, since);
}

static int last_width; /* the width the last bubble was given */

static void
vg_bubble_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  VgBubble *self = VG_BUBBLE (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = VG_BUBBLE_MIN_WIDTH;
      *natural = VG_BUBBLE_NATURAL_WIDTH;
      return;
    }
  if (!self->message)
    {
      *minimum = *natural = 1;
      return;
    }
  /* a measure for no width (a scroller's natural size, before the row's real one) answered at the width the bubble or
   * the last one had: laid out at some other width, each new row's text would be wrapped twice a frame */
  if (for_size <= 0)
    for_size = self->geo.width > 0 ? self->geo.width : last_width > 0 ? last_width : 360;
  {
    gint64 since = g_get_monotonic_time ();

    lay_out (self, for_size);
    vg_frames_cost (VG_FRAMES_MEASURE, since);
  }
  *minimum = *natural = (int) ceil (self->geo.height);
}

static GtkSizeRequestMode
vg_bubble_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

/* ---- pictures ---- */

static void
on_picture (GdkTexture *texture, gpointer data)
{
  VgBubble *self = data;

  self->picture_handle = NULL;
  g_set_object (&self->picture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_avatar (GdkTexture *texture, gpointer data)
{
  VgBubble *self = data;

  self->avatar_handle = NULL;
  g_set_object (&self->avatar, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
fetch_pictures (VgBubble *self)
{
  VgMessage *m = self->message;
  const VgFileInfo *file = picture_file (m);
  GdkTexture *texture;

  if (file && !self->picture && !self->picture_handle)
    {
      double scale = vibeos_device_scale (GTK_WIDGET (self));
      int size = m->kind == VG_CONTENT_STICKER ? (int) (STICKER * scale)
                 : (int) (MAX (MEDIA_MAX, 400) * scale);

      /* to a few sizes, so that the cache keeps one of each picture */
      size = (size + 127) / 128 * 128;
      texture = vg_media_get (vg_app ()->media, file, size, m->kind == VG_CONTENT_STICKER ? VG_MEDIA_STICKER
                                                                                         : VG_MEDIA_PICTURE,
                              on_picture, self, &self->picture_handle);
      if (texture)
        self->picture = g_object_ref (texture);
    }
  if (shows_sender (self) && !self->avatar && !self->avatar_handle)
    {
      const VgUserData *user = m->sender_is_chat ? NULL : vg_store_get_user (vg_app ()->store, m->sender_id);
      VgChat *chat = m->sender_is_chat ? vg_store_get_chat (vg_app ()->store, m->sender_id) : NULL;
      const VgFileInfo *photo = user ? &user->photo : chat ? &chat->photo : NULL;

      if (photo && photo->id)
        {
          texture = vg_media_get (vg_app ()->media, photo, 0, VG_MEDIA_AVATAR, on_avatar, self,
                                  &self->avatar_handle);
          if (texture)
            self->avatar = g_object_ref (texture);
        }
    }
}

/* ---- binding ---- */

static void
on_message_changed (VgMessage *message, VgBubble *self)
{
  set_texts (self);
  self->geo.width = 0;
  if (!self->picture)
    fetch_pictures (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
on_file_changed (VgStore *store, int id, VgBubble *self)
{
  if (self->message && id == self->message->file.id && !picture_file (self->message))
    {
      set_texts (self);
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

void
vg_bubble_bind (VgBubble *self, VgMessage *message)
{
  gint64 since = g_get_monotonic_time ();

  vg_bubble_unbind (self);
  vg_frames_note_bind (message);
  self->message = g_object_ref (message);
  self->changed_id = g_signal_connect (message, "changed", G_CALLBACK (on_message_changed), self);
  if (message->kind == VG_CONTENT_DOCUMENT || message->kind == VG_CONTENT_AUDIO)
    self->file_id = g_signal_connect (vg_app ()->store, "file-changed", G_CALLBACK (on_file_changed), self);
  set_texts (self);
  self->geo.width = 0;
  fetch_pictures (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
  vg_frames_cost (VG_FRAMES_BIND, since);
}

void
vg_bubble_unbind (VgBubble *self)
{
  if (!self->message)
    return;
  g_clear_signal_handler (&self->changed_id, self->message);
  g_clear_signal_handler (&self->file_id, vg_app ()->store);
  vg_media_cancel (&self->picture_handle);
  vg_media_cancel (&self->avatar_handle);
  g_clear_object (&self->picture);
  g_clear_object (&self->avatar);
  g_clear_object (&self->message);
  self->geo.width = 0;
}

VgMessage *
vg_bubble_get_message (VgBubble *self)
{
  return self->message;
}

void
vg_bubble_get_rect (VgBubble *self, graphene_rect_t *rect)
{
  lay_out (self, gtk_widget_get_width (GTK_WIDGET (self)));
  graphene_rect_init (rect, self->geo.bx, self->geo.by, self->geo.bw, self->geo.bh);
}

static gboolean
inside (double x, double y, double rx, double ry, double rw, double rh)
{
  return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

VgArea
vg_bubble_pick (VgBubble *self, double x, double y, char **url)
{
  VgMessage *m = self->message;
  Geo *g = &self->geo;

  if (url)
    *url = NULL;
  if (!m)
    return VG_AREA_NONE;
  lay_out (self, gtk_widget_get_width (GTK_WIDGET (self)));
  if (!inside (x, y, g->bx, g->by, g->bw, g->bh))
    return VG_AREA_NONE;
  x -= g->bx;
  y -= g->by;
  if (m->reply_to_id && inside (x, y, g->cx, g->reply_y, g->cw, g->reply_h))
    return VG_AREA_REPLY;
  if (has_picture (m) && inside (x, y, g->media_x, g->media_y, g->media_w, g->media_h))
    return VG_AREA_MEDIA;
  if (m->kind == VG_CONTENT_VOICE && inside (x, y, g->cx, g->body_y, ROUND, g->body_h))
    return VG_AREA_PLAY;
  if ((m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO) &&
      inside (x, y, g->cx, g->body_y, g->cw, g->body_h))
    return VG_AREA_FILE;
  if (has_text (m) && m->layout && !is_service (m) && y >= g->text_y)
    {
      int index, trailing;

      if (pango_layout_xy_to_index (m->layout, (x - g->cx) * PANGO_SCALE, (y - g->text_y) * PANGO_SCALE, &index,
                                    &trailing))
        for (guint i = 0; i < m->text.n_entities; i++)
          {
            const VgEntity *e = &m->text.entities[i];

            if ((guint) index < e->start || (guint) index >= e->end)
              continue;
            if (e->kind == VG_ENTITY_TEXT_URL && e->url)
              {
                if (url)
                  *url = g_strdup (e->url);
                return VG_AREA_LINK;
              }
            if (e->kind == VG_ENTITY_URL)
              {
                g_autofree char *text = g_strndup (m->text.text + e->start, e->end - e->start);

                if (url)
                  *url = strstr (text, "://") ? g_steal_pointer (&text) : g_strdup_printf ("https://%s", text);
                return VG_AREA_LINK;
              }
          }
    }
  return VG_AREA_BUBBLE;
}

/* ---- the object ---- */

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgBubble *self)
{
  if (vg_bubble_pick (self, x, y, NULL) == VG_AREA_NONE)
    return;
  self->pressed = TRUE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_released (GtkGestureClick *gesture, int n, double x, double y, VgBubble *self)
{
  g_autofree char *url = NULL;
  VgArea area;

  if (self->pressed)
    {
      self->pressed = FALSE;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
  area = vg_bubble_pick (self, x, y, &url);
  if (area != VG_AREA_NONE && area != VG_AREA_BUBBLE)
    self->host->activate (self->host, self, area, url);
}

static void
on_stopped (VgBubble *self)
{
  if (!self->pressed)
    return;
  self->pressed = FALSE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_bubble_dispose (GObject *object)
{
  VgBubble *self = VG_BUBBLE (object);

  all_bubbles = g_slist_remove (all_bubbles, self);
  vg_bubble_unbind (self);
  g_clear_object (&self->sender);
  g_clear_object (&self->forward);
  g_clear_object (&self->reply_name);
  g_clear_object (&self->reply_text);
  g_clear_object (&self->time);
  g_clear_object (&self->name);
  g_clear_object (&self->size);
  g_clear_object (&self->avatar_initials);
  G_OBJECT_CLASS (vg_bubble_parent_class)->dispose (object);
}

static void
vg_bubble_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgBubble *self = VG_BUBBLE (widget);

  last_width = width;
  if (self->geo.width != width)
    self->geo.width = 0;
}

static void
vg_bubble_class_init (VgBubbleClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_bubble_dispose;
  widget_class->measure = vg_bubble_measure;
  widget_class->get_request_mode = vg_bubble_request_mode;
  widget_class->snapshot = vg_bubble_snapshot;
  widget_class->size_allocate = vg_bubble_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "vg-bubble");
}

static void
vg_bubble_init (VgBubble *self)
{
  all_bubbles = g_slist_prepend (all_bubbles, self);
  GtkGesture *click = gtk_gesture_click_new ();

  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "stopped", G_CALLBACK (on_stopped), self);
  g_signal_connect_swapped (click, "cancel", G_CALLBACK (on_stopped), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
}

GtkWidget *
vg_bubble_new (VgBubbleHost *host)
{
  VgBubble *self = g_object_new (VG_TYPE_BUBBLE, NULL);

  self->host = host;
  return GTK_WIDGET (self);
}

/* ---- the day's pill ---- */

GtkWidget *
vg_day_header_new (void)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_widget_add_css_class (label, "vg-day");
  gtk_widget_set_halign (label, GTK_ALIGN_CENTER);
  return label;
}

void
vg_day_header_set (GtkWidget *header, gint64 unix_time)
{
  g_autofree char *day = vg_format_day (unix_time);

  gtk_label_set_text (GTK_LABEL (header), day);
}

void
vg_bubble_redraw_all (void)
{
  for (GSList *l = all_bubbles; l; l = l->next)
    gtk_widget_queue_draw (l->data);
}

void
vg_bubble_text_changed (void)
{
  for (GSList *l = all_bubbles; l; l = l->next)
    gtk_widget_queue_resize (l->data);
}
