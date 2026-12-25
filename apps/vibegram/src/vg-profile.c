/* vg-profile: the Profile tab, the account's own profile as Telegram Android 13.4.6 lays it out (ProfileActivity with
 * my_profile, its ProfileActionsView in MODE_MY_PROFILE):
 *
 *   the header over the list, in windowBackgroundGray: the picture (96 dp, centred, 35 dp down), the name (17.5 sp
 *   Medium at 1.12, profile_title) and "online" (13.5 sp, actionBarDefaultSubtitle) centred under it;
 *   the action row at the header's foot (74 dp): Set Photo, Edit Info and Settings, cards of radius 16 sharing the width
 *   (14 dp at the sides, 7 between, 8 dp from the top, 12 from the foot) in the header's button colour (white by day),
 *   each its 24 dp icon over its 11 sp Medium label;
 *   the rows in a card 6 dp under the header: the number (Mobile), the bio (Bio), the username (Username), a tap on one
 *   opening its menu (editRow: Copy, and Edit bio for the bio);
 *   the bar with no title of its own (the name is the header's) and, once there is a username, ⋮ with Copy link to
 *   profile.
 *
 * As the list scrolls, the header gives up its extra height (226 dp to none): the picture shrinks toward the top as the
 * name and the status move up into the bar, always centred (needLayout); the action row stays at the header's foot until
 * only it is left, then folds (its cards shrink and fade with the room left). Folded, the header is the bar, in its
 * colour, the list going under it. A list let go in between settles (settleHeader): the whole header, the action row
 * alone, or none. Below its rows, the list is padded (the bottom padding row) so that the header can always fold,
 * unless that would take more than the header's height. That frame (vg-profile.h) is the chat info pages' too
 * (vg-chat-info.c), with their own buttons in the action row.
 *
 * Left out, as the hidden features are (SPEC §1.1): the stories and the Posts tab (the only shared media of one's own
 * profile), the gifts, the rating, the music and the profile colours; the photo gallery a pull opens; Change Username
 * and Change Number, which have no page in VibeGram. */
#include "vg-pages.h"
#include "vg-profile.h"

#include "vg-avatar.h"
#include "vg-draw.h"
#include "vg-format.h"
#include "vg-td.h"
#include "vg-tg-action-bar.h"
#include "vg-tg-cells.h"
#include "vg-tg-icon.h"
#include "vg-tg-item-options.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

#define BAR_H        VG_TG_ACTION_BAR_HEIGHT
#define HEADER_ONLY  152      /* getHeaderOnlyExtraHeight, with the action row */
#define ACTIONS_H    74       /* getActionsExtraHeight */
#define EXTRA        (HEADER_ONLY + ACTIONS_H)
#define EMPTY_ROW    6        /* VIEW_TYPE_EMPTY over the first card */
#define AVATAR_BASE  100      /* avatarContainer, scaled */
#define SETTLE_AFTER 120      /* ms without a move, no finger down: at rest */

/* ProfileActionsView */
#define ACT_XPAD     14
#define ACT_YPAD     12
#define ACT_TOP      8
#define ACT_TARGET   (ACTIONS_H - ACT_YPAD - ACT_TOP)
#define ACT_RADIUS   16
#define ACT_ICON     24
#define MAX_ACTIONS  5        /* MODE_CHANNEL's most: Voice Chat, Mute, Discuss, Share, Leave */

enum { ACT_SET_PHOTO, ACT_EDIT_INFO, ACT_SETTINGS };

enum { ROW_PHONE, ROW_BIO, ROW_USERNAME, N_ROWS };

typedef struct _Frame Frame;
typedef struct _Profile Profile;

/* ---- an action button (ProfileActionsView.drawAction): its card, its icon over its label, folded by `fraction` ---- */

#define VG_TYPE_PROFILE_ACTION (vg_profile_action_get_type ())
G_DECLARE_FINAL_TYPE (VgProfileAction, vg_profile_action, VG, PROFILE_ACTION, GtkWidget)

struct _VgProfileAction {
  GtkWidget   parent;
  const char *outline, *filled;
  char       *label;
  double      fraction;         /* the room left of the row's 54 dp, 0 to 1 */
};

G_DEFINE_FINAL_TYPE (VgProfileAction, vg_profile_action, GTK_TYPE_WIDGET)

/* the header's button colour where the profile has none of its own (TopView.setBackgroundColorId): white over a
 * light bar, a lighter bar's colour at 35 % over a dark one, the bar's colour adapted at 15 % otherwise */
static GdkRGBA
button_color (void)
{
  GdkRGBA bar = vg_tg_color (VG_TG_ACTION_BAR_DEFAULT), c;
  double light = 0.2126 * bar.red + 0.7152 * bar.green + 0.0722 * bar.blue;
  float h, s, v, r, g, b;
  float sat, val, alpha;

  if (light > 0.8)
    return (GdkRGBA) { 1, 1, 1, 1 };
  if (light < 0.2)
    sat = 0.02f, val = 0.25f, alpha = 0.35f;
  else
    sat = 0.5f, val = -0.28f, alpha = 0.15f;      /* PeerColorActivity.adaptProfileEmojiColor of a light one */
  gtk_rgb_to_hsv (bar.red, bar.green, bar.blue, &h, &s, &v);
  if (s > 0.1f && s < 0.9f)                       /* Theme.adaptHSV leaves a grey's saturation */
    s = CLAMP (s + sat, 0, 1);
  v = CLAMP (v + val, 0, 1);
  gtk_hsv_to_rgb (h, s, v, &r, &g, &b);
  c = (GdkRGBA) { r, g, b, bar.alpha * alpha };
  return c;
}

