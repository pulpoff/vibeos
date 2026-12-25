/* vg-contact-row: the rows of Telegram's contact lists (vg-contact-row.h). TextCell.java:255-289, 663-681, 883-888;
 * SettingsActivity.SettingCell.Background (1362-1399); HeaderCell.java:94-103, 161; GraySectionCell.java:52-97;
 * UserCell.java:183-202, 243-262, 483-501; LetterSectionCell.java:29-39; GroupCreateUserCell.java:136-180;
 * CheckBoxBase.java:110-125, 396-640. */
#include "vg-contact-row.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-format.h"
#include "tg/vg-tg-icon.h"
#include "tg/vg-tg-motion.h"
#include "tg/vg-tg-theme.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

/* ---- the item ---- */

G_DEFINE_FINAL_TYPE (VgContactItem, vg_contact_item, G_TYPE_OBJECT)

static void
vg_contact_item_finalize (GObject *object)
{
  VgContactItem *self = VG_CONTACT_ITEM (object);

  g_free (self->text);
  g_free (self->text2);
  g_free (self->icon);
  g_free (self->type);
  g_free (self->status);
  G_OBJECT_CLASS (vg_contact_item_parent_class)->finalize (object);
}

static void
vg_contact_item_class_init (VgContactItemClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_contact_item_finalize;
}

static void
vg_contact_item_init (VgContactItem *self)
{
}

VgContactItem *
vg_contact_item_new (VgContactKind kind)
{
  VgContactItem *self = g_object_new (VG_TYPE_CONTACT_ITEM, NULL);

  self->kind = kind;
  return self;
}

VgContactItem *
vg_contact_item_new_action (int action, const char *icon, const char *text, guint32 top, guint32 bottom)
{
  VgContactItem *self = vg_contact_item_new (VG_CONTACT_ACTION);

  self->action = action;
  self->icon = g_strdup (icon);
  self->text = g_strdup (text);
  self->top = top;
  self->bottom = bottom;
  return self;
}

VgContactItem *
vg_contact_item_new_user (VgContactKind kind, gint64 user)
{
  VgContactItem *self = vg_contact_item_new (kind);

  self->user = user;
  return self;
}

char *
vg_contact_name (gint64 user)
{
  const VgUserData *u = vg_app ()->store ? vg_store_get_user (vg_app ()->store, user) : NULL;

  if (!u)
    return g_strdup ("");
  return vg_store_user_name (vg_app ()->store, user);
}

/* ---- the row ---- */

#define CHECK_MS 200

struct _VgContactRow {
  GtkWidget      parent;
  VgContactItem *item;
  PangoLayout   *text, *status, *letter, *initials, *right;
  GdkTexture    *texture;
  VgMediaHandle *handle;
  int            file;
  double         check;          /* the check box's progress, 0..1 */
  VgTgAnim      *check_anim;
  VibeosRipple   ripple;
};

G_DEFINE_FINAL_TYPE (VgContactRow, vg_contact_row, GTK_TYPE_WIDGET)

static int
row_height (VgContactItem *item)
{
  if (!item)
    return 0;
  switch (item->kind)
    {
    case VG_CONTACT_ACTION: return 50;
    case VG_CONTACT_SHADOW: return 12;
    case VG_CONTACT_HEADER: return 45;
    case VG_CONTACT_SECTION: return 32;
    case VG_CONTACT_USER: return 56;
    case VG_CONTACT_FOLDER: return 58 + (item->divider ? 1 : 0);
    case VG_CONTACT_PICK: default: return item->type ? 50 : 58;
    }
}

static gboolean
is_user (VgContactRow *self)
{
  return self->item && (self->item->kind == VG_CONTACT_USER || self->item->kind == VG_CONTACT_PICK ||
                        self->item->kind == VG_CONTACT_FOLDER);
}

static double
avatar_size (VgContactRow *self)
{
  if (self->item && self->item->kind == VG_CONTACT_PICK)
    return self->item->type ? 38 : 46;
  if (self->item && self->item->kind == VG_CONTACT_FOLDER)
    return 46;
  return 44;
}

