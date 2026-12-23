/* An app's settings as VibeOS Settings shows its own: see vibeos-settings-page.h. */
#include "vibeos-settings-page.h"

#include "vibeos-card-list.h"
#include "vibeos-clamp.h"
#include "vibeos-list-row.h"
#include "vibeos-pressable.h"
#include "vibeos-switch.h"

#include <spongy-gtk.h>

#define PAGE_KEY   "vibeos-settings-page"
#define BAR_KEY    "vibeos-settings-bar"
#define TITLE_KEY  "vibeos-settings-title"
#define SWITCH_KEY "vibeos-settings-switch"
#define MARK_KEY   "vibeos-settings-mark"
#define CLAMP_KEY  "vibeos-settings-clamp"
#define SCROLL_KEY "vibeos-settings-scroller"

/* ---- pages ---- */

GtkWidget *
vibeos_settings_scroller_new (GtkWidget *child)
{
  GtkWidget *sc = spongy_scroll_view_new ();

  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (sc), child);
  return sc;
}

/* A page that scrolls asks for the collapsing title, which the bar no longer shows (one title style, the bar's own,
 * vibeos-top-bar.h); the large title stays in the content, hidden, for an app that looks for it there. */
static GtkWidget *
page_with (const char *title, GtkWidget *child, gboolean scroll)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new (title);
  GtkWidget *sc = child;

  gtk_widget_add_css_class (page, "vibeos-settings-page");
  vibeos_top_bar_set_compact (VIBEOS_TOP_BAR (bar), TRUE);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  gtk_box_append (GTK_BOX (page), bar);
  if (scroll)
    {
      GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      /* on a tablet the title and the cards in a column in the middle, not across the whole screen */
      GtkWidget *clamp = vibeos_clamp_new (content, VIBEOS_CLAMP_SETTINGS);

      gtk_box_append (GTK_BOX (content), vibeos_top_bar_get_large_title (VIBEOS_TOP_BAR (bar)));
      gtk_box_append (GTK_BOX (content), child);
      g_object_set_data (G_OBJECT (page), CLAMP_KEY, clamp);
      sc = vibeos_settings_scroller_new (clamp);
      g_object_set_data (G_OBJECT (page), SCROLL_KEY, sc);
      vibeos_top_bar_set_large (VIBEOS_TOP_BAR (bar), TRUE);
      vibeos_top_bar_set_scroll (VIBEOS_TOP_BAR (bar), spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (sc)));
    }
  gtk_widget_set_vexpand (sc, TRUE);
  gtk_box_append (GTK_BOX (page), sc);
  g_object_set_data (G_OBJECT (page), PAGE_KEY, GINT_TO_POINTER (1));
  g_object_set_data (G_OBJECT (page), BAR_KEY, bar);
  g_object_set_data_full (G_OBJECT (page), TITLE_KEY, g_strdup (title), g_free);
  return page;
}

GtkWidget *
vibeos_settings_page_new (const char *title, GtkWidget **content)
{
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

  gtk_widget_add_css_class (column, "vibeos-settings-column");
  *content = column;
  return page_with (title, column, TRUE);
}

GtkWidget *
vibeos_settings_page_new_list (const char *title, GtkWidget *list)
{
  gtk_widget_add_css_class (list, "vibeos-settings-list");
  return page_with (title, list, TRUE);
}

GtkWidget *
vibeos_settings_page_new_fixed (const char *title, GtkWidget *child)
{
  return page_with (title, child, FALSE);
}

gboolean
vibeos_settings_is_page (GtkWidget *widget)
{
  return widget && g_object_get_data (G_OBJECT (widget), PAGE_KEY) != NULL;
}

VibeosTopBar *
vibeos_settings_page_get_bar (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), BAR_KEY) : NULL;
}

const char *
vibeos_settings_page_get_title (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), TITLE_KEY) : NULL;
}

void
vibeos_settings_page_set_width (GtkWidget *page, int maximum)
{
  VibeosClamp *clamp = g_object_get_data (G_OBJECT (page), CLAMP_KEY);

  if (clamp)
    vibeos_clamp_set_maximum (clamp, maximum);
}

void
vibeos_settings_page_scroll_to_top (GtkWidget *page)
{
  GtkWidget *sc = g_object_get_data (G_OBJECT (page), SCROLL_KEY);

  if (sc)
    spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (sc), 0);
}

/* ---- cards and notes ---- */

GtkWidget *
vibeos_settings_group (GtkWidget *content, const char *title)
{
  GtkWidget *list = vibeos_card_list_new ();
  /* a card under another without a title has the gap between groups over it; a title brings its own */
  gboolean first = gtk_widget_get_first_child (content) == NULL;

  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), first || title ? 0 : 16, 0);
  if (title)
    vibeos_card_list_add_group (VIBEOS_CARD_LIST (list), title);
  gtk_widget_add_css_class (list, "vibeos-settings-group");
  gtk_box_append (GTK_BOX (content), list);
  return list;
}

