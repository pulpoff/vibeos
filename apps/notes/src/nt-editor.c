/* A note open (nt-editor.h). */
#include "nt-editor.h"
#include "nt-checklist.h"
#include "nt-drawing.h"
#include "nt-format.h"
#include "nt-gallery.h"
#include "nt-labels.h"
#include "nt-palette.h"
#include "nt-reminder-ui.h"
#include "nt-remind.h"
#include "nt-sheets.h"
#include "nt-thumbs.h"
#include "nt-touch.h"
#include "nt-undo.h"
#include "nt-voice.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define SAVE_DELAY_MS 600
#define RADIUS 16               /* a floating editor's corners */
#define FLOAT_WIDTH 600

enum { GROUP_NONE, GROUP_TITLE, GROUP_BODY };

struct _NtEditor {
  GtkWidget parent;
  NtApp *app;
  NtNote *note;
  gboolean fresh, floating, closed, loading, in_trash;
  int closed_as;
  GtkWidget *column;
  GtkWidget *back, *pin, *remind, *archive;
  GtkWidget *scroll, *content, *media, *title, *title_hint, *body, *body_hint, *list, *audio, *chips;
  GtkWidget *plus, *palette, *edited, *undo, *redo, *more, *close;
  NtUndo *history;
  char *shown;                  /* the content as it is shown (a snapshot): what a reload compares with */
  guint save_id, follow_id;
  gint64 photo_since;           /* a photo being taken: since when (µs), 0 for none */
  gulong active_id;
};

enum { CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (NtEditor, nt_editor, GTK_TYPE_WIDGET)

static void load (NtEditor *self);
static void refresh_chrome (NtEditor *self);
static void refresh_media (NtEditor *self);

/* ---- saving ------------------------------------------------------------------------------------------------------ */

static gboolean
in_store (NtEditor *self)
{
  return nt_store_lookup (self->app->store, self->note->id) == self->note;
}

static void
save_now (NtEditor *self)
{
  g_clear_handle_id (&self->save_id, g_source_remove);
  if (in_store (self) && !nt_note_is_empty (self->note))
    nt_store_touch (self->app->store, self->note);
  refresh_chrome (self);
}

static void
on_save (gpointer data)
{
  NtEditor *self = data;

  self->save_id = 0;
  save_now (self);
}

static void
update_history (NtEditor *self)
{
  gboolean any = nt_undo_can_undo (self->history) || nt_undo_can_redo (self->history);

  gtk_widget_set_visible (self->undo, any && !self->in_trash);
  gtk_widget_set_visible (self->redo, any && !self->in_trash);
  gtk_widget_set_sensitive (self->undo, nt_undo_can_undo (self->history));
  gtk_widget_set_sensitive (self->redo, nt_undo_can_redo (self->history));
}

/* the content changed (typing, a tick, a colour): kept for undo, saved in a moment */
static void
changed (NtEditor *self, guint group)
{
  if (self->loading)
    return;
  g_free (self->shown);
  self->shown = nt_note_content_snapshot (self->note);
  nt_undo_push (self->history, self->shown, group, g_get_monotonic_time ());
  update_history (self);
  g_clear_handle_id (&self->save_id, g_source_remove);
  self->save_id = g_timeout_add_once (SAVE_DELAY_MS, on_save, self);
}

/* a change that is not content (pin, archive, reminder, labels, a picture): saved at once */
static void
changed_meta (NtEditor *self)
{
  if (in_store (self) && !nt_note_is_empty (self->note))
    nt_store_save (self->app->store, self->note);
  refresh_chrome (self);
}

/* ---- the cursor kept in sight ------------------------------------------------------------------------------------ */

static void
follow (gpointer data)
{
  NtEditor *self = data;
  GtkWidget *focus;
  GtkTextBuffer *buffer;
  GtkTextIter iter;
  GdkRectangle rect;
  graphene_point_t top, bottom;
  int wx, wy;
  double offset, page;

  self->follow_id = 0;
  focus = gtk_widget_get_root (GTK_WIDGET (self)) ? gtk_root_get_focus (gtk_widget_get_root (GTK_WIDGET (self))) : NULL;
  if (!GTK_IS_TEXT_VIEW (focus) || !gtk_widget_is_ancestor (focus, self->content))
    return;
  buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (focus));
  gtk_text_buffer_get_iter_at_mark (buffer, &iter, gtk_text_buffer_get_insert (buffer));
  gtk_text_view_get_iter_location (GTK_TEXT_VIEW (focus), &iter, &rect);
  gtk_text_view_buffer_to_window_coords (GTK_TEXT_VIEW (focus), GTK_TEXT_WINDOW_WIDGET, rect.x, rect.y, &wx, &wy);
  if (!gtk_widget_compute_point (focus, self->content, &GRAPHENE_POINT_INIT ((float) wx, (float) wy), &top)
      || !gtk_widget_compute_point (focus, self->content, &GRAPHENE_POINT_INIT ((float) wx, (float) (wy + rect.height)),
                                    &bottom))
    return;
  offset = spongy_scroll_view_get_offset (SPONGY_SCROLL_VIEW (self->scroll));
  page = gtk_widget_get_height (self->scroll);
  if (top.y - 16 < offset)
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), MAX (0, top.y - 16));
  else if (bottom.y + 24 > offset + page)
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), bottom.y + 24 - page);
}

static void
queue_follow (NtEditor *self)
{
  if (!self->follow_id)
    self->follow_id = g_idle_add_once (follow, self);
}

static void
on_mark_set (GtkTextBuffer *buffer, GtkTextIter *iter, GtkTextMark *mark, NtEditor *self)
{
  if (mark == gtk_text_buffer_get_insert (buffer))
    queue_follow (self);
}

/* ---- the title and the text -------------------------------------------------------------------------------------- */

static char *
buffer_text (GtkWidget *view)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (view));
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}

static void
on_title_changed (GtkTextBuffer *buffer, NtEditor *self)
{
  gtk_widget_set_visible (self->title_hint, gtk_text_buffer_get_char_count (buffer) == 0);
  if (self->loading)
    return;
  g_free (self->note->title);
  self->note->title = buffer_text (self->title);
  changed (self, GROUP_TITLE);
}

