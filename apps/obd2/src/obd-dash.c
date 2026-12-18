/* The dashboard: pages of gauges, swiped or stepped through; a double tap on an empty place adds one (the sensor,
 * then its view), a long press on one changes or removes it; HUD shows it mirrored, for a windscreen to reflect.
 * Each car keeps its own (obd-store.h). */
#include "obd-gauge.h"
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>

#define CELL 160      /* dp: about how wide a column is */

typedef enum { SIZE_SMALL, SIZE_WIDE, SIZE_BIG } Size;

/* ---- the grid a page lays its gauges out in ---- */

#define OBD_TYPE_DASH_GRID (obd_dash_grid_get_type ())
G_DECLARE_FINAL_TYPE (ObdDashGrid, obd_dash_grid, OBD, DASH_GRID, GtkWidget)

struct _ObdDashGrid {
  GtkWidget  parent;
  int        columns;
  GtkWidget *frame;        /* what the page shows it in: two rows of it are as tall as a big gauge may be */
  int        frame_h;      /* the frame's height the last measure went by */
  guint      again;
};

G_DEFINE_FINAL_TYPE (ObdDashGrid, obd_dash_grid, GTK_TYPE_WIDGET)

static void
cells (GtkWidget *child, int columns, int *w, int *h)
{
  Size size = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (child), "obd-size"));
  *w = MIN (size == SIZE_SMALL ? 1 : 2, columns);
  *h = size == SIZE_BIG ? MIN (2, columns) : 1;
}

/* a cell's height: as wide as it is, unless the page is too short for a big gauge (two rows) to show whole, as on a
 * phone on its side */
static int
cell_height (ObdDashGrid *self, int cell)
{
  int frame = self->frame ? gtk_widget_get_height (self->frame) : 0;

  self->frame_h = frame;
  return frame > 0 ? MIN (cell, MAX ((frame - 24) / 2, 72)) : cell;
}

/* first-fit: each gauge in the first place, row by row, it fits; returns the rows used */
static int
place (ObdDashGrid *self, int columns, gboolean apply, int width)
{
  g_autoptr (GArray) used = g_array_new (FALSE, TRUE, sizeof (guint8));
  int rows = 0, cell = width / MAX (columns, 1), cell_h = cell_height (self, cell);

  for (GtkWidget *c = gtk_widget_get_first_child (GTK_WIDGET (self)); c; c = gtk_widget_get_next_sibling (c)) {
    int w, h, x = 0, y = 0;
    cells (c, columns, &w, &h);
    for (int at = 0;; at++) {
      gboolean fits;
      x = at % columns;
      y = at / columns;
      if (x + w > columns)
        continue;
      if ((guint) ((y + h) * columns) > used->len)
        g_array_set_size (used, (y + h) * columns);
      fits = TRUE;
      for (int dy = 0; dy < h && fits; dy++)
        for (int dx = 0; dx < w && fits; dx++)
          fits = !g_array_index (used, guint8, (y + dy) * columns + x + dx);
      if (fits)
        break;
    }
    for (int dy = 0; dy < h; dy++)
      for (int dx = 0; dx < w; dx++)
        g_array_index (used, guint8, (y + dy) * columns + x + dx) = 1;
    rows = MAX (rows, y + h);
    if (apply) {
      int gap = 4;
      GtkAllocation a = { x * cell + gap, y * cell_h + gap, w * cell - 2 * gap, h * cell_h - 2 * gap };
      gtk_widget_size_allocate (c, &a, -1);
    }
  }
  return rows;
}

static int
columns_for (int width)
{
  return CLAMP (width / CELL, 2, 6);
}

static void
grid_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
              int *nat_base)
{
  ObdDashGrid *self = OBD_DASH_GRID (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL) {
    *min = 2 * 80;
    *nat = 2 * CELL;
    return;
  }
  {
    int width = for_size > 0 ? for_size : 360, columns = columns_for (width);
    int rows = place (self, columns, FALSE, width);
    *min = *nat = MAX (rows, 1) * cell_height (self, width / columns);
  }
}

