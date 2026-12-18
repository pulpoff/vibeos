/* Reading the kernel's files: /proc, /sys, /etc, as the readers of every tab do.
 *
 * Every path is the system's own ("/sys/class/thermal"), read under a root that is "/" on a device and a fixture tree
 * in the tests (info_root_set, or INFO_ROOT in the environment of the app, for pictures of a phone taken on a
 * computer). Nothing here writes. A file that is not there, cannot be read or is empty reads as NULL (or FALSE):
 * every value the app shows may be missing, and says so. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

/* the root the paths are read under: NULL or "/" for the system's own */
void        info_root_set    (const char *root);
const char *info_root_get    (void);
/* `path` under the root */
char       *info_path        (const char *path);

/* the file's text, at most 1 MiB, its trailing white space taken off; NULL when it cannot be read or is empty */
char       *info_read        (const char *path);
/* its first line, without white space around it */
char       *info_read_line   (const char *path);
/* a whole number at its start (decimal, or hex with 0x); FALSE without one */
gboolean    info_read_int    (const char *path, gint64 *value);
gboolean    info_read_double (const char *path, double *value);
/* printf-style path */
char       *info_readf       (const char *format, ...) G_GNUC_PRINTF (1, 2);
gboolean    info_read_intf   (gint64 *value, const char *format, ...) G_GNUC_PRINTF (2, 3);
gboolean    info_exists      (const char *path);

/* the names in a directory that start with `prefix` (NULL: all), in natural order (cpu2 before cpu10) */
GPtrArray  *info_dir         (const char *path, const char *prefix);
/* where the link at `path` points, made absolute (without the root), or NULL */
char       *info_link        (const char *path);

/* a NUL-separated list (a device tree property) as a NULL-terminated vector, without empty entries */
char      **info_read_strv   (const char *path);

/* the value of KEY in a file of KEY=VALUE lines (a uevent, os-release), quotes taken off */
char       *info_keyfile_get (const char *text, const char *key);

G_END_DECLS