static void
on_body_changed (GtkTextBuffer *buffer, NtEditor *self)
{
  gtk_widget_set_visible (self->body_hint, gtk_text_buffer_get_char_count (buffer) == 0);
  if (self->loading)
    return;
  g_free (self->note->text);
  self->note->text = buffer_text (self->body);
  changed (self, GROUP_BODY);
}

/* Enter in the title goes on to the text, as a title is one paragraph */
static gboolean
on_title_key (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, NtEditor *self)
{
  if (keyval != GDK_KEY_Return && keyval != GDK_KEY_KP_Enter && keyval != GDK_KEY_ISO_Enter)
    return FALSE;
  if (self->note->is_list)
    nt_checklist_focus_new (NT_CHECKLIST (self->list));
  else
    gtk_widget_grab_focus (self->body);
  return TRUE;
}

static void
on_list_changed (NtChecklist *list, guint group, NtEditor *self)
{
  changed (self, group);
}

static GtkWidget *
text_field (NtEditor *self, const char *hint, const char *css, GtkWidget **hint_label)
{
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *view = nt_text_view_new ();
  GtkWidget *label = nt_label_new (hint, css, FALSE);

  gtk_text_view_set_wrap_mode (GTK_TEXT_VIEW (view), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab (GTK_TEXT_VIEW (view), FALSE);
  gtk_widget_add_css_class (view, css);
  gtk_widget_add_css_class (label, "nt-hint");
  gtk_widget_set_can_target (label, FALSE);
  gtk_widget_set_valign (label, GTK_ALIGN_START);
  gtk_accessible_update_property (GTK_ACCESSIBLE (view), GTK_ACCESSIBLE_PROPERTY_LABEL, hint, -1);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), view);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), label);
  g_signal_connect (gtk_text_view_get_buffer (GTK_TEXT_VIEW (view)), "mark-set", G_CALLBACK (on_mark_set), self);
  nt_touch_field (overlay, view);
  g_object_set_data (G_OBJECT (overlay), "nt-view", view);
  *hint_label = label;
  return overlay;
}

/* ---- the pictures ------------------------------------------------------------------------------------------------ */

static void on_viewer_back (GtkWidget *bar, GtkWidget *page);

typedef struct {
  NtEditor *editor;
  char *file;
} Pick;

static void
pick_free (gpointer data, GClosure *closure)
{
  Pick *p = data;

  g_free (p->file);
  g_free (p);
}

static void
on_drawing_done (gpointer data)
{
  NtEditor *self = data;

  refresh_media (self);
  changed_meta (self);
}

static void
on_viewer_texture (GdkTexture *texture, gpointer data)
{
  GtkPicture *picture = data;

  if (texture)
    gtk_picture_set_paintable (picture, GDK_PAINTABLE (texture));
  g_object_unref (picture);
}

static void
on_viewer_delete (GtkWidget *button, GtkWidget *page)
{
  NtEditor *self = g_object_get_data (G_OBJECT (page), "nt-editor");
  const char *file = g_object_get_data (G_OBJECT (page), "nt-file");
  NtAttachment *a = nt_note_find_attachment (self->note, file);

  if (a)
    {
      nt_store_remove_attachment (self->app->store, self->note, a);
      refresh_media (self);
      changed_meta (self);
    }
  nt_window_pop (page);
}

static void
on_viewer_back (GtkWidget *bar, GtkWidget *page)
{
  nt_window_pop (page);
}

/* a picture over everything, whole, on black: back, and delete */
static void
open_viewer (NtEditor *self, NtAttachment *a)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new ("");
  GtkWidget *picture = gtk_picture_new ();
  GtkWidget *remove;
  g_autofree char *path = nt_store_attachment_path (self->app->store, self->note, a->file);

  gtk_widget_add_css_class (page, "nt-viewer");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  if (!self->in_trash)
    {
      remove = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "nt-fa-trash-can-symbolic");
      nt_icon_button_fit (remove);
      gtk_accessible_update_property (GTK_ACCESSIBLE (remove), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Delete image"), -1);
      g_signal_connect (remove, "clicked", G_CALLBACK (on_viewer_delete), page);
    }
  g_signal_connect (bar, "back", G_CALLBACK (on_viewer_back), page);
  gtk_picture_set_content_fit (GTK_PICTURE (picture), GTK_CONTENT_FIT_CONTAIN);
  gtk_widget_set_vexpand (picture, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (picture), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Image"), -1);
  gtk_box_append (GTK_BOX (page), bar);
  gtk_box_append (GTK_BOX (page), picture);
  g_object_set_data (G_OBJECT (page), "nt-editor", self);
  g_object_set_data_full (G_OBJECT (page), "nt-file", g_strdup (a->file), g_free);
  nt_thumb_load (path, 2560, NULL, on_viewer_texture, g_object_ref (picture));
  nt_window_push (GTK_WIDGET (self), page);
}

static void
on_picture (GtkWidget *pressable, Pick *p)
{
  NtEditor *self = p->editor;
  NtAttachment *a = nt_note_find_attachment (self->note, p->file);

  if (!a)
    return;
  if (a->kind == NT_ATTACHMENT_DRAWING && !self->in_trash)
    nt_window_push (GTK_WIDGET (self), nt_drawing_page (self->app, self->note, a, G_CALLBACK (on_drawing_done), self));
  else
    open_viewer (self, a);
}

