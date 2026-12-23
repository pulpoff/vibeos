/* Small shared widgets (nt-widgets.h). */
#include "nt-widgets.h"
#include "nt-thumbs.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

/* ---- the picture ---------------------------------------------------------------------------------------------- */

#define NT_TYPE_PICTURE (nt_picture_get_type ())
G_DECLARE_FINAL_TYPE (NtPicture, nt_picture, NT, PICTURE, GtkWidget)

struct _NtPicture {
  GtkWidget parent;
  char *path;
  double ratio;                 /* height / width */
  double max_ratio;
  int load_size;
  GdkTexture *texture;
  GCancellable *cancellable;
};

G_DEFINE_FINAL_TYPE (NtPicture, nt_picture, GTK_TYPE_WIDGET)

static void
nt_picture_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                    int *minimum_baseline, int *natural_baseline)
{
  NtPicture *self = NT_PICTURE (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = 0;
      *natural = 160;
    }
  else if (for_size < 0)
    {
      /* for no width in particular: any height (a row of pictures may be given less than a lone one asks) */
      *minimum = 0;
      *natural = (int) ceil (160 * MIN (self->ratio, self->max_ratio));
    }
  else
    *minimum = *natural = (int) ceil (for_size * MIN (self->ratio, self->max_ratio));
}

static GtkSizeRequestMode
nt_picture_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
nt_picture_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NtPicture *self = NT_PICTURE (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);

  if (!self->texture)
    {
      GdkRGBA fill = vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.06f);

      gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, (float) w, (float) h));
      return;
    }
  {
    /* cover: the picture fills the box, its middle kept */
    double tw = gdk_texture_get_width (self->texture), th = gdk_texture_get_height (self->texture);
    double scale = MAX (w / tw, h / th);
    double dw = tw * scale, dh = th * scale;

    gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, (float) w, (float) h));
    gtk_snapshot_append_scaled_texture (snapshot, self->texture, GSK_SCALING_FILTER_TRILINEAR,
                                        &GRAPHENE_RECT_INIT ((float) ((w - dw) / 2), (float) ((h - dh) / 2),
                                                             (float) dw, (float) dh));
    gtk_snapshot_pop (snapshot);
  }
}

static void
on_texture (GdkTexture *texture, gpointer data)
{
  NtPicture *self = data;

  g_set_object (&self->texture, texture);
  if (texture)
    {
      double r = (double) gdk_texture_get_height (texture) / MAX (1, gdk_texture_get_width (texture));

      if (fabs (r - self->ratio) > 0.01)
        {
          self->ratio = r;
          gtk_widget_queue_resize (GTK_WIDGET (self));
        }
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
load (NtPicture *self)
{
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  nt_thumb_load (self->path, self->load_size, self->cancellable, on_texture, self);
}

static void
nt_picture_dispose (GObject *object)
{
  NtPicture *self = NT_PICTURE (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->texture);
  g_clear_pointer (&self->path, g_free);
  G_OBJECT_CLASS (nt_picture_parent_class)->dispose (object);
}

static void
nt_picture_class_init (NtPictureClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = nt_picture_dispose;
  widget_class->measure = nt_picture_measure;
  widget_class->get_request_mode = nt_picture_request_mode;
  widget_class->snapshot = nt_picture_snapshot;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_IMG);
}

static void
nt_picture_init (NtPicture *self)
{
  self->ratio = 0.75;
}

GtkWidget *
nt_picture_new (const char *path, int width, int height, double max_ratio, int load_size)
{
  NtPicture *self = g_object_new (NT_TYPE_PICTURE, NULL);

  self->path = g_strdup (path);
  if (width > 0 && height > 0)
    self->ratio = (double) height / width;
  self->max_ratio = max_ratio > 0 ? max_ratio : 1.5;
  self->load_size = load_size;
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  load (self);
  return GTK_WIDGET (self);
}

void
nt_picture_reload (GtkWidget *picture)
{
  NtPicture *self = NT_PICTURE (picture);

  nt_thumb_forget (self->path);
  load (self);
}

/* ---- labels, chips, buttons ----------------------------------------------------------------------------------- */

GtkWidget *
nt_label_new (const char *text, const char *css, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);
  g_auto(GStrv) classes = css ? g_strsplit (css, " ", -1) : NULL;

  for (guint i = 0; classes && classes[i]; i++)
    if (*classes[i])
      gtk_widget_add_css_class (label, classes[i]);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
    }
  return label;
}

