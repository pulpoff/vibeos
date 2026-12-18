/* A note on the main screen (nt-card.h). */
#include "nt-card.h"
#include "nt-format.h"
#include "nt-palette.h"
#include "nt-remind.h"
#include "nt-widgets.h"

#include <glib/gi18n.h>
#include <vibeos.h>

#define RADIUS 12

struct _NtCard {
  GtkWidget parent;
  NtStore *store;
  NtNote *note;
  GtkWidget *pressable, *box;
  gboolean selected, wide;
};

enum { TAPPED, HELD, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (NtCard, nt_card, GTK_TYPE_WIDGET)

static void
nt_card_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                 int *minimum_baseline, int *natural_baseline)
{
  gtk_widget_measure (NT_CARD (widget)->pressable, orientation, for_size, minimum, natural, NULL, NULL);
}

static GtkSizeRequestMode
nt_card_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
nt_card_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  gtk_widget_allocate (NT_CARD (widget)->pressable, width, height, baseline, NULL);
}

static void
nt_card_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NtCard *self = NT_CARD (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GskRoundedRect outline;
  GdkRGBA fill = nt_palette_fill (self->note->color);

  gsk_rounded_rect_init_from_rect (&outline, &GRAPHENE_RECT_INIT (0, 0, w, h), RADIUS);
  gtk_snapshot_push_rounded_clip (snapshot, &outline);
  if (self->note->color != NT_COLOR_DEFAULT)
    gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (0, 0, w, h));
  if (self->note->background != NT_BACKGROUND_NONE)
    {
      GdkRGBA ink = nt_palette_ink (self->note->color);

      nt_palette_draw_background (snapshot, widget, self->note->background, w, h, &ink);
    }
  gtk_widget_snapshot_child (widget, self->pressable, snapshot);
  gtk_snapshot_pop (snapshot);
  /* the outline: the page's notes have one, a coloured note none; a selected one a thick one */
  if (self->selected || self->note->color == NT_COLOR_DEFAULT)
    {
      float line = self->selected ? 2.5f : 1.0f;
      GdkRGBA ink = self->selected ? vibeos_color (VIBEOS_ON_SURFACE) : vibeos_color (VIBEOS_OUTLINE_VARIANT);
      float widths[4] = { line, line, line, line };
      GdkRGBA inks[4] = { ink, ink, ink, ink };
      GskRoundedRect border;

      gsk_rounded_rect_init_from_rect (&border, &GRAPHENE_RECT_INIT (0, 0, w, h), RADIUS);
      gtk_snapshot_append_border (snapshot, &border, widths, inks);
    }
}

static void
nt_card_dispose (GObject *object)
{
  NtCard *self = NT_CARD (object);

  g_clear_pointer (&self->pressable, gtk_widget_unparent);
  g_clear_pointer (&self->note, nt_note_unref);
  g_clear_object (&self->store);
  G_OBJECT_CLASS (nt_card_parent_class)->dispose (object);
}

static void
nt_card_class_init (NtCardClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = nt_card_dispose;
  widget_class->measure = nt_card_measure;
  widget_class->get_request_mode = nt_card_request_mode;
  widget_class->size_allocate = nt_card_size_allocate;
  widget_class->snapshot = nt_card_snapshot;
  gtk_widget_class_set_css_name (widget_class, "nt-card");
  signals[TAPPED] = g_signal_new ("tapped", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                  G_TYPE_NONE, 0);
  signals[HELD] = g_signal_new ("held", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                G_TYPE_NONE, 0);
}

static void
on_clicked (NtCard *self)
{
  g_signal_emit (self, signals[TAPPED], 0);
}

static void
on_long_pressed (NtCard *self)
{
  g_signal_emit (self, signals[HELD], 0);
}

static void
nt_card_init (NtCard *self)
{
  self->box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->pressable = vibeos_pressable_new (self->box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->pressable), VIBEOS_RIPPLE_BOUNDED, RADIUS);
  gtk_widget_set_parent (self->pressable, GTK_WIDGET (self));
  g_signal_connect_swapped (self->pressable, "clicked", G_CALLBACK (on_clicked), self);
  g_signal_connect_swapped (self->pressable, "long-pressed", G_CALLBACK (on_long_pressed), self);
}

/* ---- its content ---------------------------------------------------------------------------------------------- */

