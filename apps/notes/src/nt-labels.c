/* Labels: Edit labels and the picker (nt-labels.h). */
#include "nt-labels.h"
#include "nt-query.h"
#include "nt-touch.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define NAME_MAX_CHARS 50

static GtkWidget *
field_new (const char *hint)
{
  GtkWidget *text = gtk_text_new ();

  gtk_text_set_placeholder_text (GTK_TEXT (text), hint);
  gtk_text_set_max_length (GTK_TEXT (text), NAME_MAX_CHARS);
  gtk_widget_add_css_class (text, "nt-label-field");
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (text), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  return text;
}

static void
on_page_back (GtkWidget *bar, GtkWidget *page)
{
  nt_window_pop (page);
}

/* a page: its bar (a back arrow and a title) over a list that scrolls */
static GtkWidget *
page_new (const char *title, GtkWidget **bar_out, GtkWidget **list_out)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new (title);
  GtkWidget *scroll = spongy_scroll_view_new ();
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *clamp = vibeos_clamp_new (list, 640);

  gtk_widget_add_css_class (page, "nt-page");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect (bar, "back", G_CALLBACK (on_page_back), page);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), clamp);
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (page), bar);
  gtk_box_append (GTK_BOX (page), scroll);
  *bar_out = bar;
  *list_out = list;
  return page;
}

/* ---- Edit labels ------------------------------------------------------------------------------------------------- */

typedef struct {
  NtApp *app;
  GtkWidget *page, *list, *create;
} Edit;

static void edit_build (Edit *e);

static void
edit_free (Edit *e)
{
  g_signal_handlers_disconnect_by_data (e->app->store, e);
  g_free (e);
}

static void
say (Edit *e, const char *text)
{
  nt_window_snackbar (e->page, text, NULL, NULL, NULL);
}

static void
on_create (GtkWidget *widget, Edit *e)
{
  g_autofree char *name = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (e->create))));

  if (!*name)
    return;
  if (nt_store_find_label_by_name (e->app->store, name))
    {
      say (e, _ ("A label with that name already exists"));
      return;
    }
  nt_store_add_label (e->app->store, name);
  gtk_editable_set_text (GTK_EDITABLE (e->create), "");
}

static void
on_rename (GtkWidget *text, Edit *e)
{
  NtLabel *label = nt_store_find_label (e->app->store, g_object_get_data (G_OBJECT (text), "nt-label"));
  g_autofree char *name = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (text))));

  if (!label || !g_strcmp0 (label->name, name))
    return;
  if (!*name || !nt_store_rename_label (e->app->store, label, name))
    {
      if (*name)
        say (e, _ ("A label with that name already exists"));
      gtk_editable_set_text (GTK_EDITABLE (text), label->name);
    }
}

/* a label's row is being edited while its field has the focus: its tag is then a bin, its pen a tick */
static void
show_editing (GtkWidget *text, gboolean editing)
{
  GtkWidget *left = g_object_get_data (G_OBJECT (text), "nt-left");
  GtkWidget *right = g_object_get_data (G_OBJECT (text), "nt-right");

  vibeos_fab_set_icon (VIBEOS_PRESSABLE (left), editing ? "nt-fa-trash-can-symbolic" : "nt-fa-tag-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (left), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  editing ? _ ("Delete label") : _ ("Edit label"), -1);
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (right), editing ? "nt-fa-check-symbolic" : "nt-fa-pen-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (right), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  editing ? _ ("Done") : _ ("Rename label"), -1);
}

static void
on_rename_enter (GtkEventControllerFocus *focus, Edit *e)
{
  show_editing (gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (focus)), TRUE);
}

static void
on_rename_leave (GtkEventControllerFocus *focus, Edit *e)
{
  GtkWidget *text = gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (focus));

  show_editing (text, FALSE);
  on_rename (text, e);
}

