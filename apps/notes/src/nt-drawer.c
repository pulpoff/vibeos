/* The drawer and the rail (nt-drawer.h). The layer is Files' (fm-drawer.c): the scrim fills the window and the panel
 * slides by how open it is. */
#include "nt-drawer.h"
#include "nt-widgets.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define DRAWER_W        300
#define TOUCH_SLOP      8
#define SETTLE_BASE_MS  256
#define SETTLE_MAX_MS   600

struct _NtDrawer {
  NtApp *app;
  NtDrawerPicked picked;
  gpointer data;
  GtkWidget *layer, *scrim, *panel, *list;
  GtkWidget *rail, *rail_list;
  VibeosAnim *anim;
  double open, drag_from;
  NtView view;
  char *label;
};

/* a thin line between the groups */
static GtkWidget *
line_new (void)
{
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

  gtk_widget_add_css_class (line, "nt-drawer-line");
  return line;
}

/* ---- the layer --------------------------------------------------------------------------------------------------- */

#define NT_TYPE_DRAWER_LAYER (nt_drawer_layer_get_type ())
G_DECLARE_FINAL_TYPE (NtDrawerLayer, nt_drawer_layer, NT, DRAWER_LAYER, GtkWidget)

struct _NtDrawerLayer {
  GtkWidget parent;
  NtDrawer *drawer;
};

G_DEFINE_FINAL_TYPE (NtDrawerLayer, nt_drawer_layer, GTK_TYPE_WIDGET)

static void
nt_drawer_layer_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = 0;
}

static void
nt_drawer_layer_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  NtDrawer *drawer = NT_DRAWER_LAYER (widget)->drawer;
  /* a phone keeps a strip of the notes beside it, as Android's drawer does */
  int panel_w = MIN (DRAWER_W, width - 56);

  gtk_widget_allocate (drawer->scrim, width, height, -1, NULL);
  gtk_widget_allocate (drawer->panel, panel_w, height, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT ((float) round (-panel_w * (1 - drawer->open)),
                                                                            0)));
}

static void
nt_drawer_layer_dispose (GObject *object)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  G_OBJECT_CLASS (nt_drawer_layer_parent_class)->dispose (object);
}

static void
nt_drawer_layer_class_init (NtDrawerLayerClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = nt_drawer_layer_dispose;
  GTK_WIDGET_CLASS (klass)->measure = nt_drawer_layer_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = nt_drawer_layer_size_allocate;
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "nt-drawer");
  /* an open drawer is a dialog to the shell's back gesture, which then sends Escape */
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_DIALOG);
}

static void
nt_drawer_layer_init (NtDrawerLayer *self)
{
}

/* ---- opening and closing ----------------------------------------------------------------------------------------- */

static void
place (NtDrawer *drawer)
{
  gtk_widget_set_visible (drawer->layer, drawer->open > 0);
  gtk_widget_set_opacity (drawer->scrim, drawer->open);
  gtk_widget_queue_allocate (drawer->layer);
}

static void
on_anim (VibeosAnim *anim, double value, gpointer data)
{
  NtDrawer *drawer = data;

  drawer->open = value;
  place (drawer);
}

void
nt_drawer_open (NtDrawer *drawer, gboolean open)
{
  double to = open ? 1 : 0;
  double distance = fabs (to - drawer->open);

  if (distance <= 0 && !vibeos_anim_is_running (drawer->anim))
    return;
  if (open)
    {
      nt_drawer_refresh (drawer);
      gtk_widget_set_visible (drawer->layer, TRUE);
      gtk_widget_grab_focus (drawer->panel);
    }
  vibeos_anim_start (drawer->anim, drawer->open, to, (guint) MIN ((distance + 1) * SETTLE_BASE_MS, SETTLE_MAX_MS), 0,
                     SPONGY_DECELERATE_QUINT);
}

gboolean
nt_drawer_is_open (NtDrawer *drawer)
{
  return drawer->open > 0 && !(vibeos_anim_is_running (drawer->anim) && vibeos_anim_get_to (drawer->anim) == 0);
}

