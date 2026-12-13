/* Touch selection in a page: the two handles at a selection's ends and the Cut / Copy / Paste / Select all bar.
 *
 * WebKitGTK gives a finger no way to select text. select.js (the page's side, in a world of its own) selects the word
 * a finger is held on and posts where the selection's ends are; here the handles are drawn there, over the view, and
 * the bar above the selection. A handle dragged goes back to the script as the point it is at, and the script moves
 * that end of the selection. The commands are WebKit's own editing commands. */
#include "nb.h"
#include "nb-widgets.h"

#include <json-glib/json-glib.h>
#include <math.h>
#include <vibeos.h>

#define WORLD       "nbsel"
#define HANDLE      22        /* the handle's disc, px */
#define HANDLE_PAD  12        /* the finger's room around it */
#define BAR_H       52        /* the bar's height (its buttons are measured only once on screen) */
#define BAR_GAP     12        /* between the selection and the bar */
#define BAR_SHOW_MS 220       /* the bar comes back this long after the selection stopped moving */
#define SLIDE_SLOP  10          /* view px a held finger moves before it is a slide */
#define RECENT_US   (1500 * G_TIME_SPAN_MILLISECOND)

typedef struct {
  NbTab     *tab;
  GtkWidget *start, *end, *bar;
  GtkWidget *cut, *copy, *paste, *all;
  gboolean   has, editable, caret, dragging;
  double     f;                         /* view px per CSS px */
  double     ax, ay, ah, bx, by, bh;    /* the selection's start and end, view px (y the line's top, h its height) */
  guint      bar_id;
  gint64     last;                      /* when a selection was last there (monotonic) */
  /* a finger held on text, then sliding: the hold sets the pointer, the slide selects */
  gboolean   armed, slid;
  gint64     press;                     /* when the page said a finger was held on its text */
  double     tx0, ty0;                  /* where the touch came down, view px */
  GdkEventSequence *seq;
} Sel;

static void
sel_free (gpointer data)
{
  Sel *s = data;

  if (s->bar_id)
    g_source_remove (s->bar_id);
  g_free (s);
}

static void schedule_bar (Sel *s);

static void
run_script (NbTab *t, const char *script)
{
  if (t->view)
    webkit_web_view_evaluate_javascript (t->view, script, -1, WORLD, NULL, NULL, NULL, NULL);
}

/* ---- the handles ---- */

typedef struct { Sel *sel; gboolean first; double x0, y0; } Grab;

static void
on_grab_begin (GtkGestureDrag *drag, double x, double y, gpointer data)
{
  Grab *g = data;
  Sel *s = g->sel;

  gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
  s->dragging = TRUE;
  gtk_widget_set_visible (s->bar, FALSE);
  /* the finger's line: the middle of the selection's line at this end, not under the handle */
  g->x0 = g->first ? s->ax : s->bx;
  g->y0 = (g->first ? s->ay + s->ah / 2 : s->by + s->bh / 2);
  run_script (s->tab, g->first ? "__nbsel.begin('a')" : "__nbsel.begin('b')");
}

static void
on_grab_update (GtkGestureDrag *drag, double dx, double dy, gpointer data)
{
  Grab *g = data;
  Sel *s = g->sel;
  g_autofree char *js = NULL;
  char xs[G_ASCII_DTOSTR_BUF_SIZE], ys[G_ASCII_DTOSTR_BUF_SIZE];

  if (s->f <= 0)
    return;
  g_ascii_dtostr (xs, sizeof xs, (g->x0 + dx) / s->f);
  g_ascii_dtostr (ys, sizeof ys, (g->y0 + dy) / s->f);
  js = g_strdup_printf ("__nbsel.drag(%s,%s)", xs, ys);
  run_script (s->tab, js);
}

static void
on_grab_end (GtkGestureDrag *drag, double dx, double dy, gpointer data)
{
  Grab *g = data;

  g->sel->dragging = FALSE;
  run_script (g->sel->tab, "__nbsel.end()");
  schedule_bar (g->sel);
}

