/* What the screens share (obd-ui.h) */
#include "obd-ui.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>

ObdApp *obd;

/* the label's own capture-phase controller, which runs before its selection's gestures (bubble phase) see the event */
static gboolean
on_label_input (GtkEventControllerLegacy *legacy, GdkEvent *event, GtkWidget *label)
{
  GdkEventType type = gdk_event_get_event_type (event);

  if (type == GDK_TOUCH_BEGIN && gtk_label_get_selectable (GTK_LABEL (label)))
    gtk_label_set_selectable (GTK_LABEL (label), FALSE);
  else if (type == GDK_BUTTON_PRESS && !gtk_label_get_selectable (GTK_LABEL (label)))
    gtk_label_set_selectable (GTK_LABEL (label), TRUE);
  return GDK_EVENT_PROPAGATE;
}

static void
on_label_long_press (GtkGestureLongPress *press, double x, double y, GtkWidget *label)
{
  gdk_clipboard_set_text (gtk_widget_get_clipboard (label), gtk_label_get_text (GTK_LABEL (label)));
  obd_toast (_("Copied"));
}

void
obd_copyable_label (GtkWidget *label)
{
  GtkEventController *input = gtk_event_controller_legacy_new ();
  GtkGesture *press = gtk_gesture_long_press_new ();

  gtk_label_set_selectable (GTK_LABEL (label), FALSE);
  gtk_event_controller_set_propagation_phase (input, GTK_PHASE_CAPTURE);
  g_signal_connect (input, "event", G_CALLBACK (on_label_input), label);
  gtk_widget_add_controller (label, input);
  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (press), TRUE);
  g_signal_connect (press, "pressed", G_CALLBACK (on_label_long_press), label);
  gtk_widget_add_controller (label, GTK_EVENT_CONTROLLER (press));
}

static void
on_log_long_press (GtkGestureLongPress *press, double x, double y, GtkWidget *view)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter start, end;
  g_autofree char *text = NULL;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  text = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
  if (!*text)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (view), text);
  obd_toast (_("Copied"));
}

void
obd_copyable_log (GtkWidget *scroller, GtkWidget *view)
{
  GtkGesture *press = gtk_gesture_long_press_new ();

  gtk_widget_set_can_target (view, FALSE);
  gtk_gesture_single_set_touch_only (GTK_GESTURE_SINGLE (press), TRUE);
  g_signal_connect (press, "pressed", G_CALLBACK (on_log_long_press), view);
  gtk_widget_add_controller (scroller, GTK_EVENT_CONTROLLER (press));
}

void
obd_toast (const char *text)
{
  if (obd && obd->snackbar)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (obd->snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_LONG);
}

void
obd_push (GtkWidget *page)
{
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (obd->stack), page);
}

void
obd_pop (void)
{
  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (obd->stack));
}

static void
on_back (VibeosTopBar *bar, gpointer data)
{
  obd_pop ();
}

GtkWidget *
obd_page_new (const char *title, GtkWidget *content, gboolean scroll, VibeosTopBar **bar_out)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new (title);

  gtk_widget_add_css_class (page, "obd-page");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect (bar, "back", G_CALLBACK (on_back), NULL);
  gtk_box_append (GTK_BOX (page), bar);
  if (scroll) {
    GtkWidget *scroller = spongy_scroll_view_new ();
    spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), content);
    gtk_widget_set_vexpand (scroller, TRUE);
    gtk_box_append (GTK_BOX (page), scroller);
    g_object_set_data (G_OBJECT (page), "obd-scroller", scroller);
  } else {
    gtk_widget_set_vexpand (content, TRUE);
    gtk_box_append (GTK_BOX (page), content);
  }
  g_object_set_data (G_OBJECT (page), "obd-bar", bar);
  if (bar_out)
    *bar_out = VIBEOS_TOP_BAR (bar);
  return page;
}

GtkWidget *
obd_page_scroller (GtkWidget *page)
{
  return g_object_get_data (G_OBJECT (page), "obd-scroller");
}

/* ---- the ⋮ and About ---- */

static const VibeosAboutSection about_credits[] = {
  /* TRANSLATORS: keep the links' markup as it is */
  { "SAE J1979", N_("The sensors' formulas, the trouble codes' structure and the tests' units follow the public "
                    "descriptions of SAE J1979 (ISO 15031-5).") },
  /* TRANSLATORS: keep the links' markup as it is */
  { "OBDex", N_("The generic trouble codes' titles and descriptions, in English and German, are from "
                "<a href=\"https://github.com/foerbsnavi/OBDex\">OBDex</a> (commit 9ba1ffa0), the open database of "
                "generic OBD-II codes, dedicated to the public domain under CC0 1.0. The words for the other codes "
                "are the app's own.") },
  { NULL }
};