static GtkWidget *
wrapped_label (const char *text)
{
  GtkWidget *l = gtk_label_new (text);

  gtk_label_set_wrap (GTK_LABEL (l), TRUE);
  gtk_label_set_xalign (GTK_LABEL (l), 0);
  return l;
}

GtkWidget *
vibeos_settings_note (GtkWidget *content, const char *text)
{
  GtkWidget *l = wrapped_label (text);

  gtk_widget_add_css_class (l, "vibeos-settings-note");
  gtk_box_append (GTK_BOX (content), l);
  return l;
}

GtkWidget *
vibeos_settings_footnote (GtkWidget *content, const char *text)
{
  GtkWidget *foot = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *mark = gtk_image_new_from_icon_name ("help-about-symbolic");
  GtkWidget *l = wrapped_label (text);

  gtk_widget_add_css_class (foot, "vibeos-settings-footnote");
  gtk_image_set_pixel_size (GTK_IMAGE (mark), 20);
  gtk_widget_set_halign (mark, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (foot), mark);
  gtk_box_append (GTK_BOX (foot), l);
  gtk_box_append (GTK_BOX (content), foot);
  return l;
}

/* ---- rows ---- */

GtkWidget *
vibeos_settings_row_switch (GtkWidget *group, const char *icon, const char *title, const char *summary,
                            GSettings *settings, const char *key)
{
  GtkWidget *row = vibeos_list_row_new (title, summary && *summary ? summary : NULL);
  GtkWidget *sw;

  if (icon)
    vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), icon);
  sw = vibeos_list_row_set_switch (VIBEOS_LIST_ROW (row), FALSE);
  /* a whole-row switch: a tap anywhere on the row flips it */
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_object_set_data (G_OBJECT (row), SWITCH_KEY, sw);
  if (settings && key)
    g_settings_bind (settings, key, sw, "active", G_SETTINGS_BIND_DEFAULT);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

GtkWidget *
vibeos_settings_row_get_switch (GtkWidget *row)
{
  return g_object_get_data (G_OBJECT (row), SWITCH_KEY);
}

/* ---- pickers ---- */

GtkWidget *
vibeos_settings_mark_new (gboolean on)
{
  GtkWidget *mark = gtk_image_new_from_icon_name ("object-select-symbolic");

  gtk_image_set_pixel_size (GTK_IMAGE (mark), 24);
  gtk_widget_add_css_class (mark, "vibeos-settings-mark");
  gtk_widget_set_opacity (mark, on);
  return mark;
}

void
vibeos_settings_row_set_mark (GtkWidget *row, GtkWidget *mark)
{
  /* the mark only shows: a tap on it is the row's */
  gtk_widget_set_can_target (mark, FALSE);
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), mark);
  g_object_set_data (G_OBJECT (row), MARK_KEY, mark);
}

void
vibeos_settings_mark_only (GtkWidget *row)
{
  GtkWidget *box = gtk_widget_get_parent (row);

  for (GtkWidget *r = gtk_widget_get_first_child (box); r; r = gtk_widget_get_next_sibling (r))
    {
      GtkWidget *mark = g_object_get_data (G_OBJECT (r), MARK_KEY);

      if (mark)
        gtk_widget_set_opacity (mark, r == row ? 1 : 0);
    }
}

typedef struct {
  VibeosSettingsPicked picked;
  gpointer             data;
  GtkWidget           *page;    /* (weak: the picker owns this) */
} Picker;

static void
picker_row_clicked (VibeosListRow *row, Picker *p)
{
  vibeos_settings_mark_only (GTK_WIDGET (row));
  if (p->picked)
    p->picked (p->page, GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "vibeos-settings-index")), p->data);
}

GtkWidget *
vibeos_settings_picker_new (const char *title, const char *const *labels, guint selected,
                            VibeosSettingsPicked picked, gpointer data)
{
  GtkWidget *content, *page = vibeos_settings_page_new (title, &content);
  GtkWidget *group = vibeos_settings_group (content, NULL);
  Picker *p = g_new0 (Picker, 1);

  p->picked = picked;
  p->data = data;
  p->page = page;
  g_object_set_data_full (G_OBJECT (page), "vibeos-settings-picker", p, g_free);
  for (guint i = 0; labels && labels[i]; i++)
    {
      GtkWidget *row = vibeos_list_row_new (labels[i], NULL);

      vibeos_settings_row_set_mark (row, vibeos_settings_mark_new (i == selected));
      vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
      g_object_set_data (G_OBJECT (row), "vibeos-settings-index", GUINT_TO_POINTER (i));
      g_signal_connect (row, "clicked", G_CALLBACK (picker_row_clicked), p);
      vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
    }
  return page;
}
