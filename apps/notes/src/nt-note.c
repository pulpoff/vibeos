/* A note and its file (nt-note.h). */
#include "nt-note.h"

#include <string.h>

static const char *const color_names[NT_N_COLORS] = {
  "default", "red", "orange", "yellow", "green", "teal", "blue", "darkblue", "purple", "pink", "brown", "grey",
};
static const char *const background_names[NT_N_BACKGROUNDS] = {
  "none", "groceries", "food", "music", "recipes", "notes", "places", "travel", "video", "celebration",
};
static const char *const repeat_names[NT_N_REPEATS] = { "none", "daily", "weekly", "monthly", "yearly" };
static const char *const kind_names[] = { "image", "drawing", "audio" };

static int
name_index (const char *const *names, int n, const char *name)
{
  for (int i = 0; name && i < n; i++)
    if (!strcmp (names[i], name))
      return i;
  return 0;
}

const char *nt_color_to_string (NtColor c) { return color_names[c < NT_N_COLORS ? c : 0]; }
NtColor nt_color_from_string (const char *name) { return name_index (color_names, NT_N_COLORS, name); }
const char *nt_background_to_string (NtBackground b) { return background_names[b < NT_N_BACKGROUNDS ? b : 0]; }
NtBackground nt_background_from_string (const char *name) { return name_index (background_names, NT_N_BACKGROUNDS, name); }
const char *nt_repeat_to_string (NtRepeat r) { return repeat_names[r < NT_N_REPEATS ? r : 0]; }
NtRepeat nt_repeat_from_string (const char *name) { return name_index (repeat_names, NT_N_REPEATS, name); }

/* ---- the note ---------------------------------------------------------------------------------------------------- */

static char *
short_id (void)
{
  return g_strdup_printf ("%08x%04x", g_random_int (), g_random_int () & 0xffff);
}

NtItem *
nt_item_new (const char *text, gboolean checked)
{
  NtItem *item = g_new0 (NtItem, 1);

  item->id = short_id ();
  item->text = g_strdup (text ? text : "");
  item->checked = checked;
  return item;
}

void
nt_item_free (NtItem *item)
{
  if (!item)
    return;
  g_free (item->id);
  g_free (item->text);
  g_free (item);
}

NtAttachment *
nt_attachment_new (NtAttachmentKind kind, const char *file)
{
  NtAttachment *a = g_new0 (NtAttachment, 1);

  a->kind = kind;
  a->file = g_strdup (file);
  a->created = g_get_real_time ();
  return a;
}

void
nt_attachment_free (NtAttachment *a)
{
  if (!a)
    return;
  g_free (a->file);
  g_free (a->strokes);
  g_free (a);
}

static NtNote *
note_alloc (void)
{
  NtNote *note = g_atomic_rc_box_new0 (NtNote);

  note->title = g_strdup ("");
  note->text = g_strdup ("");
  note->items = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_item_free);
  note->labels = g_ptr_array_new_with_free_func (g_free);
  note->attachments = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_attachment_free);
  return note;
}

NtNote *
nt_note_new (const char *id)
{
  NtNote *note = note_alloc ();

  note->id = id ? g_strdup (id) : g_uuid_string_random ();
  note->created = note->edited = g_get_real_time ();
  return note;
}

NtNote *
nt_note_ref (NtNote *note)
{
  return g_atomic_rc_box_acquire (note);
}

static void
note_clear (NtNote *note)
{
  g_free (note->id);
  g_free (note->title);
  g_free (note->text);
  g_ptr_array_unref (note->items);
  g_ptr_array_unref (note->labels);
  g_ptr_array_unref (note->attachments);
  g_free (note->saved);
}

void
nt_note_unref (NtNote *note)
{
  g_atomic_rc_box_release_full (note, (GDestroyNotify) note_clear);
}

NtNote *
nt_note_copy (const NtNote *note, const char *new_id)
{
  g_autofree char *json = nt_note_to_json (note);
  NtNote *copy = nt_note_from_json (json, -1, NULL);

  g_free (copy->id);
  copy->id = new_id ? g_strdup (new_id) : g_uuid_string_random ();
  for (guint i = 0; i < copy->items->len; i++)
    {
      NtItem *item = copy->items->pdata[i];

      g_free (item->id);
      item->id = short_id ();
    }
  g_clear_pointer (&copy->saved, g_free);
  return copy;
}

