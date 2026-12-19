/* The live data: the sensors chosen, as a list of numbers or as charts; all the sensors the car has, with a search;
 * one sensor's page (its chart and its minimum, maximum and average); and the pickers that choose them */
#include "obd-gauge.h"
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>

#define REFRESH_US 250000      /* the rows' values: four times a second at most */

/* the rows of a list of sensors, their values kept fresh */
typedef struct {
  GtkWidget *page, *list;
  GPtrArray *rows;            /* VibeosListRow, "obd-id" set */
  gint64     shown;
} Rows;

static void
rows_refresh (Rows *r, gboolean now)
{
  gint64 t = g_get_monotonic_time ();

  if (!now && t - r->shown < REFRESH_US)
    return;
  r->shown = t;
  for (guint i = 0; i < r->rows->len; i++) {
    GtkWidget *row = r->rows->pdata[i];
    const char *unit;
    g_autofree char *v = NULL, *text = NULL;
    if (!gtk_widget_get_visible (row))
      continue;
    v = obd_format_now (GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "obd-id")), &unit);
    text = unit && *unit ? g_strdup_printf ("%s %s", v, unit) : g_strdup (v);
    /* unchanged: no new label (the row makes one each time) */
    if (!g_strcmp0 (text, g_object_get_data (G_OBJECT (row), "obd-shown")))
      continue;
    g_object_set_data_full (G_OBJECT (row), "obd-shown", g_strdup (text), g_free);
    /* a list (the monitors, the fuel systems) under the name: the value's place holds one line */
    if (strchr (text, '\n')) {
      vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), NULL);
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), text);
    } else {
      vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), text);
    }
  }
}

static void
rows_free (Rows *r)
{
  g_ptr_array_unref (r->rows);
  g_free (r);
}

static void
on_rows_values (ObdSession *session, GtkWidget *page)
{
  rows_refresh (g_object_get_data (G_OBJECT (page), "obd-rows"), FALSE);
}

static GtkWidget *
sensor_row (Rows *r, const ObdSensor *s, GCallback clicked, gpointer data)
{
  GtkWidget *row = vibeos_list_row_new (obd_sensor_name (s), NULL);

  g_object_set_data (G_OBJECT (row), "obd-id", GUINT_TO_POINTER (s->id));
  g_signal_connect (row, "clicked", clicked, data);
  g_ptr_array_add (r->rows, row);
  return row;
}

static Rows *
rows_new (GtkWidget *page)
{
  Rows *r = g_new0 (Rows, 1);

  r->page = page;
  r->rows = g_ptr_array_new ();
  g_object_set_data_full (G_OBJECT (page), "obd-rows", r, (GDestroyNotify) rows_free);
  g_signal_connect_object (obd->session, "values-changed", G_CALLBACK (on_rows_values), page, 0);
  return r;
}

/* ---- a search over a list ---- */

static void
on_search (GtkSearchEntry *entry, Rows *r)
{
  g_autofree char *needle = g_utf8_casefold (gtk_editable_get_text (GTK_EDITABLE (entry)), -1);

  for (guint i = 0; i < r->rows->len; i++) {
    GtkWidget *row = r->rows->pdata[i];
    const ObdSensor *s = obd_sensor_find (GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "obd-id")));
    g_autofree char *name = g_utf8_casefold (obd_sensor_name (s), -1);
    g_autofree char *shrt = g_utf8_casefold (obd_sensor_short_name (s), -1);
    gtk_widget_set_visible (row, !*needle || strstr (name, needle) || strstr (shrt, needle));
  }
  rows_refresh (r, TRUE);
}

/* the field with the room at its sides, as a phone's: put in a vibeos_search_clamp_new, which on a wide window keeps
 * it to 360 dp in the middle (vibeos-search.h) */
static GtkWidget *
search_new (Rows *r)
{
  GtkWidget *entry = gtk_search_entry_new ();

  gtk_search_entry_set_placeholder_text (GTK_SEARCH_ENTRY (entry), _("Search sensors"));
  gtk_widget_add_css_class (entry, "vibeos-search-field");
  gtk_widget_add_css_class (entry, "obd-search");
  g_signal_connect (entry, "search-changed", G_CALLBACK (on_search), r);
  return entry;
}