/* a handle's picture, the library's, in the theme's colour: the file is a symbolic icon (black), so its path gets a
 * fill. Drawn at 4 times its size, for the screen's sharpness. */
static GdkTexture *
handle_texture (gboolean first)
{
  const char *path = first ? "/vibeos/libvibeos/handles/text-handle-start-symbolic.svg"
                           : "/vibeos/libvibeos/handles/text-handle-end-symbolic.svg";
  g_autoptr (GBytes) bytes = g_resources_lookup_data (path, G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  GdkRGBA c = vibeos_color (VIBEOS_PRIMARY);
  g_autofree char *svg = NULL, *fill = NULL, *joined = NULL;
  g_auto (GStrv) parts = NULL;
  g_autoptr (GInputStream) stream = NULL;
  g_autoptr (GdkPixbuf) pixbuf = NULL;

  if (!bytes)
    return NULL;
  svg = g_strndup (g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes));
  fill = g_strdup_printf ("<path fill=\"#%02x%02x%02x\" ", (int) lround (c.red * 255), (int) lround (c.green * 255),
                          (int) lround (c.blue * 255));
  parts = g_strsplit (svg, "<path ", -1);
  joined = g_strjoinv (fill, parts);
  stream = g_memory_input_stream_new_from_data (g_strdup (joined), -1, g_free);
  pixbuf = gdk_pixbuf_new_from_stream_at_scale (stream, 4 * HANDLE, 4 * HANDLE, TRUE, NULL, NULL);
  return pixbuf ? gdk_texture_new_for_pixbuf (pixbuf) : NULL;
}

static GtkWidget *
handle_new (Sel *s, gboolean first)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *image = gtk_image_new ();
  GtkGesture *drag = gtk_gesture_drag_new ();
  Grab *g = g_new0 (Grab, 1);

  g->sel = s;
  g->first = first;
  gtk_widget_add_css_class (box, "nb-sel-handle");
  gtk_widget_add_css_class (image, first ? "nb-sel-handle-start" : "nb-sel-handle-end");
  gtk_image_set_pixel_size (GTK_IMAGE (image), HANDLE);
  gtk_widget_set_margin_start (image, HANDLE_PAD);
  gtk_widget_set_margin_end (image, HANDLE_PAD);
  gtk_widget_set_margin_top (image, HANDLE_PAD);
  gtk_widget_set_margin_bottom (image, HANDLE_PAD);
  gtk_box_append (GTK_BOX (box), image);
  gtk_widget_set_halign (box, GTK_ALIGN_START);
  gtk_widget_set_valign (box, GTK_ALIGN_START);
  g_signal_connect_data (drag, "drag-begin", G_CALLBACK (on_grab_begin), g, (GClosureNotify) g_free, 0);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_grab_update), g);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_grab_end), g);
  gtk_widget_add_controller (box, GTK_EVENT_CONTROLLER (drag));
  gtk_widget_set_visible (box, FALSE);
  return box;
}

/* the colour may have changed (dark mode) since: the pictures again for each new selection */
static void
refresh_handles (Sel *s)
{
  for (int i = 0; i < 2; i++) {
    GtkWidget *box = i ? s->end : s->start;
    GtkWidget *image = gtk_widget_get_first_child (box);
    g_autoptr (GdkTexture) texture = handle_texture (i == 0);

    if (texture)
      gtk_image_set_from_paintable (GTK_IMAGE (image), GDK_PAINTABLE (texture));
  }
}

/* ---- the bar ---- */

static void
command (Sel *s, const char *what, gboolean copied)
{
  if (!s->tab->view)
    return;
  webkit_web_view_execute_editing_command (s->tab->view, what);
  gtk_widget_set_visible (s->bar, FALSE);
  if (copied)
    nb_toast_show (GTK_WIDGET (s->tab->view), _("Copied"));
}

