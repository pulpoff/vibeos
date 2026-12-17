/* dictate-language-page: see dictate-language-page.h. */
#include "dictate-language-page.h"
#include "dictate-download.h"
#include "dictate-download-dialog.h"
#include "dictate-l10n.h"
#include "dictate-models.h"
#include "dictate-models-page.h"
#include "dictate-settings-rows.h"
#include "dictate-vision.h"

#include <glib/gi18n.h>

typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *window, *page;
  GPtrArray *rows;              /* in dictate_languages' order */
  GtkWidget *models;            /* (weak) a language's models, open over this page */
  char *say_in;                 /* a language chosen in Vision help: Vibe says so in it once it is the one in use */
} Page;

/* Vibe now speaks `language`, chosen here in Vision help: it says so, in it (normal-r1 P1-7). A language with no
 * such line in its catalogue says its own name */
static void
say_now (Page *p, const char *language)
{
  /* TRANSLATORS: said by Vibe in this catalogue's own language, as soon as it has switched to it in Settings ›
   * Language while Vision help is on: name your own language, as in “Ich spreche jetzt Deutsch.” */
  const char *msgid = N_("I'll speak English now.");
  const char *line = dictate_l10n (language, msgid);
  const DictateLanguage *known = dictate_language_lookup (language);

  if (line == msgid && g_strcmp0 (language, "en") && known)
    line = known->name;
  p->hooks.say (language, line, p->hooks.data);
}

static void
refresh (Page *p)
{
  guint n;
  const DictateLanguage *languages = dictate_languages (&n);
  const char *current = p->hooks.language (p->hooks.data);

  for (guint i = 0; i < n && i < p->rows->len; i++)
    {
      VibeosListRow *row = p->rows->pdata[i];
      GtkWidget *mark = g_object_get_data (G_OBJECT (row), "dictate-mark");
      g_autofree char *note = dictate_download_note (languages[i].code, p->hooks.talk);
      guint64 downloaded = dictate_download_downloaded_size (languages[i].code);
      gboolean used = g_strcmp0 (languages[i].code, current) == 0;
      g_autofree char *summary = NULL;

      if (note)
        summary = g_steal_pointer (&note);
      else if (downloaded)
        {
          g_autofree char *size = g_format_size (downloaded);
          /* TRANSLATORS: a language in Vibe's settings; %s is a size: 90.4 MB */
          summary = g_strdup_printf (_("Downloaded, %s"), size);
        }
      else
        summary = g_strdup (_("On the phone"));
      vibeos_list_row_set_summary (row, summary);
      gtk_image_set_from_icon_name (GTK_IMAGE (mark), used ? "dictate-radio-on-symbolic"
                                                           : "dictate-radio-off-symbolic");
      if (used)
        gtk_widget_add_css_class (mark, "dictate-radio-checked");
      else
        gtk_widget_remove_css_class (mark, "dictate-radio-checked");
      /* the node a reader lands on is the row's pressable, named by the language: the choice and the summary are
       * its description, as on a language's Models page (a11y-r9 P2-11 (a), normal-r1 P2-18) */
      if (used)
        {
          /* TRANSLATORS: read by a screen reader after a speech model's name on the row in use; %s is the row's
           * summary */
          g_autofree char *described = g_strdup_printf (_("Chosen. %s"), summary);

          vibeos_list_row_set_description (row, described);
        }
      else
        vibeos_list_row_set_description (row, summary);
    }
  if (p->say_in && !g_strcmp0 (p->say_in, current))
    {
      if (p->hooks.say)
        say_now (p, current);
      g_clear_pointer (&p->say_in, g_free);
    }
}

void
dictate_language_page_refresh (GtkWidget *page)
{
  Page *p = g_object_get_data (G_OBJECT (page), "dictate-language");

  if (!p)
    return;
  refresh (p);
  if (p->models)
    dictate_models_page_refresh (p->models);
}

typedef struct {
  Page *p;
  const char *language;         /* dictate_languages' */
} Switch;

static void
switch_language (gpointer data)
{
  Switch *to = data;
  Page *p = to->p;

  /* in Vision help it is said, in the new language, once Vibe speaks it (refresh) */
  g_free (p->say_in);
  p->say_in = dictate_vision_help () ? g_strdup (to->language) : NULL;
  /* the window downloads what it lacks first, if the user wants it, and the page follows (show_language) */
  p->hooks.set_language (to->language, p->hooks.data);
}

/* A tap chooses the language, at once; in Vision help it is asked first, as Vibe would then hear and speak a
 * language its user may not speak (normal-r1 P1-7) */
