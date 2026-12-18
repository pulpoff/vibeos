/* A drawing (nt-drawing.h). */
#include "nt-drawing.h"
#include "nt-store.h"
#include "nt-thumbs.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define PAGE_W 1080.0           /* the page's width in its own units, the picture's in pixels */
#define SAVE_DELAY_MS 1200

typedef enum { TOOL_PEN, TOOL_MARKER, TOOL_HIGHLIGHTER, TOOL_ERASER, N_TOOLS } Tool;

static const char *const tool_ids[N_TOOLS] = { "pen", "marker", "highlighter", "eraser" };
static const double sizes[N_TOOLS][5] = {
  { 3, 6, 10, 16, 24 },
  { 12, 18, 26, 36, 48 },
  { 24, 32, 44, 58, 72 },
  { 16, 30, 48, 72, 110 },
};
static const char *const inks[] = {
  "#000000", "#5F6368", "#D93025", "#F29900", "#F9D71C", "#188038", "#12B5CB", "#1A73E8", "#A142F4", "#E52592",
  "#8D6E63", "#FFFFFF",
};

typedef struct {
  Tool tool;
  GdkRGBA color;
  double size;
  GArray *points;               /* double x, y, x, y … in page units */
} Stroke;

static void
stroke_free (Stroke *s)
{
  g_array_unref (s->points);
  g_free (s);
}

static Stroke *
stroke_copy (const Stroke *s)
{
  Stroke *c = g_new0 (Stroke, 1);

  *c = *s;
  c->points = g_array_copy (s->points);
  return c;
}

/* ---- drawing strokes --------------------------------------------------------------------------------------------- */

static void
trace (cairo_t *cr, const Stroke *s)
{
  const double *p = (const double *) s->points->data;
  guint n = s->points->len / 2;

  if (n == 0)
    return;
  cairo_move_to (cr, p[0], p[1]);
  if (n == 1)
    {
      /* a dot */
      cairo_line_to (cr, p[0] + 0.01, p[1]);
      return;
    }
  /* through the midpoints, the points as controls: a smooth line */
  for (guint i = 1; i + 1 < n; i++)
    {
      double mx = (p[2 * i] + p[2 * i + 2]) / 2, my = (p[2 * i + 1] + p[2 * i + 3]) / 2;
      double x0, y0;

      cairo_get_current_point (cr, &x0, &y0);
      cairo_curve_to (cr, x0 + 2.0 / 3 * (p[2 * i] - x0), y0 + 2.0 / 3 * (p[2 * i + 1] - y0),
                      mx + 2.0 / 3 * (p[2 * i] - mx), my + 2.0 / 3 * (p[2 * i + 1] - my), mx, my);
    }
  cairo_line_to (cr, p[2 * n - 2], p[2 * n - 1]);
}

static void
draw_stroke (cairo_t *cr, const Stroke *s)
{
  cairo_save (cr);
  trace (cr, s);
  cairo_set_line_width (cr, s->size);
  cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
  switch (s->tool)
    {
    case TOOL_ERASER:
      cairo_set_operator (cr, CAIRO_OPERATOR_CLEAR);
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      break;
    case TOOL_HIGHLIGHTER:
      /* see-through, square ended, and never darker where it crosses itself (one path) */
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_SQUARE);
      gdk_cairo_set_source_rgba (cr, &(GdkRGBA) { s->color.red, s->color.green, s->color.blue, 0.4f });
      break;
    default:
      cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
      gdk_cairo_set_source_rgba (cr, &s->color);
      break;
    }
  cairo_stroke (cr);
  cairo_restore (cr);
}

/* the ink of `strokes` on a clear layer: an eraser clears the ink, never the page under it */
static cairo_surface_t *
ink_layer (GPtrArray *strokes, int width, int height, double scale)
{
  cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, width, height);
  cairo_t *cr = cairo_create (surface);

  cairo_scale (cr, scale, scale);
  for (guint i = 0; i < strokes->len; i++)
    draw_stroke (cr, strokes->pdata[i]);
  cairo_destroy (cr);
  return surface;
}

/* ---- the strokes' file ------------------------------------------------------------------------------------------- */