static const VibeosAboutSection about_legal[] = {
  /* TRANSLATORS: keep the links' markup as it is */
  { "Font Awesome", N_("The icons are <a href=\"https://fontawesome.com\">Font Awesome Free</a> 7.0.0 by Fonticons, "
                       "Inc., under the Creative Commons Attribution 4.0 licence.") },
  { NULL }
};

static const VibeosAboutInfo about = {
  .name = N_("OBD2"), .icon_name = "vibeos.Obd2", .credits = about_credits, .legal = about_legal,
};

void
obd_show_about (GtkWidget *from)
{
  vibeos_about_present (from, &about);
}

typedef struct {
  ObdMenuFill fill;
  gpointer    data;
} Menu;

static void
on_more (GtkWidget *button, Menu *m)
{
  VibeosMenu *menu = vibeos_menu_new ();

  if (m->fill)
    m->fill (menu, m->data);
  vibeos_menu_append_about (menu, &about);
  vibeos_menu_present (menu, button);
}

GtkWidget *
obd_add_menu (VibeosTopBar *bar, ObdMenuFill fill, gpointer data)
{
  GtkWidget *button = vibeos_top_bar_add_action (bar, "vibeos-more-symbolic");
  Menu *m = g_new0 (Menu, 1);

  m->fill = fill;
  m->data = data;
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect_data (button, "clicked", G_CALLBACK (on_more), m, (GClosureNotify) (void (*) (void)) g_free, 0);
  return button;
}

void
obd_fa_button (GtkWidget *button)
{
  gtk_image_set_pixel_size (GTK_IMAGE (vibeos_pressable_get_child (VIBEOS_PRESSABLE (button))), OBD_FA_BUTTON_SIZE);
}

GtkWidget *
obd_add_action (VibeosTopBar *bar, const char *icon, const char *label, GCallback callback, gpointer data)
{
  GtkWidget *button = vibeos_top_bar_add_action (bar, icon);

  obd_fa_button (button);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (button, label);
  g_signal_connect (button, "clicked", callback, data);
  return button;
}

/* ---- the sensors a page reads ---- */

static void
watch_all (GtkWidget *page, gboolean on)
{
  GArray *ids = g_object_get_data (G_OBJECT (page), "obd-watch");

  for (guint i = 0; ids && i < ids->len; i++) {
    if (on)
      obd_session_watch (obd->session, g_array_index (ids, guint32, i));
    else
      obd_session_unwatch (obd->session, g_array_index (ids, guint32, i));
  }
}

static void on_map (GtkWidget *page) { watch_all (page, TRUE); }
static void on_unmap (GtkWidget *page) { watch_all (page, FALSE); }

static GArray *
page_ids (GtkWidget *page)
{
  GArray *ids = g_object_get_data (G_OBJECT (page), "obd-watch");

  if (!ids) {
    ids = g_array_new (FALSE, FALSE, sizeof (guint32));
    g_object_set_data_full (G_OBJECT (page), "obd-watch", ids, (GDestroyNotify) g_array_unref);
    g_signal_connect (page, "map", G_CALLBACK (on_map), NULL);
    g_signal_connect (page, "unmap", G_CALLBACK (on_unmap), NULL);
  }
  return ids;
}

void
obd_page_watch (GtkWidget *page, guint32 id)
{
  GArray *ids = page_ids (page);

  for (guint i = 0; i < ids->len; i++)
    if (g_array_index (ids, guint32, i) == id)
      return;
  g_array_append_val (ids, id);
  if (gtk_widget_get_mapped (page))
    obd_session_watch (obd->session, id);
}

void
obd_page_unwatch (GtkWidget *page, guint32 id)
{
  GArray *ids = page_ids (page);

  for (guint i = 0; i < ids->len; i++)
    if (g_array_index (ids, guint32, i) == id) {
      g_array_remove_index (ids, i);
      if (gtk_widget_get_mapped (page))
        obd_session_unwatch (obd->session, id);
      return;
    }
}

void
obd_page_unwatch_all (GtkWidget *page)
{
  GArray *ids = page_ids (page);

  if (gtk_widget_get_mapped (page))
    watch_all (page, FALSE);
  g_array_set_size (ids, 0);
}

/* ---- values ---- */

