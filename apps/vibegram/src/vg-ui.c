/* vg-ui: what VibeGram's pages share (vg-ui.h). */
#include "vg-ui.h"

#include <dlfcn.h>
#include <glib/gi18n.h>
#include <vibeos.h>

static void
on_back (GtkWidget *bar, gpointer data)
{
  vg_ui_pop (bar);
}

GtkWidget *
vg_ui_page_new (const char *title, gboolean back, GtkWidget *body, GtkWidget **bar_out)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new (title);

  gtk_widget_add_css_class (page, "vg-page");
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), back);
  if (back)
    g_signal_connect (bar, "back", G_CALLBACK (on_back), NULL);
  gtk_box_append (GTK_BOX (page), bar);
  if (body)
    {
      gtk_widget_set_vexpand (body, TRUE);
      gtk_box_append (GTK_BOX (page), body);
    }
  if (bar_out)
    *bar_out = bar;
  return page;
}

typedef void (*PageFunc) (GtkWidget *window, GtkWidget *page);

void
vg_ui_push (GtkWidget *from, GtkWidget *page)
{
  GtkRoot *root = gtk_widget_get_root (from);
  PageFunc push = root ? g_object_get_data (G_OBJECT (root), "vg-push") : NULL;

  if (push)
    push (GTK_WIDGET (root), page);
}

void
vg_ui_pop (GtkWidget *from)
{
  GtkRoot *root = gtk_widget_get_root (from);
  PageFunc pop = root ? g_object_get_data (G_OBJECT (root), "vg-pop") : NULL;

  if (pop)
    pop (GTK_WIDGET (root), from);
}

void
vg_ui_toast (GtkWidget *from, const char *text)
{
  GtkRoot *root = from ? gtk_widget_get_root (from) : NULL;
  GtkWidget *snackbar = root ? g_object_get_data (G_OBJECT (root), "vg-snackbar") : NULL;

  if (snackbar)
    vibeos_snackbar_show (VIBEOS_SNACKBAR (snackbar), text, NULL, NULL, NULL, VIBEOS_SNACKBAR_SHORT);
}

GtkWidget *
vg_ui_empty_state (const char *icon, const char *title, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *heading = gtk_label_new (title), *body = gtk_label_new (text);

  gtk_image_set_pixel_size (GTK_IMAGE (image), 56);
  gtk_widget_add_css_class (image, "vg-empty-icon");
  gtk_widget_add_css_class (heading, "vibeos-title-large");
  gtk_widget_add_css_class (body, "vg-empty-text");
  gtk_label_set_wrap (GTK_LABEL (heading), TRUE);
  gtk_label_set_justify (GTK_LABEL (heading), GTK_JUSTIFY_CENTER);
  gtk_label_set_wrap (GTK_LABEL (body), TRUE);
  gtk_label_set_justify (GTK_LABEL (body), GTK_JUSTIFY_CENTER);
  gtk_label_set_max_width_chars (GTK_LABEL (body), 34);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), heading);
  if (text)
    gtk_box_append (GTK_BOX (box), body);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_vexpand (box, TRUE);
  gtk_widget_set_margin_start (box, 32);
  gtk_widget_set_margin_end (box, 32);
  return box;
}

static GtkWidget *
first_image (GtkWidget *widget)
{
  if (GTK_IS_IMAGE (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *image = first_image (child);

      if (image)
        return image;
    }
  return NULL;
}

GtkWidget *
vg_ui_fa_glyph (GtkWidget *button)
{
  GtkWidget *image = first_image (button);

  if (image)
    gtk_image_set_pixel_size (GTK_IMAGE (image), VG_UI_FA_SIZE);
  return button;
}

GtkWidget *
vg_ui_icon_button (const char *icon, const char *label)
{
  GtkWidget *button = vg_ui_fa_glyph (vibeos_icon_button_new (icon));

  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (button, label);
  return button;
}

GtkWidget *
vg_ui_bar_action (GtkWidget *bar, const char *icon, const char *label)
{
  GtkWidget *button = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), icon);

  if (!g_str_has_prefix (icon, "vibeos-"))
    vg_ui_fa_glyph (button);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  gtk_widget_set_tooltip_text (button, label);
  return button;
}

typedef struct {
  VgUiConfirmed confirmed;
  gpointer      data;
} Confirm;

static void
on_confirm_response (VibeosDialog *dialog, int response, gpointer data)
{
  Confirm *c = data;

  if (response == VIBEOS_RESPONSE_OK)
    c->confirmed (c->data);
  g_free (c);
}

void
vg_ui_confirm (GtkWidget *from, const char *title, const char *text, const char *ok, VgUiConfirmed confirmed,
               gpointer data)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  Confirm *c = g_new0 (Confirm, 1);

  c->confirmed = confirmed;
  c->data = data;
  if (text)
    vibeos_dialog_set_message (dialog, text);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, ok, VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_confirm_response), c);
  vibeos_dialog_present (dialog, from);
}

