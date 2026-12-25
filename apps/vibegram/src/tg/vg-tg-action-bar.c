/* vg-tg-action-bar: Telegram's ActionBar (vg-tg-action-bar.h). Numbers from ActionBar.java (onMeasure 1600-1660,
 * onLayout 1690-1740), ActionBarMenu.java (74-140) and BackDrawable.java (100-145), in dp. */
#include "vg-tg-action-bar.h"
#include "vg-tg-icon.h"
#include "vg-tg-motion.h"
#include "vg-tg-theme.h"
#include "vg-draw.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define HEIGHT        56.0
#define BACK_SIZE     54.0
#define ITEM_WIDTH    48.0
#define RIPPLE        20.0
#define TITLE_X       18.0
#define TITLE_BACK_X  72.0
#define MAIN_TITLE_DX 4.0      /* DialogsActivity with main tabs: the title's translationX */
#define MAIN_MENU_DX  -5.0     /* DialogsActivity: menu.setTranslationX (-5 dp) */
#define SWAP_MS       220
#define SWAP_DY       20.0
#define ITEM_MS       350
/* glass (ActionBar.setupGlass: the chat's header): pills 46 dp tall, 6 dp from the edges, the menu's items 38 dp
 * apart (their -5 dp margins), the title's pill as wide as its content (ChatAvatarContainer.getVisualWidth) and
 * centred between the others */
#define GLASS_P       6.0
#define GLASS_S       46.0
#define GLASS_PITCH   38.0
#define DONE_MS       380      /* SimpleActionBar.DURATION */
#define DONE_PAD      16.0     /* SimpleActionBarDoneButton: the text + 32 dp, at least 46 */

/* ---- a line of text drawn in its CSS colour (SimpleTextView) ---- */

#define VG_TYPE_TG_AB_TEXT (vg_tg_ab_text_get_type ())
G_DECLARE_FINAL_TYPE (VgTgAbText, vg_tg_ab_text, VG, TG_AB_TEXT, GtkWidget)

struct _VgTgAbText {
  GtkWidget    parent;
  PangoLayout *layout;
  double       sp;
  int          weight;
};

G_DEFINE_FINAL_TYPE (VgTgAbText, vg_tg_ab_text, GTK_TYPE_WIDGET)

static void
ab_text_set_font (VgTgAbText *self, double sp, int weight)
{
  if (self->sp == sp && self->weight == weight)
    return;
  self->sp = sp;
  self->weight = weight;
  vg_draw_layout_font (self->layout, sp, weight);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
ab_text_refont (VgTgAbText *self)
{
  vg_draw_layout_font (self->layout, self->sp, self->weight);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
ab_text_set_text (VgTgAbText *self, const char *text)
{
  if (g_strcmp0 (pango_layout_get_text (self->layout), text ? text : "") == 0)
    return;
  pango_layout_set_text (self->layout, text ? text : "", -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, text ? text : "", -1);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static const char *
ab_text_get_text (VgTgAbText *self)
{
  return pango_layout_get_text (self->layout);
}

static void
vg_tg_ab_text_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                       int *minimum_baseline, int *natural_baseline)
{
  VgTgAbText *self = VG_TG_AB_TEXT (widget);
  PangoRectangle logical;

  pango_layout_set_width (self->layout, -1);
  pango_layout_get_extents (self->layout, NULL, &logical);
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = 0;
      *natural = (int) ceil ((double) logical.width / PANGO_SCALE);
    }
  else
    *minimum = *natural = (int) ceil ((double) logical.height / PANGO_SCALE);
}

static void
vg_tg_ab_text_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgAbText *self = VG_TG_AB_TEXT (widget);
  GdkRGBA color;

  gtk_widget_get_color (widget, &color);
  pango_layout_set_width (self->layout, MAX (1, gtk_widget_get_width (widget)) * PANGO_SCALE);
  vg_draw_text (snapshot, self->layout, 0, 0, &color);
}

static void
vg_tg_ab_text_dispose (GObject *object)
{
  VgTgAbText *self = VG_TG_AB_TEXT (object);

  g_signal_handlers_disconnect_by_data (vibeos_text_get_default (), self);
  g_clear_object (&self->layout);
  G_OBJECT_CLASS (vg_tg_ab_text_parent_class)->dispose (object);
}

static void
vg_tg_ab_text_class_init (VgTgAbTextClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_ab_text_dispose;
  widget_class->measure = vg_tg_ab_text_measure;
  widget_class->snapshot = vg_tg_ab_text_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-ab-text");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_LABEL);
}

static void
vg_tg_ab_text_init (VgTgAbText *self)
{
  self->sp = 20;
  self->weight = 500;
  self->layout = vg_draw_layout (GTK_WIDGET (self), self->sp, self->weight);
  pango_layout_set_ellipsize (self->layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_single_paragraph_mode (self->layout, TRUE);
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (ab_text_refont), self);
}

/* ---- ChatAvatarContainer: the avatar, the title and the status ---- */

