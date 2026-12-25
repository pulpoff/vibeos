/* vg-draw: text, avatars and shapes for VibeGram's drawn widgets (vg-draw.h). */
#include "vg-draw.h"
#include "vg-tg-theme.h"

#include <math.h>

#include "vg-frames.h"
#include "vg-text-size.h"

#include <vibeos.h>

VgDrawFlags vg_draw_flags;

gboolean
vg_draw_set_flags (const char *flags)
{
  static const GDebugKey keys[] = {
    { "no-pictures", VG_DRAW_NO_PICTURES },
    { "no-text", VG_DRAW_NO_TEXT },
    { "no-round", VG_DRAW_NO_ROUND },
    { "no-icons", VG_DRAW_NO_ICONS },
    { "scaled-pictures", VG_DRAW_SCALED_PICTURES },
  };

  vg_draw_flags = flags && *flags ? g_parse_debug_string (flags, keys, G_N_ELEMENTS (keys)) : 0;
  return vg_draw_flags != 0;
}

void
vg_draw_layout_font (PangoLayout *layout, double sp, int weight)
{
  vg_draw_layout_font_scaled (layout, sp, weight, 1);
}

void
vg_draw_layout_font_scaled (PangoLayout *layout, double sp, int weight, double scale)
{
  PangoFontDescription *font = pango_font_description_new ();

  /* the font picked in Settings (the launcher's), then VibeOS Roboto for the letters it lacks (Quicksand has no
   * Cyrillic or Greek), before any of the system's */
  pango_font_description_set_family (font, vibeos_font_families (VG_DRAW_FAMILY));
  pango_font_description_set_absolute_size (font, vg_text_size_px (vibeos_sp (sp), scale) * PANGO_SCALE);
  pango_font_description_set_weight (font, vibeos_font_weight (weight));
  pango_layout_set_font_description (layout, font);
  pango_font_description_free (font);
}

PangoLayout *
vg_draw_layout (GtkWidget *widget, double sp, int weight)
{
  return vg_draw_layout_scaled (widget, sp, weight, 1);
}

PangoLayout *
vg_draw_layout_scaled (GtkWidget *widget, double sp, int weight, double scale)
{
  PangoLayout *layout = gtk_widget_create_pango_layout (widget, NULL);

  vg_draw_layout_font_scaled (layout, sp, weight, scale);
  return layout;
}

void
vg_draw_text (GtkSnapshot *snapshot, PangoLayout *layout, double x, double y, const GdkRGBA *color)
{
  if (vg_draw_flags & VG_DRAW_NO_TEXT)
    return;
  gtk_snapshot_save (snapshot);
  gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x, y));
  gtk_snapshot_append_layout (snapshot, layout, color);
  gtk_snapshot_restore (snapshot);
}

void
vg_draw_rect (GtkSnapshot *snapshot, double x, double y, double w, double h, double radius, const GdkRGBA *color)
{
  GskRoundedRect rect;

  if (radius <= 0 || vg_draw_flags & VG_DRAW_NO_ROUND)
    {
      gtk_snapshot_append_color (snapshot, color, &GRAPHENE_RECT_INIT (x, y, w, h));
      return;
    }
  gsk_rounded_rect_init_from_rect (&rect, &GRAPHENE_RECT_INIT (x, y, w, h), MIN (radius, MIN (w, h) / 2));
  gtk_snapshot_push_rounded_clip (snapshot, &rect);
  gtk_snapshot_append_color (snapshot, color, &rect.bounds);
  gtk_snapshot_pop (snapshot);
}

void
vg_draw_ring (GtkSnapshot *snapshot, double cx, double cy, double radius, double width, double fraction,
              const GdkRGBA *color)
{
  g_autoptr (GskPathBuilder) builder = gsk_path_builder_new ();
  g_autoptr (GskPath) path = NULL;
  g_autoptr (GskStroke) stroke = gsk_stroke_new (width);
  int steps;

  fraction = CLAMP (fraction, 0, 1);
  if (fraction <= 0)
    return;
  gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
  /* the arc as short lines, 64 to the whole ring: a few dozen points, smooth at a ring's size */
  steps = MAX (2, (int) ceil (64 * fraction));
  for (int i = 0; i <= steps; i++)
    {
      double a = -G_PI / 2 + 2 * G_PI * fraction * i / steps;
      double x = cx + radius * cos (a), y = cy + radius * sin (a);

      if (i == 0)
        gsk_path_builder_move_to (builder, x, y);
      else
        gsk_path_builder_line_to (builder, x, y);
    }
  path = gsk_path_builder_free_to_path (g_steal_pointer (&builder));
  gtk_snapshot_append_stroke (snapshot, path, stroke, color);
}

