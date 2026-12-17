/* dictate-phone-info: see dictate-phone-info.h. */
#include "dictate-phone-info.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <time.h>

const char *
dictate_mobile_generation (guint32 tech)
{
  /* MMModemAccessTechnology: 5G NR, LTE, the UMTS family, the GSM family */
  return tech & (1u << 15) ? "5G" : tech & (1u << 14) ? "4G" : tech & 0x3e0 ? "3G" : tech & 0x1e ? "2G" : NULL;
}

int
dictate_signal_bars (guint quality)
{
  return quality >= 75 ? 4 : quality >= 50 ? 3 : quality >= 25 ? 2 : quality > 0 ? 1 : 0;
}

gboolean
dictate_weather_place (double *lat, double *lon, char **name)
{
  g_autofree char *path = g_build_filename (g_get_user_cache_dir (), "vibeos-launcher", "weather.json", NULL);
  g_autoptr (JsonParser) parser = json_parser_new ();

  if (json_parser_load_from_file (parser, path, NULL) && JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    {
      JsonObject *o = json_node_get_object (json_parser_get_root (parser));
      *lat = json_object_get_double_member_with_default (o, "lat", 0);
      *lon = json_object_get_double_member_with_default (o, "lon", 0);
      *name = g_strdup (json_object_get_string_member_with_default (o, "place", ""));
      if (*lat || *lon)
        return TRUE;
      g_clear_pointer (name, g_free);
    }
  {
    GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
    g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Weather", TRUE)
                                                : NULL;
    g_autoptr (GSettings) settings = schema ? g_settings_new_full (schema, NULL, NULL) : NULL;
    g_autofree char *city = NULL;

    if (!settings)
      return FALSE;
    g_settings_get (settings, "city", "(sdd)", &city, lat, lon);
    if (!*city)
      return FALSE;
    *name = g_steal_pointer (&city);
    return TRUE;
  }
}

JsonNode *
dictate_weather_cached (double lat, double lon, gint64 *saved)
{
  g_autofree char *path = g_build_filename (g_get_user_cache_dir (), "vibeos-launcher", "forecast.json", NULL);
  g_autoptr (JsonParser) parser = json_parser_new ();
  GStatBuf st;
  JsonObject *o;

  if (g_stat (path, &st) != 0 || time (NULL) - st.st_mtime > 30 * 60
      || !json_parser_load_from_file (parser, path, NULL) || !JSON_NODE_HOLDS_OBJECT (json_parser_get_root (parser)))
    return NULL;
  o = json_node_get_object (json_parser_get_root (parser));
  if (fabs (json_object_get_double_member_with_default (o, "latitude", 999) - lat) > 0.2
      || fabs (json_object_get_double_member_with_default (o, "longitude", 999) - lon) > 0.2)
    return NULL;
  if (saved)
    *saved = (gint64) st.st_mtime * G_USEC_PER_SEC;
  return json_node_copy (json_parser_get_root (parser));
}

char *
dictate_weather_url (double lat, double lon, const char *query)
{
  const char *server = g_getenv ("DICTATE_WEATHER_SERVER");
  char la[G_ASCII_DTOSTR_BUF_SIZE], lo[G_ASCII_DTOSTR_BUF_SIZE];

  /* the town, not the street: the position to a tenth of a degree, about 10 km */
  g_ascii_formatd (la, sizeof la, "%.1f", lat);
  g_ascii_formatd (lo, sizeof lo, "%.1f", lon);
  return g_strdup_printf ("%s/v1/forecast?latitude=%s&longitude=%s&timezone=auto&%s",
                          server && *server ? server : "https://api.open-meteo.com", la, lo, query);
}