static gboolean
button_light (void)
{
  GdkRGBA c = button_color ();

  return 0.2126 * c.red + 0.7152 * c.green + 0.0722 * c.blue > 0.72 && c.alpha > 0.5;
}

/* a line centred in `box`, whichever way its text runs, ended with … when longer */
static void
centred (PangoLayout *layout, double box)
{
  pango_layout_set_width (layout, MAX (1, box) * PANGO_SCALE);
  pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (layout, TRUE);
}

static void
vg_profile_action_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgProfileAction *self = VG_PROFILE_ACTION (widget);
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget), tw, th;
  double fraction = self->fraction;
  double alpha1 = CLAMP ((fraction - 0.2) / 0.8, 0, 1), alpha2 = CLAMP ((fraction - 0.4) / 0.6, 0, 1);
  GdkRGBA card = button_color ();
  /* over a light button the outline icon and black text; over a dark one the filled icon and white */
  gboolean light = button_light ();
  GdkRGBA ink = light ? (GdkRGBA) { 0, 0, 0, 1 } : (GdkRGBA) { 1, 1, 1, 1 };
  g_autoptr (PangoLayout) label = NULL;
  double cx = w / 2.0, cy = h / 2.0, icon_top, text_y;

  if (alpha1 <= 0 || w <= 0 || h <= 0)
    return;
  card.alpha *= alpha1;
  vg_draw_rect (snapshot, 0, 0, w, h, ACT_RADIUS, &card);
  if (alpha2 <= 0)
    return;
  label = vg_draw_layout (widget, 11, 500);
  pango_layout_set_text (label, self->label, -1);
  centred (label, w - 2);
  vg_draw_size (label, &tw, &th);
  /* updateBounds: the icon a third of the room over the label down (in the row's coordinates: the card is 8 dp in);
   * the label's middle at the icon's foot and top less 4.66 (Text.draw's cy) */
  icon_top = MAX (0, (ACT_TARGET - th) / 3.0 + 1.33);
  text_y = 2 * icon_top + ACT_ICON - th / 2.0 - 4.66 - th / 2.0 - ACT_TOP;
  icon_top -= ACT_TOP;
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h));
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
  gtk_snapshot_scale (snapshot, fraction, fraction);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-cx, -cy));
  gtk_snapshot_push_opacity (snapshot, alpha2);
  vg_draw_text (snapshot, label, 1, text_y, &ink);
  vg_tg_icon_snapshot (snapshot, widget, light ? self->outline : self->filled, cx - ACT_ICON / 2.0, icon_top,
                       ACT_ICON, &ink);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_restore (snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
vg_profile_action_finalize (GObject *object)
{
  g_free (VG_PROFILE_ACTION (object)->label);
  G_OBJECT_CLASS (vg_profile_action_parent_class)->finalize (object);
}

static void
vg_profile_action_class_init (VgProfileActionClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_profile_action_finalize;
  GTK_WIDGET_CLASS (klass)->snapshot = vg_profile_action_snapshot;
}

static void
vg_profile_action_init (VgProfileAction *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  self->fraction = 1;
}

/* ---- the header (topView, avatarContainer, nameTextView, onlineTextView, actionsView) ---- */

#define VG_TYPE_PROFILE_HEADER (vg_profile_header_get_type ())
G_DECLARE_FINAL_TYPE (VgProfileHeader, vg_profile_header, VG, PROFILE_HEADER, GtkWidget)

struct _VgProfileHeader {
  GtkWidget  parent;
  Frame     *f;
  GtkWidget *avatar;
  GtkWidget *actions[MAX_ACTIONS];    /* VibeosPressables of VgProfileActions */
  int        n_actions;
  char      *name, *status;
  double     extra;                   /* extraHeight, EXTRA to 0 */
  int        last_height;
};

G_DEFINE_FINAL_TYPE (VgProfileHeader, vg_profile_header, GTK_TYPE_WIDGET)

/* ProfileActivity's frame: the list under the header and the bar, the header following it (vg-profile.h) */
struct _Frame {
  GtkWidget *page, *list, *column, *top, *pad, *bar;
  VgProfileHeader *header;
  VgTgAnim  *settle;
  guint      settle_id, pad_id;
  gboolean   touching;
  VgProfileClicked clicked;
  gpointer   clicked_data;
};

/* the account's own (my_profile) */
struct _Profile {
  Frame     *f;
  GtkWidget *page, *more, *section, *rows[N_ROWS];
  char      *bio;
};

/* calculateHeaderExtraDiff: 1 with the whole header, 0 with only the action row left */
static double
header_diff (VgProfileHeader *self)
{
  return CLAMP ((self->extra - ACTIONS_H) / HEADER_ONLY, 0, 1);
}

/* getHeaderFadeProgress: the name and the status taking the bar's colours as the action row goes */
static double
header_fade (VgProfileHeader *self)
{
  return CLAMP (1 - self->extra / ACTIONS_H, 0, 1);
}

static GdkRGBA
blend (GdkRGBA a, GdkRGBA b, double t)
{
  return (GdkRGBA) { a.red + (b.red - a.red) * t, a.green + (b.green - a.green) * t, a.blue + (b.blue - a.blue) * t,
                     a.alpha + (b.alpha - a.alpha) * t };
}

static void
vg_profile_header_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                           int *min_baseline, int *nat_baseline)
{
  *min = *nat = 0;      /* the page's size: it takes taps only where it is drawn (contains) */
}

