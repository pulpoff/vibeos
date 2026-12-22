/* vg-lock-page: the PIN pad (vg-pages.h): four dots and a keypad. Asking for the PIN, or choosing a new one and
 * giving it twice. */
#include "vg-pages.h"

#include "vg-ui.h"

#include <glib/gi18n.h>
#include <vibeos.h>

/* VgPadBox: the prompt and its dots over the keypad, or beside it when the page is too short for that (a phone held
 * sideways) */
#define VG_TYPE_PAD_BOX (vg_pad_box_get_type ())
G_DECLARE_FINAL_TYPE (VgPadBox, vg_pad_box, VG, PAD_BOX, GtkWidget)

struct _VgPadBox {
  GtkWidget  parent_instance;
  GtkWidget *head, *keys;
};

G_DEFINE_FINAL_TYPE (VgPadBox, vg_pad_box, GTK_TYPE_WIDGET)

#define PAD_GAP 24

static void
vg_pad_box_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                    int *minimum_baseline, int *natural_baseline)
{
  VgPadBox *self = VG_PAD_BOX (widget);
  int head_min, head_nat, keys_min, keys_nat;

  gtk_widget_measure (self->head, orientation, -1, &head_min, &head_nat, NULL, NULL);
  gtk_widget_measure (self->keys, orientation, -1, &keys_min, &keys_nat, NULL, NULL);
  /* the least either way: as wide as the wider when stacked, as tall as the taller side by side; stacked naturally */
  *minimum = MAX (head_min, keys_min);
  *natural = orientation == GTK_ORIENTATION_VERTICAL ? head_nat + PAD_GAP + keys_nat : MAX (head_nat, keys_nat);
}

static void
vg_pad_box_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgPadBox *self = VG_PAD_BOX (widget);
  int head_w, head_h, keys_w, keys_h;

  gtk_widget_measure (self->head, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &head_w, NULL, NULL);
  gtk_widget_measure (self->head, GTK_ORIENTATION_VERTICAL, head_w, NULL, &head_h, NULL, NULL);
  gtk_widget_measure (self->keys, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &keys_w, NULL, NULL);
  gtk_widget_measure (self->keys, GTK_ORIENTATION_VERTICAL, -1, NULL, &keys_h, NULL, NULL);
  if (head_h + PAD_GAP + keys_h <= height || head_w + PAD_GAP + keys_w > width)
    {
      int top = MAX (0, (height - head_h - PAD_GAP - keys_h) / 2);

      head_w = MIN (head_w, width);
      gtk_widget_size_allocate (self->head, &(GtkAllocation) { (width - head_w) / 2, top, head_w, head_h }, -1);
      gtk_widget_size_allocate (self->keys,
                                &(GtkAllocation) { MAX (0, (width - keys_w) / 2), top + head_h + PAD_GAP, keys_w,
                                                   MIN (keys_h, height) }, -1);
    }
  else
    {
      int left = (width - head_w - PAD_GAP - keys_w) / 2;

      gtk_widget_size_allocate (self->head, &(GtkAllocation) { left, MAX (0, (height - head_h) / 2), head_w, head_h },
                                -1);
      gtk_widget_size_allocate (self->keys,
                                &(GtkAllocation) { left + head_w + PAD_GAP, MAX (0, (height - keys_h) / 2), keys_w,
                                                   MIN (keys_h, height) }, -1);
    }
}

static void
vg_pad_box_dispose (GObject *object)
{
  VgPadBox *self = VG_PAD_BOX (object);

  g_clear_pointer (&self->head, gtk_widget_unparent);
  g_clear_pointer (&self->keys, gtk_widget_unparent);
  G_OBJECT_CLASS (vg_pad_box_parent_class)->dispose (object);
}

static void
vg_pad_box_class_init (VgPadBoxClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_pad_box_dispose;
  GTK_WIDGET_CLASS (klass)->measure = vg_pad_box_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = vg_pad_box_size_allocate;
}

static void
vg_pad_box_init (VgPadBox *self)
{
}

