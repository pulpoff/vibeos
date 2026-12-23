/* The widget registry and its span rules (widgets.h). The sizes are those of the Android 17 widgets the launcher's
 * were measured against on the Galaxy Tab S5e (DeskClock's, Chrome's search; dumpsys appwidget, 2026-11-26), and for
 * the ones stock Android has none of (the weather, the month), sizes in the same steps. */
#include <glib/gi18n.h>
#include <math.h>
#include <string.h>

#include "widgets.h"

static const WidgetStyle CLOCK_STYLES[] = {
  /* TRANSLATORS: the digital clock widget's looks, in "Choose your style": the home screen's own clock row (VibeOS is
   * the system's name), the time alone, the time on a pill-shaped background */
  { WIDGET_STYLE_VIBEOS, N_("VibeOS") },
  { WIDGET_STYLE_PLAIN, N_("Plain") },
  { WIDGET_STYLE_PILL, N_("On a pill") },
  { NULL, NULL },
};

/* The kinds, in dp: DeskClock's Digital 130 × 80, resized down to 202 × 24, added at 3 × 1, and Analog 170 × 170, down
 * to 55 × 55, added at 2 × 2 (the picker's sizes on the Tab S5e), the Business clock as Analog; the weather's: the
 * sky and the temperature, a cell at least; Today, a card; the Forecast, a card with the hours and, tall enough, the
 * days; the month (Etar's 110 dp least would leave the days unreadable); Chrome's search, 260 × 48, across only.
 *
 * (A comment just before a name would go to the translators: theirs are the TRANSLATORS ones.) */
static const WidgetInfo INFOS[] = {
  /* TRANSLATORS: the widgets' names in the widget picker, under the app's name (Clock, Weather, Calendar, Browser) */
  { WIDGET_CLOCK_DIGITAL, "vibeos.Clock.desktop", N_("Digital clock"), 130, 80, 202, 24, 3, 1, WIDGET_RESIZE_BOTH,
    CLOCK_STYLES },
  { WIDGET_CLOCK_ANALOG, "vibeos.Clock.desktop", N_("Analog clock"), 170, 170, 55, 55, 2, 2, WIDGET_RESIZE_BOTH,
    NULL },
  /* TRANSLATORS: a clock widget's name: the Business look's analog clock (Settings > Home screen > Themes > UI:
   * Business), a leather dial in rose gold; "Business" as the look is called there */
  { WIDGET_CLOCK_BUSINESS, "vibeos.Clock.desktop", N_("Business clock"), 170, 170, 55, 55, 2, 2,
    WIDGET_RESIZE_BOTH, NULL, "business" },
  /* TRANSLATORS: a clock widget's name: the Space look's analog clock (Settings > Home screen > Themes > UI: Space),
   * an aviation dial in a steel bezel; "Space" as the look is called there */
  { WIDGET_CLOCK_SPACE, "vibeos.Clock.desktop", N_("Space clock"), 170, 170, 55, 55, 2, 2,
    WIDGET_RESIZE_BOTH, NULL, "space" },
  { WIDGET_WEATHER, "vibeos.Weather.desktop", N_("Weather"), 110, 40, 40, 40, 0, 0, WIDGET_RESIZE_BOTH, NULL },
  /* TRANSLATORS: a weather widget's name: today's weather on a card */
  { WIDGET_WEATHER_TODAY, "vibeos.Weather.desktop", N_("Today"), 130, 130, 110, 110, 0, 0, WIDGET_RESIZE_BOTH,
    NULL },
  /* TRANSLATORS: a weather widget's name: the next hours' and days' weather */
  { WIDGET_WEATHER_FORECAST, "vibeos.Weather.desktop", N_("Forecast"), 280, 200, 250, 180, 0, 0, WIDGET_RESIZE_BOTH,
    NULL },
  /* TRANSLATORS: a calendar widget's name: the month's days */
  { WIDGET_CALENDAR_MONTH, "vibeos.Calendar.desktop", N_("Month"), 200, 200, 150, 150, 0, 0, WIDGET_RESIZE_BOTH,
    NULL },
  /* TRANSLATORS: the browser's widget's name, and the word on it: a search box */
  { WIDGET_BROWSER_SEARCH, "vibeos.Browser.desktop", N_("Search"), 260, 48, 260, 48, 0, 0, WIDGET_RESIZE_HORIZONTAL,
    NULL },
};