static void place (GtkWidget *child, double x, double y, int w, int h, double dy, double scale);

#define AT_AVATAR     42.0
#define AT_AVATAR_X   3.0
#define AT_TEXT_X     51.66     /* 109.66 on the screen: the pill's 58 + this */
#define AT_TITLE_Y    6.66
#define AT_STATUS_Y   24.66
#define AT_END        18.34     /* getVisualWidth: the text + 52 + 18 */

#define VG_TYPE_TG_AVATAR_TITLE (vg_tg_avatar_title_get_type ())
G_DECLARE_FINAL_TYPE (VgTgAvatarTitle, vg_tg_avatar_title, VG, TG_AVATAR_TITLE, GtkWidget)

struct _VgTgAvatarTitle {
  GtkWidget  parent;
  GtkWidget *avatar, *title, *status;
};

G_DEFINE_FINAL_TYPE (VgTgAvatarTitle, vg_tg_avatar_title, GTK_TYPE_WIDGET)

static void
vg_tg_avatar_title_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                            int *minimum_baseline, int *natural_baseline)
{
  VgTgAvatarTitle *self = VG_TG_AVATAR_TITLE (widget);
  int tw = 0, sw = 0;

  if (orientation == GTK_ORIENTATION_VERTICAL)
    {
      *minimum = *natural = 46;
      return;
    }
  gtk_widget_measure (self->title, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &tw, NULL, NULL);
  if (gtk_widget_get_visible (self->status))
    gtk_widget_measure (self->status, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &sw, NULL, NULL);
  *minimum = (int) ceil (AT_TEXT_X);
  *natural = (int) ceil (AT_TEXT_X + MAX (tw, sw) + AT_END);
}

static void
vg_tg_avatar_title_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgAvatarTitle *self = VG_TG_AVATAR_TITLE (widget);
  int w = (int) MAX (0, width - AT_TEXT_X - AT_END), h;
  gboolean status = gtk_widget_get_visible (self->status);

  place (self->avatar, AT_AVATAR_X, (height - AT_AVATAR) / 2, AT_AVATAR, AT_AVATAR, 0, 1);
  gtk_widget_measure (self->title, GTK_ORIENTATION_VERTICAL, -1, NULL, &h, NULL, NULL);
  /* alone, the title is centred */
  place (self->title, AT_TEXT_X, status ? AT_TITLE_Y : (height - h) / 2.0, w, h, 0, 1);
  if (status)
    {
      gtk_widget_measure (self->status, GTK_ORIENTATION_VERTICAL, -1, NULL, &h, NULL, NULL);
      place (self->status, AT_TEXT_X, AT_STATUS_Y, w, h, 0, 1);
    }
}

static void
vg_tg_avatar_title_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (vg_tg_avatar_title_parent_class)->dispose (object);
}

static void
vg_tg_avatar_title_class_init (VgTgAvatarTitleClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_avatar_title_dispose;
  widget_class->measure = vg_tg_avatar_title_measure;
  widget_class->size_allocate = vg_tg_avatar_title_size_allocate;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-avatar-title");
}

static void
vg_tg_avatar_title_init (VgTgAvatarTitle *self)
{
}

