/* ObdGauge: one sensor drawn on the dashboard, in one of its views: a number, a line, a chart, a round gauge with a
 * needle or an arc, a bar across or up, or a label. It reads the session's latest value when told to (each round of
 * reads), in the user's units, and draws in the theme's colours. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  OBD_VIEW_DIGITAL,
  OBD_VIEW_INLINE,
  OBD_VIEW_CHART,
  OBD_VIEW_NEEDLE,
  OBD_VIEW_HBAR,
  OBD_VIEW_VBAR,
  OBD_VIEW_LABEL,
  OBD_VIEW_ARC,
  OBD_N_VIEWS,
} ObdView;

const char *obd_view_name      (ObdView view);     /* "Needle gauge", translated */
const char *obd_view_key       (ObdView view);     /* "needle", for the files */
ObdView     obd_view_from_key  (const char *key);
const char *obd_view_icon      (ObdView view);

#define OBD_TYPE_GAUGE (obd_gauge_get_type ())
G_DECLARE_FINAL_TYPE (ObdGauge, obd_gauge, OBD, GAUGE, GtkWidget)

GtkWidget  *obd_gauge_new      (guint32 id, ObdView view);
guint32     obd_gauge_get_id   (ObdGauge *self);
void        obd_gauge_set_id   (ObdGauge *self, guint32 id);
ObdView     obd_gauge_get_view (ObdGauge *self);
void        obd_gauge_set_view (ObdGauge *self, ObdView view);
/* reads the latest value and redraws */
void        obd_gauge_update   (ObdGauge *self);
/* how many seconds a chart shows (60 by default) */
void        obd_gauge_set_span (ObdGauge *self, double seconds);
/* draws the background card (TRUE by default) */
void        obd_gauge_set_card (ObdGauge *self, gboolean card);

G_END_DECLS
