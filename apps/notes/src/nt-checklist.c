/* The editor's checklist (nt-checklist.h). */
#include "nt-checklist.h"
#include "nt-touch.h"
#include "nt-widgets.h"

#include <glib/gi18n.h>
#include <math.h>
#include <vibeos.h>

#define INDENT_DP 32            /* an item under the one above it */
#define INDENT_DRAG 28          /* how far right (left) a drag of the handle indents (outdents) */

struct _NtChecklist {
  GtkWidget parent;
  NtApp *app;
  NtNote *note;
  GtkWidget *box;
  GtkWidget *add_row;
  gboolean editable, collapsed_shown, rebuilding;
  /* where the cursor goes after the rows are made again */
  char *focus_id;
  int focus_offset;
  /* a handle being dragged */
  GtkWidget *drag_row, *drop_line;
  double drag_y0, drag_dx, drag_dy;
};

enum { CHANGED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (NtChecklist, nt_checklist, GTK_TYPE_WIDGET)

static void rebuild (NtChecklist *self);

static gboolean
checked_bottom (NtChecklist *self)
{
  return g_settings_get_boolean (self->app->settings, NT_KEY_CHECKED_BOTTOM);
}

static gboolean
new_bottom (NtChecklist *self)
{
  return g_settings_get_boolean (self->app->settings, NT_KEY_NEW_ITEMS_BOTTOM);
}

static void
changed (NtChecklist *self, guint group)
{
  g_signal_emit (self, signals[CHANGED], 0, group);
}

static NtItem *
row_item (NtChecklist *self, GtkWidget *row)
{
  return nt_note_find_item (self->note, g_object_get_data (G_OBJECT (row), "nt-item"));
}

static GtkWidget *
row_text (GtkWidget *row)
{
  return g_object_get_data (G_OBJECT (row), "nt-text");
}

static void
focus_later (NtChecklist *self, const char *id, int offset)
{
  g_free (self->focus_id);
  self->focus_id = g_strdup (id);
  self->focus_offset = offset;
}

static void
strike (GtkTextBuffer *buffer, gboolean on)
{
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  gtk_text_buffer_remove_tag_by_name (buffer, "struck", &start, &end);
  if (on)
    gtk_text_buffer_apply_tag_by_name (buffer, "struck", &start, &end);
}

/* ---- typing ------------------------------------------------------------------------------------------------------ */

static void
on_text_changed (GtkTextBuffer *buffer, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  NtItem *item = row_item (self, row);
  GtkTextIter start, end;

  if (self->rebuilding || !item)
    return;
  gtk_text_buffer_get_bounds (buffer, &start, &end);
  g_free (item->text);
  item->text = gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
  strike (buffer, item->checked);
  changed (self, g_str_hash (item->id) | 1);
}

static int
cursor_offset (GtkTextBuffer *buffer)
{
  GtkTextIter iter;

  gtk_text_buffer_get_iter_at_mark (buffer, &iter, gtk_text_buffer_get_insert (buffer));
  return gtk_text_iter_get_offset (&iter);
}

/* the item before `item` as shown (the rows' order), or NULL */
static NtItem *
shown_before (NtChecklist *self, NtItem *item)
{
  g_autoptr(GPtrArray) view = nt_note_items_in_view (self->note, checked_bottom (self));

  for (guint i = 1; i < view->len; i++)
    if (view->pdata[i] == item && ((NtItem *) view->pdata[i - 1])->checked == item->checked)
      return view->pdata[i - 1];
  return NULL;
}

static gboolean
on_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  NtItem *item = row_item (self, row);
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (row_text (row)));

  if (!item || !self->editable)
    return FALSE;
  if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_ISO_Enter)
      && !(state & GDK_SHIFT_MASK))
    {
      /* the next item, with the text after the cursor */
      int at = cursor_offset (buffer);
      GtkTextIter cut, end;
      g_autofree char *rest = NULL;
      int index = nt_note_item_index (self->note, item->id);
      NtItem *next;

      gtk_text_buffer_get_iter_at_offset (buffer, &cut, at);
      gtk_text_buffer_get_end_iter (buffer, &end);
      rest = gtk_text_buffer_get_text (buffer, &cut, &end, FALSE);
      g_free (item->text);
      gtk_text_buffer_get_start_iter (buffer, &end);
      item->text = gtk_text_buffer_get_text (buffer, &end, &cut, FALSE);
      /* after the item and the ones under it */
      index++;
      while ((guint) index < self->note->items->len && ((NtItem *) self->note->items->pdata[index])->indent > item->indent)
        index++;
      next = nt_note_insert_item (self->note, index, rest);
      next->indent = item->indent;
      next->checked = FALSE;
      focus_later (self, next->id, 0);
      rebuild (self);
      changed (self, 0);
      return TRUE;
    }
  if (keyval == GDK_KEY_BackSpace && cursor_offset (buffer) == 0
      && !gtk_text_buffer_get_has_selection (buffer))
    {
      NtItem *before = shown_before (self, item);

      if (item->indent)
        {
          /* first out of its parent */
          nt_note_set_indent (self->note, item->id, 0);
          focus_later (self, item->id, 0);
        }
      else if (before)
        {
          int join = g_utf8_strlen (before->text, -1);
          g_autofree char *joined = g_strconcat (before->text, item->text, NULL);

          g_free (before->text);
          before->text = g_steal_pointer (&joined);
          nt_note_remove_item (self->note, item->id);
          focus_later (self, before->id, join);
        }
      else
        return FALSE;
      rebuild (self);
      changed (self, 0);
      return TRUE;
    }
  return FALSE;
}

