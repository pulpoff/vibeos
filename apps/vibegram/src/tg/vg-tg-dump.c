/* vg-tg-dump: the drawn pieces' boxes (vg-tg-dump.h) */
#include "vg-tg-dump.h"

#include <json-glib/json-glib.h>

typedef struct {
  char  *id;
  char  *what;
  double x, y, w, h;
} Item;

static struct {
  int         state;   /* 0 not looked, 1 off, 2 on */
  char       *path;
  GHashTable *items;   /* "id what" → Item, in the order first seen (the list) */
  GPtrArray  *order;
  guint       timeout;
} dump;

gboolean
vg_tg_dump_enabled (void)
{
  if (dump.state == 0)
    {
      const char *path = g_getenv ("VG_LAYOUT_DUMP");
      dump.state = path != NULL && *path ? 2 : 1;
      if (dump.state == 2)
        {
          dump.path = g_strdup (path);
          dump.items = g_hash_table_new (g_str_hash, g_str_equal);
          dump.order = g_ptr_array_new ();
        }
    }
  return dump.state == 2;
}

static gboolean
write_now (gpointer data)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *text = NULL;
  g_autoptr (GError) error = NULL;

  dump.timeout = 0;
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "items");
  json_builder_begin_array (b);
  for (guint i = 0; i < dump.order->len; i++)
    {
      Item *item = g_ptr_array_index (dump.order, i);
      json_builder_begin_object (b);
      json_builder_set_member_name (b, "id");
      json_builder_add_string_value (b, item->id);
      json_builder_set_member_name (b, "what");
      json_builder_add_string_value (b, item->what);
      json_builder_set_member_name (b, "x");
      json_builder_add_double_value (b, item->x);
      json_builder_set_member_name (b, "y");
      json_builder_add_double_value (b, item->y);
      json_builder_set_member_name (b, "w");
      json_builder_add_double_value (b, item->w);
      json_builder_set_member_name (b, "h");
      json_builder_add_double_value (b, item->h);
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  json_generator_set_pretty (gen, TRUE);
  text = json_generator_to_data (gen, NULL);
  if (!g_file_set_contents (dump.path, text, -1, &error))
    g_warning ("VG_LAYOUT_DUMP: %s", error->message);
  return G_SOURCE_REMOVE;
}

void
vg_tg_dump_rect (GtkWidget *widget, const char *what, double x, double y, double w, double h)
{
  GtkWidget *root;
  graphene_rect_t out;
  g_autofree char *key = NULL;
  Item *item;

  if (!vg_tg_dump_enabled () || widget == NULL)
    return;
  root = GTK_WIDGET (gtk_widget_get_root (widget));
  if (root == NULL)
    return;
  /* the piece's corners in the window (no rotation in VibeGram's widgets) */
  {
    graphene_point_t far;
    if (!gtk_widget_compute_point (widget, root, &GRAPHENE_POINT_INIT (x, y), &out.origin) ||
        !gtk_widget_compute_point (widget, root, &GRAPHENE_POINT_INIT (x + w, y + h), &far))
      return;
    out.size = (graphene_size_t) { far.x - out.origin.x, far.y - out.origin.y };
  }
  key = g_strdup_printf ("%p %s", (void *) widget, what);
  item = g_hash_table_lookup (dump.items, key);
  if (item == NULL)
    {
      item = g_new0 (Item, 1);
      item->id = g_strdup_printf ("%s@%p", G_OBJECT_TYPE_NAME (widget), (void *) widget);
      item->what = g_strdup (what);
      g_hash_table_insert (dump.items, g_steal_pointer (&key), item);
      g_ptr_array_add (dump.order, item);
    }
  else if (item->x == out.origin.x && item->y == out.origin.y && item->w == out.size.width &&
           item->h == out.size.height)
    return;
  item->x = out.origin.x;
  item->y = out.origin.y;
  item->w = out.size.width;
  item->h = out.size.height;
  if (dump.timeout != 0)
    g_source_remove (dump.timeout);
  dump.timeout = g_timeout_add (500, write_now, NULL);
}