char *
obd_format (const ObdSensor *s, double value, const char **unit)
{
  ObdUnits *u = obd_units_get ();

  if (unit)
    *unit = s ? obd_units_symbol (u, s->quantity) : "";
  if (!s)
    return g_strdup ("—");
  if (s->quantity == OBD_Q_SECONDS && isfinite (value) && value >= 60) {
    int t = (int) value;
    if (unit)
      *unit = "";
    return t >= 3600 ? g_strdup_printf ("%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60)
                     : g_strdup_printf ("%d:%02d", t / 60, t % 60);
  }
  return obd_units_format (u, s->quantity, value, s->digits);
}

char *
obd_format_now (guint32 id, const char **unit)
{
  const ObdSensor *s = obd_sensor_find (id);

  if (s && s->quantity == OBD_Q_TEXT) {
    char *text = obd_session_text (obd->session, id);
    if (unit)
      *unit = "";
    return text ? text : g_strdup ("—");
  }
  return obd_format (s, obd_session_value (obd->session, id), unit);
}

char *
obd_ecu_name (guint32 ecu)
{
  switch (ecu) {
  case 0x7e8: case 0x18daf110: case 0x10:
    return g_strdup (_("Engine"));
  case 0x7e9: case 0x18daf118: case 0x18:
    return g_strdup (_("Transmission"));
  case 0:
    return g_strdup (_("Control unit"));
  default:
    return g_strdup_printf (_("Control unit %X"), ecu);
  }
}

/* ---- widgets ---- */

GtkWidget *
obd_label_new (const char *text, const char *classes)
{
  GtkWidget *label = gtk_label_new (text);
  g_auto (GStrv) list = g_strsplit (classes ? classes : "", " ", -1);

  for (int i = 0; list[i]; i++)
    if (*list[i])
      gtk_widget_add_css_class (label, list[i]);
  gtk_label_set_wrap (GTK_LABEL (label), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
  return label;
}

GtkWidget *
obd_empty_new (const char *icon, const char *title, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *t = obd_label_new (title, "vibeos-title-large"), *l = text ? obd_label_new (text, "obd-empty-text") : NULL;

  gtk_widget_add_css_class (box, "obd-empty");
  gtk_image_set_pixel_size (GTK_IMAGE (image), 56);
  gtk_widget_add_css_class (image, "obd-empty-icon");
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (box, TRUE);
  gtk_label_set_justify (GTK_LABEL (t), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), t);
  if (l) {
    gtk_label_set_justify (GTK_LABEL (l), GTK_JUSTIFY_CENTER);
    gtk_box_append (GTK_BOX (box), l);
  }
  return box;
}

static GtkWidget *
button_new (const char *label, const char *css, VibeosColor fill)
{
  GtkWidget *text = gtk_label_new (label);
  GtkWidget *button = vibeos_pressable_new (text);

  gtk_widget_add_css_class (button, "obd-button");
  gtk_widget_add_css_class (button, css);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, 20);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (button), fill, FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  return button;
}

GtkWidget *
obd_filled_button_new (const char *label)
{
  return button_new (label, "obd-filled", VIBEOS_PRIMARY);
}

GtkWidget *
obd_tonal_button_new (const char *label)
{
  return button_new (label, "obd-tonal", VIBEOS_SECONDARY_CONTAINER);
}

/* ---- the connection ---- */

gboolean
obd_connected (void)
{
  return obd_session_get_state (obd->session) == OBD_STATE_CONNECTED;
}

static void
on_need (VibeosDialog *dialog, int response, gpointer data)
{
  if (response == 1)
    obd_connect (FALSE);
  else if (response == 2)
    obd_connect (TRUE);
}

gboolean
obd_need_connection (void)
{
  VibeosDialog *d;

  if (obd_connected ())
    return TRUE;
  d = vibeos_dialog_new (_("Not connected"));
  vibeos_dialog_set_message (d, _("This reads the car through the adapter. Connect to it first, or try the demo."));
  vibeos_dialog_add_button (d, _("Demo"), 2);
  vibeos_dialog_add_button (d, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _("Connect"), 1);
  g_signal_connect (d, "response", G_CALLBACK (on_need), NULL);
  vibeos_dialog_present (d, obd->window);
  return FALSE;
}

void
obd_save_trip (void)
{
  const ObdTrip *trip = obd_session_get_trip (obd->session);
  ObdCar *car = obd_store_car ();
  ObdCarSpec spec;

  /* the Demo's drives are not the car's */
  if (obd_session_is_demo (obd->session) || (trip->distance < 0.1 && trip->seconds < 60))
    return;
  obd_car_spec (car, &spec);
  obd_store_add_trip (trip, car->id, spec.fuel_price);
  obd_store_save ();
}

void
obd_update_inhibit (void)
{
  /* the screen stays on while connected (Settings), and the phone awake while it records */
  gboolean want = (obd_store_get ()->keep_screen_on && obd_session_get_state (obd->session) != OBD_STATE_DISCONNECTED)
                  || obd_recording_on ();

  if (want && obd->inhibit && obd->inhibit_recording != obd_recording_on ()) {
    gtk_application_uninhibit (obd->app, obd->inhibit);
    obd->inhibit = 0;
  }
  if (want && !obd->inhibit) {
    obd->inhibit_recording = obd_recording_on ();
    obd->inhibit = gtk_application_inhibit (obd->app, GTK_WINDOW (obd->window),
                                            GTK_APPLICATION_INHIBIT_IDLE |
                                              (obd->inhibit_recording ? GTK_APPLICATION_INHIBIT_SUSPEND : 0),
                                            obd->inhibit_recording ? _("Recording the car's data")
                                                                   : _("Showing the car's data"));
  } else if (!want && obd->inhibit) {
    gtk_application_uninhibit (obd->app, obd->inhibit);
    obd->inhibit = 0;
  }
}