GtkWidget *
vg_tg_avatar_title_new (GtkWidget *avatar)
{
  VgTgAvatarTitle *self = g_object_new (VG_TYPE_TG_AVATAR_TITLE, NULL);

  gtk_widget_add_css_class (GTK_WIDGET (self), "tg-avatar-title");
  self->avatar = avatar;
  gtk_widget_set_parent (avatar, GTK_WIDGET (self));
  self->title = g_object_new (VG_TYPE_TG_AB_TEXT, NULL);
  ab_text_set_font (VG_TG_AB_TEXT (self->title), 17.5, 500);
  gtk_widget_add_css_class (self->title, "tg-ab-title");
  gtk_widget_set_parent (self->title, GTK_WIDGET (self));
  self->status = g_object_new (VG_TYPE_TG_AB_TEXT, NULL);
  ab_text_set_font (VG_TG_AB_TEXT (self->status), 13.5, 400);
  gtk_widget_add_css_class (self->status, "tg-ab-subtitle");
  gtk_widget_set_parent (self->status, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

void
vg_tg_avatar_title_set (GtkWidget *widget, const char *title, const char *status, gboolean accent)
{
  VgTgAvatarTitle *self = VG_TG_AVATAR_TITLE (widget);

  ab_text_set_text (VG_TG_AB_TEXT (self->title), title);
  ab_text_set_text (VG_TG_AB_TEXT (self->status), status);
  gtk_widget_set_visible (self->status, status && *status);
  if (accent)
    gtk_widget_add_css_class (self->status, "tg-accent");
  else
    gtk_widget_remove_css_class (self->status, "tg-accent");
  gtk_widget_queue_resize (widget);
  /* the bar's pills follow the title's width */
  if (gtk_widget_get_parent (widget))
    gtk_widget_queue_allocate (gtk_widget_get_parent (widget));
}

/* ---- BackDrawable(false), at rest: an arrow ---- */

#define VG_TYPE_TG_BACK_ICON (vg_tg_back_icon_get_type ())
G_DECLARE_FINAL_TYPE (VgTgBackIcon, vg_tg_back_icon, VG, TG_BACK_ICON, GtkWidget)

struct _VgTgBackIcon {
  GtkWidget parent;
};

G_DEFINE_FINAL_TYPE (VgTgBackIcon, vg_tg_back_icon, GTK_TYPE_WIDGET)

static void
vg_tg_back_icon_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 24;
}

static void
vg_tg_back_icon_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GskPathBuilder *builder = gsk_path_builder_new ();
  GskStroke *stroke = gsk_stroke_new (2);
  GskPath *path;
  GdkRGBA color;

  gtk_widget_get_color (widget, &color);
  /* centred, 0.66 dp to the left; the shaft -6.75 .. 8 less half the stroke, the head's sides from (-7.25, ±0.25)
   * to (0, ±(7 - stroke / 4)). The square's centre is 27.5 dp in (1 dp padding, then 53 / 2): the icon sits at 15,
   * so the other half dp is here */
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (12 + 0.5 - 0.66, 12));
  gsk_path_builder_move_to (builder, -6.75, 0);
  gsk_path_builder_line_to (builder, 8 - 1, 0);
  gsk_path_builder_move_to (builder, -7.25, 0.25);
  gsk_path_builder_line_to (builder, 0, -6.5);
  gsk_path_builder_move_to (builder, -7.25, -0.25);
  gsk_path_builder_line_to (builder, 0, 6.5);
  path = gsk_path_builder_free_to_path (builder);
  gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
  gtk_snapshot_append_stroke (snapshot, path, stroke, &color);
  gtk_snapshot_restore (snapshot);
  gsk_path_unref (path);
  gsk_stroke_free (stroke);
}

static void
vg_tg_back_icon_class_init (VgTgBackIconClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->measure = vg_tg_back_icon_measure;
  widget_class->snapshot = vg_tg_back_icon_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-back-icon");
}

static void
vg_tg_back_icon_init (VgTgBackIcon *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

/* ---- the bar ---- */

struct _VgTgActionBar {
  GtkWidget  parent;
  GtkWidget *back;
  GtkWidget *title[2];        /* [0] shown; [1] the text going away in a swap */
  GtkWidget *subtitle;
  GPtrArray *items;           /* GtkWidget */
  gboolean   main;
  gboolean   simple;          /* SimpleActionBar's: the title centred, 17 Medium (Telegram's bold) */
  char      *title_text, *overlay;
  VgTgAnim  *swap;
  double     swap_f;          /* 1: no swap under way */
  gboolean   glass;
  GtkWidget *pill[3];         /* glass: back's, the title's, the menu's */
  GtkWidget *custom;          /* glass: in place of the title (the chat's avatar, name and status) */
  double     titles_alpha;    /* SimpleActionBar.setTitlesAlpha */
  GtkWidget *done;            /* SimpleActionBarDoneButton, or NULL */
};

G_DEFINE_FINAL_TYPE (VgTgActionBar, vg_tg_action_bar, GTK_TYPE_WIDGET)

enum { SIG_BACK, N_SIGNALS };
static guint signals[N_SIGNALS];

/* an item's showing: f 0..1 */
typedef struct {
  VgTgAnim *anim;
  double    f;
  gboolean  shown;
  double    from;             /* the scale it grows from: 0.4, the done button's 0.6 */
} Item;

static Item *
item_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-tg-ab-item");
}

static void
item_free (gpointer data)
{
  Item *item = data;

  g_clear_pointer (&item->anim, vg_tg_anim_free);
  g_free (item);
}

static gboolean
has_subtitle (VgTgActionBar *self)
{
  return gtk_widget_get_visible (self->subtitle);
}

static void
update_fonts (VgTgActionBar *self)
{
  gboolean sub = has_subtitle (self);
  gboolean title = *ab_text_get_text (VG_TG_AB_TEXT (self->title[0])) != '\0';

  for (int i = 0; i < 2; i++)
    if (self->simple)
      ab_text_set_font (VG_TG_AB_TEXT (self->title[i]), 17, 500);
    else
      ab_text_set_font (VG_TG_AB_TEXT (self->title[i]), sub && title ? 18 : 20, 500);
  ab_text_set_font (VG_TG_AB_TEXT (self->subtitle), title ? 14 : 16, 400);
}

static double
menu_width (VgTgActionBar *self)
{
  double w = 0;

  for (guint i = 0; i < self->items->len; i++)
    if (gtk_widget_get_visible (self->items->pdata[i]))
      w += ITEM_WIDTH;
  return w;
}

static int
visible_items (VgTgActionBar *self)
{
  int n = 0;

  for (guint i = 0; i < self->items->len; i++)
    n += gtk_widget_get_visible (self->items->pdata[i]);
  return n;
}

