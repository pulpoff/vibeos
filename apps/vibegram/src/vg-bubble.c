/* VgBubble: a message drawn by itself (vg-bubble.h). */
#include "vg-bubble.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-files.h"
#include "vg-format.h"
#include "vg-frames.h"
#include "vg-storage.h"
#include "vg-text-size.h"
#include "vg-tg-icon.h"
#include "vg-tg-lottie.h"
#include "vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

static GSList *all_bubbles;   /* to draw again when what is drawn changes (vg_bubble_redraw_all) */

/* Telegram's ChatMessageCell and MessageDrawable (SPEC §4.3, A2 §1), in dp */
#define SIDE       11         /* a bubble's body from the screen's edge; its tail reaches 5.4 past */
#define AVATAR     42         /* a sender's avatar beside a group's bubbles, at 6 dp, the run's last */
#define AVATAR_X   6
#define AVATAR_COL 48         /* the group's bubbles then at 59 */
#define PAD_H      11         /* the text from the body's sides */
#define PAD_V      6          /* between parts inside a bubble */
#define NEAR       6          /* the corners on the sender's side where the run goes on (or the radius, if less) */
#define TAIL       5.4        /* the tail's tip past the body, at its bottom */
#define INSET      2          /* a picture's inset in its bubble */
#define TIME_GAP   6          /* timeMore: the time after the last line */
#define TICKS      20.5       /* an outgoing time's room for its ticks */
#define TICK       12         /* msg_check_s, msg_halfcheck */
#define ICON       14
#define MEDIA_MAX  320
#define STICKER    160
#define ROUND      44         /* a voice note's play button, a file's circle */
#define WAVE_W     180
#define CELL_TEXT  8          /* the first line's top in the message's cell */
#define TAIL_TOP   11         /* the tail's curve from 11 dp over the bottom: a quarter of a 13 x 20 oval to 97 deg */
#define TOP_FIRST  3          /* the bubble in its cell: from the top, a run's first or joined */
#define TOP_JOINED 1
#define BOTTOM_LAST   4       /* and from the bottom, a run's last or joined: 7 dp between runs, 2 inside one */
#define BOTTOM_JOINED 1
/* emoji alone (MessageObject.TYPE_EMOJIS): Theme.chat_msgTextPaintEmoji, 120 dp times these, the text 6 dp into
 * the cell and 32 dp under it for the time (ChatMessageCell); an animated emoji's sticker at half the screen's
 * narrower side times the server's emojies_animated_zoom (0.625 by default), its stand-in at the largest */
#define EMOJI_FONT    120
#define EMOJI_TOP     6
#define EMOJI_FOOT    32
#define EMOJI_ZOOM    0.625
#define EMOJI_LARGE   0.68