static void
queue_pad (gpointer data)
{
  Frame *f = data;

  f->pad_id = 0;
  gtk_widget_queue_resize (f->pad);
}

/* the avatar's scale and where it goes, as needLayout puts it with the header between whole and the action row */
static void
avatar_place (VgProfileHeader *self, int width, double *x, double *y, double *scale)
{
  double diff = header_diff (self);

  *scale = (24 + (96 - 24) * diff) / 100.0;           /* the hidden size (ProfileGooeyView's 24 dp) to 96 */
  *y = -29 + (BAR_H - 21 + 29) * diff;                /* -29 to the bar's height less 21 */
  *x = width / 2.0 - AVATAR_BASE * *scale / 2.0;      /* fixAvatarImageInCenter */
}

static void
vg_profile_header_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgProfileHeader *self = VG_PROFILE_HEADER (widget);
  int n = MAX (1, self->n_actions);
  double x, y, scale, bottom = BAR_H + self->extra, room = MIN (ACTIONS_H, self->extra);
  double inner = MAX (0, room - ACT_YPAD - ACT_TOP), item = (width - ACT_XPAD / 2.0 * (n - 1) - ACT_XPAD * 2.0) / n;
  GskTransform *t;

  avatar_place (self, width, &x, &y, &scale);
  t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, ceil (y)));
  t = gsk_transform_scale (t, scale, scale);
  gtk_widget_allocate (self->avatar, AVATAR_BASE, AVATAR_BASE, -1, t);
  /* updateActionsPosition: the row's foot at the header's, as tall as there is room for */
  for (int i = 0; i < self->n_actions; i++)
    {
      VgProfileAction *view = VG_PROFILE_ACTION (vibeos_pressable_get_child (VIBEOS_PRESSABLE (self->actions[i])));
      /* from the left in either direction, as ProfileActionsView lays them out */
      double ax = ACT_XPAD + i * (item + ACT_XPAD / 2.0);

      view->fraction = CLAMP (inner / ACT_TARGET, 0, 1);
      gtk_widget_set_child_visible (self->actions[i], inner > 0);
      gtk_widget_allocate (self->actions[i], MAX (1, (int) floor (item)), MAX (1, (int) round (inner)), -1,
                           gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (ax, bottom - room + ACT_TOP)));
      gtk_widget_queue_draw (GTK_WIDGET (view));
    }
  /* the bottom padding row follows the page's height */
  if (height != self->last_height)
    {
      self->last_height = height;
      if (self->f->pad && !self->f->pad_id)
        self->f->pad_id = g_idle_add_once (queue_pad, self->f);
    }
}

static gboolean
vg_profile_header_contains (GtkWidget *widget, double x, double y)
{
  return y >= 0 && y < BAR_H + VG_PROFILE_HEADER (widget)->extra;
}