static gboolean
measure_again (gpointer data)
{
  ObdDashGrid *self = data;
  self->again = 0;
  gtk_widget_queue_resize (GTK_WIDGET (self));
  return G_SOURCE_REMOVE;
}

static void
grid_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  ObdDashGrid *self = OBD_DASH_GRID (widget);
  int measured = self->frame_h;

  self->columns = columns_for (width);
  place (self, self->columns, TRUE, width);
  /* the page grew or shrank in height alone, which does not measure the grid again by itself */
  if (self->frame_h != measured && !self->again)
    self->again = g_idle_add (measure_again, self);
}

static void
grid_dispose (GObject *object)
{
  GtkWidget *c;
  g_clear_handle_id (&OBD_DASH_GRID (object)->again, g_source_remove);
  while ((c = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (c);
  G_OBJECT_CLASS (obd_dash_grid_parent_class)->dispose (object);
}

static void
obd_dash_grid_class_init (ObdDashGridClass *klass)
{
  GTK_WIDGET_CLASS (klass)->measure = grid_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = grid_allocate;
  G_OBJECT_CLASS (klass)->dispose = grid_dispose;
}

static void
obd_dash_grid_init (ObdDashGrid *self)
{
}

/* ---- HUD: the content drawn mirrored ---- */

#define OBD_TYPE_MIRROR (obd_mirror_get_type ())
G_DECLARE_FINAL_TYPE (ObdMirror, obd_mirror, OBD, MIRROR, GtkWidget)

struct _ObdMirror {
  GtkWidget parent;
  gboolean  on;
};

G_DEFINE_FINAL_TYPE (ObdMirror, obd_mirror, GTK_TYPE_WIDGET)

static void
mirror_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GtkWidget *child = gtk_widget_get_first_child (widget);

  if (!child)
    return;
  if (OBD_MIRROR (widget)->on) {
    gtk_snapshot_save (snapshot);
    gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (gtk_widget_get_width (widget), 0));
    gtk_snapshot_scale (snapshot, -1, 1);
    gtk_widget_snapshot_child (widget, child, snapshot);
    gtk_snapshot_restore (snapshot);
  } else {
    gtk_widget_snapshot_child (widget, child, snapshot);
  }
}

static void
mirror_dispose (GObject *object)
{
  GtkWidget *c = gtk_widget_get_first_child (GTK_WIDGET (object));
  if (c)
    gtk_widget_unparent (c);
  G_OBJECT_CLASS (obd_mirror_parent_class)->dispose (object);
}

static void
obd_mirror_class_init (ObdMirrorClass *klass)
{
  GTK_WIDGET_CLASS (klass)->snapshot = mirror_snapshot;
  G_OBJECT_CLASS (klass)->dispose = mirror_dispose;
  gtk_widget_class_set_layout_manager_type (GTK_WIDGET_CLASS (klass), GTK_TYPE_BIN_LAYOUT);
}

static void
obd_mirror_init (ObdMirror *self)
{
}

/* ---- the dashboard ---- */

typedef struct {
  GtkWidget  *page, *bar_widget, *stack, *mirror, *empty_hint, *strip, *count, *prev, *next;
  VibeosTopBar *bar;
  GPtrArray  *grids;        /* ObdDashGrid per page */
  int         current;
  gboolean    hud;
  char       *car;
  double      add_x, add_y;
} Dash;

static void dash_show (Dash *d, int index);
static void dash_save (Dash *d);

static GtkWidget *
current_grid (Dash *d)
{
  return d->grids->len ? d->grids->pdata[d->current] : NULL;
}

static void
watch_page (Dash *d, int index, gboolean on)
{
  GtkWidget *grid = index < (int) d->grids->len ? d->grids->pdata[index] : NULL;

  for (GtkWidget *c = grid ? gtk_widget_get_first_child (grid) : NULL; c; c = gtk_widget_get_next_sibling (c)) {
    if (on)
      obd_page_watch (d->page, obd_gauge_get_id (OBD_GAUGE (c)));
    else
      obd_page_unwatch (d->page, obd_gauge_get_id (OBD_GAUGE (c)));
  }
}