static void on_cut (VibeosPressable *b, Sel *s)   { command (s, WEBKIT_EDITING_COMMAND_CUT, FALSE); }
static void on_copy (VibeosPressable *b, Sel *s)  { command (s, WEBKIT_EDITING_COMMAND_COPY, TRUE); }
static void on_paste (VibeosPressable *b, Sel *s) { command (s, WEBKIT_EDITING_COMMAND_PASTE, FALSE); }
static void on_all (VibeosPressable *b, Sel *s)   { command (s, WEBKIT_EDITING_COMMAND_SELECT_ALL, FALSE); }

static GtkWidget *
bar_button (Sel *s, const char *label, GCallback cb)
{
  GtkWidget *button = vibeos_pressable_new (nb_label (label, 14, "nb-selbar-text", FALSE));

  gtk_widget_add_css_class (button, "nb-selbar-button");
  gtk_widget_set_focusable (button, FALSE);
  gtk_widget_set_focus_on_click (button, FALSE);
  g_signal_connect (button, "clicked", cb, s);
  return button;
}

static void
place_bar (Sel *s)
{
  GtkWidget *overlay = s->tab->view_overlay;
  int vw = gtk_widget_get_width (overlay), minimum, natural, left, top;
  gboolean can_paste = FALSE;

  if (s->editable) {
    GdkClipboard *clipboard = gtk_widget_get_clipboard (overlay);
    can_paste = gdk_content_formats_contain_gtype (gdk_clipboard_get_formats (clipboard), G_TYPE_STRING);
  }
  gtk_widget_set_visible (s->cut, s->editable && !s->caret);
  gtk_widget_set_visible (s->copy, !s->caret);
  gtk_widget_set_visible (s->all, TRUE);
  gtk_widget_set_visible (s->paste, can_paste);
  /* a hidden widget measures 0, and the margin of the last placement counts in the width */
  gtk_widget_set_margin_start (s->bar, 0);
  gtk_widget_set_margin_top (s->bar, 0);
  gtk_widget_set_visible (s->bar, TRUE);
  gtk_widget_measure (s->bar, GTK_ORIENTATION_HORIZONTAL, -1, &minimum, &natural, NULL, NULL);
  left = (int) ((s->ax + s->bx) / 2 - natural / 2.0);
  left = CLAMP (left, 8, MAX (8, vw - natural - 8));
  top = (int) (s->ay - BAR_H - BAR_GAP);
  if (top < 8)            /* no room above the selection: below it, past the handle */
    top = (int) (s->by + s->bh + HANDLE + HANDLE_PAD + BAR_GAP);
  top = CLAMP (top, 8, MAX (8, gtk_widget_get_height (overlay) - BAR_H - 8));
  gtk_widget_set_margin_start (s->bar, left);
  gtk_widget_set_margin_top (s->bar, top);
}

static gboolean
show_bar (gpointer data)
{
  Sel *s = data;

  s->bar_id = 0;
  /* a selection scrolled out of the page has no bar (and its handles are hidden by put_handle) */
  if (s->has && !s->dragging && s->by + s->bh >= 0 && s->ay <= gtk_widget_get_height (s->tab->view_overlay)) {
    place_bar (s);
    gtk_widget_set_visible (s->bar, TRUE);
  }
  return G_SOURCE_REMOVE;
}

/* ---- the finger's slide after a hold ---- */

/* The touch is watched with a legacy controller in the capture phase: a gesture would be cancelled by WebKit's own
 * long press, which claims the sequence, while a controller that only looks at the events is not. */