/* ---- tabs ---- */

typedef struct {
  GtkWidget     *outer, *box;
  GPtrArray     *tabs;
  int            selected;
  VgTabsSelected func;
  gpointer       data;
} Tabs;

static Tabs *
tabs_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-tabs");
}

static void
show_selected (Tabs *t)
{
  for (guint i = 0; i < t->tabs->len; i++)
    {
      GtkWidget *tab = t->tabs->pdata[i];
      gboolean on = (int) i == t->selected;

      if (on)
        gtk_widget_add_css_class (tab, "selected");
      else
        gtk_widget_remove_css_class (tab, "selected");
      gtk_widget_set_visible (g_object_get_data (G_OBJECT (tab), "vg-tab-indicator"), on);
      gtk_accessible_update_state (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_STATE_SELECTED, on, -1);
    }
}

static void
on_tab_clicked (GtkWidget *tab, Tabs *t)
{
  int index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (tab), "vg-tab-index"));

  if (index == t->selected)
    return;
  t->selected = index;
  show_selected (t);
  if (t->func)
    t->func (t->outer, index, t->data);
}

static void
tabs_free (Tabs *t)
{
  g_ptr_array_unref (t->tabs);
  g_free (t);
}

GtkWidget *
vg_tabs_new (VgTabsSelected selected, gpointer data)
{
  Tabs *t = g_new0 (Tabs, 1);

  t->tabs = g_ptr_array_new ();
  t->func = selected;
  t->data = data;
  t->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (t->box, "vg-tabs");
  t->outer = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (t->outer), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (t->outer), t->box);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (t->outer), TRUE);
  gtk_widget_add_css_class (t->outer, "vg-tabs-scroll");
  g_object_set_data_full (G_OBJECT (t->outer), "vg-tabs", t, (GDestroyNotify) tabs_free);
  return t->outer;
}

int
vg_tabs_append (GtkWidget *tabs, const char *label)
{
  Tabs *t = tabs_of (tabs);
  GtkWidget *text = gtk_label_new (label), *indicator = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *content = gtk_overlay_new ();
  GtkWidget *tab = vibeos_pressable_new (content);
  int index = t->tabs->len;

  gtk_widget_set_halign (content, GTK_ALIGN_CENTER);
  gtk_overlay_set_child (GTK_OVERLAY (content), text);
  gtk_widget_add_css_class (indicator, "vibeos-tab-indicator");
  gtk_widget_set_valign (indicator, GTK_ALIGN_END);
  gtk_widget_set_visible (indicator, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (content), indicator);
  g_object_set_data (G_OBJECT (tab), "vg-tab-indicator", indicator);
  gtk_widget_add_css_class (tab, "vibeos-tab");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (tab), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_object_set_data (G_OBJECT (tab), "vg-tab-index", GINT_TO_POINTER (index));
  g_signal_connect (tab, "clicked", G_CALLBACK (on_tab_clicked), t);
  gtk_box_append (GTK_BOX (t->box), tab);
  g_ptr_array_add (t->tabs, tab);
  show_selected (t);
  return index;
}

void
vg_tabs_clear (GtkWidget *tabs)
{
  Tabs *t = tabs_of (tabs);

  for (guint i = 0; i < t->tabs->len; i++)
    gtk_box_remove (GTK_BOX (t->box), t->tabs->pdata[i]);
  g_ptr_array_set_size (t->tabs, 0);
}

void
vg_tabs_set_selected (GtkWidget *tabs, int index)
{
  Tabs *t = tabs_of (tabs);

  t->selected = index;
  show_selected (t);
}

int
vg_tabs_get_selected (GtkWidget *tabs)
{
  return tabs_of (tabs)->selected;
}

guint
vg_tabs_get_count (GtkWidget *tabs)
{
  return tabs_of (tabs)->tabs->len;
}

/* ---- libvibeos's newer functions (vg-ui.h) ---- */

static gpointer
newer (const char *name)
{
  return dlsym (RTLD_DEFAULT, name);
}

GtkWidget *
vg_ui_search_clamp_new (GtkWidget *child)
{
  static GtkWidget *(*search_clamp) (GtkWidget *);
  static gsize looked;

  if (g_once_init_enter (&looked))
    {
      search_clamp = newer ("vibeos_search_clamp_new");
      g_once_init_leave (&looked, 1);
    }
  return search_clamp ? search_clamp (child) : vibeos_clamp_new (child, 360);
}

void
vg_ui_window_header (GtkWidget *header)
{
  static void (*set_header) (GtkWidget *);
  static gsize looked;

  if (g_once_init_enter (&looked))
    {
      set_header = newer ("vibeos_window_mode_set_header");
      g_once_init_leave (&looked, 1);
    }
  if (set_header)
    set_header (header);
}
