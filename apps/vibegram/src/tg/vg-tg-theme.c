/* vg-tg-theme: Telegram's colours, by mode (vg-tg-theme.h) */
#include "vg-tg-theme.h"
#include "vg-tg-palette.h"

#include <dlfcn.h>
#include <string.h>
#include <vibeos.h>

static struct {
  gboolean        init;
  VgTgMode        mode;
  GtkCssProvider *colors;            /* tg-<mode>.css: swapped with the mode */
  GtkCssProvider *metrics;           /* tg.css: once, through libvibeos (sp and dp) */
  gboolean        computed_set[VG_TG_N_KEYS];
  GdkRGBA         computed[VG_TG_N_KEYS];
} tg;

/* libvibeos's UI theme, newer than VibeOS 0.2.5: looked up as VibeGram runs (vg-ui.c does the same for its two) */
static gboolean
business_ui (void)
{
  static int (*get_ui) (gpointer) = NULL;
  static gboolean looked = FALSE;
  if (!looked)
    {
      looked = TRUE;
      get_ui = (int (*) (gpointer)) dlsym (RTLD_DEFAULT, "vibeos_theme_get_ui");
    }
  if (get_ui == NULL)
    return FALSE;
  return get_ui (vibeos_theme_get_default ()) == 1;   /* VIBEOS_UI_BUSINESS */
}

static VgTgMode
current_mode (void)
{
  const char *env = g_getenv ("VIBEGRAM_TG_MODE");
  if (env != NULL && g_str_equal (env, "day"))
    return VG_TG_DAY;
  if (env != NULL && g_str_equal (env, "night"))
    return VG_TG_NIGHT;
  if (env != NULL && g_str_equal (env, "business"))
    return VG_TG_BUSINESS;
  if (business_ui ())
    return VG_TG_BUSINESS;
  return vibeos_theme_get_dark (vibeos_theme_get_default ()) ? VG_TG_NIGHT : VG_TG_DAY;
}