typedef struct {
  int      width;             /* the widget's width this is for; 0: not laid out */
  guint    text;              /* and VgApp's text_layouts: the text's size and font */
  double   height;
  gboolean bubble;            /* a bubble drawn (not a service line or a sticker alone) */
  double   bx, by, bw, bh;
  double   cx, cw;            /* the content's x and width */
  double   sender_y, forward_y, reply_y, reply_h, media_y, media_x, media_w, media_h, body_y, body_h, text_y;
  double   time_x, time_y, time_w;   /* time_w: its text, and an outgoing one's ticks (TICKS) */
  gboolean time_over;         /* drawn over the picture, in a pill */
  gboolean tail;              /* MessageDrawable's tail, on a run's last bubble (not a picture's alone) */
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
  double         seek;         /* the last tap on a voice note's waveform, 0..1 */
  gboolean       preview_only; /* a photo shown as its small size: it does not download by itself in this chat */
  gint64         held_chat;    /* the chat whose files stay while it is shown (vg_storage_hold), 0: none */
  VgTgLottie    *lottie;       /* an animated emoji's sticker, once its file is here */
  gulong         lottie_id;
  gboolean       play_on_map;  /* to play once it shows */
  guint          plays;        /* times it started playing (the tests) */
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

/* Telegram's emoji alone (TYPE_EMOJIS), drawn big with no bubble: a text of emoji and nothing else, without
 * formatting, or an animated emoji whose sticker is not there; not a reply or a forward, which keep their bubble here
 * (Telegram draws theirs over the emoji). How many emoji, 0 when not */
static guint
big_emoji (VgMessage *m)
{
  if ((m->kind != VG_CONTENT_TEXT && m->kind != VG_CONTENT_EMOJI) || m->text.n_entities || m->reply_to_id ||
      m->origin != VG_ORIGIN_NONE)
    return 0;
  return vg_format_emoji_count (m->text.text);
}

/* an animated emoji drawn as its sticker (Telegram's TYPE_ANIMATED_STICKER for one), or its stand-in until the
 * sticker is here */
static gboolean
animated_emoji (VgMessage *m)
{
  return m->kind == VG_CONTENT_EMOJI && m->file.id && m->sticker_animated && !m->reply_to_id &&
         m->origin == VG_ORIGIN_NONE;
}

/* MessageObject.getTextPaint for emoji alone: 1 or 2 at .34 of 120 dp, 3 at .28, 4 at .22, more at .19 (Telegram's
 * larger .68 and .46 are for its custom emoji, which VibeGram does not show) */
static double
emoji_size (guint n)
{
  return EMOJI_FONT * (n <= 2 ? 0.34 : n == 3 ? 0.28 : n == 4 ? 0.22 : 0.19);
}

/* the font at `dp` dp: the emoji are Telegram's size whatever the text size is */
static void
emoji_font (PangoLayout *layout, double dp)
{
  PangoFontDescription *font = pango_font_description_copy (pango_layout_get_font_description (layout));

  pango_font_description_set_absolute_size (font, dp * PANGO_SCALE);
  pango_layout_set_font_description (layout, font);
  pango_font_description_free (font);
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

/* a file sent from the device, while TDLib uploads it: how much of it is up, 0..1 (the largest of the message's
 * files: a photo's size is the file sent) */
static gboolean
uploading (VgMessage *m, double *fraction)
{
  *fraction = 0;
  if (!m->pending || !m->outgoing || (!m->file.id && !m->full.id))
    return FALSE;
  for (const VgFileInfo **f = (const VgFileInfo *[]) { &m->file, &m->full, NULL }; *f; f++)
    {
      const VgFileInfo *known = (*f)->id ? vg_store_get_file (vg_app ()->store, (*f)->id) : NULL;
      const VgFileInfo *info = known ? known : *f;

      if (info->id && info->size > 0)
        *fraction = MAX (*fraction, CLAMP ((double) info->uploaded / info->size, 0, 1));
    }
  return TRUE;
}

/* the message is one sent from the device and not sent (yet): its ring cancels it, or its button sends it again */
static gboolean
sending_media (VgMessage *m)
{
  return m->outgoing && (m->pending || m->failed) &&
         (m->kind == VG_CONTENT_PHOTO || m->kind == VG_CONTENT_VIDEO || m->kind == VG_CONTENT_ANIMATION ||
          m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO || m->kind == VG_CONTENT_VOICE);
}

/* ---- colours ---- */

static GdkRGBA
fill_color (VgMessage *m)
{
  return vg_tg_color (outgoing (m) ? VG_TG_CHAT_OUT_BUBBLE : VG_TG_CHAT_IN_BUBBLE);
}

static GdkRGBA
text_color (VgMessage *m)
{
  return vg_tg_color (outgoing (m) ? VG_TG_CHAT_MESSAGE_TEXT_OUT : VG_TG_CHAT_MESSAGE_TEXT_IN);
}

/* links, forwards, replies' names and bars, the voice notes' and files' circles */
static GdkRGBA
accent_color (VgMessage *m)
{
  return vg_tg_color (outgoing (m) ? VG_TG_CHAT_MESSAGE_LINK_OUT : VG_TG_CHAT_MESSAGE_LINK_IN);
}

static GdkRGBA
meta_color (VgMessage *m)
{
  return vg_tg_color (outgoing (m) ? VG_TG_CHAT_OUT_TIME_TEXT : VG_TG_CHAT_IN_TIME_TEXT);
}

/* a group's sender's name: the peer colour (avatar_nameInMessage*) */
static GdkRGBA
sender_color (gint64 id)
{
  return vg_tg_color (vg_tg_name_key (id));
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
    case VG_CONTENT_EMOJI:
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
      /* at Settings > Message text size (vg-text-size.h): the size, a service line's max (16, it) - 2 */
      if (is_service (m))
        layout = vg_draw_layout (GTK_WIDGET (self),
                                 vg_text_size_action (vg_text_size_px (VG_TEXT_SIZE_DEFAULT, vg_app ()->text_scale)),
                                 500);
      else
        layout = vg_draw_layout_scaled (GTK_WIDGET (self), VG_TEXT_SIZE_DEFAULT, 400, vg_app ()->text_scale);
      if (big_emoji (m))
        emoji_font (layout, emoji_size (big_emoji (m)));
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
  if (m->kind == VG_CONTENT_TEXT || m->kind == VG_CONTENT_SERVICE || m->kind == VG_CONTENT_EMOJI)
    return TRUE;
  if (m->kind == VG_CONTENT_STICKER || m->kind == VG_CONTENT_VIDEO_NOTE)
    return FALSE;
  if (has_picture (m) || m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_AUDIO ||
      m->kind == VG_CONTENT_DOCUMENT)
    return m->text.text && *m->text.text;
  return TRUE;
}

/* ---- the small layouts, set at bind ---- */

/* their sizes: Telegram's at Settings > Message text size (the names, a forward's and a reply's lines
 * (2 size + 10) / 3, 14 at 16), the time, a file's name and size and the avatar's initials fixed */
static void
set_fonts (VgBubble *self)
{
  double smaller = vg_text_size_smaller (vg_text_size_px (VG_TEXT_SIZE_DEFAULT, vg_app ()->text_scale));

  vg_draw_layout_font (self->sender, smaller, 500);
  vg_draw_layout_font (self->forward, smaller, 500);
  vg_draw_layout_font (self->reply_name, smaller, 500);
  vg_draw_layout_font (self->reply_text, smaller, 400);
  vg_draw_layout_font (self->time, 12, 400);
  vg_draw_layout_font (self->name, 15, 500);
  vg_draw_layout_font (self->size, 13, 400);
  vg_draw_layout_font (self->avatar_initials, 15, 500);   /* AvatarDrawable: 18 sp at 50 dp */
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
                                                  self->name, self->size, NULL }; *l; l++)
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
      double up;

      if (m->kind == VG_CONTENT_VOICE)
        size = vg_format_duration (m->duration);
      else if (m->failed && sending_media (m))
        {
          g_autofree char *all = vg_format_size (m->file.size);

          /* TRANSLATORS: a file that did not go, and its size: "Not sent · 4.8 MB" */
          size = g_strdup_printf (_("Not sent · %s"), all);
        }
      else if (uploading (m, &up))
        {
          g_autofree char *done = vg_format_size ((gint64) (up * m->file.size)), *all = vg_format_size (m->file.size);

          size = g_strdup_printf (_("%s of %s"), done, all);
        }
      else if (f && !f->complete && (f->downloaded > 0 || vg_files_state (m, NULL) != VG_FILE_REMOTE))
        {
          g_autofree char *done = vg_format_size (f->downloaded), *all = vg_format_size (m->file.size);

          /* TRANSLATORS: a download's progress: "1.2 MB of 4.8 MB" */
          size = g_strdup_printf (_("%s of %s"), done, all);
          if (m->kind == VG_CONTENT_DOCUMENT && vg_files_state (m, NULL) == VG_FILE_PAUSED)
            {
              /* TRANSLATORS: a download paused, and how far it came: "Paused · 1.2 MB of 4.8 MB" */
              char *paused = g_strdup_printf (_("Paused · %s"), size);

              g_free (size);
              size = paused;
            }
        }
      else
        {
          g_autofree char *type = vg_files_type_label (m->file_name), *all = vg_format_size (m->file.size);

          /* a file's size, and its type: "4.8 MB · PDF" */
          size = type ? g_strdup_printf ("%s · %s", all, type) : g_strdup (all);
        }
      pango_layout_set_text (self->size, size, -1);
    }
}

