/* nt-seed DIR: a folder of sample notes for the screenshots (tests/screenshots.sh): text, lists, a photo, a drawing, a
 * recording, colours, backgrounds, labels, reminders, pinned, archived and in the Trash. Written with the store, so
 * they are what the app writes; the pictures are drawn here with cairo. */
#include "nt-store.h"

#include <cairo.h>
#include <math.h>
#include <string.h>

static gint64 now_s;

static NtNote *
note (NtStore *store, const char *title, const char *text, NtColor color, gint64 age_minutes)
{
  NtNote *n = nt_store_create (store);

  n->title = g_strdup (title);
  n->text = g_strdup (text ? text : "");
  n->color = color;
  n->edited = (now_s - age_minutes * 60) * G_USEC_PER_SEC;
  n->created = n->edited;
  return n;
}

static void
items (NtNote *n, const char *const *list)
{
  n->is_list = TRUE;
  for (guint i = 0; list[i]; i++)
    {
      gboolean checked = list[i][0] == '+';
      NtItem *item = nt_note_insert_item (n, -1, list[i] + (checked ? 1 : 0));

      item->checked = checked;
    }
}

static NtLabel *
label (NtStore *store, const char *name)
{
  NtLabel *l = nt_store_find_label_by_name (store, name);

  return l ? l : nt_store_add_label (store, name);
}

static void
add_label (NtStore *store, NtNote *n, const char *name)
{
  nt_note_set_label (n, label (store, name)->id, TRUE);
}

static void
save (NtStore *store, NtNote *n)
{
  nt_store_save (store, n);
}

/* a "photo": a lake at dusk */
static void
photo (NtStore *store, NtNote *n)
{
  g_autofree char *dir = nt_store_attachment_dir (store, n);
  g_autofree char *name = nt_store_new_attachment_name (store, n, "image", "png");
  g_autofree char *path = g_build_filename (dir, name, NULL);
  cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 800, 520);
  cairo_t *cr = cairo_create (s);
  cairo_pattern_t *sky = cairo_pattern_create_linear (0, 0, 0, 300);
  NtAttachment *a;

  cairo_pattern_add_color_stop_rgb (sky, 0, 0.98, 0.72, 0.45);
  cairo_pattern_add_color_stop_rgb (sky, 1, 0.55, 0.62, 0.86);
  cairo_set_source (cr, sky);
  cairo_paint (cr);
  cairo_pattern_destroy (sky);
  cairo_set_source_rgb (cr, 1, 0.9, 0.6);
  cairo_arc (cr, 560, 250, 60, 0, 2 * M_PI);
  cairo_fill (cr);
  cairo_set_source_rgb (cr, 0.22, 0.32, 0.3);
  cairo_move_to (cr, 0, 300);
  cairo_curve_to (cr, 150, 200, 300, 260, 420, 230);
  cairo_curve_to (cr, 560, 200, 680, 280, 800, 250);
  cairo_line_to (cr, 800, 320);
  cairo_line_to (cr, 0, 320);
  cairo_fill (cr);
  cairo_set_source_rgb (cr, 0.25, 0.4, 0.6);
  cairo_rectangle (cr, 0, 300, 800, 220);
  cairo_fill (cr);
  cairo_set_source_rgba (cr, 1, 0.9, 0.6, 0.5);
  for (int i = 0; i < 6; i++)
    {
      cairo_rectangle (cr, 520 - i * 6, 320 + i * 26, 80 + i * 12, 4);
      cairo_fill (cr);
    }
  cairo_destroy (cr);
  cairo_surface_write_to_png (s, path);
  cairo_surface_destroy (s);
  a = nt_attachment_new (NT_ATTACHMENT_IMAGE, name);
  a->width = 800;
  a->height = 520;
  g_ptr_array_add (n->attachments, a);
}