void
vg_draw_id_colors (gint64 id, GdkRGBA *fill, GdkRGBA *on)
{
  static const VibeosColor fills[] = { VIBEOS_PRIMARY_CONTAINER, VIBEOS_SECONDARY_CONTAINER,
                                       VIBEOS_TERTIARY_CONTAINER, VIBEOS_PRIMARY_FIXED_DIM,
                                       VIBEOS_TERTIARY_FIXED_DIM };
  static const VibeosColor ons[] = { VIBEOS_ON_PRIMARY_CONTAINER, VIBEOS_ON_SECONDARY_CONTAINER,
                                     VIBEOS_ON_TERTIARY_CONTAINER, VIBEOS_ON_PRIMARY_FIXED,
                                     VIBEOS_ON_TERTIARY_FIXED };
  guint i = (guint) ((id < 0 ? -id : id) % G_N_ELEMENTS (fills));

  *fill = vibeos_color (fills[i]);
  *on = vibeos_color (ons[i]);
}

void
vg_draw_picture (GtkSnapshot *snapshot, GdkTexture *texture, double x, double y, double w, double h, double radius)
{
  double tw = gdk_texture_get_width (texture), th = gdk_texture_get_height (texture);
  double scale = MAX (w / tw, h / th);
  double dw = tw * scale, dh = th * scale;
  GskRoundedRect rect;

  if (vg_draw_flags & VG_DRAW_NO_PICTURES)
    {
      vg_draw_rect (snapshot, x, y, w, h, radius, &(GdkRGBA) { 0.5, 0.5, 0.5, 1 });
      return;
    }
  vg_frames_note_picture (texture);
  if (vg_draw_flags & VG_DRAW_NO_ROUND)
    radius = 0;
  gsk_rounded_rect_init_from_rect (&rect, &GRAPHENE_RECT_INIT (x, y, w, h), radius);
  if (radius > 0)
    gtk_snapshot_push_rounded_clip (snapshot, &rect);
  else
    gtk_snapshot_push_clip (snapshot, &rect.bounds);
  /* a texture node, not a scaled one: GTK's GPU renderers draw a texture-scale node into an offscreen of its own each
   * frame when the screen's scale is not 1 (a pass more for each picture on screen, costly on a phone's tiling GPU),
   * and a texture node straight from the uploaded picture (filtered linearly, or from its mipmaps when much smaller) */
  if (vg_draw_flags & VG_DRAW_SCALED_PICTURES)
    gtk_snapshot_append_scaled_texture (snapshot, texture, GSK_SCALING_FILTER_LINEAR,
                                        &GRAPHENE_RECT_INIT (x + (w - dw) / 2, y + (h - dh) / 2, dw, dh));
  else
    gtk_snapshot_append_texture (snapshot, texture, &GRAPHENE_RECT_INIT (x + (w - dw) / 2, y + (h - dh) / 2, dw, dh));
  gtk_snapshot_pop (snapshot);
}

void
vg_draw_avatar (GtkSnapshot *snapshot, double x, double y, double size, GdkTexture *picture, GdkTexture *mini,
                PangoLayout *initials, gint64 id)
{
  GdkRGBA on;
  int w, h;

  if (picture || mini)
    {
      vg_draw_picture (snapshot, picture ? picture : mini, x, y, size, size, size / 2);
      return;
    }
  /* Telegram's AvatarDrawable: the peer's two colours top to bottom, white initials */
  {
    GskRoundedRect round;
    GdkRGBA top = vg_tg_color (vg_tg_avatar_key (id, FALSE)), bottom = vg_tg_color (vg_tg_avatar_key (id, TRUE));
    GskColorStop stops[2] = { { 0, top }, { 1, bottom } };

    gsk_rounded_rect_init_from_rect (&round, &GRAPHENE_RECT_INIT (x, y, size, size), size / 2);
    gtk_snapshot_push_rounded_clip (snapshot, &round);
    gtk_snapshot_append_linear_gradient (snapshot, &round.bounds, &GRAPHENE_POINT_INIT (x, y),
                                         &GRAPHENE_POINT_INIT (x, y + size), stops, 2);
    gtk_snapshot_pop (snapshot);
    on = (GdkRGBA) { 1, 1, 1, 1 };
  }
  if (initials)
    {
      vg_draw_size (initials, &w, &h);
      vg_draw_text (snapshot, initials, x + (size - w) / 2, y + (size - h) / 2, &on);
    }
}

void
vg_draw_icon (GtkSnapshot *snapshot, GtkWidget *widget, const char *name, double x, double y, double size,
              const GdkRGBA *color)
{
  if (!(vg_draw_flags & VG_DRAW_NO_ICONS))
    vibeos_snapshot_icon (snapshot, widget, name, x, y, size, color);
}

void
vg_draw_size (PangoLayout *layout, int *width, int *height)
{
  PangoRectangle logical;

  pango_layout_get_pixel_extents (layout, NULL, &logical);
  if (width)
    *width = logical.width;
  if (height)
    *height = logical.height;
}