/* glass: the menu's pill's width (ActionBarMenu.getItemsWidth less 2 dp), 0 without items */
static double
glass_menu_width (VgTgActionBar *self)
{
  int n = visible_items (self);

  return n ? GLASS_S + (n - 1) * GLASS_PITCH : 0;
}

/* SimpleActionBarDoneButton.getButtonWidth: the text + 32 dp, at least 46 */
static int
done_width (VgTgActionBar *self)
{
  int nat = 0;

  gtk_widget_measure (vibeos_pressable_get_child (VIBEOS_PRESSABLE (self->done)), GTK_ORIENTATION_HORIZONTAL, -1, NULL,
                      &nat, NULL, NULL);
  return MAX ((int) GLASS_S, nat + (int) (2 * DONE_PAD));
}

static void
vg_tg_action_bar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                          int *minimum_baseline, int *natural_baseline)
{
  VgTgActionBar *self = VG_TG_ACTION_BAR (widget);

  if (self->glass && orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = (int) ceil (2 * (GLASS_S + 2 * GLASS_P) + glass_menu_width (self));
  else if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = (int) ceil ((gtk_widget_get_visible (self->back) ? BACK_SIZE : TITLE_X) + menu_width (self));
  else
    *minimum = *natural = (int) HEIGHT;
}

static void
place (GtkWidget *child, double x, double y, int w, int h, double dy, double scale)
{
  GskTransform *t = gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y + dy));

  if (scale != 1)
    {
      t = gsk_transform_translate (t, &GRAPHENE_POINT_INIT (w / 2.0, h / 2.0));
      t = gsk_transform_scale (t, scale, scale);
      t = gsk_transform_translate (t, &GRAPHENE_POINT_INIT (-w / 2.0, -h / 2.0));
    }
  gtk_widget_allocate (child, w, h, -1, t);
}

/* glass (ActionBar.onDraw's pills, 2484-2543): back's at 6, the menu's at the end, the title's between them as wide
 * as its content, centred */
static void
glass_allocate (VgTgActionBar *self, int width)
{
  double top = (HEIGHT - GLASS_S) / 2, mw = glass_menu_width (self), left, right, w;
  int n = visible_items (self), k = 0, nat = 0;
  gboolean back = gtk_widget_get_visible (self->back);

  gtk_widget_set_child_visible (self->pill[0], back);
  if (back)
    {
      place (self->pill[0], GLASS_P, top, GLASS_S, GLASS_S, 0, 1);
      /* the arrow at the pill's centre (backButtonImageView.setTranslationX (2 dp)) */
      place (self->back, GLASS_P + GLASS_S / 2 - BACK_SIZE / 2, top + GLASS_S / 2 - BACK_SIZE / 2, BACK_SIZE,
             BACK_SIZE, 0, 1);
    }
  gtk_widget_set_child_visible (self->pill[2], n > 0);
  if (n)
    place (self->pill[2], width - GLASS_P - mw, top, (int) mw, GLASS_S, 0, 1);
  for (guint i = 0; i < self->items->len; i++)
    {
      GtkWidget *item = self->items->pdata[i];
      double cx;

      if (!gtk_widget_get_visible (item))
        continue;
      cx = width - GLASS_P - GLASS_S / 2 - (n - 1 - k++) * GLASS_PITCH;
      place (item, cx - ITEM_WIDTH / 2, 0, ITEM_WIDTH, HEIGHT, 0, 1);
    }
  /* the bounds Telegram centres (with their 6 dp padding): from back's pill's end to the menu's */
  left = GLASS_S + GLASS_P;
  right = width - (n ? mw + GLASS_P : GLASS_S + GLASS_P);
  if (self->custom && gtk_widget_get_visible (self->custom))
    gtk_widget_measure (self->custom, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &nat, NULL, NULL);
  w = MIN (right - left, nat + 2 * GLASS_P);
  left = round ((right + left - w) / 2);
  gtk_widget_set_child_visible (self->pill[1], self->custom != NULL && w > 2 * GLASS_P);
  if (self->custom)
    {
      gtk_widget_set_child_visible (self->custom, w > 2 * GLASS_P);
      if (w > 2 * GLASS_P)
        {
          place (self->pill[1], left + GLASS_P, top, (int) (w - 2 * GLASS_P), GLASS_S, 0, 1);
          place (self->custom, left + GLASS_P, top, (int) (w - 2 * GLASS_P), GLASS_S, 0, 1);
        }
    }
}