/* ---- the geometry ---- */

static double
time_block_width (VgBubble *self)
{
  int w;

  vg_draw_size (self->time, &w, NULL);
  return w + (outgoing (self->message) ? TICKS : 0) + (self->message->deleted ? ICON + 3 : 0);
}

static void
lay_out (VgBubble *self, int width)
{
  VgMessage *m = self->message;
  Geo *g = &self->geo;
  double max_w, inner_max, top, bottom, y, y0, content_w = 0, avatar_col;
  int tw = 0, th = 0, time_h, w;
  gboolean text = has_text (m), joined_top = !m->series_first, joined_bottom = !m->series_last, time_line = FALSE;

  if (g->width == width && width > 0 && g->text == vg_app ()->text_layouts)
    return;
  memset (g, 0, sizeof *g);
  g->width = width;
  g->text = vg_app ()->text_layouts;
  ensure_layouts (self);
  /* their whole widths: drawing ellipsizes them to the bubble it laid out last (another message's, or this one's
   * before its reply came), and measured so they would keep it that narrow */
  for (PangoLayout **l = (PangoLayout *[]) { self->sender, self->forward, self->reply_name, self->reply_text,
                                              self->name, self->size, NULL }; *l; l++)
    pango_layout_set_width (*l, -1);
  /* the bubble's place in its cell (ChatMessageCell): 3 dp under a run's start, 1 inside it; 4 over the next run,
   * 1 over the next of its own */
  top = joined_top ? TOP_JOINED : TOP_FIRST;
  bottom = joined_bottom ? BOTTOM_JOINED : BOTTOM_LAST;
  vg_draw_size (self->time, NULL, &time_h);
  g->time_w = time_block_width (self);

  if (is_service (m))
    {
      /* ChatActionCell: 14 sp Medium, the text + 16 wide and the line + 6 tall, 4 dp over and under */
      PangoLayout *layout = text_layout (self, MAX (40, MIN (width - 30, 420) - 16));

      vg_draw_size (layout, &tw, &th);
      g->bw = tw + 16;
      g->bh = th + 6;
      g->bx = (width - g->bw) / 2;
      g->by = 4;
      g->text_y = 3;
      g->cx = 8;
      g->height = g->by + g->bh + 4;
      return;
    }

  /* the text's width: the screen's less 80 dp, 122 beside a group's avatars (MessageObject.getMaxMessageTextWidth) */
  avatar_col = shows_sender (self) ? AVATAR_COL : 0;
  inner_max = MIN (width - (avatar_col ? 122 : 80), 500);
  inner_max = MAX (inner_max, 120 - 2 * PAD_H);
  max_w = inner_max + 2 * PAD_H;

  if (animated_emoji (m))
    {
      /* ChatMessageCell: the sticker's size out of 512 of half the narrower side, zoomed */
      double side = MIN (width * 0.5, 320) * EMOJI_ZOOM;

      g->media_w = side * (m->width > 0 ? m->width : 512) / 512.0;
      g->media_h = side * (m->height > 0 ? m->height : 512) / 512.0;
      g->bw = MAX (g->media_w, g->time_w + 16);
      g->media_x = outgoing (m) ? g->bw - g->media_w : 0;
      g->bh = g->media_h;
      g->by = top;
      g->bx = outgoing (m) ? width - SIDE - g->bw : SIDE + avatar_col;
      g->time_over = TRUE;
      g->time_x = g->bw - g->time_w - 8;
      g->time_y = g->bh - time_h - 4;
      g->height = g->by + g->bh + bottom;
      g->avatar_y = g->height - AVATAR - 2;
      return;
    }
  if (big_emoji (m))
    {
      PangoLayout *layout = text_layout (self, (int) inner_max);

      vg_draw_size (layout, &tw, &th);
      g->media_w = tw;
      g->media_h = th;
      g->bw = MAX (tw, g->time_w + 16);
      g->cx = outgoing (m) ? g->bw - tw : 0;
      g->cw = tw;
      g->text_y = EMOJI_TOP;
      g->bh = EMOJI_TOP + th + EMOJI_FOOT - 6;
      g->by = top;
      g->bx = outgoing (m) ? width - SIDE - g->bw : SIDE + avatar_col;
      g->time_over = TRUE;
      g->time_x = g->bw - g->time_w - 8;
      g->time_y = g->bh - time_h - 4;
      g->height = g->by + g->bh + bottom;
      g->avatar_y = g->height - AVATAR - 2;
      return;
    }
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
      g->bh = sh;
      g->bx = outgoing (m) ? width - SIDE - g->bw : SIDE + avatar_col;
      g->time_over = TRUE;
      g->time_x = g->bw - g->time_w - 8;
      g->time_y = g->bh - time_h - 4;
      g->height = g->by + g->bh + bottom;
      g->avatar_y = g->height - AVATAR - 2;
      return;
    }

  g->bubble = TRUE;
  /* the first line 8 dp into the cell */
  y = y0 = CELL_TEXT - top;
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
      g->media_y = y == y0 ? INSET : y;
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
          /* without a caption the time is at the size line's end: "4.8 MB · PDF   10:30" */
          int line = sw + (text ? 0 : TIME_GAP + (int) ceil (g->time_w));

          vg_draw_size (self->name, &nw, &nh);
          content_w = MAX (content_w, MIN (ROUND + 10 + MAX (MAX (nw, line), 120), inner_max));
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
      /* timeMore: the time after the last line if it fits there (6 dp on, an incoming one's 4 more at its end),
       * else on a line of its own, 14 dp */
      {
        double more = TIME_GAP + g->time_w + (outgoing (m) ? 0 : 4);

        if (inner_max - last_w >= more)
          content_w = MAX (content_w, last_w + more - 4);
        else
          {
            content_w = MAX (content_w, g->time_w + (outgoing (m) ? 0 : 4) - 4);
            time_line = TRUE;
          }
      }
      y += th + 5.5 - (joined_top ? 1 : 0) + (joined_bottom ? 2 : 0) + (time_line ? 14 : 0);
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
  g->height = g->by + g->bh + bottom;
  g->tail = !joined_bottom && (text || !has_picture (m));
  if (g->time_over)
    g->time_x = g->bw - g->time_w - INSET - 10;
  else if (text)
    {
      /* at the end of the bubble: an incoming time 11 dp from it, an outgoing one's ticks 7.5 dp; its foot 6.5 dp
       * over the cell's (7.5 in a run) */
      g->time_x = g->bw - PAD_H - g->time_w + (outgoing (m) ? 4 : 0);
      g->time_y = g->height - (joined_top || joined_bottom ? 7.5 : 6.5) - time_h - g->by;
    }
  else
    g->time_x = g->cx + g->cw - g->time_w;
  /* a group's avatar at 6 dp, 2 over the cell's foot */
  g->avatar_y = g->height - AVATAR - 2;
}