static void
set_fonts (VgContactRow *self)
{
  VgContactKind kind = self->item ? self->item->kind : VG_CONTACT_USER;

  switch (kind)
    {
    case VG_CONTACT_ACTION:
      vg_draw_layout_font (self->text, 16, 400);
      break;
    case VG_CONTACT_HEADER:
    case VG_CONTACT_SECTION:
      vg_draw_layout_font (self->text, 14, 500);
      vg_draw_layout_font (self->right, 14, 400);
      break;
    case VG_CONTACT_PICK:
      vg_draw_layout_font (self->text, 16, 500);
      vg_draw_layout_font (self->status, 14, 400);
      break;
    case VG_CONTACT_FOLDER:
      vg_draw_layout_font (self->text, 16, 500);
      vg_draw_layout_font (self->status, 15, 400);
      break;
    default:
      vg_draw_layout_font (self->text, 15, 500);
      vg_draw_layout_font (self->status, 13, 400);
    }
  vg_draw_layout_font (self->letter, 22, 500);
  /* AvatarDrawable: 18 dp scaled by the size over 50 */
  vg_draw_layout_font (self->initials, 18 * avatar_size (self) / 50, 500);
}

static void
on_texture (GdkTexture *texture, gpointer data)
{
  VgContactRow *self = data;

  self->handle = NULL;
  g_set_object (&self->texture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the user's (or the chat's) name, status and picture as the store has them now */
static void
update_user (VgContactRow *self)
{
  VgChat *chat = self->item->chat ? vg_store_get_chat (vg_app ()->store, self->item->chat) : NULL;
  const VgUserData *user = chat ? NULL : vg_store_get_user (vg_app ()->store, self->item->user);
  g_autofree char *name = NULL, *status = NULL, *initials = NULL;
  const VgFileInfo *photo = chat ? &chat->photo : user ? &user->photo : NULL;
  int file = photo ? photo->id : 0;

  if (self->item->type)
    {
      pango_layout_set_text (self->text, self->item->text ? self->item->text : "", -1);
      pango_layout_set_text (self->status, "", -1);
      return;
    }
  if (self->item->chat)
    {
      gboolean saved = chat && chat->kind == VG_CHAT_PRIVATE && chat->id == vg_store_get_my_id (vg_app ()->store);

      name = g_strdup (saved ? _("Saved Messages") : chat && chat->title ? chat->title : "");
      status = g_strdup (self->item->status ? self->item->status : "");
    }
  else
    {
      name = vg_contact_name (self->item->user);
      status = vg_format_user_status (vg_app ()->store, user);
    }
  initials = vg_format_initials (name);

  pango_layout_set_text (self->text, name, -1);
  pango_layout_set_text (self->status, status, -1);
  pango_layout_set_text (self->initials, initials, -1);
  if (file != self->file)
    {
      vg_media_cancel (&self->handle);
      g_clear_object (&self->texture);
      self->file = file;
      if (file)
        {
          GdkTexture *texture = vg_media_get (vg_app ()->media, photo, 0, VG_MEDIA_AVATAR, on_texture, self,
                                              &self->handle);

          if (texture)
            self->texture = g_object_ref (texture);
        }
    }
}

static void
on_user_changed (VgStore *store, gint64 id, VgContactRow *self)
{
  if (is_user (self) && self->item->user == id)
    {
      update_user (self);
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

static void
on_check (VgTgAnim *anim, double value, gpointer data)
{
  VgContactRow *self = data;

  self->check = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_contact_row_update_check (VgContactRow *self, gboolean animate)
{
  double to;

  g_return_if_fail (VG_IS_CONTACT_ROW (self));
  to = self->item && self->item->checked ? 1 : 0;
  if (animate && gtk_widget_get_mapped (GTK_WIDGET (self)))
    vg_tg_anim_start (self->check_anim, self->check, to, CHECK_MS * fabs (to - self->check), 0, VG_TG_EASE_OUT);
  else
    {
      vg_tg_anim_stop (self->check_anim);
      self->check = to;
      gtk_widget_queue_draw (GTK_WIDGET (self));
    }
}

void
vg_contact_row_bind (VgContactRow *self, VgContactItem *item)
{
  g_return_if_fail (VG_IS_CONTACT_ROW (self));
  g_set_object (&self->item, item);
  set_fonts (self);
  pango_layout_set_text (self->text, item->text ? item->text : "", -1);
  pango_layout_set_text (self->right, item->text2 ? item->text2 : "", -1);
  pango_layout_set_text (self->letter, item->kind == VG_CONTACT_USER && item->by_name && item->text ? item->text : "",
                         -1);
  if (is_user (self))
    update_user (self);
  vg_contact_row_update_check (self, FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  pango_layout_get_text (self->text), -1);
  gtk_widget_set_can_target (GTK_WIDGET (self), item->kind != VG_CONTACT_SHADOW && item->kind != VG_CONTACT_HEADER);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vg_contact_row_unbind (VgContactRow *self)
{
  g_return_if_fail (VG_IS_CONTACT_ROW (self));
  vg_media_cancel (&self->handle);
  g_clear_object (&self->texture);
  self->file = 0;
  g_clear_object (&self->item);
  vibeos_ripple_clear (&self->ripple);
}

VgContactItem *
vg_contact_row_get_item (VgContactRow *self)
{
  g_return_val_if_fail (VG_IS_CONTACT_ROW (self), NULL);
  return self->item;
}

static void
vg_contact_row_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                        int *minimum_baseline, int *natural_baseline)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = 0;
  else
    *minimum = *natural = row_height (VG_CONTACT_ROW (widget)->item);
}

static double
text_height (PangoLayout *layout)
{
  int h;

  vg_draw_size (layout, NULL, &h);
  return h;
}

/* SettingCell.Background: a 28 dp square r 10, a vertical gradient; in dark themes a 1 dp border of white 30 % → 0 →
 * 10 % */
static void
draw_square (GtkSnapshot *snapshot, double x, double y, guint32 top, guint32 bottom)
{
  GskRoundedRect rect;
  GskColorStop stops[2] = {
    { 0, { ((top >> 16) & 0xFF) / 255.0, ((top >> 8) & 0xFF) / 255.0, (top & 0xFF) / 255.0, 1 } },
    { 1, { ((bottom >> 16) & 0xFF) / 255.0, ((bottom >> 8) & 0xFF) / 255.0, (bottom & 0xFF) / 255.0, 1 } },
  };

  gsk_rounded_rect_init_from_rect (&rect, &GRAPHENE_RECT_INIT (x, y, 28, 28), 10);
  gtk_snapshot_push_rounded_clip (snapshot, &rect);
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (x, y, 28, 28), &GRAPHENE_POINT_INIT (x, y),
                                       &GRAPHENE_POINT_INIT (x, y + 28), stops, 2);
  gtk_snapshot_pop (snapshot);
  if (vg_tg_dark ())
    {
      GskColorStop border[3] = {
        { 0, { 1, 1, 1, 0x4d / 255.0 } }, { 0.5, { 1, 1, 1, 0 } }, { 1, { 1, 1, 1, 0x1a / 255.0 } },
      };
      GskRoundedRect inner;
      graphene_rect_t box = GRAPHENE_RECT_INIT (x, y, 28, 28);

      gsk_rounded_rect_init_from_rect (&inner, &GRAPHENE_RECT_INIT (x + 1, y + 1, 26, 26), 9);
      gtk_snapshot_push_rounded_clip (snapshot, &rect);
      /* the ring: the gradient where the inner square is not */
      gtk_snapshot_push_mask (snapshot, GSK_MASK_MODE_INVERTED_ALPHA);
      gtk_snapshot_push_rounded_clip (snapshot, &inner);
      gtk_snapshot_append_color (snapshot, &(GdkRGBA) { 0, 0, 0, 1 }, &box);
      gtk_snapshot_pop (snapshot);
      gtk_snapshot_pop (snapshot);
      gtk_snapshot_append_linear_gradient (snapshot, &box, &GRAPHENE_POINT_INIT (x, y), &GRAPHENE_POINT_INIT (x, y + 28),
                                           border, 3);
      gtk_snapshot_pop (snapshot);
      gtk_snapshot_pop (snapshot);
    }
}

/* CheckBox2(21) with setColor(-1, windowBackgroundWhite, checkboxCheck), setDrawUnchecked(false), the background as
 * arc 3: at progress p a ring of windowBackgroundWhite (1.2 dp, r 10.3) from 6 o'clock 270 * p degrees clockwise; the
 * checkbox circle (r 10) filling in over the first half; the check drawn over the second */
void
vg_contact_draw_check (GtkSnapshot *snapshot, double cx, double cy, double progress)
{
  double round = progress >= 0.5 ? 1 : progress / 0.5, check = progress < 0.5 ? 0 : (progress - 0.5) / 0.5;
  GdkRGBA ring = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE), fill = vg_tg_color (VG_TG_CHECKBOX);
  GdkRGBA mark = vg_tg_color (VG_TG_CHECKBOX_CHECK);
  GskPathBuilder *builder;
  GskPath *path;
  GskStroke *stroke;

  if (progress <= 0)
    return;
  ring.alpha *= progress;
  builder = gsk_path_builder_new ();
  /* GTK's angles as Android's: from 3 o'clock, clockwise (y down) */
  {
    double r = 10.3, a0 = G_PI / 2, a1 = a0 + 1.5 * G_PI * progress;
    int n = 24;

    gsk_path_builder_move_to (builder, cx + r * cos (a0), cy + r * sin (a0));
    for (int k = 1; k <= n; k++)
      {
        double a = a0 + (a1 - a0) * k / n;

        gsk_path_builder_line_to (builder, cx + r * cos (a), cy + r * sin (a));
      }
  }
  path = gsk_path_builder_free_to_path (builder);
  stroke = gsk_stroke_new (1.2);
  gtk_snapshot_append_stroke (snapshot, path, stroke, &ring);
  gsk_path_unref (path);
  gsk_stroke_free (stroke);

  /* the circle, its middle cut away while it fills in */
  builder = gsk_path_builder_new ();
  gsk_path_builder_add_circle (builder, &GRAPHENE_POINT_INIT (cx, cy), 10);
  if (round < 1)
    gsk_path_builder_add_circle (builder, &GRAPHENE_POINT_INIT (cx, cy), 10 * (1 - round));
  path = gsk_path_builder_free_to_path (builder);
  gtk_snapshot_append_fill (snapshot, path, GSK_FILL_RULE_EVEN_ODD, &fill);
  gsk_path_unref (path);

  if (check > 0)
    {
      double big = 9 * check, small = 4 * check, x = cx - 1.5, y = cy + 4;
      double s = sqrt (small * small / 2), S = sqrt (big * big / 2);

      builder = gsk_path_builder_new ();
      gsk_path_builder_move_to (builder, x - s, y - s);
      gsk_path_builder_line_to (builder, x, y);
      gsk_path_builder_line_to (builder, x + S, y - S);
      path = gsk_path_builder_free_to_path (builder);
      stroke = gsk_stroke_new (1.9);
      gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
      gsk_stroke_set_line_join (stroke, GSK_LINE_JOIN_ROUND);
      gtk_snapshot_append_stroke (snapshot, path, stroke, &mark);
      gsk_path_unref (path);
      gsk_stroke_free (stroke);
    }
}

/* AvatarDrawable.setAvatarType's AVATAR_TYPE_FILTER_*: the colours of getColorIndex (n) and Theme.avatarDrawables */
gboolean
vg_contact_draw_type (GtkSnapshot *snapshot, GtkWidget *widget, const char *type, double x, double y, double size)
{
  static const struct { const char *type, *icon; int color; } types[] = {
    { "contacts", "msg_folders_private", 5 },  { "non_contacts", "msg_folders_requests", 4 },
    { "groups", "msg_folders_groups", 3 },     { "channels", "msg_folders_channels", 1 },
    { "bots", "msg_folders_bots", 0 },         { "muted", "msg_folders_muted", 6 },
    { "read", "msg_folders_read", 5 },         { "archived", "msg_folders_archive", 4 },
  };
  GdkRGBA white = { 1, 1, 1, 1 };

  for (guint i = 0; i < G_N_ELEMENTS (types); i++)
    if (g_strcmp0 (type, types[i].type) == 0)
      {
        /* the colours by the index as an id (0..6 are their own), no initials */
        vg_draw_avatar (snapshot, x, y, size, NULL, NULL, NULL, types[i].color);
        vg_tg_icon_snapshot (snapshot, widget, types[i].icon, x + (size - 24) / 2, y + (size - 24) / 2, 24, &white);
        return TRUE;
      }
  return FALSE;
}

/* right to left, the cells mirrored (LocaleController.isRTL): a box at x, `w` wide, where it lies then */
#define MX(x, w) (rtl ? width - (x) - (w) : (x))

/* a line of text starting x from the start edge, toward the end edge (gravity RIGHT right to left, whichever way the
 * text itself goes) */
static void
put_text (GtkSnapshot *snapshot, PangoLayout *layout, gboolean rtl, double width, double x, double y,
          const GdkRGBA *color)
{
  PangoRectangle logical;

  pango_layout_get_pixel_extents (layout, NULL, &logical);
  vg_draw_text (snapshot, layout, rtl ? width - x - logical.x - logical.width : x, y, color);
}

static void
vg_contact_row_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgContactRow *self = VG_CONTACT_ROW (widget);
  VgContactItem *item = self->item;
  double width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  gboolean rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
  GdkRGBA color;

  if (!item)
    return;
  if (item->kind == VG_CONTACT_SHADOW)
    {
      color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_GRAY);
      gtk_snapshot_append_color (snapshot, &color, &GRAPHENE_RECT_INIT (0, 0, width, height));
      return;
    }
  if (item->kind == VG_CONTACT_SECTION)
    {
      color = vg_tg_color (VG_TG_GRAY_SECTION);
      gtk_snapshot_append_color (snapshot, &color, &GRAPHENE_RECT_INIT (0, 0, width, height));
      color = vg_tg_color (VG_TG_GRAY_SECTION_TEXT);
      put_text (snapshot, self->text, rtl, width, 16, (height - text_height (self->text)) / 2, &color);
      if (item->text2)
        {
          int w;

          vg_draw_size (self->right, &w, NULL);
          vg_draw_text (snapshot, self->right, MX (width - 16 - 2 - w, w), (height - text_height (self->right)) / 2,
                        &color);
        }
      return;
    }
  if (vibeos_ripple_is_active (&self->ripple))
    {
      color = vg_tg_color (VG_TG_LIST_SELECTOR);
      gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height));
      vibeos_ripple_snapshot (&self->ripple, snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height), &color);
      gtk_snapshot_pop (snapshot);
    }
  switch (item->kind)
    {
    case VG_CONTACT_ACTION:
      {
        GdkRGBA white = { 1, 1, 1, 1 };

        /* the image view at (21 - 3, 2 + (50 - 28) / 2 - 2 + 1), the icon 24 in its 2 dp padding */
        draw_square (snapshot, MX (18, 28), 12, item->top, item->bottom);
        vg_tg_icon_snapshot (snapshot, widget, item->icon, MX (20, 24), 14, 24, &white);
        color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
        pango_layout_set_width (self->text, MAX (1, (int) (width - 65 - 16)) * PANGO_SCALE);
        pango_layout_set_ellipsize (self->text, PANGO_ELLIPSIZE_END);
        put_text (snapshot, self->text, rtl, width, 65, (height - text_height (self->text)) / 2 + 1, &color);
        break;
      }
    case VG_CONTACT_HEADER:
      color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_HEADER);
      pango_layout_set_width (self->text, MAX (1, (int) (width - 42)) * PANGO_SCALE);
      pango_layout_set_ellipsize (self->text, PANGO_ELLIPSIZE_END);
      put_text (snapshot, self->text, rtl, width, 21, 14 + (26 - text_height (self->text)) / 2, &color);
      break;
    case VG_CONTACT_PICK:
      if (item->type)
        {
          double tx = 72 + item->pad;

          /* GroupCreateUserCell.update for a String: the avatar 38, the name at 15, the box at (32, 25) */
          vg_contact_draw_type (snapshot, widget, item->type, MX (13 + item->pad, 38), 6, 38);
          color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
          pango_layout_set_width (self->text, MAX (1, (int) (width - tx - 28)) * PANGO_SCALE);
          pango_layout_set_ellipsize (self->text, PANGO_ELLIPSIZE_END);
          put_text (snapshot, self->text, rtl, width, tx, 15, &color);
          vg_contact_draw_check (snapshot, MX (32 + item->pad + 12, 0), 25 + 12, self->check);
          break;
        }
      G_GNUC_FALLTHROUGH;
    case VG_CONTACT_USER:
      {
        gboolean pick = item->kind == VG_CONTACT_PICK;
        VgChat *chat = item->chat ? vg_store_get_chat (vg_app ()->store, item->chat) : NULL;
        const VgUserData *user = item->chat ? NULL : vg_store_get_user (vg_app ()->store, item->user);
        gboolean online = user && !user->bot && user->status == VG_STATUS_ONLINE;
        gboolean no_status = item->chat && !(item->status && *item->status);
        double p = pick ? 0 : item->by_name ? 58 : 7, size = avatar_size (self);
        double ax = pick ? 13 + item->pad : 7 + p, tx = pick ? 72 + item->pad : 64 + p + 1, right = 28;

        if (!pick && item->by_name && item->text)
          {
            int w, h;

            /* LetterSectionCell: 76 x 64, the letter centred right of 12 dp */
            color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT4);
            vg_draw_size (self->letter, &w, &h);
            vg_draw_text (snapshot, self->letter, MX (12 + (64 - w) / 2.0, w), (64 - h) / 2.0, &color);
          }
        {
          GBytes *mini = chat ? chat->photo_mini : user ? user->photo_mini : NULL;

          vg_draw_avatar (snapshot, MX (ax, size), 6, size, self->texture,
                          self->texture || !mini ? NULL : vg_media_mini (vg_app ()->media, mini), self->initials,
                          item->chat ? item->chat : item->user);
        }
        color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
        pango_layout_set_width (self->text, MAX (1, (int) (width - tx - right)) * PANGO_SCALE);
        pango_layout_set_ellipsize (self->text, PANGO_ELLIPSIZE_END);
        /* setObject with an empty status: the name in the middle (topMargin 19) */
        put_text (snapshot, self->text, rtl, width, tx, no_status ? 19 : 10, &color);
        color = vg_tg_color (online ? (pick ? VG_TG_WINDOW_BACKGROUND_WHITE_BLUE_TEXT : VG_TG_TELEGRAM_COLOR_TEXT)
                                    : VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT);
        pango_layout_set_width (self->status, MAX (1, (int) (width - tx - right)) * PANGO_SCALE);
        pango_layout_set_ellipsize (self->status, PANGO_ELLIPSIZE_END);
        put_text (snapshot, self->status, rtl, width, tx, 32, &color);
        if (pick && !item->no_check)
          vg_contact_draw_check (snapshot, MX (40 + item->pad + 12, 0), 33 + 12, self->check);
        break;
      }
    case VG_CONTACT_FOLDER:
      {
        /* UserCell(6, 0): the avatar at (7 + 6, 6), the name and the status at 64 + 6 */
        VgChat *chat = item->chat ? vg_store_get_chat (vg_app ()->store, item->chat) : NULL;
        gboolean no_status = item->type || !(item->status && *item->status);
        double tx = 70;

        if (item->type)
          vg_contact_draw_type (snapshot, widget, item->type, MX (13, 46), 6, 46);
        else
          vg_draw_avatar (snapshot, MX (13, 46), 6, 46, self->texture,
                          self->texture || !chat || !chat->photo_mini ? NULL
                                                                      : vg_media_mini (vg_app ()->media, chat->photo_mini),
                          self->initials, item->chat);
        color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
        pango_layout_set_width (self->text, MAX (1, (int) (width - tx - 28)) * PANGO_SCALE);
        pango_layout_set_ellipsize (self->text, PANGO_ELLIPSIZE_END);
        put_text (snapshot, self->text, rtl, width, tx, no_status ? 19 : 10, &color);
        if (!no_status)
          {
            color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_GRAY_TEXT);
            pango_layout_set_width (self->status, MAX (1, (int) (width - tx - 28)) * PANGO_SCALE);
            pango_layout_set_ellipsize (self->status, PANGO_ELLIPSIZE_END);
            put_text (snapshot, self->status, rtl, width, tx, 32, &color);
          }
        if (item->divider)
          {
            color = vg_tg_color (VG_TG_DIVIDER);
            gtk_snapshot_append_color (snapshot, &color, &GRAPHENE_RECT_INIT (MX (68, width - 68), height - 1, width - 68, 1));
          }
        break;
      }
    default:
      break;
    }
}