/* ---- one sensor ---- */

typedef struct {
  guint32    id;
  GtkWidget *chart, *now, *min, *max, *avg;
  double     span;
} One;

static void
one_refresh (One *o)
{
  const ObdSensor *s = obd_sensor_find (o->id);
  const float *ts, *vs;
  int start, size, n = obd_session_history (obd->session, o->id, &ts, &vs, &start, &size);
  double lo = INFINITY, hi = -INFINITY, sum = 0, now = obd_session_now (obd->session);
  int count = 0;
  const char *unit;
  g_autofree char *v = obd_format_now (o->id, &unit), *text = NULL;

  obd_gauge_update (OBD_GAUGE (o->chart));
  gtk_widget_queue_draw (o->chart);
  text = g_strdup_printf ("%s %s", v, unit ? unit : "");
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (o->now), text);
  for (int i = 0; i < n; i++) {
    int k = (start + i) % size;
    if (now - ts[k] > o->span)
      continue;
    lo = MIN (lo, vs[k]);
    hi = MAX (hi, vs[k]);
    sum += vs[k];
    count++;
  }
  {
    g_autofree char *a = obd_format (s, count ? lo : NAN, &unit);
    g_autofree char *b = obd_format (s, count ? hi : NAN, NULL);
    g_autofree char *c = obd_format (s, count ? sum / count : NAN, NULL);
    g_autofree char *ta = g_strdup_printf ("%s %s", a, unit ? unit : "");
    g_autofree char *tb = g_strdup_printf ("%s %s", b, unit ? unit : "");
    g_autofree char *tc = g_strdup_printf ("%s %s", c, unit ? unit : "");
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (o->min), ta);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (o->max), tb);
    vibeos_list_row_set_value (VIBEOS_LIST_ROW (o->avg), tc);
  }
}

static void
on_one_values (ObdSession *session, GtkWidget *page)
{
  One *o = g_object_get_data (G_OBJECT (page), "obd-one");
  static gint64 last;
  gint64 t = g_get_monotonic_time ();

  if (t - last < REFRESH_US / 2)
    return;
  last = t;
  one_refresh (o);
}

static void
set_span (GtkWidget *page, double span)
{
  One *o = g_object_get_data (G_OBJECT (page), "obd-one");
  o->span = span;
  obd_gauge_set_span (OBD_GAUGE (o->chart), span);
  one_refresh (o);
}

static void span_30 (gpointer page) { set_span (page, 30); }
static void span_60 (gpointer page) { set_span (page, 60); }
static void span_300 (gpointer page) { set_span (page, 240); }

static void
one_menu (VibeosMenu *menu, gpointer page)
{
  vibeos_menu_append (menu, _("Last 30 seconds"), span_30, page);
  vibeos_menu_append (menu, _("Last minute"), span_60, page);
  vibeos_menu_append (menu, _("Last 4 minutes"), span_300, page);
}