static void
refresh_media (NtEditor *self)
{
  GtkWidget *child;
  g_autoptr(GPtrArray) pictures = g_ptr_array_new ();

  while ((child = gtk_widget_get_first_child (self->media)))
    gtk_box_remove (GTK_BOX (self->media), child);
  for (guint i = 0; i < self->note->attachments->len; i++)
    {
      NtAttachment *a = self->note->attachments->pdata[i];

      if (a->kind == NT_ATTACHMENT_IMAGE || a->kind == NT_ATTACHMENT_DRAWING)
        g_ptr_array_add (pictures, a);
    }
  for (guint i = 0; i < pictures->len;)
    {
      /* one wide, then rows of up to three, as the cards have them */
      guint in_row = pictures->len == 1 ? 1 : MIN (3, pictures->len - i);
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);

      if (i == 0 && pictures->len != 2 && pictures->len != 4)
        in_row = 1;
      gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
      for (guint k = 0; k < in_row; k++, i++)
        {
          NtAttachment *a = pictures->pdata[i];
          g_autofree char *path = nt_store_attachment_path (self->app->store, self->note, a->file);
          GtkWidget *picture = nt_picture_new (path, in_row == 1 ? a->width : 1, in_row == 1 ? a->height : 1,
                                               in_row == 1 ? 1.4 : 1.0, 1280);
          GtkWidget *pressable = vibeos_pressable_new (picture);
          Pick *p = g_new0 (Pick, 1);

          if (a->kind == NT_ATTACHMENT_DRAWING)
            nt_picture_reload (picture);
          p->editor = self;
          p->file = g_strdup (a->file);
          vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (pressable), VIBEOS_RIPPLE_BOUNDED, 0);
          gtk_accessible_update_property (GTK_ACCESSIBLE (pressable), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                          a->kind == NT_ATTACHMENT_DRAWING ? _ ("Drawing") : _ ("Image"), -1);
          g_signal_connect_data (pressable, "clicked", G_CALLBACK (on_picture), p, pick_free, 0);
          gtk_widget_set_hexpand (pressable, TRUE);
          gtk_box_append (GTK_BOX (row), pressable);
        }
      gtk_box_append (GTK_BOX (self->media), row);
    }
  gtk_widget_set_visible (self->media, pictures->len > 0);
}

/* ---- recordings ---------------------------------------------------------------------------------------------- */

static void
on_audio_remove (GtkWidget *row, gpointer data)
{
  NtEditor *self = data;
  NtAttachment *a = nt_note_find_attachment (self->note, g_object_get_data (G_OBJECT (row), "nt-file"));

  if (!a)
    return;
  nt_store_remove_attachment (self->app->store, self->note, a);
  refresh_chrome (self);
  changed_meta (self);
}

static void
refresh_audio (NtEditor *self)
{
  GtkWidget *child;
  gboolean any = FALSE;

  while ((child = gtk_widget_get_first_child (self->audio)))
    gtk_box_remove (GTK_BOX (self->audio), child);
  for (guint i = 0; i < self->note->attachments->len; i++)
    {
      NtAttachment *a = self->note->attachments->pdata[i];
      g_autofree char *path = NULL;
      GtkWidget *row;

      if (a->kind != NT_ATTACHMENT_AUDIO)
        continue;
      path = nt_store_attachment_path (self->app->store, self->note, a->file);
      row = nt_audio_row (path, a->duration, self->in_trash ? NULL : G_CALLBACK (on_audio_remove), self);
      g_object_set_data_full (G_OBJECT (row), "nt-file", g_strdup (a->file), g_free);
      gtk_box_append (GTK_BOX (self->audio), row);
      any = TRUE;
    }
  gtk_widget_set_visible (self->audio, any);
}

/* ---- the chips: the reminder and the labels ------------------------------------------------------------------- */

static void on_remind (NtEditor *self);
static void on_labels (gpointer data);

static void
refresh_chips (NtEditor *self)
{
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;

  nt_wrap_remove_all (NT_WRAP (self->chips));
  if (self->note->reminder.time)
    {
      gint64 shown = nt_remind_shown_time (&self->note->reminder, now);
      g_autofree char *text = nt_format_reminder (shown, now);
      GtkWidget *chip = vibeos_pressable_new (nt_chip_new (self->note->reminder.repeat ? "nt-fa-repeat-symbolic"
                                                                                       : "nt-fa-bell-symbolic",
                                                           text, nt_remind_is_past (&self->note->reminder, now)));

      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (chip), VIBEOS_RIPPLE_BOUNDED, 8);
      g_signal_connect_swapped (chip, "clicked", G_CALLBACK (on_remind), self);
      nt_wrap_append (NT_WRAP (self->chips), chip);
    }
  for (guint i = 0; i < self->note->labels->len; i++)
    {
      NtLabel *label = nt_store_find_label (self->app->store, self->note->labels->pdata[i]);
      GtkWidget *chip;

      if (!label)
        continue;
      chip = vibeos_pressable_new (nt_chip_new (NULL, label->name, FALSE));
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (chip), VIBEOS_RIPPLE_BOUNDED, 8);
      g_signal_connect_swapped (chip, "clicked", G_CALLBACK (on_labels), self);
      nt_wrap_append (NT_WRAP (self->chips), chip);
    }
  gtk_widget_set_visible (self->chips, gtk_widget_get_first_child (self->chips) != NULL);
  gtk_widget_set_sensitive (self->chips, !self->in_trash);
}

/* ---- the bars ---------------------------------------------------------------------------------------------------- */

