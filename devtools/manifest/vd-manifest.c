/* vd-manifest: see vd-manifest.h */
#include "vd-manifest.h"

#include <glib/gstdio.h>
#include <string.h>
#include <yaml.h>

#define MAX_DEPTH  8
#define MAX_NODES  2000
#define MAX_SHOTS  8
#define MAX_USB    32

G_DEFINE_QUARK (vd-manifest-error-quark, vd_manifest_error)

static const char *const permissions[] = {
  "network", "location", "camera", "microphone", "contacts", "calendar", "phone", "sms", "files", "background",
  "wifi", "wifi-scan", "bluetooth", "modem", "usb", NULL
};

const char *const *
vd_permission_names (void)
{
  return permissions;
}

char *
vd_usb_id_normalize (const char *id)
{
  gsize len = id ? strlen (id) : 0;

  if ((len != 9 && len != 6) || id[4] != ':' || (len == 6 && id[5] != '*'))
    return NULL;
  for (gsize i = 0; i < len; i++)
    if (i != 4 && !(len == 6 && i == 5) && !g_ascii_isxdigit (id[i]))
      return NULL;
  return g_ascii_strdown (id, -1);
}

/* ---- ids and paths --------------------------------------------------------------------------------------------- */

gboolean
vd_app_id_is_valid (const char *id)
{
  int parts = 0;
  const char *p;

  if (!id || strlen (id) < 3 || strlen (id) > 120)
    return FALSE;
  for (p = id; ; ) {
    const char *end = strchr (p, '.');
    gsize len = end ? (gsize) (end - p) : strlen (p);

    if (len == 0 || len > 63 || g_ascii_isdigit (p[0]))
      return FALSE;
    for (gsize i = 0; i < len; i++)
      if (!g_ascii_isalnum (p[i]) && p[i] != '_')
        return FALSE;
    parts++;
    if (!end)
      break;
    p = end + 1;
  }
  return parts >= 2;
}

char *
vd_app_id_to_path (const char *id)
{
  g_autofree char *slashes = NULL;

  if (!vd_app_id_is_valid (id))
    return NULL;
  slashes = g_strdup (id);
  g_strdelimit (slashes, ".", '/');
  return g_strconcat ("/", slashes, NULL);
}

gboolean
vd_char_is_invisible (gunichar c)
{
  switch (g_unichar_type (c)) {
  case G_UNICODE_CONTROL:               /* Cc: C0, DEL and C1 */
  case G_UNICODE_FORMAT:                /* Cf: bidi marks, embeddings, overrides and isolates, the zero-width ones,
                                           the soft hyphen, the byte order mark, the tags */
  case G_UNICODE_LINE_SEPARATOR:        /* Zl, Zp: line breaks that are not newlines */
  case G_UNICODE_PARAGRAPH_SEPARATOR:
    return TRUE;
  default:
    return FALSE;
  }
}

gboolean
vd_path_is_safe (const char *path)
{
  g_auto (GStrv) parts = NULL;

  if (!path || !*path || strlen (path) > 200 || path[0] == '/' || !g_utf8_validate (path, -1, NULL))
    return FALSE;
  for (const char *c = path; *c; c = g_utf8_next_char (c))
    if (*c == '\\' || vd_char_is_invisible (g_utf8_get_char (c)))
      return FALSE;
  parts = g_strsplit (path, "/", -1);
  for (int i = 0; parts[i]; i++)
    if (!*parts[i] || !strcmp (parts[i], "..") || !strcmp (parts[i], "."))
      return FALSE;
  return TRUE;
}

/* ---- YAML as a tree: scalars, sequences, mappings, nothing else ------------------------------------------------- */

typedef enum { Y_SCALAR, Y_SEQ, Y_MAP } YType;

typedef struct _YNode {
  YType      type;
  char      *text;         /* a scalar's */
  GPtrArray *kids;         /* a sequence's items; a mapping's key, value, key, value... */
  int        line;
} YNode;