static void
vg_profile_header_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgProfileHeader *self = VG_PROFILE_HEADER (widget);
  int width = gtk_widget_get_width (widget), nw, nh, sw, sh;
  double diff = header_diff (self), fade = header_fade (self);
  double ax, ay, scale, end_name_y, avatar_bottom, name_y, online_y, name_scale = 1 + 0.12 * diff;
  double name_max, online_max, e = vg_tg_curve (VG_TG_EASE_IN, diff);
  GdkRGBA gray = vg_tg_color (VG_TG_WINDOW_BACKGROUND_GRAY);
  GdkRGBA name_color = blend (vg_tg_color (VG_TG_PROFILE_TITLE), vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT),
                              fade);
  GdkRGBA status_color = blend (vg_tg_color (VG_TG_ACTION_BAR_DEFAULT_SUBTITLE),
                                vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT), fade);
  g_autoptr (PangoLayout) name = vg_draw_layout (widget, 17.5, 500);
  g_autoptr (PangoLayout) status = vg_draw_layout (widget, 13.5, 400);

  /* topView (windowBackgroundGray): the header's colour down to its foot, the bar's own once the header is gone, the
   * list going under it */
  gtk_snapshot_append_color (snapshot, &gray, &GRAPHENE_RECT_INIT (0, 0, width, BAR_H + self->extra));
  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, width, BAR_H + self->extra));
  gtk_widget_snapshot_child (widget, self->avatar, snapshot);

  /* needLayoutText: the name between the bar's buttons (64 dp each side) folded, 18 dp in from the sides whole */
  avatar_place (self, width, &ax, &ay, &scale);
  name_max = (width - 128.0) + ((width - 36.0) / 1.12 - (width - 128.0)) * e;
  online_max = (width - 128.0) + ((width - 36.0) - (width - 128.0)) * e;
  pango_layout_set_text (name, self->name ? self->name : "", -1);
  centred (name, name_max);
  vg_draw_size (name, &nw, &nh);
  pango_layout_set_text (status, self->status ? self->status : "", -1);
  centred (status, online_max - 8);
  vg_draw_size (status, &sw, &sh);
  /* needLayout: under the picture, the name scaled from its top left, both centred */
  end_name_y = BAR_H / 2.0 * (1 + diff) - 21;
  avatar_bottom = floor (end_name_y) + (AVATAR_BASE * scale + 8) * diff;
  name_y = avatar_bottom + 1.3 + 7 * diff;
  online_y = avatar_bottom + 24 + 11 * diff;
  gtk_snapshot_save (snapshot);
  /* the view 6 dp above (its top margin), its 6 dp of padding scaled with it */
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (width / 2.0 - MAX (1, name_max) * name_scale / 2.0,
                                                          name_y - 6));
  gtk_snapshot_scale (snapshot, name_scale, name_scale);
  vg_draw_text (snapshot, name, 0, 6, &name_color);
  gtk_snapshot_restore (snapshot);
  vg_draw_text (snapshot, status, width / 2.0 - MAX (1, online_max - 8) / 2.0, online_y, &status_color);

  for (int i = 0; i < self->n_actions; i++)
    gtk_widget_snapshot_child (widget, self->actions[i], snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
vg_profile_header_dispose (GObject *object)
{
  VgProfileHeader *self = VG_PROFILE_HEADER (object);

  g_clear_pointer (&self->avatar, gtk_widget_unparent);
  for (int i = 0; i < self->n_actions; i++)
    g_clear_pointer (&self->actions[i], gtk_widget_unparent);
  self->n_actions = 0;
  G_OBJECT_CLASS (vg_profile_header_parent_class)->dispose (object);
}

static void
vg_profile_header_finalize (GObject *object)
{
  VgProfileHeader *self = VG_PROFILE_HEADER (object);

  g_free (self->name);
  g_free (self->status);
  G_OBJECT_CLASS (vg_profile_header_parent_class)->finalize (object);
}

static void
vg_profile_header_class_init (VgProfileHeaderClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_profile_header_dispose;
  G_OBJECT_CLASS (klass)->finalize = vg_profile_header_finalize;
  GTK_WIDGET_CLASS (klass)->measure = vg_profile_header_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = vg_profile_header_size_allocate;
  GTK_WIDGET_CLASS (klass)->snapshot = vg_profile_header_snapshot;
  GTK_WIDGET_CLASS (klass)->contains = vg_profile_header_contains;
}

static void
vg_profile_header_init (VgProfileHeader *self)
{
  self->extra = EXTRA;
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
}

static void
update_accessible (VgProfileHeader *self)
{
  g_autofree char *text = g_strdup_printf ("%s, %s", self->name ? self->name : "", self->status ? self->status : "");

  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

/* ---- the bottom padding row: what is left of the screen under the rows, unless more than the header ---- */

#define VG_TYPE_PROFILE_PAD (vg_profile_pad_get_type ())
G_DECLARE_FINAL_TYPE (VgProfilePad, vg_profile_pad, VG, PROFILE_PAD, GtkWidget)

struct _VgProfilePad {
  GtkWidget parent;
  Frame    *f;
};

G_DEFINE_FINAL_TYPE (VgProfilePad, vg_profile_pad, GTK_TYPE_WIDGET)

static void
vg_profile_pad_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                        int *min_baseline, int *nat_baseline)
{
  Frame *f = VG_PROFILE_PAD (widget)->f;
  int screen = f ? gtk_widget_get_height (f->page) : 0, rows = 0, pad;

  *min = *nat = 0;
  if (orientation != GTK_ORIENTATION_VERTICAL || screen <= 0)
    return;
  for (GtkWidget *child = gtk_widget_get_first_child (f->column); child; child = gtk_widget_get_next_sibling (child))
    {
      int h;

      if (child == f->top || child == widget || !gtk_widget_get_visible (child))
        continue;
      gtk_widget_measure (child, GTK_ORIENTATION_VERTICAL, for_size, NULL, &h, NULL, NULL);
      rows += h + gtk_widget_get_margin_top (child) + gtk_widget_get_margin_bottom (child);
    }
  pad = screen - BAR_H - rows;
  *min = *nat = pad > EXTRA || pad < 0 ? 0 : pad;
}

static void
vg_profile_pad_class_init (VgProfilePadClass *klass)
{
  GTK_WIDGET_CLASS (klass)->measure = vg_profile_pad_measure;
}

static void
vg_profile_pad_init (VgProfilePad *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

/* ---- the account's parts ---- */

static Profile *
profile_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-profile") : NULL;
}

static const VgUserData *
me (void)
{
  gint64 id = vg_store_get_my_id (vg_app ()->store);

  return id ? vg_store_get_user (vg_app ()->store, id) : NULL;
}

static void
update_rows (Profile *p)
{
  const VgUserData *user = me ();
  gboolean phone = user && user->phone && *user->phone, username = user && user->username && *user->username;
  gboolean bio = p->bio && *p->bio;

  if (phone)
    {
      g_autofree char *shown = vg_format_phone (user->phone);

      vg_tg_cell_set_title (p->rows[ROW_PHONE], shown);
    }
  /* updateRowsIds: the phone shown also with nothing else to show */
  gtk_widget_set_visible (p->rows[ROW_PHONE], phone || !(bio || username));
  if (!phone)
    vg_tg_cell_set_title (p->rows[ROW_PHONE], _("Unknown"));
  vg_tg_cell_set_title (p->rows[ROW_BIO], p->bio);
  gtk_widget_set_visible (p->rows[ROW_BIO], bio);
  if (username)
    {
      g_autofree char *shown = g_strdup_printf ("@%s", user->username);

      vg_tg_cell_set_title (p->rows[ROW_USERNAME], shown);
    }
  gtk_widget_set_visible (p->rows[ROW_USERNAME], username);
  /* the ⋮ menu's one row VibeGram has: Copy link to profile, with a username */
  gtk_widget_set_visible (p->more, username);
  gtk_widget_queue_resize (p->f->pad);
}

static void
update_me (Profile *p)
{
  VgStore *store = vg_app ()->store;
  gint64 id = vg_store_get_my_id (store);
  const VgUserData *user = me ();
  g_autoptr (VgChat) face = g_object_new (VG_TYPE_CHAT, NULL);
  g_autofree char *name = id ? vg_store_user_name (store, id) : g_strdup ("");

  face->id = id;
  face->title = g_strdup (name);
  if (user)
    {
      vg_file_info_copy (&face->photo, &user->photo);
      face->photo_mini = user->photo_mini ? g_bytes_ref (user->photo_mini) : NULL;
    }
  /* one's own status is always "online" (updateProfileData) */
  vg_profile_frame_set_face (p->page, face, name, id ? _("online") : "");
  update_rows (p);
}

static void
on_full_info (VgEvent *answer, gpointer owner)
{
  Profile *p = profile_of (owner);
  JsonObject *o = answer->json ? json_node_get_object (answer->json) : NULL;
  JsonObject *bio = o && json_object_has_member (o, "bio") && JSON_NODE_HOLDS_OBJECT (json_object_get_member (o, "bio"))
                  ? json_object_get_object_member (o, "bio") : NULL;

  if (!p || g_strcmp0 (answer->type, "userFullInfo") != 0)
    return;
  g_free (p->bio);
  p->bio = g_strdup (bio ? json_object_get_string_member_with_default (bio, "text", "") : "");
  update_rows (p);
}

/* the bio is not in the store's updates: asked for as the page shows, and again once it is changed */
static void
ask_full_info (Profile *p)
{
  gint64 id = vg_store_get_my_id (vg_app ()->store);
  JsonObject *req;

  if (!id)
    return;
  req = vg_req ("getUserFullInfo");
  json_object_set_int_member (req, "user_id", id);
  vg_td_send (vg_app ()->td, req, on_full_info, p->page);
}

static void
on_user_changed (VgStore *store, gint64 id, Profile *p)
{
  if (id != vg_store_get_my_id (store))
    return;
  update_me (p);
  ask_full_info (p);
}

static void
on_auth_changed (VgStore *store, Profile *p)
{
  update_me (p);
  ask_full_info (p);
}

static void
on_map (GtkWidget *page, Profile *p)
{
  ask_full_info (p);
}

/* ---- the header following the list ---- */

static void
follow (Frame *f)
{
  GtkAdjustment *adj = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (f->list));
  double extra = CLAMP (EXTRA - gtk_adjustment_get_value (adj), 0, EXTRA);

  if (extra == f->header->extra)
    return;
  f->header->extra = extra;
  gtk_widget_queue_allocate (GTK_WIDGET (f->header));
  gtk_widget_queue_draw (GTK_WIDGET (f->header));
}

