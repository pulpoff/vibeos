/* pdf-recent: see pdf-recent.h. The file:
 *
 *   { "version": 1, "files": [ { "uri": "file:///…/Report.pdf", "name": "Report.pdf", "title": "…", "page": 3,
 *       "offset": 0.25, "pages": 12, "opened": 1765975000, "locked": false, "bookmarks": [ 2, 5 ] }, … ] }
 *
 * and a book's (an EPUB laid out to the reader's page): "position": 3.25, "marks": [ 1.0, 4.5 ]. */
#include "pdf-recent.h"

#include <errno.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <string.h>

struct _PdfRecent {
  char *path;
  GPtrArray *items;
};

void
pdf_recent_item_free (PdfRecentItem *item)
{
  if (!item)
    return;
  g_free (item->uri);
  g_free (item->name);
  g_free (item->title);
  g_clear_pointer (&item->bookmarks, g_array_unref);
  g_clear_pointer (&item->marks, g_array_unref);
  g_free (item);
}

static PdfRecentItem *
item_new (const char *uri)
{
  PdfRecentItem *item = g_new0 (PdfRecentItem, 1);

  item->uri = g_strdup (uri);
  item->bookmarks = g_array_new (FALSE, FALSE, sizeof (int));
  item->marks = g_array_new (FALSE, FALSE, sizeof (double));
  item->position = -1;
  return item;
}

PdfRecentItem *
pdf_recent_item_copy (const PdfRecentItem *item)
{
  PdfRecentItem *copy = item_new (item->uri);

  copy->name = g_strdup (item->name);
  copy->title = g_strdup (item->title);
  copy->page = item->page;
  copy->offset = item->offset;
  copy->n_pages = item->n_pages;
  copy->opened = item->opened;
  copy->locked = item->locked;
  g_array_append_vals (copy->bookmarks, item->bookmarks->data, item->bookmarks->len);
  copy->position = item->position;
  g_array_append_vals (copy->marks, item->marks->data, item->marks->len);
  return copy;
}

/* the array `name` of `o`, or NULL where it has none */
static JsonArray *
array_member (JsonObject *o, const char *name)
{
  JsonNode *node = json_object_get_member (o, name);

  return node && JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
}

static int
compare_int (gconstpointer a, gconstpointer b)
{
  return *(const int *) a - *(const int *) b;
}

static int
compare_double (gconstpointer a, gconstpointer b)
{
  double x = *(const double *) a, y = *(const double *) b;

  return x < y ? -1 : x > y;
}

static PdfRecentItem *
item_from_json (JsonObject *o)
{
  const char *uri = json_object_get_string_member_with_default (o, "uri", NULL);
  PdfRecentItem *item;
  JsonArray *marks;

  if (!uri || !*uri)
    return NULL;
  item = item_new (uri);
  item->name = g_strdup (json_object_get_string_member_with_default (o, "name", NULL));
  item->title = g_strdup (json_object_get_string_member_with_default (o, "title", NULL));
  item->page = MAX (0, (int) json_object_get_int_member_with_default (o, "page", 0));
  item->offset = CLAMP (json_object_get_double_member_with_default (o, "offset", 0), 0, 1);
  if (isnan (item->offset))
    item->offset = 0;
  item->n_pages = MAX (0, (int) json_object_get_int_member_with_default (o, "pages", 0));
  item->opened = json_object_get_int_member_with_default (o, "opened", 0);
  item->locked = json_object_get_boolean_member_with_default (o, "locked", FALSE);
  marks = array_member (o, "bookmarks");
  for (guint i = 0; marks && i < json_array_get_length (marks); i++)
    {
      JsonNode *node = json_array_get_element (marks, i);
      int page;

      if (!JSON_NODE_HOLDS_VALUE (node) || json_node_get_value_type (node) != G_TYPE_INT64)
        continue;
      page = (int) json_node_get_int (node);
      if (page >= 0)
        g_array_append_val (item->bookmarks, page);
    }
  g_array_sort (item->bookmarks, compare_int);
  item->position = json_object_get_double_member_with_default (o, "position", -1);
  if (isnan (item->position) || item->position < 0)
    item->position = -1;
  marks = array_member (o, "marks");
  for (guint i = 0; marks && i < json_array_get_length (marks); i++)
    {
      JsonNode *node = json_array_get_element (marks, i);
      double position;

      if (!JSON_NODE_HOLDS_VALUE (node) || (json_node_get_value_type (node) != G_TYPE_DOUBLE
                                            && json_node_get_value_type (node) != G_TYPE_INT64))
        continue;
      position = json_node_get_double (node);
      if (!isnan (position) && position >= 0)
        g_array_append_val (item->marks, position);
    }
  g_array_sort (item->marks, compare_double);
  return item;
}

