/* Colours and backgrounds (nt-palette.h). */
#include "nt-palette.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

/* light, dark: VibeOS's own tones */
static const char *const fills[NT_N_COLORS][2] = {
  { NULL, NULL },
  { "#F7C6C0", "#6E2E28" },     /* red */
  { "#FAD6AE", "#704419" },     /* orange */
  { "#FBEDA9", "#625519" },     /* yellow */
  { "#DCEFC5", "#34512A" },     /* green */
  { "#C7EBE3", "#1C4A43" },     /* teal */
  { "#CFE5F1", "#23475A" },     /* blue */
  { "#C8D2EF", "#2C3962" },     /* dark blue */
  { "#DFCFEF", "#47325F" },     /* purple */
  { "#F6D1E0", "#622C44" },     /* pink */
  { "#E6D7C5", "#4F3E2B" },     /* brown */
  { "#E4E3E0", "#454543" },     /* grey */
};

GdkRGBA
nt_palette_fill (NtColor color)
{
  GdkRGBA rgba;

  if (color <= NT_COLOR_DEFAULT || color >= NT_N_COLORS)
    return vibeos_color (VIBEOS_SURFACE);
  gdk_rgba_parse (&rgba, fills[color][vibeos_theme_get_dark (vibeos_theme_get_default ()) ? 1 : 0]);
  return rgba;
}

GdkRGBA
nt_palette_ink (NtColor color)
{
  return vibeos_color_alpha (VIBEOS_ON_SURFACE, 0.14f);
}

const char *
nt_palette_color_name (NtColor color)
{
  static const char *const names[NT_N_COLORS] = {
    /* TRANSLATORS: a note's colour: none, the page's own */
    N_ ("Default"), N_ ("Red"), N_ ("Orange"), N_ ("Yellow"), N_ ("Green"), N_ ("Teal"), N_ ("Blue"), N_ ("Dark blue"),
    N_ ("Purple"), N_ ("Pink"), N_ ("Brown"), N_ ("Grey"),
  };

  return _(names[color < NT_N_COLORS ? color : 0]);
}

const char *
nt_palette_background_name (NtBackground background)
{
  static const char *const names[NT_N_BACKGROUNDS] = {
    /* TRANSLATORS: a note's background: none */
    N_ ("No background"), N_ ("Groceries"), N_ ("Food"), N_ ("Music"), N_ ("Recipes"), N_ ("Notes"), N_ ("Places"),
    N_ ("Travel"), N_ ("Video"), N_ ("Celebration"),
  };

  return _(names[background < NT_N_BACKGROUNDS ? background : 0]);
}

static const char *const glyphs[NT_N_BACKGROUNDS][5] = {
  { NULL },
  { "nt-fa-basket-shopping-symbolic", "nt-fa-carrot-symbolic", "nt-fa-apple-whole-symbolic", "nt-fa-lemon-symbolic", NULL },
  { "nt-fa-utensils-symbolic", "nt-fa-burger-symbolic", "nt-fa-pizza-slice-symbolic", "nt-fa-ice-cream-symbolic", NULL },
  { "nt-fa-music-symbolic", "nt-fa-guitar-symbolic", "nt-fa-headphones-symbolic", "nt-fa-drum-symbolic", NULL },
  { "nt-fa-mug-hot-symbolic", "nt-fa-egg-symbolic", "nt-fa-bowl-food-symbolic", "nt-fa-lemon-symbolic", NULL },
  { "nt-fa-pen-symbolic", "nt-fa-paperclip-symbolic", "nt-fa-thumbtack-symbolic", "nt-fa-note-sticky-symbolic", NULL },
  { "nt-fa-location-dot-symbolic", "nt-fa-house-symbolic", "nt-fa-map-symbolic", "nt-fa-tree-city-symbolic", NULL },
  { "nt-fa-plane-symbolic", "nt-fa-suitcase-rolling-symbolic", "nt-fa-umbrella-beach-symbolic", "nt-fa-compass-symbolic", NULL },
  { "nt-fa-film-symbolic", "nt-fa-video-symbolic", "nt-fa-clapperboard-symbolic", "nt-fa-ticket-symbolic", NULL },
  { "nt-fa-cake-candles-symbolic", "nt-fa-gift-symbolic", "nt-fa-champagne-glasses-symbolic", "nt-fa-star-symbolic", NULL },
};

const char *const *
nt_palette_background_glyphs (NtBackground background)
{
  return glyphs[background < NT_N_BACKGROUNDS ? background : 0];
}

/* the drawings along the foot: one large at the end, the others smaller before it, a little turned, as a still life
 * at the bottom of the page */
void
nt_palette_draw_background (GtkSnapshot *snapshot, GtkWidget *widget, NtBackground background, double width,
                            double height, const GdkRGBA *ink)
{
  static const struct { double x, size, lift, turn; } places[] = {
    { 0.86, 0.34, 0.10, -8 }, { 0.62, 0.22, 0.04, 10 }, { 0.40, 0.18, 0.12, -6 }, { 0.16, 0.24, 0.02, 7 },
  };
  const char *const *names = nt_palette_background_glyphs (background);
  double band = MIN (height * 0.5, MAX (64.0, width * 0.42));

  if (!names || !names[0])
    return;
  for (guint i = 0; names[i] && i < G_N_ELEMENTS (places); i++)
    {
      /* at most 44 dp for the largest: a band at the foot, under the text (the card leaves room for it) */
      double size = MIN (MIN (band * places[i].size * 2.2, width * places[i].size), 130 * places[i].size);
      double x = width * places[i].x - size / 2;
      double y = height - size - band * places[i].lift - 4;

      if (x < 0 || y < 0)
        continue;
      gtk_snapshot_save (snapshot);
      gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT ((float) (x + size / 2), (float) (y + size / 2)));
      gtk_snapshot_rotate (snapshot, (float) places[i].turn);
      vibeos_snapshot_icon (snapshot, widget, names[i], -size / 2, -size / 2, size, ink);
      gtk_snapshot_restore (snapshot);
    }
}