static char *
strokes_to_json (GPtrArray *strokes, double height)
{
  g_autoptr(JsonBuilder) b = json_builder_new ();
  g_autoptr(JsonGenerator) gen = json_generator_new ();
  g_autoptr(JsonNode) root = NULL;

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "format");
  json_builder_add_int_value (b, 1);
  json_builder_set_member_name (b, "width");
  json_builder_add_double_value (b, PAGE_W);
  json_builder_set_member_name (b, "height");
  json_builder_add_double_value (b, height);
  json_builder_set_member_name (b, "strokes");
  json_builder_begin_array (b);
  for (guint i = 0; i < strokes->len; i++)
    {
      Stroke *s = strokes->pdata[i];
      g_autofree char *color = g_strdup_printf ("#%02X%02X%02X", (int) round (s->color.red * 255),
                                                (int) round (s->color.green * 255), (int) round (s->color.blue * 255));
      const double *p = (const double *) s->points->data;

      json_builder_begin_object (b);
      json_builder_set_member_name (b, "tool");
      json_builder_add_string_value (b, tool_ids[s->tool]);
      json_builder_set_member_name (b, "color");
      json_builder_add_string_value (b, color);
      json_builder_set_member_name (b, "size");
      json_builder_add_double_value (b, s->size);
      json_builder_set_member_name (b, "points");
      json_builder_begin_array (b);
      for (guint k = 0; k < s->points->len; k++)
        json_builder_add_double_value (b, round (p[k] * 10) / 10);
      json_builder_end_array (b);
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  return json_generator_to_data (gen, NULL);
}


static JsonArray *
array_member (JsonObject *o, const char *name)
{
  JsonNode *node = json_object_get_member (o, name);

  return node && JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
}