static void
on_values (ObdSession *session, GtkWidget *page)
{
  Dash *d = g_object_get_data (G_OBJECT (page), "obd-dash");
  GtkWidget *grid = current_grid (d);

  for (GtkWidget *c = grid ? gtk_widget_get_first_child (grid) : NULL; c; c = gtk_widget_get_next_sibling (c))
    obd_gauge_update (OBD_GAUGE (c));
}

static void
update_count (Dash *d)
{
  /* TRANSLATORS: the dashboard's page of all, under it: "1 / 3" */
  g_autofree char *text = g_strdup_printf (_("%d / %u"), d->current + 1, d->grids->len);
  g_autofree char *spoken = g_strdup_printf (_("Page %d of %u"), d->current + 1, d->grids->len);
  GtkWidget *grid = current_grid (d);

  gtk_label_set_text (GTK_LABEL (d->count), text);
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->count), GTK_ACCESSIBLE_PROPERTY_LABEL, spoken, -1);
  gtk_widget_set_sensitive (d->prev, d->current > 0);
  gtk_widget_set_sensitive (d->next, d->current < (int) d->grids->len - 1);
  gtk_widget_set_visible (d->empty_hint, grid && !gtk_widget_get_first_child (grid));
}

/* one gauge's menu: its view, its sensor, its size, or away */

static GtkWidget *menu_gauge;
static Dash *menu_dash;

static void
on_view_picked (GtkWidget *picker, guint index, gpointer data)
{
  GtkWidget *gauge = data;

  obd_gauge_set_view (OBD_GAUGE (gauge), index);
  if (index == OBD_VIEW_NEEDLE || index == OBD_VIEW_ARC || index == OBD_VIEW_CHART)
    g_object_set_data (G_OBJECT (gauge), "obd-size",
                       GINT_TO_POINTER (index == OBD_VIEW_CHART ? SIZE_WIDE : SIZE_BIG));
  else if (index == OBD_VIEW_INLINE || index == OBD_VIEW_HBAR)
    g_object_set_data (G_OBJECT (gauge), "obd-size", GINT_TO_POINTER (SIZE_WIDE));
  gtk_widget_queue_resize (gtk_widget_get_parent (gauge));
  dash_save (g_object_get_data (G_OBJECT (gauge), "obd-dash"));
  obd_pop ();
}

static GtkWidget *
view_picker (GtkWidget *gauge)
{
  const char *labels[OBD_N_VIEWS + 1];
  GtkWidget *page;

  for (int i = 0; i < OBD_N_VIEWS; i++)
    labels[i] = obd_view_name (i);
  labels[OBD_N_VIEWS] = NULL;
  page = vibeos_settings_picker_new (_("View"), labels, obd_gauge_get_view (OBD_GAUGE (gauge)), on_view_picked,
                                     gauge);
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  return page;
}

static void
menu_view (gpointer data)
{
  obd_push (view_picker (menu_gauge));
}

static void
on_sensor_changed (guint32 id, gpointer data)
{
  GtkWidget *gauge = data;
  Dash *d = g_object_get_data (G_OBJECT (gauge), "obd-dash");

  obd_page_unwatch (d->page, obd_gauge_get_id (OBD_GAUGE (gauge)));
  obd_gauge_set_id (OBD_GAUGE (gauge), id);
  watch_page (d, d->current, TRUE);
  dash_save (d);
  obd_pop ();
}

static void
menu_sensor (gpointer data)
{
  obd_push (obd_sensor_picker_new (_("Select sensor"), on_sensor_changed, menu_gauge));
}

static void
set_size (Size size)
{
  g_object_set_data (G_OBJECT (menu_gauge), "obd-size", GINT_TO_POINTER (size));
  gtk_widget_queue_resize (gtk_widget_get_parent (menu_gauge));
  dash_save (menu_dash);
}

static void menu_small (gpointer data) { set_size (SIZE_SMALL); }
static void menu_wide (gpointer data) { set_size (SIZE_WIDE); }
static void menu_big (gpointer data) { set_size (SIZE_BIG); }

