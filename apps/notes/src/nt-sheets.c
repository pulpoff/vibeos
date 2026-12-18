/* The bottom sheets (nt-sheets.h). */
#include "nt-sheets.h"
#include "nt-palette.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include <fcntl.h>
#include <gio/gunixfdlist.h>
#include <glib/gi18n.h>
#include <unistd.h>
#include <spongy-gtk.h>
#include <vibeos.h>

/* ---- a swatch: a colour or a background in a circle, ticked when chosen ----------------------------------------- */

#define NT_TYPE_SWATCH (nt_swatch_get_type ())
G_DECLARE_FINAL_TYPE (NtSwatch, nt_swatch, NT, SWATCH, GtkWidget)

struct _NtSwatch {
  GtkWidget parent;
  int color, background;        /* background -1: a colour's swatch */
  int fill_color;               /* a background's swatch is on the note's colour */
  gboolean chosen;
};

G_DEFINE_FINAL_TYPE (NtSwatch, nt_swatch, GTK_TYPE_WIDGET)

#define SWATCH 44

static void
nt_swatch_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = SWATCH + 8;
}

static void
nt_swatch_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  NtSwatch *self = NT_SWATCH (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  float d = SWATCH, x = (w - d) / 2, y = (h - d) / 2;
  GskRoundedRect circle;
  GdkRGBA fill, line = vibeos_color (self->chosen ? VIBEOS_PRIMARY : VIBEOS_OUTLINE_VARIANT);
  GdkRGBA ink = vibeos_color (VIBEOS_ON_SURFACE_VARIANT);
  float lw = self->chosen ? 2.5f : 1.0f;
  float widths[4] = { lw, lw, lw, lw };
  GdkRGBA lines[4] = { line, line, line, line };
  gboolean plain = self->background < 0 ? self->color == NT_COLOR_DEFAULT : self->background == NT_BACKGROUND_NONE;

  fill = nt_palette_fill (self->background < 0 ? self->color : self->fill_color);
  gsk_rounded_rect_init_from_rect (&circle, &GRAPHENE_RECT_INIT (x, y, d, d), d / 2);
  gtk_snapshot_push_rounded_clip (snapshot, &circle);
  gtk_snapshot_append_color (snapshot, &fill, &GRAPHENE_RECT_INIT (x, y, d, d));
  if (self->background > 0)
    {
      const char *const *glyphs = nt_palette_background_glyphs (self->background);
      GdkRGBA art = nt_palette_ink (self->fill_color);

      art.alpha = 0.6f;
      vibeos_snapshot_icon (snapshot, widget, glyphs[0], x + d * 0.22, y + d * 0.22, d * 0.56, &art);
    }
  gtk_snapshot_pop (snapshot);
  if (plain && !self->chosen)
    vibeos_snapshot_icon (snapshot, widget, self->background < 0 ? "nt-fa-droplet-slash-symbolic" : "nt-fa-ban-symbolic",
                          x + d * 0.28, y + d * 0.28, d * 0.44, &ink);
  if (self->chosen)
    {
      GdkRGBA tick = vibeos_color (VIBEOS_PRIMARY);
      GskRoundedRect badge;
      GdkRGBA on = vibeos_color (VIBEOS_ON_PRIMARY);

      /* a tick in a small disc at the top end, as a chosen swatch has */
      gsk_rounded_rect_init_from_rect (&badge, &GRAPHENE_RECT_INIT (x + d - 16, y - 2, 18, 18), 9);
      gtk_snapshot_push_rounded_clip (snapshot, &badge);
      gtk_snapshot_append_color (snapshot, &tick, &badge.bounds);
      gtk_snapshot_pop (snapshot);
      vibeos_snapshot_icon (snapshot, widget, "nt-fa-check-symbolic", x + d - 13, y + 1, 12, &on);
    }
  gtk_snapshot_append_border (snapshot, &circle, widths, lines);
}

static void
nt_swatch_class_init (NtSwatchClass *klass)
{
  GTK_WIDGET_CLASS (klass)->measure = nt_swatch_measure;
  GTK_WIDGET_CLASS (klass)->snapshot = nt_swatch_snapshot;
  gtk_widget_class_set_accessible_role (GTK_WIDGET_CLASS (klass), GTK_ACCESSIBLE_ROLE_RADIO);
}

static void
nt_swatch_init (NtSwatch *self)
{
}