GtkWidget *
obd_sensor_page_new (guint32 id)
{
  One *o = g_new0 (One, 1);
  const ObdSensor *s = obd_sensor_find (id);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *list = vibeos_card_list_new (), *page, *about;
  VibeosTopBar *bar;
  ObdUnits *u = obd_units_get ();
  g_autofree char *range = NULL, *where = NULL;

  o->id = id;
  o->span = 60;
  o->chart = obd_gauge_new (id, OBD_VIEW_CHART);
  gtk_widget_set_size_request (o->chart, -1, 240);
  gtk_widget_add_css_class (o->chart, "obd-big-chart");
  gtk_box_append (GTK_BOX (box), o->chart);
  o->now = vibeos_list_row_new (_("Now"), NULL);
  o->min = vibeos_list_row_new (_("Minimum"), NULL);
  o->max = vibeos_list_row_new (_("Maximum"), NULL);
  o->avg = vibeos_list_row_new (_("Average"), NULL);
  for (GtkWidget **r = (GtkWidget *[]) { o->now, o->min, o->max, o->avg, NULL }; *r; r++) {
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (*r), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (list), *r);
  }
  vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), NULL);
  if (s && s->quantity != OBD_Q_TEXT) {
    g_autofree char *a = obd_units_format (u, s->quantity, s->min, 0);
    g_autofree char *b = obd_units_format (u, s->quantity, s->max, 0);
    range = g_strdup_printf ("%s – %s %s", a, b, obd_units_symbol (u, s->quantity));
  }
  if (s && OBD_SENSOR_MODE (id) == 1)
    /* TRANSLATORS: where a sensor's value comes from: "Service 01, PID 0C" */
    where = g_strdup_printf (_("Service 01, PID %02X"), OBD_SENSOR_PID (id));
  else
    where = g_strdup (_("Worked out by the app"));
  about = vibeos_list_row_new (where, range);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (about), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), about);
  gtk_box_append (GTK_BOX (box), list);

  page = obd_page_new (s ? obd_sensor_name (s) : "", vibeos_clamp_new (box, 900), TRUE, &bar);
  obd_add_menu (bar, one_menu, page);
  g_object_set_data_full (G_OBJECT (page), "obd-one", o, g_free);
  obd_page_watch (page, id);
  g_signal_connect_object (obd->session, "values-changed", G_CALLBACK (on_one_values), page, 0);
  one_refresh (o);
  return page;
}

static void
on_open_sensor (GtkWidget *row, gpointer data)
{
  vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (obd->stack),
                               obd_sensor_page_new (GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "obd-id"))),
                               row);
}

/* ---- the sensors chosen ---- */

static char *
live_key (void)
{
  return g_strconcat (obd_store_car ()->id, ":live", NULL);
}

static GArray *
live_ids (void)
{
  g_autofree char *key = live_key ();
  JsonNode *node = obd_store_dashboard (key);
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (guint32));
  static const guint32 usual[] = {
    OBD_SENSOR_ID (1, 0x0c, 0), OBD_SENSOR_ID (1, 0x0d, 0), OBD_SENSOR_ID (1, 0x05, 0), OBD_SENSOR_ID (1, 0x04, 0),
    OBD_SENSOR_ID (1, 0x11, 0), OBD_SENSOR_ID (1, 0x10, 0), OBD_SENSOR_ID (1, 0x0f, 0), OBD_SENSOR_ID (1, 0x06, 0),
    OBD_SENSOR_ID (1, 0x07, 0), OBD_APP_ID (OBD_APP_VOLTAGE),
  };

  if (node && JSON_NODE_HOLDS_ARRAY (node)) {
    JsonArray *a = json_node_get_array (node);
    for (guint i = 0; i < json_array_get_length (a); i++) {
      guint32 id = json_array_get_int_element (a, i);
      if (obd_sensor_find (id))
        g_array_append_val (ids, id);
    }
  } else {
    g_array_append_vals (ids, usual, G_N_ELEMENTS (usual));
  }
  return ids;
}

static void
live_set (GArray *ids)
{
  g_autofree char *key = live_key ();
  JsonArray *a = json_array_new ();
  JsonNode *node = json_node_new (JSON_NODE_ARRAY);

  for (guint i = 0; i < ids->len; i++)
    json_array_add_int_element (a, g_array_index (ids, guint32, i));
  json_node_take_array (node, a);
  obd_store_set_dashboard (key, node);
  obd_store_save ();
}

typedef struct {
  GtkWidget *page, *stack, *list, *charts, *mode;
  Rows      *rows;
  gboolean   all, graphs;
} Live;

static void live_fill (Live *l);

/* the picker of the chosen ones: a check mark on each */