static void
load_colors (void)
{
  static const char *const files[] = { "tg-day.css", "tg-night.css", "tg-business.css" };
  GdkDisplay *display = gdk_display_get_default ();
  g_autofree char *path = g_strconcat ("/vibeos/VibeGram/tg/", files[tg.mode], NULL);
  if (display == NULL)
    return;
  if (tg.colors != NULL)
    {
      gtk_style_context_remove_provider_for_display (display, GTK_STYLE_PROVIDER (tg.colors));
      g_clear_object (&tg.colors);
    }
  tg.colors = gtk_css_provider_new ();
  gtk_css_provider_load_from_resource (tg.colors, path);
  /* under VibeGram's own sheet (APPLICATION + 1) and tg.css, which use the names */
  gtk_style_context_add_provider_for_display (display, GTK_STYLE_PROVIDER (tg.colors),
                                              GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
}

static void
on_theme_changed (VibeosTheme *theme, gpointer data)
{
  VgTgMode mode = current_mode ();
  if (mode == tg.mode)
    return;
  tg.mode = mode;
  memset (tg.computed_set, 0, sizeof tg.computed_set);
  load_colors ();
}

void
vg_tg_theme_init (void)
{
  if (tg.init)
    return;
  tg.init = TRUE;
  tg.mode = current_mode ();
  load_colors ();
  tg.metrics = vibeos_css_load_resource ("/vibeos/VibeGram/tg/tg.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_signal_connect (vibeos_theme_get_default (), "changed", G_CALLBACK (on_theme_changed), NULL);
}

VgTgMode
vg_tg_mode (void)
{
  if (!tg.init)
    return current_mode ();
  return tg.mode;
}

gboolean
vg_tg_dark (void)
{
  return vg_tg_mode () != VG_TG_DAY;
}

static GdkRGBA
from_argb (guint32 v)
{
  return (GdkRGBA) { ((v >> 16) & 255) / 255.f, ((v >> 8) & 255) / 255.f, (v & 255) / 255.f, ((v >> 24) & 255) / 255.f };
}

GdkRGBA
vg_tg_color (VgTgKey key)
{
  static const GdkRGBA magenta = { 1, 0, 1, 1 };
  const VgTgEntry *e;
  GdkRGBA c;

  g_return_val_if_fail (key >= 0 && key < VG_TG_N_KEYS, magenta);
  if (tg.computed_set[key])
    return tg.computed[key];
  e = &vg_tg_palette[key];
  switch (vg_tg_mode ())
    {
    case VG_TG_DAY:
      return from_argb (e->day);
    case VG_TG_NIGHT:
      return from_argb (e->night);
    case VG_TG_BUSINESS:
    default:
      if (e->role < 0)
        return from_argb (e->business);
      c = vibeos_color ((VibeosColor) e->role);
      c.alpha *= e->alpha;
      return c;
    }
}

GdkRGBA
vg_tg_color_alpha (VgTgKey key, float alpha)
{
  GdkRGBA c = vg_tg_color (key);
  c.alpha *= alpha;
  return c;
}

const char *
vg_tg_key_name (VgTgKey key)
{
  g_return_val_if_fail (key >= 0 && key < VG_TG_N_KEYS, NULL);
  return vg_tg_palette[key].name;
}

int
vg_tg_key_find (const char *name)
{
  for (int i = 0; i < VG_TG_N_KEYS; i++)
    if (g_str_equal (vg_tg_palette[i].name, name))
      return i;
  return -1;
}

void
vg_tg_set_computed (VgTgKey key, const GdkRGBA *color)
{
  g_return_if_fail (key >= 0 && key < VG_TG_N_KEYS);
  tg.computed_set[key] = color != NULL;
  if (color != NULL)
    tg.computed[key] = *color;
}

/* AvatarDrawable.getColorIndex: ids 0..6 are their own index, others |id mod 7| */
static int
color_index (gint64 id)
{
  if (id >= 0 && id < 7)
    return (int) id;
  return (int) ABS (id % 7);
}

VgTgKey
vg_tg_avatar_key (gint64 peer_id, gboolean second)
{
  static const VgTgKey first[] = { VG_TG_AVATAR_BACKGROUND_RED, VG_TG_AVATAR_BACKGROUND_ORANGE,
                                   VG_TG_AVATAR_BACKGROUND_VIOLET, VG_TG_AVATAR_BACKGROUND_GREEN,
                                   VG_TG_AVATAR_BACKGROUND_CYAN, VG_TG_AVATAR_BACKGROUND_BLUE,
                                   VG_TG_AVATAR_BACKGROUND_PINK };
  static const VgTgKey two[] = { VG_TG_AVATAR_BACKGROUND2_RED, VG_TG_AVATAR_BACKGROUND2_ORANGE,
                                 VG_TG_AVATAR_BACKGROUND2_VIOLET, VG_TG_AVATAR_BACKGROUND2_GREEN,
                                 VG_TG_AVATAR_BACKGROUND2_CYAN, VG_TG_AVATAR_BACKGROUND2_BLUE,
                                 VG_TG_AVATAR_BACKGROUND2_PINK };
  return (second ? two : first)[color_index (peer_id)];
}

VgTgKey
vg_tg_name_key (gint64 peer_id)
{
  static const VgTgKey names[] = { VG_TG_AVATAR_NAME_IN_MESSAGE_RED, VG_TG_AVATAR_NAME_IN_MESSAGE_ORANGE,
                                   VG_TG_AVATAR_NAME_IN_MESSAGE_VIOLET, VG_TG_AVATAR_NAME_IN_MESSAGE_GREEN,
                                   VG_TG_AVATAR_NAME_IN_MESSAGE_CYAN, VG_TG_AVATAR_NAME_IN_MESSAGE_BLUE,
                                   VG_TG_AVATAR_NAME_IN_MESSAGE_PINK };
  return names[color_index (peer_id)];
}