/* a drawing: a house, with its strokes (nt-drawing.c's format) */
static void
drawing (NtStore *store, NtNote *n)
{
  static const double house[][2] = {
    { 260, 620 }, { 260, 380 }, { 540, 180 }, { 820, 380 }, { 820, 620 }, { 260, 620 },
  };
  static const double door[][2] = { { 480, 620 }, { 480, 480 }, { 600, 480 }, { 600, 620 } };
  g_autofree char *dir = nt_store_attachment_dir (store, n);
  g_autofree char *name = nt_store_new_attachment_name (store, n, "drawing", "png");
  g_autofree char *base = g_strndup (name, strlen (name) - 4);
  g_autofree char *strokes = g_strconcat (base, ".ink.json", NULL);
  g_autofree char *path = g_build_filename (dir, name, NULL);
  g_autofree char *ink_path = g_build_filename (dir, strokes, NULL);
  GString *json = g_string_new ("{\"format\":1,\"width\":1080,\"height\":810,\"strokes\":[");
  cairo_surface_t *s = cairo_image_surface_create (CAIRO_FORMAT_RGB24, 1080, 810);
  cairo_t *cr = cairo_create (s);
  NtAttachment *a;

  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_paint (cr);
  cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
  cairo_set_source_rgb (cr, 0.13, 0.13, 0.13);
  cairo_set_line_width (cr, 10);
  g_string_append (json, "{\"tool\":\"pen\",\"color\":\"#212121\",\"size\":10,\"points\":[");
  for (guint i = 0; i < G_N_ELEMENTS (house); i++)
    {
      cairo_line_to (cr, house[i][0], house[i][1]);
      g_string_append_printf (json, "%s%g,%g", i ? "," : "", house[i][0], house[i][1]);
    }
  cairo_stroke (cr);
  g_string_append (json, "]},{\"tool\":\"marker\",\"color\":\"#D32F2F\",\"size\":16,\"points\":[");
  cairo_set_source_rgb (cr, 0.83, 0.18, 0.18);
  cairo_set_line_width (cr, 16);
  for (guint i = 0; i < G_N_ELEMENTS (door); i++)
    {
      cairo_line_to (cr, door[i][0], door[i][1]);
      g_string_append_printf (json, "%s%g,%g", i ? "," : "", door[i][0], door[i][1]);
    }
  cairo_stroke (cr);
  g_string_append (json, "]},{\"tool\":\"highlighter\",\"color\":\"#FFEB3B\",\"size\":40,\"points\":[");
  cairo_set_source_rgba (cr, 1, 0.92, 0.23, 0.5);
  cairo_set_line_width (cr, 40);
  for (int i = 0; i <= 20; i++)
    {
      double x = 120 + i * 42, y = 700 + 18 * sin (i * 0.9);

      cairo_line_to (cr, x, y);
      g_string_append_printf (json, "%s%g,%g", i ? "," : "", x, y);
    }
  cairo_stroke (cr);
  g_string_append (json, "]}]}");
  cairo_destroy (cr);
  cairo_surface_write_to_png (s, path);
  cairo_surface_destroy (s);
  nt_store_write_file (ink_path, json->str, NULL);
  g_string_free (json, TRUE);
  a = nt_attachment_new (NT_ATTACHMENT_DRAWING, name);
  a->strokes = g_strdup (strokes);
  a->width = 1080;
  a->height = 810;
  g_ptr_array_add (n->attachments, a);
}

/* a recording: its chip and its row; the file is a stand-in */
static void
recording (NtStore *store, NtNote *n, double seconds)
{
  g_autofree char *dir = nt_store_attachment_dir (store, n);
  g_autofree char *name = nt_store_new_attachment_name (store, n, "audio", "ogg");
  g_autofree char *path = g_build_filename (dir, name, NULL);
  NtAttachment *a;

  g_file_set_contents (path, "", 0, NULL);
  a = nt_attachment_new (NT_ATTACHMENT_AUDIO, name);
  a->duration = seconds;
  g_ptr_array_add (n->attachments, a);
}

/* today (or tomorrow, `days` on) at h:m, local time */
static gint64
at (int days, int h, int m)
{
  g_autoptr(GDateTime) now = g_date_time_new_now_local ();
  g_autoptr(GDateTime) day = g_date_time_new_local (g_date_time_get_year (now), g_date_time_get_month (now),
                                                    g_date_time_get_day_of_month (now), h, m, 0);
  g_autoptr(GDateTime) t = g_date_time_add_days (day, days);

  return g_date_time_to_unix (t);
}