/* the pen, or the tick while the row is edited */
static void
on_right (GtkWidget *button, Edit *e)
{
  GtkWidget *text = g_object_get_data (G_OBJECT (button), "nt-text");

  if (gtk_widget_has_focus (text))
    gtk_root_set_focus (gtk_widget_get_root (text), NULL);      /* its leaving renames */
  else
    gtk_widget_grab_focus (text);
}

typedef struct {
  Edit *edit;
  char *id;
} Deleting;

static void
on_delete_response (VibeosDialog *d, int response, gpointer data)
{
  Deleting *del = data;
  NtLabel *label = nt_store_find_label (del->edit->app->store, del->id);

  if (response == VIBEOS_RESPONSE_OK && label)
    nt_store_delete_label (del->edit->app->store, label);
  g_free (del->id);
  g_free (del);
}

static void
on_delete (GtkWidget *button, Edit *e)
{
  GtkWidget *text = g_object_get_data (G_OBJECT (button), "nt-text");
  VibeosDialog *d;
  Deleting *del;

  /* the tag of a row not being edited starts its editing */
  if (!gtk_widget_has_focus (text))
    {
      gtk_widget_grab_focus (text);
      return;
    }
  d = vibeos_dialog_new (_ ("Delete label?"));
  del = g_new0 (Deleting, 1);

  del->edit = e;
  del->id = g_strdup (g_object_get_data (G_OBJECT (button), "nt-label"));
  vibeos_dialog_set_message (d, _ ("The label is taken off all your notes and deleted. The notes stay."));
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Delete"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_delete_response), del);
  vibeos_dialog_present (d, e->page);
}

static void
on_create_clear (GtkWidget *button, Edit *e)
{
  gtk_editable_set_text (GTK_EDITABLE (e->create), "");
  gtk_widget_grab_focus (e->create);
}

static void
edit_build (Edit *e)
{
  GPtrArray *labels = nt_store_get_labels (e->app->store);
  GtkWidget *child, *row, *button;

  while ((child = gtk_widget_get_first_child (e->list)))
    gtk_box_remove (GTK_BOX (e->list), child);
  /* the new label's row: × (empties it), the field, ✓ */
  row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (row, "nt-label-row");
  button = nt_icon_button ("nt-fa-plus-symbolic", _ ("Clear"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_create_clear), e);
  gtk_box_append (GTK_BOX (row), button);
  e->create = field_new (_ ("Create new label"));
  /* the fields are in a page that scrolls: a swipe that starts on one scrolls it, a tap places the cursor */
  nt_touch_field (e->create, e->create);
  g_signal_connect (e->create, "activate", G_CALLBACK (on_create), e);
  gtk_box_append (GTK_BOX (row), e->create);
  button = nt_icon_button ("nt-fa-check-symbolic", _ ("Create label"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_create), e);
  gtk_box_append (GTK_BOX (row), button);
  gtk_box_append (GTK_BOX (e->list), row);
  for (guint i = 0; i < labels->len; i++)
    {
      NtLabel *label = labels->pdata[i];
      GtkWidget *text, *left = nt_icon_button ("nt-fa-tag-symbolic", _ ("Edit label"));
      GtkWidget *right = nt_icon_button ("nt-fa-pen-symbolic", _ ("Rename label"));
      GtkEventController *focus = gtk_event_controller_focus_new ();

      row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (row, "nt-label-row");
      text = field_new (_ ("Label name"));
      nt_touch_field (text, text);
      gtk_editable_set_text (GTK_EDITABLE (text), label->name);
      g_object_set_data_full (G_OBJECT (text), "nt-label", g_strdup (label->id), g_free);
      g_object_set_data (G_OBJECT (text), "nt-left", left);
      g_object_set_data (G_OBJECT (text), "nt-right", right);
      g_object_set_data_full (G_OBJECT (left), "nt-label", g_strdup (label->id), g_free);
      g_object_set_data (G_OBJECT (left), "nt-text", text);
      g_object_set_data (G_OBJECT (right), "nt-text", text);
      g_signal_connect (left, "clicked", G_CALLBACK (on_delete), e);
      g_signal_connect (right, "clicked", G_CALLBACK (on_right), e);
      g_signal_connect (text, "activate", G_CALLBACK (on_rename), e);
      g_signal_connect (focus, "enter", G_CALLBACK (on_rename_enter), e);
      g_signal_connect (focus, "leave", G_CALLBACK (on_rename_leave), e);
      gtk_widget_add_controller (text, focus);
      gtk_box_append (GTK_BOX (row), left);
      gtk_box_append (GTK_BOX (row), text);
      gtk_box_append (GTK_BOX (row), right);
      gtk_box_append (GTK_BOX (e->list), row);
    }
}

