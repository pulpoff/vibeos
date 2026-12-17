/* dictate-settings-rows: see dictate-settings-rows.h. */
#include "dictate-settings-rows.h"
#include "dictate-vision.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>

static void
on_back (VibeosTopBar *bar, VibeosPageStack *pages)
{
  vibeos_page_stack_pop (pages);
}

/* The speech library's stylesheet for its dialogs, whose rows these pages share (.dictate-dialog-item, 48 dp to touch;
 * .dictate-radio): the library loads it with its first dialog, which a session may never show before Settings'
 * choices, whose rows were then as tall as their text (normal-r1 P2-16). Loaded once */
static void
load_dialog_style (void)
{
  static gboolean loaded;

  if (loaded)
    return;
  loaded = TRUE;
  vibeos_css_load_resource ("/vibeos/Speech/dictate-dialogs.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

GtkWidget *
dictate_settings_subpage_new (VibeosPageStack *pages, const char *title, GtkWidget **column, GtkWidget **cards)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *bar = vibeos_top_bar_new (title);
  GtkWidget *scroll = spongy_scroll_view_new (), *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *list = vibeos_card_list_new ();

  load_dialog_style ();
  gtk_widget_add_css_class (page, "dictate-settings");
  vibeos_top_bar_set_compact (VIBEOS_TOP_BAR (bar), TRUE);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  /* (the window's stack outlives its pages) */
  g_signal_connect (bar, "back", G_CALLBACK (on_back), pages);
  gtk_box_append (GTK_BOX (page), bar);
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 24);
  gtk_box_append (GTK_BOX (box), list);
  /* on a tablet the rows are a column in the middle, their switches near their text */
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), vibeos_clamp_new (box, VIBEOS_CLAMP_SETTINGS));
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (page), scroll);
  if (column)
    *column = box;
  *cards = list;
  return page;
}

GtkWidget *
dictate_settings_switch_row (GSettings *settings, GtkWidget *cards, const char *title, const char *summary,
                             const char *key)
{
  GtkWidget *toggle = NULL, *row = dictate_settings_toggle_row (cards, title, summary, &toggle);

  g_settings_bind (settings, key, toggle, "active", G_SETTINGS_BIND_DEFAULT);
  return row;
}

GtkWidget *
dictate_settings_toggle_row (GtkWidget *cards, const char *title, const char *summary, GtkWidget **toggle)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  *toggle = vibeos_list_row_set_switch (VIBEOS_LIST_ROW (row), FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
  return row;
}

GtkWidget *
dictate_settings_link_row (GtkWidget *cards, const char *title, const char *summary, GCallback clicked, gpointer data)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_signal_connect (row, "clicked", clicked, data);
  vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
  return row;
}

GtkWidget *
dictate_settings_info_row (GtkWidget *cards, const char *title, const char *summary)
{
  GtkWidget *row = vibeos_list_row_new (title, summary);

  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), FALSE);
  gtk_widget_set_can_target (row, FALSE);
  vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
  return row;
}

/* ---------------- asked first ---------------- */

typedef struct {
  GtkWidget *page;              /* weak: the answer is for it, while it is there */
  DictateSettingsThen then;
  gpointer data;
  GDestroyNotify destroy;
} Ask;

static void
ask_free (gpointer data)
{
  Ask *a = data;

  g_clear_weak_pointer (&a->page);
  if (a->destroy)
    a->destroy (a->data);
  g_free (a);
}

static void
on_asked (VibeosDialog *dialog, int response, Ask *a)
{
  if (response == VIBEOS_RESPONSE_OK && a->page)
    a->then (a->data);
}

void
dictate_settings_ask (GtkWidget *window, GtkWidget *page, const char *title, const char *message, const char *ok,
                      DictateSettingsThen then, gpointer data, GDestroyNotify destroy)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  Ask *a = g_new0 (Ask, 1);

  g_set_weak_pointer (&a->page, page);
  a->then = then;
  a->data = data;
  a->destroy = destroy;
  vibeos_dialog_set_message (dialog, message);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, ok, VIBEOS_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "dictate-ask", a, ask_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_asked), a);
  vibeos_dialog_present (dialog, window);
}

void
dictate_settings_ask_if_vision (GtkWidget *window, GtkWidget *page, const char *title, const char *message,
                                const char *ok, DictateSettingsThen then, gpointer data, GDestroyNotify destroy)
{
  if (dictate_vision_help ())
    {
      dictate_settings_ask (window, page, title, message, ok, then, data, destroy);
      return;
    }
  then (data);
  if (destroy)
    destroy (data);
}