static void
load (PdfRecent *self)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  JsonNode *root;
  JsonArray *files;

  if (!json_parser_load_from_file (parser, self->path, NULL))
    return;
  root = json_parser_get_root (parser);
  if (!root || !JSON_NODE_HOLDS_OBJECT (root))
    return;
  files = array_member (json_node_get_object (root), "files");
  for (guint i = 0; files && i < json_array_get_length (files) && self->items->len < PDF_RECENT_MAX; i++)
    {
      JsonNode *node = json_array_get_element (files, i);
      PdfRecentItem *item;

      if (!JSON_NODE_HOLDS_OBJECT (node))
        continue;
      item = item_from_json (json_node_get_object (node));
      /* the first of a file listed twice */
      if (item && pdf_recent_find (self, item->uri))
        g_clear_pointer (&item, pdf_recent_item_free);
      if (item)
        g_ptr_array_add (self->items, item);
    }
}

PdfRecent *
pdf_recent_new (const char *path)
{
  PdfRecent *self = g_new0 (PdfRecent, 1);

  self->path = g_strdup (path);
  self->items = g_ptr_array_new_with_free_func ((GDestroyNotify) pdf_recent_item_free);
  load (self);
  return self;
}

void
pdf_recent_free (PdfRecent *self)
{
  if (!self)
    return;
  g_free (self->path);
  g_ptr_array_unref (self->items);
  g_free (self);
}

const char *
pdf_recent_get_path (PdfRecent *self)
{
  return self->path;
}

GPtrArray *
pdf_recent_items (PdfRecent *self)
{
  return self->items;
}

PdfRecentItem *
pdf_recent_find (PdfRecent *self, const char *uri)
{
  for (guint i = 0; uri && i < self->items->len; i++)
    {
      PdfRecentItem *item = self->items->pdata[i];

      if (!strcmp (item->uri, uri))
        return item;
    }
  return NULL;
}

PdfRecentItem *
pdf_recent_touch (PdfRecent *self, const char *uri, const char *name, gint64 now)
{
  PdfRecentItem *item = NULL;
  guint at;

  for (at = 0; at < self->items->len; at++)
    if (!strcmp (((PdfRecentItem *) self->items->pdata[at])->uri, uri))
      break;
  if (at < self->items->len)
    item = g_ptr_array_steal_index (self->items, at);
  else
    item = item_new (uri);
  if (name && *name)
    {
      g_free (item->name);
      item->name = g_strdup (name);
    }
  item->opened = now;
  g_ptr_array_insert (self->items, 0, item);
  while (self->items->len > PDF_RECENT_MAX)
    g_ptr_array_remove_index (self->items, self->items->len - 1);
  return item;
}

void
pdf_recent_set_place (PdfRecent *self, const char *uri, int page, double offset)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  if (!item)
    return;
  item->page = MAX (page, 0);
  item->offset = isnan (offset) ? 0 : CLAMP (offset, 0, 1);
}

void
pdf_recent_set_info (PdfRecent *self, const char *uri, const char *title, int n_pages, gboolean locked)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  if (!item)
    return;
  g_free (item->title);
  item->title = title && *title ? g_strdup (title) : NULL;
  item->n_pages = MAX (n_pages, 0);
  item->locked = locked;
}

void
pdf_recent_set_position (PdfRecent *self, const char *uri, double position)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  if (item)
    item->position = isnan (position) || position < 0 ? -1 : position;
}

void
pdf_recent_add_mark (PdfRecent *self, const char *uri, double position)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  if (!item || isnan (position) || position < 0)
    return;
  g_array_append_val (item->marks, position);
  g_array_sort (item->marks, compare_double);
}

void
pdf_recent_remove_marks (PdfRecent *self, const char *uri, double from, double to)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  for (guint i = 0; item && i < item->marks->len;)
    {
      double m = g_array_index (item->marks, double, i);

      if (m >= from && m < to)
        g_array_remove_index (item->marks, i);
      else
        i++;
    }
}

gboolean
pdf_recent_has_bookmark (PdfRecent *self, const char *uri, int page)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  for (guint i = 0; item && i < item->bookmarks->len; i++)
    if (g_array_index (item->bookmarks, int, i) == page)
      return TRUE;
  return FALSE;
}