static gboolean
touch_xy (Sel *s, GdkEvent *event, double *x, double *y)
{
  GtkWidget *overlay = s->tab->view_overlay;
  GtkNative *native = gtk_widget_get_native (overlay);
  double sx, sy, ex, ey;
  graphene_point_t p;

  if (!native || !gdk_event_get_position (event, &ex, &ey))
    return FALSE;
  gtk_native_get_surface_transform (native, &sx, &sy);
  if (!gtk_widget_compute_point (GTK_WIDGET (native), overlay, &GRAPHENE_POINT_INIT (ex - sx, ey - sy), &p))
    return FALSE;
  *x = p.x;
  *y = p.y;
  return TRUE;
}

static void
slide_end (Sel *s)
{
  if (s->slid) {
    s->dragging = FALSE;
    run_script (s->tab, "__nbsel.end()");
    schedule_bar (s);
  }
  s->armed = s->slid = FALSE;
  s->seq = NULL;
}

static gboolean
on_touch (GtkEventControllerLegacy *c, GdkEvent *event, gpointer data)
{
  Sel *s = data;
  GdkEventType type = gdk_event_get_event_type (event);
  double x, y;

  if (type != GDK_TOUCH_BEGIN && type != GDK_TOUCH_UPDATE && type != GDK_TOUCH_END && type != GDK_TOUCH_CANCEL)
    return GDK_EVENT_PROPAGATE;
  if (type == GDK_TOUCH_BEGIN) {
    if (s->seq)                 /* a second finger */
      return GDK_EVENT_PROPAGATE;
    s->seq = gdk_event_get_event_sequence (event);
    s->armed = s->slid = FALSE;
    if (touch_xy (s, event, &x, &y)) {
      s->tx0 = x;
      s->ty0 = y;
    }
    return GDK_EVENT_PROPAGATE;
  }
  if (gdk_event_get_event_sequence (event) != s->seq)
    return GDK_EVENT_PROPAGATE;
  if (type == GDK_TOUCH_END || type == GDK_TOUCH_CANCEL) {
    slide_end (s);
    return GDK_EVENT_PROPAGATE;
  }
  if (!s->armed || !touch_xy (s, event, &x, &y))
    return GDK_EVENT_PROPAGATE;
  if (!s->slid) {
    if (hypot (x - s->tx0, y - s->ty0) < SLIDE_SLOP)
      return GDK_EVENT_PROPAGATE;
    s->slid = TRUE;
    s->dragging = TRUE;
    gtk_widget_set_visible (s->bar, FALSE);
    g_clear_handle_id (&s->bar_id, g_source_remove);
  }
  char xs[G_ASCII_DTOSTR_BUF_SIZE], ys[G_ASCII_DTOSTR_BUF_SIZE];
  g_autofree char *js = NULL;

  g_ascii_dtostr (xs, sizeof xs, x / s->f);
  g_ascii_dtostr (ys, sizeof ys, y / s->f);
  js = g_strdup_printf ("__nbsel.slide(%s,%s)", xs, ys);
  run_script (s->tab, js);
  return GDK_EVENT_PROPAGATE;
}

/* the bar comes back a moment after a drag or a slide has ended */
static void
schedule_bar (Sel *s)
{
  g_clear_handle_id (&s->bar_id, g_source_remove);
  s->bar_id = g_timeout_add (BAR_SHOW_MS, show_bar, s);
}

/* ---- what the page says ---- */