/* ---- drawing ---- */

static void
draw_time (VgBubble *self, GtkSnapshot *snapshot, double x, double y, gboolean over)
{
  VgMessage *m = self->message;
  GdkRGBA color = over ? vg_tg_color (VG_TG_CHAT_MEDIA_TIME_TEXT) : meta_color (m);
  int w, h;

  vg_draw_size (self->time, &w, &h);
  if (over)
    {
      GdkRGBA scrim = vg_tg_color (VG_TG_CHAT_MEDIA_TIME_BACKGROUND);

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
      /* msg_check_s 8 dp after the time; read, it moves 4 dp in and msg_halfcheck follows 4.5 dp on, both in
       * chat_outSentCheckRead; their foot 1.5 dp over the time's */
      double tx = x + w, ty = y + h - 1.5 - TICK;
      gboolean read = m->id <= self->host->chat->last_read_outbox;
      GdkRGBA check = over ? vg_tg_color (VG_TG_CHAT_MEDIA_SENT_CHECK)
                      : vg_tg_color (read ? VG_TG_CHAT_OUT_SENT_CHECK_READ : VG_TG_CHAT_OUT_SENT_CHECK);

      if (m->failed)
        {
          GdkRGBA error = vibeos_color (VIBEOS_ERROR);

          vg_draw_icon (snapshot, GTK_WIDGET (self), "vg-error-symbolic", tx + 6, ty, TICK + 2, &error);
        }
      else if (m->pending)
        {
          GdkRGBA clock = over ? check : vg_tg_color (VG_TG_CHAT_OUT_SENT_CLOCK);

          vg_draw_icon (snapshot, GTK_WIDGET (self), "vg-clock-symbolic", tx + 8, ty, TICK, &clock);
        }
      else if (read)
        {
          vg_tg_icon_snapshot (snapshot, GTK_WIDGET (self), "msg_check_s", tx + 4, ty, TICK, &check);
          vg_tg_icon_snapshot (snapshot, GTK_WIDGET (self), "msg_halfcheck", tx + 8.5, ty, TICK, &check);
        }
      else
        vg_tg_icon_snapshot (snapshot, GTK_WIDGET (self), "msg_check_s", tx + 8, ty, TICK, &check);
    }
}

/* MessageDrawable's outline for a body 0..w x 0..h, an outgoing one's (mirrored for incoming): radius 17 (half the
 * height at most), 6 on the tail's side where the run goes on; the tail an 8 dp strip at the bottom, its tip 5.4 dp
 * past the body, its curve concave */
static GskPath *
bubble_path (double w, double h, gboolean tail, gboolean top_near, gboolean bottom_near)
{
  GskPathBuilder *b = gsk_path_builder_new ();
  double rad = MIN (vg_app ()->corners, h / 2), tr = top_near ? MIN (NEAR, rad) : rad;
  double br = bottom_near ? MIN (NEAR, rad) : rad;

  gsk_path_builder_move_to (b, rad, 0);
  gsk_path_builder_line_to (b, w - tr, 0);
  gsk_path_builder_arc_to (b, w, 0, w, tr);
  if (tail)
    {
      gsk_path_builder_line_to (b, w, h - TAIL_TOP);
      gsk_path_builder_svg_arc_to (b, 6.5, 10, 0, FALSE, FALSE, w + 6.5 + 6.5 * cos (G_PI * 97 / 180),
                                   h - TAIL_TOP + 10 * sin (G_PI * 97 / 180));
      gsk_path_builder_line_to (b, w + TAIL, h);
    }
  else
    {
      gsk_path_builder_line_to (b, w, h - br);
      gsk_path_builder_arc_to (b, w, h, w - br, h);
    }
  gsk_path_builder_line_to (b, rad, h);
  gsk_path_builder_arc_to (b, 0, h, 0, h - rad);
  gsk_path_builder_line_to (b, 0, rad);
  gsk_path_builder_arc_to (b, 0, 0, rad, 0);
  gsk_path_builder_close (b);
  return gsk_path_builder_free_to_path (b);
}

