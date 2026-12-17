/* Recording: the sensors chosen, written to a CSV file a few times a second while the car is connected, the page
 * open or not; the recordings kept, each shown as charts, saved elsewhere or deleted */
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <spongy-gtk.h>

#define EVERY_S 0.5    /* a row at most twice a second */

/* ---- the recording going on ---- */

static struct {
  ObdRecording *rec;
  GArray       *ids;       /* guint32 */
  double        started, last;
  gulong        values, state;
} now;

static char *
record_key (void)
{
  return g_strconcat (obd_store_car ()->id, ":record", NULL);
}

static GArray *
record_ids (void)
{
  g_autofree char *key = record_key ();
  JsonNode *node = obd_store_dashboard (key);
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (guint32));
  static const guint32 usual[] = {
    OBD_SENSOR_ID (1, 0x0c, 0), OBD_SENSOR_ID (1, 0x0d, 0), OBD_SENSOR_ID (1, 0x05, 0),
    OBD_SENSOR_ID (1, 0x04, 0), OBD_SENSOR_ID (1, 0x11, 0), OBD_APP_ID (OBD_APP_FUEL_RATE),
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
record_set (GArray *ids)
{
  g_autofree char *key = record_key ();
  JsonArray *a = json_array_new ();
  JsonNode *node = json_node_new (JSON_NODE_ARRAY);

  for (guint i = 0; i < ids->len; i++)
    json_array_add_int_element (a, g_array_index (ids, guint32, i));
  json_node_take_array (node, a);
  obd_store_set_dashboard (key, node);
  obd_store_save ();
}

static gboolean
recording (void)
{
  return now.rec != NULL;
}

static void record_stop (void);

static void
on_values (ObdSession *session, gpointer data)
{
  double t = obd_session_now (session);
  g_autofree double *values = NULL;

  if (t - now.last < EVERY_S)
    return;
  now.last = t;
  values = g_new (double, now.ids->len);
  for (guint i = 0; i < now.ids->len; i++)
    values[i] = obd_session_value (session, g_array_index (now.ids, guint32, i));
  obd_recording_add (now.rec, t - now.started, values);
}

static void
on_state (ObdSession *session, gpointer data)
{
  if (obd_session_get_state (session) != OBD_STATE_CONNECTED)
    record_stop ();
}

static gboolean
record_start (GError **error)
{
  g_autoptr (GArray) ids = record_ids ();

  if (!ids->len) {
    g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, _("Choose the sensors to record first"));
    return FALSE;
  }
  now.rec = obd_recording_new ((guint32 *) ids->data, ids->len, error);
  if (!now.rec)
    return FALSE;
  now.ids = g_steal_pointer (&ids);
  now.started = obd_session_now (obd->session);
  now.last = -INFINITY;
  for (guint i = 0; i < now.ids->len; i++)
    obd_session_watch (obd->session, g_array_index (now.ids, guint32, i));
  now.values = g_signal_connect (obd->session, "values-changed", G_CALLBACK (on_values), NULL);
  now.state = g_signal_connect (obd->session, "state-changed", G_CALLBACK (on_state), NULL);
  obd_update_inhibit ();
  return TRUE;
}

static void
record_stop (void)
{
  g_autofree char *path = NULL;
  int rows;

  if (!now.rec)
    return;
  g_clear_signal_handler (&now.values, obd->session);
  g_clear_signal_handler (&now.state, obd->session);
  for (guint i = 0; i < now.ids->len; i++)
    obd_session_unwatch (obd->session, g_array_index (now.ids, guint32, i));
  g_clear_pointer (&now.ids, g_array_unref);
  rows = obd_recording_rows (now.rec);
  path = obd_recording_finish (g_steal_pointer (&now.rec));
  if (path && rows) {
    g_autofree char *msg = g_strdup_printf (ngettext ("Recorded %d row", "Recorded %d rows", rows), rows);
    obd_toast (msg);
  } else if (path) {
    g_unlink (path);
  }
  obd_update_inhibit ();
}

gboolean
obd_recording_on (void)
{
  return recording ();
}

/* ---- a recording's charts ---- */

typedef struct {
  char   *name;               /* "Engine speed (rpm)" */
  GArray *t, *v;              /* double */
  double  lo, hi;
} Series;