static void
menu_remove (gpointer data)
{
  Dash *d = menu_dash;

  obd_page_unwatch (d->page, obd_gauge_get_id (OBD_GAUGE (menu_gauge)));
  gtk_widget_unparent (menu_gauge);
  watch_page (d, d->current, TRUE);
  dash_save (d);
  update_count (d);
}

static void
on_gauge_pressed (GtkGestureLongPress *gesture, double x, double y, gpointer data)
{
  GtkWidget *gauge = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  VibeosMenu *menu = vibeos_menu_new ();

  menu_gauge = gauge;
  menu_dash = g_object_get_data (G_OBJECT (gauge), "obd-dash");
  vibeos_menu_append (menu, _("Change view"), menu_view, NULL);
  vibeos_menu_append (menu, _("Change sensor"), menu_sensor, NULL);
  vibeos_menu_append (menu, _("Small"), menu_small, NULL);
  vibeos_menu_append (menu, _("Wide"), menu_wide, NULL);
  vibeos_menu_append (menu, _("Big"), menu_big, NULL);
  vibeos_menu_append (menu, _("Remove"), menu_remove, NULL);
  vibeos_menu_present (menu, gauge);
}

static GtkWidget *
gauge_add (Dash *d, GtkWidget *grid, guint32 id, ObdView view, Size size)
{
  GtkWidget *gauge = obd_gauge_new (id, view);
  GtkGesture *press = gtk_gesture_long_press_new ();

  g_object_set_data (G_OBJECT (gauge), "obd-size", GINT_TO_POINTER (size));
  g_object_set_data (G_OBJECT (gauge), "obd-dash", d);
  g_signal_connect (press, "pressed", G_CALLBACK (on_gauge_pressed), NULL);
  gtk_widget_add_controller (gauge, GTK_EVENT_CONTROLLER (press));
  gtk_widget_set_parent (gauge, grid);
  return gauge;
}

/* adding: the sensor, then its view */

static guint32 adding_id;

static void
on_add_view (GtkWidget *picker, guint index, gpointer data)
{
  Dash *d = data;
  GtkWidget *grid = current_grid (d);
  Size size = index == OBD_VIEW_NEEDLE || index == OBD_VIEW_ARC ? SIZE_BIG
            : index == OBD_VIEW_CHART || index == OBD_VIEW_INLINE || index == OBD_VIEW_HBAR ? SIZE_WIDE
            : SIZE_SMALL;

  if (grid) {
    gauge_add (d, grid, adding_id, index, size);
    watch_page (d, d->current, TRUE);
    dash_save (d);
    update_count (d);
  }
  /* back to the dashboard, past the sensors */
  obd_pop ();
  obd_pop ();
}

static void
on_add_sensor (guint32 id, gpointer data)
{
  Dash *d = data;
  const char *labels[OBD_N_VIEWS + 1];
  const ObdSensor *s = obd_sensor_find (id);
  GtkWidget *page;

  adding_id = id;
  for (int i = 0; i < OBD_N_VIEWS; i++)
    labels[i] = obd_view_name (i);
  labels[OBD_N_VIEWS] = NULL;
  page = vibeos_settings_picker_new (_("View"), labels,
                                     s && s->quantity == OBD_Q_TEXT ? OBD_VIEW_INLINE : OBD_VIEW_DIGITAL, on_add_view,
                                     d);
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  obd_push (page);
}

static void
add_item (Dash *d)
{
  if (!obd_need_connection ())
    return;
  obd_push (obd_sensor_picker_new (_("Select sensor"), on_add_sensor, d));
}

static void
on_double (GtkGestureClick *gesture, int n, double x, double y, Dash *d)
{
  GtkWidget *target = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  GtkWidget *picked = gtk_widget_pick (target, x, y, GTK_PICK_DEFAULT);

  if (n != 2)
    return;
  if (d->hud) {
    /* leaving HUD */
    d->hud = FALSE;
    OBD_MIRROR (d->mirror)->on = FALSE;
    gtk_widget_set_visible (d->bar_widget, TRUE);
    gtk_widget_set_visible (d->strip, TRUE);
    gtk_widget_remove_css_class (d->page, "obd-hud");
    gtk_widget_queue_draw (d->mirror);
    return;
  }
  /* on an empty place only */
  while (picked && picked != target && !OBD_IS_GAUGE (picked))
    picked = gtk_widget_get_parent (picked);
  if (picked && OBD_IS_GAUGE (picked))
    return;
  add_item (d);
}

