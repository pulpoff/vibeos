/* vd-icon: see vd-icon.h. */
#include "vd-icon.h"

#include <gio/gio.h>
#include <string.h>

/* The colours an app's icon gets by default: deep enough for white to read on, the Material 600s */
static const char *const palette[] = {
  "#e53935", "#d81b60", "#8e24aa", "#5e35b1", "#3949ab", "#1e88e5", "#039be5", "#00acc1",
  "#00897b", "#43a047", "#7cb342", "#f4511e", "#fb8c00", "#6d4c41", "#546e7a", "#c0392b",
};

static const struct { const char *name, *hex; } colours[] = {
  { "red", "#e53935" },    { "pink", "#d81b60" },   { "purple", "#8e24aa" }, { "violet", "#5e35b1" },
  { "indigo", "#3949ab" }, { "blue", "#1e88e5" },   { "azure", "#039be5" },  { "cyan", "#00acc1" },
  { "teal", "#00897b" },   { "green", "#43a047" },  { "lime", "#7cb342" },   { "orange", "#fb8c00" },
  { "amber", "#f9a825" },  { "yellow", "#f9a825" }, { "brown", "#6d4c41" },  { "gray", "#546e7a" },
  { "grey", "#546e7a" },   { "black", "#263238" },  { "navy", "#1a237e" },   { "coral", "#f4511e" },
};

const VdIconGlyph *
vd_icon_find (const char *name)
{
  g_autofree char *n = NULL;
  const char *p = name;

  if (!name)
    return NULL;
  p += strspn (p, " ");
  n = g_ascii_strdown (p, -1);
  g_strstrip (n);
  {
    static const char *const prefixes[] = { "fa-", "fa ", "fa_" };

    for (gsize i = 0; i < G_N_ELEMENTS (prefixes); i++)
      if (g_str_has_prefix (n, prefixes[i])) {
        memmove (n, n + strlen (prefixes[i]), strlen (n + strlen (prefixes[i])) + 1);
        break;
      }
  }
  g_strdelimit (n, "_", '-');
  for (const VdIconGlyph *g = vd_icon_glyphs; g->name; g++)
    if (!strcmp (g->name, n))
      return g;
  return NULL;
}

char *
vd_icon_names (void)
{
  GString *s = g_string_new (NULL);

  for (const VdIconGlyph *g = vd_icon_glyphs; g->name; g++)
    g_string_append_printf (s, "%s\n", g->name);
  return g_string_free (s, FALSE);
}

char *
vd_icon_color_parse (const char *color)
{
  g_autofree char *c = NULL;
  const char *hex;
  gsize n;

  if (!color)
    return NULL;
  c = g_ascii_strdown (color, -1);
  g_strstrip (c);
  for (gsize i = 0; i < G_N_ELEMENTS (colours); i++)
    if (!strcmp (c, colours[i].name))
      return g_strdup (colours[i].hex);
  hex = c[0] == '#' ? c + 1 : c;
  n = strlen (hex);
  for (gsize i = 0; i < n; i++)
    if (!g_ascii_isxdigit (hex[i]))
      return NULL;
  if (n == 3)
    return g_strdup_printf ("#%c%c%c%c%c%c", hex[0], hex[0], hex[1], hex[1], hex[2], hex[2]);
  if (n == 6)
    return g_strdup_printf ("#%s", hex);
  return NULL;
}

char *
vd_icon_svg (const char *glyph, const char *color, GError **error)
{
  const VdIconGlyph *g = vd_icon_find (glyph);
  g_autofree char *hex = vd_icon_color_parse (color);
  double scale, x, y;

  if (!g) {
    g_autofree char *names = vd_icon_names ();
    g_auto (GStrv) all = g_strsplit (names, "\n", -1);
    g_autofree char *list = g_strjoinv (", ", all);

    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "there is no icon \"%s\": the icons are %s",
                 glyph ? glyph : "", list);
    return NULL;
  }
  if (!hex) {
    g_set_error (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                 "\"%s\" is not a colour: use #rrggbb (as #1e88e5) or a name (red, orange, green, blue, purple, "
                 "teal, brown, gray...)", color ? color : "");
    return NULL;
  }
  /* the glyph's longer side is 60% of the square, in the middle (a little above it, for the eye) */
  scale = 76.8 / MAX (g->width, g->height);
  x = (128 - g->width * scale) / 2;
  y = (128 - g->height * scale) / 2;
  return g_strdup_printf ("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"128\" height=\"128\" "
                          "viewBox=\"0 0 128 128\">\n"
                          "  <rect width=\"128\" height=\"128\" rx=\"32\" fill=\"%s\"/>\n"
                          "  <!-- Font Awesome 4.7 \"%s\" (SIL OFL 1.1) -->\n"
                          "  <path fill=\"#ffffff\" transform=\"translate(%.2f %.2f) scale(%.5f)\" d=\"%s\"/>\n"
                          "</svg>\n", hex, g->name, x, y, scale, g->path);
}

static guint
hash (const char *s)
{
  return g_str_hash (s);
}

void
vd_icon_default (const char *app_name, const char *app_id, const char **glyph, char **color)
{
  g_autofree char *lower = g_ascii_strdown (app_name ? app_name : "", -1);
  g_auto (GStrv) words = g_strsplit_set (lower, " -_.,:;/", -1);
  const VdIconGlyph *found = NULL;
  guint h = hash (app_id ? app_id : "");
  guint n = 0;

  /* the table's order decides between two glyphs a name asks for */
  for (const VdIconGlyph *g = vd_icon_glyphs; g->name && !found; g++) {
    g_auto (GStrv) asks = g_strsplit (g->words, " ", -1);

    for (guint i = 0; words[i] && !found; i++)
      if (*words[i] && (g_strv_contains ((const char *const *) asks, words[i]) || !strcmp (words[i], g->name)))
        found = g;
  }
  if (!found) {
    for (const VdIconGlyph *g = vd_icon_glyphs; g->name; g++)
      n++;
    found = &vd_icon_glyphs[h % n];
  }
  *glyph = found->name;
  *color = g_strdup (palette[(h >> 8) % G_N_ELEMENTS (palette)]);
}
