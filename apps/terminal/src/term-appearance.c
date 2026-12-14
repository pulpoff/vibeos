/* The Terminal's looks: see term-appearance.h */
#include "term-appearance.h"

#include <glib/gi18n.h>
#include <string.h>

/* black first: a phone's OLED screen is then dark all over, and the default */
const TermBackground term_backgrounds[] = {
  { "black",    N_("Black"),       "#000000" },
  { "dark",     N_("Dark gray"),   "#1e1e1e" },
  { "midnight", N_("Midnight"),    "#00212b" },
  { "theme",    N_("Theme"), NULL },
};
const guint term_n_backgrounds = G_N_ELEMENTS (term_backgrounds);

const TermColors term_colour_schemes[] = {
  { "gnome", "GNOME", {
      "#241f31", "#c01c28", "#2ec27e", "#f5c211", "#1e78e4", "#9841bb", "#0ab9dc", "#c0bfbc",
      "#5e5c64", "#ed333b", "#57e389", "#f8e45c", "#51a1ff", "#c061cb", "#4fd2fd", "#f6f5f4" } },
  { "tango", "Tango", {
      "#000000", "#cc0000", "#4e9a06", "#c4a000", "#3465a4", "#75507b", "#06989a", "#d3d7cf",
      "#555753", "#ef2929", "#8ae234", "#fce94f", "#729fcf", "#ad7fa8", "#34e2e2", "#eeeeec" } },
  { "xterm", "XTerm", {
      "#000000", "#cd0000", "#00cd00", "#cdcd00", "#0000ee", "#cd00cd", "#00cdcd", "#e5e5e5",
      "#7f7f7f", "#ff0000", "#00ff00", "#ffff00", "#5c5cff", "#ff00ff", "#00ffff", "#ffffff" } },
  { "solarized", "Solarized", {
      "#073642", "#dc322f", "#859900", "#b58900", "#268bd2", "#d33682", "#2aa198", "#eee8d5",
      "#002b36", "#cb4b16", "#586e75", "#657b83", "#839496", "#6c71c4", "#93a1a1", "#fdf6e3" } },
  { "dracula", "Dracula", {
      "#21222c", "#ff5555", "#50fa7b", "#f1fa8c", "#bd93f9", "#ff79c6", "#8be9fd", "#f8f8f2",
      "#6272a4", "#ff6e6e", "#69ff94", "#ffffa5", "#d6acff", "#ff92df", "#a4ffff", "#ffffff" } },
  { "nord", "Nord", {
      "#3b4252", "#bf616a", "#a3be8c", "#ebcb8b", "#81a1c1", "#b48ead", "#88c0d0", "#e5e9f0",
      "#4c566a", "#bf616a", "#a3be8c", "#ebcb8b", "#81a1c1", "#b48ead", "#8fbcbb", "#eceff4" } },
  { "gruvbox", "Gruvbox", {
      "#282828", "#cc241d", "#98971a", "#d79921", "#458588", "#b16286", "#689d6a", "#a89984",
      "#928374", "#fb4934", "#b8bb26", "#fabd2f", "#83a598", "#d3869b", "#8ec07c", "#ebdbb2" } },
  { "monokai", "Monokai", {
      "#272822", "#f92672", "#a6e22e", "#f4bf75", "#66d9ef", "#ae81ff", "#a1efe4", "#f8f8f2",
      "#75715e", "#f92672", "#a6e22e", "#f4bf75", "#66d9ef", "#ae81ff", "#a1efe4", "#f9f8f5" } },
};
const guint term_n_colour_schemes = G_N_ELEMENTS (term_colour_schemes);

const int term_font_sizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24 };
const guint term_n_font_sizes = G_N_ELEMENTS (term_font_sizes);

guint
term_background_index (const char *id)
{
  for (guint i = 0; id && i < term_n_backgrounds; i++)
    if (!strcmp (term_backgrounds[i].id, id))
      return i;
  return 0;
}

guint
term_colors_index (const char *id)
{
  for (guint i = 0; id && i < term_n_colour_schemes; i++)
    if (!strcmp (term_colour_schemes[i].id, id))
      return i;
  return 0;
}

const TermBackground *
term_background_find (const char *id)
{
  return &term_backgrounds[term_background_index (id)];
}

const TermColors *
term_colors_find (const char *id)
{
  return &term_colour_schemes[term_colors_index (id)];
}
