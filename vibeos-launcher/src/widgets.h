/* The home screen's widgets: the kinds there are (the registry), the cells each takes and the spans it may be resized
 * to. Each kind belongs to an app: the picker groups it under that app, shows it only while the app is installed, and
 * a tap on it opens the app. The launcher draws them itself (widget-draw.c): a clock is ticked here, the weather comes
 * from the Weather app's own files, so none of them wakes an app.
 *
 * Sizes follow Android's AppWidgetProviderInfo: a size asked for (minWidth/minHeight, dp) gives the span it is added
 * at, unless the kind names its own (targetCellWidth/Height); a least size (minResizeWidth/Height) gives the least
 * span; an axis it does not resize on keeps the span it was added at. */
#pragma once

#include <glib.h>
#include <stdbool.h>

typedef enum {
  WIDGET_RESIZE_NONE = 0,
  WIDGET_RESIZE_HORIZONTAL = 1 << 0,
  WIDGET_RESIZE_VERTICAL = 1 << 1,
  WIDGET_RESIZE_BOTH = WIDGET_RESIZE_HORIZONTAL | WIDGET_RESIZE_VERTICAL,
} WidgetResize;

typedef struct {
  const char *id;                  /* kept in the layout */
  const char *name;                /* N_ () */
} WidgetStyle;

typedef struct {
  const char        *kind;
  const char        *app;          /* desktop id */
  const char        *name;         /* N_ () */
  float              min_w, min_h;              /* dp: the size it asks for */
  float              min_resize_w, min_resize_h;  /* dp: the least it may be resized to */
  int                target_w, target_h;        /* cells it is added at when the grid has them, 0: from min_w/min_h */
  WidgetResize       resize;
  const WidgetStyle *styles;       /* ends with { NULL }; NULL: no style to choose */
  const char        *look;         /* "business", "space": offered only in that look (wdraw_look_name ()), kept after;
                                     * NULL: in every look */
} WidgetInfo;

#define WIDGET_CLOCK_DIGITAL   "clock-digital"
#define WIDGET_CLOCK_ANALOG    "clock-analog"
#define WIDGET_CLOCK_BUSINESS  "clock-business"
#define WIDGET_CLOCK_SPACE     "clock-space"
#define WIDGET_WEATHER         "weather"
#define WIDGET_WEATHER_TODAY   "weather-today"
#define WIDGET_WEATHER_FORECAST "weather-forecast"
#define WIDGET_CALENDAR_MONTH  "calendar-month"
#define WIDGET_BROWSER_SEARCH  "browser-search"

/* the digital clock's styles: today's home clock (the clock row before widgets), Android's plain and on a pill */
#define WIDGET_STYLE_VIBEOS    "vibeos"
#define WIDGET_STYLE_PLAIN     "plain"
#define WIDGET_STYLE_PILL      "pill"

const WidgetInfo *widget_info        (const char *kind);         /* NULL: no such kind */
guint             widget_n_infos     (void);
const WidgetInfo *widget_info_nth    (guint i);
guint             widget_n_styles    (const WidgetInfo *info);
/* style when the kind has it, else the kind's first (NULL for a kind without styles) */
const char       *widget_style       (const WidgetInfo *info, const char *style);

/* the cells a length of dp takes on cells cell_dp long (Launcher3's getSpan, with no padding between cells) */
int               widget_span        (float dp, float cell_dp);
/* on a cols × rows grid of cells cell_w × cell_h dp: the span it is added at, the least and the most it may have
 * (each { w, h }) */
void              widget_spans       (const WidgetInfo *info, int cols, int rows, float cell_w, float cell_h,
                                      int span[2], int least[2], int most[2]);
/* a span asked for (a resize, another grid), now span: the nearest one it may have; an axis it does not resize on
 * keeps the span it has */
void              widget_clamp_span  (const WidgetInfo *info, int cols, int rows, float cell_w, float cell_h,
                                      int now_w, int now_h, int *w, int *h);
/* the step a resize takes: the edge dragged d px past the span's (cells cell px long) takes or gives back a cell once
 * it is RESIZE_THRESHOLD of one past (AppWidgetResizeFrame): the cells to add (negative: to take away) */
#define WIDGET_RESIZE_THRESHOLD 0.66f
int               widget_resize_step (float d, float cell);