static void
refresh_chrome (NtEditor *self)
{
  NtNote *note = self->note;
  /* a note just begun and still empty has no time yet */
  g_autofree char *edited = self->fresh && nt_note_is_empty (note) ? g_strdup ("")
                            : nt_format_edited (note->edited ? note->edited : g_get_real_time (), g_get_real_time ());

  self->in_trash = note->trashed != 0;
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (self->pin), note->pinned ? "nt-fa-thumbtack-slash-symbolic"
                                                                   : "nt-fa-thumbtack-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->pin), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  note->pinned ? _ ("Unpin") : _ ("Pin"), -1);
  gtk_widget_set_tooltip_text (self->pin, note->pinned ? _ ("Unpin") : _ ("Pin"));
  vibeos_fab_set_icon (VIBEOS_PRESSABLE (self->archive), note->archived ? "nt-fa-box-open-symbolic"
                                                                        : "nt-fa-box-archive-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->archive), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  note->archived ? _ ("Unarchive") : _ ("Archive"), -1);
  gtk_widget_set_tooltip_text (self->archive, note->archived ? _ ("Unarchive") : _ ("Archive"));
  gtk_widget_set_visible (self->pin, !self->in_trash);
  gtk_widget_set_visible (self->remind, !self->in_trash);
  gtk_widget_set_visible (self->archive, !self->in_trash);
  gtk_widget_set_visible (self->plus, !self->in_trash);
  gtk_widget_set_visible (self->palette, !self->in_trash);
  gtk_widget_set_visible (self->back, !self->floating);
  gtk_widget_set_visible (self->close, self->floating);
  gtk_label_set_text (GTK_LABEL (self->edited), edited);
  gtk_text_view_set_editable (GTK_TEXT_VIEW (self->title), !self->in_trash);
  gtk_text_view_set_editable (GTK_TEXT_VIEW (self->body), !self->in_trash);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (self->title), !self->in_trash);
  gtk_text_view_set_cursor_visible (GTK_TEXT_VIEW (self->body), !self->in_trash);
  if (self->list)
    nt_checklist_set_editable (NT_CHECKLIST (self->list), !self->in_trash);
  update_history (self);
  refresh_chips (self);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the content shown again from the note (opening, undo, another program) */
static void
load (NtEditor *self)
{
  NtNote *note = self->note;

  self->loading = TRUE;
  gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->title)), note->title, -1);
  if (note->is_list)
    {
      gtk_widget_set_visible (gtk_widget_get_parent (self->body), FALSE);
      if (!self->list)
        {
          self->list = nt_checklist_new (self->app, note);
          g_signal_connect (self->list, "changed", G_CALLBACK (on_list_changed), self);
          gtk_box_insert_child_after (GTK_BOX (self->content), self->list, gtk_widget_get_parent (self->body));
        }
      else
        nt_checklist_reload (NT_CHECKLIST (self->list));
    }
  else
    {
      if (self->list)
        {
          gtk_box_remove (GTK_BOX (self->content), self->list);
          self->list = NULL;
        }
      gtk_widget_set_visible (gtk_widget_get_parent (self->body), TRUE);
      gtk_text_buffer_set_text (gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->body)), note->text, -1);
    }
  self->loading = FALSE;
  g_free (self->shown);
  self->shown = nt_note_content_snapshot (note);
  refresh_media (self);
  refresh_audio (self);
  refresh_chrome (self);
}

/* ---- the actions ------------------------------------------------------------------------------------------------- */

static void
finish (NtEditor *self, int how)
{
  self->closed_as = how;
  nt_editor_close (self);
}

static void
on_back (NtEditor *self)
{
  nt_editor_close (self);
}

static void
on_pin (NtEditor *self)
{
  self->note->pinned = !self->note->pinned;
  if (self->note->pinned && self->note->archived)
    self->note->archived = FALSE;
  changed_meta (self);
}

static void
on_archive (NtEditor *self)
{
  gboolean archive = !self->note->archived;

  self->note->archived = archive;
  if (archive)
    self->note->pinned = FALSE;
  changed_meta (self);
  finish (self, archive ? NT_CLOSED_ARCHIVED : NT_CLOSED_UNARCHIVED);
}

static void
after_reminder (gpointer data)
{
  NtEditor *self = data;

  refresh_chrome (self);
}

static void
on_remind (NtEditor *self)
{
  g_autoptr(GPtrArray) one = g_ptr_array_new ();

  /* a note with nothing in it yet is written first, so the reminder has something to remind of */
  g_ptr_array_add (one, self->note);
  nt_reminder_choose (GTK_WIDGET (self), self->app, one, G_CALLBACK (after_reminder), self);
}

static void
on_color_picked (int color, int background, gpointer data)
{
  NtEditor *self = data;

  if (color >= 0)
    self->note->color = color;
  if (background >= 0)
    self->note->background = background;
  changed (self, GROUP_NONE);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
on_palette (NtEditor *self)
{
  nt_sheet_colors (GTK_WIDGET (self), self->note->color, self->note->background, TRUE, on_color_picked, self);
}

static void
on_undo (NtEditor *self)
{
  const char *state = nt_undo_undo (self->history);

  if (!state)
    return;
  nt_note_restore_snapshot (self->note, state);
  load (self);
  save_now (self);
}

static void
on_redo (NtEditor *self)
{
  const char *state = nt_undo_redo (self->history);

  if (!state)
    return;
  nt_note_restore_snapshot (self->note, state);
  load (self);
  save_now (self);
}

/* + : a photo, a picture, a drawing, a recording, checkboxes */

static void
on_drawing_new_done (gpointer data)
{
  NtEditor *self = data;

  refresh_media (self);
  changed_meta (self);
}

static void
add_drawing (gpointer data)
{
  NtEditor *self = data;

  nt_window_push (GTK_WIDGET (self), nt_drawing_page (self->app, self->note, NULL, G_CALLBACK (on_drawing_new_done),
                                                      self));
}

static void
on_recorded (gpointer data)
{
  NtEditor *self = data;

  /* the transcript went into the text */
  load (self);
  changed (self, GROUP_NONE);
  save_now (self);
}

static void
add_recording (gpointer data)
{
  NtEditor *self = data;

  nt_voice_record (GTK_WIDGET (self), self->app, self->note, G_CALLBACK (on_recorded), self);
}

static void
import_picture (NtEditor *self, const char *path)
{
  g_autoptr(GError) error = NULL;
  NtAttachment *a;

  /* written first: the picture goes in the note's own folder */
  if (!in_store (self))
    return;
  a = nt_store_import (self->app->store, self->note, NT_ATTACHMENT_IMAGE, path, &error);
  if (!a)
    {
      g_warning ("Could not add %s: %s", path, error->message);
      nt_window_snackbar (GTK_WIDGET (self), _ ("Could not add the image"), NULL, NULL, NULL);
      return;
    }
  {
    g_autofree char *own = nt_store_attachment_path (self->app->store, self->note, a->file);
    int w = 0, h = 0;

    if (nt_thumb_size (own, &w, &h))
      {
        a->width = w;
        a->height = h;
      }
  }
  refresh_media (self);
  changed_meta (self);
}

static void
on_images_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  NtEditor *self = data;
  g_autoptr(GListModel) files = gtk_file_dialog_open_multiple_finish (GTK_FILE_DIALOG (source), result, NULL);

  for (guint i = 0; files && i < g_list_model_get_n_items (files); i++)
    {
      g_autoptr(GFile) file = g_list_model_get_item (files, i);
      g_autofree char *path = g_file_get_path (file);

      if (path)
        import_picture (self, path);
    }
  g_object_unref (self);
}

