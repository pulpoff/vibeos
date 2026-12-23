/* gt-tabs: a row of tabs (gt-tabs.h). */
#include "gt-tabs.h"

#include <vibeos.h>

typedef struct {
  GtkWidget     *outer, *box;
  GPtrArray     *tabs;
  int            selected;
  gboolean       scrollable;
  GtTabsSelected func;
  gpointer       data;
} Tabs;

static Tabs *
tabs_of (GtkWidget *w)
{
  return g_object_get_data (G_OBJECT (w), "gt-tabs");
}

static void
show_selected (Tabs *t)
{
  for (guint i = 0; i < t->tabs->len; i++)
    {
      GtkWidget *tab = t->tabs->pdata[i];
      if ((int) i == t->selected)
        gtk_widget_add_css_class (tab, "selected");
      else
        gtk_widget_remove_css_class (tab, "selected");
      gtk_widget_set_visible (g_object_get_data (G_OBJECT (tab), "gt-tab-indicator"), (int) i == t->selected);
      gtk_accessible_update_state (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_STATE_SELECTED, (int) i == t->selected, -1);
    }
  if (t->scrollable && t->selected >= 0 && t->selected < (int) t->tabs->len)
    {
      /* the selected tab scrolled into view */
      GtkWidget *tab = t->tabs->pdata[t->selected];
      GtkAdjustment *adj = gtk_scrolled_window_get_hadjustment (GTK_SCROLLED_WINDOW (t->outer));
      graphene_rect_t r;
      if (gtk_widget_compute_bounds (tab, t->box, &r))
        {
          double page = gtk_adjustment_get_page_size (adj), value = gtk_adjustment_get_value (adj);
          if (r.origin.x < value)
            gtk_adjustment_set_value (adj, r.origin.x - 24);
          else if (r.origin.x + r.size.width > value + page)
            gtk_adjustment_set_value (adj, r.origin.x + r.size.width - page + 24);
        }
    }
}

static void
on_tab_clicked (GtkWidget *tab, Tabs *t)
{
  int index = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (tab), "gt-tab-index"));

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
gt_tabs_new (gboolean scrollable, GtTabsSelected selected, gpointer data)
{
  Tabs *t = g_new0 (Tabs, 1);

  t->tabs = g_ptr_array_new ();
  t->func = selected;
  t->data = data;
  t->scrollable = scrollable;
  t->box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_set_homogeneous (GTK_BOX (t->box), !scrollable);
  gtk_widget_add_css_class (t->box, "gt-tabs");
  gtk_accessible_update_property (GTK_ACCESSIBLE (t->box), GTK_ACCESSIBLE_PROPERTY_ORIENTATION,
                                  GTK_ORIENTATION_HORIZONTAL, -1);
  if (scrollable)
    {
      t->outer = gtk_scrolled_window_new ();
      gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (t->outer), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
      gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (t->outer), t->box);
      gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (t->outer), TRUE);
      gtk_widget_add_css_class (t->outer, "gt-tabs-scroll");
    }
  else
    t->outer = t->box;
  g_object_set_data_full (G_OBJECT (t->outer), "gt-tabs", t, (GDestroyNotify) tabs_free);
  return t->outer;
}

int
gt_tabs_append (GtkWidget *tabs, const char *label)
{
  Tabs *t = tabs_of (tabs);
  GtkWidget *text = gtk_label_new (label), *indicator = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *content = gtk_overlay_new ();
  GtkWidget *tab = vibeos_pressable_new (content);
  int index = t->tabs->len;

  gtk_label_set_ellipsize (GTK_LABEL (text), t->scrollable ? PANGO_ELLIPSIZE_NONE : PANGO_ELLIPSIZE_END);
  /* libvibeos's tab and its indicator (vibeos.css): the 3 dp line as wide as the label, at the tab's foot */
  gtk_widget_set_halign (content, GTK_ALIGN_CENTER);
  gtk_overlay_set_child (GTK_OVERLAY (content), text);
  gtk_widget_add_css_class (indicator, "vibeos-tab-indicator");
  gtk_widget_set_valign (indicator, GTK_ALIGN_END);
  gtk_widget_set_visible (indicator, FALSE);
  gtk_overlay_add_overlay (GTK_OVERLAY (content), indicator);
  g_object_set_data (G_OBJECT (tab), "gt-tab-label", text);
  g_object_set_data (G_OBJECT (tab), "gt-tab-indicator", indicator);
  gtk_widget_add_css_class (tab, "vibeos-tab");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (tab), VIBEOS_RIPPLE_BOUNDED, 0);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_object_set_data (G_OBJECT (tab), "gt-tab-index", GINT_TO_POINTER (index));
  g_signal_connect (tab, "clicked", G_CALLBACK (on_tab_clicked), t);
  gtk_box_append (GTK_BOX (t->box), tab);
  g_ptr_array_add (t->tabs, tab);
  if (t->selected == index)
    show_selected (t);
  return index;
}

void
gt_tabs_set_selected (GtkWidget *tabs, int index)
{
  Tabs *t = tabs_of (tabs);

  t->selected = index;
  show_selected (t);
}

int
gt_tabs_get_selected (GtkWidget *tabs)
{
  return tabs_of (tabs)->selected;
}

void
gt_tabs_set_label (GtkWidget *tabs, int index, const char *label)
{
  Tabs *t = tabs_of (tabs);
  GtkWidget *tab;

  if (index < 0 || index >= (int) t->tabs->len)
    return;
  tab = t->tabs->pdata[index];
  gtk_label_set_text (GTK_LABEL (g_object_get_data (G_OBJECT (tab), "gt-tab-label")), label);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tab), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
}
