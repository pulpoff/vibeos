/* InfoTable (info-table.h) */
#include "info-table.h"

#include <glib/gi18n.h>
#include <string.h>

struct _InfoTable {
  GPtrArray *items;
};

static void
item_free (gpointer data)
{
  InfoItem *item = data;

  g_free (item->id);
  g_free (item->label);
  g_free (item->value);
  g_free (item);
}

InfoTable *
info_table_new (void)
{
  InfoTable *table = g_new0 (InfoTable, 1);

  table->items = g_ptr_array_new_with_free_func (item_free);
  return table;
}

void
info_table_free (InfoTable *table)
{
  if (!table)
    return;
  g_ptr_array_unref (table->items);
  g_free (table);
}

const char *
info_not_available (void)
{
  return _("Not available");
}

void
info_table_take (InfoTable *table, InfoItemKind kind, const char *id, const char *label, char *value)
{
  InfoItem *item = g_new0 (InfoItem, 1);

  item->kind = kind;
  item->id = g_strdup (id);
  item->label = g_strdup (label);
  item->value = value ? value : (kind == INFO_ITEM_GROUP ? NULL : g_strdup (info_not_available ()));
  g_ptr_array_add (table->items, item);
}

void
info_table_add (InfoTable *table, InfoItemKind kind, const char *id, const char *label, const char *value)
{
  info_table_take (table, kind, id, label, g_strdup (value));
}

void
info_table_group (InfoTable *table, const char *id, const char *title)
{
  info_table_take (table, INFO_ITEM_GROUP, id, title, NULL);
}

guint
info_table_size (InfoTable *table)
{
  return table->items->len;
}

const InfoItem *
info_table_item (InfoTable *table, guint index)
{
  return index < table->items->len ? g_ptr_array_index (table->items, index) : NULL;
}

const InfoItem *
info_table_find (InfoTable *table, const char *id)
{
  for (guint i = 0; i < table->items->len; i++)
    {
      const InfoItem *item = g_ptr_array_index (table->items, i);

      if (!g_strcmp0 (item->id, id))
        return item;
    }
  return NULL;
}

gboolean
info_table_same_shape (InfoTable *a, InfoTable *b)
{
  if (!a || !b || a->items->len != b->items->len)
    return FALSE;
  for (guint i = 0; i < a->items->len; i++)
    {
      const InfoItem *x = g_ptr_array_index (a->items, i), *y = g_ptr_array_index (b->items, i);

      if (x->kind != y->kind || g_strcmp0 (x->id, y->id) || g_strcmp0 (x->label, y->label))
        return FALSE;
    }
  return TRUE;
}

/* the value's lines after the first one indented to where the first one starts */
static void
append_value (GString *out, const char *value, gsize indent)
{
  g_auto(GStrv) lines = g_strsplit (value ? value : "", "\n", -1);

  for (guint i = 0; lines[i]; i++)
    {
      if (i > 0)
        {
          g_string_append_c (out, '\n');
          for (gsize j = 0; j < indent; j++)
            g_string_append_c (out, ' ');
        }
      g_string_append (out, lines[i]);
    }
  g_string_append_c (out, '\n');
}

void
info_table_write (InfoTable *table, GString *out)
{
  for (guint i = 0; i < table->items->len; i++)
    {
      const InfoItem *item = g_ptr_array_index (table->items, i);
      gsize start = out->len;

      switch (item->kind)
        {
        case INFO_ITEM_GROUP:
          if (item->label)
            g_string_append_printf (out, "\n  %s\n", item->label);
          break;
        case INFO_ITEM_HERO:
          g_string_append_printf (out, "  %s\n", item->label);
          if (item->value && *item->value)
            append_value (g_string_append (out, "  "), item->value, 2);
          break;
        case INFO_ITEM_NOTE:
          g_string_append_printf (out, "  %s\n", item->label);
          break;
        case INFO_ITEM_SUB:
          g_string_append_printf (out, "      %s: ", item->label);
          append_value (out, item->value, out->len - start);
          break;
        case INFO_ITEM_ROW:
        case INFO_ITEM_TWO_LINE:
          g_string_append_printf (out, "    %s: ", item->label);
          append_value (out, item->value, out->len - start);
          break;
        }
    }
}
