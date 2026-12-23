/* The widget registry and its span rules (widgets.c) */
#include <math.h>
#include <string.h>

#include "widgets.h"

/* a phone's cells (the Galaxy S10e's 5 × 5 grid) and a tablet's (the Tab S5e's, landscape), dp */
#define PHONE_W 68.8f
#define PHONE_H 116.5f
#define TAB_W   184.0f
#define TAB_H   120.0f

static void
test_registry (void)
{
  g_assert_cmpuint (widget_n_infos (), >=, 7);
  for (guint i = 0; i < widget_n_infos (); i++) {
    const WidgetInfo *info = widget_info_nth (i);
    g_assert_nonnull (info);
    g_assert_true (widget_info (info->kind) == info);
    g_assert_true (g_str_has_suffix (info->app, ".desktop"));
    g_assert_nonnull (info->name);
    for (guint j = i + 1; j < widget_n_infos (); j++)
      g_assert_cmpstr (info->kind, !=, widget_info_nth (j)->kind);
  }
  g_assert_null (widget_info_nth (widget_n_infos ()));
  g_assert_null (widget_info ("nothing"));
  g_assert_null (widget_info (NULL));
  /* the ones the owner asked for: the clock's, the weather's (a few), the calendar's, the browser's */
  g_assert_cmpstr (widget_info (WIDGET_CLOCK_DIGITAL)->app, ==, "vibeos.Clock.desktop");
  g_assert_cmpstr (widget_info (WIDGET_CLOCK_ANALOG)->app, ==, "vibeos.Clock.desktop");
  g_assert_cmpstr (widget_info (WIDGET_WEATHER)->app, ==, "vibeos.Weather.desktop");
  g_assert_cmpstr (widget_info (WIDGET_WEATHER_TODAY)->app, ==, "vibeos.Weather.desktop");
  g_assert_cmpstr (widget_info (WIDGET_WEATHER_FORECAST)->app, ==, "vibeos.Weather.desktop");
  g_assert_cmpstr (widget_info (WIDGET_CALENDAR_MONTH)->app, ==, "vibeos.Calendar.desktop");
  g_assert_cmpstr (widget_info (WIDGET_BROWSER_SEARCH)->app, ==, "vibeos.Browser.desktop");
  /* the Business and the Space clocks: the Clock's, each offered only in its own look, the only kinds that are,
   * sized as Analog */
  const WidgetInfo *business = widget_info (WIDGET_CLOCK_BUSINESS), *space = widget_info (WIDGET_CLOCK_SPACE);
  const WidgetInfo *analog = widget_info (WIDGET_CLOCK_ANALOG);
  g_assert_cmpstr (business->look, ==, "business");
  g_assert_cmpstr (space->look, ==, "space");
  for (guint i = 0; i < widget_n_infos (); i++) {
    const WidgetInfo *w = widget_info_nth (i);
    g_assert_true ((w->look != NULL) == (w == business || w == space));
  }
  for (const WidgetInfo *const *k = (const WidgetInfo *const[]) { business, space, NULL }; *k; k++) {
    g_assert_cmpstr ((*k)->app, ==, "vibeos.Clock.desktop");
    g_assert_cmpfloat ((*k)->min_w, ==, analog->min_w);
    g_assert_cmpfloat ((*k)->min_resize_w, ==, analog->min_resize_w);
    g_assert_cmpint ((*k)->target_w, ==, analog->target_w);
    g_assert_cmpint ((*k)->resize, ==, analog->resize);
  }
}

static void
test_styles (void)
{
  const WidgetInfo *digital = widget_info (WIDGET_CLOCK_DIGITAL), *analog = widget_info (WIDGET_CLOCK_ANALOG);
  g_assert_cmpuint (widget_n_styles (digital), ==, 3);
  /* the first is the clock row's look, which a layout from before widgets gets */
  g_assert_cmpstr (digital->styles[0].id, ==, WIDGET_STYLE_VIBEOS);
  g_assert_cmpstr (widget_style (digital, WIDGET_STYLE_PILL), ==, WIDGET_STYLE_PILL);
  g_assert_cmpstr (widget_style (digital, WIDGET_STYLE_PLAIN), ==, WIDGET_STYLE_PLAIN);
  g_assert_cmpstr (widget_style (digital, "nothing"), ==, WIDGET_STYLE_VIBEOS);
  g_assert_cmpstr (widget_style (digital, NULL), ==, WIDGET_STYLE_VIBEOS);
  g_assert_cmpuint (widget_n_styles (analog), ==, 0);
  g_assert_null (widget_style (analog, WIDGET_STYLE_PILL));
  g_assert_cmpuint (widget_n_styles (NULL), ==, 0);
}

static void
test_span (void)
{
  g_assert_cmpint (widget_span (130, PHONE_W), ==, 2);
  g_assert_cmpint (widget_span (2 * PHONE_W, PHONE_W), ==, 2);    /* exactly two cells is two, not three */
  g_assert_cmpint (widget_span (2 * PHONE_W + 1, PHONE_W), ==, 3);
  g_assert_cmpint (widget_span (1, PHONE_W), ==, 1);
  g_assert_cmpint (widget_span (0, PHONE_W), ==, 1);
  g_assert_cmpint (widget_span (100, 0), ==, 1);
  g_assert_cmpint (widget_span (260, TAB_W), ==, 2);
}