/* From files: the file dialog (Files, by the portal), several at once */
static void
add_image_files (gpointer data)
{
  NtEditor *self = data;
  g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr(GtkFileFilter) filter = gtk_file_filter_new ();
  g_autoptr(GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);

  gtk_file_filter_set_name (filter, _ ("Images"));
  gtk_file_filter_add_mime_type (filter, "image/*");
  g_list_store_append (filters, filter);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_title (dialog, _ ("Choose image"));
  {
    g_autoptr(GFile) pictures = g_file_new_for_path (g_get_user_special_dir (G_USER_DIRECTORY_PICTURES)
                                                     ?: g_get_home_dir ());

    gtk_file_dialog_set_initial_folder (dialog, pictures);
  }
  gtk_file_dialog_open_multiple (dialog, GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (self))), NULL, on_images_chosen,
                                 g_object_ref (self));
}

/* Choose from Gallery: the Gallery's pick mode, several at once; each picture copied into the note, which never
 * depends on the original */
static gboolean
gallery_installed (void)
{
  g_autoptr(GDesktopAppInfo) gallery = g_desktop_app_info_new ("vibeos.Gallery.desktop");

  return gallery != NULL;
}

static void
on_gallery_picked (GObject *source, GAsyncResult *result, gpointer data)
{
  NtEditor *self = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GPtrArray) paths = nt_gallery_pick_finish (result, &error);

  /* the Gallery is a window of its own: the note may have been closed meanwhile, and gets nothing then */
  if (self->closed)
    g_debug ("pictures from the Gallery for a note closed meanwhile: not added");
  else if (!paths)
    {
      /* a Gallery without the pick mode, or none on the bus: the file dialog instead */
      g_warning ("Could not ask the Gallery: %s", error->message);
      add_image_files (self);
    }
  else
    for (guint i = 0; i < paths->len; i++)
      import_picture (self, paths->pdata[i]);
  g_object_unref (self);
}

static void
add_image_gallery (gpointer data)
{
  NtEditor *self = data;
  GApplication *app = g_application_get_default ();
  GDBusConnection *bus = app ? g_application_get_dbus_connection (app) : NULL;
  g_autoptr(GDesktopAppInfo) gallery = g_desktop_app_info_new ("vibeos.Gallery.desktop");
  g_autoptr(GdkAppLaunchContext) context = NULL;
  g_autofree char *token = NULL;

  if (!bus)
    {
      add_image_files (self);
      return;
    }
  /* the token that brings the Gallery's window to the front (xdg-activation) */
  context = gdk_display_get_app_launch_context (gtk_widget_get_display (GTK_WIDGET (self)));
  if (gallery)
    token = g_app_launch_context_get_startup_notify_id (G_APP_LAUNCH_CONTEXT (context), G_APP_INFO (gallery), NULL);
  nt_gallery_pick (bus, TRUE, token, NULL, on_gallery_picked, g_object_ref (self));
}

/* The Camera saves its photos in Pictures/Camera; it takes no request to give one back. A photo for a note: the
 * Camera opened, and when the window is in front again, the newest photo there since then is added. */
static char *
camera_dir (void)
{
  const char *pictures = g_get_user_special_dir (G_USER_DIRECTORY_PICTURES);

  return g_build_filename (pictures ? pictures : g_get_home_dir (), "Camera", NULL);
}

static void
on_window_active (GtkWindow *window, GParamSpec *pspec, NtEditor *self)
{
  g_autofree char *dir = NULL;
  g_autofree char *newest = NULL;
  g_autoptr(GDir) d = NULL;
  const char *name;
  gint64 best = 0;

  if (!gtk_window_is_active (window) || !self->photo_since)
    return;
  dir = camera_dir ();
  d = g_dir_open (dir, 0, NULL);
  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *path = g_build_filename (dir, name, NULL);
      GStatBuf st;
      g_autofree char *lower = g_ascii_strdown (name, -1);

      if (!(g_str_has_suffix (lower, ".jpg") || g_str_has_suffix (lower, ".jpeg") || g_str_has_suffix (lower, ".png"))
          || g_stat (path, &st) != 0)
        continue;
      if ((gint64) st.st_mtime * G_USEC_PER_SEC >= self->photo_since - G_USEC_PER_SEC && st.st_mtime > best)
        {
          best = st.st_mtime;
          g_free (newest);
          newest = g_steal_pointer (&path);
        }
    }
  self->photo_since = 0;
  g_clear_signal_handler (&self->active_id, window);
  if (newest)
    import_picture (self, newest);
}

static void
take_photo (gpointer data)
{
  NtEditor *self = data;
  g_autoptr(GDesktopAppInfo) camera = g_desktop_app_info_new ("vibeos.Camera.desktop");
  g_autoptr(GError) error = NULL;
  GtkWindow *window = GTK_WINDOW (gtk_widget_get_root (GTK_WIDGET (self)));

  if (!camera || !g_app_info_launch (G_APP_INFO (camera), NULL, NULL, &error))
    {
      if (error)
        g_warning ("Could not open the Camera: %s", error->message);
      nt_window_snackbar (GTK_WIDGET (self), _ ("The Camera could not be opened"), NULL, NULL, NULL);
      return;
    }
  self->photo_since = g_get_real_time ();
  if (!self->active_id)
    self->active_id = g_signal_connect (window, "notify::is-active", G_CALLBACK (on_window_active), self);
  nt_window_snackbar (GTK_WIDGET (self), _ ("Take a photo, then come back to add it"), NULL, NULL, NULL);
}

static void
show_checkboxes (gpointer data)
{
  NtEditor *self = data;

  nt_note_to_list (self->note);
  load (self);
  changed (self, GROUP_NONE);
  nt_checklist_focus_new (NT_CHECKLIST (self->list));
}

static void
hide_checkboxes (gpointer data)
{
  NtEditor *self = data;

  nt_note_to_text (self->note);
  load (self);
  changed (self, GROUP_NONE);
}

static void
uncheck_all (gpointer data)
{
  NtEditor *self = data;

  nt_note_uncheck_all (self->note);
  load (self);
  changed (self, GROUP_NONE);
}

static void
delete_checked (gpointer data)
{
  NtEditor *self = data;

  nt_note_delete_checked (self->note);
  load (self);
  changed (self, GROUP_NONE);
}

static void
ensure_saved (NtEditor *self)
{
  /* a note made just now is written as it gets something; a picture needs it written first */
  if (in_store (self))
    nt_store_save (self->app->store, self->note);
}