static void
series_free (Series *s)
{
  g_free (s->name);
  g_array_unref (s->t);
  g_array_unref (s->v);
  g_free (s);
}

/* the CSV the store writes: a header, then a time and the values, empty where none */
static GPtrArray *
csv_read (const char *path, GError **error)
{
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  g_autoptr (GPtrArray) series = g_ptr_array_new_with_free_func ((GDestroyNotify) series_free);

  if (!g_file_get_contents (path, &text, NULL, error))
    return NULL;
  lines = g_strsplit (text, "\n", -1);
  if (!lines[0])
    return g_steal_pointer (&series);
  {
    g_auto (GStrv) head = g_strsplit (g_strchomp (lines[0]), ",", -1);
    for (int i = 1; head[i]; i++) {
      Series *s = g_new0 (Series, 1);
      s->name = g_strdup (head[i]);
      s->t = g_array_new (FALSE, FALSE, sizeof (double));
      s->v = g_array_new (FALSE, FALSE, sizeof (double));
      s->lo = INFINITY;
      s->hi = -INFINITY;
      g_ptr_array_add (series, s);
    }
  }
  for (int l = 1; lines[l]; l++) {
    g_auto (GStrv) cells = g_strsplit (g_strchomp (lines[l]), ",", -1);
    double t;
    if (!cells[0] || !*cells[0])
      continue;
    t = g_ascii_strtod (cells[0], NULL);
    for (guint i = 0; i < series->len && cells[i + 1]; i++) {
      Series *s = series->pdata[i];
      double v;
      if (!*cells[i + 1])
        continue;
      v = g_ascii_strtod (cells[i + 1], NULL);
      g_array_append_val (s->t, t);
      g_array_append_val (s->v, v);
      s->lo = MIN (s->lo, v);
      s->hi = MAX (s->hi, v);
    }
  }
  return g_steal_pointer (&series);
}

static void
draw_series (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
  Series *s = data;
  GdkRGBA line = vibeos_color (VIBEOS_PRIMARY), dim = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);
  double t0, t1, lo = s->lo, hi = s->hi, top = 28, bottom = h - 8;
  PangoLayout *layout;
  g_autofree char *head = NULL;

  if (s->t->len) {
    t0 = g_array_index (s->t, double, 0);
    t1 = MAX (g_array_index (s->t, double, s->t->len - 1), t0 + 1);
  } else {
    t0 = 0;
    t1 = 1;
  }
  if (hi - lo < 1e-9) {
    lo -= 1;
    hi += 1;
  }
  head = s->t->len ? g_strdup_printf ("%s   %.4g – %.4g", s->name, s->lo, s->hi) : g_strdup (s->name);
  layout = gtk_widget_create_pango_layout (GTK_WIDGET (area), head);
  pango_layout_set_width (layout, w * PANGO_SCALE);
  pango_layout_set_ellipsize (layout, PANGO_ELLIPSIZE_END);
  gdk_cairo_set_source_rgba (cr, &dim);
  cairo_move_to (cr, 0, 2);
  pango_cairo_show_layout (cr, layout);
  g_object_unref (layout);

  cairo_set_line_width (cr, 1);
  dim.alpha = 0.3;
  gdk_cairo_set_source_rgba (cr, &dim);
  for (int g = 0; g <= 2; g++) {
    double y = round (top + (bottom - top) * g / 2) + 0.5;
    cairo_move_to (cr, 0, y);
    cairo_line_to (cr, w, y);
  }
  cairo_stroke (cr);
  if (!s->t->len)
    return;
  cairo_set_line_width (cr, 2);
  cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
  gdk_cairo_set_source_rgba (cr, &line);
  for (guint i = 0; i < s->t->len; i++) {
    double x = (g_array_index (s->t, double, i) - t0) / (t1 - t0) * w;
    double y = bottom - (g_array_index (s->v, double, i) - lo) / (hi - lo) * (bottom - top);
    if (i)
      cairo_line_to (cr, x, y);
    else
      cairo_move_to (cr, x, y);
  }
  cairo_stroke (cr);
}

static void
on_save_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *from = data;
  g_autoptr (GError) error = NULL;
  g_autoptr (GFile) to = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, &error);
  g_autoptr (GFile) src = NULL;

  if (!to)
    return;
  src = g_file_new_for_path (from);
  if (!g_file_copy (src, to, G_FILE_COPY_OVERWRITE, NULL, NULL, NULL, &error))
    obd_toast (error->message);
  else
    obd_toast (_("Saved"));
}

