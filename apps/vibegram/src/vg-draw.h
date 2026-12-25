/* vg-draw: what VibeGram's own drawn widgets share (the chat rows, the message bubbles, the chat's header): text
 * layouts in the theme's font at a size in sp, round avatars, pills, and symbolic icons, all in the theme's colours. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* VibeOS's own family, after the font picked in Settings (vibeos_font_families): the window's stylesheet has it
 * there too */
#define VG_DRAW_FAMILY "VibeOS Roboto"

/* a layout of `widget`'s in the theme's font, `sp` big, of `weight` (400 regular, 500 medium) */
PangoLayout *vg_draw_layout       (GtkWidget *widget, double sp, int weight);
/* the layout's font set again (Font size or Bold text changed) */
void         vg_draw_layout_font  (PangoLayout *layout, double sp, int weight);
/* both at `scale` times the size `sp` makes (a chat's messages: vg-text-size.h) */
PangoLayout *vg_draw_layout_scaled      (GtkWidget *widget, double sp, int weight, double scale);
void         vg_draw_layout_font_scaled (PangoLayout *layout, double sp, int weight, double scale);
void         vg_draw_text         (GtkSnapshot *snapshot, PangoLayout *layout, double x, double y,
                                   const GdkRGBA *color);
void         vg_draw_rect         (GtkSnapshot *snapshot, double x, double y, double w, double h, double radius,
                                   const GdkRGBA *color);
/* an avatar `size` across at x, y: the picture, else the tiny blurred one, else the initials on a colour of the id */
void         vg_draw_avatar       (GtkSnapshot *snapshot, double x, double y, double size, GdkTexture *picture,
                                   GdkTexture *mini, PangoLayout *initials, gint64 id);
/* a picture filling the rectangle (cropped to its aspect), with rounded corners */
void         vg_draw_picture      (GtkSnapshot *snapshot, GdkTexture *texture, double x, double y, double w, double h,
                                   double radius);
/* a symbolic icon of the app's or the theme's */
void         vg_draw_icon         (GtkSnapshot *snapshot, GtkWidget *widget, const char *name, double x, double y,
                                   double size, const GdkRGBA *color);
/* a progress ring around (cx, cy): `fraction` (0..1) of it, clockwise from the top, `width` px thick */
void         vg_draw_ring         (GtkSnapshot *snapshot, double cx, double cy, double radius, double width,
                                   double fraction, const GdkRGBA *color);
/* the avatar colours: a theme container colour and the colour on it, by the id */
void         vg_draw_id_colors    (gint64 id, GdkRGBA *fill, GdkRGBA *on);
/* a layout's size in px (logical) */
void         vg_draw_size         (PangoLayout *layout, int *width, int *height);

/* for finding what the GPU spends a frame on (the speed test): parts left out of the drawing, or drawn another way,
 * from VIBEGRAM_DRAW ("no-pictures,no-text,no-round,no-icons,scaled-pictures") or set by the test (vg_frames_bench);
 * FALSE when `flags` names none */
typedef enum {
  VG_DRAW_NO_PICTURES     = 1 << 0,   /* a plain colour where a picture goes */
  VG_DRAW_NO_TEXT         = 1 << 1,
  VG_DRAW_NO_ROUND        = 1 << 2,   /* square corners: no rounded clips */
  VG_DRAW_NO_ICONS        = 1 << 3,
  VG_DRAW_SCALED_PICTURES = 1 << 4,   /* pictures as texture-scale nodes, as they were (see vg_draw_picture) */
} VgDrawFlags;

extern VgDrawFlags vg_draw_flags;
gboolean     vg_draw_set_flags    (const char *flags);

G_END_DECLS