int
main (int argc, char **argv)
{
  g_autoptr(GError) error = NULL;
  NtStore *store;
  NtNote *n;

  if (argc != 2)
    {
      g_printerr ("nt-seed DIR\n");
      return 2;
    }
  now_s = g_get_real_time () / G_USEC_PER_SEC;
  store = nt_store_new (argv[1], &error);
  if (!store)
    {
      g_printerr ("%s\n", error->message);
      return 1;
    }

  n = note (store, "Lake weekend", "Pack the tent, the stove and warm socks. Leave by 8 so we get the spot by the "
            "water.", NT_COLOR_BLUE, 600);
  photo (store, n);
  n->pinned = TRUE;
  n->reminder.time = at (1, 8, 0);
  add_label (store, n, "Travel");
  save (store, n);

  n = note (store, "Groceries", NULL, NT_COLOR_YELLOW, 30);
  items (n, (const char *const[]) { "Oat milk", "Bread", "Eggs (12)", "Tomatoes", "+Coffee beans", "+Apples",
                                    "Basil", NULL });
  n->pinned = TRUE;
  n->background = NT_BACKGROUND_GROCERIES;
  add_label (store, n, "Home");
  save (store, n);

  n = note (store, "Garden ideas", "Raised beds along the fence, a bench under the pear tree, and lavender by the "
            "path. Ask Sam about the old bricks.\n\nCompost bin behind the shed?", NT_COLOR_GREEN, 1500);
  save (store, n);

  n = note (store, "", "Book club: \"The Left Hand of Darkness\", chapters 1 to 6, Thursday at Ana's.",
            NT_COLOR_PURPLE, 2400);
  add_label (store, n, "Friends");
  n->reminder.time = at (3, 19, 30);
  save (store, n);

  n = note (store, "House plan", NULL, NT_COLOR_DEFAULT, 3000);
  drawing (store, n);
  add_label (store, n, "Home");
  save (store, n);

  n = note (store, "Call the plumber", "The kitchen tap drips again, ask about Saturday morning.", NT_COLOR_DEFAULT,
            200);
  recording (store, n, 42);
  save (store, n);

  n = note (store, "Pancakes", NULL, NT_COLOR_ORANGE, 5000);
  items (n, (const char *const[]) { "2 eggs", "250 ml milk", "125 g flour", "A pinch of salt", "Butter for the pan",
                                    NULL });
  n->background = NT_BACKGROUND_RECIPES;
  add_label (store, n, "Recipes");
  save (store, n);

  n = note (store, "Weekly review", "Inbox to zero, plan the week, water the plants.", NT_COLOR_DEFAULT, 9000);
  n->reminder.time = at (-2, 18, 0);
  n->reminder.repeat = NT_REPEAT_WEEKLY;
  save (store, n);

  n = note (store, "Wi-Fi at the cottage", "Network: Birchwood\nPassword is on the fridge", NT_COLOR_GREY, 20000);
  save (store, n);

  n = note (store, "Packing", NULL, NT_COLOR_TEAL, 12000);
  items (n, (const char *const[]) { "Passport", "Chargers", "+Tickets", "Sunscreen", NULL });
  n->background = NT_BACKGROUND_TRAVEL;
  add_label (store, n, "Travel");
  save (store, n);

  n = note (store, "Birthday gifts", "Mum: a scarf. Leo: the drawing set.", NT_COLOR_PINK, 40000);
  n->background = NT_BACKGROUND_CELEBRATION;
  save (store, n);

  n = note (store, "Old addresses", "Moved in 2019.", NT_COLOR_DEFAULT, 90000);
  n->archived = TRUE;
  save (store, n);

  n = note (store, "Draft", "Not needed any more.", NT_COLOR_DEFAULT, 4000);
  save (store, n);
  nt_store_trash (store, n, now_s - 2 * 24 * 3600);

  nt_store_flush (store);
  g_object_unref (store);
  return 0;
}
