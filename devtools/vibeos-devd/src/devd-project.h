/* Projects: directories under ~/.local/share/vibeos/projects, each with a vibeos-app.yaml. */
#pragma once

#include <glib.h>

#include "vd-manifest.h"

G_BEGIN_DECLS

typedef struct {
  char *id;
  char *name;       /* "" when the manifest cannot be read */
  char *version;
  char *path;
} DevdProject;

void        devd_project_free     (DevdProject *project);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (DevdProject, devd_project_free)

/* the project templates (names), sorted */
char      **devd_templates_list   (void);

/* a new project from `template`: its directory. Errors are G_DBUS_ERROR codes: INVALID_ARGS (template, id or name not
 * right), FILE_EXISTS (the id is taken), FAILED */
char       *devd_project_create   (const char *template, const char *app_id, const char *name, GError **error);

/* its icon (data/<app id>.svg) made again from a Font Awesome glyph (`glyph`: "calculator") and a colour ("#1e88e5",
 * "blue"): INVALID_ARGS says which is wrong and what is there, FILE_NOT_FOUND when the project has no icon file */
gboolean    devd_project_set_icon (const char *app_id, const char *glyph, const char *color, GError **error);

/* every project (DevdProject *), by id */
GPtrArray  *devd_project_list     (void);
/* its directory: INVALID_ARGS for an id that is not an app id, FILE_NOT_FOUND for no such project */
char       *devd_project_path     (const char *app_id, GError **error);
/* the project's manifest as it is now (check its `problems` and that its id is the project's) */
VdManifest *devd_project_manifest (const char *app_id, GError **error);
/* "where: what" for each thing wrong with the manifest and the files it names (strings); empty: valid */
GPtrArray  *devd_project_validate (const char *app_id, GError **error);
/* where the built program is (NULL when the manifest cannot say), and whether it is there */
char       *devd_project_executable (const char *app_id, GError **error);
gboolean    devd_project_is_built (const char *app_id);

/* removes a directory tree without following links (for what this daemon made itself) */
void        devd_remove_tree      (const char *path);

G_END_DECLS
