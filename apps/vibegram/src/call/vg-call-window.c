/* The call screen (vg-call-window.h), as Telegram Android's: every size and place below is the design spec's
 * A5 §C (VoIPFragment.java and ui/Components/voip/), in dp with the top at 0 (VibeOS's windows start under the
 * status bar). Telegram's own pictures (its Lottie icons, its minimise arrow) wait for VibeOS's open-source licence
 * (the spec's D12); until then the glyphs are Font Awesome's, as VibeGram's others are. */
#include "vg-call-window.h"
#include "vg-call-background.h"
#include "vg-call-button.h"

#include <gdk/wayland/gdkwayland.h>
#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define BOTTOM_INSET   32       /* VibeOS's gesture zone at the bottom: Android's navigation bar inset there */
#define EMOJI_TOP      17
#define EMOJI_GAP      6
#define EMOJI_GROWN    1.72     /* the emojis in the open panel */
#define EMOJI_DROP     140
#define PANEL_TOP      118
#define PANEL_WIDTH    304
#define HIDE_TOP       16
#define WAVES          204
#define WAVES_TOP      93
#define PHOTO          135
#define STATUS_TOP     135
#define STATUS_AVATAR  147      /* the status block's shift while the picture shows */
#define STATUS_VIDEO   (-60)    /* ... in a video call, with no picture */
#define STATUS_PANEL   24       /* ... further while the emojis' panel is open */
#define STATUS_ENDED   (-24)    /* ... on "Call ended" (no video) */
#define CORNER         56       /* Back, and the speaker in a video call */
#define ROUTE_TOP      56
#define ANSWER_HEIGHT  186      /* Accept's and Decline's view, at the bottom */
#define ANSWER_MARGIN  27
#define ANSWER_X       46
#define ANSWER_Y       40
#define ANSWER_BOX     60
#define ANSWER_SCALE   1.15
#define ANSWER_VIDEO   60       /* raised so for a video call, its three buttons under it */
#define ROW_HEIGHT     80
#define PILLS_RAISE    (16 + 80)
#define SELF_SCALE     0.23     /* our camera's floating picture, of the screen's width and height */
#define SELF_SIDE      16
#define SELF_BOTTOM    100
#define ACCEPT_COLOUR  0x40C749
#define DECLINE_COLOUR 0xF01D2C

struct _VgCallWindow {
  GtkWindow      parent;

  VgCallManager *m;
  char          *name, *first_name;
  gboolean       hung_up_here;
  gboolean       answer_video;    /* a video call that comes: answered with the camera on */
  gboolean       emoji_open;
  gboolean       video_mode;      /* a picture on either side: the gradient hidden */
  guint          tick;

  GtkWidget *overlay, *background, *remote_pic, *local_frame, *local_pic, *shadow_top, *shadow_bottom;
  GtkWidget *waves, *avatar, *status_box, *name_label, *status_label, *reconnect_label;
  GtkWidget *emoji_button, *emoji[4], *emoji_box, *emoji_panel, *hide_emoji;
  GtkWidget *back, *route;
  GtkWidget *pills, *pill_my_mute, *pill_muted, *pill_camera, *pill_battery, *pill_hold;
  GtkWidget *accept, *decline;
  GtkWidget *row, *speaker, *flip, *video, *mute, *end;
};

G_DEFINE_FINAL_TYPE (VgCallWindow, vg_call_window, GTK_TYPE_WINDOW)

static GdkRGBA
rgb (guint32 c)
{
  return (GdkRGBA) { ((c >> 16) & 0xff) / 255.0, ((c >> 8) & 0xff) / 255.0, (c & 0xff) / 255.0, 1 };
}

/* ---- the state on screen ---- */