static GtkWidget *
media (NtCard *self)
{
  g_autoptr(GPtrArray) pictures = g_ptr_array_new ();
  GtkWidget *box;
  guint shown;

  for (guint i = 0; i < self->note->attachments->len; i++)
    {
      NtAttachment *a = self->note->attachments->pdata[i];

      if (a->kind == NT_ATTACHMENT_IMAGE || a->kind == NT_ATTACHMENT_DRAWING)
        g_ptr_array_add (pictures, a);
    }
  if (!pictures->len)
    return NULL;
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_add_css_class (box, "nt-card-media");
  /* one: as wide as the card, its own shape; more: rows of up to three, the first row the first one or two */
  shown = MIN (pictures->len, 6);
  for (guint i = 0; i < shown;)
    {
      guint in_row = i == 0 ? (shown == 1 ? 1 : (shown == 2 || shown == 4 ? 2 : 1)) : MIN (3, shown - i);
      GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);

      gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
      for (guint k = 0; k < in_row; k++, i++)
        {
          NtAttachment *a = pictures->pdata[i];
          g_autofree char *path = nt_store_attachment_path (self->store, self->note, a->file);
          GtkWidget *picture = nt_picture_new (path, in_row == 1 ? a->width : 1, in_row == 1 ? a->height : 1,
                                               in_row == 1 ? 1.6 : 1.0, 480);

          gtk_widget_set_hexpand (picture, TRUE);
          if (a->kind == NT_ATTACHMENT_DRAWING)
            gtk_widget_add_css_class (picture, "nt-drawing");
          gtk_box_append (GTK_BOX (row), picture);
        }
      gtk_box_append (GTK_BOX (box), row);
    }
  return box;
}

static void
add_items (NtCard *self, GtkWidget *content)
{
  gboolean checked_last = TRUE;
  g_autoptr(GPtrArray) view = nt_note_items_in_view (self->note, checked_last);
  guint unchecked = self->note->items->len - nt_note_count_checked (self->note), shown = 0;
  guint max = self->wide ? NT_CARD_ITEMS + 4 : NT_CARD_ITEMS;

  for (guint i = 0; i < view->len && shown < max; i++)
    {
      NtItem *item = view->pdata[i];
      GtkWidget *row, *check, *label;

      /* the card shows what is left to do; the checked ones are counted under it */
      if (item->checked && unchecked > 0)
        break;
      row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
      check = nt_check_new (item->checked, 18);
      label = nt_label_new (item->text, item->checked ? "nt-card-item nt-checked" : "nt-card-item", TRUE);
      nt_check_set_static (NT_CHECK (check), TRUE);
      gtk_widget_set_valign (check, GTK_ALIGN_START);
      gtk_widget_set_hexpand (label, TRUE);
      gtk_label_set_lines (GTK_LABEL (label), 2);
      gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
      if (item->indent)
        gtk_widget_set_margin_start (row, 20);
      gtk_box_append (GTK_BOX (row), check);
      gtk_box_append (GTK_BOX (row), label);
      gtk_box_append (GTK_BOX (content), row);
      shown++;
    }
  if (shown < unchecked)
    gtk_box_append (GTK_BOX (content), nt_label_new ("…", "nt-card-more", FALSE));
  if (nt_note_count_checked (self->note) > 0 && unchecked > 0)
    {
      guint n = nt_note_count_checked (self->note);
      /* TRANSLATORS: under a checklist on a card: how many of its items are ticked */
      g_autofree char *text = g_strdup_printf (g_dngettext (NULL, "+ %u checked item", "+ %u checked items", n), n);

      gtk_box_append (GTK_BOX (content), nt_label_new (text, "nt-card-more", FALSE));
    }
}

static GtkWidget *
chips (NtCard *self)
{
  GtkWidget *flow = nt_wrap_new (6);
  gint64 now = g_get_real_time () / G_USEC_PER_SEC;
  guint labels = 0;

  gtk_widget_set_can_target (flow, FALSE);
  gtk_widget_add_css_class (flow, "nt-card-chips");
  if (self->note->reminder.time)
    {
      gint64 shown = nt_remind_shown_time (&self->note->reminder, now);
      g_autofree char *text = nt_format_reminder (shown, now);

      nt_wrap_append (NT_WRAP (flow),
                           nt_chip_new (self->note->reminder.repeat != NT_REPEAT_NONE ? "nt-fa-repeat-symbolic"
                                                                                     : "nt-fa-bell-symbolic",
                                        text, nt_remind_is_past (&self->note->reminder, now)));
    }
  for (guint i = 0; i < self->note->labels->len; i++)
    {
      NtLabel *label = nt_store_find_label (self->store, self->note->labels->pdata[i]);

      if (!label)
        continue;
      if (labels == 2 && self->note->labels->len > 3)
        {
          g_autofree char *more = g_strdup_printf ("+%u", self->note->labels->len - 2);

          nt_wrap_append (NT_WRAP (flow), nt_chip_new (NULL, more, FALSE));
          break;
        }
      nt_wrap_append (NT_WRAP (flow), nt_chip_new (NULL, label->name, FALSE));
      labels++;
    }
  if (!gtk_widget_get_first_child (flow))
    {
      g_object_ref_sink (flow);
      g_object_unref (flow);
      return NULL;
    }
  return flow;
}