static void
ynode_free (YNode *n)
{
  if (!n)
    return;
  g_free (n->text);
  g_clear_pointer (&n->kids, g_ptr_array_unref);
  g_free (n);
}

static YNode *
ynode_new (YType type, int line)
{
  YNode *n = g_new0 (YNode, 1);

  n->type = type;
  n->line = line;
  if (type != Y_SCALAR)
    n->kids = g_ptr_array_new_with_free_func ((GDestroyNotify) ynode_free);
  return n;
}

typedef struct {
  yaml_parser_t parser;
  int           nodes;
} Reader;

static gboolean
next_event (Reader *r, yaml_event_t *ev, GError **error)
{
  if (!yaml_parser_parse (&r->parser, ev)) {
    g_set_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_SYNTAX, "line %zu: %s",
                 r->parser.problem_mark.line + 1, r->parser.problem ? r->parser.problem : "not YAML");
    return FALSE;
  }
  return TRUE;
}

/* Reads the node `ev` starts, and everything under it. Consumes `ev` (it is deleted on every path). */
static YNode *
read_node (Reader *r, yaml_event_t *ev, int depth, GError **error)
{
  int line = (int) ev->start_mark.line + 1;
  const yaml_char_t *anchor = NULL;
  YNode *node = NULL;
  YType type = Y_SCALAR;

  if (++r->nodes > MAX_NODES || depth > MAX_DEPTH) {
    g_set_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_TOO_BIG, "line %d: the manifest is too large or too deeply nested", line);
    goto fail;
  }
  switch (ev->type) {
  case YAML_SCALAR_EVENT:
    anchor = ev->data.scalar.anchor;
    if (!anchor && !memchr (ev->data.scalar.value, 0, ev->data.scalar.length)) {
      node = ynode_new (Y_SCALAR, line);
      node->text = g_strndup ((const char *) ev->data.scalar.value, ev->data.scalar.length);
      yaml_event_delete (ev);
      if (!g_utf8_validate (node->text, -1, NULL)) {
        g_set_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_SYNTAX, "line %d: not valid UTF-8", line);
        ynode_free (node);
        return NULL;
      }
      return node;
    }
    break;
  case YAML_SEQUENCE_START_EVENT:
    anchor = ev->data.sequence_start.anchor;
    type = Y_SEQ;
    break;
  case YAML_MAPPING_START_EVENT:
    anchor = ev->data.mapping_start.anchor;
    type = Y_MAP;
    break;
  default:
    break;
  }
  if (anchor || (ev->type != YAML_SEQUENCE_START_EVENT && ev->type != YAML_MAPPING_START_EVENT)) {
    g_set_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_SYNTAX,
                 "line %d: anchors, aliases and binary text are not allowed", line);
    goto fail;
  }

  node = ynode_new (type, line);
  yaml_event_delete (ev);
  for (;;) {
    yaml_event_t child;
    YNode *kid;

    if (!next_event (r, &child, error)) {
      ynode_free (node);
      return NULL;
    }
    if (child.type == (type == Y_SEQ ? YAML_SEQUENCE_END_EVENT : YAML_MAPPING_END_EVENT)) {
      yaml_event_delete (&child);
      return node;
    }
    kid = read_node (r, &child, depth + 1, error);
    if (!kid) {
      ynode_free (node);
      return NULL;
    }
    g_ptr_array_add (node->kids, kid);
  }

fail:
  yaml_event_delete (ev);
  return NULL;
}