/* the path filled, mirrored for an incoming bubble */
/* the night theme's outgoing bubbles (Dark Blue: chat_outBubbleGradient over the screen): the 4-stop gradient down
 * the chat's height, each bubble showing its part of it */
static gboolean
night_gradient (VgMessage *m)
{
  return vg_tg_mode () == VG_TG_NIGHT && m && outgoing (m) && !is_service (m);
}

gboolean
vg_bubble_follows_view (GtkWidget *bubble)
{
  return VG_IS_BUBBLE (bubble) && night_gradient (VG_BUBBLE (bubble)->message);
}

static void
fill_gradient (GtkSnapshot *snapshot, GtkWidget *widget, GskPath *path, double w, double h, double body_y)
{
  static GskColorStop stops[4];
  static gboolean parsed;
  GtkWidget *view = gtk_widget_get_parent (widget);
  graphene_point_t at = GRAPHENE_POINT_INIT (0, body_y);
  double height = view ? MAX (1, gtk_widget_get_height (view)) : h;

  if (!parsed)
    {
      static const char *const colors[4] = { "#258DE5", "#4272DF", "#8146D7", "#9F3EAA" };

      for (int i = 0; i < 4; i++)
        {
          stops[i].offset = i / 3.0f;
          gdk_rgba_parse (&stops[i].color, colors[i]);
        }
      parsed = TRUE;
    }
  if (view && !gtk_widget_compute_point (widget, view, &GRAPHENE_POINT_INIT (0, body_y), &at))
    at.y = body_y;
  gtk_snapshot_push_fill (snapshot, path, GSK_FILL_RULE_WINDING);
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (-1, -1, w + 2, h + 2),
                                       &GRAPHENE_POINT_INIT (0, -at.y), &GRAPHENE_POINT_INIT (0, height - at.y),
                                       stops, 4);
  gtk_snapshot_pop (snapshot);
}

static void
fill_path (GtkSnapshot *snapshot, GskPath *path, gboolean out, double w, double dy, const GdkRGBA *color)
{
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (out ? 0 : w, dy));
  if (!out)
    gtk_snapshot_scale (snapshot, -1, 1);
  gtk_snapshot_append_fill (snapshot, path, GSK_FILL_RULE_WINDING, color);
  gtk_snapshot_restore (snapshot);
}