static void
save_as (const char *path)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autofree char *base = g_path_get_basename (path);

  gtk_file_dialog_set_initial_name (dialog, base);
  gtk_file_dialog_save (dialog, GTK_WINDOW (obd->window), NULL, on_save_done, g_strdup (path));
}

static void
on_open_done (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (!gtk_file_launcher_launch_finish (GTK_FILE_LAUNCHER (source), result, &error) &&
      !g_error_matches (error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED))
    obd_toast (_("No app opens CSV files"));
}

static void
open_with (const char *path)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);

  gtk_file_launcher_launch (launcher, GTK_WINDOW (obd->window), NULL, on_open_done, NULL);
}

static void
view_save (gpointer page)
{
  save_as (g_object_get_data (G_OBJECT (page), "obd-path"));
}

static void
on_view_save (GtkWidget *button, GtkWidget *page)
{
  view_save (page);
}

static void
view_open (gpointer page)
{
  open_with (g_object_get_data (G_OBJECT (page), "obd-path"));
}

static void
view_menu (VibeosMenu *menu, gpointer page)
{
  vibeos_menu_append (menu, _("Save a copy…"), view_save, page);
  vibeos_menu_append (menu, _("Open with another app"), view_open, page);
}

static char *
recording_title (const char *path)
{
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GFileInfo) info = g_file_query_info (file, G_FILE_ATTRIBUTE_TIME_MODIFIED, 0, NULL, NULL);
  g_autoptr (GDateTime) dt = info ? g_file_info_get_modification_date_time (info) : NULL;
  g_autoptr (GDateTime) local = dt ? g_date_time_to_local (dt) : NULL;

  return local ? g_date_time_format (local, "%x %H:%M") : g_path_get_basename (path);
}

static GtkWidget *
view_new (const char *path)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) series = csv_read (path, &error);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *page;
  g_autofree char *title = recording_title (path);
  VibeosTopBar *bar;

  gtk_widget_add_css_class (box, "obd-charts");
  if (!series)
    gtk_box_append (GTK_BOX (box), obd_empty_new ("obd-fa-circle-xmark-symbolic", _("Could not read it"),
                                                  error->message));
  for (guint i = 0; series && i < series->len; i++) {
    GtkWidget *area = gtk_drawing_area_new ();
    Series *s = g_ptr_array_steal_index (series, i--);
    gtk_widget_add_css_class (area, "obd-card");
    gtk_widget_set_size_request (area, -1, 150);
    gtk_accessible_update_property (GTK_ACCESSIBLE (area), GTK_ACCESSIBLE_PROPERTY_LABEL, s->name, -1);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (area), draw_series, s, (GDestroyNotify) series_free);
    gtk_box_append (GTK_BOX (box), area);
  }
  page = obd_page_new (title, vibeos_clamp_new (box, 1100), TRUE, &bar);
  g_object_set_data_full (G_OBJECT (page), "obd-path", g_strdup (path), g_free);
  obd_add_action (bar, "obd-fa-file-export-symbolic", _("Save a copy"), G_CALLBACK (on_view_save), page);
  obd_add_menu (bar, view_menu, page);
  return page;
}

/* ---- the page ---- */

typedef struct {
  GtkWidget *page, *list, *sensors, *button, *state;
  guint      timer;
} Rec;

static void rec_fill (Rec *r);

static void
rec_show_state (Rec *r)
{
  g_autoptr (GArray) ids = record_ids ();
  g_autofree char *count = g_strdup_printf (ngettext ("%u sensor", "%u sensors", ids->len), ids->len);

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (r->sensors), count);
  if (recording ()) {
    int s = (int) (obd_session_now (obd->session) - now.started);
    g_autofree char *text = g_strdup_printf (_("Recording · %d:%02d · %d rows"), s / 60, s % 60,
                                             obd_recording_rows (now.rec));
    vibeos_list_row_set_title (VIBEOS_LIST_ROW (r->state), text);
  } else {
    vibeos_list_row_set_title (VIBEOS_LIST_ROW (r->state), obd_connected () ? _("Not recording")
                                                                            : _("Connect to record"));
  }
  gtk_label_set_text (GTK_LABEL (gtk_widget_get_first_child (r->button)), recording () ? _("Stop") : _("Record"));
}

