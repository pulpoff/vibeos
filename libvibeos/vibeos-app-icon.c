/* An app's icon as the home screen shows it: see vibeos-app-icon.h. The pack is read again when another is picked;
 * its maps are read as GVariant text, whose dictionaries a JSON object of strings is (a{ss}: no JSON library). */
#include "vibeos-app-icon.h"

#include <string.h>

static GMutex lock;

static struct {
  gboolean   looked;          /* vibeos.Shell looked for */
  GSettings *shell;           /* NULL: no launcher's settings here */
  char      *pack;            /* the pack read ("" none) */
  char      *dir;
  GVariant  *map, *filter;    /* gnome-map.json, appfilter.json: a{ss}, or NULL */
} P;

static GVariant *
read_map (const char *dir, const char *name)
{
  g_autofree char *path = g_build_filename (dir, name, NULL);
  g_autofree char *text = NULL;

  if (!g_file_get_contents (path, &text, NULL, NULL))
    return NULL;
  return g_variant_parse (G_VARIANT_TYPE ("a{ss}"), text, NULL, NULL, NULL);
}

/* the pack folder of that id: the user's data dir first, as the launcher's icons_list_packs () */
static char *
pack_dir (const char *id)
{
  const char *const *system = g_get_system_data_dirs ();
  g_autoptr (GPtrArray) bases = g_ptr_array_new ();

  g_ptr_array_add (bases, (gpointer) g_get_user_data_dir ());
  for (guint i = 0; system[i]; i++)
    g_ptr_array_add (bases, (gpointer) system[i]);
  for (guint i = 0; i < bases->len; i++)
    {
      char *dir = g_build_filename (bases->pdata[i], "vibeos-launcher", "iconpacks", id, NULL);
      g_autofree char *map = g_build_filename (dir, "gnome-map.json", NULL);

      if (g_file_test (map, G_FILE_TEST_IS_REGULAR))
        return dir;
      g_free (dir);
    }
  return NULL;
}

/* the pack picked now, read if it is not the one read (with the lock held) */
static void
pack_update (void)
{
  g_autofree char *id = NULL;

  if (!P.looked)
    {
      GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
      g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Shell", TRUE)
                                                  : NULL;

      P.looked = TRUE;
      if (schema && g_settings_schema_has_key (schema, "icon-pack"))
        P.shell = g_settings_new_full (schema, NULL, NULL);
    }
  id = P.shell ? g_settings_get_string (P.shell, "icon-pack") : g_strdup ("");
  if (P.pack && g_str_equal (id, P.pack))
    return;
  g_free (P.pack);
  P.pack = g_strdup (id);
  g_clear_pointer (&P.dir, g_free);
  g_clear_pointer (&P.map, g_variant_unref);
  g_clear_pointer (&P.filter, g_variant_unref);
  /* (a name that is a folder's, not a path) */
  if (!*id || strchr (id, '/') || g_str_equal (id, "..") || !(P.dir = pack_dir (id)))
    return;
  P.map = read_map (P.dir, "gnome-map.json");
  P.filter = read_map (P.dir, "appfilter.json");
}

GIcon *
vibeos_app_icon_from_pack (const char *desktop_id)
{
  const char *drawable = NULL;
  GIcon *icon = NULL;

  if (!desktop_id)
    return NULL;
  g_mutex_lock (&lock);
  pack_update ();
  if (P.map)
    g_variant_lookup (P.map, desktop_id, "&s", &drawable);
  /* an Android app of Waydroid's: its package in the pack's Android mapping */
  if (!drawable && P.filter && g_str_has_prefix (desktop_id, "waydroid.") && g_str_has_suffix (desktop_id, ".desktop"))
    {
      g_autofree char *package = g_strndup (desktop_id + strlen ("waydroid."),
                                            strlen (desktop_id) - strlen ("waydroid.") - strlen (".desktop"));

      g_variant_lookup (P.filter, package, "&s", &drawable);
    }
  if (drawable && *drawable && !strchr (drawable, '/'))
    {
      g_autofree char *png = g_strconcat (drawable, ".png", NULL);
      g_autofree char *path = g_build_filename (P.dir, "icons", png, NULL);

      if (g_file_test (path, G_FILE_TEST_IS_REGULAR))
        {
          g_autoptr (GFile) file = g_file_new_for_path (path);

          icon = g_file_icon_new (file);
        }
    }
  g_mutex_unlock (&lock);
  return icon;
}

GIcon *
vibeos_app_icon (GAppInfo *app)
{
  GIcon *icon = app ? vibeos_app_icon_from_pack (g_app_info_get_id (app)) : NULL;

  if (!icon && app && g_app_info_get_icon (app))
    icon = g_object_ref (g_app_info_get_icon (app));
  return icon ? icon : g_themed_icon_new ("application-x-executable");
}