/* the one document's root, or NULL for an empty one; FALSE with `error` set when it is not usable */
static gboolean
read_document (const char *data, gsize len, YNode **root, GError **error)
{
  Reader r = { 0 };
  yaml_event_t ev;
  gboolean ok = FALSE;

  *root = NULL;
  if (!yaml_parser_initialize (&r.parser)) {
    g_set_error_literal (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_SYNTAX, "cannot start the YAML parser");
    return FALSE;
  }
  yaml_parser_set_input_string (&r.parser, (const unsigned char *) data, len);

  if (!next_event (&r, &ev, error))
    goto out;
  yaml_event_delete (&ev);                       /* stream start */
  if (!next_event (&r, &ev, error))
    goto out;
  if (ev.type == YAML_STREAM_END_EVENT) {        /* nothing in it */
    yaml_event_delete (&ev);
    ok = TRUE;
    goto out;
  }
  yaml_event_delete (&ev);                       /* document start */
  if (!next_event (&r, &ev, error))
    goto out;
  *root = read_node (&r, &ev, 0, error);
  if (!*root)
    goto out;
  if (!next_event (&r, &ev, error))              /* document end */
    goto out;
  yaml_event_delete (&ev);
  if (!next_event (&r, &ev, error))
    goto out;
  if (ev.type != YAML_STREAM_END_EVENT) {
    g_set_error_literal (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_SYNTAX,
                         "more than one YAML document: a manifest is one");
    yaml_event_delete (&ev);
    goto out;
  }
  yaml_event_delete (&ev);
  ok = TRUE;

out:
  if (!ok)
    g_clear_pointer (root, ynode_free);
  yaml_parser_delete (&r.parser);
  return ok;
}

/* ---- the manifest ---------------------------------------------------------------------------------------------- */

static void problem (VdManifest *m, const char *fmt, ...) G_GNUC_PRINTF (2, 3);

static void
problem (VdManifest *m, const char *fmt, ...)
{
  va_list ap;

  va_start (ap, fmt);
  g_ptr_array_add (m->problems, g_strdup_vprintf (fmt, ap));
  va_end (ap);
}

static char *
dotted (const char *where, const char *key)
{
  return *where ? g_strconcat (where, ".", key, NULL) : g_strdup (key);
}

static YNode *
map_get (YNode *map, const char *key)
{
  for (guint i = 0; i + 1 < map->kids->len; i += 2) {
    YNode *k = map->kids->pdata[i];

    if (k->type == Y_SCALAR && !strcmp (k->text, key))
      return map->kids->pdata[i + 1];
  }
  return NULL;
}

/* the unknown and repeated keys of a mapping */
static void
check_keys (VdManifest *m, YNode *map, const char *where, const char *const *allowed)
{
  g_autoptr (GHashTable) seen = g_hash_table_new (g_str_hash, g_str_equal);

  for (guint i = 0; i < map->kids->len; i += 2) {
    YNode *k = map->kids->pdata[i];
    g_autofree char *name = NULL;

    if (k->type != Y_SCALAR) {
      problem (m, "%s: line %d: a key must be text", *where ? where : "manifest", k->line);
      continue;
    }
    name = dotted (where, k->text);
    if (!g_strv_contains (allowed, k->text))
      problem (m, "%s: unknown key (line %d)", name, k->line);
    else if (!g_hash_table_add (seen, k->text))
      problem (m, "%s: given twice (line %d)", name, k->line);
  }
}

/* a section of the manifest: the mapping under `key`, or NULL (a problem when it is there but not a mapping) */
static YNode *
section (VdManifest *m, YNode *root, const char *key, gboolean required)
{
  YNode *n = map_get (root, key);

  if (!n) {
    if (required)
      problem (m, "%s: missing", key);
    return NULL;
  }
  if (n->type != Y_MAP) {
    problem (m, "%s: must be a section of keys (line %d)", key, n->line);
    return NULL;
  }
  return n;
}

typedef enum {
  T_REQUIRED = 1 << 0,
  T_MULTILINE = 1 << 1,      /* newlines allowed */
  T_NO_MARKUP = 1 << 2,      /* no quotes, backslashes, < > & */
} TextFlags;

#define ZWNJ 0x200c
#define ZWJ  0x200d

/* a character that shows: not a control, format or separator character (Cc, Cf, Zs, Zl, Zp). A letter, a mark (a
 * variation selector is one) or a symbol (an emoji) is. */