static gboolean
blank (const char *s)
{
  for (; s && *s; s = g_utf8_next_char (s))
    if (!g_unichar_isspace (g_utf8_get_char (s)))
      return FALSE;
  return TRUE;
}

gboolean
nt_note_is_empty (const NtNote *note)
{
  if (!blank (note->title) || note->attachments->len || note->reminder.time)
    return FALSE;
  if (!note->is_list)
    return blank (note->text);
  for (guint i = 0; i < note->items->len; i++)
    if (!blank (((NtItem *) note->items->pdata[i])->text))
      return FALSE;
  return TRUE;
}

gboolean
nt_note_has_label (const NtNote *note, const char *label_id)
{
  for (guint i = 0; i < note->labels->len; i++)
    if (!g_strcmp0 (note->labels->pdata[i], label_id))
      return TRUE;
  return FALSE;
}

void
nt_note_set_label (NtNote *note, const char *label_id, gboolean on)
{
  for (guint i = 0; i < note->labels->len; i++)
    if (!g_strcmp0 (note->labels->pdata[i], label_id))
      {
        if (!on)
          g_ptr_array_remove_index (note->labels, i);
        return;
      }
  if (on)
    g_ptr_array_add (note->labels, g_strdup (label_id));
}

gboolean
nt_note_has_attachment (const NtNote *note, NtAttachmentKind kind)
{
  for (guint i = 0; i < note->attachments->len; i++)
    if (((NtAttachment *) note->attachments->pdata[i])->kind == kind)
      return TRUE;
  return FALSE;
}

NtAttachment *
nt_note_find_attachment (const NtNote *note, const char *file)
{
  for (guint i = 0; i < note->attachments->len; i++)
    if (!g_strcmp0 (((NtAttachment *) note->attachments->pdata[i])->file, file))
      return note->attachments->pdata[i];
  return NULL;
}

static gboolean
has_url (const char *s)
{
  return s && (strstr (s, "http://") || strstr (s, "https://") || strstr (s, "www."));
}

gboolean
nt_note_has_url (const NtNote *note)
{
  if (has_url (note->title) || (!note->is_list && has_url (note->text)))
    return TRUE;
  for (guint i = 0; note->is_list && i < note->items->len; i++)
    if (has_url (((NtItem *) note->items->pdata[i])->text))
      return TRUE;
  return FALSE;
}

/* ---- the checklist ----------------------------------------------------------------------------------------------- */

int
nt_note_item_index (const NtNote *note, const char *item_id)
{
  for (guint i = 0; i < note->items->len; i++)
    if (!g_strcmp0 (((NtItem *) note->items->pdata[i])->id, item_id))
      return i;
  return -1;
}

NtItem *
nt_note_find_item (const NtNote *note, const char *item_id)
{
  int i = nt_note_item_index (note, item_id);

  return i < 0 ? NULL : note->items->pdata[i];
}

NtItem *
nt_note_insert_item (NtNote *note, int index, const char *text)
{
  NtItem *item = nt_item_new (text, FALSE);

  if (index < 0 || index > (int) note->items->len)
    index = note->items->len;
  g_ptr_array_insert (note->items, index, item);
  return item;
}

void
nt_note_remove_item (NtNote *note, const char *item_id)
{
  int i = nt_note_item_index (note, item_id);

  if (i < 0)
    return;
  /* the items under it come out from under it */
  for (guint j = i + 1; j < note->items->len && ((NtItem *) note->items->pdata[j])->indent > 0; j++)
    if (((NtItem *) note->items->pdata[i])->indent == 0)
      ((NtItem *) note->items->pdata[j])->indent = 0;
  g_ptr_array_remove_index (note->items, i);
}

/* how many items from `i` on are the item and those indented under it */
static guint
block_length (const NtNote *note, guint i)
{
  guint n = 1;

  if (((NtItem *) note->items->pdata[i])->indent > 0)
    return 1;
  while (i + n < note->items->len && ((NtItem *) note->items->pdata[i + n])->indent > 0)
    n++;
  return n;
}