/* pages */

static void
dash_show (Dash *d, int index)
{
  index = CLAMP (index, 0, (int) d->grids->len - 1);
  if (index != d->current)
    watch_page (d, d->current, FALSE);
  gtk_stack_set_transition_type (GTK_STACK (d->stack), index > d->current ? GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT
                                                                         : GTK_STACK_TRANSITION_TYPE_SLIDE_RIGHT);
  d->current = index;
  gtk_stack_set_visible_child (GTK_STACK (d->stack),
                               g_object_get_data (G_OBJECT (d->grids->pdata[index]), "obd-scroller"));
  watch_page (d, index, TRUE);
  on_values (obd->session, d->page);
  update_count (d);
}

static GtkWidget *
page_add (Dash *d)
{
  GtkWidget *grid = g_object_new (OBD_TYPE_DASH_GRID, NULL);
  GtkWidget *scroller = spongy_scroll_view_new (), *clamp = vibeos_clamp_new (grid, 1100);

  OBD_DASH_GRID (grid)->frame = d->stack;
  gtk_widget_add_css_class (grid, "obd-dash-grid");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), clamp);
  gtk_stack_add_child (GTK_STACK (d->stack), scroller);
  g_object_set_data (G_OBJECT (grid), "obd-scroller", scroller);
  g_ptr_array_add (d->grids, grid);
  return grid;
}

static void
on_prev (GtkWidget *b, Dash *d)
{
  dash_show (d, d->current - 1);
}

static void
on_next (GtkWidget *b, Dash *d)
{
  dash_show (d, d->current + 1);
}

static void
on_swipe (GtkGestureSwipe *gesture, double vx, double vy, Dash *d)
{
  if (fabs (vx) > 300 && fabs (vx) > fabs (vy) * 1.5)
    dash_show (d, vx < 0 ? d->current + 1 : d->current - 1);
}

static void
on_hud (GtkWidget *b, Dash *d)
{
  d->hud = TRUE;
  OBD_MIRROR (d->mirror)->on = TRUE;
  gtk_widget_set_visible (d->bar_widget, FALSE);
  gtk_widget_set_visible (d->strip, FALSE);
  gtk_widget_add_css_class (d->page, "obd-hud");
  gtk_widget_queue_draw (d->mirror);
  obd_toast (_("HUD: put the phone under the windscreen. A double tap leaves it."));
}

static void
menu_add_page (gpointer data)
{
  Dash *d = data;
  page_add (d);
  dash_save (d);
  dash_show (d, d->grids->len - 1);
}

static void
menu_remove_page (gpointer data)
{
  Dash *d = data;
  GtkWidget *grid = current_grid (d);

  if (d->grids->len <= 1)
    return;
  watch_page (d, d->current, FALSE);
  gtk_stack_remove (GTK_STACK (d->stack), g_object_get_data (G_OBJECT (grid), "obd-scroller"));
  g_ptr_array_remove_index (d->grids, d->current);
  d->current = MIN (d->current, (int) d->grids->len - 1);
  dash_save (d);
  dash_show (d, d->current);
}

static void
menu_reset (gpointer data);

static void
fill_menu (VibeosMenu *menu, gpointer data)
{
  Dash *d = data;
  vibeos_menu_append (menu, _("Add a gauge"), (VibeosMenuAction) (void (*) (void)) add_item, d);
  vibeos_menu_append (menu, _("Add a page"), menu_add_page, d);
  if (d->grids->len > 1)
    vibeos_menu_append (menu, _("Remove this page"), menu_remove_page, d);
  vibeos_menu_append (menu, _("Back to the usual gauges"), menu_reset, d);
}

/* the layout, kept */