static void
on_settle_frame (VgTgAnim *anim, double value, gpointer data)
{
  Frame *f = data;

  gtk_adjustment_set_value (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (f->list)), value);
}

/* settleHeader: from in between to the whole header, the action row alone, or none; smoothScrollBy's time
 * (RecyclerView: 300 ms and 300 more for each list's height of the way, at most 2 s), EASE_OUT_QUINT */
static void
settle (gpointer data)
{
  Frame *f = data;
  GtkAdjustment *adj = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (f->list));
  double value = gtk_adjustment_get_value (adj), extra = f->header->extra, by, height;

  f->settle_id = 0;
  if (f->touching || extra <= 0 || extra >= EXTRA)
    return;
  if (extra < EXTRA * 0.6 && extra > ACTIONS_H * 0.6)
    by = extra - ACTIONS_H;
  else if (extra < ACTIONS_H * 0.6)
    by = extra;
  else
    by = extra - EXTRA;
  if (fabs (by) < 0.5)
    return;
  height = MAX (1, gtk_widget_get_height (f->list));
  if (!f->settle)
    f->settle = vg_tg_anim_new (f->page, on_settle_frame, f);
  vg_tg_anim_start (f->settle, value, CLAMP (value + by, 0, gtk_adjustment_get_upper (adj) -
                                                         gtk_adjustment_get_page_size (adj)),
                    MIN (2000, (guint) ((fabs (by) / height + 1) * 300)), 0, VG_TG_EASE_OUT_QUINT);
}

static void
settle_later (Frame *f)
{
  g_clear_handle_id (&f->settle_id, g_source_remove);
  if (!f->touching && !(f->settle && vg_tg_anim_is_running (f->settle)))
    f->settle_id = g_timeout_add_once (SETTLE_AFTER, settle, f);
}

static void
on_scrolled (GtkAdjustment *adj, Frame *f)
{
  follow (f);
  settle_later (f);
}

static gboolean
on_list_event (GtkEventControllerLegacy *controller, GdkEvent *event, Frame *f)
{
  switch (gdk_event_get_event_type (event))
    {
    case GDK_TOUCH_BEGIN:
    case GDK_BUTTON_PRESS:
      f->touching = TRUE;
      g_clear_handle_id (&f->settle_id, g_source_remove);
      if (f->settle)
        vg_tg_anim_stop (f->settle);
      break;
    case GDK_TOUCH_END:
    case GDK_TOUCH_CANCEL:
    case GDK_BUTTON_RELEASE:
      f->touching = FALSE;
      settle_later (f);
      break;
    default:
      break;
    }
  return GDK_EVENT_PROPAGATE;
}