void
vg_bubble_draw_body (GtkSnapshot *snapshot, GtkWidget *widget, double w, double h, gboolean outgoing, gboolean tail,
                     gboolean pressed)
{
  GskPath *path = bubble_path (w, h, tail, FALSE, FALSE);
  GdkRGBA shadow = vg_tg_color (outgoing ? VG_TG_CHAT_OUT_BUBBLE_SHADOW : VG_TG_CHAT_IN_BUBBLE_SHADOW);
  GdkRGBA fill = vg_tg_color (outgoing ? VG_TG_CHAT_OUT_BUBBLE : VG_TG_CHAT_IN_BUBBLE);

  if (vg_tg_mode () == VG_TG_DAY)
    shadow.alpha = 0.16f;
  fill_path (snapshot, path, outgoing, w, 1.0 / MAX (1, gtk_widget_get_scale_factor (widget)), &shadow);
  fill_path (snapshot, path, outgoing, w, 0, &fill);
  if (pressed)
    {
      GdkRGBA over = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.08);

      fill_path (snapshot, path, outgoing, w, 0, &over);
    }
  gsk_path_unref (path);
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
      GdkRGBA pill = vg_tg_color (VG_TG_CHAT_SERVICE_BACKGROUND);
      GdkRGBA on = vg_tg_color (VG_TG_CHAT_SERVICE_TEXT);

      vg_draw_rect (snapshot, g->bx, g->by, g->bw, g->bh, MIN (11, g->bh / 2), &pill);
      vg_draw_text (snapshot, m->layout, g->bx + g->cx, g->by + g->text_y, &on);
      return;
    }

  /* a group's sender avatar, by the run's last bubble */
  if (shows_sender (self) && m->series_last)
    vg_draw_avatar (snapshot, AVATAR_X, g->avatar_y, AVATAR, self->avatar, NULL, self->avatar_initials,
                    m->sender_id);

  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (g->bx, g->by));

  if (!g->bubble && animated_emoji (m))
    {
      /* an animated emoji: its sticker playing, or the emoji at the largest size until the sticker is here */
      if (self->lottie)
        {
          gtk_snapshot_save (snapshot);
          gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (g->media_x, 0));
          gdk_paintable_snapshot (GDK_PAINTABLE (self->lottie), snapshot, g->media_w, g->media_h);
          gtk_snapshot_restore (snapshot);
        }
      else
        {
          PangoLayout *big = vg_draw_layout (widget, 16, 400);
          int ew, eh;

          emoji_font (big, MIN (EMOJI_FONT * EMOJI_LARGE, g->media_h * 0.72));
          pango_layout_set_text (big, m->emoji ? m->emoji : "", -1);
          vg_draw_size (big, &ew, &eh);
          vg_draw_text (snapshot, big, g->media_x + (g->media_w - ew) / 2, (g->media_h - eh) / 2, &text);
          g_object_unref (big);
        }
      draw_time (self, snapshot, g->time_x, g->time_y, TRUE);
      gtk_snapshot_restore (snapshot);
      return;
    }
  if (!g->bubble && big_emoji (m))
    {
      /* emoji alone, big, with the time in its pill under them */
      vg_draw_text (snapshot, m->layout, g->cx, g->text_y, &text);
      draw_time (self, snapshot, g->time_x, g->time_y, TRUE);
      gtk_snapshot_restore (snapshot);
      return;
    }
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

  /* the bubble, over its shadow: the same outline 1 px lower in chat_in/outBubbleShadow (a day theme's at 16 %) */
  {
    GskPath *path = bubble_path (g->bw, g->bh, g->tail, !m->series_first, !m->series_last);
    GdkRGBA shadow = vg_tg_color (outgoing (m) ? VG_TG_CHAT_OUT_BUBBLE_SHADOW : VG_TG_CHAT_IN_BUBBLE_SHADOW);

    if (vg_tg_mode () == VG_TG_DAY)
      shadow.alpha = 0.16f;
    fill_path (snapshot, path, outgoing (m), g->bw, 1.0 / MAX (1, gtk_widget_get_scale_factor (widget)), &shadow);
    if (night_gradient (m))
      fill_gradient (snapshot, widget, path, g->bw, g->bh, g->by);
    else
      fill_path (snapshot, path, outgoing (m), g->bw, 0, &fill);
    if (self->pressed)
      {
        GdkRGBA pressed = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.08);

        fill_path (snapshot, path, outgoing (m), g->bw, 0, &pressed);
      }
    gsk_path_unref (path);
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
      double radius = MAX (0, vg_app ()->corners - INSET);

      if (shown)
        vg_draw_picture (snapshot, shown, g->media_x, g->media_y, g->media_w, g->media_h, radius);
      else
        {
          GdkRGBA empty = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);

          vg_draw_rect (snapshot, g->media_x, g->media_y, g->media_w, g->media_h, radius, &empty);
        }
      if (self->preview_only)
        {
          /* a preview (Settings > Automatic download): the whole photo on a tap */
          GdkRGBA scrim = { 0, 0, 0, 0.45 }, white = vibeos_color (VIBEOS_WHITE);
          double cx = g->media_x + g->media_w / 2, cy = g->media_y + g->media_h / 2;

          vg_draw_rect (snapshot, cx - 22, cy - 22, 44, 44, 22, &scrim);
          vg_draw_icon (snapshot, widget, "vg-download-symbolic", cx - 9, cy - 9, 18, &white);
        }
      if (sending_media (m))
        {
          /* an upload: its ring, and an X that cancels it; a failed one: the button that sends it again */
          GdkRGBA scrim = { 0, 0, 0, 0.5 }, white = vibeos_color (VIBEOS_WHITE);
          double cx = g->media_x + g->media_w / 2, cy = g->media_y + g->media_h / 2, up;

          vg_draw_rect (snapshot, cx - 24, cy - 24, 48, 48, 24, &scrim);
          if (uploading (m, &up))
            {
              vg_draw_ring (snapshot, cx, cy, 20, 3, MAX (up, 0.02), &white);
              vg_draw_icon (snapshot, widget, "vg-close-symbolic", cx - 8, cy - 8, 16, &white);
            }
          else
            vg_draw_icon (snapshot, widget, "vg-retry-symbolic", cx - 9, cy - 9, 18, &white);
        }
      else if (m->kind != VG_CONTENT_PHOTO)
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
      int state = m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_AUDIO ? self->host->voice (self->host, m, &progress)
                                                                             : 0;
      double up = 0, down = 0;
      gboolean up_on = uploading (m, &up);
      /* a file received: its type's icon, with a download arrow beside it until it is here; the download's ring
       * around a pause (a tap pauses it), or around the arrow while paused (a tap goes on) */
      VgFileState file_state = m->kind == VG_CONTENT_DOCUMENT && !sending_media (m) ? vg_files_state (m, &down)
                                                                                    : VG_FILE_DONE;
      const char *icon = up_on ? "vg-close-symbolic"
                         : sending_media (m) ? "vg-retry-symbolic"
                         : m->kind == VG_CONTENT_VOICE || m->kind == VG_CONTENT_AUDIO
                         ? (state == 1 ? "vg-pause-symbolic" : "vg-play-symbolic")
                         : file_state == VG_FILE_DOWNLOADING ? "vg-pause-symbolic"
                         : file_state == VG_FILE_PAUSED ? "vg-download-symbolic"
                         : vg_files_type_icon (m->file_name, m->mime_type);
      double round_y = g->body_y + (g->body_h - ROUND) / 2;
      int sw, sh;

      vg_draw_rect (snapshot, g->cx, round_y, ROUND, ROUND, ROUND / 2.0, &circle);
      if (up_on)
        vg_draw_ring (snapshot, g->cx + ROUND / 2.0, round_y + ROUND / 2.0, ROUND / 2.0 - 4, 2.5, MAX (up, 0.02), &on);
      else if (file_state == VG_FILE_DOWNLOADING || file_state == VG_FILE_PAUSED)
        vg_draw_ring (snapshot, g->cx + ROUND / 2.0, round_y + ROUND / 2.0, ROUND / 2.0 - 4, 2.5, MAX (down, 0.02),
                      &on);
      vg_draw_icon (snapshot, widget, icon, g->cx + (ROUND - 18) / 2.0, round_y + (ROUND - 18) / 2.0, 18, &on);
      if (file_state == VG_FILE_REMOTE)
        {
          /* not downloaded: a small arrow at the circle's corner */
          GdkRGBA ring = fill_color (m);

          vg_draw_rect (snapshot, g->cx + ROUND - 18, round_y + ROUND - 18, 20, 20, 10, &ring);
          vg_draw_rect (snapshot, g->cx + ROUND - 16, round_y + ROUND - 16, 16, 16, 8, &circle);
          vg_draw_icon (snapshot, widget, "vg-arrow-down-symbolic", g->cx + ROUND - 13, round_y + ROUND - 13, 10, &on);
        }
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
          pango_layout_set_width (self->size, MAX (g->cw - ROUND - 10 - (has_text (m) ? 0 : TIME_GAP + g->time_w), 1) *
                                              PANGO_SCALE);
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

/* ---- Settings > Automatic download (vg-storage.h) ---- */

/* the chat's kind (the text size's sample messages' is a private chat's) */
static VgChatKind
chat_kind (VgBubble *self)
{
  return self->host->chat ? self->host->chat->kind : VG_CHAT_PRIVATE;
}