static void
on_row (VibeosListRow *row, Page *p)
{
  const char *language = g_object_get_data (G_OBJECT (row), "dictate-language");
  const DictateLanguage *known = dictate_language_lookup (language);
  const char *name = known ? known->name : language;
  g_autofree char *title = NULL, *message = NULL;
  Switch *to;

  if (!g_strcmp0 (language, p->hooks.language (p->hooks.data)))
    return;
  to = g_new0 (Switch, 1);
  to->p = p;
  to->language = language;
  /* TRANSLATORS: a question in Settings › Language, asked while Vision help is on; %s is the language's own name
   * (Deutsch) */
  title = g_strdup_printf (_("Change the language to %s?"), name);
  /* TRANSLATORS: under "Change the language to %s?"; %s is the language's own name (Deutsch) */
  message = g_strdup_printf (_("Vibe will hear and speak %s from now on."), name);
  /* TRANSLATORS: the button that changes Vibe's language, in Settings › Language */
  dictate_settings_ask_if_vision (p->window, p->page, title, message, C_("language", "Change"), switch_language, to,
                                  g_free);
}

/* the language's models and voices, over this page */
static void
on_models (VibeosPressable *button, Page *p)
{
  GtkWidget *page = dictate_models_page_new (p->window, &p->hooks, g_object_get_data (G_OBJECT (button),
                                                                                       "dictate-language"));

  g_set_weak_pointer (&p->models, page);
  vibeos_page_stack_push (p->hooks.pages, page);
}

/* back from a language's models: what was downloaded or removed there */
static void
on_map (GtkWidget *page, Page *p)
{
  refresh (p);
}

static void
page_free (gpointer data)
{
  Page *p = data;

  g_clear_weak_pointer (&p->models);
  g_clear_object (&p->hooks.settings);
  g_clear_object (&p->hooks.talk);
  g_ptr_array_unref (p->rows);
  g_free (p->say_in);
  g_free (p);
}

GtkWidget *
dictate_language_page_new (GtkWidget *window, const DictateSettingsHooks *hooks)
{
  Page *p = g_new0 (Page, 1);
  GtkWidget *cards;
  guint n;
  const DictateLanguage *languages = dictate_languages (&n);

  p->hooks = *hooks;
  g_object_ref (p->hooks.settings);
  if (p->hooks.talk)
    g_object_ref (p->hooks.talk);
  p->window = window;
  p->rows = g_ptr_array_new ();
  p->page = dictate_settings_subpage_new (hooks->pages, _("Language"), NULL, &cards);
  for (guint i = 0; i < n; i++)
    {
      GtkWidget *row = vibeos_list_row_new (languages[i].name, NULL);
      /* a picture of the choice, which the description says (a reader skips it: normal-r1 P2-18) */
      GtkWidget *mark = g_object_new (GTK_TYPE_IMAGE, "icon-name", "dictate-radio-off-symbolic",
                                      "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);
      /* TRANSLATORS: a button at the end of a language's row in Vibe's settings: its speech recognisers and voices,
       * to choose, download and remove */
      GtkWidget *models = vibeos_text_button_new (_("Models"));
      /* TRANSLATORS: a screen reader's name for a language's Models button in Settings › Language; %s is the
       * language's own name (Deutsch) */
      g_autofree char *named = g_strdup_printf (_("Voices and speech recognition for %s"), languages[i].name);

      /* each row's "Models" told apart by a reader, and what it opens said (normal-r1 P2-18) */
      gtk_accessible_update_property (GTK_ACCESSIBLE (models), GTK_ACCESSIBLE_PROPERTY_LABEL, named, -1);
      gtk_image_set_pixel_size (GTK_IMAGE (mark), 24);
      gtk_widget_add_css_class (mark, "dictate-radio");
      vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (row), mark);
      g_object_set_data (G_OBJECT (row), "dictate-mark", mark);
      g_object_set_data (G_OBJECT (row), "dictate-language", (gpointer) languages[i].code);
      g_object_set_data (G_OBJECT (models), "dictate-language", (gpointer) languages[i].code);
      g_signal_connect (models, "clicked", G_CALLBACK (on_models), p);
      vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), models);
      g_signal_connect (row, "clicked", G_CALLBACK (on_row), p);
      vibeos_card_list_append (VIBEOS_CARD_LIST (cards), row);
      g_ptr_array_add (p->rows, row);
    }
  g_object_set_data_full (G_OBJECT (p->page), "dictate-language", p, page_free);
  g_signal_connect (p->page, "map", G_CALLBACK (on_map), p);
  refresh (p);
  return p->page;
}