static GPtrArray *
strokes_from_json (const char *json, double *height)
{
  g_autoptr(JsonParser) parser = json_parser_new ();
  GPtrArray *strokes = g_ptr_array_new_with_free_func ((GDestroyNotify) stroke_free);
  JsonObject *root;
  JsonArray *list;

  *height = 0;
  if (!json || !json_parser_load_from_data (parser, json, -1, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    return strokes;
  root = json_node_get_object (json_parser_get_root (parser));
  *height = json_object_get_double_member_with_default (root, "height", 0);
  list = array_member (root, "strokes");
  for (guint i = 0; list && i < json_array_get_length (list); i++)
    {
      JsonNode *node = json_array_get_element (list, i);
      JsonObject *o;
      JsonArray *points;
      Stroke *s;
      const char *tool;

      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      o = json_node_get_object (node);
      s = g_new0 (Stroke, 1);
      tool = json_object_get_string_member_with_default (o, "tool", "pen");
      for (int t = 0; t < N_TOOLS; t++)
        if (!g_strcmp0 (tool, tool_ids[t]))
          s->tool = t;
      if (!gdk_rgba_parse (&s->color, json_object_get_string_member_with_default (o, "color", "#000000")))
        gdk_rgba_parse (&s->color, "#000000");
      s->size = CLAMP (json_object_get_double_member_with_default (o, "size", 6), 0.5, 400);
      s->points = g_array_new (FALSE, FALSE, sizeof (double));
      points = array_member (o, "points");
      for (guint k = 0; points && k + 1 < json_array_get_length (points); k += 2)
        {
          JsonNode *x = json_array_get_element (points, k), *y = json_array_get_element (points, k + 1);
          double xy[2];

          if (!JSON_NODE_HOLDS_VALUE (x) || !JSON_NODE_HOLDS_VALUE (y))
            continue;
          xy[0] = json_node_get_double (x);
          xy[1] = json_node_get_double (y);
          g_array_append_vals (s->points, xy, 2);
        }
      g_ptr_array_add (strokes, s);
    }
  return strokes;
}

static gboolean
write_png (GPtrArray *strokes, double height, const char *path, GError **error)
{
  int w = (int) PAGE_W, h = (int) ceil (height);
  cairo_surface_t *ink = ink_layer (strokes, w, h, 1);
  cairo_surface_t *page = cairo_image_surface_create (CAIRO_FORMAT_RGB24, w, h);
  cairo_t *cr = cairo_create (page);
  g_autofree char *tmp = g_strconcat (path, ".tmp", NULL);
  cairo_status_t status;

  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_paint (cr);
  cairo_set_source_surface (cr, ink, 0, 0);
  cairo_paint (cr);
  cairo_destroy (cr);
  cairo_surface_destroy (ink);
  status = cairo_surface_write_to_png (page, tmp);
  cairo_surface_destroy (page);
  if (status != CAIRO_STATUS_SUCCESS || g_rename (tmp, path) != 0)
    {
      g_unlink (tmp);
      g_set_error (error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "Could not write %s", path);
      return FALSE;
    }
  return TRUE;
}

gboolean
nt_drawing_render (const char *strokes_json, const char *path, GError **error)
{
  double height;
  g_autoptr(GPtrArray) strokes = strokes_from_json (strokes_json, &height);

  return write_png (strokes, height > 0 ? height : PAGE_W, path, error);
}

/* ---- the canvas ------------------------------------------------------------------------------------------------ */

typedef struct {
  NtApp *app;
  NtNote *note;
  char *file;                   /* the attachment's picture, NULL until the first save of a new drawing */
  GCallback done;
  GObject *owner;
  GtkWidget *page, *canvas, *undo, *redo, *options, *sizes_box, *colors_box, *tools[N_TOOLS], *clear;
  GPtrArray *strokes, *redone;
  Stroke *current;
  Tool tool;
  GdkRGBA color[N_TOOLS];
  int size[N_TOOLS];
  double height;                /* the page's, in its units: set at the first layout of a new drawing */
  cairo_surface_t *cache;       /* the ink of the strokes, at the canvas's size */
  int cache_w, cache_h;
  guint save_id;
  gboolean dirty, finished;
} Drawing;

static void
drawing_free (Drawing *d)
{
  g_clear_handle_id (&d->save_id, g_source_remove);
  g_clear_pointer (&d->cache, cairo_surface_destroy);
  g_clear_pointer (&d->current, stroke_free);
  g_ptr_array_unref (d->strokes);
  g_ptr_array_unref (d->redone);
  nt_note_unref (d->note);
  g_clear_object (&d->owner);
  g_free (d->file);
  g_free (d);
}

static double
view_scale (Drawing *d, double *ox, double *oy)
{
  double w = gtk_widget_get_width (d->canvas), h = gtk_widget_get_height (d->canvas);
  double scale = w / PAGE_W;

  if (d->height > 0 && d->height * scale > h)
    scale = h / d->height;
  *ox = (w - PAGE_W * scale) / 2;
  *oy = 0;
  return scale;
}

static void
invalidate (Drawing *d)
{
  g_clear_pointer (&d->cache, cairo_surface_destroy);
  gtk_widget_queue_draw (d->canvas);
}

static void
draw_canvas (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  Drawing *d = data;
  double ox, oy, scale;
  int device = (int) ceil (vibeos_device_scale (d->canvas));

  if (d->height <= 0 && width > 0)
    d->height = PAGE_W * height / width;
  scale = view_scale (d, &ox, &oy);
  /* the page, white */
  cairo_set_source_rgb (cr, 1, 1, 1);
  cairo_rectangle (cr, ox, oy, PAGE_W * scale, d->height * scale);
  cairo_fill (cr);
  if (!d->cache || d->cache_w != width * device || d->cache_h != height * device)
    {
      g_clear_pointer (&d->cache, cairo_surface_destroy);
      d->cache_w = width * device;
      d->cache_h = height * device;
      d->cache = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, d->cache_w, d->cache_h);
      {
        cairo_t *c = cairo_create (d->cache);

        cairo_scale (c, device, device);
        cairo_translate (c, ox, oy);
        cairo_scale (c, scale, scale);
        for (guint i = 0; i < d->strokes->len; i++)
          draw_stroke (c, d->strokes->pdata[i]);
        cairo_destroy (c);
      }
    }
  if (d->current && d->current->tool == TOOL_ERASER)
    {
      /* the eraser clears a copy of the ink as it goes */
      cairo_surface_t *live = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, d->cache_w, d->cache_h);
      cairo_t *c = cairo_create (live);

      cairo_set_source_surface (c, d->cache, 0, 0);
      cairo_paint (c);
      cairo_scale (c, device, device);
      cairo_translate (c, ox, oy);
      cairo_scale (c, scale, scale);
      draw_stroke (c, d->current);
      cairo_destroy (c);
      cairo_save (cr);
      cairo_scale (cr, 1.0 / device, 1.0 / device);
      cairo_set_source_surface (cr, live, 0, 0);
      cairo_paint (cr);
      cairo_restore (cr);
      cairo_surface_destroy (live);
      return;
    }
  cairo_save (cr);
  cairo_scale (cr, 1.0 / device, 1.0 / device);
  cairo_set_source_surface (cr, d->cache, 0, 0);
  cairo_paint (cr);
  cairo_restore (cr);
  if (d->current)
    {
      cairo_translate (cr, ox, oy);
      cairo_scale (cr, scale, scale);
      draw_stroke (cr, d->current);
    }
}