/* ---- the actions, the rows' menus, ⋮ ---- */

static Frame *
frame_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-profile-frame") : NULL;
}

static void
on_action (GtkWidget *button, Frame *f)
{
  if (f->clicked)
    f->clicked (button, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "vg-action")), f->clicked_data);
}

/* addCameraAction, addEditInfo, addSettings */
static void
on_my_action (GtkWidget *button, int key, gpointer data)
{
  Profile *p = data;

  switch (key)
    {
    case ACT_SET_PHOTO:
      vg_settings_choose_photo (button);
      break;
    case ACT_EDIT_INFO:
      vg_ui_push (p->page, vg_settings_account_page_new ());
      break;
    case ACT_SETTINGS:
    default:
      vg_ui_push (p->page, vg_settings_page_new ());
      break;
    }
}

typedef struct {
  GtkWidget  *from;
  char       *text;
  const char *copied;
} Copy;

static void
copy_free (gpointer data)
{
  Copy *c = data;

  g_object_unref (c->from);
  g_free (c->text);
  g_free (c);
}

static void
act_copy (gpointer data)
{
  Copy *c = data;

  gdk_clipboard_set_text (gtk_widget_get_clipboard (c->from), c->text);
  vg_ui_toast (c->from, c->copied);
}

static void
act_edit_bio (gpointer data)
{
  Profile *p = data;

  vg_ui_push (p->page, vg_settings_account_page_new ());
}

/* editRow: the row's own menu, its left edge on the row's */
static void
row_menu (Profile *p, int row)
{
  const VgUserData *user = me ();
  VgTgItemOptions *menu;
  double top, bottom;
  Copy *c;

  if (!user || !gtk_widget_get_visible (p->rows[row]))
    return;
  c = g_new0 (Copy, 1);
  c->from = g_object_ref (p->page);
  switch (row)
    {
    case ROW_PHONE:
      c->text = g_strdup (user->phone);
      c->copied = _("Phone copied to clipboard");
      break;
    case ROW_BIO:
      c->text = g_strdup (p->bio);
      c->copied = _("Bio copied to clipboard.");
      break;
    case ROW_USERNAME:
    default:
      c->text = g_strdup_printf ("@%s", user->username);
      c->copied = _("Username copied to clipboard.");
      break;
    }
  if (!c->text || !*c->text)
    {
      copy_free (c);
      return;
    }
  menu = vg_tg_item_options_new ();
  vg_tg_item_options_set_gravity_left (menu, TRUE);
  vg_tg_item_options_add (menu, "msg_copy", row == ROW_USERNAME ? _("Copy Username") : _("Copy"), act_copy, c);
  g_object_set_data_full (G_OBJECT (menu), "vg-copy", c, copy_free);
  if (row == ROW_BIO)
    vg_tg_item_options_add (menu, "msg_edit", _("Edit bio"), act_edit_bio, p);
  /* the row stays as it is over the dim, on its piece of the card, not over the header */
  vg_tg_cell_get_corners (p->rows[row], &top, &bottom);
  vg_tg_item_options_set_scrim (menu, VG_TG_WINDOW_BACKGROUND_WHITE, top, bottom, vg_profile_frame_get_top (p->page));
  vg_tg_item_options_present (menu, p->rows[row]);
}

static void
on_row (GtkWidget *cell, Profile *p)
{
  for (int i = 0; i < N_ROWS; i++)
    if (p->rows[i] == cell)
      row_menu (p, i);
}

static void
act_copy_link (gpointer data)
{
  Profile *p = data;
  const VgUserData *user = me ();
  g_autofree char *link = NULL;

  if (!user || !user->username || !*user->username)
    return;
  /* linkPrefix "/" username */
  link = g_strdup_printf ("t.me/%s", user->username);
  gdk_clipboard_set_text (gtk_widget_get_clipboard (p->page), link);
  vg_ui_toast (p->page, _("Link copied to clipboard"));
}

static void
on_more (GtkWidget *button, Profile *p)
{
  VgTgItemOptions *menu = vg_tg_item_options_new ();

  vg_tg_item_options_add (menu, "msg_link2", _("Copy link to profile"), act_copy_link, p);
  vg_tg_item_options_present (menu, button);
}

/* ---- the frame ---- */

static void
frame_free (gpointer data)
{
  Frame *f = data;

  g_clear_handle_id (&f->settle_id, g_source_remove);
  g_clear_handle_id (&f->pad_id, g_source_remove);
  g_clear_pointer (&f->settle, vg_tg_anim_free);
  g_free (f);
}