void
nt_card_update (NtCard *self)
{
  GtkWidget *child, *content, *m, *c;
  NtNote *note = self->note;
  gboolean has_text;

  while ((child = gtk_widget_get_first_child (self->box)))
    gtk_box_remove (GTK_BOX (self->box), child);
  m = media (self);
  if (m)
    gtk_box_append (GTK_BOX (self->box), m);
  content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_add_css_class (content, "nt-card-content");
  if (*note->title)
    {
      GtkWidget *title = nt_label_new (note->title, "nt-card-title", TRUE);

      gtk_label_set_lines (GTK_LABEL (title), 3);
      gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
      gtk_box_append (GTK_BOX (content), title);
    }
  has_text = note->is_list ? note->items->len > 0 : *note->text != '\0';
  if (note->is_list)
    add_items (self, content);
  else if (*note->text)
    {
      GtkWidget *body = nt_label_new (note->text, "nt-card-body", TRUE);

      gtk_label_set_lines (GTK_LABEL (body), self->wide ? NT_CARD_LINES_WIDE : NT_CARD_LINES);
      gtk_label_set_ellipsize (GTK_LABEL (body), PANGO_ELLIPSIZE_END);
      gtk_box_append (GTK_BOX (content), body);
    }
  for (guint i = 0; i < note->attachments->len; i++)
    {
      NtAttachment *a = note->attachments->pdata[i];

      if (a->kind == NT_ATTACHMENT_AUDIO)
        {
          g_autofree char *length = nt_format_duration (a->duration);

          gtk_box_append (GTK_BOX (content), nt_chip_new ("nt-fa-microphone-symbolic", length, FALSE));
          break;
        }
    }
  c = chips (self);
  if (c)
    gtk_box_append (GTK_BOX (content), c);
  /* a note of pictures alone has no text band under them, but for its chips */
  if (gtk_widget_get_first_child (content) || !m)
    gtk_box_append (GTK_BOX (self->box), content);
  else
    g_object_ref_sink (content), g_object_unref (content);
  if (!*note->title && !has_text && !m && !gtk_widget_get_first_child (content))
    gtk_box_append (GTK_BOX (content), nt_label_new (_ ("Empty note"), "nt-card-body nt-dim", FALSE));
  if (note->background != NT_BACKGROUND_NONE)
    gtk_widget_add_css_class (GTK_WIDGET (self), "nt-has-background");
  else
    gtk_widget_remove_css_class (GTK_WIDGET (self), "nt-has-background");
  {
    /* a screen reader hears the title and the start of the text */
    g_autofree char *plain = nt_note_to_plain_text (note);

    gtk_accessible_update_property (GTK_ACCESSIBLE (self->pressable), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                    *plain ? plain : _ ("Empty note"), -1);
  }
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

GtkWidget *
nt_card_new (NtStore *store, NtNote *note)
{
  NtCard *self = g_object_new (NT_TYPE_CARD, NULL);

  self->store = g_object_ref (store);
  self->note = nt_note_ref (note);
  nt_card_update (self);
  return GTK_WIDGET (self);
}

NtNote *
nt_card_get_note (NtCard *self)
{
  return self->note;
}

void
nt_card_set_selected (NtCard *self, gboolean selected)
{
  if (self->selected == selected)
    return;
  self->selected = selected;
  gtk_accessible_update_state (GTK_ACCESSIBLE (self->pressable), GTK_ACCESSIBLE_STATE_SELECTED, selected, -1);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

gboolean
nt_card_get_selected (NtCard *self)
{
  return self->selected;
}

void
nt_card_set_wide (NtCard *self, gboolean wide)
{
  if (self->wide == wide)
    return;
  self->wide = wide;
  nt_card_update (self);
}