static Sel *
sel_for (NbTab *t)
{
  Sel *s = g_object_get_data (G_OBJECT (t->view_overlay), "nb-select");

  if (s)
    return s;
  s = g_new0 (Sel, 1);
  s->tab = t;
  s->start = handle_new (s, TRUE);
  s->end = handle_new (s, FALSE);
  refresh_handles (s);
  s->bar = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (s->bar, "nb-selbar");
  gtk_widget_set_halign (s->bar, GTK_ALIGN_START);
  gtk_widget_set_valign (s->bar, GTK_ALIGN_START);
  s->cut = bar_button (s, _("Cut"), G_CALLBACK (on_cut));
  s->copy = bar_button (s, _("Copy"), G_CALLBACK (on_copy));
  s->paste = bar_button (s, _("Paste"), G_CALLBACK (on_paste));
  s->all = bar_button (s, _("Select all"), G_CALLBACK (on_all));
  gtk_box_append (GTK_BOX (s->bar), s->cut);
  gtk_box_append (GTK_BOX (s->bar), s->copy);
  gtk_box_append (GTK_BOX (s->bar), s->paste);
  gtk_box_append (GTK_BOX (s->bar), s->all);
  gtk_widget_set_visible (s->bar, FALSE);
  {
    GtkEventController *watch = gtk_event_controller_legacy_new ();

    gtk_event_controller_set_propagation_phase (watch, GTK_PHASE_CAPTURE);
    g_signal_connect (watch, "event", G_CALLBACK (on_touch), s);
    gtk_widget_add_controller (t->view_overlay, watch);
  }
  gtk_overlay_add_overlay (GTK_OVERLAY (t->view_overlay), s->start);
  gtk_overlay_add_overlay (GTK_OVERLAY (t->view_overlay), s->end);
  gtk_overlay_add_overlay (GTK_OVERLAY (t->view_overlay), s->bar);
  g_object_set_data_full (G_OBJECT (t->view_overlay), "nb-select", s, sel_free);
  return s;
}

static double
number (JsonObject *o, const char *name)
{
  return json_object_has_member (o, name) ? json_object_get_double_member (o, name) : 0;
}

static void
put_handle (Sel *s, GtkWidget *handle, double x, double y, gboolean first)
{
  int view_h = gtk_widget_get_height (s->tab->view_overlay);
  gboolean inside = y >= -4 && y <= view_h;

  gtk_widget_set_visible (handle, s->has && inside);
  /* the start handle's square corner at the selection's start (the disc hangs down-left of it), the end handle's
   * at its end (down-right) */
  gtk_widget_set_margin_start (handle, (int) lround (first ? x - HANDLE - HANDLE_PAD : x - HANDLE_PAD));
  gtk_widget_set_margin_top (handle, (int) lround (y - HANDLE_PAD));
}

static void
apply (Sel *s, JsonObject *o)
{
  gboolean had = s->has, moved;
  double ax = s->ax, ay = s->ay, bx = s->bx, by = s->by;
  GtkWidget *view = GTK_WIDGET (s->tab->view);
  double vw = number (o, "vw");

  s->has = json_object_get_boolean_member_with_default (o, "has", FALSE);
  if (!s->has) {
    s->dragging = FALSE;
    gtk_widget_set_visible (s->start, FALSE);
    gtk_widget_set_visible (s->end, FALSE);
    gtk_widget_set_visible (s->bar, FALSE);
    if (s->bar_id)
      g_clear_handle_id (&s->bar_id, g_source_remove);
    return;
  }
  s->last = g_get_monotonic_time ();
  s->editable = json_object_get_boolean_member_with_default (o, "editable", FALSE);
  s->caret = json_object_get_boolean_member_with_default (o, "caret", FALSE);
  s->f = vw > 0 ? gtk_widget_get_width (view) / vw : 1;
  if (json_object_has_member (o, "a") && json_object_has_member (o, "b")) {
    JsonObject *a = json_object_get_object_member (o, "a"), *b = json_object_get_object_member (o, "b");

    s->ax = number (a, "x") * s->f;
    s->ay = number (a, "y") * s->f;
    s->ah = number (a, "h") * s->f;
    s->bx = number (b, "x") * s->f;
    s->by = number (b, "y") * s->f;
    s->bh = number (b, "h") * s->f;
  }
  put_handle (s, s->start, s->ax, s->ay + s->ah, TRUE);
  put_handle (s, s->end, s->bx, s->by + s->bh, FALSE);
  if (s->caret) {
    gtk_widget_set_visible (s->start, FALSE);
    gtk_widget_set_visible (s->end, FALSE);
  }
  if (s->dragging)
    return;
  /* the bar comes at once for a new selection, and again once a moved one (a scroll) has settled */
  moved = !had || fabs (ax - s->ax) > 0.5 || fabs (ay - s->ay) > 0.5 || fabs (bx - s->bx) > 0.5 || fabs (by - s->by) > 0.5;
  if (!had) {
    refresh_handles (s);
    g_clear_handle_id (&s->bar_id, g_source_remove);
    show_bar (s);
  } else if (moved) {
    gtk_widget_set_visible (s->bar, FALSE);
    g_clear_handle_id (&s->bar_id, g_source_remove);
    s->bar_id = g_timeout_add (BAR_SHOW_MS, show_bar, s);
  }
}