static void
on_scrim_pressed (GtkGestureClick *gesture, int n, double x, double y, NtDrawer *drawer)
{
  nt_drawer_open (drawer, FALSE);
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, NtDrawer *drawer)
{
  drawer->drag_from = drawer->open;
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, NtDrawer *drawer)
{
  GdkEventSequence *sequence = gtk_gesture_single_get_current_sequence (GTK_GESTURE_SINGLE (gesture));

  if (gtk_gesture_get_sequence_state (GTK_GESTURE (gesture), sequence) != GTK_EVENT_SEQUENCE_CLAIMED
      && (fabs (dx) < TOUCH_SLOP || fabs (dy) > fabs (dx)))
    return;
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  vibeos_anim_stop (drawer->anim);
  drawer->open = CLAMP (drawer->drag_from + dx / DRAWER_W, 0, 1);
  place (drawer);
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, NtDrawer *drawer)
{
  if (drawer->open > 0 && drawer->open < 1)
    nt_drawer_open (drawer, drawer->open > 0.5);
}

/* ---- the rows ---------------------------------------------------------------------------------------------------- */

typedef struct {
  NtDrawer *drawer;
  NtDrawerPick pick;
  NtView view;
  char *label;
} Target;

static void
target_free (gpointer data)
{
  Target *t = data;

  g_free (t->label);
  g_free (t);
}

static void
on_row (GtkWidget *row, NtDrawer *drawer)
{
  Target *t = g_object_get_data (G_OBJECT (row), "nt-target");

  drawer->picked (t->pick, t->view, t->label, drawer->data);
}

static gboolean
is_current (NtDrawer *drawer, NtDrawerPick pick, NtView view, const char *label)
{
  return pick == NT_DRAWER_VIEW && view == drawer->view && (view != NT_VIEW_LABEL || !g_strcmp0 (label, drawer->label));
}

static GtkWidget *
row_new (NtDrawer *drawer, const char *icon, const char *name, NtDrawerPick pick, NtView view, const char *label)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *text = nt_label_new (name, "nt-drawer-text", FALSE);
  GtkWidget *row = vibeos_pressable_new (box);
  Target *t = g_new0 (Target, 1);

  gtk_image_set_pixel_size (GTK_IMAGE (image), 20);
  gtk_widget_add_css_class (image, "nt-drawer-icon");
  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), text);
  gtk_widget_add_css_class (row, "nt-drawer-row");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 28);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  t->drawer = drawer;
  t->pick = pick;
  t->view = view;
  t->label = g_strdup (label);
  g_object_set_data_full (G_OBJECT (row), "nt-target", t, target_free);
  g_signal_connect (row, "clicked", G_CALLBACK (on_row), drawer);
  if (is_current (drawer, pick, view, label))
    {
      gtk_widget_add_css_class (row, "selected");
      gtk_accessible_update_state (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_STATE_SELECTED, TRUE, -1);
    }
  return row;
}

static void
on_edit_labels (GtkWidget *button, NtDrawer *drawer)
{
  drawer->picked (NT_DRAWER_EDIT_LABELS, drawer->view, NULL, drawer->data);
}

/* the rail's item: the icon in a pill, its name to a screen reader and as a tooltip */
static GtkWidget *
rail_item (NtDrawer *drawer, const char *icon, const char *name, NtDrawerPick pick, NtView view, const char *label)
{
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *item = vibeos_pressable_new (image);
  Target *t = g_new0 (Target, 1);

  gtk_image_set_pixel_size (GTK_IMAGE (image), 20);
  gtk_widget_add_css_class (item, "nt-rail-item");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (item), VIBEOS_RIPPLE_BOUNDED, 16);
  gtk_accessible_update_property (GTK_ACCESSIBLE (item), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  gtk_widget_set_tooltip_text (item, name);
  gtk_widget_set_halign (item, GTK_ALIGN_CENTER);
  t->drawer = drawer;
  t->pick = pick;
  t->view = view;
  t->label = g_strdup (label);
  g_object_set_data_full (G_OBJECT (item), "nt-target", t, target_free);
  g_signal_connect (item, "clicked", G_CALLBACK (on_row), drawer);
  if (is_current (drawer, pick, view, label))
    {
      gtk_widget_add_css_class (item, "selected");
      gtk_accessible_update_state (GTK_ACCESSIBLE (item), GTK_ACCESSIBLE_STATE_SELECTED, TRUE, -1);
    }
  return item;
}

static void
clear_box (GtkWidget *box)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (box)))
    gtk_box_remove (GTK_BOX (box), child);
}