gboolean
pdf_recent_toggle_bookmark (PdfRecent *self, const char *uri, int page)
{
  PdfRecentItem *item = pdf_recent_find (self, uri);

  if (!item || page < 0)
    return FALSE;
  for (guint i = 0; i < item->bookmarks->len; i++)
    if (g_array_index (item->bookmarks, int, i) == page)
      {
        g_array_remove_index (item->bookmarks, i);
        return FALSE;
      }
  g_array_append_val (item->bookmarks, page);
  g_array_sort (item->bookmarks, compare_int);
  return TRUE;
}

PdfRecentItem *
pdf_recent_take (PdfRecent *self, const char *uri, guint *position)
{
  for (guint i = 0; uri && i < self->items->len; i++)
    if (!strcmp (((PdfRecentItem *) self->items->pdata[i])->uri, uri))
      {
        if (position)
          *position = i;
        return g_ptr_array_steal_index (self->items, i);
      }
  return NULL;
}

void
pdf_recent_put_back (PdfRecent *self, PdfRecentItem *item, guint position)
{
  PdfRecentItem *there = pdf_recent_find (self, item->uri);

  /* opened again since it was taken out: what is there now is newer */
  if (there)
    {
      pdf_recent_item_free (item);
      return;
    }
  g_ptr_array_insert (self->items, MIN (position, self->items->len), item);
  while (self->items->len > PDF_RECENT_MAX)
    g_ptr_array_remove_index (self->items, self->items->len - 1);
}

void
pdf_recent_clear (PdfRecent *self)
{
  g_ptr_array_set_size (self->items, 0);
}

gboolean
pdf_recent_save (PdfRecent *self, GError **error)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (JsonGenerator) gen = json_generator_new ();
  g_autoptr (JsonNode) root = NULL;
  g_autofree char *text = NULL, *dir = NULL;

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "version");
  json_builder_add_int_value (b, 1);
  json_builder_set_member_name (b, "files");
  json_builder_begin_array (b);
  for (guint i = 0; i < self->items->len; i++)
    {
      PdfRecentItem *item = self->items->pdata[i];

      json_builder_begin_object (b);
      json_builder_set_member_name (b, "uri");
      json_builder_add_string_value (b, item->uri);
      if (item->name)
        {
          json_builder_set_member_name (b, "name");
          json_builder_add_string_value (b, item->name);
        }
      if (item->title)
        {
          json_builder_set_member_name (b, "title");
          json_builder_add_string_value (b, item->title);
        }
      json_builder_set_member_name (b, "page");
      json_builder_add_int_value (b, item->page);
      json_builder_set_member_name (b, "offset");
      json_builder_add_double_value (b, round (item->offset * 10000) / 10000);
      json_builder_set_member_name (b, "pages");
      json_builder_add_int_value (b, item->n_pages);
      json_builder_set_member_name (b, "opened");
      json_builder_add_int_value (b, item->opened);
      json_builder_set_member_name (b, "locked");
      json_builder_add_boolean_value (b, item->locked);
      json_builder_set_member_name (b, "bookmarks");
      json_builder_begin_array (b);
      for (guint k = 0; k < item->bookmarks->len; k++)
        json_builder_add_int_value (b, g_array_index (item->bookmarks, int, k));
      json_builder_end_array (b);
      if (item->position >= 0)
        {
          json_builder_set_member_name (b, "position");
          json_builder_add_double_value (b, round (item->position * 1e6) / 1e6);
        }
      if (item->marks->len > 0)
        {
          json_builder_set_member_name (b, "marks");
          json_builder_begin_array (b);
          for (guint k = 0; k < item->marks->len; k++)
            json_builder_add_double_value (b, round (g_array_index (item->marks, double, k) * 1e6) / 1e6);
          json_builder_end_array (b);
        }
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  json_builder_end_object (b);
  root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  json_generator_set_pretty (gen, TRUE);
  text = json_generator_to_data (gen, NULL);
  dir = g_path_get_dirname (self->path);
  if (g_mkdir_with_parents (dir, 0700) < 0)
    {
      int saved = errno;

      g_set_error (error, G_FILE_ERROR, g_file_error_from_errno (saved), "%s: %s", dir, g_strerror (saved));
      return FALSE;
    }
  return g_file_set_contents_full (self->path, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, error);
}