const WidgetInfo *
widget_info (const char *kind)
{
  for (guint i = 0; kind && i < G_N_ELEMENTS (INFOS); i++)
    if (!strcmp (INFOS[i].kind, kind))
      return &INFOS[i];
  return NULL;
}

guint
widget_n_infos (void)
{
  return G_N_ELEMENTS (INFOS);
}

const WidgetInfo *
widget_info_nth (guint i)
{
  return i < G_N_ELEMENTS (INFOS) ? &INFOS[i] : NULL;
}

guint
widget_n_styles (const WidgetInfo *info)
{
  guint n = 0;
  while (info && info->styles && info->styles[n].id)
    n++;
  return n;
}

const char *
widget_style (const WidgetInfo *info, const char *style)
{
  guint n = widget_n_styles (info);
  for (guint i = 0; style && i < n; i++)
    if (!strcmp (info->styles[i].id, style))
      return info->styles[i].id;
  return n ? info->styles[0].id : NULL;
}

int
widget_span (float dp, float cell_dp)
{
  if (cell_dp <= 0)
    return 1;
  /* (a hair's tolerance: 2 × 68.8 asked of 68.8 dp cells is two of them, not three) */
  return MAX (1, (int) ceilf (dp / cell_dp - 1e-3f));
}

void
widget_spans (const WidgetInfo *info, int cols, int rows, float cell_w, float cell_h, int span[2], int least[2],
              int most[2])
{
  cols = MAX (1, cols);
  rows = MAX (1, rows);
  least[0] = MIN (widget_span (info->min_resize_w, cell_w), cols);
  least[1] = MIN (widget_span (info->min_resize_h, cell_h), rows);
  most[0] = cols;
  most[1] = rows;
  span[0] = info->target_w > 0 ? info->target_w : widget_span (info->min_w, cell_w);
  span[1] = info->target_h > 0 ? info->target_h : widget_span (info->min_h, cell_h);
  span[0] = CLAMP (span[0], least[0], most[0]);
  span[1] = CLAMP (span[1], least[1], most[1]);
  /* an axis it does not resize on: the span it is added at, and no other */
  if (!(info->resize & WIDGET_RESIZE_HORIZONTAL))
    least[0] = most[0] = span[0];
  if (!(info->resize & WIDGET_RESIZE_VERTICAL))
    least[1] = most[1] = span[1];
}

void
widget_clamp_span (const WidgetInfo *info, int cols, int rows, float cell_w, float cell_h, int now_w, int now_h,
                   int *w, int *h)
{
  int span[2], least[2], most[2];
  widget_spans (info, cols, rows, cell_w, cell_h, span, least, most);
  /* the axes it does not resize on keep what they have (within the grid) */
  if (!(info->resize & WIDGET_RESIZE_HORIZONTAL))
    least[0] = most[0] = CLAMP (now_w, 1, MAX (1, cols));
  if (!(info->resize & WIDGET_RESIZE_VERTICAL))
    least[1] = most[1] = CLAMP (now_h, 1, MAX (1, rows));
  *w = CLAMP (*w, least[0], most[0]);
  *h = CLAMP (*h, least[1], most[1]);
}

int
widget_resize_step (float d, float cell)
{
  if (cell <= 0)
    return 0;
  float cells = d / cell;
  /* past the threshold of the next cell, it is taken; back past the threshold of the last one, it is given back */
  if (cells >= 0)
    return (int) floorf (cells + 1 - WIDGET_RESIZE_THRESHOLD);
  return -(int) floorf (-cells + 1 - WIDGET_RESIZE_THRESHOLD);
}