void
dictate_settings_failed (GtkWidget *window, const char *title, const char *reason)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  g_autofree char *said = reason ? g_strdup_printf ("%s. %s", title, reason) : g_strdup (title);

  vibeos_dialog_set_message (dialog, reason);
  vibeos_dialog_add_button (dialog, _("OK"), VIBEOS_RESPONSE_OK);
  vibeos_dialog_present (dialog, window);
  /* (the dialog's own name and message are read as it takes the focus; this is for a reader that reads only what
   * is announced) */
  gtk_accessible_announce (GTK_ACCESSIBLE (dialog), said, GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_HIGH);
}

/* ---------------- the single-choice dialog ---------------- */

typedef struct {
  GSettings *settings;
  DictateSettingsChosen chosen;
  guint n;
} Choice;

static void
choice_free (gpointer data)
{
  Choice *c = data;

  g_object_unref (c->settings);
  g_free (c);
}

static void
on_choice_row (VibeosPressable *row, VibeosDialog *dialog)
{
  /* a row answers with its index, offset past the standard responses */
  vibeos_dialog_respond (dialog, 100 + GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "dictate-index")));
}

static void
on_chosen (VibeosDialog *dialog, int response, Choice *c)
{
  if (response >= 100 && (guint) (response - 100) < c->n)
    c->chosen (c->settings, response - 100);
}

void
dictate_settings_choose (GtkWidget *window, GSettings *settings, const char *title, const char *const *labels,
                         const char *const *summaries, guint n, guint current, DictateSettingsChosen chosen)
{
  VibeosDialog *dialog = vibeos_dialog_new (title);
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  Choice *c = g_new0 (Choice, 1);

  load_dialog_style ();
  GtkWidget *checked = NULL;

  for (guint i = 0; i < n; i++)
    {
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      /* a picture of the choice, which the row's checked state says to a screen reader (normal-r1 P2-16) */
      GtkWidget *mark = g_object_new (GTK_TYPE_IMAGE, "icon-name", i == current ? "dictate-radio-on-symbolic"
                                                                               : "dictate-radio-off-symbolic",
                                      "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);
      GtkWidget *texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
      GtkWidget *text = gtk_label_new (labels[i]);
      GtkWidget *row;

      gtk_image_set_pixel_size (GTK_IMAGE (mark), 24);
      gtk_widget_add_css_class (mark, "dictate-radio");
      if (i == current)
        gtk_widget_add_css_class (mark, "dictate-radio-checked");
      gtk_box_append (GTK_BOX (box), mark);
      gtk_label_set_xalign (GTK_LABEL (text), 0);
      gtk_box_append (GTK_BOX (texts), text);
      if (summaries)
        {
          GtkWidget *under = gtk_label_new (summaries[i]);

          gtk_label_set_xalign (GTK_LABEL (under), 0);
          gtk_label_set_wrap (GTK_LABEL (under), TRUE);
          gtk_widget_add_css_class (under, "dictate-dialog-note");
          gtk_box_append (GTK_BOX (texts), under);
        }
      gtk_widget_set_hexpand (texts, TRUE);
      gtk_widget_set_valign (texts, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), texts);
      /* a radio button to a screen reader, named by its label, its summary after it, and checked or not, so that
       * the current choice is heard (normal-r1 P2-16) */
      row = g_object_new (VIBEOS_TYPE_PRESSABLE, "accessible-role", GTK_ACCESSIBLE_ROLE_RADIO, NULL);
      vibeos_pressable_set_child (VIBEOS_PRESSABLE (row), box);
      gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_LABEL, labels[i], -1);
      if (summaries)
        gtk_accessible_update_property (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, summaries[i], -1);
      gtk_accessible_update_state (GTK_ACCESSIBLE (row), GTK_ACCESSIBLE_STATE_CHECKED,
                                   i == current ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
      gtk_accessible_update_state (GTK_ACCESSIBLE (box), GTK_ACCESSIBLE_STATE_HIDDEN, TRUE, -1);
      if (i == current)
        checked = row;
      gtk_widget_add_css_class (row, "dictate-dialog-item");
      if (summaries)
        gtk_widget_add_css_class (row, "dictate-dialog-item-two");
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (row), VIBEOS_RIPPLE_BOUNDED, 0);
      g_object_set_data (G_OBJECT (row), "dictate-index", GINT_TO_POINTER (i));
      g_signal_connect (row, "clicked", G_CALLBACK (on_choice_row), dialog);
      gtk_box_append (GTK_BOX (list), row);
    }
  gtk_widget_add_css_class (list, "dictate-dialog-list");
  vibeos_dialog_set_content (dialog, list);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  c->settings = g_object_ref (settings);
  c->chosen = chosen;
  c->n = n;
  g_object_set_data_full (G_OBJECT (dialog), "dictate-choice", c, choice_free);
  g_signal_connect (dialog, "response", G_CALLBACK (on_chosen), c);
  vibeos_dialog_present (dialog, window);
  /* the keyboard and a screen reader start on the choice there is now */
  if (checked)
    gtk_widget_grab_focus (checked);
}