static gboolean
shows (gunichar c)
{
  switch (g_unichar_type (c)) {
  case G_UNICODE_CONTROL:
  case G_UNICODE_FORMAT:
  case G_UNICODE_SPACE_SEPARATOR:
  case G_UNICODE_LINE_SEPARATOR:
  case G_UNICODE_PARAGRAPH_SEPARATOR:
    return FALSE;
  default:
    return TRUE;
  }
}

/* the first character of `text` that may not be there, 0 when there is none: no control or format character (a bidi
 * override in a name shows it backwards; a zero-width one makes two names that look the same), no newline but in
 * multiline text, no markup's characters where it says so. The zero-width non-joiner and joiner are the exception,
 * as IDNA's CONTEXTJ has them, simpler: each between two characters that show (Persian writes words with the
 * non-joiner, emoji sequences are made with the joiner), so never first or last, nor next to another. */
static gunichar
unclean_char (const char *text, TextFlags flags)
{
  gunichar before = 0;

  for (const char *p = text; *p; p = g_utf8_next_char (p)) {
    gunichar c = g_utf8_get_char (p);

    if (c == ZWNJ || c == ZWJ) {
      const char *next = g_utf8_next_char (p);

      if (!before || !shows (before) || !*next || !shows (g_utf8_get_char (next)))
        return c;
    } else if (c == '\n' && (flags & T_MULTILINE)) {
      /* allowed */
    } else if (vd_char_is_invisible (c) || (flags & T_NO_MARKUP && c < 0x80 && strchr ("\"\\<>&", (int) c))) {
      return c;
    }
    before = c;
  }
  return 0;
}

static gboolean
text_is_clean (const char *text, TextFlags flags)
{
  return unclean_char (text, flags) == 0;
}

gboolean
vd_app_name_is_valid (const char *name)
{
  glong len;

  if (!name || !g_utf8_validate (name, -1, NULL))
    return FALSE;
  len = g_utf8_strlen (name, -1);
  return len >= 1 && len <= 64 && text_is_clean (name, T_NO_MARKUP);
}

/* the text under `key` in `map`: a copy, or NULL (with a problem if it is wrong, or missing and required) */
static char *
read_text (VdManifest *m, YNode *map, const char *where, const char *key, TextFlags flags, glong max)
{
  g_autofree char *name = dotted (where, key);
  YNode *n = map ? map_get (map, key) : NULL;
  glong len;

  if (!n) {
    if (flags & T_REQUIRED)
      problem (m, "%s: missing", name);
    return NULL;
  }
  if (n->type != Y_SCALAR) {
    problem (m, "%s: must be text (line %d)", name, n->line);
    return NULL;
  }
  len = g_utf8_strlen (n->text, -1);
  if (len == 0) {
    problem (m, "%s: is empty (line %d)", name, n->line);
    return NULL;
  }
  if (len > max) {
    problem (m, "%s: longer than %ld characters (line %d)", name, max, n->line);
    return NULL;
  }
  if (!text_is_clean (n->text, flags)) {
    gunichar c = unclean_char (n->text, flags);

    /* (said by its code point: the character itself would do in the message what it does in the field) */
    if (c == ZWNJ || c == ZWJ)
      problem (m, "%s: has U+%04X, a zero-width joiner or non-joiner, which is allowed only between two characters "
               "that show (line %d)", name, c, n->line);
    else if (vd_char_is_invisible (c))
      problem (m, "%s: has U+%04X, a control or invisible formatting character, which is not allowed (line %d)", name,
               c, n->line);
    else
      problem (m, "%s: has a character that is not allowed there, '%c' (line %d)", name, (int) c, n->line);
    return NULL;
  }
  return g_strdup (n->text);
}