static void
on_focus_enter (GtkEventControllerFocus *focus, GtkWidget *row)
{
  gtk_widget_set_opacity (g_object_get_data (G_OBJECT (row), "nt-remove"), 1);
  gtk_widget_set_can_target (g_object_get_data (G_OBJECT (row), "nt-remove"), TRUE);
  gtk_widget_add_css_class (row, "focused");
}

static void
on_focus_leave (GtkEventControllerFocus *focus, GtkWidget *row)
{
  gtk_widget_set_opacity (g_object_get_data (G_OBJECT (row), "nt-remove"), 0);
  gtk_widget_set_can_target (g_object_get_data (G_OBJECT (row), "nt-remove"), FALSE);
  gtk_widget_remove_css_class (row, "focused");
}

/* ---- checking, removing -------------------------------------------------------------------------------------------- */

static void
on_toggled (NtCheck *check, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  NtItem *item = row_item (self, row);

  if (!item)
    return;
  nt_note_check_item (self->note, item->id, nt_check_get_active (check));
  /* the rows move: the ticked one to the foot (or back) */
  if (checked_bottom (self))
    rebuild (self);
  else
    {
      /* only the ticks and the strikes change: the parent's children with it */
      GtkWidget *child;

      for (child = gtk_widget_get_first_child (self->box); child; child = gtk_widget_get_next_sibling (child))
        {
          NtItem *it = g_object_get_data (G_OBJECT (child), "nt-item") ? row_item (self, child) : NULL;

          if (it)
            {
              nt_check_set_active (g_object_get_data (G_OBJECT (child), "nt-check"), it->checked);
              strike (gtk_text_view_get_buffer (GTK_TEXT_VIEW (row_text (child))), it->checked);
            }
        }
    }
  changed (self, 0);
}

static void
on_remove (GtkWidget *button, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  NtItem *item = row_item (self, row);
  NtItem *before;

  if (!item)
    return;
  before = shown_before (self, item);
  if (before)
    focus_later (self, before->id, g_utf8_strlen (before->text, -1));
  nt_note_remove_item (self->note, item->id);
  rebuild (self);
  changed (self, 0);
}

/* ---- dragging the handle ------------------------------------------------------------------------------------------- */

/* the row the line stands before, among the rows of the same section, for `y` in the box */
static GtkWidget *
row_at (NtChecklist *self, double y, gboolean checked)
{
  for (GtkWidget *child = gtk_widget_get_first_child (self->box); child; child = gtk_widget_get_next_sibling (child))
    {
      graphene_rect_t bounds;
      NtItem *item;

      if (child == self->drop_line || !g_object_get_data (G_OBJECT (child), "nt-item"))
        continue;
      item = row_item (self, child);
      if (!item || item->checked != checked || !gtk_widget_compute_bounds (child, self->box, &bounds))
        continue;
      if (y < bounds.origin.y + bounds.size.height / 2)
        return child;
    }
  return NULL;
}