static gboolean
rec_tick (gpointer data)
{
  rec_show_state (data);
  return G_SOURCE_CONTINUE;
}

static void
on_record (GtkWidget *button, Rec *r)
{
  g_autoptr (GError) error = NULL;

  if (recording ()) {
    record_stop ();
    rec_fill (r);
    return;
  }
  if (!obd_need_connection ())
    return;
  if (!record_start (&error))
    obd_toast (error->message);
  rec_show_state (r);
}

/* choosing the sensors */

static void
on_choose_row (GtkWidget *row, Rec *r)
{
  GtkWidget *mark = g_object_get_data (G_OBJECT (row), "obd-mark");
  guint32 id = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "obd-id"));
  g_autoptr (GArray) ids = record_ids ();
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
  record_set (ids);
  rec_show_state (r);
}

static void
on_sensors (GtkWidget *row, Rec *r)
{
  GtkWidget *content, *page = vibeos_settings_page_new (_("Sensors to record"), &content), *group;
  g_autoptr (GPtrArray) sensors = obd_session_sensors (obd->session);
  g_autoptr (GArray) ids = record_ids ();

  if (recording ()) {
    obd_toast (_("Stop the recording to change its sensors"));
    g_object_ref_sink (page);
    g_object_unref (page);
    return;
  }
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (obd_pop), NULL);
  group = vibeos_settings_group (content, NULL);
  for (guint i = 0; i < sensors->len; i++) {
    const ObdSensor *s = sensors->pdata[i];
    gboolean on = FALSE;
    GtkWidget *rw = vibeos_list_row_new (obd_sensor_name (s), NULL), *mark;
    if (s->quantity == OBD_Q_TEXT)
      continue;
    for (guint k = 0; k < ids->len; k++)
      on |= g_array_index (ids, guint32, k) == s->id;
    mark = vibeos_settings_mark_new (on);
    vibeos_settings_row_set_mark (rw, mark);
    g_object_set_data (G_OBJECT (rw), "obd-mark", mark);
    g_object_set_data (G_OBJECT (rw), "obd-id", GUINT_TO_POINTER (s->id));
    g_signal_connect (rw, "clicked", G_CALLBACK (on_choose_row), r);
    vibeos_card_list_append (VIBEOS_CARD_LIST (group), rw);
  }
  obd_push (page);
}

/* a recording's own menu */

static char *menu_path;
static Rec *menu_rec;

static void
menu_save (gpointer data)
{
  save_as (menu_path);
}

static void
menu_open (gpointer data)
{
  open_with (menu_path);
}

static void
on_delete_response (VibeosDialog *d, int response, gpointer data)
{
  g_autofree char *path = data;

  if (response != VIBEOS_RESPONSE_OK)
    return;
  if (g_unlink (path) != 0)
    obd_toast (g_strerror (errno));
  if (menu_rec)
    rec_fill (menu_rec);
}

static void
menu_delete (gpointer data)
{
  VibeosDialog *d = vibeos_dialog_new (_("Delete this recording?"));

  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Delete"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_delete_response), g_strdup (menu_path));
  vibeos_dialog_present (d, obd->window);
}

static void
on_long (GtkGestureLongPress *gesture, double x, double y, Rec *r)
{
  GtkWidget *row = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture));
  VibeosMenu *menu = vibeos_menu_new ();

  g_free (menu_path);
  menu_path = g_strdup (g_object_get_data (G_OBJECT (row), "obd-path"));
  menu_rec = r;
  vibeos_menu_append (menu, _("Save a copy…"), menu_save, NULL);
  vibeos_menu_append (menu, _("Open with another app"), menu_open, NULL);
  vibeos_menu_append (menu, _("Delete"), menu_delete, NULL);
  vibeos_menu_present (menu, row);
}

static void
on_open (GtkWidget *row, gpointer data)
{
  vibeos_page_stack_push_from (VIBEOS_PAGE_STACK (obd->stack),
                               view_new (g_object_get_data (G_OBJECT (row), "obd-path")), row);
}