static void
sync_history (Drawing *d)
{
  gtk_widget_set_sensitive (d->undo, d->strokes->len > 0);
  gtk_widget_set_sensitive (d->redo, d->redone->len > 0);
}

/* ---- saving ------------------------------------------------------------------------------------------------------ */

static void
save (Drawing *d)
{
  g_autofree char *json = NULL, *png = NULL, *json_path = NULL, *dir = NULL;
  g_autoptr(GError) error = NULL;
  NtAttachment *a;

  g_clear_handle_id (&d->save_id, g_source_remove);
  if (!d->dirty || d->height <= 0)
    return;
  /* a new drawing left empty adds nothing */
  if (!d->file && d->strokes->len == 0)
    return;
  if (nt_store_lookup (d->app->store, d->note->id) != d->note)
    return;
  dir = nt_store_attachment_dir (d->app->store, d->note);
  g_mkdir_with_parents (dir, 0700);
  a = d->file ? nt_note_find_attachment (d->note, d->file) : NULL;
  if (!a)
    {
      g_free (d->file);
      d->file = nt_store_new_attachment_name (d->app->store, d->note, "drawing", "png");
      a = nt_attachment_new (NT_ATTACHMENT_DRAWING, d->file);
      a->created = g_get_real_time ();
      g_ptr_array_add (d->note->attachments, a);
    }
  if (!a->strokes)
    {
      g_autofree char *base = g_strndup (d->file, strlen (d->file) - strlen (".png"));

      a->strokes = g_strconcat (base, ".ink.json", NULL);
    }
  png = nt_store_attachment_path (d->app->store, d->note, a->file);
  json_path = nt_store_attachment_path (d->app->store, d->note, a->strokes);
  json = strokes_to_json (d->strokes, d->height);
  if (!nt_store_write_file (json_path, json, &error) || !write_png (d->strokes, d->height, png, &error))
    {
      g_warning ("Could not save the drawing: %s", error->message);
      nt_window_snackbar (d->page, _ ("Could not save the drawing"), NULL, NULL, NULL);
      return;
    }
  a->width = (int) PAGE_W;
  a->height = (int) ceil (d->height);
  nt_thumb_forget (png);
  nt_store_touch (d->app->store, d->note);
  d->dirty = FALSE;
}

static void
on_save (gpointer data)
{
  Drawing *d = data;

  d->save_id = 0;
  save (d);
}

static void
changed (Drawing *d)
{
  d->dirty = TRUE;
  sync_history (d);
  g_clear_handle_id (&d->save_id, g_source_remove);
  d->save_id = g_timeout_add_once (SAVE_DELAY_MS, on_save, d);
}

static void
finish (Drawing *d)
{
  if (d->finished)
    return;
  d->finished = TRUE;
  save (d);
  if (d->done)
    ((void (*) (gpointer)) d->done) (d->owner);
}

static void
on_unmap (GtkWidget *page, Drawing *d)
{
  /* the page went (back, Escape, the window closing) */
  finish (d);
}

static void
on_back (GtkWidget *bar, Drawing *d)
{
  finish (d);
  nt_window_pop (d->page);
}

/* ---- the finger, the pen ----------------------------------------------------------------------------------------- */