static void
vg_tg_action_bar_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgTgActionBar *self = VG_TG_ACTION_BAR (widget);
  double text_left, menu_w = menu_width (self), x, avail, f = self->swap_f;
  gboolean sub = has_subtitle (self);
  int th, nat;

  if (self->glass)
    {
      glass_allocate (self, width);
      return;
    }
  if (gtk_widget_get_visible (self->back))
    {
      gtk_widget_allocate (self->back, BACK_SIZE, BACK_SIZE, -1, NULL);
      text_left = TITLE_BACK_X;
    }
  else
    text_left = TITLE_X;
  if (self->main)
    text_left += MAIN_TITLE_DX;

  x = width + (self->main ? MAIN_MENU_DX : 0);
  for (int i = (int) self->items->len - 1; i >= 0; i--)
    {
      GtkWidget *item = self->items->pdata[i];

      if (!gtk_widget_get_visible (item))
        continue;
      x -= ITEM_WIDTH;
      place (item, x, 0, ITEM_WIDTH, HEIGHT, 0, 1);
    }

  /* the done button 6 dp from the end, 5 down; the title keeps clear of it while it is to show */
  if (self->done)
    {
      int w = done_width (self);

      if (gtk_widget_get_visible (self->done))
        place (self->done, width - GLASS_P - w, (HEIGHT - GLASS_S) / 2, w, (int) GLASS_S, 0, 1);
      if (item_of (self->done)->shown)
        menu_w += w + GLASS_P;
    }

  /* the title: what is left once the menu and 16 dp are taken; SimpleActionBar's centred between insets of
   * max (64 dp with the back arrow, else 18; the menu + 18) */
  avail = MAX (0, width - menu_w - 16 - text_left);
  if (self->simple)
    {
      double inset = MAX (gtk_widget_get_visible (self->back) ? 64 : 18, menu_w + 18);

      avail = MAX (0, width - 2 * inset);
    }
  for (int i = 0; i < 2; i++)
    {
      GtkWidget *title = self->title[i];
      double y, dy, scale = 1;

      if (!gtk_widget_get_visible (title))
        continue;
      gtk_widget_measure (title, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &nat, NULL, NULL);
      gtk_widget_measure (title, GTK_ORIENTATION_VERTICAL, -1, NULL, &th, NULL, NULL);
      y = sub ? (HEIGHT / 2 - th) / 2 + 2 + 3 : (HEIGHT - th) / 2;
      if (i == 0)
        dy = -SWAP_DY * (1 - f);
      else if (sub)
        dy = 0, scale = 1 - 0.3 * f;
      else
        dy = SWAP_DY * f;
      gtk_widget_set_opacity (title, (i == 0 ? f : 1 - f) * self->titles_alpha);
      place (title, self->simple ? (width - MIN (nat, avail)) / 2 : text_left, y, (int) MIN (nat, avail), th, dy,
             scale);
    }
  if (sub)
    {
      gtk_widget_measure (self->subtitle, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &nat, NULL, NULL);
      gtk_widget_measure (self->subtitle, GTK_ORIENTATION_VERTICAL, -1, NULL, &th, NULL, NULL);
      gtk_widget_set_opacity (self->subtitle, self->titles_alpha);
      place (self->subtitle, text_left, HEIGHT / 2 + (HEIGHT / 2 - th) / 2 - 2, (int) MIN (nat, avail), th, 0, 1);
    }
}

/* ---- the title and its swap ---- */

static const char *
shown_text (VgTgActionBar *self)
{
  return self->overlay ? self->overlay : self->title_text ? self->title_text : "";
}

static gboolean
animations_on (GtkWidget *widget)
{
  gboolean enabled = TRUE;

  g_object_get (gtk_widget_get_settings (widget), "gtk-enable-animations", &enabled, NULL);
  return enabled && gtk_widget_get_mapped (widget);
}

static void
on_swap (VgTgAnim *anim, double value, gpointer data)
{
  VgTgActionBar *self = data;

  self->swap_f = value;
  if (value >= 1)
    gtk_widget_set_visible (self->title[1], FALSE);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
show_text (VgTgActionBar *self, gboolean animate)
{
  const char *text = shown_text (self);
  const char *now = ab_text_get_text (VG_TG_AB_TEXT (self->title[0]));

  if (g_strcmp0 (text, now) == 0)
    return;
  if (animate && *now && animations_on (GTK_WIDGET (self)))
    {
      ab_text_set_text (VG_TG_AB_TEXT (self->title[1]), now);
      gtk_widget_set_visible (self->title[1], TRUE);
      ab_text_set_text (VG_TG_AB_TEXT (self->title[0]), text);
      self->swap_f = 0;
      vg_tg_anim_start (self->swap, 0, 1, SWAP_MS, 0, VG_TG_ACCELERATE_DECELERATE);
    }
  else
    {
      vg_tg_anim_stop (self->swap);
      self->swap_f = 1;
      gtk_widget_set_visible (self->title[1], FALSE);
      ab_text_set_text (VG_TG_AB_TEXT (self->title[0]), text);
    }
  update_fonts (self);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_tg_action_bar_set_title (VgTgActionBar *self, const char *title)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  g_free (self->title_text);
  self->title_text = g_strdup (title);
  show_text (self, FALSE);
}

const char *
vg_tg_action_bar_get_title (VgTgActionBar *self)
{
  g_return_val_if_fail (VG_IS_TG_ACTION_BAR (self), NULL);
  return self->title_text;
}

void
vg_tg_action_bar_set_overlay (VgTgActionBar *self, const char *text)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  if (g_strcmp0 (self->overlay, text) == 0)
    return;
  g_free (self->overlay);
  self->overlay = text && *text ? g_strdup (text) : NULL;
  show_text (self, TRUE);
}

