/* The app tiles of a strip (New apps, Similar apps): every tile as wide as asked, whatever its name, and its icon a
 * square of that width. A long name ("English speech recognition (Parakeet)") used to make its tile as wide as the
 * name's two lines unshortened when the strip asked its tiles their width for its height, and the icon was stretched
 * across that width. Names in every language Software is in, left to right and right to left, a word longer than a
 * line, at strip heights from tight to roomy. Needs a display (GDK_BACKEND=broadway with gtk4-broadwayd will do);
 * without one it is skipped (77). Nothing is shown: the strip is measured and laid out off screen. */
#include "sw-image.h"
#include "sw-widgets.h"

#include <stdio.h>

#define TILE 76                 /* sw-featured.c's TILE_W, sw-app-page.c's Similar apps */

static int bad;

#define CHECK(cond, ...) do { if (!(cond)) { bad++; printf ("FAILED: " __VA_ARGS__); printf ("\n"); } } while (0)

/* long names as the store gives them in each of Software's languages, and the apps' short ones */
static const char *names[] = {
  "VibeGram", "Car", "Podcasts",
  "English speech recognition (Parakeet)", "Ukrainian speech recognition", "Hebrew speech recognition",
  "Spracherkennung für Englisch (Parakeet)", "Reconocimiento de voz en inglés (Parakeet)",
  "Reconnaissance vocale de l'anglais (Parakeet)", "Riconoscimento vocale inglese (Parakeet)",
  "Engelse spraakherkenning (Parakeet)", "Распознавание английской речи (Parakeet)",
  "Rozpoznawanie mowy angielskiej (Parakeet)", "זיהוי דיבור באנגלית (Parakeet)",
  "Розпізнавання англійського мовлення (Parakeet)",
  "Donaudampfschifffahrtsgesellschaftskapitänsmützenhalter", "GstPipelineStudio", "Vibe developer tools",
};

static JsonObject *
app (const char *name, int i)
{
  JsonObject *o = json_object_new ();
  g_autofree char *id = g_strdup_printf ("test.App%d", i);
  g_autofree char *package = g_strdup_printf ("test-app-%d", i);

  json_object_set_string_member (o, "id", id);
  json_object_set_string_member (o, "package", package);
  json_object_set_string_member (o, "name", name);
  return o;
}

static GtkWidget *
find_image (GtkWidget *widget)
{
  if (SW_IS_IMAGE (widget))
    return widget;
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_image (c);

      if (found)
        return found;
    }
  return NULL;
}

static void
strip_at (int height, GtkTextDirection direction)
{
  GtkWidget *box, *strip;
  GtkWidget *tiles[G_N_ELEMENTS (names)];
  int width = 0, short_w = -1;

  gtk_widget_set_default_direction (direction);
  strip = sw_strip_new (&box);
  g_object_ref_sink (strip);
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      g_autoptr (JsonObject) o = app (names[i], i);

      tiles[i] = sw_app_tile_new (o, TILE);
      gtk_box_append (GTK_BOX (box), tiles[i]);
    }
  /* what each tile asks, at the strip's height and at none */
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      int min, nat, min_h, nat_h;

      gtk_widget_measure (tiles[i], GTK_ORIENTATION_HORIZONTAL, -1, &min, &nat, NULL, NULL);
      if (short_w < 0)
        short_w = nat;          /* VibeGram's: a name on one line */
      CHECK (min == short_w && nat == short_w, "\"%s\": %d..%d wide, VibeGram's tile %d", names[i], min, nat, short_w);
      gtk_widget_measure (tiles[i], GTK_ORIENTATION_VERTICAL, -1, &min_h, &nat_h, NULL, NULL);
      gtk_widget_measure (tiles[i], GTK_ORIENTATION_HORIZONTAL, MAX (height, min_h), &min, &nat, NULL, NULL);
      CHECK (min == short_w && nat == short_w, "\"%s\" at %d px high: %d..%d wide, VibeGram's tile %d", names[i],
             MAX (height, min_h), min, nat, short_w);
    }
  CHECK (short_w >= TILE, "VibeGram's tile is %d wide, less than its icon's %d", short_w, TILE);

  /* laid out at that height, wide enough for all: each tile as wide as the others, its icon square */
  gtk_widget_measure (strip, GTK_ORIENTATION_VERTICAL, -1, &height, NULL, NULL, NULL);
  height = MAX (height, 200);
  gtk_widget_measure (box, GTK_ORIENTATION_HORIZONTAL, height, NULL, &width, NULL, NULL);
  gtk_widget_allocate (strip, MAX (width, 4000), height, -1, NULL);
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    {
      GtkWidget *icon = find_image (tiles[i]);

      CHECK (gtk_widget_get_width (tiles[i]) == short_w, "\"%s\": laid out %d wide, VibeGram's tile %d", names[i],
             gtk_widget_get_width (tiles[i]), short_w);
      CHECK (icon != NULL, "\"%s\": no icon", names[i]);
      if (icon)
        CHECK (gtk_widget_get_width (icon) == TILE && gtk_widget_get_height (icon) == TILE,
               "\"%s\": its icon is %d x %d, not %d x %d", names[i], gtk_widget_get_width (icon),
               gtk_widget_get_height (icon), TILE, TILE);
    }
  g_object_unref (strip);
}

int
main (int argc, char **argv)
{
  if (!gtk_init_check ())
    {
      printf ("skipped: no display\n");
      return 77;
    }
  for (int height = -1; height <= 260; height += height < 0 ? 81 : 20)
    {
      strip_at (height, GTK_TEXT_DIR_LTR);
      strip_at (height, GTK_TEXT_DIR_RTL);
    }
  printf ("%s\n", bad ? "FAILED" : "ok");
  return bad ? 1 : 0;
}