void
nt_note_move_item (NtNote *note, const char *item_id, const char *before_id)
{
  int from = nt_note_item_index (note, item_id);
  g_autoptr(GPtrArray) block = g_ptr_array_new ();
  guint n;
  int to;

  if (from < 0 || !g_strcmp0 (item_id, before_id))
    return;
  n = block_length (note, from);
  /* moving before one of its own children is no move */
  for (guint k = 0; k < n; k++)
    if (!g_strcmp0 (((NtItem *) note->items->pdata[from + k])->id, before_id))
      return;
  for (guint k = 0; k < n; k++)
    g_ptr_array_add (block, g_ptr_array_steal_index (note->items, from));
  to = before_id ? nt_note_item_index (note, before_id) : -1;
  if (to < 0)
    to = note->items->len;
  for (guint k = 0; k < n; k++)
    g_ptr_array_insert (note->items, to + k, block->pdata[k]);
  /* an item moved to the top cannot stay under anything */
  if (to == 0)
    ((NtItem *) note->items->pdata[0])->indent = 0;
}

void
nt_note_check_item (NtNote *note, const char *item_id, gboolean checked)
{
  int i = nt_note_item_index (note, item_id);
  guint n;

  if (i < 0)
    return;
  n = block_length (note, i);
  for (guint k = 0; k < n; k++)
    ((NtItem *) note->items->pdata[i + k])->checked = checked;
  /* unchecking an item under a checked one unchecks that one too: a list with a part still to do is not done */
  if (!checked && ((NtItem *) note->items->pdata[i])->indent > 0)
    for (int p = i - 1; p >= 0; p--)
      if (((NtItem *) note->items->pdata[p])->indent == 0)
        {
          ((NtItem *) note->items->pdata[p])->checked = FALSE;
          break;
        }
}

void
nt_note_set_indent (NtNote *note, const char *item_id, int indent)
{
  int i = nt_note_item_index (note, item_id);
  NtItem *item;

  if (i < 0)
    return;
  item = note->items->pdata[i];
  /* one level only, and never the first item; an item's own children, indented already, stay where they are and
   * are then under the same item as it */
  item->indent = indent > 0 && i > 0 ? 1 : 0;
}

void
nt_note_uncheck_all (NtNote *note)
{
  for (guint i = 0; i < note->items->len; i++)
    ((NtItem *) note->items->pdata[i])->checked = FALSE;
}

void
nt_note_delete_checked (NtNote *note)
{
  for (guint i = note->items->len; i-- > 0;)
    if (((NtItem *) note->items->pdata[i])->checked)
      g_ptr_array_remove_index (note->items, i);
  if (note->items->len)
    ((NtItem *) note->items->pdata[0])->indent = 0;
}

guint
nt_note_count_checked (const NtNote *note)
{
  guint n = 0;

  for (guint i = 0; i < note->items->len; i++)
    n += ((NtItem *) note->items->pdata[i])->checked;
  return n;
}

GPtrArray *
nt_note_items_in_view (const NtNote *note, gboolean checked_last)
{
  GPtrArray *view = g_ptr_array_new ();

  for (int pass = 0; pass < (checked_last ? 2 : 1); pass++)
    for (guint i = 0; i < note->items->len; i++)
      {
        NtItem *item = note->items->pdata[i];

        if (!checked_last || item->checked == (pass == 1))
          g_ptr_array_add (view, item);
      }
  return view;
}

void
nt_note_to_list (NtNote *note)
{
  g_auto(GStrv) lines = NULL;

  if (note->is_list)
    return;
  g_ptr_array_set_size (note->items, 0);
  lines = g_strsplit (note->text ? note->text : "", "\n", -1);
  for (guint i = 0; lines[i]; i++)
    {
      const char *line = lines[i];
      gboolean checked = FALSE;

      /* lines written as a list's by nt_note_to_plain_text come back as their items */
      if (g_str_has_prefix (line, "☑ "))
        checked = TRUE, line += strlen ("☑ ");
      else if (g_str_has_prefix (line, "☐ "))
        line += strlen ("☐ ");
      /* the text's last, empty line is no item; an empty text is one empty item, to type in */
      if (blank (line) && !lines[i + 1] && i > 0)
        break;
      g_ptr_array_add (note->items, nt_item_new (line, checked));
    }
  if (note->items->len == 0)
    g_ptr_array_add (note->items, nt_item_new ("", FALSE));
  g_free (note->text);
  note->text = g_strdup ("");
  note->is_list = TRUE;
}