static void
add_photo_row (gpointer data)
{
  ensure_saved (data);
  take_photo (data);
}

static void
add_gallery_row (gpointer data)
{
  ensure_saved (data);
  add_image_gallery (data);
}

static void
add_files_row (gpointer data)
{
  ensure_saved (data);
  add_image_files (data);
}

/* Add image: from the Gallery (when it is there), a new photo, or a file */
static void
add_image (gpointer data)
{
  NtEditor *self = data;
  NtSheetRow rows[] = {
    { "nt-fa-images-symbolic", _ ("Choose from Gallery"), add_gallery_row },
    { "nt-fa-camera-symbolic", _ ("Take photo"), add_photo_row },
    { "nt-fa-folder-open-symbolic", _ ("From files"), add_files_row },
    { NULL },
  };

  nt_sheet_rows (GTK_WIDGET (self), _ ("Add image"), gallery_installed () ? rows : rows + 1, self);
}

static void
add_image_row (gpointer data)
{
  add_image (data);
}

static void
on_plus (NtEditor *self)
{
  NtSheetRow rows[] = {
    { "nt-fa-camera-symbolic", _ ("Take photo"), add_photo_row },
    { "nt-fa-image-symbolic", _ ("Add image"), add_image_row },
    { "nt-fa-paintbrush-symbolic", _ ("Drawing"), add_drawing },
    { "nt-fa-microphone-symbolic", _ ("Recording"), add_recording },
    { "nt-fa-square-check-symbolic", _ ("Checkboxes"), show_checkboxes },
    { NULL },
  };

  if (self->note->is_list)
    rows[4] = (NtSheetRow) { NULL };
  nt_sheet_rows (GTK_WIDGET (self), NULL, rows, self);
}

/* ⋮ */

static void
do_delete (gpointer data)
{
  NtEditor *self = data;

  save_now (self);
  if (in_store (self))
    nt_store_trash (self->app->store, self->note, g_get_real_time () / G_USEC_PER_SEC);
  finish (self, NT_CLOSED_TRASHED);
}

static void
do_copy (gpointer data)
{
  NtEditor *self = data;
  NtNote *copy;

  save_now (self);
  if (!in_store (self))
    return;
  copy = nt_store_copy (self->app->store, self->note);
  /* the copy is opened, as a copy is made to be changed */
  self->closed_as = NT_CLOSED_KEPT;
  nt_editor_close (self);
  nt_window_open_note (GTK_WIDGET (nt_app_get ()->window), copy);
}

static void
do_send (gpointer data)
{
  NtEditor *self = data;

  save_now (self);
  nt_sheet_send (GTK_WIDGET (self), self->app->store, self->note);
}

static void
after_labels (gpointer data)
{
  NtEditor *self = data;

  refresh_chrome (self);
}

static void
on_labels (gpointer data)
{
  NtEditor *self = data;
  g_autoptr(GPtrArray) one = g_ptr_array_new ();

  ensure_saved (self);
  g_ptr_array_add (one, self->note);
  nt_window_push (GTK_WIDGET (self), nt_labels_picker (self->app, one, G_CALLBACK (after_labels), self));
}

static void
do_restore (gpointer data)
{
  NtEditor *self = data;

  nt_store_restore (self->app->store, self->note);
  finish (self, NT_CLOSED_RESTORED);
}

static void
on_delete_forever (VibeosDialog *dialog, int response, NtEditor *self)
{
  if (response != VIBEOS_RESPONSE_OK)
    return;
  self->closed_as = NT_CLOSED_DELETED;
  nt_editor_close (self);
}

static void
do_delete_forever (gpointer data)
{
  NtEditor *self = data;
  VibeosDialog *d = vibeos_dialog_new (NULL);

  vibeos_dialog_set_message (d, g_dngettext (NULL, "Delete this note forever?", "Delete these notes forever?", 1));
  vibeos_dialog_add_button (d, _ ("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (d, _ ("Delete"), VIBEOS_RESPONSE_OK);
  g_signal_connect (d, "response", G_CALLBACK (on_delete_forever), self);
  vibeos_dialog_present (d, GTK_WIDGET (self));
}

static void
on_more (NtEditor *self)
{
  if (self->in_trash)
    {
      NtSheetRow rows[] = {
        { "nt-fa-trash-can-arrow-up-symbolic", _ ("Restore"), do_restore },
        { "nt-fa-trash-can-symbolic", _ ("Delete forever"), do_delete_forever },
        { NULL },
      };

      nt_sheet_rows (GTK_WIDGET (self), NULL, rows, self);
      return;
    }
  {
    NtSheetRow rows[] = {
      { "nt-fa-trash-can-symbolic", _ ("Delete"), do_delete },
      { "nt-fa-copy-symbolic", _ ("Make a copy"), do_copy },
      { "nt-fa-share-nodes-symbolic", _ ("Send"), do_send },
      { "nt-fa-tag-symbolic", _ ("Labels"), on_labels },
      { NULL },
      { NULL },
      { NULL },
      { NULL },
    };

    if (self->note->is_list)
      {
        rows[4] = (NtSheetRow) { "nt-fa-square-symbolic", _ ("Hide checkboxes"), hide_checkboxes };
        if (nt_note_count_checked (self->note))
          {
            rows[5] = (NtSheetRow) { "nt-fa-square-check-symbolic", _ ("Untick all items"), uncheck_all };
            rows[6] = (NtSheetRow) { "nt-fa-trash-can-symbolic", _ ("Delete ticked items"), delete_checked };
          }
      }
    nt_sheet_rows (GTK_WIDGET (self), NULL, rows, self);
  }
}

static void
on_trash_tap (GtkGestureClick *gesture, int n, double x, double y, NtEditor *self)
{
  if (self->in_trash)
    nt_window_snackbar (GTK_WIDGET (self), _ ("Can't edit in Trash"), _ ("Restore"), do_restore, self);
}

/* ---- the widget -------------------------------------------------------------------------------------------------- */

/* the card's width: FLOAT_WIDTH, or less in a narrower window (the layer it floats in, less the card's margins), so
 * that its height is measured for the width it gets (GtkOverlay asks for a height at the natural width) */
static int
float_width (NtEditor *self)
{
  GtkWidget *layer = gtk_widget_get_ancestor (GTK_WIDGET (self), GTK_TYPE_OVERLAY);
  int width = layer ? gtk_widget_get_width (layer) - 48 : 0;

  return width > 0 ? MIN (FLOAT_WIDTH, width) : FLOAT_WIDTH;
}

static void
nt_editor_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  NtEditor *self = NT_EDITOR (widget);

  gtk_widget_measure (self->column, orientation, for_size, minimum, natural, NULL, NULL);
  if (orientation == GTK_ORIENTATION_HORIZONTAL && self->floating)
    *natural = MAX (*minimum, float_width (self));
  else if (orientation == GTK_ORIENTATION_VERTICAL && self->floating)
    {
      /* a card as tall as the note at its width (the window keeps it to its own height): the bars and the content
       * at that width, which the scroll view does not ask its child for */
      int width = for_size >= 0 ? for_size : float_width (self), total = 0;

      for (GtkWidget *c = gtk_widget_get_first_child (self->column); c; c = gtk_widget_get_next_sibling (c))
        {
          int min, nat;

          if (!gtk_widget_get_visible (c))
            continue;
          gtk_widget_measure (c == self->scroll ? self->content : c, GTK_ORIENTATION_VERTICAL, width, &min, &nat,
                              NULL, NULL);
          total += nat;
        }
      *natural = MAX (*natural, total);
    }
}

static void
nt_editor_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  gtk_widget_allocate (NT_EDITOR (widget)->column, width, height, baseline, NULL);
}