/* ---- the colours ------------------------------------------------------------------------------------------------- */

typedef struct {
  NtSheetColor picked;
  gpointer data;
  int color, background;
  gboolean backgrounds;
  GPtrArray *colors, *backs;    /* the swatches */
} Colors;

static void
colors_free (Colors *c)
{
  g_ptr_array_unref (c->colors);
  g_ptr_array_unref (c->backs);
  g_free (c);
}

static void
sync_swatches (Colors *c)
{
  for (guint i = 0; i < c->colors->len; i++)
    {
      NtSwatch *s = c->colors->pdata[i];

      s->chosen = s->color == c->color;
      gtk_accessible_update_state (GTK_ACCESSIBLE (s), GTK_ACCESSIBLE_STATE_CHECKED,
                                   s->chosen ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
      gtk_widget_queue_draw (GTK_WIDGET (s));
    }
  for (guint i = 0; i < c->backs->len; i++)
    {
      NtSwatch *s = c->backs->pdata[i];

      s->chosen = s->background == c->background;
      s->fill_color = c->color < 0 ? NT_COLOR_DEFAULT : c->color;
      gtk_accessible_update_state (GTK_ACCESSIBLE (s), GTK_ACCESSIBLE_STATE_CHECKED,
                                   s->chosen ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
      gtk_widget_queue_draw (GTK_WIDGET (s));
    }
}

static void
on_swatch (GtkWidget *pressable, Colors *c)
{
  NtSwatch *s = NT_SWATCH (vibeos_pressable_get_child (VIBEOS_PRESSABLE (pressable)));

  if (s->background < 0)
    {
      c->color = s->color;
      c->picked (s->color, -1, c->data);
    }
  else
    {
      c->background = s->background;
      c->picked (-1, s->background, c->data);
    }
  sync_swatches (c);
}

static GtkWidget *
swatch_new (Colors *c, int color, int background, const char *name)
{
  NtSwatch *s = g_object_new (NT_TYPE_SWATCH, NULL);
  GtkWidget *pressable = vibeos_pressable_new (GTK_WIDGET (s));

  s->color = color;
  s->background = background;
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (pressable), VIBEOS_RIPPLE_CIRCLE, SWATCH / 2 + 4);
  gtk_accessible_update_property (GTK_ACCESSIBLE (pressable), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  gtk_widget_set_tooltip_text (pressable, name);
  g_signal_connect (pressable, "clicked", G_CALLBACK (on_swatch), c);
  g_ptr_array_add (background < 0 ? c->colors : c->backs, s);
  return pressable;
}

static GtkWidget *
strip (GtkWidget *row)
{
  GtkWidget *scroll = spongy_scroll_view_new ();

  gtk_orientable_set_orientation (GTK_ORIENTABLE (scroll), GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_add_css_class (row, "nt-swatches");
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), row);
  return scroll;
}

GtkWidget *
nt_sheet_colors (GtkWidget *parent, int color, int background, gboolean backgrounds, NtSheetColor picked,
                 gpointer data)
{
  GtkWidget *sheet = vibeos_sheet_new (NULL);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
  Colors *c = g_new0 (Colors, 1);

  c->picked = picked;
  c->data = data;
  c->color = color;
  c->background = background;
  c->colors = g_ptr_array_new ();
  c->backs = g_ptr_array_new ();
  g_object_set_data_full (G_OBJECT (sheet), "nt-colors", c, (GDestroyNotify) colors_free);
  gtk_widget_add_css_class (box, "nt-colors");
  gtk_box_append (GTK_BOX (box), nt_label_new (_ ("Colour"), "nt-sheet-caption", FALSE));
  for (int i = 0; i < NT_N_COLORS; i++)
    gtk_box_append (GTK_BOX (row), swatch_new (c, i, -1, nt_palette_color_name (i)));
  gtk_box_append (GTK_BOX (box), strip (row));
  if (backgrounds)
    {
      row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 2);
      gtk_box_append (GTK_BOX (box), nt_label_new (_ ("Background"), "nt-sheet-caption", FALSE));
      for (int i = 0; i < NT_N_BACKGROUNDS; i++)
        gtk_box_append (GTK_BOX (row), swatch_new (c, -1, i, nt_palette_background_name (i)));
      gtk_box_append (GTK_BOX (box), strip (row));
    }
  sync_swatches (c);
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), box);
  vibeos_sheet_set_content_width (VIBEOS_SHEET (sheet), 600);
  vibeos_sheet_present (VIBEOS_SHEET (sheet), parent);
  return sheet;
}

