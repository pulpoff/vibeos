/* dictate-phone-info: what Vibe's tools tell the model (dictate-tools-phone.c) and Vision help's face shows
 * (vibe-face-status.c) about the phone alike, so that the two never disagree: the mobile network's generation and
 * signal bars from ModemManager's values, and the weather's place, the Weather app's last forecast and Open-Meteo's
 * address for a new one. Nothing here talks to a service: the callers ask, each in its own way (the tools on the
 * brain's thread, the face asynchronously). */
#pragma once

#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* "5G", "4G", "3G" or "2G" for ModemManager's AccessTechnologies (MMModemAccessTechnology), NULL for none of them */
const char *dictate_mobile_generation (guint32 tech);
/* a signal's bars of four as Android draws them, a quarter of `quality` (0 to 100) each: 0 to 4 */
int         dictate_signal_bars       (guint quality);

/* the place the Weather app shows (and its home screen widget): ~/.cache/vibeos-launcher/weather.json, else the city
 * chosen in it (vibeos.Weather's city); FALSE when neither is known. `name` is the place's name, to free. */
gboolean    dictate_weather_place     (double *lat, double *lon, char **name);
/* the Weather app's last forecast (~/.cache/vibeos-launcher/forecast.json), if it is for `lat`, `lon` and less than
 * half an hour old, else NULL; `saved`, when not NULL, is when it was written (g_get_real_time's µs) */
JsonNode   *dictate_weather_cached    (double lat, double lon, gint64 *saved);
/* Open-Meteo's forecast for the town round `lat`, `lon` (to a tenth of a degree, about 10 km: never the street), in
 * the place's own time zone, with `query` added ("current=temperature_2m&forecast_days=1"); from
 * DICTATE_WEATHER_SERVER instead where the tests set it */
char       *dictate_weather_url       (double lat, double lon, const char *query);

G_END_DECLS