static void
nt_editor_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NtEditor *self = NT_EDITOR (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA fill = self->note->color == NT_COLOR_DEFAULT && self->floating ? vibeos_color (VIBEOS_SURFACE_CONTAINER_LOW)
                                                                         : nt_palette_fill (self->note->color);
  GskRoundedRect box;

  gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (0, 0, w, h), self->floating ? RADIUS : 0);
  gtk_snapshot_push_rounded_clip (snapshot, &box);
  gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, w, h));
  if (self->note->background != NT_BACKGROUND_NONE)
    {
      GdkRGBA ink = nt_palette_ink (self->note->color);

      /* the drawings above the bottom bar */
      nt_palette_draw_background (snapshot, widget, self->note->background, w, h - 56, &ink);
    }
  gtk_widget_snapshot_child (widget, self->column, snapshot);
  gtk_snapshot_pop (snapshot);
}

static void
nt_editor_dispose (GObject *object)
{
  NtEditor *self = NT_EDITOR (object);

  g_clear_handle_id (&self->save_id, g_source_remove);
  g_clear_handle_id (&self->follow_id, g_source_remove);
  if (self->active_id)
    {
      GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));

      if (root)
        g_clear_signal_handler (&self->active_id, root);
    }
  g_clear_pointer (&self->column, gtk_widget_unparent);
  g_clear_pointer (&self->history, nt_undo_free);
  g_clear_pointer (&self->shown, g_free);
  g_clear_pointer (&self->note, nt_note_unref);
  G_OBJECT_CLASS (nt_editor_parent_class)->dispose (object);
}

static void
nt_editor_class_init (NtEditorClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = nt_editor_dispose;
  widget_class->measure = nt_editor_measure;
  widget_class->size_allocate = nt_editor_size_allocate;
  widget_class->snapshot = nt_editor_snapshot;
  gtk_widget_class_set_css_name (widget_class, "nt-editor");
  signals[CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 1, G_TYPE_INT);
}

static void
nt_editor_init (NtEditor *self)
{
}

static GtkWidget *
bar_button (NtEditor *self, const char *icon, const char *name, GCallback cb)
{
  GtkWidget *button = nt_icon_button (icon, name);

  g_signal_connect_swapped (button, "clicked", cb, self);
  return button;
}