/* ---- a sheet of rows --------------------------------------------------------------------------------------------- */

static void
on_row (GtkWidget *row, gpointer data)
{
  const NtSheetRow *r = g_object_get_data (G_OBJECT (row), "nt-row");
  GtkWidget *sheet = gtk_widget_get_ancestor (row, VIBEOS_TYPE_SHEET);

  /* the action after the sheet started closing: what it opens comes over the window, not under the sheet */
  if (sheet)
    vibeos_sheet_close (VIBEOS_SHEET (sheet));
  r->action (data);
}

GtkWidget *
nt_sheet_rows (GtkWidget *parent, const char *title, const NtSheetRow *rows, gpointer data)
{
  GtkWidget *sheet = vibeos_sheet_new (title);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  guint n = 0;
  NtSheetRow *copy;

  while (rows[n].label)
    n++;
  /* the rows kept with the sheet: the caller's may be on its stack */
  copy = g_memdup2 (rows, sizeof (NtSheetRow) * (n + 1));
  g_object_set_data_full (G_OBJECT (sheet), "nt-rows", copy, g_free);
  gtk_widget_add_css_class (box, "nt-sheet-rows");
  for (guint i = 0; i < n; i++)
    {
      GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      GtkWidget *icon = gtk_image_new_from_icon_name (copy[i].icon);
      GtkWidget *row;

      gtk_image_set_pixel_size (GTK_IMAGE (icon), 20);
      gtk_widget_add_css_class (icon, "nt-sheet-icon");
      gtk_box_append (GTK_BOX (line), icon);
      gtk_box_append (GTK_BOX (line), nt_label_new (copy[i].label, "nt-sheet-text", FALSE));
      row = vibeos_pressable_new (line);
      gtk_widget_add_css_class (row, "nt-sheet-row");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
      gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, copy[i].label, -1);
      g_object_set_data (G_OBJECT (row), "nt-row", &copy[i]);
      g_signal_connect (row, "clicked", G_CALLBACK (on_row), data);
      gtk_box_append (GTK_BOX (box), row);
    }
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), box);
  vibeos_sheet_present (VIBEOS_SHEET (sheet), parent);
  return sheet;
}

/* ---- Send -------------------------------------------------------------------------------------------------------- */

#define PORTAL_NAME "org.freedesktop.portal.Desktop"
#define PORTAL_PATH "/org/freedesktop/portal/desktop"
#define EMAIL_IFACE "org.freedesktop.portal.Email"

typedef struct {
  GtkWidget *parent;
  NtStore *store;
  NtNote *note;
} Send;

static void
send_free (Send *s)
{
  g_object_unref (s->parent);
  g_object_unref (s->store);
  nt_note_unref (s->note);
  g_free (s);
}

static void
on_composed (GObject *source, GAsyncResult *result, gpointer data)
{
  GtkWidget *parent = data;
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), NULL,
                                                                                 result, &error);

  if (!reply)
    {
      g_warning ("The Email portal did not take the note: %s", error->message);
      nt_window_snackbar (parent, _ ("Could not open the mail app"), NULL, NULL, NULL);
    }
  g_object_unref (parent);
}