/* a chip's or a tag's content: an icon (or none) and a text */
static GtkWidget *
chip_box_new (const char *icon_name, const char *text, gboolean struck)
{
  GtkWidget *chip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *label = gtk_label_new (NULL);

  if (icon_name)
    {
      GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);

      gtk_image_set_pixel_size (GTK_IMAGE (icon), 14);
      gtk_box_append (GTK_BOX (chip), icon);
    }
  if (struck)
    {
      g_autofree char *escaped = g_markup_escape_text (text, -1);
      g_autofree char *markup = g_strdup_printf ("<s>%s</s>", escaped);

      gtk_label_set_markup (GTK_LABEL (label), markup);
    }
  else
    gtk_label_set_text (GTK_LABEL (label), text);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars (GTK_LABEL (label), 18);
  gtk_box_append (GTK_BOX (chip), label);
  gtk_widget_set_valign (chip, GTK_ALIGN_CENTER);
  return chip;
}

GtkWidget *
nt_chip_new (const char *icon_name, const char *text, gboolean struck)
{
  GtkWidget *chip = chip_box_new (icon_name, text, struck);

  gtk_widget_add_css_class (chip, "vibeos-chip");
  gtk_widget_add_css_class (chip, "nt-chip");
  return chip;
}

GtkWidget *
nt_tag_new (const char *icon_name, const char *text, gboolean struck)
{
  GtkWidget *tag = chip_box_new (icon_name, text, struck);

  gtk_widget_add_css_class (tag, "nt-tag");
  return tag;
}

void
nt_icon_button_fit (GtkWidget *button)
{
  GtkWidget *image = vibeos_pressable_get_child (VIBEOS_PRESSABLE (button));
  const char *icon_name = GTK_IS_IMAGE (image) ? gtk_image_get_icon_name (GTK_IMAGE (image)) : NULL;

  if (icon_name && g_str_has_prefix (icon_name, "nt-fa-"))
    gtk_image_set_pixel_size (GTK_IMAGE (image), NT_FA_GLYPH);
}

GtkWidget *
nt_icon_button (const char *icon_name, const char *name)
{
  GtkWidget *button = vibeos_icon_button_new (icon_name);

  nt_icon_button_fit (button);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  gtk_widget_set_tooltip_text (button, name);
  return button;
}

GtkWidget *
nt_empty_new (const char *icon_name, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 20);
  GtkWidget *icon = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *label = nt_label_new (text, "nt-empty-text", TRUE);

  gtk_widget_add_css_class (box, "nt-empty");
  gtk_image_set_pixel_size (GTK_IMAGE (icon), 96);
  gtk_widget_add_css_class (icon, "nt-empty-icon");
  gtk_label_set_xalign (GTK_LABEL (label), 0.5);
  gtk_label_set_justify (GTK_LABEL (label), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), icon);
  gtk_box_append (GTK_BOX (box), label);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (box, TRUE);
  return box;
}

/* ---- the checkbox ---------------------------------------------------------------------------------------------- */

struct _NtCheck {
  GtkWidget parent;
  gboolean active, is_static, mixed;
  int size;
};

G_DEFINE_FINAL_TYPE (NtCheck, nt_check, GTK_TYPE_WIDGET)

static guint check_toggled;

static void
nt_check_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  NtCheck *self = NT_CHECK (widget);

  /* the box, in a finger's target unless it only shows */
  *minimum = *natural = self->is_static ? self->size : MAX (48, self->size);
}

static void
nt_check_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NtCheck *self = NT_CHECK (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  double s = self->size * 0.75, x = (w - s) / 2, y = (h - s) / 2, line = MAX (1.5, self->size / 12.0);
  GdkRGBA ink;
  GskRoundedRect box;
  float widths[4] = { (float) line, (float) line, (float) line, (float) line };
  GdkRGBA inks[4];

  gtk_widget_get_color (widget, &ink);
  if (self->active)
    ink.alpha *= 0.7f;
  for (int i = 0; i < 4; i++)
    inks[i] = ink;
  gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT ((float) x, (float) y, (float) s, (float) s),
                                   (float) (s * 0.14));
  if (self->mixed && !self->active)
    {
      GdkRGBA dash = ink;

      gtk_snapshot_append_color (snapshot, &dash, &GRAPHENE_RECT_INIT ((float) (x + s * 0.25), (float) (y + s / 2 - line / 2),
                                                                       (float) (s * 0.5), (float) line));
    }
  if (self->active)
    {
      cairo_t *cr = gtk_snapshot_append_cairo (snapshot, &GRAPHENE_RECT_INIT (0, 0, (float) w, (float) h));

      gdk_cairo_set_source_rgba (cr, &ink);
      cairo_set_line_width (cr, line * 1.2);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
      cairo_move_to (cr, x + s * 0.22, y + s * 0.52);
      cairo_line_to (cr, x + s * 0.42, y + s * 0.72);
      cairo_line_to (cr, x + s * 0.80, y + s * 0.30);
      cairo_stroke (cr);
      cairo_destroy (cr);
    }
  gtk_snapshot_append_border (snapshot, &box, widths, inks);
}

