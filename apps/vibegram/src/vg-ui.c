/* vg-ui: what VibeGram's pages share (vg-ui.h). */
#include "vg-ui.h"
#include "vg-tg-action-bar.h"

#include <dlfcn.h>
#include <math.h>
#include <glib/gi18n.h>
#include <vibeos.h>

typedef struct {
  VgUiBack back;
  gpointer data;
} PageBack;

void
vg_ui_page_set_back (GtkWidget *page, VgUiBack back, gpointer data)
{
  PageBack *b = g_new (PageBack, 1);

  b->back = back;
  b->data = data;
  g_object_set_data_full (G_OBJECT (page), "vg-ui-back", b, g_free);
}

gboolean
vg_ui_page_back (GtkWidget *page)
{
  PageBack *b = page ? g_object_get_data (G_OBJECT (page), "vg-ui-back") : NULL;

  return b && b->back (page, b->data);
}

static void
on_back (GtkWidget *bar, gpointer data)
{
  /* the page the bar is in asks first, if it does */
  for (GtkWidget *w = bar; w; w = gtk_widget_get_parent (w))
    if (g_object_get_data (G_OBJECT (w), "vg-ui-back"))
      {
        if (vg_ui_page_back (w))
          return;
        break;
      }
  vg_ui_pop (bar);
}

GtkWidget *
vg_ui_page_new (const char *title, gboolean back, GtkWidget *body, GtkWidget **bar_out)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vg_tg_action_bar_new (title);

  gtk_widget_add_css_class (page, "vg-page");
  vg_tg_action_bar_set_back (VG_TG_ACTION_BAR (bar), back);
  if (back)
    g_signal_connect (bar, "back", G_CALLBACK (on_back), NULL);
  gtk_box_append (GTK_BOX (page), bar);
  if (body)
    {
      /* the header's shadow over the top of the body (ActionBarLayout draws it under every cast-shadow bar) */
      GtkWidget *overlay = gtk_overlay_new ();

      gtk_overlay_set_child (GTK_OVERLAY (overlay), body);
      gtk_overlay_add_overlay (GTK_OVERLAY (overlay), vg_tg_header_shadow_new ());
      gtk_widget_set_vexpand (overlay, TRUE);
      gtk_box_append (GTK_BOX (page), overlay);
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
  GtkWidget *button = vg_tg_action_bar_add_item (VG_TG_ACTION_BAR (bar), icon, label);

  /* VibeGram's own glyphs are Font Awesome's, a size smaller than Telegram's 24 dp icons */
  if (g_str_has_prefix (icon, "vg-"))
    vg_ui_fa_glyph (button);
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
  GtkWidget     *outer, *overlay, *box, *line;
  GPtrArray     *tabs;
  int            selected;
  double         position;    /* where the line is: `selected` at rest, between two tabs in a swipe */
  guint          scroll_tick, scroll_tries;
  VgTabsSelected func;
  gpointer       data;
} Tabs;

static Tabs *
tabs_of (GtkWidget *widget)
{
  return g_object_get_data (G_OBJECT (widget), "vg-tabs");
}

/* tab `index`'s label, where the line goes under it, in the overlay's coordinates */
static gboolean
label_bounds (Tabs *t, int index, graphene_rect_t *bounds)
{
  GtkWidget *tab;

  if (index < 0 || index >= (int) t->tabs->len)
    return FALSE;
  tab = t->tabs->pdata[index];
  return gtk_widget_compute_bounds (vibeos_pressable_get_child (VIBEOS_PRESSABLE (tab)), t->overlay, bounds) &&
         bounds->size.width > 0;
}

/* the line under `position`: from one tab's label to the next one's as it goes between them */
static gboolean
line_span (Tabs *t, double *x, double *width)
{
  int index = (int) floor (t->position);
  double f = t->position - index;
  graphene_rect_t a, b;

  if (!label_bounds (t, CLAMP (index, 0, (int) t->tabs->len - 1), &a))
    return FALSE;
  if (f > 0 && label_bounds (t, index + 1, &b))
    {
      *x = a.origin.x + (b.origin.x - a.origin.x) * f;
      *width = a.size.width + (b.size.width - a.size.width) * f;
    }
  else
    {
      *x = a.origin.x;
      *width = a.size.width;
    }
  return TRUE;
}

static gboolean
on_line_position (GtkOverlay *overlay, GtkWidget *widget, GdkRectangle *allocation, Tabs *t)
{
  double x, width;
  int height;

  if (widget != t->line || !line_span (t, &x, &width))
    return FALSE;
  gtk_widget_measure (widget, GTK_ORIENTATION_VERTICAL, -1, &height, NULL, NULL, NULL);
  allocation->x = (int) round (x);
  allocation->width = MAX ((int) round (width), 1);
  allocation->height = height;
  allocation->y = gtk_widget_get_height (GTK_WIDGET (overlay)) - height;
  return TRUE;
}