/* Telegram's timer (formatLongDuration) */
static char *
duration_text (int seconds)
{
  if (seconds >= 3600)
    return g_strdup_printf ("%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return g_strdup_printf ("%02d:%02d", seconds / 60, seconds % 60);
}

static char *
status_text (VgCallWindow *self)
{
  VgCallManager *m = self->m;
  gboolean outgoing = vg_call_manager_outgoing (m);
  int duration = vg_call_manager_duration (m);

  switch (vg_call_manager_phase (m))
    {
    case VG_CALL_REQUESTING:
      /* TRANSLATORS: tg:VoipRequesting */
      return g_strdup (_("Requesting…"));
    case VG_CALL_WAITING:
      /* TRANSLATORS: tg:VoipRinging and tg:VoipWaiting */
      return g_strdup (vg_call_manager_received (m) ? _("Ringing…") : _("Waiting…"));
    case VG_CALL_RINGING:
      /* TRANSLATORS: tg:VoipInVideoCallBranding and tg:VoipInCallBranding: the network's service, by its name */
      return g_strdup (vg_call_manager_is_video (m) ? _("Telegram Video Call") : _("Telegram Call"));
    case VG_CALL_EXCHANGING:
      /* TRANSLATORS: tg:VoipExchangingKeys */
      return g_strdup (_("Exchanging encryption keys…"));
    case VG_CALL_ACTIVE:
      if (vg_call_manager_net (m) == VG_CALL_NET_CONNECTED ||
          (vg_call_manager_net (m) == VG_CALL_NET_RECONNECTING && duration > 0))
        return duration_text (duration);
      /* TRANSLATORS: tg:VoipConnecting */
      return g_strdup (_("Connecting…"));
    case VG_CALL_ENDED:
      switch (vg_call_manager_end (m))
        {
        case VG_CALL_END_MISSED:
          /* TRANSLATORS: "Missed Call" is tg:CallMessageIncomingMissed */
          return g_strdup (outgoing ? _("No answer") : _("Missed Call"));
        case VG_CALL_END_DECLINED:
          return g_strdup (_("Call declined"));
        case VG_CALL_END_BUSY:
          /* TRANSLATORS: tg:VoipBusy */
          return g_strdup (_("Line busy"));
        case VG_CALL_END_FAILED:
          /* TRANSLATORS: tg:VoipFailed */
          return duration > 0 ? duration_text (duration) : g_strdup (_("Failed to connect"));
        case VG_CALL_END_ERROR:
          return g_strdup (vg_call_manager_error (m) ? vg_call_manager_error (m) : _("The call could not be made."));
        default:
          return duration > 0 ? duration_text (duration) : g_strdup ("");
        }
    case VG_CALL_IDLE:
    default:
      return g_strdup ("");
    }
}

/* a text about the other side: with its first name, or without (a chat behind a PIN); both printf's formats */
static char *
about (VgCallWindow *self, const char *with_name, const char *without)
{
  return g_strdup_printf (self->first_name ? with_name : without, self->first_name);
}

static void
update_video (VgCallWindow *self)
{
  VgCallMedia *media = vg_call_manager_media (self->m);
  gboolean remote = media && vg_call_manager_remote_video (self->m) == VG_CALL_VIDEO_ACTIVE &&
                    vg_call_media_has_remote_video (media);
  gboolean local = media && vg_call_manager_video (self->m) && vg_call_media_has_local_video (media);
  gboolean video = (remote || local) && vg_call_manager_phase (self->m) != VG_CALL_RINGING;

  gtk_picture_set_paintable (GTK_PICTURE (self->remote_pic), remote ? vg_call_media_remote_paintable (media) : NULL);
  gtk_widget_set_visible (self->remote_pic, remote);
  gtk_picture_set_paintable (GTK_PICTURE (self->local_pic), local ? vg_call_media_local_paintable (media) : NULL);
  gtk_widget_set_visible (self->local_frame, local);
  gtk_widget_set_visible (self->background, !video);
  gtk_widget_set_visible (self->shadow_top, video);
  gtk_widget_set_visible (self->shadow_bottom, video);
  if (video != self->video_mode)
    {
      GtkWidget *switches[] = { self->speaker, self->flip, self->video, self->mute };

      self->video_mode = video;
      if (video)
        gtk_widget_add_css_class (GTK_WIDGET (self), "video");
      else
        gtk_widget_remove_css_class (GTK_WIDGET (self), "video");
      /* the circles over a video: white at 14 % (over the gradient Telegram's are a lighter copy of it: white at 20 %
       * here) */
      for (guint i = 0; i < G_N_ELEMENTS (switches); i++)
        vg_call_button_set_glass (VG_CALL_BUTTON (switches[i]), video ? 0.14 : 0.2);
    }
  gtk_widget_queue_allocate (self->overlay);
}

static void
update (VgCallWindow *self)
{
  VgCallManager *m = self->m;
  VgCallPhase phase = vg_call_manager_phase (m);
  g_autofree char *status = status_text (self);
  const char *const *emojis = vg_call_manager_emojis (m);
  gboolean ringing = phase == VG_CALL_RINGING, ended = phase == VG_CALL_ENDED, active = phase == VG_CALL_ACTIVE;
  gboolean incoming_video = ringing && vg_call_manager_is_video (m);
  gboolean reconnecting = active && vg_call_manager_net (m) == VG_CALL_NET_RECONNECTING &&
                          vg_call_manager_duration (m) > 0;
  gboolean camera = ringing ? self->answer_video : vg_call_manager_video (m);
  gboolean muted = vg_call_manager_muted (m);
  VgCallMedia *media = vg_call_manager_media (m);
  gboolean has_emojis = emojis && g_strv_length ((char **) emojis) == 4 && active;

  /* TRANSLATORS: tg:VoipCallEnded */
  gtk_label_set_text (GTK_LABEL (self->name_label), ended ? _("Call ended") : self->name);
  gtk_label_set_text (GTK_LABEL (self->status_label), status);
  gtk_widget_set_visible (self->reconnect_label, reconnecting);
  if (!ended)
    vg_call_background_set_state (VG_CALL_BACKGROUND (self->background),
                                  reconnecting ? VG_CALL_BACKGROUND_BAD
                                  : active && vg_call_manager_net (m) == VG_CALL_NET_CONNECTED
                                    ? VG_CALL_BACKGROUND_CONNECTED : VG_CALL_BACKGROUND_CALLING);

  /* Accept and Decline while it rings, with Accept's rings; for a video call the row under them, without End Call */
  gtk_widget_set_visible (self->accept, ringing);
  gtk_widget_set_visible (self->decline, ringing);
  vg_call_button_set_pulse (VG_CALL_BUTTON (self->accept), ringing);
  gtk_widget_set_visible (self->row, !ringing || incoming_video);
  gtk_widget_set_visible (self->end, !ringing);
  gtk_widget_set_sensitive (self->row, !ended);

  /* the key's four emojis, once the call is up */
  if (has_emojis)
    for (int i = 0; i < 4; i++)
      gtk_label_set_text (GTK_LABEL (self->emoji[i]), emojis[i]);
  gtk_widget_set_visible (self->emoji_button, has_emojis);
  if (!has_emojis)
    self->emoji_open = FALSE;
  gtk_widget_set_visible (self->emoji_panel, self->emoji_open);
  gtk_widget_set_visible (self->hide_emoji, self->emoji_open);
  if (self->emoji_open)
    gtk_widget_add_css_class (self->emoji_button, "open");
  else
    gtk_widget_remove_css_class (self->emoji_button, "open");
  gtk_box_set_spacing (GTK_BOX (self->emoji_box), (int) round (EMOJI_GAP * (self->emoji_open ? EMOJI_GROWN : 1)));
  update_video (self);

  /* slot one: Flip in a video call (the speaker then at the top right), else Speaker */
  gtk_widget_set_visible (self->flip, self->video_mode);
  gtk_widget_set_visible (self->speaker, !self->video_mode);
  gtk_widget_set_visible (self->route, self->video_mode && !ended);
  gtk_widget_set_sensitive (self->flip, camera && media && vg_call_media_can_flip (media));
  vg_call_button_set_checked (VG_CALL_BUTTON (self->flip), media && vg_call_media_front_camera (media));
  vg_call_button_set_checked (VG_CALL_BUTTON (self->speaker), vg_call_manager_speaker (m));
  gtk_button_set_icon_name (GTK_BUTTON (self->route), vg_call_manager_speaker (m) ? "vg-call-speaker-symbolic"
                                                                                   : "vg-call-earpiece-symbolic");
  /* Video is white with the camera off, Mute with the microphone off (Telegram's) */
  vg_call_button_set_checked (VG_CALL_BUTTON (self->video), !camera);
  vg_call_button_set_icon (VG_CALL_BUTTON (self->video), camera ? "vg-call-video-symbolic"
                                                                : "vg-call-video-off-symbolic");
  /* TRANSLATORS: tg:VoipStopVideo and tg:VoipStartVideo */
  vg_call_button_set_label (VG_CALL_BUTTON (self->video), camera ? _("Stop Video") : _("Start Video"));
  gtk_widget_set_sensitive (self->video, vg_call_media_can_send_video ());
  vg_call_button_set_checked (VG_CALL_BUTTON (self->mute), muted);
  vg_call_button_set_icon (VG_CALL_BUTTON (self->mute), muted ? "vg-call-mic-off-symbolic" : "vg-call-mic-symbolic");
  /* TRANSLATORS: tg:VoipUnmute and tg:VoipMute */
  vg_call_button_set_label (VG_CALL_BUTTON (self->mute), muted ? _("Unmute") : _("Mute"));
  /* its fill is its own: dimmed as the row's buttons are */
  gtk_widget_set_opacity (self->end, ended ? 0.5 : 1);

  /* the notes, over the buttons */
  gtk_widget_set_visible (self->pill_my_mute, active && muted);
  gtk_widget_set_visible (self->pill_muted, active && vg_call_manager_remote_muted (m));
  gtk_widget_set_visible (self->pill_camera, active && vg_call_manager_is_video (m) && vg_call_manager_video (m) &&
                                             vg_call_manager_remote_video (m) != VG_CALL_VIDEO_ACTIVE);
  gtk_widget_set_visible (self->pill_battery, active && vg_call_manager_remote_low_battery (m));
  gtk_widget_set_visible (self->pill_hold, active && vg_call_manager_held (m));

  /* the picture: not in a video call, nor under the open panel, nor once ended */
  gtk_widget_set_visible (self->waves, !self->video_mode && !self->emoji_open && !ended);
  gtk_widget_set_visible (self->status_box, !(self->video_mode && self->emoji_open));
}

static gboolean
on_tick (gpointer data)
{
  update (data);
  return G_SOURCE_CONTINUE;
}

static void
on_changed (VgCallManager *m, VgCallWindow *self)
{
  update (self);
}

/* ---- where each thing goes ---- */

static int
natural_height (GtkWidget *w, int width)
{
  int nat = 0;

  gtk_widget_measure (w, GTK_ORIENTATION_VERTICAL, width, NULL, &nat, NULL, NULL);
  return nat;
}

static int
natural_width (GtkWidget *w)
{
  int nat = 0;

  gtk_widget_measure (w, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &nat, NULL, NULL);
  return nat;
}

/* Accept's (or Decline's) place: its view's 60 dp box, 46 dp in from its side, the view scaled 1.15 about its centre;
 * raised 60 dp for a video call */
static void
answer_position (VgCallWindow *self, GtkWidget *button, gboolean left, int width, int height, GdkRectangle *rect)
{
  double view_w = width - 2 * ANSWER_MARGIN, top = height - BOTTOM_INSET - ANSWER_HEIGHT;
  double bx = left ? ANSWER_X + ANSWER_BOX / 2.0 : view_w - ANSWER_X - ANSWER_BOX / 2.0;
  double by = ANSWER_Y + ANSWER_BOX / 2.0;
  double cx = ANSWER_MARGIN + view_w / 2 + (bx - view_w / 2) * ANSWER_SCALE;
  double cy = top + ANSWER_HEIGHT / 2.0 + (by - ANSWER_HEIGHT / 2.0) * ANSWER_SCALE;
  double ox, oy;

  if (vg_call_manager_is_video (self->m))
    cy -= ANSWER_VIDEO;
  rect->width = natural_width (button);
  rect->height = natural_height (button, rect->width);
  vg_call_button_get_center (VG_CALL_BUTTON (button), &ox, &oy);
  rect->x = (int) round (cx - rect->width / 2.0);
  rect->y = (int) round (cy - oy);
}

static gboolean
on_child_position (GtkOverlay *overlay, GtkWidget *child, GdkRectangle *rect, VgCallWindow *self)
{
  int width = gtk_widget_get_width (GTK_WIDGET (overlay)), height = gtk_widget_get_height (GTK_WIDGET (overlay));
  gboolean ended = vg_call_manager_phase (self->m) == VG_CALL_ENDED;

  if (child == self->local_frame)
    {
      /* the whole screen while only we send a picture; else small, at the bottom right, over the notes */
      if (!gtk_widget_get_visible (self->remote_pic))
        *rect = (GdkRectangle) { 0, 0, width, height };
      else
        {
          int pills = natural_height (self->pills, width - 32);

          rect->width = (int) round (width * SELF_SCALE);
          rect->height = (int) round (height * SELF_SCALE);
          rect->x = width - SELF_SIDE - rect->width;
          rect->y = MAX (0, height - BOTTOM_INSET - SELF_BOTTOM - pills - rect->height);
        }
      return TRUE;
    }
  if (child == self->waves)
    {
      *rect = (GdkRectangle) { (width - WAVES) / 2, WAVES_TOP, WAVES, WAVES };
      return TRUE;
    }
  if (child == self->status_box)
    {
      int y = STATUS_TOP + (self->video_mode ? STATUS_VIDEO : STATUS_AVATAR);

      if (self->emoji_open)
        y += STATUS_PANEL;
      else if (ended && !self->video_mode)
        y += STATUS_ENDED;
      *rect = (GdkRectangle) { 0, y, width, natural_height (child, width) };
      return TRUE;
    }
  if (child == self->emoji_button || child == self->hide_emoji)
    {
      rect->width = natural_width (child);
      rect->height = natural_height (child, rect->width);
      rect->x = (width - rect->width) / 2;
      rect->y = child == self->hide_emoji ? HIDE_TOP : self->emoji_open ? EMOJI_TOP + EMOJI_DROP : EMOJI_TOP;
      return TRUE;
    }
  if (child == self->emoji_panel)
    {
      rect->width = MIN (PANEL_WIDTH, width - 32);
      rect->height = natural_height (child, rect->width);
      rect->x = (width - rect->width) / 2;
      rect->y = PANEL_TOP;
      return TRUE;
    }
  if (child == self->back || child == self->route)
    {
      *rect = child == self->back ? (GdkRectangle) { 0, 0, CORNER, CORNER }
                                  : (GdkRectangle) { width - CORNER, ROUTE_TOP, CORNER, CORNER };
      return TRUE;
    }
  if (child == self->pills)
    {
      rect->width = width - 32;
      rect->height = natural_height (child, rect->width);
      rect->x = 16;
      rect->y = height - BOTTOM_INSET - PILLS_RAISE - rect->height;
      return TRUE;
    }
  if (child == self->accept || child == self->decline)
    {
      answer_position (self, child, child == self->accept, width, height, rect);
      return TRUE;
    }
  if (child == self->row)
    {
      *rect = (GdkRectangle) { 0, height - BOTTOM_INSET - ROW_HEIGHT, width, ROW_HEIGHT };
      return TRUE;
    }
  return FALSE;
}

/* ---- the buttons ---- */

static void
set_emoji_open (VgCallWindow *self, gboolean open)
{
  if (self->emoji_open == open)
    return;
  self->emoji_open = open;
  update (self);
}

static void
on_hide_emoji (VgCallWindow *self)
{
  set_emoji_open (self, FALSE);
}

static void
on_back (VgCallWindow *self)
{
  if (self->emoji_open)
    set_emoji_open (self, FALSE);
  else
    gtk_window_close (GTK_WINDOW (self));
}

static gboolean
on_escape (GtkWidget *widget, GVariant *args, gpointer data)
{
  on_back (VG_CALL_WINDOW (widget));
  return TRUE;
}

static void
on_end (VgCallWindow *self)
{
  self->hung_up_here = TRUE;
  vg_call_manager_hang_up (self->m);
}

static void
on_answer (VgCallWindow *self)
{
  g_autoptr (GError) error = NULL;

  if (!vg_call_manager_accept (self->m, vg_call_manager_is_video (self->m) && self->answer_video, &error))
    g_message ("[call] not answered: %s", error->message);
}

static void
on_speaker (VgCallWindow *self)
{
  vg_call_manager_set_speaker (self->m, !vg_call_manager_speaker (self->m));
}

static void
on_mute (VgCallWindow *self)
{
  vg_call_manager_set_muted (self->m, !vg_call_manager_muted (self->m));
}

static void
on_video (VgCallWindow *self)
{
  gboolean on;

  if (vg_call_manager_phase (self->m) == VG_CALL_RINGING)
    {
      /* before answering: whether it is answered with the camera on */
      self->answer_video = !self->answer_video;
      update (self);
      return;
    }
  on = !vg_call_manager_video (self->m);
  /* the camera on at the ear: the loudspeaker, as the official apps switch it */
  if (vg_call_manager_set_video (self->m, on) && on && !vg_call_manager_speaker (self->m))
    vg_call_manager_set_speaker (self->m, TRUE);
}

static void
on_flip (VgCallWindow *self)
{
  vg_call_manager_flip (self->m);
  update (self);
}

static void
on_emoji (VgCallWindow *self)
{
  set_emoji_open (self, !self->emoji_open);
}

/* a tap on the screen itself closes the emojis' panel */
static void
on_tap (GtkGestureClick *gesture, int n_press, double x, double y, VgCallWindow *self)
{
  set_emoji_open (self, FALSE);
}

/* any touch sets the gradient moving again */
static gboolean
on_touch (GtkEventControllerLegacy *controller, GdkEvent *event, VgCallWindow *self)
{
  GdkEventType type = gdk_event_get_event_type (event);

  if (type == GDK_BUTTON_PRESS || type == GDK_TOUCH_BEGIN)
    vg_call_background_poke (VG_CALL_BACKGROUND (self->background));
  return GDK_EVENT_PROPAGATE;
}

static GtkWidget *
switch_button (VgCallWindow *self, const char *name, const char *icon_name, const char *label, GCallback clicked)
{
  GtkWidget *button = vg_call_button_new (icon_name, label);

  gtk_widget_set_name (button, name);
  gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (button, GTK_ALIGN_START);
  g_signal_connect_swapped (button, "clicked", clicked, self);
  return button;
}

static GtkWidget *
round_button (VgCallWindow *self, const char *name, const char *label, guint32 colour, double turn, GCallback clicked)
{
  GdkRGBA fill = rgb (colour);
  GtkWidget *button = vg_call_button_new_round ("vg-call-symbolic", label, &fill);

  gtk_widget_set_name (button, name);
  gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (button, GTK_ALIGN_START);
  vg_call_button_set_icon_turn (VG_CALL_BUTTON (button), turn);
  g_signal_connect_swapped (button, "clicked", clicked, self);
  return button;
}

/* a note over the buttons: Telegram's pill, an icon (or none) and a 14 sp line */
static GtkWidget *
pill (GtkWidget *box, const char *icon_name, const char *text)
{
  GtkWidget *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4), *label = gtk_label_new (text);

  gtk_widget_add_css_class (pill, "vg-call-pill");
  if (icon_name)
    {
      GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);

      gtk_image_set_pixel_size (GTK_IMAGE (icon), 16);
      gtk_widget_set_size_request (icon, 24, 24);
      gtk_box_append (GTK_BOX (pill), icon);
    }
  else
    gtk_widget_add_css_class (pill, "text-only");
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (pill), label);
  gtk_widget_set_halign (pill, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (pill, FALSE);
  gtk_box_append (GTK_BOX (box), pill);
  return pill;
}