static gboolean
version_is_valid (const char *v)
{
  if (!g_ascii_isdigit (v[0]))
    return FALSE;
  for (const char *p = v; *p; p++)
    if (!g_ascii_isalnum (*p) && !strchr (".+~-", *p))
      return FALSE;
  return TRUE;
}

static gboolean
sdk_range_is_valid (const char *s)
{
  const char *p = s;

  if (strncmp (p, ">=", 2))
    return FALSE;
  p += 2;
  while (*p == ' ')
    p++;
  if (!g_ascii_isdigit (*p))
    return FALSE;
  for (; *p; p++)
    if (!g_ascii_isdigit (*p) && *p != '.')
      return FALSE;
  return !g_str_has_suffix (s, ".");
}

static gboolean
url_is_valid (const char *url, gboolean allow_mailto)
{
  if (g_str_has_prefix (url, "https://"))
    return url[8] != '\0' && !strpbrk (url, " <>\"");
  return allow_mailto && g_str_has_prefix (url, "mailto:") && url[7] != '\0' && !strpbrk (url, " <>\"");
}

static char **
read_list (VdManifest *m, YNode *map, const char *where, const char *key, guint max)
{
  g_autofree char *name = dotted (where, key);
  YNode *n = map ? map_get (map, key) : NULL;
  GPtrArray *out = g_ptr_array_new_with_free_func (g_free);

  if (n && n->type != Y_SEQ)
    problem (m, "%s: must be a list (line %d)", name, n->line);
  else if (n) {
    if (n->kids->len > max)
      problem (m, "%s: more than %u entries (line %d)", name, max, n->line);
    for (guint i = 0; i < n->kids->len && i < max; i++) {
      YNode *item = n->kids->pdata[i];

      if (item->type != Y_SCALAR)
        problem (m, "%s: entry %u must be text (line %d)", name, i + 1, item->line);
      else
        g_ptr_array_add (out, g_strdup (item->text));
    }
  }
  g_ptr_array_add (out, NULL);
  return (char **) g_ptr_array_free (out, FALSE);
}

