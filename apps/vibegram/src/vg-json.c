/* vg-json: TDLib's JSON, read and written (vg-json.h). */
#include "vg-json.h"

#include <stdlib.h>
#include <string.h>

const char *
vg_json_type (JsonObject *object)
{
  return vg_json_string (object, "@type");
}

static JsonNode *
member (JsonObject *object, const char *name)
{
  return object ? json_object_get_member (object, name) : NULL;
}

JsonObject *
vg_json_object (JsonObject *object, const char *name)
{
  JsonNode *node = member (object, name);

  return node && JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
}

JsonArray *
vg_json_array (JsonObject *object, const char *name)
{
  JsonNode *node = member (object, name);

  return node && JSON_NODE_HOLDS_ARRAY (node) ? json_node_get_array (node) : NULL;
}

const char *
vg_json_string (JsonObject *object, const char *name)
{
  JsonNode *node = member (object, name);

  if (node && JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_STRING)
    return json_node_get_string (node);
  return "";
}

gint64
vg_json_int (JsonObject *object, const char *name)
{
  JsonNode *node = member (object, name);

  if (!node || !JSON_NODE_HOLDS_VALUE (node))
    return 0;
  switch (json_node_get_value_type (node))
    {
    case G_TYPE_INT64:
      return json_node_get_int (node);
    case G_TYPE_DOUBLE:
      return (gint64) json_node_get_double (node);
    case G_TYPE_STRING:
      return g_ascii_strtoll (json_node_get_string (node), NULL, 10);
    case G_TYPE_BOOLEAN:
      return json_node_get_boolean (node);
    default:
      return 0;
    }
}

double
vg_json_double (JsonObject *object, const char *name)
{
  JsonNode *node = member (object, name);

  if (!node || !JSON_NODE_HOLDS_VALUE (node))
    return 0;
  if (json_node_get_value_type (node) == G_TYPE_STRING)
    return g_ascii_strtod (json_node_get_string (node), NULL);
  return json_node_get_double (node);
}

gboolean
vg_json_bool (JsonObject *object, const char *name)
{
  JsonNode *node = member (object, name);

  return node && JSON_NODE_HOLDS_VALUE (node) && json_node_get_value_type (node) == G_TYPE_BOOLEAN &&
         json_node_get_boolean (node);
}

const char *
vg_json_member_type (JsonObject *object, const char *name)
{
  return vg_json_type (vg_json_object (object, name));
}

GBytes *
vg_json_bytes (JsonObject *object, const char *name)
{
  const char *b64 = vg_json_string (object, name);
  gsize len = 0;
  guchar *data;

  if (!*b64)
    return NULL;
  data = g_base64_decode (b64, &len);
  if (!len)
    {
      g_free (data);
      return NULL;
    }
  return g_bytes_new_take (data, len);
}

/* ---- formatted text ---- */

guint
vg_utf16_length (const char *utf8, gsize bytes)
{
  guint units = 0;

  for (const char *p = utf8, *end = utf8 + bytes; p < end; p = g_utf8_next_char (p))
    units += g_utf8_get_char (p) >= 0x10000 ? 2 : 1;
  return units;
}

gsize
vg_utf8_offset (const char *utf8, gsize len, guint units)
{
  const char *p = utf8, *end = utf8 + len;

  while (units > 0 && p < end)
    {
      gunichar c = g_utf8_get_char (p);
      guint w = c >= 0x10000 ? 2 : 1;

      if (w > units)
        break;
      units -= w;
      p = g_utf8_next_char (p);
    }
  return MIN ((gsize) (p - utf8), len);
}

