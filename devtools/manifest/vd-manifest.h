/* vd-manifest: a project's vibeos-app.yaml (schema 1; docs/developer/manifest.md).
 *
 * vd_manifest_parse () returns NULL only when the text is not usable YAML (a syntax error, an alias or anchor, more
 * than one document, a file too large or too deeply nested). Anything else wrong with it is a problem, kept in
 * `problems` as "where: what", and whatever could be read is in the fields, so a tool can show every mistake at once.
 * A manifest is valid when `problems` is empty. Unknown keys are problems too: an agent's typo is caught here, not at
 * the market.
 *
 * Whether the files the manifest names exist is the project's business (vibeos-devd), not the manifest's. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

#define VD_MANIFEST_ERROR (vd_manifest_error_quark ())
GQuark vd_manifest_error_quark (void);

typedef enum {
  VD_MANIFEST_ERROR_IO,
  VD_MANIFEST_ERROR_SYNTAX,
  VD_MANIFEST_ERROR_TOO_BIG,
} VdManifestError;

/* the manifest is read as far as this many bytes */
#define VD_MANIFEST_MAX_BYTES (256 * 1024)
#define VD_MANIFEST_FILE "vibeos-app.yaml"

typedef struct {
  int        schema;             /* 0 when missing or not a schema this tool knows */
  char      *id;                 /* app.id: reverse-DNS, the GApplication id, the desktop file's name */
  char      *name;
  char      *version;
  char      *summary;
  char      *description;        /* NULL when not given */
  char      *category;           /* NULL when not given */
  char      *publisher_name;
  char      *publisher_website;
  char      *publisher_support;
  char      *build_system;       /* "meson" */
  char      *build_target;       /* "arm64" or NULL */
  char      *build_sdk;          /* ">=1.0" or NULL */
  char      *build_executable;   /* where meson puts the program, in the build directory; NULL: the default */
  char     **permissions;        /* never NULL; the sandbox's names */
  char     **usb;                /* never NULL; the USB devices the usb permission gives, "1d50:6089" or "1d50:*",
                                  * lower case */
  char      *icon;               /* market.icon, relative to the project, or NULL */
  char     **screenshots;        /* never NULL */
  GPtrArray *problems;           /* char *, never NULL */
} VdManifest;

VdManifest *vd_manifest_parse   (const char *data, gsize len, GError **error);
/* reads `path` (at most VD_MANIFEST_MAX_BYTES) and parses it */
VdManifest *vd_manifest_load    (const char *path, GError **error);
void        vd_manifest_free    (VdManifest *manifest);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (VdManifest, vd_manifest_free)

gboolean    vd_manifest_is_valid (const VdManifest *manifest);
/* where the program is in the build directory: build.executable, or "src/" and the id's last part in lower case */
char       *vd_manifest_executable (const VdManifest *manifest);

/* the permissions an app may declare: the sandbox's names (sandbox/src/vs-perms.h), NULL-terminated */
const char *const *vd_permission_names (void);
/* a USB device as the manifest's usb: names it, "vvvv:pppp" (vendor and product id, 4 hex digits each) or "vvvv:*"
 * (any product of the vendor), in lower case; NULL when it is not one */
char       *vd_usb_id_normalize (const char *id);

/* app ids: at least two dot-separated parts of ASCII letters, digits and underscores, none starting with a digit,
 * at most 120 characters (so it is also a valid D-Bus name, GApplication id and object path once the dots are
 * slashes) */
gboolean    vd_app_id_is_valid  (const char *id);
/* an app's name: 1 to 64 characters, no control or invisible formatting characters (vd_char_is_invisible), quotes,
 * backslashes or < > & (it goes into a desktop file, an AppStream file, a C string and a manifest as it is) */
gboolean    vd_app_name_is_valid (const char *name);
/* a character no text of a manifest may have (but newlines in the description, and the zero-width non-joiner and
 * joiner between two characters that show: a Persian word, an emoji sequence): Unicode's control characters (Cc),
 * format characters (Cf: the bidi marks, embeddings, overrides and isolates, the zero-width ones, the soft hyphen,
 * the byte order mark, the tags) and line and paragraph separators (Zl, Zp). A U+202E in a name shows the rest of
 * it backwards, a zero-width one makes a name that looks like another. A path may have none of them. */
gboolean    vd_char_is_invisible (gunichar c);
/* the object path of an app id: "top.vibeos.notes" is "/top/vibeos/notes" (NULL for an id that is not valid) */
char       *vd_app_id_to_path   (const char *id);
/* a path that stays inside the project: relative, UTF-8, no "..", no empty parts, no backslashes, no control or
 * invisible formatting characters */
gboolean    vd_path_is_safe     (const char *path);

G_END_DECLS