static void
fill (VdManifest *m, YNode *root)
{
  static const char *const top[] = { "schema", "app", "publisher", "build", "permissions", "usb", "market", NULL };
  static const char *const app_keys[] = { "id", "name", "version", "summary", "description", "category", NULL };
  static const char *const pub_keys[] = { "name", "website", "support", NULL };
  static const char *const build_keys[] = { "system", "target", "sdk", "executable", NULL };
  static const char *const market_keys[] = { "icon", "screenshots", NULL };
  g_autofree char *schema = NULL;
  YNode *app, *pub, *build, *market;
  g_autofree char *known = g_strjoinv (", ", (char **) permissions);

  if (!root) {
    problem (m, "manifest: empty");
    return;
  }
  if (root->type != Y_MAP) {
    problem (m, "manifest: must be a list of keys, starting with schema and app");
    return;
  }
  check_keys (m, root, "", top);

  schema = read_text (m, root, "", "schema", T_REQUIRED, 8);
  if (schema && !strcmp (schema, "1"))
    m->schema = 1;
  else if (schema)
    problem (m, "schema: %s is not a schema this tool knows (1)", schema);

  app = section (m, root, "app", TRUE);
  if (app) {
    check_keys (m, app, "app", app_keys);
    m->id = read_text (m, app, "app", "id", T_REQUIRED, 120);
    if (m->id && !vd_app_id_is_valid (m->id)) {
      problem (m, "app.id: \"%s\" is not an app id: dotted parts of letters, digits and underscores, at least two, none starting with a digit, like top.example.notes", m->id);
      g_clear_pointer (&m->id, g_free);
    }
    m->name = read_text (m, app, "app", "name", T_REQUIRED | T_NO_MARKUP, 64);
    m->version = read_text (m, app, "app", "version", T_REQUIRED, 64);
    if (m->version && !version_is_valid (m->version)) {
      problem (m, "app.version: \"%s\" must start with a digit and use only letters, digits and . + ~ -", m->version);
      g_clear_pointer (&m->version, g_free);
    }
    m->summary = read_text (m, app, "app", "summary", T_REQUIRED, 120);
    m->description = read_text (m, app, "app", "description", T_MULTILINE, 4000);
    m->category = read_text (m, app, "app", "category", 0, 32);
    if (m->category) {
      gboolean ok = g_ascii_islower (m->category[0]);

      for (const char *p = m->category; *p && ok; p++)
        ok = g_ascii_islower (*p) || *p == '-';
      if (!ok) {
        problem (m, "app.category: \"%s\" must be lower case letters and hyphens", m->category);
        g_clear_pointer (&m->category, g_free);
      }
    }
  }

  pub = section (m, root, "publisher", FALSE);
  if (pub) {
    check_keys (m, pub, "publisher", pub_keys);
    m->publisher_name = read_text (m, pub, "publisher", "name", T_NO_MARKUP, 64);
    m->publisher_website = read_text (m, pub, "publisher", "website", 0, 200);
    if (m->publisher_website && !url_is_valid (m->publisher_website, FALSE)) {
      problem (m, "publisher.website: must be an https:// address");
      g_clear_pointer (&m->publisher_website, g_free);
    }
    m->publisher_support = read_text (m, pub, "publisher", "support", 0, 200);
    if (m->publisher_support && !url_is_valid (m->publisher_support, TRUE)) {
      problem (m, "publisher.support: must be an https:// address or a mailto: one");
      g_clear_pointer (&m->publisher_support, g_free);
    }
  }

  build = section (m, root, "build", FALSE);
  if (build) {
    check_keys (m, build, "build", build_keys);
    m->build_system = read_text (m, build, "build", "system", 0, 16);
    if (m->build_system && strcmp (m->build_system, "meson")) {
      problem (m, "build.system: only meson is supported");
      g_clear_pointer (&m->build_system, g_free);
    }
    m->build_target = read_text (m, build, "build", "target", 0, 16);
    if (m->build_target && strcmp (m->build_target, "arm64")) {
      problem (m, "build.target: only arm64 is supported");
      g_clear_pointer (&m->build_target, g_free);
    }
    m->build_sdk = read_text (m, build, "build", "sdk", 0, 32);
    if (m->build_sdk && !sdk_range_is_valid (m->build_sdk)) {
      problem (m, "build.sdk: \"%s\" must look like >=1.0", m->build_sdk);
      g_clear_pointer (&m->build_sdk, g_free);
    }
    m->build_executable = read_text (m, build, "build", "executable", 0, 200);
    if (m->build_executable && !vd_path_is_safe (m->build_executable)) {
      problem (m, "build.executable: must be a path inside the build directory, like src/notes");
      g_clear_pointer (&m->build_executable, g_free);
    }
  }
  if (!m->build_system)
    m->build_system = g_strdup ("meson");

  g_strfreev (m->permissions);
  m->permissions = read_list (m, root, "", "permissions", 32);
  for (int i = 0; m->permissions[i]; i++) {
    if (!g_strv_contains (permissions, m->permissions[i]))
      problem (m, "permissions: \"%s\" is not a permission (%s)", m->permissions[i], known);
    for (int j = 0; j < i; j++)
      if (!strcmp (m->permissions[i], m->permissions[j])) {
        problem (m, "permissions: \"%s\" is listed twice", m->permissions[i]);
        break;
      }
  }

  g_strfreev (m->usb);
  m->usb = read_list (m, root, "", "usb", MAX_USB);
  for (int i = 0; m->usb[i]; i++) {
    char *id = vd_usb_id_normalize (m->usb[i]);

    if (!id) {
      problem (m, "usb: \"%s\" is not a USB device: its vendor and product ids, 4 hex digits each, like 1d50:6089, "
               "or the vendor's and * for any of its products, like 1d50:*", m->usb[i]);
      continue;
    }
    g_free (m->usb[i]);
    m->usb[i] = id;
    for (int j = 0; j < i; j++)
      if (!strcmp (m->usb[i], m->usb[j])) {
        problem (m, "usb: \"%s\" is listed twice", m->usb[i]);
        break;
      }
  }
  if (m->usb[0] && !g_strv_contains ((const char *const *) m->permissions, "usb"))
    problem (m, "usb: the app has these USB devices only with the usb permission: add usb to permissions");
  if (!m->usb[0] && g_strv_contains ((const char *const *) m->permissions, "usb"))
    problem (m, "permissions: usb gives the app the USB devices listed under usb:, and there are none");

  market = section (m, root, "market", FALSE);
  if (market) {
    check_keys (m, market, "market", market_keys);
    m->icon = read_text (m, market, "market", "icon", 0, 200);
    if (m->icon && !vd_path_is_safe (m->icon)) {
      problem (m, "market.icon: must be a path inside the project, like assets/icon.png");
      g_clear_pointer (&m->icon, g_free);
    }
    g_strfreev (m->screenshots);
    m->screenshots = read_list (m, market, "market", "screenshots", MAX_SHOTS);
    for (int i = 0; m->screenshots[i]; i++)
      if (!vd_path_is_safe (m->screenshots[i]))
        problem (m, "market.screenshots: \"%s\" must be a path inside the project", m->screenshots[i]);
  }
}