static void
on_drag_begin (GtkGestureDrag *gesture, double x, double y, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  graphene_point_t p;

  if (!self->editable)
    {
      gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  gtk_gesture_set_state (GTK_GESTURE (gesture), GTK_EVENT_SEQUENCE_CLAIMED);
  if (!gtk_widget_compute_point (gtk_event_controller_get_widget (GTK_EVENT_CONTROLLER (gesture)), self->box,
                                 &GRAPHENE_POINT_INIT ((float) x, (float) y), &p))
    p.y = 0;
  self->drag_row = row;
  self->drag_y0 = p.y;
  self->drag_dx = self->drag_dy = 0;
  gtk_widget_add_css_class (row, "dragged");
}

static void
on_drag_update (GtkGestureDrag *gesture, double dx, double dy, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  NtItem *item = row_item (self, row);
  GtkWidget *before;

  if (self->drag_row != row || !item)
    return;
  self->drag_dx = dx;
  self->drag_dy = dy;
  before = row_at (self, self->drag_y0 + dy, item->checked);
  if (before == row || (before && gtk_widget_get_prev_sibling (before) == row) || (!before && fabs (dy) < 12))
    {
      gtk_widget_set_visible (self->drop_line, FALSE);
      return;
    }
  if (gtk_widget_get_parent (self->drop_line))
    gtk_box_remove (GTK_BOX (self->box), self->drop_line);
  if (before)
    gtk_box_insert_child_after (GTK_BOX (self->box), self->drop_line, gtk_widget_get_prev_sibling (before));
  else
    {
      /* after the section's last row */
      GtkWidget *last = NULL;

      for (GtkWidget *c = gtk_widget_get_first_child (self->box); c; c = gtk_widget_get_next_sibling (c))
        if (g_object_get_data (G_OBJECT (c), "nt-item") && row_item (self, c) && row_item (self, c)->checked == item->checked)
          last = c;
      gtk_box_insert_child_after (GTK_BOX (self->box), self->drop_line, last);
    }
  gtk_widget_set_visible (self->drop_line, TRUE);
}

static void
on_drag_end (GtkGestureDrag *gesture, double dx, double dy, GtkWidget *row)
{
  NtChecklist *self = g_object_get_data (G_OBJECT (row), "nt-list");
  NtItem *item = row_item (self, row);
  gboolean moved = FALSE;

  if (self->drag_row != row || !item)
    return;
  self->drag_row = NULL;
  gtk_widget_remove_css_class (row, "dragged");
  if (gtk_widget_get_visible (self->drop_line))
    {
      GtkWidget *next = gtk_widget_get_next_sibling (self->drop_line);
      NtItem *before = next && g_object_get_data (G_OBJECT (next), "nt-item") ? row_item (self, next) : NULL;

      if (before && before->checked != item->checked)
        before = NULL;
      if (!before)
        {
          /* to the end of its section: before the first item of the other section in the note's order, if any */
          for (guint i = 0; i < self->note->items->len; i++)
            {
              NtItem *it = self->note->items->pdata[i];

              if (checked_bottom (self) && !item->checked && it->checked && it->indent == 0)
                {
                  before = it;
                  break;
                }
            }
        }
      nt_note_move_item (self->note, item->id, before ? before->id : NULL);
      moved = TRUE;
    }
  gtk_widget_set_visible (self->drop_line, FALSE);
  /* a drag mostly sideways: under the item above, or out again */
  if (fabs (dx) > INDENT_DRAG && fabs (dx) > fabs (dy))
    {
      nt_note_set_indent (self->note, item->id, dx > 0 ? 1 : 0);
      moved = TRUE;
    }
  if (moved)
    {
      rebuild (self);
      changed (self, 0);
    }
}

/* ---- the rows ---------------------------------------------------------------------------------------------------- */

static GtkWidget *
item_row (NtChecklist *self, NtItem *item)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *handle = gtk_image_new_from_icon_name ("nt-fa-grip-vertical-symbolic");
  GtkWidget *check = nt_check_new (item->checked, 22);
  GtkWidget *text = nt_text_view_new ();
  GtkWidget *remove = nt_icon_button ("nt-fa-xmark-symbolic", _ ("Delete item"));
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (text));
  GtkGesture *drag = gtk_gesture_drag_new ();
  GtkEventController *keys = gtk_event_controller_key_new ();
  GtkEventController *focus = gtk_event_controller_focus_new ();

  gtk_widget_add_css_class (row, "nt-item");
  if (item->checked)
    gtk_widget_add_css_class (row, "checked");
  g_object_set_data_full (G_OBJECT (row), "nt-item", g_strdup (item->id), g_free);
  g_object_set_data (G_OBJECT (row), "nt-list", self);
  g_object_set_data (G_OBJECT (row), "nt-text", text);
  g_object_set_data (G_OBJECT (row), "nt-check", check);
  g_object_set_data (G_OBJECT (row), "nt-remove", remove);
  gtk_widget_set_margin_start (row, item->indent ? INDENT_DP : 0);

  gtk_image_set_pixel_size (GTK_IMAGE (handle), 16);
  gtk_widget_add_css_class (handle, "nt-handle");
  gtk_widget_set_size_request (handle, 28, 48);
  gtk_widget_set_valign (handle, GTK_ALIGN_START);
  gtk_widget_set_visible (handle, self->editable);
  gtk_widget_set_tooltip_text (handle, _ ("Drag to move; right to put it under the item above"));
  g_signal_connect (drag, "drag-begin", G_CALLBACK (on_drag_begin), row);
  g_signal_connect (drag, "drag-update", G_CALLBACK (on_drag_update), row);
  g_signal_connect (drag, "drag-end", G_CALLBACK (on_drag_end), row);
  gtk_widget_add_controller (handle, GTK_EVENT_CONTROLLER (drag));

  gtk_widget_set_valign (check, GTK_ALIGN_START);
  gtk_accessible_update_property (GTK_ACCESSIBLE (check), GTK_ACCESSIBLE_PROPERTY_LABEL, item->text, -1);
  gtk_widget_set_sensitive (check, self->editable);
  g_signal_connect (check, "toggled", G_CALLBACK (on_toggled), row);

  gtk_text_buffer_create_tag (buffer, "struck", "strikethrough", TRUE, NULL);
  gtk_text_buffer_set_text (buffer, item->text, -1);
  strike (buffer, item->checked);
  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (text), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab (GTK_TEXT_VIEW (text), FALSE);
  gtk_text_view_set_editable (GTK_TEXT_VIEW (text), self->editable);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (text), self->editable);
  gtk_widget_add_css_class (text, "nt-item-text");
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_accessible_update_property (GTK_ACCESSIBLE (text), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("List item"), -1);
  g_signal_connect (buffer, "changed", G_CALLBACK (on_text_changed), row);
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), row);
  gtk_widget_add_controller (text, keys);
  g_signal_connect (focus, "enter", G_CALLBACK (on_focus_enter), row);
  g_signal_connect (focus, "leave", G_CALLBACK (on_focus_leave), row);
  gtk_widget_add_controller (text, focus);

  gtk_widget_set_valign (remove, GTK_ALIGN_START);
  gtk_widget_set_opacity (remove, 0);
  gtk_widget_set_can_target (remove, FALSE);
  gtk_widget_set_visible (remove, self->editable);
  g_signal_connect (remove, "clicked", G_CALLBACK (on_remove), row);

  gtk_box_append (GTK_BOX (row), handle);
  gtk_box_append (GTK_BOX (row), check);
  gtk_box_append (GTK_BOX (row), text);
  gtk_box_append (GTK_BOX (row), remove);
  nt_touch_field (row, text);
  return row;
}