GtkWidget *
nt_editor_new (NtApp *app, NtNote *note, gboolean fresh)
{
  NtEditor *self = g_object_new (NT_TYPE_EDITOR, NULL);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *bottom = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *spacer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *title, *body;
  GtkEventController *title_keys = gtk_event_controller_key_new ();
  GtkGesture *trash_tap = gtk_gesture_click_new ();
  g_autofree char *state = NULL;

  self->app = app;
  self->note = nt_note_ref (note);
  self->fresh = fresh;
  self->closed_as = NT_CLOSED_KEPT;
  state = nt_note_content_snapshot (note);
  self->history = nt_undo_new (state);

  /* the top: back, then pin, reminder, archive */
  gtk_widget_add_css_class (top, "nt-editor-top");
  self->back = bar_button (self, "go-previous-symbolic", _ ("Back"), G_CALLBACK (on_back));
  gtk_widget_set_hexpand (spacer, TRUE);
  self->pin = bar_button (self, "nt-fa-thumbtack-symbolic", _ ("Pin"), G_CALLBACK (on_pin));
  self->remind = bar_button (self, "nt-fa-bell-symbolic", _ ("Remind me"), G_CALLBACK (on_remind));
  self->archive = bar_button (self, "nt-fa-box-archive-symbolic", _ ("Archive"), G_CALLBACK (on_archive));
  gtk_widget_add_css_class (self->archive, "vibeos-top-bar-end");
  gtk_box_append (GTK_BOX (top), self->back);
  gtk_box_append (GTK_BOX (top), spacer);
  gtk_box_append (GTK_BOX (top), self->pin);
  gtk_box_append (GTK_BOX (top), self->remind);
  gtk_box_append (GTK_BOX (top), self->archive);

  /* the content: pictures, title, text or list, recordings, chips */
  self->content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->content, "nt-editor-content");
  self->media = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (self->media, "nt-editor-media");
  gtk_box_append (GTK_BOX (self->content), self->media);
  title = text_field (self, _ ("Title"), "nt-title", &self->title_hint);
  self->title = g_object_get_data (G_OBJECT (title), "nt-view");
  g_signal_connect (gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->title)), "changed", G_CALLBACK (on_title_changed),
                    self);
  gtk_event_controller_set_propagation_phase (title_keys, GTK_PHASE_CAPTURE);
  g_signal_connect (title_keys, "key-pressed", G_CALLBACK (on_title_key), self);
  gtk_widget_add_controller (self->title, title_keys);
  gtk_box_append (GTK_BOX (self->content), title);
  body = text_field (self, _ ("Note"), "nt-body", &self->body_hint);
  self->body = g_object_get_data (G_OBJECT (body), "nt-view");
  gtk_widget_set_vexpand (body, FALSE);
  g_signal_connect (gtk_text_view_get_buffer (GTK_TEXT_VIEW (self->body)), "changed", G_CALLBACK (on_body_changed),
                    self);
  gtk_box_append (GTK_BOX (self->content), body);
  self->audio = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  gtk_widget_add_css_class (self->audio, "nt-editor-audio");
  gtk_box_append (GTK_BOX (self->content), self->audio);
  self->chips = nt_wrap_new (8);
  gtk_widget_add_css_class (self->chips, "nt-editor-chips");
  gtk_box_append (GTK_BOX (self->content), self->chips);
  /* in the Trash, a tap on the note says why it does not open to be typed in */
  g_signal_connect (trash_tap, "released", G_CALLBACK (on_trash_tap), self);
  gtk_widget_add_controller (self->content, GTK_EVENT_CONTROLLER (trash_tap));
  self->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroll), self->content);
  gtk_widget_set_vexpand (self->scroll, TRUE);

  /* the foot: +, colours, when it was edited, undo, redo, ⋮ (and Close, floating) */
  gtk_widget_add_css_class (bottom, "nt-editor-bottom");
  self->plus = bar_button (self, "nt-fa-plus-symbolic", _ ("Add"), G_CALLBACK (on_plus));
  self->palette = bar_button (self, "nt-fa-palette-symbolic", _ ("Colour and background"), G_CALLBACK (on_palette));
  self->edited = nt_label_new ("", "nt-edited", FALSE);
  gtk_label_set_xalign (GTK_LABEL (self->edited), 0.5);
  gtk_label_set_ellipsize (GTK_LABEL (self->edited), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (self->edited, TRUE);
  self->undo = bar_button (self, "nt-fa-arrow-rotate-left-symbolic", _ ("Undo"), G_CALLBACK (on_undo));
  self->redo = bar_button (self, "nt-fa-arrow-rotate-right-symbolic", _ ("Redo"), G_CALLBACK (on_redo));
  self->more = bar_button (self, "vibeos-more-symbolic", _ ("More options"), G_CALLBACK (on_more));
  gtk_widget_add_css_class (self->more, "vibeos-top-bar-end");
  self->close = vibeos_text_button_new (_ ("Close"));
  g_signal_connect_swapped (self->close, "clicked", G_CALLBACK (on_back), self);
  gtk_widget_set_valign (self->close, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (bottom), self->plus);
  gtk_box_append (GTK_BOX (bottom), self->palette);
  gtk_box_append (GTK_BOX (bottom), self->edited);
  gtk_box_append (GTK_BOX (bottom), self->undo);
  gtk_box_append (GTK_BOX (bottom), self->redo);
  gtk_box_append (GTK_BOX (bottom), self->more);
  gtk_box_append (GTK_BOX (bottom), self->close);

  self->column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (self->column), top);
  gtk_box_append (GTK_BOX (self->column), self->scroll);
  gtk_box_append (GTK_BOX (self->column), bottom);
  gtk_widget_set_parent (self->column, GTK_WIDGET (self));
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, _ ("Note"), -1);
  load (self);
  return GTK_WIDGET (self);
}

NtNote *
nt_editor_get_note (NtEditor *self)
{
  return self->note;
}

void
nt_editor_set_floating (NtEditor *self, gboolean floating)
{
  self->floating = floating;
  if (floating)
    gtk_widget_add_css_class (GTK_WIDGET (self), "floating");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (self), "floating");
  refresh_chrome (self);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
nt_editor_close (NtEditor *self)
{
  int how;

  if (self->closed)
    return;
  self->closed = TRUE;
  g_clear_handle_id (&self->save_id, g_source_remove);
  how = self->closed_as;
  g_object_ref (self);
  if (how == NT_CLOSED_DELETED)
    {
      if (in_store (self))
        nt_store_delete (self->app->store, self->note);
    }
  else if (in_store (self) && nt_note_is_empty (self->note) && !self->note->trashed)
    {
      nt_store_delete (self->app->store, self->note);
      how = NT_CLOSED_DISCARDED;
    }
  else if (how == NT_CLOSED_KEPT && in_store (self) && !self->in_trash)
    {
      /* written as it is; the time only when something changed */
      g_autofree char *now = nt_note_content_snapshot (self->note);

      if (nt_undo_can_undo (self->history))
        nt_store_touch (self->app->store, self->note);
      else
        nt_store_save (self->app->store, self->note);
    }
  g_signal_emit (self, signals[CLOSED], 0, how);
  g_object_unref (self);
}

void
nt_editor_begin (NtEditor *self, NtNewKind kind)
{
  switch (kind)
    {
    case NT_NEW_LIST:
      nt_checklist_focus_new (NT_CHECKLIST (self->list));
      break;
    case NT_NEW_DRAWING:
      add_drawing (self);
      break;
    case NT_NEW_RECORDING:
      add_recording (self);
      break;
    case NT_NEW_IMAGE:
      add_image (self);
      break;
    case NT_NEW_PHOTO:
      take_photo (self);
      break;
    default:
      gtk_widget_grab_focus (self->body);
      break;
    }
}

void
nt_editor_reload (NtEditor *self)
{
  g_autofree char *now = nt_note_content_snapshot (self->note);

  if (self->closed)
    return;
  /* the editor's own writes come back the same */
  if (g_strcmp0 (now, self->shown))
    load (self);
  else
    refresh_chrome (self);
}

void
nt_editor_run_step (NtEditor *self, const char *step)
{
  if (!g_strcmp0 (step, "colors"))
    on_palette (self);
  else if (!g_strcmp0 (step, "plus"))
    on_plus (self);
  else if (!g_strcmp0 (step, "image"))
    add_image (self);
  else if (!g_strcmp0 (step, "gallery"))
    add_gallery_row (self);
  else if (!g_strcmp0 (step, "more"))
    on_more (self);
  else if (!g_strcmp0 (step, "remind"))
    on_remind (self);
  else if (!g_strcmp0 (step, "labels"))
    on_labels (self);
}