VdManifest *
vd_manifest_parse (const char *data, gsize len, GError **error)
{
  VdManifest *m;
  YNode *root = NULL;

  if (len > VD_MANIFEST_MAX_BYTES) {
    g_set_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_TOO_BIG, "the manifest is larger than %d bytes",
                 VD_MANIFEST_MAX_BYTES);
    return NULL;
  }
  if (!read_document (data, len, &root, error))
    return NULL;

  m = g_new0 (VdManifest, 1);
  m->problems = g_ptr_array_new_with_free_func (g_free);
  m->permissions = g_new0 (char *, 1);
  m->usb = g_new0 (char *, 1);
  m->screenshots = g_new0 (char *, 1);
  fill (m, root);
  ynode_free (root);
  return m;
}

VdManifest *
vd_manifest_load (const char *path, GError **error)
{
  g_autofree char *data = NULL;
  GStatBuf st;
  gsize len;

  if (g_stat (path, &st) == 0 && st.st_size > VD_MANIFEST_MAX_BYTES) {
    g_set_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_TOO_BIG, "%s is larger than %d bytes", path,
                 VD_MANIFEST_MAX_BYTES);
    return NULL;
  }
  if (!g_file_get_contents (path, &data, &len, error))
    return NULL;
  return vd_manifest_parse (data, len, error);
}

void
vd_manifest_free (VdManifest *m)
{
  if (!m)
    return;
  g_free (m->id);
  g_free (m->name);
  g_free (m->version);
  g_free (m->summary);
  g_free (m->description);
  g_free (m->category);
  g_free (m->publisher_name);
  g_free (m->publisher_website);
  g_free (m->publisher_support);
  g_free (m->build_system);
  g_free (m->build_target);
  g_free (m->build_sdk);
  g_free (m->build_executable);
  g_strfreev (m->permissions);
  g_strfreev (m->usb);
  g_free (m->icon);
  g_strfreev (m->screenshots);
  g_clear_pointer (&m->problems, g_ptr_array_unref);
  g_free (m);
}

gboolean
vd_manifest_is_valid (const VdManifest *m)
{
  return m->problems->len == 0;
}

char *
vd_manifest_executable (const VdManifest *m)
{
  g_autofree char *lower = NULL;
  const char *last;

  if (m->build_executable)
    return g_strdup (m->build_executable);
  if (!m->id)
    return NULL;
  last = strrchr (m->id, '.');
  last = last ? last + 1 : m->id;
  lower = g_ascii_strdown (last, -1);
  return g_strconcat ("src/", lower, NULL);
}