GtkWidget *
vg_profile_frame_new (GtkWidget **column)
{
  Frame *f = g_new0 (Frame, 1);
  GtkWidget *overlay = gtk_overlay_new (), *empty;
  GtkEventController *legacy;

  /* the list: the header's room, the 6 dp row (VIEW_TYPE_EMPTY), then the page's rows and the bottom padding */
  f->list = vg_tg_list_new (&f->column);
  gtk_widget_add_css_class (f->column, "tg-profile-list");
  f->top = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request (f->top, -1, BAR_H + EXTRA);
  gtk_box_append (GTK_BOX (f->column), f->top);
  empty = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request (empty, -1, EMPTY_ROW);
  gtk_box_append (GTK_BOX (f->column), empty);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), f->list);

  /* the header over it */
  f->header = g_object_new (VG_TYPE_PROFILE_HEADER, NULL);
  f->header->f = f;
  f->header->avatar = vg_avatar_new (AVATAR_BASE);
  gtk_widget_set_can_target (f->header->avatar, FALSE);
  gtk_widget_set_parent (f->header->avatar, GTK_WIDGET (f->header));
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), GTK_WIDGET (f->header));

  /* the bar: no title of its own (the name is the header's) */
  f->bar = vg_tg_action_bar_new ("");
  gtk_widget_add_css_class (f->bar, "tg-settings-bar");
  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (f->bar), TRUE);
  vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (f->bar), TRUE);
  vg_tg_action_bar_set_titles_alpha (VG_TG_ACTION_BAR (f->bar), 0);
  g_signal_connect_swapped (f->bar, "back", G_CALLBACK (vg_ui_pop), f->bar);
  gtk_widget_set_valign (f->bar, GTK_ALIGN_START);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), f->bar);

  f->page = overlay;
  gtk_widget_add_css_class (f->page, "vg-page");
  gtk_widget_add_css_class (f->page, "tg-profile");
  g_object_set_data_full (G_OBJECT (f->page), "vg-profile-frame", f, frame_free);
  g_object_set_data (G_OBJECT (f->page), "vg-page-bar", f->bar);
  g_signal_connect (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (f->list)), "value-changed",
                    G_CALLBACK (on_scrolled), f);
  legacy = gtk_event_controller_legacy_new ();
  gtk_event_controller_set_propagation_phase (legacy, GTK_PHASE_CAPTURE);
  g_signal_connect (legacy, "event", G_CALLBACK (on_list_event), f);
  gtk_widget_add_controller (f->list, legacy);
  *column = f->column;
  return f->page;
}

void
vg_profile_frame_finish (GtkWidget *frame)
{
  Frame *f = frame_of (frame);
  VgProfilePad *pad;

  g_return_if_fail (f && !f->pad);
  pad = g_object_new (VG_TYPE_PROFILE_PAD, NULL);
  pad->f = f;
  f->pad = GTK_WIDGET (pad);
  gtk_box_append (GTK_BOX (f->column), f->pad);
}

void
vg_profile_frame_relayout (GtkWidget *frame)
{
  Frame *f = frame_of (frame);

  if (f && f->pad)
    gtk_widget_queue_resize (f->pad);
}

GtkWidget *
vg_profile_frame_get_bar (GtkWidget *frame)
{
  Frame *f = frame_of (frame);

  return f ? f->bar : NULL;
}

GtkWidget *
vg_profile_frame_get_list (GtkWidget *frame)
{
  Frame *f = frame_of (frame);

  return f ? f->list : NULL;
}

void
vg_profile_frame_set_face (GtkWidget *frame, VgChat *chat, const char *name, const char *status)
{
  Frame *f = frame_of (frame);
  VgProfileHeader *header;

  g_return_if_fail (f);
  header = f->header;
  if (g_strcmp0 (header->name, name) != 0)
    {
      g_free (header->name);
      header->name = g_strdup (name ? name : "");
    }
  if (g_strcmp0 (header->status, status) != 0)
    {
      g_free (header->status);
      header->status = g_strdup (status ? status : "");
    }
  if (chat)
    vg_avatar_set_chat (VG_AVATAR (header->avatar), chat);
  update_accessible (header);
  gtk_widget_queue_draw (GTK_WIDGET (header));
}

static GtkWidget *
action_new (Frame *f, const VgProfileButton *b)
{
  VgProfileAction *view = g_object_new (VG_TYPE_PROFILE_ACTION, NULL);
  GtkWidget *button = vibeos_pressable_new (GTK_WIDGET (view));

  view->outline = b->outline;
  view->filled = b->filled;
  view->label = g_strdup (b->label);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, ACT_RADIUS);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, b->label, -1);
  g_object_set_data (G_OBJECT (button), "vg-action", GINT_TO_POINTER (b->key));
  g_signal_connect (button, "clicked", G_CALLBACK (on_action), f);
  gtk_widget_set_parent (button, GTK_WIDGET (f->header));
  return button;
}

/* applyVisibleActions: the buttons that are not there any more go, the new ones come (a set the same as before
 * stays as it is, its ripples with it) */
void
vg_profile_frame_set_actions (GtkWidget *frame, const VgProfileButton *buttons, guint n, VgProfileClicked clicked,
                              gpointer data)
{
  Frame *f = frame_of (frame);
  VgProfileHeader *header;
  gboolean same;

  g_return_if_fail (f && n <= MAX_ACTIONS);
  header = f->header;
  f->clicked = clicked;
  f->clicked_data = data;
  same = (int) n == header->n_actions;
  for (guint i = 0; same && i < n; i++)
    {
      VgProfileAction *view = VG_PROFILE_ACTION (vibeos_pressable_get_child (VIBEOS_PRESSABLE (header->actions[i])));

      same = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (header->actions[i]), "vg-action")) == buttons[i].key &&
             g_strcmp0 (view->outline, buttons[i].outline) == 0 && g_strcmp0 (view->label, buttons[i].label) == 0;
    }
  if (same)
    return;
  for (int i = 0; i < header->n_actions; i++)
    g_clear_pointer (&header->actions[i], gtk_widget_unparent);
  header->n_actions = n;
  for (guint i = 0; i < n; i++)
    header->actions[i] = action_new (f, &buttons[i]);
  gtk_widget_queue_allocate (GTK_WIDGET (header));
}