void
vg_tg_action_bar_set_subtitle (VgTgActionBar *self, const char *subtitle)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  ab_text_set_text (VG_TG_AB_TEXT (self->subtitle), subtitle);
  gtk_widget_set_visible (self->subtitle, subtitle && *subtitle);
  update_fonts (self);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

/* ---- back and the items ---- */

static void
on_back_clicked (GtkWidget *button, VgTgActionBar *self)
{
  g_signal_emit (self, signals[SIG_BACK], 0);
}

void
vg_tg_action_bar_set_back (VgTgActionBar *self, gboolean back)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  gtk_widget_set_visible (self->back, back);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

GtkWidget *
vg_tg_action_bar_get_back (VgTgActionBar *self)
{
  g_return_val_if_fail (VG_IS_TG_ACTION_BAR (self), NULL);
  return self->back;
}

void
vg_tg_action_bar_set_simple (VgTgActionBar *self, gboolean simple)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  self->simple = simple;
  update_fonts (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vg_tg_action_bar_set_titles_alpha (VgTgActionBar *self, double alpha)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  self->titles_alpha = CLAMP (alpha, 0, 1);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_tg_action_bar_set_main (VgTgActionBar *self, gboolean main)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  self->main = main;
  if (main)
    gtk_widget_add_css_class (GTK_WIDGET (self), "tg-main");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (self), "tg-main");
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_tg_action_bar_set_glass (VgTgActionBar *self, GtkWidget *custom)
{
  static const char *names[3] = { "tg-header-pill-back", "tg-header-pill-title", "tg-header-pill-menu" };

  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  g_return_if_fail (!self->glass);
  self->glass = TRUE;
  gtk_widget_add_css_class (GTK_WIDGET (self), "tg-glass-mode");
  /* drawn first: under the arrow, the items and the title */
  for (int i = 2; i >= 0; i--)
    {
      self->pill[i] = gtk_label_new (NULL);   /* a plain node CSS draws: background, rims and shadow */
      gtk_widget_add_css_class (self->pill[i], "tg-glass");
      gtk_widget_add_css_class (self->pill[i], "vibeos-card");
      gtk_widget_add_css_class (self->pill[i], "tg-header-pill");
      gtk_widget_add_css_class (self->pill[i], names[i]);
      gtk_widget_set_can_target (self->pill[i], FALSE);
      gtk_widget_insert_after (self->pill[i], GTK_WIDGET (self), NULL);
    }
  for (int i = 0; i < 2; i++)
    gtk_widget_set_child_visible (self->title[i], FALSE);
  gtk_widget_set_child_visible (self->subtitle, FALSE);
  if (custom)
    {
      self->custom = custom;
      gtk_widget_insert_before (custom, GTK_WIDGET (self), self->back);
    }
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
set_ripple (GtkWidget *pressable)
{
  GdkRGBA selector = vg_tg_color (VG_TG_ACTION_BAR_DEFAULT_SELECTOR);

  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (pressable), VIBEOS_RIPPLE_CIRCLE, RIPPLE);
  vibeos_pressable_set_ripple_color (VIBEOS_PRESSABLE (pressable), &selector);
}

static void
on_restyle (VgTgActionBar *self)
{
  set_ripple (self->back);
  for (guint i = 0; i < self->items->len; i++)
    set_ripple (self->items->pdata[i]);
}

static gboolean
is_theme_icon (const char *icon)
{
  return g_str_has_suffix (icon, "-symbolic") || g_str_has_prefix (icon, "vg-") || g_str_has_prefix (icon, "vibeos-");
}