static void
on_choose_row (GtkWidget *row, gpointer data)
{
  Live *l = data;
  GtkWidget *mark = g_object_get_data (G_OBJECT (row), "obd-mark");
  guint32 id = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "obd-id"));
  g_autoptr (GArray) ids = live_ids ();
  gboolean had = FALSE;

  for (guint i = 0; i < ids->len; i++)
    if (g_array_index (ids, guint32, i) == id) {
      g_array_remove_index (ids, i);
      had = TRUE;
      break;
    }
  if (!had)
    g_array_append_val (ids, id);
  gtk_widget_set_visible (mark, !had);
  live_set (ids);
  live_fill (l);
}

static GtkWidget *
choose_new (Live *l)
{
  GtkWidget *content, *page = vibeos_settings_page_new (_("Choose sensors"), &content), *group;
  g_autoptr (GPtrArray) sensors = obd_session_sensors (obd->session);
  g_autoptr (GArray) ids = live_ids ();

  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  group = vibeos_settings_group (content, NULL);
  for (guint i = 0; i < sensors->len; i++) {
    const ObdSensor *s = sensors->pdata[i];
    gboolean on = FALSE;
    GtkWidget *row = vibeos_list_row_new (obd_sensor_name (s), NULL), *mark;
    for (guint k = 0; k < ids->len; k++)
      on |= g_array_index (ids, guint32, k) == s->id;
    mark = vibeos_settings_mark_new (on);
    vibeos_settings_row_set_mark (row, mark);
    g_object_set_data (G_OBJECT (row), "obd-mark", mark);
    g_object_set_data (G_OBJECT (row), "obd-id", GUINT_TO_POINTER (s->id));
    g_signal_connect (row, "clicked", G_CALLBACK (on_choose_row), l);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  }
  return page;
}

static void
live_fill (Live *l)
{
  g_autoptr (GPtrArray) sensors = obd_session_sensors (obd->session);
  g_autoptr (GArray) ids = l->all ? NULL : live_ids ();
  GtkWidget *c;

  obd_page_unwatch_all (l->page);
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (l->list));
  g_ptr_array_set_size (l->rows->rows, 0);
  while ((c = gtk_widget_get_first_child (l->charts)))
    gtk_box_remove (GTK_BOX (l->charts), c);

  for (guint i = 0; i < (l->all ? sensors->len : ids->len); i++) {
    const ObdSensor *s = l->all ? sensors->pdata[i] : obd_sensor_find (g_array_index (ids, guint32, i));
    gboolean there = l->all;
    for (guint k = 0; !there && k < sensors->len; k++)
      there = sensors->pdata[k] == s;
    if (!there)
      continue;
    vibeos_card_list_append (VIBEOS_CARD_LIST (l->list), sensor_row (l->rows, s, G_CALLBACK (on_open_sensor), NULL));
    if (!l->all) {
      GtkWidget *chart = obd_gauge_new (s->id, s->quantity == OBD_Q_TEXT ? OBD_VIEW_INLINE : OBD_VIEW_CHART);
      gtk_widget_set_size_request (chart, -1, s->quantity == OBD_Q_TEXT ? 56 : 150);
      gtk_box_append (GTK_BOX (l->charts), chart);
    }
    obd_page_watch (l->page, s->id);
  }
  if (!l->rows->rows->len) {
    GtkWidget *row = vibeos_list_row_new (_("No sensors"), l->all ? _("The car reports none of the standard ones")
                                                                   : _("Choose some with the pen above"));
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (l->list), row);
  }
  rows_refresh (l->rows, TRUE);
}

static void
on_live_values (ObdSession *session, GtkWidget *page)
{
  Live *l = g_object_get_data (G_OBJECT (page), "obd-live");

  if (!l->graphs)
    return;
  for (GtkWidget *c = gtk_widget_get_first_child (l->charts); c; c = gtk_widget_get_next_sibling (c))
    obd_gauge_update (OBD_GAUGE (c));
}