/* the line's tab in view (with a little of the next): after the tabs are laid out */
static gboolean
scroll_into_view (GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
  Tabs *t = data;
  GtkAdjustment *adjustment = gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (t->outer));
  double x = 0, width = 0, value = gtk_adjustment_get_value (adjustment);
  double page = gtk_adjustment_get_page_size (adjustment);
  double margin = 48;

  /* not laid out yet: the next frame, for a while */
  if (!line_span (t, &x, &width) && ++t->scroll_tries < 30)
    return G_SOURCE_CONTINUE;
  t->scroll_tick = t->scroll_tries = 0;
  if (width <= 0)
    return G_SOURCE_REMOVE;
  if (x - margin < value)
    gtk_adjustment_set_value (adjustment, x - margin);
  else if (x + width + margin > value + page)
    gtk_adjustment_set_value (adjustment, x + width + margin - page);
  return G_SOURCE_REMOVE;
}

static void
show_selected (Tabs *t)
{
  /* the label coloured: the tab the line is nearest */
  int near = (int) round (t->position);

  for (guint i = 0; i < t->tabs->len; i++)
    {
      GtkWidget *tab = t->tabs->pdata[i];
      gboolean on = (int) i == near;

      if (on)
        gtk_widget_add_css_class (tab, "selected");
      else
        gtk_widget_remove_css_class (tab, "selected");
      gtk_accessible_update_state (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_STATE_SELECTED, (int) i == t->selected, -1);
    }
  gtk_widget_set_visible (t->line, t->tabs->len > 0);
  gtk_widget_queue_allocate (t->overlay);
  if (!t->scroll_tick && t->tabs->len > 0)
    t->scroll_tick = gtk_widget_add_tick_callback (t->outer, scroll_into_view, t, NULL);
}

static void
on_tab_clicked (GtkWidget *tab, Tabs *t)
{
  int index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (tab), "vg-tab-index"));

  if (index == t->selected)
    return;
  t->selected = index;
  t->position = index;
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
  /* one line under the tabs, that goes from one to the next as the pages are swiped */
  t->line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (t->line, "vibeos-tab-indicator");
  gtk_widget_set_can_target (t->line, FALSE);
  gtk_widget_set_visible (t->line, FALSE);
  t->overlay = gtk_overlay_new ();
  gtk_overlay_set_child (GTK_OVERLAY (t->overlay), t->box);
  gtk_overlay_add_overlay (GTK_OVERLAY (t->overlay), t->line);
  g_signal_connect (t->overlay, "get-child-position", G_CALLBACK (on_line_position), t);
  t->outer = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (t->outer), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (t->outer), t->overlay);
  gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (t->outer), TRUE);
  gtk_widget_add_css_class (t->outer, "vg-tabs-scroll");
  g_object_set_data_full (G_OBJECT (t->outer), "vg-tabs", t, (GDestroyNotify) tabs_free);
  return t->outer;
}

int
vg_tabs_append (GtkWidget *tabs, const char *label)
{
  Tabs *t = tabs_of (tabs);
  GtkWidget *text = gtk_label_new (label);
  GtkWidget *tab = vibeos_pressable_new (text);
  int index = t->tabs->len;

  gtk_widget_set_halign (text, GTK_ALIGN_CENTER);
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
  gtk_widget_set_visible (t->line, FALSE);
}

void
vg_tabs_set_selected (GtkWidget *tabs, int index)
{
  Tabs *t = tabs_of (tabs);

  t->selected = index;
  t->position = index;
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

void
vg_tabs_set_position (GtkWidget *tabs, double position)
{
  Tabs *t = tabs_of (tabs);

  if (!t->tabs->len)
    return;
  t->position = CLAMP (position, 0, t->tabs->len - 1);
  show_selected (t);
}

double
vg_tabs_get_line (GtkWidget *tabs, double *width)
{
  Tabs *t = tabs_of (tabs);
  double x = 0, w = 0;

  line_span (t, &x, &w);
  if (width)
    *width = w;
  return x;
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

const char *
vg_ui_window_mode_label (GtkWindow *window)
{
  static const char *(*menu_label) (GtkWindow *);
  static gsize looked;

  if (g_once_init_enter (&looked))
    {
      menu_label = newer ("vibeos_window_mode_menu_label");
      g_once_init_leave (&looked, 1);
    }
  return menu_label ? menu_label (window) : NULL;
}

void
vg_ui_window_mode_toggle (GtkWindow *window)
{
  static gboolean (*is_floating) (GtkWindow *);
  static void (*set_floating) (GtkWindow *, gboolean);
  static gsize looked;

  if (g_once_init_enter (&looked))
    {
      is_floating = newer ("vibeos_window_is_floating");
      set_floating = newer ("vibeos_window_set_floating");
      g_once_init_leave (&looked, 1);
    }
  if (is_floating && set_floating)
    set_floating (window, !is_floating (window));
}