static void
on_add (GtkWidget *button, NtChecklist *self)
{
  NtItem *item;
  int index = 0;

  if (new_bottom (self))
    {
      /* after the last unticked item when the ticked ones are at the foot, else at the end */
      index = self->note->items->len;
      if (checked_bottom (self))
        {
          index = 0;
          for (guint i = 0; i < self->note->items->len; i++)
            if (!((NtItem *) self->note->items->pdata[i])->checked)
              index = i + 1;
        }
    }
  item = nt_note_insert_item (self->note, index, "");
  focus_later (self, item->id, 0);
  rebuild (self);
  changed (self, 0);
}

static void
on_fold (GtkWidget *button, NtChecklist *self)
{
  self->note->checked_collapsed = !self->note->checked_collapsed;
  rebuild (self);
  changed (self, 0);
}

static GtkWidget *
add_row_new (NtChecklist *self)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *icon = gtk_image_new_from_icon_name ("nt-fa-plus-symbolic");
  GtkWidget *row;

  gtk_image_set_pixel_size (GTK_IMAGE (icon), 16);
  gtk_widget_set_size_request (icon, 50, -1);
  gtk_box_append (GTK_BOX (box), icon);
  gtk_box_append (GTK_BOX (box), nt_label_new (_ ("List item"), "nt-add-item", FALSE));
  row = vibeos_pressable_new (box);
  gtk_widget_add_css_class (row, "nt-add-row");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Add a list item"), -1);
  g_signal_connect (row, "clicked", G_CALLBACK (on_add), self);
  return row;
}