static void
add_point (Drawing *d, double x, double y)
{
  double ox, oy, scale = view_scale (d, &ox, &oy);
  double p[2] = { (x - ox) / scale, (y - oy) / scale };
  guint n = d->current->points->len;

  /* points closer than half a unit add nothing */
  if (n >= 2)
    {
      double *last = &g_array_index (d->current->points, double, n - 2);

      if (fabs (last[0] - p[0]) < 0.5 && fabs (last[1] - p[1]) < 0.5)
        return;
    }
  g_array_append_vals (d->current->points, p, 2);
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, Drawing *d)
{
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  gtk_widget_set_visible (d->options, FALSE);
  g_clear_pointer (&d->current, stroke_free);
  d->current = g_new0 (Stroke, 1);
  d->current->tool = d->tool;
  d->current->color = d->color[d->tool];
  d->current->size = sizes[d->tool][d->size[d->tool]];
  d->current->points = g_array_new (FALSE, FALSE, sizeof (double));
  add_point (d, x, y);
  gtk_widget_queue_draw (d->canvas);
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, Drawing *d)
{
  double x, y;

  if (!d->current)
    return;
  gtk_gesture_drag_get_start_point (gesture, &x, &y);
  add_point (d, x + dx, y + dy);
  gtk_widget_queue_draw (d->canvas);
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, Drawing *d)
{
  if (!d->current)
    return;
  g_ptr_array_add (d->strokes, g_steal_pointer (&d->current));
  g_ptr_array_set_size (d->redone, 0);
  invalidate (d);
  changed (d);
}

/* ---- the tools --------------------------------------------------------------------------------------------------- */

static void build_options (Drawing *d);

static void
sync_tools (Drawing *d)
{
  for (int t = 0; t < N_TOOLS; t++)
    {
      if (t == (int) d->tool)
        gtk_widget_add_css_class (d->tools[t], "selected");
      else
        gtk_widget_remove_css_class (d->tools[t], "selected");
      gtk_accessible_update_state (GTK_ACCESSIBLE (d->tools[t]), GTK_ACCESSIBLE_STATE_SELECTED, t == (int) d->tool,
                                   -1);
    }
}

static void
on_tool (GtkWidget *button, Drawing *d)
{
  Tool tool = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "nt-tool"));

  /* a second tap on the tool shows its sizes and colours */
  if (tool == d->tool)
    gtk_widget_set_visible (d->options, !gtk_widget_get_visible (d->options));
  d->tool = tool;
  sync_tools (d);
  build_options (d);
}

static void
on_size (GtkWidget *button, Drawing *d)
{
  d->size[d->tool] = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "nt-size"));
  build_options (d);
}

static void
on_ink (GtkWidget *button, Drawing *d)
{
  gdk_rgba_parse (&d->color[d->tool], inks[GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "nt-ink"))]);
  build_options (d);
}

static void
draw_size (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  double r = GPOINTER_TO_INT (data) / 2.0;
  GdkRGBA ink;

  gtk_widget_get_color (GTK_WIDGET (area), &ink);
  gdk_cairo_set_source_rgba (cr, &ink);
  cairo_arc (cr, width / 2.0, height / 2.0, MAX (1.5, r), 0, 2 * G_PI);
  cairo_fill (cr);
}

static void
draw_ink (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  GdkRGBA ink, line = vibeos_color (VIBEOS_OUTLINE);

  gdk_rgba_parse (&ink, inks[GPOINTER_TO_INT (data)]);
  cairo_arc (cr, width / 2.0, height / 2.0, MIN (width, height) / 2.0 - 6, 0, 2 * G_PI);
  gdk_cairo_set_source_rgba (cr, &ink);
  cairo_fill_preserve (cr);
  gdk_cairo_set_source_rgba (cr, &line);
  cairo_set_line_width (cr, 1);
  cairo_stroke (cr);
}

static void
on_clear (GtkWidget *button, Drawing *d)
{
  /* the strokes go to the redo list, so Redo brings them back */
  while (d->strokes->len)
    g_ptr_array_add (d->redone, stroke_copy (g_ptr_array_steal_index (d->strokes, d->strokes->len - 1)));
  invalidate (d);
  changed (d);
}