GtkWidget *
vg_tg_action_bar_add_item (VgTgActionBar *self, const char *icon, const char *label)
{
  GtkWidget *image, *item;
  Item *state = g_new0 (Item, 1);

  g_return_val_if_fail (VG_IS_TG_ACTION_BAR (self), NULL);
  if (is_theme_icon (icon))
    {
      image = gtk_image_new_from_icon_name (icon);
      gtk_image_set_pixel_size (GTK_IMAGE (image), 24);
    }
  else
    image = vg_tg_icon_image (icon, 24);
  gtk_widget_set_halign (image, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (image, GTK_ALIGN_CENTER);
  item = vibeos_pressable_new (image);
  gtk_widget_add_css_class (item, "tg-ab-item");
  gtk_widget_set_size_request (item, ITEM_WIDTH, HEIGHT);
  set_ripple (item);
  gtk_accessible_update_property (GTK_ACCESSIBLE (item), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (item, label);
  state->shown = TRUE;
  state->f = 1;
  state->from = 0.4;
  g_object_set_data_full (G_OBJECT (item), "vg-tg-ab-item", state, item_free);
  gtk_widget_set_parent (item, GTK_WIDGET (self));
  g_ptr_array_add (self->items, item);
  gtk_widget_queue_resize (GTK_WIDGET (self));
  return item;
}

static void
item_apply (GtkWidget *widget, Item *item)
{
  gtk_widget_set_visible (widget, item->f > 0);
  gtk_widget_set_opacity (widget, item->f);
  vibeos_pressable_set_scale (VIBEOS_PRESSABLE (widget), item->from + (1 - item->from) * item->f);
}

static void
on_item_anim (VgTgAnim *anim, double value, gpointer data)
{
  GtkWidget *widget = data;
  Item *item = item_of (widget);

  item->f = value;
  item_apply (widget, item);
}

void
vg_tg_action_bar_set_item_shown (VgTgActionBar *self, GtkWidget *widget, gboolean shown, gboolean animate)
{
  Item *item;

  g_return_if_fail (VG_IS_TG_ACTION_BAR (self));
  item = item_of (widget);
  g_return_if_fail (item != NULL);
  if (item->shown == shown)
    return;
  item->shown = shown;
  if (!item->anim)
    item->anim = vg_tg_anim_new (widget, on_item_anim, widget);
  if (animate && animations_on (GTK_WIDGET (self)))
    {
      /* shown again: in the row at once, growing from 0.4 */
      gtk_widget_set_visible (widget, TRUE);
      vg_tg_anim_start (item->anim, item->f, shown ? 1 : 0, widget == self->done ? DONE_MS : ITEM_MS, 0,
                        VG_TG_EASE_OUT_QUINT);
    }
  else
    {
      vg_tg_anim_stop (item->anim);
      item->f = shown ? 1 : 0;
      item_apply (widget, item);
    }
}

GtkWidget *
vg_tg_action_bar_add_done (VgTgActionBar *self, const char *text)
{
  GtkWidget *label;
  Item *state = g_new0 (Item, 1);

  g_return_val_if_fail (VG_IS_TG_ACTION_BAR (self), NULL);
  g_return_val_if_fail (self->done == NULL, self->done);
  label = gtk_label_new (text);
  gtk_widget_add_css_class (label, "tg-ab-done-text");
  gtk_widget_set_halign (label, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (label, GTK_ALIGN_CENTER);
  self->done = vibeos_pressable_new (label);
  /* the glass under it (createButtonsGlass: radius 23), its ripple the bar's items' (createRadSelectorDrawable 23) */
  for (const char **c = (const char *[]) { "tg-ab-done", "tg-glass", "vibeos-card", "tg-header-pill", NULL }; *c; c++)
    gtk_widget_add_css_class (self->done, *c);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->done), VIBEOS_RIPPLE_BOUNDED, GLASS_S / 2);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->done), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
  /* hidden until active: a glass button appears and disappears */
  state->from = 0.6;
  g_object_set_data_full (G_OBJECT (self->done), "vg-tg-ab-item", state, item_free);
  item_apply (self->done, state);
  gtk_widget_set_parent (self->done, GTK_WIDGET (self));
  gtk_widget_queue_resize (GTK_WIDGET (self));
  return self->done;
}

void
vg_tg_action_bar_set_done_active (VgTgActionBar *self, gboolean active, gboolean animate)
{
  g_return_if_fail (VG_IS_TG_ACTION_BAR (self) && self->done);
  vg_tg_action_bar_set_item_shown (self, self->done, active, animate);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

gboolean
vg_tg_action_bar_get_done_active (VgTgActionBar *self)
{
  g_return_val_if_fail (VG_IS_TG_ACTION_BAR (self), FALSE);
  return self->done && item_of (self->done)->shown;
}

/* ---- the object ---- */

static void
vg_tg_action_bar_dispose (GObject *object)
{
  VgTgActionBar *self = VG_TG_ACTION_BAR (object);
  GtkWidget *child;

  g_clear_pointer (&self->swap, vg_tg_anim_free);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (child);
  g_clear_pointer (&self->items, g_ptr_array_unref);
  G_OBJECT_CLASS (vg_tg_action_bar_parent_class)->dispose (object);
}

static void
vg_tg_action_bar_finalize (GObject *object)
{
  VgTgActionBar *self = VG_TG_ACTION_BAR (object);

  g_free (self->title_text);
  g_free (self->overlay);
  G_OBJECT_CLASS (vg_tg_action_bar_parent_class)->finalize (object);
}

static void
vg_tg_action_bar_class_init (VgTgActionBarClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_tg_action_bar_dispose;
  G_OBJECT_CLASS (klass)->finalize = vg_tg_action_bar_finalize;
  widget_class->measure = vg_tg_action_bar_measure;
  widget_class->size_allocate = vg_tg_action_bar_size_allocate;
  signals[SIG_BACK] = g_signal_new ("back", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                    G_TYPE_NONE, 0);
  gtk_widget_class_set_css_name (widget_class, "vg-tg-action-bar");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_TOOLBAR);
}