#undef MX

static void
restyle (VgContactRow *self)
{
  if (self->item)
    set_fonts (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, VgContactRow *self)
{
  if (self->item && self->item->kind != VG_CONTACT_SHADOW && self->item->kind != VG_CONTACT_HEADER &&
      self->item->kind != VG_CONTACT_SECTION)
    vibeos_ripple_press (&self->ripple, x, y);
}

static void
on_released (VgContactRow *self)
{
  vibeos_ripple_release (&self->ripple);
}

static void
vg_contact_row_dispose (GObject *object)
{
  VgContactRow *self = VG_CONTACT_ROW (object);

  vg_contact_row_unbind (self);
  g_clear_pointer (&self->check_anim, vg_tg_anim_free);
  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_object (&self->text);
  g_clear_object (&self->status);
  g_clear_object (&self->letter);
  g_clear_object (&self->initials);
  g_clear_object (&self->right);
  G_OBJECT_CLASS (vg_contact_row_parent_class)->dispose (object);
}

static void
vg_contact_row_class_init (VgContactRowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_contact_row_dispose;
  widget_class->measure = vg_contact_row_measure;
  widget_class->snapshot = vg_contact_row_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-contact-row");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_GENERIC);
}

static void
vg_contact_row_init (VgContactRow *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->text = vg_draw_layout (GTK_WIDGET (self), 15, 500);
  self->status = vg_draw_layout (GTK_WIDGET (self), 13, 400);
  self->letter = vg_draw_layout (GTK_WIDGET (self), 22, 500);
  self->initials = vg_draw_layout (GTK_WIDGET (self), 18 * 44 / 50.0, 500);
  self->right = vg_draw_layout (GTK_WIDGET (self), 14, 400);
  pango_layout_set_single_paragraph_mode (self->text, TRUE);
  pango_layout_set_single_paragraph_mode (self->status, TRUE);
  self->check_anim = vg_tg_anim_new (GTK_WIDGET (self), on_check, self);
  vibeos_ripple_init (&self->ripple, GTK_WIDGET (self));
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect_swapped (click, "released", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "stopped", G_CALLBACK (on_released), self);
  g_signal_connect_swapped (click, "cancel", G_CALLBACK (on_released), self);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (click), GTK_PHASE_CAPTURE);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (restyle), self);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (gtk_widget_queue_draw), self,
                           G_CONNECT_SWAPPED);
  if (vg_app ()->store)
    g_signal_connect_object (vg_app ()->store, "user-changed", G_CALLBACK (on_user_changed), self, 0);
}

GtkWidget *
vg_contact_row_new (void)
{
  return g_object_new (VG_TYPE_CONTACT_ROW, NULL);
}