static void
rec_fill (Rec *r)
{
  g_auto (GStrv) paths = obd_recordings_list ();
  GtkWidget *group;

  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (r->list));
  if (!paths || !paths[0]) {
    GtkWidget *row = vibeos_list_row_new (_("No recordings yet"), _("They are kept until you delete them"));
    vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
    vibeos_card_list_append (VIBEOS_CARD_LIST (r->list), row);
    return;
  }
  group = vibeos_card_list_add_group (VIBEOS_CARD_LIST (r->list), _("Recordings"));
  (void) group;
  for (int i = 0; paths[i]; i++) {
    g_autoptr (GFile) file = g_file_new_for_path (paths[i]);
    g_autoptr (GFileInfo) info = g_file_query_info (file, G_FILE_ATTRIBUTE_STANDARD_SIZE, 0, NULL, NULL);
    g_autofree char *title = recording_title (paths[i]);
    g_autofree char *size = g_format_size (info ? g_file_info_get_size (info) : 0);
    GtkWidget *row = vibeos_list_row_new (title, size);
    GtkGesture *press = gtk_gesture_long_press_new ();
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), "obd-fa-chart-line-symbolic");
    vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
    g_object_set_data_full (G_OBJECT (row), "obd-path", g_strdup (paths[i]), g_free);
    g_signal_connect (row, "clicked", G_CALLBACK (on_open), NULL);
    g_signal_connect (press, "pressed", G_CALLBACK (on_long), r);
    gtk_widget_add_controller (row, GTK_EVENT_CONTROLLER (press));
    vibeos_card_list_append (VIBEOS_CARD_LIST (r->list), row);
  }
}

static void
on_map (GtkWidget *page, Rec *r)
{
  rec_show_state (r);
  rec_fill (r);
  if (!r->timer)
    r->timer = g_timeout_add_seconds (1, rec_tick, r);
}

static void
on_unmap (GtkWidget *page, Rec *r)
{
  g_clear_handle_id (&r->timer, g_source_remove);
}

static void
rec_free (Rec *r)
{
  g_clear_handle_id (&r->timer, g_source_remove);
  if (menu_rec == r)
    menu_rec = NULL;
  g_free (r);
}

static void
open_folder (gpointer data)
{
  g_autofree char *dir = obd_store_dir ();
  g_autofree char *path = g_build_filename (dir, "recordings", NULL);
  g_autoptr (GFile) file = g_file_new_for_path (path);
  g_autoptr (GtkFileLauncher) launcher = gtk_file_launcher_new (file);

  g_mkdir_with_parents (path, 0700);
  gtk_file_launcher_launch (launcher, GTK_WINDOW (obd->window), NULL, on_open_done, NULL);
}

static void
rec_menu (VibeosMenu *menu, gpointer data)
{
  vibeos_menu_append (menu, _("Open the folder"), open_folder, NULL);
}

GtkWidget *
obd_record_new (void)
{
  Rec *r = g_new0 (Rec, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *top = vibeos_card_list_new ();
  VibeosTopBar *bar;

  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (top), 8, 0);
  r->state = vibeos_list_row_new ("", _("A row of the sensors' values twice a second, in a CSV file"));
  vibeos_list_row_set_icon (VIBEOS_LIST_ROW (r->state), "obd-fa-floppy-disk-symbolic");
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (r->state), FALSE);
  r->button = obd_filled_button_new (_("Record"));
  g_signal_connect (r->button, "clicked", G_CALLBACK (on_record), r);
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (r->state), r->button);
  vibeos_card_list_append (VIBEOS_CARD_LIST (top), r->state);
  r->sensors = vibeos_list_row_new (_("Sensors to record"), NULL);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (r->sensors));
  g_signal_connect (r->sensors, "clicked", G_CALLBACK (on_sensors), r);
  vibeos_card_list_append (VIBEOS_CARD_LIST (top), r->sensors);
  gtk_box_append (GTK_BOX (box), top);
  r->list = vibeos_card_list_new ();
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (r->list), 0, 16);
  gtk_box_append (GTK_BOX (box), r->list);

  r->page = obd_page_new (_("Recording"), vibeos_clamp_new (box, 900), TRUE, &bar);
  obd_add_menu (bar, rec_menu, r);
  g_object_set_data_full (G_OBJECT (r->page), "obd-rec", r, (GDestroyNotify) rec_free);
  g_signal_connect (r->page, "map", G_CALLBACK (on_map), r);
  g_signal_connect (r->page, "unmap", G_CALLBACK (on_unmap), r);
  rec_show_state (r);
  return r->page;
}