static void
build_options (Drawing *d)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (d->sizes_box)))
    gtk_box_remove (GTK_BOX (d->sizes_box), child);
  while ((child = gtk_widget_get_first_child (d->colors_box)))
    gtk_box_remove (GTK_BOX (d->colors_box), child);
  for (int i = 0; i < 5; i++)
    {
      GtkWidget *dot = gtk_drawing_area_new ();
      GtkWidget *button;
      g_autofree char *name = g_strdup_printf (_ ("Size %d"), i + 1);

      gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (dot), draw_size,
                                      GINT_TO_POINTER ((int) MIN (36, 4 + i * 7)), NULL);
      gtk_widget_set_size_request (dot, 48, 48);
      button = vibeos_pressable_new (dot);
      gtk_widget_add_css_class (button, "nt-ink-option");
      if (i == d->size[d->tool])
        gtk_widget_add_css_class (button, "selected");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 24);
      gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
      g_object_set_data (G_OBJECT (button), "nt-size", GINT_TO_POINTER (i));
      g_signal_connect (button, "clicked", G_CALLBACK (on_size), d);
      gtk_box_append (GTK_BOX (d->sizes_box), button);
    }
  gtk_widget_set_visible (d->clear, d->tool == TOOL_ERASER);
  gtk_widget_set_visible (d->colors_box, d->tool != TOOL_ERASER);
  if (d->tool == TOOL_ERASER)
    return;
  for (guint i = 0; i < G_N_ELEMENTS (inks); i++)
    {
      GtkWidget *dot = gtk_drawing_area_new ();
      GtkWidget *button;
      GdkRGBA ink;

      gdk_rgba_parse (&ink, inks[i]);
      gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (dot), draw_ink, GINT_TO_POINTER (i), NULL);
      gtk_widget_set_size_request (dot, 44, 44);
      button = vibeos_pressable_new (dot);
      gtk_widget_add_css_class (button, "nt-ink-option");
      if (gdk_rgba_equal (&ink, &d->color[d->tool]))
        gtk_widget_add_css_class (button, "selected");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 22);
      gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, inks[i], -1);
      g_object_set_data (G_OBJECT (button), "nt-ink", GINT_TO_POINTER (i));
      g_signal_connect (button, "clicked", G_CALLBACK (on_ink), d);
      gtk_box_append (GTK_BOX (d->colors_box), button);
    }
}

static void
on_undo (GtkWidget *button, Drawing *d)
{
  if (!d->strokes->len)
    return;
  g_ptr_array_add (d->redone, stroke_copy (d->strokes->pdata[d->strokes->len - 1]));
  g_ptr_array_remove_index (d->strokes, d->strokes->len - 1);
  invalidate (d);
  changed (d);
}

static void
on_redo (GtkWidget *button, Drawing *d)
{
  if (!d->redone->len)
    return;
  g_ptr_array_add (d->strokes, g_ptr_array_steal_index (d->redone, d->redone->len - 1));
  invalidate (d);
  changed (d);
}