static void
on_check_click (GtkGestureClick *gesture, int n_press, double x, double y, NtCheck *self)
{
  if (self->is_static)
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  self->active = !self->active;
  self->mixed = FALSE;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_CHECKED,
                               self->active ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
  g_signal_emit (self, check_toggled, 0);
}

static void
nt_check_class_init (NtCheckClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  widget_class->measure = nt_check_measure;
  widget_class->snapshot = nt_check_snapshot;
  gtk_widget_class_set_css_name (widget_class, "nt-check");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_CHECKBOX);
  check_toggled = g_signal_new ("toggled", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                G_TYPE_NONE, 0);
}

static void
nt_check_init (NtCheck *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->size = 24;
  g_signal_connect (click, "released", G_CALLBACK (on_check_click), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
  /* a pressable round it leaves the tap to it */
  g_object_set_data (G_OBJECT (self), "vibeos-tappable", GINT_TO_POINTER (1));
}

GtkWidget *
nt_check_new (gboolean active, int size)
{
  NtCheck *self = g_object_new (NT_TYPE_CHECK, NULL);

  self->active = active;
  self->size = size;
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_CHECKED,
                               active ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
  return GTK_WIDGET (self);
}

void
nt_check_set_active (NtCheck *self, gboolean active)
{
  if (self->active == active)
    return;
  self->active = active;
  gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_CHECKED,
                               active ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
nt_check_get_active (NtCheck *self)
{
  return self->active;
}

void
nt_check_set_static (NtCheck *self, gboolean is_static)
{
  self->is_static = is_static;
  gtk_widget_set_can_target (GTK_WIDGET (self), !is_static);
  if (is_static)
    g_object_set_data (G_OBJECT (self), "vibeos-tappable", NULL);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
nt_check_set_mixed (NtCheck *self, gboolean mixed)
{
  self->mixed = mixed;
  if (mixed)
    gtk_accessible_update_state (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_STATE_CHECKED, GTK_ACCESSIBLE_TRISTATE_MIXED, -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* ---- NtWrap ------------------------------------------------------------------------------------------------------ */

struct _NtWrap {
  GtkWidget parent;
  int spacing;
};

G_DEFINE_FINAL_TYPE (NtWrap, nt_wrap, GTK_TYPE_WIDGET)

/* the children's lines in `width`, placed when `allocate`: the height they take */
static int
wrap_layout (NtWrap *self, int width, gboolean allocate)
{
  int x = 0, y = 0, line_h = 0;
  gboolean rtl = gtk_widget_get_direction (GTK_WIDGET (self)) == GTK_TEXT_DIR_RTL;

  for (GtkWidget *c = gtk_widget_get_first_child (GTK_WIDGET (self)); c; c = gtk_widget_get_next_sibling (c))
    {
      int min_w, nat_w, h;

      if (!gtk_widget_get_visible (c))
        continue;
      gtk_widget_measure (c, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w, NULL, NULL);
      nat_w = MIN (nat_w, MAX (width, min_w));
      if (x > 0 && x + nat_w > width)
        {
          y += line_h + self->spacing;
          x = 0;
          line_h = 0;
        }
      gtk_widget_measure (c, GTK_ORIENTATION_VERTICAL, nat_w, NULL, &h, NULL, NULL);
      if (allocate)
        {
          GtkAllocation a = { rtl ? width - x - nat_w : x, y, nat_w, h };

          gtk_widget_size_allocate (c, &a, -1);
        }
      x += nat_w + self->spacing;
      line_h = MAX (line_h, h);
    }
  return x > 0 || y > 0 ? y + line_h : 0;
}

static void
nt_wrap_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                 int *minimum_baseline, int *natural_baseline)
{
  NtWrap *self = NT_WRAP (widget);

  *minimum = *natural = 0;
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      int n = 0;

      for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
        {
          int min_w, nat_w;

          if (!gtk_widget_get_visible (c))
            continue;
          gtk_widget_measure (c, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w, NULL, NULL);
          *minimum = MAX (*minimum, min_w);
          *natural += nat_w + (n++ ? self->spacing : 0);
        }
      return;
    }
  if (for_size < 0)
    {
      int min_w, nat_w;

      nt_wrap_measure (widget, GTK_ORIENTATION_HORIZONTAL, -1, &min_w, &nat_w, NULL, NULL);
      for_size = nat_w;
    }
  *minimum = *natural = wrap_layout (self, for_size, FALSE);
}

static GtkSizeRequestMode
nt_wrap_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
nt_wrap_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  wrap_layout (NT_WRAP (widget), width, TRUE);
}

static void
nt_wrap_dispose (GObject *object)
{
  nt_wrap_remove_all (NT_WRAP (object));
  G_OBJECT_CLASS (nt_wrap_parent_class)->dispose (object);
}

static void
nt_wrap_class_init (NtWrapClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = nt_wrap_dispose;
  GTK_WIDGET_CLASS (klass)->measure = nt_wrap_measure;
  GTK_WIDGET_CLASS (klass)->get_request_mode = nt_wrap_get_request_mode;
  GTK_WIDGET_CLASS (klass)->size_allocate = nt_wrap_size_allocate;
}

static void
nt_wrap_init (NtWrap *self)
{
}

GtkWidget *
nt_wrap_new (int spacing)
{
  NtWrap *self = g_object_new (NT_TYPE_WRAP, NULL);

  self->spacing = spacing;
  return GTK_WIDGET (self);
}

void
nt_wrap_append (NtWrap *self, GtkWidget *child)
{
  gtk_widget_set_parent (child, GTK_WIDGET (self));
}

void
nt_wrap_remove_all (NtWrap *self)
{
  GtkWidget *c;

  while ((c = gtk_widget_get_first_child (GTK_WIDGET (self))))
    gtk_widget_unparent (c);
}

/* ---- NtTextView -------------------------------------------------------------------------------------------------- */

struct _NtTextView {
  GtkTextView parent;
  guint check_id;
  int width, height;            /* what it was last measured at: the width, and the height its text took */
};

G_DEFINE_FINAL_TYPE (NtTextView, nt_text_view, GTK_TYPE_TEXT_VIEW)

/* after GTK has laid the text out (its validation runs at a higher priority than the default idle): its height for
 * its width, and a new size asked for when that changed */
static void
text_check (gpointer data)
{
  NtTextView *self = data;
  int width = gtk_widget_get_width (GTK_WIDGET (self)), min, nat;

  self->check_id = 0;
  if (width <= 0)
    return;
  gtk_widget_measure (GTK_WIDGET (self), GTK_ORIENTATION_VERTICAL, width, &min, &nat, NULL, NULL);
  if (width == self->width && nat == self->height)
    return;
  self->width = width;
  self->height = nat;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
text_queue_check (NtTextView *self)
{
  if (!self->check_id)
    self->check_id = g_idle_add_once (text_check, self);
}

static void
nt_text_view_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GTK_WIDGET_CLASS (nt_text_view_parent_class)->size_allocate (widget, width, height, baseline);
  text_queue_check (NT_TEXT_VIEW (widget));
}

static void
nt_text_view_dispose (GObject *object)
{
  g_clear_handle_id (&NT_TEXT_VIEW (object)->check_id, g_source_remove);
  G_OBJECT_CLASS (nt_text_view_parent_class)->dispose (object);
}

static void
nt_text_view_class_init (NtTextViewClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = nt_text_view_dispose;
  GTK_WIDGET_CLASS (klass)->size_allocate = nt_text_view_size_allocate;
}

static void
nt_text_view_init (NtTextView *self)
{
  self->width = self->height = -1;
  g_signal_connect_swapped (gtk_text_view_get_buffer (GTK_TEXT_VIEW (self)), "changed",
                            G_CALLBACK (text_queue_check), self);
}

GtkWidget *
nt_text_view_new (void)
{
  return g_object_new (NT_TYPE_TEXT_VIEW, NULL);
}