/* the initials of `name` in a round box: the picture of someone whose chat is not known */
static GtkWidget *
initials_new (const char *name)
{
  g_auto (GStrv) words = g_strsplit (name ? name : "", " ", 3);
  GString *text = g_string_new (NULL);
  GtkWidget *label;

  for (int i = 0; words[i] && text->len < 8 && i < 2; i++)
    if (*words[i])
      g_string_append_unichar (text, g_unichar_toupper (g_utf8_get_char (words[i])));
  label = gtk_label_new (text->str);
  g_string_free (text, TRUE);
  gtk_widget_add_css_class (label, "vg-call-initials");
  return label;
}

/* the two faint rings round the picture, at rest (Telegram's move with the other side's voice) */
static void
draw_waves (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  cairo_set_source_rgba (cr, 1, 1, 1, 20 / 255.0);
  for (int i = 0; i < 2; i++)
    {
      cairo_arc (cr, width / 2.0, height / 2.0, (i ? 95.5 : 107.5) * 0.8, 0, 2 * G_PI);
      cairo_fill (cr);
    }
}

/* the window's app id: vibeos.VibeGram.Call, the desktop file that may show over the lock screen. GTK gives a
 * window its app's (or its program's) id as the window maps, so it is set again then */
static void
on_realize (GtkWidget *widget, gpointer data)
{
  GdkSurface *surface = gtk_native_get_surface (GTK_NATIVE (widget));

  if (GDK_IS_WAYLAND_TOPLEVEL (surface))
    gdk_wayland_toplevel_set_application_id (GDK_TOPLEVEL (surface), VG_CALL_APP_ID);
}