static gboolean
entity_kind (const char *type, VgEntityKind *kind)
{
  static const struct { const char *type; VgEntityKind kind; } map[] = {
    { "textEntityTypeBold", VG_ENTITY_BOLD },
    { "textEntityTypeItalic", VG_ENTITY_ITALIC },
    { "textEntityTypeUnderline", VG_ENTITY_UNDERLINE },
    { "textEntityTypeStrikethrough", VG_ENTITY_STRIKE },
    { "textEntityTypeCode", VG_ENTITY_CODE },
    { "textEntityTypePre", VG_ENTITY_CODE },
    { "textEntityTypePreCode", VG_ENTITY_CODE },
    { "textEntityTypeSpoiler", VG_ENTITY_SPOILER },
    { "textEntityTypeBlockQuote", VG_ENTITY_QUOTE },
    { "textEntityTypeExpandableBlockQuote", VG_ENTITY_QUOTE },
    { "textEntityTypeUrl", VG_ENTITY_URL },
    { "textEntityTypeEmailAddress", VG_ENTITY_URL },
    { "textEntityTypePhoneNumber", VG_ENTITY_URL },
    { "textEntityTypeTextUrl", VG_ENTITY_TEXT_URL },
    { "textEntityTypeMention", VG_ENTITY_MENTION },
    { "textEntityTypeMentionName", VG_ENTITY_MENTION },
    { "textEntityTypeHashtag", VG_ENTITY_MENTION },
    { "textEntityTypeCashtag", VG_ENTITY_MENTION },
    { "textEntityTypeBotCommand", VG_ENTITY_MENTION },
  };

  for (guint i = 0; i < G_N_ELEMENTS (map); i++)
    if (strcmp (map[i].type, type) == 0)
      {
        *kind = map[i].kind;
        return TRUE;
      }
  return FALSE;
}

void
vg_text_init_from_json (VgText *text, JsonObject *object)
{
  JsonArray *entities = vg_json_array (object, "entities");
  guint n = entities ? json_array_get_length (entities) : 0;
  gsize len;

  memset (text, 0, sizeof *text);
  text->text = g_strdup (vg_json_string (object, "text"));
  len = strlen (text->text);
  if (!n)
    return;
  text->entities = g_new0 (VgEntity, n);
  /* entities come sorted by offset: walk the text once, from one to the next */
  for (guint i = 0; i < n; i++)
    {
      JsonObject *e = json_array_get_object_element (entities, i);
      JsonObject *type = vg_json_object (e, "type");
      gint64 offset = vg_json_int (e, "offset"), length = vg_json_int (e, "length");
      VgEntity *out = &text->entities[text->n_entities];

      if (offset < 0 || length <= 0 || !entity_kind (vg_json_type (type), &out->kind))
        continue;
      out->start = vg_utf8_offset (text->text, len, offset);
      out->end = out->start + vg_utf8_offset (text->text + out->start, len - out->start, length);
      if (out->kind == VG_ENTITY_TEXT_URL)
        out->url = g_strdup (vg_json_string (type, "url"));
      else if (g_str_equal (vg_json_type (type), "textEntityTypeMentionName"))
        out->url = g_strdup_printf ("user:%" G_GINT64_FORMAT, vg_json_int (type, "user_id"));
      text->n_entities++;
    }
}

void
vg_text_clear (VgText *text)
{
  for (guint i = 0; i < text->n_entities; i++)
    g_free (text->entities[i].url);
  g_clear_pointer (&text->entities, g_free);
  g_clear_pointer (&text->text, g_free);
  text->n_entities = 0;
}

void
vg_text_copy (VgText *to, const VgText *from)
{
  to->text = g_strdup (from->text);
  to->n_entities = from->n_entities;
  to->entities = from->n_entities ? g_memdup2 (from->entities, sizeof (VgEntity) * from->n_entities) : NULL;
  for (guint i = 0; i < to->n_entities; i++)
    to->entities[i].url = g_strdup (from->entities[i].url);
}

/* ---- requests ---- */

JsonObject *
vg_req (const char *type)
{
  JsonObject *object = json_object_new ();

  json_object_set_string_member (object, "@type", type);
  return object;
}

JsonObject *
vg_req_child (JsonObject *object, const char *name, const char *type)
{
  JsonObject *child = vg_req (type);

  json_object_set_object_member (object, name, child);
  return child;
}

void
vg_req_ids (JsonObject *object, const char *name, const gint64 *ids, guint n)
{
  JsonArray *array = json_array_sized_new (n);

  for (guint i = 0; i < n; i++)
    json_array_add_int_element (array, ids[i]);
  json_object_set_array_member (object, name, array);
}

char *
vg_req_to_string (JsonObject *object)
{
  g_autoptr (JsonNode) node = json_node_new (JSON_NODE_OBJECT);

  json_node_set_object (node, object);
  return json_to_string (node, FALSE);
}