GtkWidget *
nt_drawing_page (NtApp *app, NtNote *note, NtAttachment *attachment, GCallback done, gpointer owner)
{
  static const struct { const char *icon, *name; } tools[N_TOOLS] = {
    { "nt-fa-pen-symbolic", N_ ("Pen") },
    { "nt-fa-marker-symbolic", N_ ("Marker") },
    { "nt-fa-highlighter-symbolic", N_ ("Highlighter") },
    { "nt-fa-eraser-symbolic", N_ ("Eraser") },
  };
  Drawing *d = g_new0 (Drawing, 1);
  GtkWidget *bar, *bottom, *spacer, *scrollers;
  GtkGesture *drag = gtk_gesture_drag_new ();

  d->app = app;
  d->note = nt_note_ref (note);
  d->done = done;
  d->owner = owner ? g_object_ref (owner) : NULL;
  d->strokes = g_ptr_array_new_with_free_func ((GDestroyNotify) stroke_free);
  d->redone = g_ptr_array_new_with_free_func ((GDestroyNotify) stroke_free);
  gdk_rgba_parse (&d->color[TOOL_PEN], "#000000");
  gdk_rgba_parse (&d->color[TOOL_MARKER], "#1A73E8");
  gdk_rgba_parse (&d->color[TOOL_HIGHLIGHTER], "#F9D71C");
  d->size[TOOL_PEN] = 1;
  d->size[TOOL_MARKER] = 1;
  d->size[TOOL_HIGHLIGHTER] = 1;
  d->size[TOOL_ERASER] = 2;
  if (attachment)
    {
      d->file = g_strdup (attachment->file);
      if (attachment->strokes)
        {
          g_autofree char *path = nt_store_attachment_path (app->store, note, attachment->strokes);
          g_autofree char *json = NULL;

          if (g_file_get_contents (path, &json, NULL, NULL))
            {
              g_ptr_array_unref (d->strokes);
              d->strokes = strokes_from_json (json, &d->height);
            }
        }
      if (d->height <= 0 && attachment->width > 0)
        d->height = PAGE_W * attachment->height / attachment->width;
    }

  d->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (d->page, "nt-drawing-page");
  g_object_set_data_full (G_OBJECT (d->page), "nt-drawing", d, (GDestroyNotify) drawing_free);
  bar = vibeos_top_bar_new (_ ("Drawing"));
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect (bar, "back", G_CALLBACK (on_back), d);
  d->undo = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "nt-fa-arrow-rotate-left-symbolic");
  nt_icon_button_fit (d->undo);
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->undo), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Undo"), -1);
  g_signal_connect (d->undo, "clicked", G_CALLBACK (on_undo), d);
  d->redo = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "nt-fa-arrow-rotate-right-symbolic");
  nt_icon_button_fit (d->redo);
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->redo), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Redo"), -1);
  g_signal_connect (d->redo, "clicked", G_CALLBACK (on_redo), d);
  gtk_box_append (GTK_BOX (d->page), bar);

  d->canvas = gtk_drawing_area_new ();
  gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (d->canvas), draw_canvas, d, NULL);
  gtk_widget_set_vexpand (d->canvas, TRUE);
  gtk_widget_add_css_class (d->canvas, "nt-canvas");
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->canvas), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Drawing"), -1);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), d);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), d);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), d);
  gtk_widget_add_controller (d->canvas, GTK_EVENT_CONTROLLER (drag));
  gtk_box_append (GTK_BOX (d->page), d->canvas);

  /* the options of the tool in hand: sizes, then colours (or Clear page for the eraser) */
  d->options = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_add_css_class (d->options, "nt-ink-options");
  d->sizes_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_widget_set_halign (d->sizes_box, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (d->options), d->sizes_box);
  d->colors_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  scrollers = spongy_scroll_view_new ();
  gtk_orientable_set_orientation (GTK_ORIENTABLE (scrollers), GTK_ORIENTATION_HORIZONTAL);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scrollers), d->colors_box);
  gtk_box_append (GTK_BOX (d->options), scrollers);
  d->clear = vibeos_text_button_new (_ ("Clear page"));
  gtk_widget_set_halign (d->clear, GTK_ALIGN_CENTER);
  g_signal_connect (d->clear, "clicked", G_CALLBACK (on_clear), d);
  gtk_box_append (GTK_BOX (d->options), d->clear);
  gtk_widget_set_visible (d->options, FALSE);
  gtk_box_append (GTK_BOX (d->page), d->options);

  bottom = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (bottom, "nt-ink-tools");
  spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer, TRUE);
  gtk_box_append (GTK_BOX (bottom), spacer);
  for (int t = 0; t < N_TOOLS; t++)
    {
      d->tools[t] = nt_icon_button (tools[t].icon, _(tools[t].name));
      gtk_widget_add_css_class (d->tools[t], "nt-ink-tool");
      g_object_set_data (G_OBJECT (d->tools[t]), "nt-tool", GINT_TO_POINTER (t));
      g_signal_connect (d->tools[t], "clicked", G_CALLBACK (on_tool), d);
      gtk_box_append (GTK_BOX (bottom), d->tools[t]);
    }
  spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (spacer, TRUE);
  gtk_box_append (GTK_BOX (bottom), spacer);
  gtk_box_append (GTK_BOX (d->page), bottom);
  g_signal_connect (d->page, "unmap", G_CALLBACK (on_unmap), d);
  sync_tools (d);
  build_options (d);
  sync_history (d);
  return d->page;
}