static GtkWidget *
add (VgCallWindow *self, GtkWidget *widget, gboolean visible, gboolean targets)
{
  gtk_widget_set_visible (widget, visible);
  gtk_widget_set_can_target (widget, targets);
  gtk_overlay_add_overlay (GTK_OVERLAY (self->overlay), widget);
  return widget;
}

static GtkWidget *
label_new (const char *text, const char *css_class, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_widget_add_css_class (label, css_class);
  gtk_label_set_wrap (GTK_LABEL (label), wrap);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  return label;
}

static GtkWidget *
shade_new (const char *css_class, GtkAlign valign)
{
  GtkWidget *shade = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (shade, css_class);
  gtk_widget_set_valign (shade, valign);
  gtk_widget_set_size_request (shade, -1, 160);
  return shade;
}

GtkWidget *
vg_call_window_new (VgCallManager *manager, const char *name, const char *first_name, GtkWidget *avatar)
{
  VgCallWindow *self = g_object_new (VG_TYPE_CALL_WINDOW, NULL);
  GtkWidget *stage = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *rings;
  GtkEventController *touch = gtk_event_controller_legacy_new ();
  GtkGesture *tap = gtk_gesture_click_new ();
  g_autofree char *note = NULL, *muted = NULL, *camera = NULL, *battery = NULL;

  self->m = g_object_ref (manager);
  self->name = g_strdup (name);
  self->first_name = g_strdup (first_name);
  self->overlay = gtk_overlay_new ();
  gtk_window_set_title (GTK_WINDOW (self), _("VibeGram call"));
  gtk_window_set_default_size (GTK_WINDOW (self), 360, 760);
  gtk_widget_add_css_class (GTK_WIDGET (self), "vg-call");
  g_signal_connect_after (self, "realize", G_CALLBACK (on_realize), NULL);
  g_signal_connect_after (self, "map", G_CALLBACK (on_realize), NULL);
  gtk_widget_add_css_class (stage, "vg-call-stage");
  gtk_overlay_set_child (GTK_OVERLAY (self->overlay), stage);
  g_signal_connect (self->overlay, "get-child-position", G_CALLBACK (on_child_position), self);

  /* the gradient; the far end's picture, whole, over a dark grey; our camera's; the shades over a video */
  self->background = add (self, vg_call_background_new (), TRUE, FALSE);
  vg_call_background_set_reveal_center (VG_CALL_BACKGROUND (self->background), 180, WAVES_TOP + WAVES / 2.0);
  self->remote_pic = gtk_picture_new ();
  gtk_picture_set_content_fit (GTK_PICTURE (self->remote_pic), GTK_CONTENT_FIT_CONTAIN);
  add (self, self->remote_pic, FALSE, FALSE);
  self->local_pic = gtk_picture_new ();
  gtk_picture_set_content_fit (GTK_PICTURE (self->local_pic), GTK_CONTENT_FIT_COVER);
  gtk_picture_set_can_shrink (GTK_PICTURE (self->local_pic), TRUE);
  self->local_frame = gtk_frame_new (NULL);
  gtk_frame_set_child (GTK_FRAME (self->local_frame), self->local_pic);
  gtk_widget_add_css_class (self->local_frame, "vg-call-local");
  gtk_widget_set_overflow (self->local_frame, GTK_OVERFLOW_HIDDEN);
  add (self, self->local_frame, FALSE, FALSE);
  self->shadow_top = add (self, shade_new ("vg-call-shadow-top", GTK_ALIGN_START), FALSE, FALSE);
  self->shadow_bottom = add (self, shade_new ("vg-call-shadow-bottom", GTK_ALIGN_END), FALSE, FALSE);

  /* the picture, 135 dp round, in its 204 dp rings */
  self->waves = gtk_overlay_new ();
  rings = gtk_drawing_area_new ();
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (rings), draw_waves, NULL, NULL);
  gtk_overlay_set_child (GTK_OVERLAY (self->waves), rings);
  self->avatar = avatar ? avatar : initials_new (name);
  gtk_widget_set_size_request (self->avatar, PHOTO, PHOTO);
  gtk_widget_set_halign (self->avatar, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (self->avatar, GTK_ALIGN_CENTER);
  gtk_widget_set_overflow (self->avatar, GTK_OVERFLOW_HIDDEN);
  gtk_widget_add_css_class (self->avatar, "vg-call-avatar");
  gtk_overlay_add_overlay (GTK_OVERLAY (self->waves), self->avatar);
  add (self, self->waves, TRUE, FALSE);

  /* the name (28 sp, two lines at most) and the state (15 sp), and "Reconnecting" under the timer */
  self->status_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->name_label = label_new (name, "vg-call-name", TRUE);
  gtk_label_set_lines (GTK_LABEL (self->name_label), 2);
  gtk_label_set_ellipsize (GTK_LABEL (self->name_label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (self->status_box), self->name_label);
  self->status_label = label_new (NULL, "vg-call-status", TRUE);
  gtk_box_append (GTK_BOX (self->status_box), self->status_label);
  /* TRANSLATORS: tg:VoipReconnecting */
  self->reconnect_label = label_new (_("Reconnecting…"), "vg-call-status", FALSE);
  gtk_widget_set_visible (self->reconnect_label, FALSE);
  gtk_box_append (GTK_BOX (self->status_box), self->reconnect_label);
  add (self, self->status_box, TRUE, FALSE);

  /* the key: its panel (the emojis grow into its top), the emojis, and Hide Emoji */
  self->emoji_panel = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (self->emoji_panel, "vg-call-panel");
  /* TRANSLATORS: tg:VoipCallEncryptionEndToEnd */
  gtk_box_append (GTK_BOX (self->emoji_panel), label_new (_("This call is end to end encrypted"),
                                                          "vg-call-panel-title", TRUE));
  /* TRANSLATORS: tg:CallEmojiKeyTooltip; %s is the other person's first name */
  note = about (self, _("If emoji on %s's screen are the same, this call is 100%% secure."),
                _("If emoji on the other person's screen are the same, this call is 100%% secure."));
  gtk_box_append (GTK_BOX (self->emoji_panel), label_new (note, "vg-call-panel-text", TRUE));
  add (self, self->emoji_panel, FALSE, TRUE);
  self->emoji_button = gtk_button_new ();
  gtk_widget_set_name (self->emoji_button, "emoji");
  gtk_widget_add_css_class (self->emoji_button, "vg-call-emoji");
  /* TRANSLATORS: tg:VoipHintEncryptionKey */
  gtk_widget_set_tooltip_text (self->emoji_button, _("Encryption key of this call"));
  self->emoji_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, EMOJI_GAP);
  for (int i = 0; i < 4; i++)
    {
      self->emoji[i] = gtk_label_new (NULL);
      gtk_widget_add_css_class (self->emoji[i], "vg-call-emoji-glyph");
      gtk_box_append (GTK_BOX (self->emoji_box), self->emoji[i]);
    }
  gtk_button_set_child (GTK_BUTTON (self->emoji_button), self->emoji_box);
  g_signal_connect_swapped (self->emoji_button, "clicked", G_CALLBACK (on_emoji), self);
  add (self, self->emoji_button, FALSE, TRUE);
  /* TRANSLATORS: tg:VoipHideEmoji */
  self->hide_emoji = gtk_button_new_with_label (_("Hide Emoji"));
  gtk_widget_set_name (self->hide_emoji, "hide-emoji");
  gtk_widget_add_css_class (self->hide_emoji, "vg-call-hide-emoji");
  g_signal_connect_swapped (self->hide_emoji, "clicked", G_CALLBACK (on_hide_emoji), self);
  add (self, self->hide_emoji, FALSE, TRUE);

  /* Back, at the top left (the shell's back gesture presses it); the speaker at the top right in a video call */
  self->back = gtk_button_new_from_icon_name ("vg-call-minimize-symbolic");
  gtk_widget_set_name (self->back, "back");
  gtk_widget_add_css_class (self->back, "vg-call-corner");
  /* TRANSLATORS: tg:Back */
  gtk_widget_set_tooltip_text (self->back, _("Back"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  g_signal_connect_swapped (self->back, "clicked", G_CALLBACK (on_back), self);
  add (self, self->back, TRUE, TRUE);
  self->route = gtk_button_new_from_icon_name ("vg-call-speaker-symbolic");
  gtk_widget_set_name (self->route, "route");
  gtk_widget_add_css_class (self->route, "vg-call-corner");
  gtk_widget_add_css_class (self->route, "route");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->route), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Speaker"), -1);
  g_signal_connect_swapped (self->route, "clicked", G_CALLBACK (on_speaker), self);
  add (self, self->route, FALSE, TRUE);

  /* the notes, stacked up from over the buttons */
  self->pills = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  /* TRANSLATORS: tg:VoipUserMicrophoneIsOff; %s is the other person's first name */
  muted = about (self, _("%s's microphone is off"), _("Their microphone is off"));
  /* TRANSLATORS: tg:VoipUserCameraIsOff; %s is the other person's first name */
  camera = about (self, _("%s's camera is off"), _("Their camera is off"));
  /* TRANSLATORS: %s is the other person's first name */
  battery = about (self, _("%s's battery is low"), _("Their battery is low"));
  self->pill_hold = pill (self->pills, NULL, _("On hold during a phone call"));
  self->pill_battery = pill (self->pills, NULL, battery);
  self->pill_camera = pill (self->pills, "vg-call-video-off-symbolic", camera);
  self->pill_muted = pill (self->pills, "vg-call-mic-off-symbolic", muted);
  /* TRANSLATORS: tg:VoipMyMicrophoneState */
  self->pill_my_mute = pill (self->pills, "vg-call-mic-off-symbolic", _("Your microphone is turned off"));
  add (self, self->pills, TRUE, FALSE);

  /* TRANSLATORS: tg:AcceptCall; Accept is at the left, Decline at the right */
  self->accept = round_button (self, "accept", _("Accept"), ACCEPT_COLOUR, 0, G_CALLBACK (on_answer));
  vg_call_button_set_icon_size (VG_CALL_BUTTON (self->accept), 26);
  /* TRANSLATORS: tg:DeclineCall */
  self->decline = round_button (self, "decline", _("Decline"), DECLINE_COLOUR, 135, G_CALLBACK (on_end));
  vg_call_button_set_answer_style (VG_CALL_BUTTON (self->accept));
  vg_call_button_set_answer_style (VG_CALL_BUTTON (self->decline));
  add (self, self->accept, FALSE, TRUE);
  add (self, self->decline, FALSE, TRUE);

  /* the row: Speaker or Flip, Video, Mute, End Call, a quarter of the width each */
  self->row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous (GTK_BOX (self->row), TRUE);
  /* TRANSLATORS: tg:VoipSpeaker */
  self->speaker = switch_button (self, "speaker", "vg-call-speaker-symbolic", _("Speaker"), G_CALLBACK (on_speaker));
  /* TRANSLATORS: tg:VoipFlip */
  self->flip = switch_button (self, "flip", "vg-call-flip-symbolic", _("Flip"), G_CALLBACK (on_flip));
  self->video = switch_button (self, "video", "vg-call-video-symbolic", _("Stop Video"), G_CALLBACK (on_video));
  self->mute = switch_button (self, "mute", "vg-call-mic-symbolic", _("Mute"), G_CALLBACK (on_mute));
  /* TRANSLATORS: tg:VoipEndCall2 */
  self->end = round_button (self, "end", _("End Call"), DECLINE_COLOUR, 135, G_CALLBACK (on_end));
  gtk_widget_set_visible (self->flip, FALSE);
  gtk_box_append (GTK_BOX (self->row), self->speaker);
  gtk_box_append (GTK_BOX (self->row), self->flip);
  gtk_box_append (GTK_BOX (self->row), self->video);
  gtk_box_append (GTK_BOX (self->row), self->mute);
  gtk_box_append (GTK_BOX (self->row), self->end);
  add (self, self->row, TRUE, TRUE);

  /* a tap on the screen closes the panel; a touch anywhere sets the gradient moving */
  gtk_event_controller_set_propagation_phase (touch, GTK_PHASE_CAPTURE);
  g_signal_connect (touch, "event", G_CALLBACK (on_touch), self);
  gtk_widget_add_controller (self->overlay, touch);
  g_signal_connect (tap, "released", G_CALLBACK (on_tap), self);
  gtk_widget_add_controller (stage, GTK_EVENT_CONTROLLER (tap));

  gtk_window_set_child (GTK_WINDOW (self), self->overlay);
  g_signal_connect (manager, "changed", G_CALLBACK (on_changed), self);
  g_signal_connect (manager, "video-changed", G_CALLBACK (on_changed), self);
  self->tick = g_timeout_add_seconds (1, on_tick, self);
  update (self);
  return GTK_WIDGET (self);
}

gboolean
vg_call_window_hung_up_here (VgCallWindow *self)
{
  g_return_val_if_fail (VG_IS_CALL_WINDOW (self), FALSE);
  return self->hung_up_here;
}

/* ---- the window ---- */

static void
vg_call_window_dispose (GObject *object)
{
  VgCallWindow *self = VG_CALL_WINDOW (object);

  g_clear_handle_id (&self->tick, g_source_remove);
  if (self->m)
    g_signal_handlers_disconnect_by_data (self->m, self);
  g_clear_object (&self->m);
  G_OBJECT_CLASS (vg_call_window_parent_class)->dispose (object);
}

static void
vg_call_window_finalize (GObject *object)
{
  VgCallWindow *self = VG_CALL_WINDOW (object);

  g_free (self->name);
  g_free (self->first_name);
  G_OBJECT_CLASS (vg_call_window_parent_class)->finalize (object);
}

static void
vg_call_window_class_init (VgCallWindowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_call_window_dispose;
  G_OBJECT_CLASS (klass)->finalize = vg_call_window_finalize;
  /* Escape is Back */
  gtk_widget_class_add_binding (widget_class, GDK_KEY_Escape, 0, on_escape, NULL);
}

static void
vg_call_window_init (VgCallWindow *self)
{
  self->answer_video = TRUE;
}