static void
send_email (gpointer data)
{
  Send *s = data;
  g_autoptr(GDBusConnection) bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL);
  g_autoptr(GUnixFDList) fds = g_unix_fd_list_new ();
  g_autofree char *body = nt_note_to_plain_text (s->note);
  GVariantBuilder handles, options;
  gboolean any = FALSE;

  if (!bus)
    return;
  /* the title as the subject and the body without it */
  if (*s->note->title && g_str_has_prefix (body, s->note->title))
    {
      char *rest = body + strlen (s->note->title);

      while (*rest == '\n')
        rest++;
      rest = g_strdup (rest);
      g_free (body);
      body = rest;
    }
  g_variant_builder_init (&handles, G_VARIANT_TYPE ("ah"));
  for (guint i = 0; i < s->note->attachments->len; i++)
    {
      NtAttachment *a = s->note->attachments->pdata[i];
      g_autofree char *path = nt_store_attachment_path (s->store, s->note, a->file);
      int fd = open (path, O_RDONLY | O_CLOEXEC);
      int handle;

      if (fd < 0)
        continue;
      handle = g_unix_fd_list_append (fds, fd, NULL);
      close (fd);
      if (handle >= 0)
        {
          g_variant_builder_add (&handles, "h", handle);
          any = TRUE;
        }
    }
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  if (*s->note->title)
    g_variant_builder_add (&options, "{sv}", "subject", g_variant_new_string (s->note->title));
  g_variant_builder_add (&options, "{sv}", "body", g_variant_new_string (body));
  if (any)
    g_variant_builder_add (&options, "{sv}", "attachment_fds", g_variant_builder_end (&handles));
  else
    g_variant_builder_clear (&handles);
  g_dbus_connection_call_with_unix_fd_list (bus, PORTAL_NAME, PORTAL_PATH, EMAIL_IFACE, "ComposeEmail",
                                            g_variant_new ("(sa{sv})", "", &options), G_VARIANT_TYPE ("(o)"),
                                            G_DBUS_CALL_FLAGS_NONE, -1, fds, NULL, on_composed,
                                            g_object_ref (s->parent));
}

static void
send_copy (gpointer data)
{
  Send *s = data;
  g_autofree char *text = nt_note_to_plain_text (s->note);

  gdk_clipboard_set_text (gtk_widget_get_clipboard (s->parent), text);
  nt_window_snackbar (s->parent, _ ("Copied to the clipboard"), NULL, NULL, NULL);
}

static void
on_saved (GObject *source, GAsyncResult *result, gpointer data)
{
  Send *s = data;
  g_autoptr(GFile) file = gtk_file_dialog_save_finish (GTK_FILE_DIALOG (source), result, NULL);
  g_autofree char *text = NULL;
  g_autoptr(GError) error = NULL;

  if (file)
    {
      text = nt_note_to_plain_text (s->note);
      if (g_file_replace_contents (file, text, strlen (text), NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL, &error))
        nt_window_snackbar (s->parent, _ ("Saved"), NULL, NULL, NULL);
      else
        {
          g_warning ("Could not save the note: %s", error->message);
          nt_window_snackbar (s->parent, _ ("Could not save the file"), NULL, NULL, NULL);
        }
    }
  send_free (s);
}

static void
send_file (gpointer data)
{
  Send *s = data;
  g_autoptr(GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autofree char *name = NULL;
  g_autoptr(GString) clean = g_string_new (NULL);
  Send *keep = g_new0 (Send, 1);

  /* the title as the file's name, without what a name cannot have */
  for (const char *p = *s->note->title ? s->note->title : _ ("Note"); *p && clean->len < 60; p++)
    g_string_append_c (clean, strchr ("/\\:*?\"<>|\n\r\t", *p) ? '_' : *p);
  name = g_strconcat (g_strstrip (clean->str), ".txt", NULL);
  gtk_file_dialog_set_initial_name (dialog, name);
  gtk_file_dialog_set_title (dialog, _ ("Save as text"));
  keep->parent = g_object_ref (s->parent);
  keep->store = g_object_ref (s->store);
  keep->note = nt_note_ref (s->note);
  gtk_file_dialog_save (dialog, GTK_WINDOW (gtk_widget_get_root (s->parent)), NULL, on_saved, keep);
}

void
nt_sheet_send (GtkWidget *parent, NtStore *store, NtNote *note)
{
  static const NtSheetRow rows[] = {
    { "nt-fa-envelope-symbolic", N_ ("Send by email"), send_email },
    { "nt-fa-copy-symbolic", N_ ("Copy to clipboard"), send_copy },
    { "nt-fa-floppy-disk-symbolic", N_ ("Save as text file"), send_file },
    { NULL },
  };
  NtSheetRow translated[G_N_ELEMENTS (rows)];
  Send *s = g_new0 (Send, 1);
  GtkWidget *sheet;

  for (guint i = 0; i < G_N_ELEMENTS (rows); i++)
    {
      translated[i] = rows[i];
      if (rows[i].label)
        translated[i].label = _(rows[i].label);
    }
  s->parent = g_object_ref (parent);
  s->store = g_object_ref (store);
  s->note = nt_note_ref (note);
  sheet = nt_sheet_rows (parent, _ ("Send"), translated, s);
  g_object_set_data_full (G_OBJECT (sheet), "nt-send", s, (GDestroyNotify) send_free);
}