static void
on_message (WebKitUserContentManager *ucm, JSCValue *value, gpointer data)
{
  /* the script's messages do not say which view sent them (one content manager serves every tab), but only the
   * tab shown takes touches */
  NbTab *t = nb->last_active;
  g_autofree char *text = NULL;
  g_autoptr (JsonParser) parser = NULL;
  JsonNode *root;

  if (!t || !nb_tab_is_shown (t) || !t->view || !t->view_overlay || !jsc_value_is_string (value))
    return;
  text = jsc_value_to_string (value);
  parser = json_parser_new ();
  if (!json_parser_load_from_data (parser, text, -1, NULL) || !(root = json_parser_get_root (parser)) ||
      !JSON_NODE_HOLDS_OBJECT (root))
    return;
  {
    JsonObject *o = json_node_get_object (root);
    Sel *s = sel_for (t);

    if (g_strcmp0 (json_object_get_string_member_with_default (o, "t", ""), "press") == 0) {
      double vw = number (o, "vw");

      /* a finger held on text: the pointer is set; what it slides over from here is selected */
      s->press = g_get_monotonic_time ();
      s->armed = TRUE;
      s->f = vw > 0 ? gtk_widget_get_width (GTK_WIDGET (t->view)) / vw : 1;
      return;
    }
    apply (s, o);
  }
}

gboolean
nb_select_recent (NbTab *t)
{
  Sel *s = t && t->view_overlay ? g_object_get_data (G_OBJECT (t->view_overlay), "nb-select") : NULL;

  return s && ((s->has && g_get_monotonic_time () - s->last < RECENT_US) ||
               (s->press && g_get_monotonic_time () - s->press < RECENT_US));
}

/* the page changed (a load, a tab left): what was selected is gone */
void
nb_select_reset (NbTab *t)
{
  Sel *s = t && t->view_overlay ? g_object_get_data (G_OBJECT (t->view_overlay), "nb-select") : NULL;

  if (!s || !s->has)
    return;
  s->has = s->dragging = FALSE;
  g_clear_handle_id (&s->bar_id, g_source_remove);
  gtk_widget_set_visible (s->start, FALSE);
  gtk_widget_set_visible (s->end, FALSE);
  gtk_widget_set_visible (s->bar, FALSE);
}

void
nb_select_setup (void)
{
  g_autoptr (GBytes) bytes = g_resources_lookup_data ("/vibeos/Browser/select.js", G_RESOURCE_LOOKUP_FLAGS_NONE, NULL);
  g_autofree char *script = NULL;
  WebKitUserScript *s;

  if (!bytes)
    return;
  script = g_strndup (g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes));
  g_signal_connect (nb->ucm, "script-message-received::nbSel", G_CALLBACK (on_message), NULL);
  webkit_user_content_manager_register_script_message_handler (nb->ucm, "nbSel", WORLD);
  s = webkit_user_script_new_for_world (script, WEBKIT_USER_CONTENT_INJECT_TOP_FRAME,
                                        WEBKIT_USER_SCRIPT_INJECT_AT_DOCUMENT_START, WORLD, NULL, NULL);
  webkit_user_content_manager_add_script (nb->ucm, s);
  webkit_user_script_unref (s);
}
