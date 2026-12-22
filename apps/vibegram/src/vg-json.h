/* vg-json: reading TDLib's JSON objects (json-glib) and building its requests.
 *
 * TDLib writes int53 values (ids, dates) as JSON numbers and int64 values (a chat's order, a sticker's id) as strings;
 * vg_json_int reads either. Text entities count UTF-16 code units; vg_json_formatted_text gives them as byte offsets
 * into the UTF-8 text. Everything here is safe to call from any thread. */
#pragma once

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* the object's "@type", or "" */
const char *vg_json_type       (JsonObject *object);
/* a member as an object, NULL when it is missing or not one */
JsonObject *vg_json_object     (JsonObject *object, const char *member);
JsonArray  *vg_json_array      (JsonObject *object, const char *member);
/* a string member, "" when it is missing */
const char *vg_json_string     (JsonObject *object, const char *member);
/* a number member, or a string holding one (int64), 0 when it is missing */
gint64      vg_json_int        (JsonObject *object, const char *member);
double      vg_json_double     (JsonObject *object, const char *member);
gboolean    vg_json_bool       (JsonObject *object, const char *member);
/* the "@type" of a member object, "" when there is none */
const char *vg_json_member_type (JsonObject *object, const char *member);
/* base64 bytes (TDLib's bytes), NULL when empty */
GBytes     *vg_json_bytes      (JsonObject *object, const char *member);

/* ---- formatted text ---- */

typedef enum {
  VG_ENTITY_BOLD,
  VG_ENTITY_ITALIC,
  VG_ENTITY_UNDERLINE,
  VG_ENTITY_STRIKE,
  VG_ENTITY_CODE,          /* code and pre */
  VG_ENTITY_SPOILER,
  VG_ENTITY_QUOTE,
  VG_ENTITY_URL,           /* a link in the text itself: url, email, phone */
  VG_ENTITY_TEXT_URL,      /* a link whose address is apart (url) */
  VG_ENTITY_MENTION,       /* @name, a mention of a user by id, a hashtag, a bot command: drawn as links */
} VgEntityKind;

typedef struct {
  VgEntityKind kind;
  guint        start, end;   /* bytes into the UTF-8 text */
  char        *url;          /* VG_ENTITY_TEXT_URL's address; a mention's user as "user:ID" */
} VgEntity;

typedef struct {
  char     *text;
  VgEntity *entities;
  guint     n_entities;
} VgText;

/* `object` a formattedText (NULL: empty) */
void        vg_text_init_from_json (VgText *text, JsonObject *object);
void        vg_text_clear          (VgText *text);
void        vg_text_copy           (VgText *to, const VgText *from);
/* UTF-16 code units at the start of `utf8` (`bytes` long) */
guint       vg_utf16_length        (const char *utf8, gsize bytes);
/* the byte offset of `units` UTF-16 code units into `utf8`, at most `len` */
gsize       vg_utf8_offset         (const char *utf8, gsize len, guint units);

/* ---- requests ---- */

/* a request: {"@type": type} */
JsonObject *vg_req                 (const char *type);
/* {"@type": type} as a member of `object`, returned */
JsonObject *vg_req_child           (JsonObject *object, const char *member, const char *type);
/* an array of int53 */
void        vg_req_ids             (JsonObject *object, const char *member, const gint64 *ids, guint n);
/* the request as JSON text */
char       *vg_req_to_string       (JsonObject *object);

G_END_DECLS
