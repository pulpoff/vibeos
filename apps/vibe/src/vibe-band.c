/* vibe-band: see vibe-band.h. */
#include "vibe-band.h"

#include <vibeos.h>

struct _VibeBand
{
  GtkWidget parent;
  GtkWidget *box, *shape, *word, *line2;
  VibeBandColour colour;
};

G_DEFINE_FINAL_TYPE (VibeBand, vibe_band, GTK_TYPE_WIDGET)

/* ui-r3-settings.md §3.2: black text on each reaches 6.6:1 at the least (red) */
static const char *const FILLS[VIBE_BAND_N] = {
  [VIBE_BAND_NEUTRAL] = NULL,
  [VIBE_BAND_LISTENING] = "#00E5FF",
  [VIBE_BAND_WORKING] = "#BDBDBD",
  [VIBE_BAND_SPEAKING] = "#B388FF",
  [VIBE_BAND_DONE] = "#00E676",
  [VIBE_BAND_NOT_DONE] = "#FF5252",
  [VIBE_BAND_WAITING] = "#FFFFFF",
  [VIBE_BAND_CALLS] = "#FFD600",
  [VIBE_BAND_MESSAGES] = "#FF9100",
  [VIBE_BAND_TIME] = "#FF80AB",
};

gboolean
vibe_band_colour_rgba (VibeBandColour colour, GdkRGBA *rgba)
{
  if (colour >= VIBE_BAND_N || !FILLS[colour])
    return FALSE;
  return gdk_rgba_parse (rgba, FILLS[colour]);
}

static void
vibe_band_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VibeBand *self = VIBE_BAND (widget);
  int width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  GdkRGBA fill;

  if (vibe_band_colour_rgba (self->colour, &fill))
    {
      /* the fill, and a 3 dp black outline that keeps the light fills apart from a light page (1.05:1 for white) */
      GskRoundedRect box;
      float outline = 3;

      gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (0, 0, width, height), 0);
      gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, width, height));
      gtk_snapshot_append_border (snapshot, &box, (float[4]) { outline, outline, outline, outline },
                                  (GdkRGBA[4]) { { 0, 0, 0, 1 }, { 0, 0, 0, 1 }, { 0, 0, 0, 1 }, { 0, 0, 0, 1 } });
    }
  gtk_widget_snapshot_child (widget, self->box, snapshot);
}

static void
vibe_band_dispose (GObject *object)
{
  VibeBand *self = VIBE_BAND (object);

  g_clear_pointer (&self->box, gtk_widget_unparent);
  G_OBJECT_CLASS (vibe_band_parent_class)->dispose (object);
}

static void
vibe_band_class_init (VibeBandClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vibe_band_dispose;
  widget_class->snapshot = vibe_band_snapshot;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "vibe-band");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_STATUS);
}

static void
vibe_band_init (VibeBand *self)
{
  GtkWidget *lines = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  self->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (self->box, "vibe-band-box");
  self->shape = gtk_image_new ();
  gtk_widget_add_css_class (self->shape, "vibe-band-shape");
  gtk_widget_set_valign (self->shape, GTK_ALIGN_CENTER);
  self->word = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->word, "vibe-band-word");
  self->line2 = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->line2, "vibe-band-line2");
  for (guint i = 0; i < 2; i++)
    {
      GtkLabel *label = GTK_LABEL (i ? self->line2 : self->word);

      gtk_label_set_xalign (label, 0);
      gtk_label_set_wrap (label, TRUE);
      gtk_label_set_wrap_mode (label, PANGO_WRAP_WORD_CHAR);
      gtk_box_append (GTK_BOX (lines), GTK_WIDGET (label));
    }
  gtk_widget_set_valign (lines, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (lines, TRUE);
  gtk_box_append (GTK_BOX (self->box), self->shape);
  gtk_box_append (GTK_BOX (self->box), lines);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));
}

GtkWidget *
vibe_band_new (void)
{
  return g_object_new (VIBE_TYPE_BAND, NULL);
}

void
vibe_band_set (VibeBand *self, VibeBandColour colour, const char *icon, const char *word, const char *line2)
{
  static const char *const CLASSES[VIBE_BAND_N] = {
    "neutral", "listening", "working", "speaking", "done", "not-done", "waiting", "calls", "messages", "time",
  };

  g_return_if_fail (VIBE_IS_BAND (self) && colour < VIBE_BAND_N);
  gtk_widget_remove_css_class (GTK_WIDGET (self), CLASSES[self->colour]);
  gtk_widget_add_css_class (GTK_WIDGET (self), CLASSES[colour]);
  if (colour != self->colour)
    gtk_widget_queue_draw (GTK_WIDGET (self));
  self->colour = colour;
  gtk_image_set_from_icon_name (GTK_IMAGE (self->shape), icon);
  gtk_label_set_text (GTK_LABEL (self->word), word ? word : "");
  gtk_label_set_text (GTK_LABEL (self->line2), line2 ? line2 : "");
  gtk_widget_set_visible (self->line2, line2 && *line2);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, word ? word : "", -1);
}

VibeBandColour
vibe_band_get_colour (VibeBand *self)
{
  return self->colour;
}
