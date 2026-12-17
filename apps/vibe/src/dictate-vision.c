/* dictate-vision: see dictate-vision.h. */
#include "dictate-vision.h"

#define SCHEMA "vibeos.Interface"
#define KEY    "vision-help"

/* what Vision help turns on, whatever their switches say */
static const char *const FORCED[] = {
  "talk-speak", "talk-listen-again", "cue-sounds", "cue-haptics", "announce-calls",
};

/* vibeos.Interface, made once, for the app's life; NULL where it has no vision-help (an older libvibeos) */
static GSettings *
interface (void)
{
  static gsize once;
  static GSettings *settings;

  if (g_once_init_enter (&once))
    {
      GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
      g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, SCHEMA, TRUE) : NULL;

      if (schema && g_settings_schema_has_key (schema, KEY))
        settings = g_settings_new_full (schema, NULL, NULL);
      g_once_init_leave (&once, 1);
    }
  return settings;
}

gboolean
dictate_vision_available (void)
{
  return interface () != NULL;
}

gboolean
dictate_vision_help (void)
{
  GSettings *settings = interface ();

  return settings && g_settings_get_boolean (settings, KEY);
}

static gint64 turned_on;        /* when this process last turned it on, monotonic µs; 0 never */

void
dictate_vision_set_help (gboolean on)
{
  GSettings *settings = interface ();

  if (!settings)
    return;
  g_message ("vision help: %s", on ? "on" : "off");
  turned_on = on ? g_get_monotonic_time () : 0;
  g_settings_set_boolean (settings, KEY, on);
}

gboolean
dictate_vision_just_turned_on (void)
{
  return turned_on && g_get_monotonic_time () - turned_on < 30 * G_USEC_PER_SEC;
}

gboolean
dictate_vision_forces (const char *key)
{
  for (guint i = 0; i < G_N_ELEMENTS (FORCED); i++)
    if (g_str_equal (key, FORCED[i]))
      return TRUE;
  return FALSE;
}

gboolean
dictate_setting_on (GSettings *settings, const char *key)
{
  if (dictate_vision_forces (key) && dictate_vision_help ())
    return TRUE;
  return g_settings_get_boolean (settings, key);
}

gulong
dictate_vision_watch (GCallback func, gpointer data)
{
  GSettings *settings = interface ();

  return settings ? g_signal_connect (settings, "changed::" KEY, func, data) : 0;
}

void
dictate_vision_unwatch (gulong id)
{
  GSettings *settings = interface ();

  if (settings && id)
    g_signal_handler_disconnect (settings, id);
}

/* how Vibe is reached again once Vision help is off (a11y-r6 P2): power twice where it opens Vibe (the default),
 * else the hold where Settings > Gestures gives it to Vibe, else someone sighted turns the mode back on */
DictateVisionLine
dictate_vision_way_back (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Shell", TRUE) : NULL;
  g_autoptr (GSettings) shell = NULL;
  g_autofree char *twice = NULL, *hold = NULL, *hold_app = NULL;

  if (!schema || !g_settings_schema_has_key (schema, "power-double-press-app")
      || !g_settings_schema_has_key (schema, "power-key-hold") || !g_settings_schema_has_key (schema, "power-hold-app"))
    return DICTATE_VISION_OFF_DONE;
  shell = g_settings_new_full (schema, NULL, NULL);
  twice = g_settings_get_string (shell, "power-double-press-app");
  if (!g_strcmp0 (twice, "vibeos.Agent.desktop"))
    return DICTATE_VISION_OFF_DONE;
  hold = g_settings_get_string (shell, "power-key-hold");
  hold_app = g_settings_get_string (shell, "power-hold-app");
  if (!g_strcmp0 (hold, "vibe") && !g_strcmp0 (hold_app, "vibeos.Agent.desktop"))
    return DICTATE_VISION_OFF_HOLD;
  return DICTATE_VISION_OFF_ASK;
}
