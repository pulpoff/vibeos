/* vg-tg-icon: Telegram's icons (vg-tg-icon.h) */
#include "vg-tg-icon.h"

#include <vibeos.h>

#define BITMAPS "/vibeos/VibeGram/tg/icons/"
#define PX_PER_DP 3.0   /* Telegram's drawable-xxhdpi */

struct _VgTgIcon {
  GObject     parent;
  GdkTexture *mask;
};

static void vg_tg_icon_paintable_init (GdkPaintableInterface *iface);
static void vg_tg_icon_symbolic_init  (GtkSymbolicPaintableInterface *iface);

G_DEFINE_FINAL_TYPE_WITH_CODE (VgTgIcon, vg_tg_icon, G_TYPE_OBJECT,
                               G_IMPLEMENT_INTERFACE (GDK_TYPE_PAINTABLE, vg_tg_icon_paintable_init)
                               G_IMPLEMENT_INTERFACE (GTK_TYPE_SYMBOLIC_PAINTABLE, vg_tg_icon_symbolic_init))

/* the masks, loaded once: Telegram's icons are few and small (a 24 dp one is 72×72) */
static GHashTable *masks;

static GdkTexture *
load_mask (const char *name)
{
  GdkTexture *texture;
  g_autofree char *path = NULL;
  if (masks == NULL)
    masks = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  texture = g_hash_table_lookup (masks, name);
  if (texture != NULL)
    return texture;
  path = g_strconcat (BITMAPS, name, ".png", NULL);
  if (!g_resources_get_info (path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL, NULL, NULL))
    return NULL;
  texture = gdk_texture_new_from_resource (path);
  g_hash_table_insert (masks, g_strdup (name), texture);
  return texture;
}

gboolean
vg_tg_icon_is_bitmap (const char *name)
{
  return load_mask (name) != NULL;
}

char *
vg_tg_icon_name (const char *name)
{
  return g_strconcat ("tg-", name, "-symbolic", NULL);
}

static void
draw_mask (GdkTexture *mask, GtkSnapshot *snapshot, double width, double height, const GdkRGBA *color)
{
  graphene_rect_t r = GRAPHENE_RECT_INIT (0, 0, width, height);
  gtk_snapshot_push_mask (snapshot, GSK_MASK_MODE_ALPHA);
  gtk_snapshot_append_scaled_texture (snapshot, mask, GSK_SCALING_FILTER_TRILINEAR, &r);
  gtk_snapshot_pop (snapshot);
  gtk_snapshot_append_color (snapshot, color, &r);
  gtk_snapshot_pop (snapshot);
}

static void
icon_snapshot (GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height)
{
  VgTgIcon *self = VG_TG_ICON (paintable);
  GdkRGBA black = { 0, 0, 0, 1 };
  draw_mask (self->mask, GTK_SNAPSHOT (snapshot), width, height, &black);
}

static void
icon_snapshot_symbolic (GtkSymbolicPaintable *paintable, GdkSnapshot *snapshot, double width, double height,
                        const GdkRGBA *colors, gsize n_colors)
{
  VgTgIcon *self = VG_TG_ICON (paintable);
  draw_mask (self->mask, GTK_SNAPSHOT (snapshot), width, height, &colors[GTK_SYMBOLIC_COLOR_FOREGROUND]);
}

static int
icon_width (GdkPaintable *paintable)
{
  return (int) (gdk_texture_get_width (VG_TG_ICON (paintable)->mask) / PX_PER_DP + 0.5);
}

static int
icon_height (GdkPaintable *paintable)
{
  return (int) (gdk_texture_get_height (VG_TG_ICON (paintable)->mask) / PX_PER_DP + 0.5);
}

static GdkPaintableFlags
icon_flags (GdkPaintable *paintable)
{
  return GDK_PAINTABLE_STATIC_SIZE | GDK_PAINTABLE_STATIC_CONTENTS;
}

static void
vg_tg_icon_paintable_init (GdkPaintableInterface *iface)
{
  iface->snapshot = icon_snapshot;
  iface->get_intrinsic_width = icon_width;
  iface->get_intrinsic_height = icon_height;
  iface->get_flags = icon_flags;
}

static void
vg_tg_icon_symbolic_init (GtkSymbolicPaintableInterface *iface)
{
  iface->snapshot_symbolic = icon_snapshot_symbolic;
}

static void
vg_tg_icon_finalize (GObject *object)
{
  g_clear_object (&VG_TG_ICON (object)->mask);
  G_OBJECT_CLASS (vg_tg_icon_parent_class)->finalize (object);
}

static void
vg_tg_icon_class_init (VgTgIconClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = vg_tg_icon_finalize;
}

static void
vg_tg_icon_init (VgTgIcon *self)
{
}

VgTgIcon *
vg_tg_icon_new (const char *name)
{
  GdkTexture *mask = load_mask (name);
  VgTgIcon *self;
  if (mask == NULL)
    return NULL;
  self = g_object_new (VG_TYPE_TG_ICON, NULL);
  self->mask = g_object_ref (mask);
  return self;
}

GtkWidget *
vg_tg_icon_image (const char *name, int size)
{
  g_autoptr (VgTgIcon) icon = vg_tg_icon_new (name);
  GtkWidget *image;
  if (icon != NULL)
    {
      image = gtk_image_new_from_paintable (GDK_PAINTABLE (icon));
      gtk_image_set_pixel_size (GTK_IMAGE (image), size > 0 ? size : MAX (icon_width (GDK_PAINTABLE (icon)),
                                                                         icon_height (GDK_PAINTABLE (icon))));
    }
  else
    {
      g_autofree char *icon_name = vg_tg_icon_name (name);
      image = gtk_image_new_from_icon_name (icon_name);
      gtk_image_set_pixel_size (GTK_IMAGE (image), size > 0 ? size : 24);
    }
  return image;
}

void
vg_tg_icon_snapshot (GtkSnapshot *snapshot, GtkWidget *widget, const char *name, double x, double y, double size,
                     const GdkRGBA *color)
{
  GdkTexture *mask = load_mask (name);
  if (mask != NULL)
    {
      double w = gdk_texture_get_width (mask) / PX_PER_DP, h = gdk_texture_get_height (mask) / PX_PER_DP;
      if (size <= 0)
        size = MAX (w, h);
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (x + (size - w) / 2, y + (size - h) / 2));
      draw_mask (mask, snapshot, w, h, color);
      gtk_snapshot_restore (snapshot);
    }
  else
    {
      g_autofree char *icon_name = vg_tg_icon_name (name);
      vibeos_snapshot_icon (snapshot, widget, icon_name, x, y, size > 0 ? size : 24, color);
    }
}