static void
dash_save (Dash *d)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  static const char *const sizes[] = { "small", "wide", "big" };

  if (!d)
    return;
  json_builder_begin_object (b);
  json_builder_set_member_name (b, "pages");
  json_builder_begin_array (b);
  for (guint i = 0; i < d->grids->len; i++) {
    json_builder_begin_array (b);
    for (GtkWidget *c = gtk_widget_get_first_child (d->grids->pdata[i]); c; c = gtk_widget_get_next_sibling (c)) {
      json_builder_begin_object (b);
      json_builder_set_member_name (b, "sensor");
      json_builder_add_int_value (b, obd_gauge_get_id (OBD_GAUGE (c)));
      json_builder_set_member_name (b, "view");
      json_builder_add_string_value (b, obd_view_key (obd_gauge_get_view (OBD_GAUGE (c))));
      json_builder_set_member_name (b, "size");
      json_builder_add_string_value (b, sizes[GPOINTER_TO_INT (g_object_get_data (G_OBJECT (c), "obd-size"))]);
      json_builder_end_object (b);
    }
    json_builder_end_array (b);
  }
  json_builder_end_array (b);
  json_builder_end_object (b);
  obd_store_set_dashboard (d->car, json_builder_get_root (b));
  obd_store_save ();
}

static void
load_default (Dash *d)
{
  GtkWidget *g = page_add (d);

  gauge_add (d, g, OBD_SENSOR_ID (1, 0x0c, 0), OBD_VIEW_NEEDLE, SIZE_BIG);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x05, 0), OBD_VIEW_NEEDLE, SIZE_SMALL);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x0d, 0), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x04, 0), OBD_VIEW_HBAR, SIZE_WIDE);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x11, 0), OBD_VIEW_HBAR, SIZE_WIDE);
  g = page_add (d);
  gauge_add (d, g, OBD_APP_ID (OBD_APP_FUEL_RATE), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_APP_ID (OBD_APP_AVG_CONSUMPTION), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_APP_ID (OBD_APP_CONSUMPTION), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x0d, 0), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x0c, 0), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_APP_ID (OBD_APP_DISTANCE), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_APP_ID (OBD_APP_FUEL_USED), OBD_VIEW_DIGITAL, SIZE_SMALL);
  gauge_add (d, g, OBD_APP_ID (OBD_APP_VOLTAGE), OBD_VIEW_DIGITAL, SIZE_SMALL);
  g = page_add (d);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x0c, 0), OBD_VIEW_CHART, SIZE_WIDE);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x0d, 0), OBD_VIEW_CHART, SIZE_WIDE);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x05, 0), OBD_VIEW_ARC, SIZE_SMALL);
  gauge_add (d, g, OBD_SENSOR_ID (1, 0x10, 0), OBD_VIEW_VBAR, SIZE_SMALL);
}

static void
dash_load (Dash *d)
{
  JsonNode *node = obd_store_dashboard (d->car);
  JsonObject *o = node && JSON_NODE_HOLDS_OBJECT (node) ? json_node_get_object (node) : NULL;
  JsonArray *pages = o && json_object_has_member (o, "pages") ? json_object_get_array_member (o, "pages") : NULL;

  if (!pages || !json_array_get_length (pages)) {
    load_default (d);
    return;
  }
  for (guint i = 0; i < json_array_get_length (pages); i++) {
    JsonArray *items = json_array_get_array_element (pages, i);
    GtkWidget *grid = page_add (d);
    for (guint k = 0; items && k < json_array_get_length (items); k++) {
      JsonObject *item = json_array_get_object_element (items, k);
      guint32 id = json_object_get_int_member_with_default (item, "sensor", 0);
      const char *size = json_object_get_string_member_with_default (item, "size", "small");
      if (!obd_sensor_find (id))
        continue;
      gauge_add (d, grid, id, obd_view_from_key (json_object_get_string_member_with_default (item, "view", NULL)),
                 !g_strcmp0 (size, "big") ? SIZE_BIG : !g_strcmp0 (size, "wide") ? SIZE_WIDE : SIZE_SMALL);
    }
  }
}

static void
menu_reset (gpointer data)
{
  Dash *d = data;

  watch_page (d, d->current, FALSE);
  while (d->grids->len) {
    GtkWidget *grid = d->grids->pdata[0];
    gtk_stack_remove (GTK_STACK (d->stack), g_object_get_data (G_OBJECT (grid), "obd-scroller"));
    g_ptr_array_remove_index (d->grids, 0);
  }
  load_default (d);
  dash_save (d);
  d->current = 0;
  dash_show (d, 0);
}