/* the file on the device already: downloaded, and not deleted since by Settings > Storage */
static gboolean
have_file (const VgFileInfo *file)
{
  const VgFileInfo *known = file ? vg_store_get_file (vg_app ()->store, file->id) : NULL;

  if (!known)
    known = file;
  return known && known->complete && known->path && *known->path && g_file_test (known->path, G_FILE_TEST_EXISTS);
}

/* a photo's picture: the size to show when it is here or downloads by itself in this chat, else its preview (the
 * whole downloads on a tap, in the viewer) */
static const VgFileInfo *
shown_file (VgBubble *self)
{
  VgMessage *m = self->message;

  self->preview_only = FALSE;
  if (m->kind != VG_CONTENT_PHOTO || !m->file.id || m->preview.id == m->file.id || have_file (&m->file) ||
      vg_storage_auto_download (vg_app ()->settings, chat_kind (self), VG_AUTO_PHOTOS, m->file.size))
    return picture_file (m);
  /* the largest, downloaded by the viewer */
  if (m->full.id && have_file (&m->full))
    return &m->full;
  self->preview_only = TRUE;
  /* a photo with no small size: its minithumbnail alone */
  return m->preview.id ? &m->preview : NULL;
}

/* a video or a file downloaded as it shows, where it downloads by itself */
static void
auto_download (VgBubble *self)
{
  VgMessage *m = self->message;
  const VgFileInfo *known;
  VgAutoMedia media;

  if (m->kind == VG_CONTENT_VIDEO || m->kind == VG_CONTENT_ANIMATION || m->kind == VG_CONTENT_VIDEO_NOTE)
    media = VG_AUTO_VIDEOS;
  else if (m->kind == VG_CONTENT_DOCUMENT || m->kind == VG_CONTENT_AUDIO)
    media = VG_AUTO_FILES;
  else
    return;
  if (!m->file.id || !vg_storage_auto_download (vg_app ()->settings, chat_kind (self), media, m->file.size))
    return;
  known = vg_store_get_file (vg_app ()->store, m->file.id);
  if ((known && known->active) || have_file (&m->file))
    return;
  vg_media_download (vg_app ()->media, m->file.id, 1);
}