void
nt_note_to_text (NtNote *note)
{
  GString *text = g_string_new (NULL);

  if (!note->is_list)
    {
      g_string_free (text, TRUE);
      return;
    }
  for (guint i = 0; i < note->items->len; i++)
    {
      NtItem *item = note->items->pdata[i];

      if (i)
        g_string_append_c (text, '\n');
      g_string_append (text, item->text);
    }
  g_free (note->text);
  note->text = g_string_free (text, FALSE);
  g_ptr_array_set_size (note->items, 0);
  note->is_list = FALSE;
}

char *
nt_note_to_plain_text (const NtNote *note)
{
  GString *s = g_string_new (NULL);

  if (!blank (note->title))
    g_string_append_printf (s, "%s\n\n", note->title);
  if (note->is_list)
    for (guint i = 0; i < note->items->len; i++)
      {
        NtItem *item = note->items->pdata[i];

        g_string_append_printf (s, "%s%s %s\n", item->indent ? "    " : "", item->checked ? "☑" : "☐", item->text);
      }
  else
    g_string_append (s, note->text);
  while (s->len && s->str[s->len - 1] == '\n')
    g_string_truncate (s, s->len - 1);
  return g_string_free (s, FALSE);
}

/* ---- its file ------------------------------------------------------------------------------------------------------ */

static void
add_string (JsonBuilder *b, const char *key, const char *value)
{
  json_builder_set_member_name (b, key);
  json_builder_add_string_value (b, value ? value : "");
}

static void
add_int (JsonBuilder *b, const char *key, gint64 value)
{
  json_builder_set_member_name (b, key);
  json_builder_add_int_value (b, value);
}

static void
add_bool (JsonBuilder *b, const char *key, gboolean value)
{
  json_builder_set_member_name (b, key);
  json_builder_add_boolean_value (b, value);
}