static void
vg_tg_action_bar_init (VgTgActionBar *self)
{
  GtkWidget *icon = g_object_new (VG_TYPE_TG_BACK_ICON, NULL);

  gtk_widget_add_css_class (GTK_WIDGET (self), "tg-action-bar");
  self->items = g_ptr_array_new ();
  self->swap_f = 1;
  self->titles_alpha = 1;
  self->swap = vg_tg_anim_new (GTK_WIDGET (self), on_swap, self);

  /* the arrow centred in the square less its 1 dp left padding (ScaleType CENTER) */
  gtk_widget_set_halign (icon, GTK_ALIGN_START);
  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_start (icon, 15);
  self->back = vibeos_pressable_new (icon);
  gtk_widget_add_css_class (self->back, "tg-ab-back");
  set_ripple (self->back);
  /* "Back", in libvibeos's words: the name the shell's back gesture looks for */
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  g_dgettext ("libvibeos-1", "Back"), -1);
  g_signal_connect (self->back, "clicked", G_CALLBACK (on_back_clicked), self);
  gtk_widget_set_visible (self->back, FALSE);
  gtk_widget_set_parent (self->back, GTK_WIDGET (self));

  for (int i = 0; i < 2; i++)
    {
      self->title[i] = g_object_new (VG_TYPE_TG_AB_TEXT, NULL);
      gtk_widget_add_css_class (self->title[i], "tg-ab-title");
      gtk_widget_set_parent (self->title[i], GTK_WIDGET (self));
    }
  gtk_widget_set_visible (self->title[1], FALSE);
  self->subtitle = g_object_new (VG_TYPE_TG_AB_TEXT, NULL);
  gtk_widget_add_css_class (self->subtitle, "tg-ab-subtitle");
  gtk_widget_set_visible (self->subtitle, FALSE);
  gtk_widget_set_parent (self->subtitle, GTK_WIDGET (self));
  update_fonts (self);
  g_signal_connect_object (vibeos_theme_get_default (), "changed", G_CALLBACK (on_restyle), self,
                           G_CONNECT_SWAPPED);
}

GtkWidget *
vg_tg_action_bar_new (const char *title)
{
  GtkWidget *self = g_object_new (VG_TYPE_TG_ACTION_BAR, NULL);

  vg_tg_action_bar_set_title (VG_TG_ACTION_BAR (self), title);
  return self;
}

/* ---- header_shadow ---- */

#define VG_TYPE_TG_SHADOW (vg_tg_shadow_get_type ())
G_DECLARE_FINAL_TYPE (VgTgShadow, vg_tg_shadow, VG, TG_SHADOW, GtkWidget)

struct _VgTgShadow {
  GtkWidget parent;
  double    alpha;
};

G_DEFINE_FINAL_TYPE (VgTgShadow, vg_tg_shadow, GTK_TYPE_WIDGET)

static void
vg_tg_shadow_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = orientation == GTK_ORIENTATION_VERTICAL ? VG_TG_HEADER_SHADOW : 0;
}

static void
vg_tg_shadow_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgTgShadow *self = VG_TG_SHADOW (widget);
  /* header_shadow.webp's rows (xxhdpi, 9 px = 3 dp): 32, 32, 18, 18, 4, 18, 4, 4, 4 of 255 */
  GskColorStop stops[] = {
    { 0, { 0, 0, 0, 0.1255f } },
    { 0.222f, { 0, 0, 0, 0.1255f } },
    { 0.333f, { 0, 0, 0, 0.0706f } },
    { 0.611f, { 0, 0, 0, 0.0400f } },
    { 1, { 0, 0, 0, 0.0157f } },
  };
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);

  if (self->alpha <= 0)
    return;
  for (guint i = 0; i < G_N_ELEMENTS (stops); i++)
    stops[i].color.alpha *= self->alpha;
  gtk_snapshot_append_linear_gradient (snapshot, &GRAPHENE_RECT_INIT (0, 0, w, h), &GRAPHENE_POINT_INIT (0, 0),
                                       &GRAPHENE_POINT_INIT (0, h), stops, G_N_ELEMENTS (stops));
}

static void
vg_tg_shadow_class_init (VgTgShadowClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->measure = vg_tg_shadow_measure;
  widget_class->snapshot = vg_tg_shadow_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-tg-header-shadow");
}

static void
vg_tg_shadow_init (VgTgShadow *self)
{
  self->alpha = 1;
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
  gtk_widget_set_valign (GTK_WIDGET (self), GTK_ALIGN_START);
}

GtkWidget *
vg_tg_header_shadow_new (void)
{
  return g_object_new (VG_TYPE_TG_SHADOW, NULL);
}

void
vg_tg_header_shadow_set_alpha (GtkWidget *shadow, double alpha)
{
  VgTgShadow *self = VG_TG_SHADOW (shadow);

  if (self->alpha == alpha)
    return;
  self->alpha = alpha;
  gtk_widget_queue_draw (shadow);
}