static void
dash_free (Dash *d)
{
  g_ptr_array_unref (d->grids);
  g_free (d->car);
  if (menu_dash == d)
    menu_dash = NULL;
  g_free (d);
}

GtkWidget *
obd_dash_new (void)
{
  Dash *d = g_new0 (Dash, 1);
  GtkWidget *overlay = gtk_overlay_new (), *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkGesture *swipe = gtk_gesture_swipe_new (), *click = gtk_gesture_click_new ();

  d->grids = g_ptr_array_new ();
  d->car = g_strdup (obd_store_car ()->id);
  d->stack = gtk_stack_new ();
  gtk_stack_set_transition_duration (GTK_STACK (d->stack), 220);
  gtk_widget_set_vexpand (d->stack, TRUE);
  d->mirror = g_object_new (OBD_TYPE_MIRROR, NULL);
  gtk_widget_set_parent (d->stack, d->mirror);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), d->mirror);
  d->empty_hint = obd_label_new (_("Double tap on an empty place to add a gauge"), "obd-hint");
  gtk_label_set_justify (GTK_LABEL (d->empty_hint), GTK_JUSTIFY_CENTER);
  gtk_widget_set_valign (d->empty_hint, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (d->empty_hint, GTK_ALIGN_CENTER);
  gtk_widget_set_can_target (d->empty_hint, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), d->empty_hint);

  /* the pages' strip: the previous one, which of how many, the next one (a swipe goes there too) */
  d->strip = gtk_center_box_new ();
  gtk_widget_add_css_class (d->strip, "obd-dash-strip");
  d->prev = vibeos_icon_button_new ("obd-fa-chevron-left-symbolic");
  d->next = vibeos_icon_button_new ("obd-fa-chevron-right-symbolic");
  obd_fa_button (d->prev);
  obd_fa_button (d->next);
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->prev), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Previous page"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (d->next), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Next page"), -1);
  g_signal_connect (d->prev, "clicked", G_CALLBACK (on_prev), d);
  g_signal_connect (d->next, "clicked", G_CALLBACK (on_next), d);
  d->count = obd_label_new ("", "obd-dash-count");
  gtk_label_set_wrap (GTK_LABEL (d->count), FALSE);
  {
    GtkWidget *middle = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_append (GTK_BOX (middle), d->prev);
    gtk_box_append (GTK_BOX (middle), d->count);
    gtk_box_append (GTK_BOX (middle), d->next);
    gtk_center_box_set_center_widget (GTK_CENTER_BOX (d->strip), middle);
  }
  gtk_widget_set_vexpand (overlay, TRUE);
  gtk_box_append (GTK_BOX (content), overlay);
  gtk_box_append (GTK_BOX (content), d->strip);
  d->page = obd_page_new (_("Dashboard"), content, FALSE, &d->bar);
  d->bar_widget = GTK_WIDGET (d->bar);
  gtk_widget_add_css_class (d->page, "obd-dash");
  obd_add_action (d->bar, "obd-fa-arrows-left-right-symbolic", _("HUD"), G_CALLBACK (on_hud), d);
  obd_add_menu (d->bar, fill_menu, d);

  g_object_set_data_full (G_OBJECT (d->page), "obd-dash", d, (GDestroyNotify) dash_free);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (swipe), GTK_PHASE_CAPTURE);
  g_signal_connect (swipe, "swipe", G_CALLBACK (on_swipe), d);
  gtk_widget_add_controller (overlay, GTK_EVENT_CONTROLLER (swipe));
  g_signal_connect (click, "pressed", G_CALLBACK (on_double), d);
  gtk_widget_add_controller (overlay, GTK_EVENT_CONTROLLER (click));
  g_signal_connect_object (obd->session, "values-changed", G_CALLBACK (on_values), d->page, 0);

  dash_load (d);
  d->current = 0;
  dash_show (d, 0);
  return d->page;
}