void
nt_drawer_refresh (NtDrawer *drawer)
{
  GPtrArray *labels = nt_store_get_labels (drawer->app->store);
  GtkWidget *head, *edit;

  clear_box (drawer->list);
  gtk_box_append (GTK_BOX (drawer->list), nt_label_new (_ ("Notes"), "nt-drawer-title vibeos-top-bar-title", FALSE));
  gtk_box_append (GTK_BOX (drawer->list),
                  row_new (drawer, "nt-fa-lightbulb-symbolic", _ ("Notes"), NT_DRAWER_VIEW, NT_VIEW_NOTES, NULL));
  gtk_box_append (GTK_BOX (drawer->list),
                  row_new (drawer, "nt-fa-bell-symbolic", _ ("Reminders"), NT_DRAWER_VIEW, NT_VIEW_REMINDERS, NULL));
  gtk_box_append (GTK_BOX (drawer->list), line_new ());
  if (labels->len)
    {
      head = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (head, "nt-drawer-head");
      gtk_box_append (GTK_BOX (head), nt_label_new (_ ("Labels"), "nt-drawer-head-text", FALSE));
      gtk_widget_set_hexpand (gtk_widget_get_first_child (head), TRUE);
      edit = vibeos_text_button_new (_ ("Edit"));
      gtk_accessible_update_property (GTK_ACCESSIBLE (edit), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Edit labels"), -1);
      g_signal_connect (edit, "clicked", G_CALLBACK (on_edit_labels), drawer);
      gtk_box_append (GTK_BOX (head), edit);
      gtk_box_append (GTK_BOX (drawer->list), head);
    }
  for (guint i = 0; i < labels->len; i++)
    {
      NtLabel *label = labels->pdata[i];

      gtk_box_append (GTK_BOX (drawer->list),
                      row_new (drawer, "nt-fa-tag-symbolic", label->name, NT_DRAWER_VIEW, NT_VIEW_LABEL, label->id));
    }
  gtk_box_append (GTK_BOX (drawer->list),
                  row_new (drawer, "nt-fa-plus-symbolic", _ ("Create new label"),
                           NT_DRAWER_EDIT_LABELS, NT_VIEW_NOTES, NULL));
  gtk_box_append (GTK_BOX (drawer->list), line_new ());
  gtk_box_append (GTK_BOX (drawer->list),
                  row_new (drawer, "nt-fa-box-archive-symbolic", C_ ("the archived notes", "Archive"), NT_DRAWER_VIEW,
                           NT_VIEW_ARCHIVE, NULL));
  gtk_box_append (GTK_BOX (drawer->list),
                  row_new (drawer, "nt-fa-trash-can-symbolic", _ ("Trash"), NT_DRAWER_VIEW, NT_VIEW_TRASH, NULL));
  gtk_box_append (GTK_BOX (drawer->list), line_new ());
  gtk_box_append (GTK_BOX (drawer->list),
                  row_new (drawer, "nt-fa-gear-symbolic", _ ("Settings"), NT_DRAWER_SETTINGS, NT_VIEW_NOTES, NULL));

  /* the rail: the same places as icons */
  clear_box (drawer->rail_list);
  gtk_box_append (GTK_BOX (drawer->rail_list),
                  rail_item (drawer, "nt-fa-lightbulb-symbolic", _ ("Notes"), NT_DRAWER_VIEW, NT_VIEW_NOTES, NULL));
  gtk_box_append (GTK_BOX (drawer->rail_list),
                  rail_item (drawer, "nt-fa-bell-symbolic", _ ("Reminders"), NT_DRAWER_VIEW, NT_VIEW_REMINDERS, NULL));
  for (guint i = 0; i < labels->len; i++)
    {
      NtLabel *label = labels->pdata[i];

      gtk_box_append (GTK_BOX (drawer->rail_list),
                      rail_item (drawer, "nt-fa-tag-symbolic", label->name, NT_DRAWER_VIEW, NT_VIEW_LABEL, label->id));
    }
  gtk_box_append (GTK_BOX (drawer->rail_list),
                  rail_item (drawer, "nt-fa-pen-symbolic", _ ("Edit labels"), NT_DRAWER_EDIT_LABELS, NT_VIEW_NOTES,
                             NULL));
  gtk_box_append (GTK_BOX (drawer->rail_list),
                  rail_item (drawer, "nt-fa-box-archive-symbolic", C_ ("the archived notes", "Archive"), NT_DRAWER_VIEW,
                             NT_VIEW_ARCHIVE, NULL));
  gtk_box_append (GTK_BOX (drawer->rail_list),
                  rail_item (drawer, "nt-fa-trash-can-symbolic", _ ("Trash"), NT_DRAWER_VIEW, NT_VIEW_TRASH, NULL));
}

void
nt_drawer_set_current (NtDrawer *drawer, NtView view, const char *label_id)
{
  drawer->view = view;
  g_free (drawer->label);
  drawer->label = g_strdup (label_id);
  nt_drawer_refresh (drawer);
}

static gboolean
on_panel_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, NtDrawer *drawer)
{
  if (keyval == GDK_KEY_Escape || keyval == GDK_KEY_Back)
    {
      nt_drawer_open (drawer, FALSE);
      return TRUE;
    }
  return FALSE;
}