static void
on_labels_changed (NtStore *store, Edit *e)
{
  /* the row being typed in keeps its text: only made again when no label's field has the focus */
  GtkRoot *root = gtk_widget_get_root (e->page);
  GtkWidget *focus = root ? gtk_root_get_focus (root) : NULL;

  if (focus && focus != e->create && gtk_widget_is_ancestor (focus, e->list))
    return;
  edit_build (e);
}

GtkWidget *
nt_labels_edit_page (NtApp *app)
{
  Edit *e = g_new0 (Edit, 1);
  GtkWidget *bar;

  e->app = app;
  e->page = page_new (_ ("Edit labels"), &bar, &e->list);
  g_object_set_data_full (G_OBJECT (e->page), "nt-edit", e, (GDestroyNotify) edit_free);
  g_signal_connect (app->store, "labels-changed", G_CALLBACK (on_labels_changed), e);
  edit_build (e);
  return e->page;
}

/* ---- the picker -------------------------------------------------------------------------------------------------- */

typedef struct {
  NtApp *app;
  GPtrArray *notes;             /* NtNote, ref'd */
  GCallback changed;
  gpointer data;
  GtkWidget *page, *search, *list;
} Picker;

static void picker_build (Picker *p);

static void
picker_free (Picker *p)
{
  g_signal_handlers_disconnect_by_data (p->app->store, p);
  g_ptr_array_unref (p->notes);
  g_free (p);
}

static void
picker_changed (Picker *p)
{
  for (guint i = 0; i < p->notes->len; i++)
    nt_store_save (p->app->store, p->notes->pdata[i]);
  if (p->changed)
    ((void (*) (gpointer)) p->changed) (p->data);
}

static void
on_pick_toggled (NtCheck *check, Picker *p)
{
  const char *id = g_object_get_data (G_OBJECT (check), "nt-label");
  gboolean on = nt_check_get_active (check);

  for (guint i = 0; i < p->notes->len; i++)
    nt_note_set_label (p->notes->pdata[i], id, on);
  picker_changed (p);
}

static void
on_pick_row (GtkWidget *row, Picker *p)
{
  NtCheck *check = g_object_get_data (G_OBJECT (row), "nt-check");

  nt_check_set_active (check, !nt_check_get_active (check));
  nt_check_set_mixed (check, FALSE);
  on_pick_toggled (check, p);
}

static void
on_pick_create (GtkWidget *row, Picker *p)
{
  g_autofree char *name = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (p->search))));
  NtLabel *label;

  if (!*name)
    return;
  label = nt_store_find_label_by_name (p->app->store, name);
  if (!label)
    label = nt_store_add_label (p->app->store, name);
  for (guint i = 0; i < p->notes->len; i++)
    nt_note_set_label (p->notes->pdata[i], label->id, TRUE);
  gtk_editable_set_text (GTK_EDITABLE (p->search), "");
  picker_changed (p);
  picker_build (p);
}