static void
on_mode (GtkWidget *button, Live *l)
{
  l->graphs = !l->graphs;
  gtk_stack_set_visible_child_name (GTK_STACK (l->stack), l->graphs ? "graphs" : "list");
  vibeos_pressable_set_child (VIBEOS_PRESSABLE (l->mode),
                              gtk_image_new_from_icon_name (l->graphs ? "obd-fa-list-symbolic"
                                                                      : "obd-fa-chart-line-symbolic"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (l->mode), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  l->graphs ? _("Show as a list") : _("Show as charts"), -1);
}

static void
on_choose (GtkWidget *button, Live *l)
{
  obd_push (choose_new (l));
}

static void
on_state (ObdSession *session, GtkWidget *page)
{
  if (obd_session_get_state (session) == OBD_STATE_CONNECTED)
    live_fill (g_object_get_data (G_OBJECT (page), "obd-live"));
}

GtkWidget *
obd_live_new (gboolean all)
{
  Live *l = g_new0 (Live, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *list_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *scroller = spongy_scroll_view_new (), *chart_scroller = spongy_scroll_view_new ();
  VibeosTopBar *bar;

  l->all = all;
  l->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (l->list), 8, 16);
  l->charts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (l->charts, "obd-charts");
  l->stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (l->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_box_append (GTK_BOX (list_box), l->list);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), vibeos_clamp_new (list_box, 900));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (chart_scroller), vibeos_clamp_new (l->charts, 1100));
  gtk_stack_add_named (GTK_STACK (l->stack), scroller, "list");
  gtk_stack_add_named (GTK_STACK (l->stack), chart_scroller, "graphs");
  gtk_widget_set_vexpand (l->stack, TRUE);

  l->page = obd_page_new (all ? _("All sensors") : _("Live data"), box, FALSE, &bar);
  l->rows = rows_new (l->page);
  if (all)
    gtk_box_append (GTK_BOX (box), vibeos_search_clamp_new (search_new (l->rows)));
  gtk_box_append (GTK_BOX (box), l->stack);
  if (!all) {
    obd_add_action (bar, "obd-fa-pen-symbolic", _("Choose sensors"), G_CALLBACK (on_choose), l);
    l->mode = obd_add_action (bar, "obd-fa-chart-line-symbolic", _("Show as charts"), G_CALLBACK (on_mode), l);
  }
  obd_add_menu (bar, NULL, NULL);
  g_object_set_data_full (G_OBJECT (l->page), "obd-live", l, g_free);
  g_signal_connect_object (obd->session, "values-changed", G_CALLBACK (on_live_values), l->page, 0);
  g_signal_connect_object (obd->session, "state-changed", G_CALLBACK (on_state), l->page, 0);
  live_fill (l);
  return l->page;
}

/* ---- picking one sensor ---- */

typedef struct {
  ObdSensorPicked picked;
  gpointer        data;
} Pick;

static void
on_pick_row (GtkWidget *row, Pick *p)
{
  p->picked (GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "obd-id")), p->data);
}

GtkWidget *
obd_sensor_picker_new (const char *title, ObdSensorPicked picked, gpointer data)
{
  Pick *p = g_new0 (Pick, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *list = vibeos_card_list_new ();
  GtkWidget *scroller = spongy_scroll_view_new (), *page;
  g_autoptr (GPtrArray) sensors = obd_session_sensors (obd->session);
  Rows *r;

  p->picked = picked;
  p->data = data;
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 16);
  page = obd_page_new (title, box, FALSE, NULL);
  r = rows_new (page);
  g_object_set_data_full (G_OBJECT (page), "obd-pick", p, g_free);
  gtk_box_append (GTK_BOX (box), vibeos_search_clamp_new (search_new (r)));
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), vibeos_clamp_new (list, 900));
  gtk_widget_set_vexpand (scroller, TRUE);
  gtk_box_append (GTK_BOX (box), scroller);
  for (guint i = 0; i < sensors->len; i++) {
    const ObdSensor *s = sensors->pdata[i];
    vibeos_card_list_append (VIBEOS_CARD_LIST (list), sensor_row (r, s, G_CALLBACK (on_pick_row), p));
    obd_page_watch (page, s->id);
  }
  rows_refresh (r, TRUE);
  return page;
}