static GtkWidget *
vg_pad_box_new (GtkWidget *head, GtkWidget *keys)
{
  VgPadBox *self = g_object_new (VG_TYPE_PAD_BOX, NULL);

  self->head = head;
  self->keys = keys;
  gtk_widget_set_parent (head, GTK_WIDGET (self));
  gtk_widget_set_parent (keys, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

typedef struct {
  GtkWidget     *page, *prompt, *dots[VG_LOCK_PIN_LENGTH], *error;
  gboolean       check, busy;
  GString       *pin;
  char          *first;       /* choosing: the PIN given once */
  VgLockDone     done;
  gpointer       data;
  GDestroyNotify destroy;
  gboolean       finished;
} Pad;

static void
show_dots (Pad *p)
{
  for (int i = 0; i < VG_LOCK_PIN_LENGTH; i++)
    if ((gsize) i < p->pin->len)
      gtk_widget_add_css_class (p->dots[i], "filled");
    else
      gtk_widget_remove_css_class (p->dots[i], "filled");
}

static void
finish (Pad *p, gboolean ok)
{
  p->finished = TRUE;
  if (p->done)
    p->done (ok, p->data);
  if (gtk_widget_get_root (p->page))
    vg_ui_pop (p->page);
}

static void
say (Pad *p, const char *error)
{
  gtk_label_set_text (GTK_LABEL (p->error), error ? error : "");
}

static void
on_checked (gboolean ok, int wait, gpointer data)
{
  GtkWidget *page = data;
  Pad *p = g_object_get_data (G_OBJECT (page), "vg-pad");

  /* gone back from while it was checked: nothing opens (the page, freed, says it was not given) */
  if (p && !gtk_widget_get_root (page))
    p->busy = FALSE;
  else if (p)
    {
      p->busy = FALSE;
      if (ok)
        finish (p, TRUE);
      else
        {
          g_autofree char *text = wait ? g_strdup_printf (ngettext ("Too many tries: wait %d second",
                                                                    "Too many tries: wait %d seconds", wait), wait)
                                       : g_strdup (_("That PIN is not right"));

          g_string_truncate (p->pin, 0);
          show_dots (p);
          say (p, text);
        }
    }
  g_object_unref (page);
}

static void
on_set (gboolean ok, int wait, gpointer data)
{
  GtkWidget *page = data;
  Pad *p = g_object_get_data (G_OBJECT (page), "vg-pad");

  if (p)
    {
      p->busy = FALSE;
      finish (p, TRUE);
    }
  g_object_unref (page);
}

static void
complete (Pad *p)
{
  if (p->check)
    {
      p->busy = TRUE;
      vg_lock_check_async (vg_app ()->lock, p->pin->str, on_checked, g_object_ref (p->page));
      return;
    }
  if (!p->first)
    {
      p->first = g_strdup (p->pin->str);
      g_string_truncate (p->pin, 0);
      show_dots (p);
      gtk_label_set_text (GTK_LABEL (p->prompt), _("Give the PIN again"));
      say (p, NULL);
      return;
    }
  if (!g_str_equal (p->first, p->pin->str))
    {
      g_clear_pointer (&p->first, g_free);
      g_string_truncate (p->pin, 0);
      show_dots (p);
      gtk_label_set_text (GTK_LABEL (p->prompt), _("Choose a PIN of 4 digits"));
      say (p, _("The two PINs were not the same. Start again."));
      return;
    }
  p->busy = TRUE;
  vg_lock_set_pin_async (vg_app ()->lock, p->pin->str, on_set, g_object_ref (p->page));
}

static void
press (Pad *p, int digit)
{
  if (p->busy)
    return;
  if (digit < 0)
    {
      if (p->pin->len)
        g_string_truncate (p->pin, p->pin->len - 1);
    }
  else if (p->pin->len < VG_LOCK_PIN_LENGTH)
    g_string_append_c (p->pin, '0' + digit);
  show_dots (p);
  if (p->pin->len == VG_LOCK_PIN_LENGTH)
    complete (p);
}

static void
on_key_clicked (GtkWidget *button, Pad *p)
{
  press (p, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (button), "vg-digit")));
}