GtkWidget *
vg_profile_frame_get_action (GtkWidget *frame, int key)
{
  Frame *f = frame_of (frame);

  for (int i = 0; f && i < f->header->n_actions; i++)
    if (GPOINTER_TO_INT (g_object_get_data (G_OBJECT (f->header->actions[i]), "vg-action")) == key)
      return f->header->actions[i];
  return NULL;
}

double
vg_profile_frame_get_top (GtkWidget *frame)
{
  Frame *f = frame_of (frame);

  return f ? BAR_H + f->header->extra : 0;
}

void
vg_profile_frame_get_state (GtkWidget *frame, const char **name, const char **status, double *extra)
{
  Frame *f = frame_of (frame);

  *name = f ? f->header->name : NULL;
  *status = f ? f->header->status : NULL;
  *extra = f ? f->header->extra : 0;
}

gboolean
vg_profile_frame_scroll (GtkWidget *frame, double value)
{
  Frame *f = frame_of (frame);

  if (!f)
    return FALSE;
  gtk_adjustment_set_value (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (f->list)), value);
  follow (f);
  settle_later (f);
  return TRUE;
}

/* ---- the page ---- */

static void
profile_free (gpointer data)
{
  Profile *p = data;

  g_signal_handlers_disconnect_by_data (vg_app ()->store, p);
  g_free (p->bio);
  g_free (p);
}

GtkWidget *
vg_profile_page_new (void)
{
  Profile *p = g_new0 (Profile, 1);
  GtkWidget *column;
  const VgProfileButton buttons[] = {
    { ACT_SET_PHOTO, "outline_profile_photo", "filled_profile_photo", _("Set Photo") },
    { ACT_EDIT_INFO, "outline_profile_edit_24", "filled_profile_edit_24", _("Edit Info") },
    { ACT_SETTINGS, "outline_profile_settings", "filled_profile_settings", _("Settings") },
  };

  p->page = vg_profile_frame_new (&column);
  p->f = frame_of (p->page);
  /* the card of rows, the gap, the bottom padding */
  p->section = vg_tg_section_new (column);
  p->rows[ROW_PHONE] = vg_tg_detail_cell_new (p->section, NULL, _("Mobile"));
  p->rows[ROW_BIO] = vg_tg_about_cell_new (p->section, NULL, _("Bio"));
  p->rows[ROW_USERNAME] = vg_tg_detail_cell_new (p->section, NULL, _("Username"));
  for (int i = 0; i < N_ROWS; i++)
    g_signal_connect (p->rows[i], "clicked", G_CALLBACK (on_row), p);
  vg_tg_shadow_new (column, NULL);
  vg_profile_frame_finish (p->page);
  vg_profile_frame_set_actions (p->page, buttons, G_N_ELEMENTS (buttons), on_my_action, p);
  /* ⋮ */
  p->more = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (p->f->bar), "ic_ab_other", _("More options"));
  g_signal_connect (p->more, "clicked", G_CALLBACK (on_more), p);

  g_object_set_data_full (G_OBJECT (p->page), "vg-profile", p, profile_free);
  g_signal_connect (p->page, "map", G_CALLBACK (on_map), p);
  g_signal_connect (vg_app ()->store, "user-changed", G_CALLBACK (on_user_changed), p);
  g_signal_connect (vg_app ()->store, "auth-changed", G_CALLBACK (on_auth_changed), p);
  update_me (p);
  return p->page;
}

/* VIBEGRAM_START's profile:STEP: edit-info, settings (the actions'), row:N (the shown rows' Nth's menu), more (⋮),
 * scroll:DP (the list there, settling as one let go there would) */
gboolean
vg_profile_page_start (GtkWidget *page, const char *what)
{
  Profile *p = profile_of (page);
  g_auto (GStrv) parts = g_strsplit (what, ":", 2);
  const char *arg = parts[1] ? parts[1] : "";

  if (!p)
    return FALSE;
  if (g_str_equal (parts[0], "edit-info"))
    on_my_action (vg_profile_frame_get_action (p->page, ACT_EDIT_INFO), ACT_EDIT_INFO, p);
  else if (g_str_equal (parts[0], "settings"))
    on_my_action (vg_profile_frame_get_action (p->page, ACT_SETTINGS), ACT_SETTINGS, p);
  else if (g_str_equal (parts[0], "row"))
    {
      int n = atoi (arg);

      for (int i = 0; i < N_ROWS; i++)
        if (gtk_widget_get_visible (p->rows[i]) && n-- == 0)
          {
            row_menu (p, i);
            return TRUE;
          }
      return FALSE;
    }
  else if (g_str_equal (parts[0], "more"))
    {
      if (!gtk_widget_get_visible (p->more))
        return FALSE;
      on_more (p->more, p);
    }
  else if (g_str_equal (parts[0], "scroll"))
    vg_profile_frame_scroll (p->page, g_ascii_strtod (arg, NULL));
  else
    return FALSE;
  return TRUE;
}

gboolean
vg_profile_get_state (GtkWidget *page, VgProfileState *state)
{
  Profile *p = profile_of (page);

  memset (state, 0, sizeof *state);
  if (!p)
    return FALSE;
  vg_profile_frame_get_state (p->page, &state->name, &state->status, &state->extra);
  for (int i = 0; i < N_ROWS; i++)
    if (gtk_widget_get_visible (p->rows[i]))
      state->rows[state->n_rows++] = vg_tg_cell_get_title (p->rows[i]);
  state->more = gtk_widget_get_visible (p->more);
  return TRUE;
}