static void
check_spans (const char *kind, int cols, int rows, float cw, float ch, int sw, int sh, int lw, int lh, int mw, int mh)
{
  int span[2], least[2], most[2];
  widget_spans (widget_info (kind), cols, rows, cw, ch, span, least, most);
  if (span[0] != sw || span[1] != sh || least[0] != lw || least[1] != lh || most[0] != mw || most[1] != mh)
    g_error ("%s on %d × %d: %d × %d (%d × %d … %d × %d), not %d × %d (%d × %d … %d × %d)", kind, cols, rows, span[0],
             span[1], least[0], least[1], most[0], most[1], sw, sh, lw, lh, mw, mh);
  /* always within the grid, the least no more than the span, the span no more than the most */
  g_assert_cmpint (least[0], <=, span[0]);
  g_assert_cmpint (least[1], <=, span[1]);
  g_assert_cmpint (span[0], <=, most[0]);
  g_assert_cmpint (span[1], <=, most[1]);
  g_assert_cmpint (most[0], <=, cols);
  g_assert_cmpint (most[1], <=, rows);
}

static void
test_spans (void)
{
  /* a phone's 5 × 5 */
  check_spans (WIDGET_CLOCK_DIGITAL, 5, 5, PHONE_W, PHONE_H, 3, 1, 3, 1, 5, 5);
  check_spans (WIDGET_CLOCK_ANALOG, 5, 5, PHONE_W, PHONE_H, 2, 2, 1, 1, 5, 5);
  check_spans (WIDGET_WEATHER, 5, 5, PHONE_W, PHONE_H, 2, 1, 1, 1, 5, 5);
  check_spans (WIDGET_WEATHER_TODAY, 5, 5, PHONE_W, PHONE_H, 2, 2, 2, 1, 5, 5);
  check_spans (WIDGET_WEATHER_FORECAST, 5, 5, PHONE_W, PHONE_H, 5, 2, 4, 2, 5, 5);
  check_spans (WIDGET_CALENDAR_MONTH, 5, 5, PHONE_W, PHONE_H, 3, 2, 3, 2, 5, 5);
  /* the search resizes only across: its one row is its least and its most */
  check_spans (WIDGET_BROWSER_SEARCH, 5, 5, PHONE_W, PHONE_H, 4, 1, 4, 1, 5, 1);
  /* a 3 × 3 phone grid: nothing larger than the grid */
  check_spans (WIDGET_WEATHER_FORECAST, 3, 3, 114.7f, 194, 3, 2, 3, 1, 3, 3);
  check_spans (WIDGET_BROWSER_SEARCH, 3, 3, 114.7f, 194, 3, 1, 3, 1, 3, 1);
  /* a tablet's 6 × 5, landscape */
  check_spans (WIDGET_CLOCK_DIGITAL, 6, 5, TAB_W, TAB_H, 3, 1, 2, 1, 6, 5);
  check_spans (WIDGET_CLOCK_ANALOG, 6, 5, TAB_W, TAB_H, 2, 2, 1, 1, 6, 5);
  check_spans (WIDGET_WEATHER_FORECAST, 6, 5, TAB_W, TAB_H, 2, 2, 2, 2, 6, 5);
  check_spans (WIDGET_BROWSER_SEARCH, 6, 5, TAB_W, TAB_H, 2, 1, 2, 1, 6, 1);
}

static void
test_clamp (void)
{
  const WidgetInfo *search = widget_info (WIDGET_BROWSER_SEARCH), *digital = widget_info (WIDGET_CLOCK_DIGITAL);
  int w = 9, h = 3;
  /* across: no more than the grid; down: the span it has */
  widget_clamp_span (search, 5, 5, PHONE_W, PHONE_H, 4, 1, &w, &h);
  g_assert_cmpint (w, ==, 5);
  g_assert_cmpint (h, ==, 1);
  w = 1;
  h = 1;
  widget_clamp_span (search, 5, 5, PHONE_W, PHONE_H, 4, 1, &w, &h);
  g_assert_cmpint (w, ==, 4);
  /* the digital clock: no narrower than its 202 dp */
  w = 1;
  h = 4;
  widget_clamp_span (digital, 5, 5, PHONE_W, PHONE_H, 5, 1, &w, &h);
  g_assert_cmpint (w, ==, 3);
  g_assert_cmpint (h, ==, 4);
  /* a layout from before widgets: the clock row, as wide as the grid */
  w = 5;
  h = 1;
  widget_clamp_span (digital, 5, 5, PHONE_W, PHONE_H, 5, 1, &w, &h);
  g_assert_cmpint (w, ==, 5);
  g_assert_cmpint (h, ==, 1);
}

static void
test_resize_step (void)
{
  /* a cell is taken once the edge is 0.66 of it past, and given back the same way */
  g_assert_cmpint (widget_resize_step (0, 100), ==, 0);
  g_assert_cmpint (widget_resize_step (65, 100), ==, 0);
  g_assert_cmpint (widget_resize_step (67, 100), ==, 1);
  g_assert_cmpint (widget_resize_step (165, 100), ==, 1);
  g_assert_cmpint (widget_resize_step (167, 100), ==, 2);
  g_assert_cmpint (widget_resize_step (-65, 100), ==, 0);
  g_assert_cmpint (widget_resize_step (-67, 100), ==, -1);
  g_assert_cmpint (widget_resize_step (-167, 100), ==, -2);
  g_assert_cmpint (widget_resize_step (50, 0), ==, 0);
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/widgets/registry", test_registry);
  g_test_add_func ("/widgets/styles", test_styles);
  g_test_add_func ("/widgets/span", test_span);
  g_test_add_func ("/widgets/spans", test_spans);
  g_test_add_func ("/widgets/clamp", test_clamp);
  g_test_add_func ("/widgets/resize-step", test_resize_step);
  return g_test_run ();
}