static void
build_content (JsonBuilder *b, const NtNote *note)
{
  add_string (b, "title", note->title);
  add_string (b, "text", note->text);
  add_bool (b, "isList", note->is_list);
  json_builder_set_member_name (b, "list");
  json_builder_begin_array (b);
  for (guint i = 0; i < note->items->len; i++)
    {
      NtItem *item = note->items->pdata[i];

      json_builder_begin_object (b);
      add_string (b, "id", item->id);
      add_string (b, "text", item->text);
      add_bool (b, "checked", item->checked);
      if (item->indent)
        add_int (b, "indent", item->indent);
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  add_string (b, "color", nt_color_to_string (note->color));
  add_string (b, "background", nt_background_to_string (note->background));
}

static char *
builder_to_string (JsonBuilder *b, gboolean pretty)
{
  g_autoptr(JsonGenerator) gen = json_generator_new ();
  g_autoptr(JsonNode) root = json_builder_get_root (b);

  json_generator_set_root (gen, root);
  json_generator_set_pretty (gen, pretty);
  return json_generator_to_data (gen, NULL);
}

char *
nt_note_to_json (const NtNote *note)
{
  g_autoptr(JsonBuilder) b = json_builder_new ();

  json_builder_begin_object (b);
  add_int (b, "format", NT_NOTE_FORMAT);
  add_string (b, "id", note->id);
  build_content (b, note);
  json_builder_set_member_name (b, "labels");
  json_builder_begin_array (b);
  for (guint i = 0; i < note->labels->len; i++)
    json_builder_add_string_value (b, note->labels->pdata[i]);
  json_builder_end_array (b);
  add_bool (b, "pinned", note->pinned);
  add_bool (b, "archived", note->archived);
  add_int (b, "trashed", note->trashed);
  add_int (b, "created", note->created);
  add_int (b, "edited", note->edited);
  json_builder_set_member_name (b, "order");
  json_builder_add_double_value (b, note->order);
  add_bool (b, "checkedCollapsed", note->checked_collapsed);
  if (note->reminder.time)
    {
      json_builder_set_member_name (b, "reminder");
      json_builder_begin_object (b);
      add_int (b, "time", note->reminder.time);
      add_string (b, "repeat", nt_repeat_to_string (note->reminder.repeat));
      add_int (b, "fired", note->reminder.fired);
      json_builder_end_object (b);
    }
  json_builder_set_member_name (b, "attachments");
  json_builder_begin_array (b);
  for (guint i = 0; i < note->attachments->len; i++)
    {
      NtAttachment *a = note->attachments->pdata[i];

      json_builder_begin_object (b);
      add_string (b, "kind", kind_names[a->kind]);
      add_string (b, "file", a->file);
      if (a->strokes)
        add_string (b, "strokes", a->strokes);
      if (a->width || a->height)
        {
          add_int (b, "width", a->width);
          add_int (b, "height", a->height);
        }
      if (a->kind == NT_ATTACHMENT_AUDIO)
        {
          json_builder_set_member_name (b, "duration");
          json_builder_add_double_value (b, a->duration);
        }
      add_int (b, "created", a->created);
      json_builder_end_object (b);
    }
  json_builder_end_array (b);
  json_builder_end_object (b);
  return builder_to_string (b, TRUE);
}

static const char *
get_string (JsonObject *o, const char *key)
{
  JsonNode *n = json_object_get_member (o, key);

  return n && JSON_NODE_HOLDS_VALUE (n) && json_node_get_value_type (n) == G_TYPE_STRING ? json_node_get_string (n)
                                                                                         : NULL;
}

static gint64
get_int (JsonObject *o, const char *key)
{
  JsonNode *n = json_object_get_member (o, key);

  if (!n || !JSON_NODE_HOLDS_VALUE (n))
    return 0;
  if (json_node_get_value_type (n) == G_TYPE_DOUBLE)
    return (gint64) json_node_get_double (n);
  if (json_node_get_value_type (n) == G_TYPE_INT64)
    return json_node_get_int (n);
  return 0;
}

static double
get_double (JsonObject *o, const char *key)
{
  JsonNode *n = json_object_get_member (o, key);

  if (!n || !JSON_NODE_HOLDS_VALUE (n))
    return 0;
  if (json_node_get_value_type (n) == G_TYPE_DOUBLE)
    return json_node_get_double (n);
  if (json_node_get_value_type (n) == G_TYPE_INT64)
    return json_node_get_int (n);
  return 0;
}

static gboolean
get_bool (JsonObject *o, const char *key)
{
  JsonNode *n = json_object_get_member (o, key);

  return n && JSON_NODE_HOLDS_VALUE (n) && json_node_get_value_type (n) == G_TYPE_BOOLEAN && json_node_get_boolean (n);
}

static JsonArray *
get_array (JsonObject *o, const char *key)
{
  JsonNode *n = json_object_get_member (o, key);

  return n && JSON_NODE_HOLDS_ARRAY (n) ? json_node_get_array (n) : NULL;
}

static void
read_content (NtNote *note, JsonObject *o)
{
  JsonArray *list = get_array (o, "list");

  g_free (note->title);
  note->title = g_strdup (get_string (o, "title") ? get_string (o, "title") : "");
  g_free (note->text);
  note->text = g_strdup (get_string (o, "text") ? get_string (o, "text") : "");
  note->is_list = get_bool (o, "isList");
  g_ptr_array_set_size (note->items, 0);
  for (guint i = 0; list && i < json_array_get_length (list); i++)
    {
      JsonNode *n = json_array_get_element (list, i);
      JsonObject *io;
      NtItem *item;

      if (!JSON_NODE_HOLDS_OBJECT (n))
        continue;
      io = json_node_get_object (n);
      item = nt_item_new (get_string (io, "text"), get_bool (io, "checked"));
      if (get_string (io, "id") && *get_string (io, "id"))
        {
          g_free (item->id);
          item->id = g_strdup (get_string (io, "id"));
        }
      item->indent = CLAMP (get_int (io, "indent"), 0, 1);
      if (note->items->len == 0)
        item->indent = 0;
      g_ptr_array_add (note->items, item);
    }
  note->color = nt_color_from_string (get_string (o, "color"));
  note->background = nt_background_from_string (get_string (o, "background"));
}

static JsonObject *
parse_object (JsonParser *parser, const char *json, gssize length, GError **error)
{
  JsonNode *root;

  if (!json_parser_load_from_data (parser, json, length, error))
    return NULL;
  root = json_parser_get_root (parser);
  if (!root || !JSON_NODE_HOLDS_OBJECT (root))
    {
      g_set_error_literal (error, JSON_PARSER_ERROR, JSON_PARSER_ERROR_INVALID_DATA, "not an object");
      return NULL;
    }
  return json_node_get_object (root);
}

NtNote *
nt_note_from_json (const char *json, gssize length, GError **error)
{
  g_autoptr(JsonParser) parser = json_parser_new ();
  JsonObject *o = parse_object (parser, json, length, error);
  JsonArray *labels, *attachments;
  JsonNode *reminder;
  NtNote *note;
  const char *id;

  if (!o)
    return NULL;
  id = get_string (o, "id");
  if (!id || !*id || strchr (id, '/') || id[0] == '.')
    {
      g_set_error_literal (error, JSON_PARSER_ERROR, JSON_PARSER_ERROR_INVALID_DATA, "no id");
      return NULL;
    }
  note = note_alloc ();
  note->id = g_strdup (id);
  read_content (note, o);
  labels = get_array (o, "labels");
  for (guint i = 0; labels && i < json_array_get_length (labels); i++)
    {
      JsonNode *n = json_array_get_element (labels, i);

      if (JSON_NODE_HOLDS_VALUE (n) && json_node_get_value_type (n) == G_TYPE_STRING)
        nt_note_set_label (note, json_node_get_string (n), TRUE);
    }
  note->pinned = get_bool (o, "pinned");
  note->archived = get_bool (o, "archived");
  note->trashed = get_int (o, "trashed");
  note->created = get_int (o, "created");
  note->edited = get_int (o, "edited");
  if (!note->edited)
    note->edited = note->created;
  note->order = get_double (o, "order");
  note->checked_collapsed = get_bool (o, "checkedCollapsed");
  reminder = json_object_get_member (o, "reminder");
  if (reminder && JSON_NODE_HOLDS_OBJECT (reminder))
    {
      JsonObject *r = json_node_get_object (reminder);

      note->reminder.time = get_int (r, "time");
      note->reminder.repeat = nt_repeat_from_string (get_string (r, "repeat"));
      note->reminder.fired = get_int (r, "fired");
    }
  attachments = get_array (o, "attachments");
  for (guint i = 0; attachments && i < json_array_get_length (attachments); i++)
    {
      JsonNode *n = json_array_get_element (attachments, i);
      JsonObject *ao;
      const char *file, *kind;
      NtAttachment *a;

      if (!JSON_NODE_HOLDS_OBJECT (n))
        continue;
      ao = json_node_get_object (n);
      file = get_string (ao, "file");
      kind = get_string (ao, "kind");
      /* only a plain name in the note's own folder */
      if (!file || !*file || strchr (file, '/') || file[0] == '.')
        continue;
      a = nt_attachment_new (!g_strcmp0 (kind, "drawing") ? NT_ATTACHMENT_DRAWING
                             : !g_strcmp0 (kind, "audio") ? NT_ATTACHMENT_AUDIO : NT_ATTACHMENT_IMAGE, file);
      if (get_string (ao, "strokes") && !strchr (get_string (ao, "strokes"), '/'))
        a->strokes = g_strdup (get_string (ao, "strokes"));
      a->width = get_int (ao, "width");
      a->height = get_int (ao, "height");
      a->duration = get_double (ao, "duration");
      a->created = get_int (ao, "created");
      g_ptr_array_add (note->attachments, a);
    }
  return note;
}

char *
nt_note_content_snapshot (const NtNote *note)
{
  g_autoptr(JsonBuilder) b = json_builder_new ();

  json_builder_begin_object (b);
  build_content (b, note);
  json_builder_end_object (b);
  return builder_to_string (b, FALSE);
}

gboolean
nt_note_restore_snapshot (NtNote *note, const char *snapshot)
{
  g_autoptr(JsonParser) parser = json_parser_new ();
  JsonObject *o = parse_object (parser, snapshot, -1, NULL);

  if (!o)
    return FALSE;
  read_content (note, o);
  return TRUE;
}