static void
on_rail_menu (GtkWidget *button, NtDrawer *drawer)
{
  nt_drawer_open (drawer, TRUE);
}

NtDrawer *
nt_drawer_new (NtApp *app, NtDrawerPicked picked, gpointer data)
{
  NtDrawer *drawer = g_new0 (NtDrawer, 1);
  NtDrawerLayer *layer = g_object_new (NT_TYPE_DRAWER_LAYER, NULL);
  GtkGesture *press = gtk_gesture_click_new ();
  GtkGesture *drag = gtk_gesture_drag_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkWidget *scroll, *rail_scroll, *menu, *head;

  drawer->app = app;
  drawer->picked = picked;
  drawer->data = data;
  drawer->view = NT_VIEW_NOTES;
  drawer->layer = GTK_WIDGET (layer);
  layer->drawer = drawer;
  drawer->anim = vibeos_anim_new (drawer->layer, on_anim, drawer);

  drawer->scrim = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (drawer->scrim, "nt-drawer-scrim");
  g_signal_connect (press, "pressed", G_CALLBACK (on_scrim_pressed), drawer);
  gtk_widget_add_controller (drawer->scrim, GTK_EVENT_CONTROLLER (press));
  gtk_widget_set_parent (drawer->scrim, drawer->layer);

  drawer->list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (drawer->list, "nt-drawer-list");
  scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), drawer->list);
  drawer->panel = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (drawer->panel), scroll);
  gtk_widget_add_css_class (drawer->panel, "nt-drawer-panel");
  gtk_widget_set_focusable (drawer->panel, TRUE);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_panel_key), drawer);
  gtk_widget_add_controller (drawer->panel, keys);
  gtk_widget_set_parent (drawer->panel, drawer->layer);

  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (drag), GTK_PHASE_CAPTURE);
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), drawer);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), drawer);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), drawer);
  gtk_widget_add_controller (drawer->layer, GTK_EVENT_CONTROLLER (drag));
  gtk_accessible_update_property (GTK_ACCESSIBLE (drawer->layer), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Notes"), -1);
  gtk_widget_set_visible (drawer->layer, FALSE);

  /* the rail: ☰, then the places, scrolling when there are many labels */
  drawer->rail = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (drawer->rail, "nt-rail");
  menu = nt_icon_button ("vibeos-menu-symbolic", _ ("Open the drawer"));
  gtk_widget_set_halign (menu, GTK_ALIGN_CENTER);
  g_signal_connect (menu, "clicked", G_CALLBACK (on_rail_menu), drawer);
  /* the ☰ in a head of its own: at the top of a tablet's window of its own the header band's height, the ☰ centred in
   * it and the places below the band (vibeos-window-mode.h; the rail's padding none there, notes.css) */
  head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (head, "nt-rail-head");
  gtk_widget_set_valign (menu, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (menu, TRUE);
  gtk_widget_set_vexpand (head, FALSE);   /* (the ☰'s room in the head, not the head's in the rail) */
  gtk_box_append (GTK_BOX (head), menu);
  vibeos_window_mode_set_header (head);
  gtk_box_append (GTK_BOX (drawer->rail), head);
  drawer->rail_list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  rail_scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (rail_scroll), drawer->rail_list);
  gtk_widget_set_vexpand (rail_scroll, TRUE);
  gtk_box_append (GTK_BOX (drawer->rail), rail_scroll);
  g_object_ref_sink (drawer->rail);

  nt_drawer_refresh (drawer);
  return drawer;
}

GtkWidget *
nt_drawer_get_layer (NtDrawer *drawer)
{
  return drawer->layer;
}

GtkWidget *
nt_drawer_get_rail (NtDrawer *drawer)
{
  return drawer->rail;
}

void
nt_drawer_free (NtDrawer *drawer)
{
  g_clear_pointer (&drawer->anim, vibeos_anim_free);
  g_clear_object (&drawer->rail);
  g_free (drawer->label);
  g_free (drawer);
}