static gboolean
on_key (GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, Pad *p)
{
  gunichar c = gdk_keyval_to_unicode (keyval);

  if (c >= '0' && c <= '9')
    {
      press (p, c - '0');
      return TRUE;
    }
  if (keyval == GDK_KEY_BackSpace)
    {
      press (p, -1);
      return TRUE;
    }
  return FALSE;
}

static void
pad_free (gpointer data)
{
  Pad *p = data;

  if (!p->finished && p->done)
    p->done (FALSE, p->data);
  if (p->destroy)
    p->destroy (p->data);
  g_string_free (p->pin, TRUE);
  g_free (p->first);
  g_free (p);
}

GtkWidget *
vg_lock_page_new (gboolean check, const char *title, VgLockDone done, gpointer data, GDestroyNotify destroy)
{
  Pad *p = g_new0 (Pad, 1);
  GtkWidget *head = gtk_box_new (GTK_ORIENTATION_VERTICAL, 16), *dots = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *grid = gtk_grid_new (), *box = vg_pad_box_new (head, grid);
  GtkEventController *keys = gtk_event_controller_key_new ();

  p->check = check;
  p->done = done;
  p->data = data;
  p->destroy = destroy;
  p->pin = g_string_new (NULL);
  p->page = vg_ui_page_new (title, TRUE, box, NULL);
  gtk_widget_add_css_class (p->page, "vg-lock-page");
  g_object_set_data_full (G_OBJECT (p->page), "vg-pad", p, pad_free);

  gtk_widget_set_vexpand (box, TRUE);
  gtk_widget_set_valign (head, GTK_ALIGN_CENTER);
  p->prompt = gtk_label_new (check ? _("Give your PIN") : _("Choose a PIN of 4 digits"));
  gtk_widget_add_css_class (p->prompt, "vg-pad-prompt");
  gtk_box_append (GTK_BOX (head), p->prompt);
  for (int i = 0; i < VG_LOCK_PIN_LENGTH; i++)
    {
      p->dots[i] = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_widget_add_css_class (p->dots[i], "vg-pad-dot");
      gtk_box_append (GTK_BOX (dots), p->dots[i]);
    }
  gtk_widget_set_halign (dots, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (head), dots);
  p->error = gtk_label_new (NULL);
  gtk_widget_add_css_class (p->error, "vg-pad-error");
  gtk_label_set_wrap (GTK_LABEL (p->error), TRUE);
  gtk_label_set_justify (GTK_LABEL (p->error), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (head), p->error);
  gtk_grid_set_row_spacing (GTK_GRID (grid), 8);
  gtk_grid_set_column_spacing (GTK_GRID (grid), 24);
  for (int k = 0; k < 12; k++)
    {
      int digit = k < 9 ? k + 1 : k == 10 ? 0 : k == 11 ? -1 : -2;
      GtkWidget *button;

      if (digit == -2)
        continue;
      if (digit == -1)
        button = vg_ui_icon_button ("vg-delete-left-symbolic", _("Delete"));
      else
        {
          g_autofree char *label = g_strdup_printf ("%d", digit);

          button = vibeos_pressable_new (gtk_label_new (label));
          vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_CIRCLE, 32);
          gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
        }
      gtk_widget_add_css_class (button, "vg-pad-key");
      gtk_widget_set_size_request (button, 72, 56);
      g_object_set_data (G_OBJECT (button), "vg-digit", GINT_TO_POINTER (digit));
      g_signal_connect (button, "clicked", G_CALLBACK (on_key_clicked), p);
      gtk_grid_attach (GTK_GRID (grid), button, k % 3, k / 3, 1, 1);
    }
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key), p);
  gtk_widget_add_controller (p->page, keys);
  gtk_widget_set_focusable (p->page, TRUE);
  return p->page;
}