static void
fetch_pictures (VgBubble *self)
{
  VgMessage *m = self->message;
  const VgFileInfo *file = self->picture || self->picture_handle ? picture_file (m) : shown_file (self);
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

/* ---- an animated emoji's sticker ---- */

static void
play_emoji (VgBubble *self)
{
  if (!gtk_widget_get_mapped (GTK_WIDGET (self)))
    {
      self->play_on_map = TRUE;
      return;
    }
  self->play_on_map = FALSE;
  self->plays++;
  vg_tg_lottie_play (self->lottie, GTK_WIDGET (self), 0, -1, FALSE);
}

static void
on_lottie_frame (GdkPaintable *paintable, VgBubble *self)
{
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the sticker's TGS read once it is here (then played once, as Telegram plays an animated emoji as it comes), or
 * downloaded through TDLib, as the stickers' files are; its stand-in shows meanwhile */
static void
load_emoji (VgBubble *self)
{
  VgMessage *m = self->message;
  const VgFileInfo *known;
  g_autoptr (GBytes) bytes = NULL;
  g_autofree char *data = NULL;
  gsize len;

  if (!m || !animated_emoji (m) || self->lottie)
    return;
  known = vg_store_get_file (vg_app ()->store, m->file.id);
  if (!known)
    known = &m->file;
  if (!have_file (known))
    {
      if (!known->active)
        vg_media_download (vg_app ()->media, m->file.id, 1);
      return;
    }
  if (!g_file_get_contents (known->path, &data, &len, NULL))
    return;
  bytes = g_bytes_new_take (g_steal_pointer (&data), len);
  lay_out (self, gtk_widget_get_width (GTK_WIDGET (self)) > 0 ? gtk_widget_get_width (GTK_WIDGET (self))
                                                               : VG_BUBBLE_NATURAL_WIDTH);
  self->lottie = vg_tg_lottie_new_from_bytes (bytes, known->path, MAX (self->geo.media_w, 1));
  if (!self->lottie)
    return;
  self->lottie_id = g_signal_connect (self->lottie, "invalidate-contents", G_CALLBACK (on_lottie_frame), self);
  play_emoji (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
drop_emoji (VgBubble *self)
{
  if (!self->lottie)
    return;
  vg_tg_lottie_stop (self->lottie);
  g_clear_signal_handler (&self->lottie_id, self->lottie);
  g_clear_object (&self->lottie);
  self->play_on_map = FALSE;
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

/* the texts again for a file's progress: laid out again when the size line is wider or narrower than it was ("1.2
 * MB of 4.8 MB" for "4.8 MB · PDF"), else only drawn */
static void
file_texts_changed (VgBubble *self)
{
  int before = 0, after = 0;

  if (self->size)
    {
      pango_layout_set_width (self->size, -1);
      vg_draw_size (self->size, &before, NULL);
    }
  set_texts (self);
  if (self->size)
    vg_draw_size (self->size, &after, NULL);
  if (after != before && self->message && self->message->kind != VG_CONTENT_VOICE)
    {
      self->geo.width = 0;
      gtk_widget_queue_resize (GTK_WIDGET (self));
    }
  else
    gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_file_changed (VgStore *store, int id, VgBubble *self)
{
  if (self->message && sending_media (self->message) &&
      (id == self->message->file.id || id == self->message->full.id))
    {
      /* an upload's progress */
      file_texts_changed (self);
      return;
    }
  if (self->message && self->preview_only && (id == self->message->file.id || id == self->message->full.id) &&
      have_file (vg_store_get_file (store, id)))
    {
      /* the whole photo came (opened in the viewer): it is shown instead, and the preview until it is decoded */
      g_autoptr (GdkTexture) preview = g_steal_pointer (&self->picture);

      vg_media_cancel (&self->picture_handle);
      fetch_pictures (self);
      if (!self->picture)
        self->picture = g_steal_pointer (&preview);
      return;
    }
  if (self->message && animated_emoji (self->message) && id == self->message->file.id)
    {
      load_emoji (self);
      return;
    }
  if (self->message && id == self->message->file.id && !picture_file (self->message))
    file_texts_changed (self);
}

void
vg_bubble_bind (VgBubble *self, VgMessage *message)
{
  gint64 since = g_get_monotonic_time ();

  vg_bubble_unbind (self);
  vg_frames_note_bind (message);
  self->message = g_object_ref (message);
  self->changed_id = g_signal_connect (message, "changed", G_CALLBACK (on_message_changed), self);
  if (message->kind == VG_CONTENT_DOCUMENT || message->kind == VG_CONTENT_AUDIO || sending_media (message) ||
      animated_emoji (message))
    self->file_id = g_signal_connect (vg_app ()->store, "file-changed", G_CALLBACK (on_file_changed), self);
  set_texts (self);
  self->geo.width = 0;
  fetch_pictures (self);
  if (self->preview_only && !self->file_id)
    self->file_id = g_signal_connect (vg_app ()->store, "file-changed", G_CALLBACK (on_file_changed), self);
  auto_download (self);
  load_emoji (self);
  /* the chat's files stay while it shows (Settings > Storage's runs leave them) */
  if (self->host->chat && self->host->chat->id && vg_storage_get_default ())
    {
      self->held_chat = self->host->chat->id;
      vg_storage_hold (vg_storage_get_default (), self->held_chat);
    }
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
  if (self->held_chat && vg_storage_get_default ())
    vg_storage_release (vg_storage_get_default (), self->held_chat);
  self->held_chat = 0;
  self->preview_only = FALSE;
  drop_emoji (self);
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
  if (has_picture (m) && sending_media (m) &&
      inside (x, y, g->media_x + g->media_w / 2 - 32, g->media_y + g->media_h / 2 - 32, 64, 64))
    return m->pending ? VG_AREA_CANCEL : VG_AREA_RETRY;
  if (has_picture (m) && inside (x, y, g->media_x, g->media_y, g->media_w, g->media_h))
    return VG_AREA_MEDIA;
  if (!has_picture (m) && sending_media (m) && inside (x, y, g->cx, g->body_y, ROUND, g->body_h))
    return m->pending ? VG_AREA_CANCEL : VG_AREA_RETRY;
  /* a round video message: the round, as a sticker is laid out */
  if (m->kind == VG_CONTENT_VIDEO_NOTE && inside (x, y, 0, 0, g->media_w, g->media_h))
    return VG_AREA_MEDIA;
  if (m->kind == VG_CONTENT_VOICE && inside (x, y, g->cx, g->body_y, ROUND, g->body_h))
    return VG_AREA_PLAY;
  if (m->kind == VG_CONTENT_VOICE && inside (x, y, g->cx + ROUND, g->body_y, g->cw - ROUND, g->body_h))
    {
      /* the waveform (drawn from ROUND + 10, as wide as WAVE_W at most): a tap there plays from there */
      double ww = MIN (WAVE_W, g->cw - ROUND - 10);

      self->seek = CLAMP ((x - g->cx - ROUND - 10) / MAX (ww, 1), 0, 1);
      return VG_AREA_SEEK;
    }
  /* an audio file plays in the app, as a voice note does */
  if (m->kind == VG_CONTENT_AUDIO && inside (x, y, g->cx, g->body_y, g->cw, g->body_h))
    return VG_AREA_PLAY;
  if (m->kind == VG_CONTENT_DOCUMENT && inside (x, y, g->cx, g->body_y, g->cw, g->body_h))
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

double
vg_bubble_get_seek (VgBubble *self)
{
  return self->seek;
}

static void on_pressed  (GtkGestureClick *gesture, int n, double x, double y, VgBubble *self);
static void on_released (GtkGestureClick *gesture, int n, double x, double y, VgBubble *self);

void
vg_bubble_get_look (VgBubble *self, VgBubbleLook *look)
{
  VgMessage *m = self->message;

  memset (look, 0, sizeof *look);
  if (!m)
    return;
  lay_out (self, gtk_widget_get_width (GTK_WIDGET (self)) > 0 ? gtk_widget_get_width (GTK_WIDGET (self))
                                                               : VG_BUBBLE_NATURAL_WIDTH);
  look->bubble = self->geo.bubble;
  look->emoji = animated_emoji (m) ? 0 : big_emoji (m);
  look->emoji_size = look->emoji ? emoji_size (look->emoji) : 0;
  look->animated = animated_emoji (m);
  look->sticker_side = look->animated ? self->geo.media_w : 0;
  look->playing = self->lottie && vg_tg_lottie_is_playing (self->lottie);
  look->loaded = self->lottie != NULL;
  look->plays = self->plays;
}

void
vg_bubble_tap (VgBubble *self)
{
  graphene_rect_t r;

  vg_bubble_get_rect (self, &r);
  on_pressed (NULL, 1, r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2, self);
  on_released (NULL, 1, r.origin.x + r.size.width / 2, r.origin.y + r.size.height / 2, self);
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
  /* an animated emoji plays again on a tap */
  if (area == VG_AREA_BUBBLE && self->lottie && animated_emoji (self->message))
    play_emoji (self);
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
vg_bubble_map (GtkWidget *widget)
{
  VgBubble *self = VG_BUBBLE (widget);

  GTK_WIDGET_CLASS (vg_bubble_parent_class)->map (widget);
  if (self->play_on_map && self->lottie)
    play_emoji (self);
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
  widget_class->map = vg_bubble_map;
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