static void
rebuild (NtChecklist *self)
{
  GtkWidget *child, *focus = NULL;
  gboolean bottom = checked_bottom (self);
  g_autoptr(GPtrArray) view = nt_note_items_in_view (self->note, bottom);
  guint checked = nt_note_count_checked (self->note);

  self->rebuilding = TRUE;
  if (gtk_widget_get_parent (self->drop_line))
    gtk_box_remove (GTK_BOX (self->box), self->drop_line);
  while ((child = gtk_widget_get_first_child (self->box)))
    gtk_box_remove (GTK_BOX (self->box), child);
  self->add_row = add_row_new (self);
  gtk_widget_set_visible (self->add_row, self->editable);
  if (!new_bottom (self))
    gtk_box_append (GTK_BOX (self->box), self->add_row);
  for (guint i = 0; i < view->len; i++)
    {
      NtItem *item = view->pdata[i];
      GtkWidget *row;

      if (bottom && item->checked)
        break;
      row = item_row (self, item);
      gtk_box_append (GTK_BOX (self->box), row);
      if (!g_strcmp0 (item->id, self->focus_id))
        focus = row;
    }
  if (new_bottom (self))
    gtk_box_append (GTK_BOX (self->box), self->add_row);
  if (bottom && checked > 0)
    {
      /* the fold: how many are ticked, a chevron to show or hide them */
      GtkWidget *fold_box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      GtkWidget *chevron = gtk_image_new_from_icon_name (self->note->checked_collapsed ? "nt-fa-chevron-down-symbolic"
                                                                                      : "nt-fa-chevron-up-symbolic");
      g_autofree char *text = g_strdup_printf (g_dngettext (NULL, "%u ticked item", "%u ticked items", checked),
                                               checked);
      GtkWidget *fold;

      gtk_image_set_pixel_size (GTK_IMAGE (chevron), 14);
      gtk_widget_set_size_request (chevron, 50, -1);
      gtk_box_append (GTK_BOX (fold_box), chevron);
      gtk_box_append (GTK_BOX (fold_box), nt_label_new (text, "nt-fold-text", FALSE));
      fold = vibeos_pressable_new (fold_box);
      gtk_widget_add_css_class (fold, "nt-fold");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (fold), VIBEOS_RIPPLE_BOUNDED, 0);
      gtk_accessible_update_property (GTK_ACCESSIBLE (fold), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
      gtk_accessible_update_state (GTK_ACCESSIBLE (fold), GTK_ACCESSIBLE_STATE_EXPANDED,
                                   !self->note->checked_collapsed, -1);
      g_signal_connect (fold, "clicked", G_CALLBACK (on_fold), self);
      gtk_box_append (GTK_BOX (self->box), fold);
      if (!self->note->checked_collapsed)
        for (guint i = 0; i < view->len; i++)
          {
            NtItem *item = view->pdata[i];
            GtkWidget *row;

            if (!item->checked)
              continue;
            row = item_row (self, item);
            gtk_box_append (GTK_BOX (self->box), row);
            if (!g_strcmp0 (item->id, self->focus_id))
              focus = row;
          }
    }
  self->rebuilding = FALSE;
  if (focus)
    {
      GtkWidget *text = row_text (focus);
      GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (text));
      GtkTextIter iter;

      gtk_widget_grab_focus (text);
      gtk_text_buffer_get_iter_at_offset (buffer, &iter, self->focus_offset);
      gtk_text_buffer_place_cursor (buffer, &iter);
    }
  g_clear_pointer (&self->focus_id, g_free);
}