static void
picker_build (Picker *p)
{
  GPtrArray *labels = nt_store_get_labels (p->app->store);
  const char *typed = gtk_editable_get_text (GTK_EDITABLE (p->search));
  g_autofree char *name = g_strstrip (g_strdup (typed));
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (p->list)))
    gtk_box_remove (GTK_BOX (p->list), child);
  if (*name && !nt_store_find_label_by_name (p->app->store, name))
    {
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      GtkWidget *icon = gtk_image_new_from_icon_name ("nt-fa-plus-symbolic");
      /* TRANSLATORS: the picker's row that makes a label of what was typed */
      g_autofree char *text = g_strdup_printf (_ ("Create \"%s\""), name);
      GtkWidget *row;

      gtk_image_set_pixel_size (GTK_IMAGE (icon), NT_FA_GLYPH);
      gtk_widget_set_size_request (icon, 48, 48);
      gtk_box_append (GTK_BOX (box), icon);
      gtk_box_append (GTK_BOX (box), nt_label_new (text, "nt-pick-text", FALSE));
      row = vibeos_pressable_new (box);
      gtk_widget_add_css_class (row, "nt-pick-row");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
      gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
      g_signal_connect (row, "clicked", G_CALLBACK (on_pick_create), p);
      gtk_box_append (GTK_BOX (p->list), row);
    }
  for (guint i = 0; i < labels->len; i++)
    {
      NtLabel *label = labels->pdata[i];
      GtkWidget *box, *check, *row, *icon;
      guint on = 0;

      if (*name && !nt_text_matches (label->name, name))
        continue;
      for (guint k = 0; k < p->notes->len; k++)
        on += nt_note_has_label (p->notes->pdata[k], label->id);
      box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      icon = gtk_image_new_from_icon_name ("nt-fa-tag-symbolic");
      gtk_image_set_pixel_size (GTK_IMAGE (icon), NT_FA_GLYPH);
      gtk_widget_set_size_request (icon, 48, 48);
      gtk_box_append (GTK_BOX (box), icon);
      gtk_box_append (GTK_BOX (box), nt_label_new (label->name, "nt-pick-text", FALSE));
      gtk_widget_set_hexpand (gtk_widget_get_last_child (box), TRUE);
      check = nt_check_new (on > 0 && on == p->notes->len, 22);
      nt_check_set_mixed (NT_CHECK (check), on > 0 && on < p->notes->len);
      gtk_widget_set_can_target (check, FALSE);
      g_object_set_data_full (G_OBJECT (check), "nt-label", g_strdup (label->id), g_free);
      gtk_box_append (GTK_BOX (box), check);
      row = vibeos_pressable_new (box);
      gtk_widget_add_css_class (row, "nt-pick-row");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
      gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, label->name, -1);
      g_object_set_data (G_OBJECT (row), "nt-check", check);
      g_signal_connect (row, "clicked", G_CALLBACK (on_pick_row), p);
      gtk_box_append (GTK_BOX (p->list), row);
    }
}

static void
on_search_changed (GtkEditable *editable, Picker *p)
{
  picker_build (p);
}

static void
on_picker_labels_changed (NtStore *store, Picker *p)
{
  picker_build (p);
}

GtkWidget *
nt_labels_picker (NtApp *app, GPtrArray *notes, GCallback changed, gpointer data)
{
  Picker *p = g_new0 (Picker, 1);
  GtkWidget *bar, *field;

  p->app = app;
  p->notes = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_note_unref);
  for (guint i = 0; i < notes->len; i++)
    g_ptr_array_add (p->notes, nt_note_ref (notes->pdata[i]));
  p->changed = changed;
  p->data = data;
  p->page = page_new (_ ("Label note"), &bar, &p->list);
  g_object_set_data_full (G_OBJECT (p->page), "nt-picker", p, (GDestroyNotify) picker_free);
  /* the field under the bar: what is typed finds a label, or makes one */
  field = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (field, "nt-label-row");
  p->search = field_new (_ ("Enter label name"));
  gtk_widget_set_margin_start (p->search, 16);
  g_signal_connect (p->search, "changed", G_CALLBACK (on_search_changed), p);
  g_signal_connect (p->search, "activate", G_CALLBACK (on_pick_create), p);
  gtk_box_append (GTK_BOX (field), p->search);
  gtk_box_insert_child_after (GTK_BOX (p->page), field, bar);
  g_signal_connect (app->store, "labels-changed", G_CALLBACK (on_picker_labels_changed), p);
  picker_build (p);
  return p->page;
}