/* ---- the widget -------------------------------------------------------------------------------------------------- */

static void
on_settings_changed (GSettings *settings, const char *key, NtChecklist *self)
{
  rebuild (self);
}

static void
nt_checklist_dispose (GObject *object)
{
  NtChecklist *self = NT_CHECKLIST (object);

  if (self->app)
    g_signal_handlers_disconnect_by_data (self->app->settings, self);
  self->app = NULL;
  g_clear_pointer (&self->box, gtk_widget_unparent);
  g_clear_object (&self->drop_line);
  g_clear_pointer (&self->note, nt_note_unref);
  g_clear_pointer (&self->focus_id, g_free);
  G_OBJECT_CLASS (nt_checklist_parent_class)->dispose (object);
}

static void
nt_checklist_class_init (NtChecklistClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = nt_checklist_dispose;
  gtk_widget_class_set_layout_manager_type (GTK_WIDGET_CLASS (klass), GTK_TYPE_BIN_LAYOUT);
  gtk_widget_class_set_css_name (GTK_WIDGET_CLASS (klass), "nt-checklist");
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_LIST);
  signals[CHANGED] = g_signal_new ("changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 1, G_TYPE_UINT);
}

static void
nt_checklist_init (NtChecklist *self)
{
  self->editable = TRUE;
  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_parent (self->box, GTK_WIDGET (self));
  self->drop_line = g_object_ref_sink (gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0));
  gtk_widget_add_css_class (self->drop_line, "nt-drop-line");
  gtk_widget_set_visible (self->drop_line, FALSE);
}

GtkWidget *
nt_checklist_new (NtApp *app, NtNote *note)
{
  NtChecklist *self = g_object_new (NT_TYPE_CHECKLIST, NULL);

  self->app = app;
  self->note = nt_note_ref (note);
  g_signal_connect (app->settings, "changed::" NT_KEY_CHECKED_BOTTOM, G_CALLBACK (on_settings_changed), self);
  g_signal_connect (app->settings, "changed::" NT_KEY_NEW_ITEMS_BOTTOM, G_CALLBACK (on_settings_changed), self);
  rebuild (self);
  return GTK_WIDGET (self);
}

void
nt_checklist_reload (NtChecklist *self)
{
  /* keeps the cursor where it was */
  GtkWidget *focus = gtk_root_get_focus (gtk_widget_get_root (GTK_WIDGET (self)) ?: NULL);

  for (GtkWidget *child = gtk_widget_get_first_child (self->box); focus && child;
       child = gtk_widget_get_next_sibling (child))
    if (g_object_get_data (G_OBJECT (child), "nt-text") == focus)
      focus_later (self, g_object_get_data (G_OBJECT (child), "nt-item"),
                   cursor_offset (gtk_text_view_get_buffer (GTK_TEXT_VIEW (focus))));
  rebuild (self);
}

void
nt_checklist_focus_new (NtChecklist *self)
{
  for (guint i = 0; i < self->note->items->len; i++)
    {
      NtItem *item = self->note->items->pdata[i];

      if (!*item->text && !item->checked)
        {
          focus_later (self, item->id, 0);
          rebuild (self);
          return;
        }
    }
  on_add (NULL, self);
}

void
nt_checklist_set_editable (NtChecklist *self, gboolean editable)
{
  if (self->editable == editable)
    return;
  self->editable = editable;
  rebuild (self);
}
