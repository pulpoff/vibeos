/* dictate-models-page: see dictate-models-page.h. The rows are made again on each refresh, from the catalogue as the
 * phone has it then: what a download, a removal or a package installed elsewhere changed shows when the page comes
 * back into view. */
#include "dictate-models-page.h"
#include "dictate-catalogue.h"
#include "dictate-download-dialog.h"
#include "dictate-models.h"
#include "dictate-settings-rows.h"
#include "dictate-speech-page.h"
#include "dictate-voice.h"

#include <glib/gi18n.h>

typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *window, *page, *cards;
  char *language;
  guint refreshing;             /* the rows made again when idle */
  /* the row just chosen or removed: focused again in the new rows (where it has gone, the one in its place), and a
   * screen reader told what became of it */
  DictateOptionKind focus_kind;
  char *focus_id;
  guint focus_index;
  const char *focus_said;
} Page;

/* what a row is: its option's kind and id, on the row and on its button */
#define KIND_KEY "dictate-option-kind"
#define ID_KEY   "dictate-option-id"

static void schedule_refresh (Page *p);

static void
tag (GtkWidget *widget, DictateOptionKind kind, const char *id)
{
  g_object_set_data (G_OBJECT (widget), KIND_KEY, GINT_TO_POINTER (kind));
  g_object_set_data_full (G_OBJECT (widget), ID_KEY, g_strdup (id), g_free);
}

static DictateOptionKind
tag_kind (gpointer widget)
{
  return GPOINTER_TO_INT (g_object_get_data (G_OBJECT (widget), KIND_KEY));
}

static const char *
tag_id (gpointer widget)
{
  return g_object_get_data (G_OBJECT (widget), ID_KEY);
}

/* under its name as a module (English STT): the model's or voice's own name, how it is on the phone and its size
 * ("Parakeet CTC model · Downloaded, 63.2 MB"). Its licence and where it comes from are in the dialogs that download
 * and remove it, where they matter (normal-r1 P2-20) */
static char *
summary_of (const DictateOption *option)
{
  g_autofree char *size = option->size ? g_format_size (option->size) : NULL;
  g_autofree char *state = NULL;

  switch (option->state)
    {
    case DICTATE_OPTION_SYSTEM:
      state = g_strdup (_("On the phone"));
      break;
    case DICTATE_OPTION_DOWNLOADED:
      /* TRANSLATORS: a language in Vibe's settings; %s is a size: 90.4 MB */
      state = size ? g_strdup_printf (_("Downloaded, %s"), size) : g_strdup (_("On the phone"));
      break;
    case DICTATE_OPTION_DOWNLOAD:
      /* TRANSLATORS: a speech model or voice in Vibe's settings, not on the phone: a tap downloads it; %s is its
       * size, 49.3 MB */
      state = size ? g_strdup_printf (_("Download, %s"), size)
        /* TRANSLATORS: a speech model or voice in Vibe's settings, not on the phone, its size not known: a tap
         * downloads it; also the button at its row's end */
        : g_strdup (_("Download"));
      break;
    case DICTATE_OPTION_PACKAGE:
      /* TRANSLATORS: a speech model in Vibe's settings that comes as a package of the system's: a tap installs it;
       * %s is about its size, 200 MB */
      state = size ? g_strdup_printf (_("Package, about %s"), size) : g_strdup (_("Install"));
      break;
    }
  /* (one no table has is named by its id, which says it) */
  if (g_strcmp0 (option->name, option->title) != 0)
    return g_strdup_printf ("%s · %s", option->title, state);
  return g_steal_pointer (&state);
}

/* the row of `id` focused again once the rows are made anew, and `said` told to a screen reader then (a11y-r9 P2-11,
 * normal-r1 P2-19) */
static void
focus_next (Page *p, DictateOptionKind kind, const char *id, guint index, const char *said)
{
  p->focus_kind = kind;
  g_free (p->focus_id);
  p->focus_id = g_strdup (id);
  p->focus_index = index;
  p->focus_said = said;
}

/* the language Vibe hears and speaks now: its option in use is never removed from under it */
static gboolean
language_in_use (Page *p)
{
  return g_strcmp0 (p->hooks.language (p->hooks.data), p->language) == 0;
}

/* ---------------- choosing, downloading ---------------- */

typedef struct {
  GSettings *settings;
  GtkWidget *page;              /* weak */
  DictateOptionKind kind;
  char *id;
} Ready;

static void
ready_free (gpointer data)
{
  Ready *r = data;

  g_clear_weak_pointer (&r->page);
  g_object_unref (r->settings);
  g_free (r->id);
  g_free (r);
}

/* on the phone now (just downloaded or installed, or already there): chosen. The engine takes a recogniser at its
 * next start (Settings stopped it), talk a voice from its next sentence */
static void
on_ready (const char *language, gpointer data)
{
  Ready *r = data;
  Page *p = r->page ? g_object_get_data (G_OBJECT (r->page), "dictate-models") : NULL;

  dictate_catalogue_choose (r->settings, language, r->kind, r->id);
  /* chosen by its download: said and focused as a tap's choice is (normal-r1 P2-19) */
  if (p)
    focus_next (p, r->kind, r->id, 0, _("Chosen"));
  if (r->page)
    dictate_models_page_refresh (r->page);
}

static void
get (Page *p, DictateOptionKind kind, const char *id)
{
  Ready *r = g_new0 (Ready, 1);

  r->settings = g_object_ref (p->hooks.settings);
  g_set_weak_pointer (&r->page, p->page);
  r->kind = kind;
  r->id = g_strdup (id);
  /* the same dialogs as a language's download: what comes from where asked first, the free space, the progress */
  dictate_download_ensure_option (p->window, p->language, kind, id, on_ready, r, ready_free);
}

static void
on_row (VibeosListRow *row, Page *p)
{
  g_autoptr (DictateOption) option = dictate_catalogue_find (p->language, tag_kind (row), tag_id (row));

  if (!option)
    schedule_refresh (p);
  else if (dictate_option_present (option))
    {
      dictate_catalogue_choose (p->hooks.settings, p->language, option->kind, option->id);
      /* TRANSLATORS: said by a screen reader when a speech model or voice is chosen in Settings */
      focus_next (p, option->kind, option->id, 0, _("Chosen"));
      schedule_refresh (p);
    }
  else
    get (p, option->kind, option->id);
}

/* ---------------- removing ---------------- */

static void
on_remove_response (VibeosDialog *dialog, int response, gpointer data)
{
  GtkWidget *page = g_object_get_data (G_OBJECT (dialog), "dictate-page");
  Page *p = page ? g_object_get_data (G_OBJECT (page), "dictate-models") : NULL;
  g_autoptr (DictateOption) option = NULL;
  g_autoptr (GError) error = NULL;
  g_autofree char *chosen = NULL;

  if (response != VIBEOS_RESPONSE_OK || !p)
    return;
  option = dictate_catalogue_find (p->language, tag_kind (dialog), tag_id (dialog));
  if (!option || option->state != DICTATE_OPTION_DOWNLOADED)
    ;
  else if (!dictate_catalogue_remove (option, &error))
    {
      /* TRANSLATORS: a dialog's title; %s is a speech model's or a voice's name as a module (English STT) */
      g_autofree char *title = g_strdup_printf (C_("model or voice", "%s was not removed"), option->name);

      g_warning ("settings: removing %s: %s", option->id, error->message);
      /* the user agreed to it: what stopped it is shown, not only logged (normal-r1 P2-24) */
      dictate_settings_failed (p->window, title, error->message);
    }
  else
    {
      /* chosen, and gone: the automatic choice again, rather than a choice of nothing */
      chosen = dictate_catalogue_chosen (p->hooks.settings, p->language, option->kind);
      if (g_strcmp0 (chosen, option->id) == 0)
        dictate_catalogue_choose (p->hooks.settings, p->language, option->kind, NULL);
      if (p->hooks.removed)
        p->hooks.removed (p->language, p->hooks.data);
      /* the focus stays where the row was, and a reader hears it went (normal-r1 P2-19) */
      focus_next (p, option->kind, option->id, GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (dialog), "dictate-index")),
                  /* TRANSLATORS: said by a screen reader when a speech model or voice has been removed in Settings */
                  _("Removed"));
    }
  schedule_refresh (p);
}

/* Software, on the package's search: removing it is the user's tap there */
static void
on_software_response (VibeosDialog *dialog, int response, gpointer data)
{
  const char *package = g_object_get_data (G_OBJECT (dialog), "dictate-package");
  g_autoptr (GDBusConnection) bus = NULL;

  if (response != VIBEOS_RESPONSE_OK || !(bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL)))
    return;
  g_dbus_connection_call (bus, "vibeos.Software", "/vibeos/Software", "org.freedesktop.Application", "ActivateAction",
                          g_variant_new_parsed ("(%s, [<%s>], @a{sv} {})", "search", package), NULL,
                          G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
on_remove (VibeosPressable *button, Page *p)
{
  g_autoptr (DictateOption) option = dictate_catalogue_find (p->language, tag_kind (button), tag_id (button));
  g_autofree char *title = NULL, *message = NULL, *size = NULL;
  VibeosDialog *dialog;

  if (!option || !dictate_option_present (option))
    {
      schedule_refresh (p);
      return;
    }
  /* TRANSLATORS: a dialog's title; %s is a speech model's or a voice's name as a module (English STT) */
  title = g_strdup_printf (C_("model or voice", "Remove %s?"), option->name);
  dialog = vibeos_dialog_new (title);
  if (option->state == DICTATE_OPTION_DOWNLOADED)
    {
      g_autofree char *host = option->pack ? dictate_pack_host (option->pack) : NULL;

      size = g_format_size (option->size);
      /* TRANSLATORS: %s is a size: 90.4 MB */
      message = g_strdup_printf (_("It is removed from the phone, which frees %s. You can download it again."), size);
      /* its licence and where it came from, which its row no longer says (normal-r1 P2-20) */
      if (option->licence && host)
        {
          /* TRANSLATORS: in the dialog that removes a speech model or voice: its licence (MIT License) and where it
           * was downloaded from (huggingface.co) */
          g_autofree char *from = g_strdup_printf (_("%s · from %s"), option->licence, host);
          /* and what it is, under its name as a module: Piper voice Lessac */
          g_autofree char *what = g_strdup_printf ("%s · %s", option->title, from);
          g_autofree char *both = g_strconcat (message, "\n\n", what, NULL);

          g_free (message);
          message = g_steal_pointer (&both);
        }
      vibeos_dialog_set_message (dialog, message);
      vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
      vibeos_dialog_add_button (dialog, _("Remove"), VIBEOS_RESPONSE_OK);
      tag (GTK_WIDGET (dialog), option->kind, option->id);
      g_object_set_data (G_OBJECT (dialog), "dictate-index", g_object_get_data (G_OBJECT (button), "dictate-index"));
      /* (the page may have gone by the answer) */
      g_object_set_data_full (G_OBJECT (dialog), "dictate-page", g_object_ref (p->page), g_object_unref);
      g_signal_connect (dialog, "response", G_CALLBACK (on_remove_response), NULL);
    }
  else
    {
      /* TRANSLATORS: in a dialog about removing a speech model a package of the system's brought, which Software
       * removes; %s is the package's name (vibe-stt-fast-ukrainian) */
      message = g_strdup_printf (_("It came with the %s package. Remove it in Software."), option->package->package);
      vibeos_dialog_set_message (dialog, message);
      vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
      vibeos_dialog_add_button (dialog, _("Open Software"), VIBEOS_RESPONSE_OK);
      g_object_set_data_full (G_OBJECT (dialog), "dictate-package", g_strdup (option->package->package), g_free);
      g_signal_connect (dialog, "response", G_CALLBACK (on_software_response), NULL);
    }
  vibeos_dialog_present (dialog, p->window);
}

/* ---------------- the rows ---------------- */

/* `index`: the row's place in its card, for the focus after a removal */
static GtkWidget *
option_row (Page *p, const DictateOption *option, gboolean checked, guint index)
{
  g_autofree char *summary = summary_of (option), *described = NULL;
  GtkWidget *row = vibeos_list_row_new (option->name, summary);
  /* a picture of the choice, which the description says (a reader skips it) */
  GtkWidget *mark = g_object_new (GTK_TYPE_IMAGE, "icon-name", checked ? "dictate-radio-on-symbolic"
                                                                         : "dictate-radio-off-symbolic",
                                  "accessible-role", GTK_ACCESSIBLE_ROLE_PRESENTATION, NULL);

  gtk_image_set_pixel_size (GTK_IMAGE (mark), 24);
  gtk_widget_add_css_class (mark, "dictate-radio");
  if (checked)
    gtk_widget_add_css_class (mark, "dictate-radio-checked");
  vibeos_list_row_set_start_widget (VIBEOS_LIST_ROW (row), mark);
  /* The node a reader lands on is the row's pressable, a button named by the name: the choice and the summary
   * are its description ("Français STT, button, Chosen. Vosk small model · On the phone"); the row's own widget is
   * not read (a11y-r9 P2-11) */
  /* TRANSLATORS: read by a screen reader after a speech model's name on the row in use; %s is the row's summary */
  described = checked ? g_strdup_printf (_("Chosen. %s"), summary ? summary : "") : g_strdup (summary);
  vibeos_list_row_set_description (VIBEOS_LIST_ROW (row), described);
  tag (row, option->kind, option->id);
  g_signal_connect (row, "clicked", G_CALLBACK (on_row), p);

  /* What was downloaded, or what a package of its own brought, and is not what Vibe uses now: Remove, an icon of 48 dp
   * named for its row, which leaves the text its room at any size. A row to download or install has no button of
   * its own: the row's tap does that (normal-r1 P2-17) */
  if ((option->state == DICTATE_OPTION_DOWNLOADED || (option->state == DICTATE_OPTION_SYSTEM && option->package))
      && !(checked && language_in_use (p)))
    {
      GtkWidget *button = vibeos_icon_button_new ("dictate-delete-symbolic");
      /* TRANSLATORS: a screen reader's name for a row's Remove button; %s is the model's name as a module
       * (English STT) */
      g_autofree char *named = g_strdup_printf (C_("model or voice", "Remove %s"), option->name);

      /* several rows' "Remove" told apart by a reader (a11y-r9 P2-11) */
      gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, named, -1);
      gtk_widget_set_tooltip_text (button, named);
      tag (button, option->kind, option->id);
      g_object_set_data (G_OBJECT (button), "dictate-index", GUINT_TO_POINTER (index));
      g_signal_connect (button, "clicked", G_CALLBACK (on_remove), p);
      vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (row), button);
    }
  return row;
}

static void
on_focus_map (GtkWidget *row, gpointer data)
{
  g_signal_handlers_disconnect_by_func (row, on_focus_map, data);
  gtk_widget_child_focus (row, GTK_DIR_TAB_FORWARD);
}

/* the keyboard's focus on `row`, once it is on screen (a row just made is not yet) */
static void
focus_when_mapped (GtkWidget *row)
{
  if (gtk_widget_get_mapped (row))
    gtk_widget_child_focus (row, GTK_DIR_TAB_FORWARD);
  else
    g_signal_connect (row, "map", G_CALLBACK (on_focus_map), NULL);
}

static void
on_gender (VibeosListRow *row, Page *p)
{
  dictate_voice_gender_choose (p->window, p->hooks.settings);
}

static void
add_group (Page *p, DictateOptionKind kind, const char *header, const char *none)
{
  g_autoptr (GPtrArray) options = dictate_catalogue_list (p->language, kind);
  g_autofree char *in_use = dictate_catalogue_in_use (p->hooks.settings, p->language, kind);

  g_autoptr (GPtrArray) rows = g_ptr_array_new ();
  GtkWidget *focus = NULL;

  vibeos_card_list_add_group (VIBEOS_CARD_LIST (p->cards), header);
  if (!options->len)
    dictate_settings_info_row (p->cards, none, NULL);
  for (guint i = 0; i < options->len; i++)
    {
      const DictateOption *option = options->pdata[i];
      GtkWidget *row = option_row (p, option, g_strcmp0 (option->id, in_use) == 0, i);

      vibeos_card_list_append (VIBEOS_CARD_LIST (p->cards), row);
      g_ptr_array_add (rows, row);
      if (p->focus_id && option->kind == p->focus_kind && !g_strcmp0 (option->id, p->focus_id))
        focus = row;
    }
  /* who speaks, where the language's voice has a man and a woman: here, with the voices (normal-r1 P2-21) */
  if (kind == DICTATE_OPTION_VOICE && dictate_voice_has_genders (p->language))
    {
      /* TRANSLATORS: a row under a language's voices in Settings, where its voice has a man's and a woman's: who
       * speaks for Vibe; its value is Male or Female */
      GtkWidget *row = dictate_settings_link_row (p->cards, _("Man or woman"), NULL, G_CALLBACK (on_gender), p);

      vibeos_list_row_set_value (VIBEOS_LIST_ROW (row), dictate_voice_gender_label (p->hooks.settings));
    }
  /* The rows are made again after a choice, a download or a removal: the focus goes back to that row (one removed
   * and gone, the one in its place), and a screen reader is told what became of it, by the page, which is on screen
   * already (a11y-r9 P2-11, normal-r1 P2-19) */
  if (p->focus_id && kind == p->focus_kind)
    {
      if (!focus && rows->len)
        focus = rows->pdata[MIN (p->focus_index, rows->len - 1)];
      if (focus)
        focus_when_mapped (focus);
      gtk_accessible_announce (GTK_ACCESSIBLE (p->page), p->focus_said, GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
      g_clear_pointer (&p->focus_id, g_free);
    }
}

static void
refresh (Page *p)
{
  vibeos_card_list_remove_all (VIBEOS_CARD_LIST (p->cards));
  /* TRANSLATORS: a group's header in Settings › Language › a language's models: the models that hear it */
  add_group (p, DICTATE_OPTION_RECOGNISER, _("Speech recognition"),
             /* TRANSLATORS: the only row under "Speech recognition" where no model can hear the language */
             _("No speech recognition for this language yet"));
  add_group (p, DICTATE_OPTION_VOICE, _("Voice"),
             /* TRANSLATORS: the only row under "Voice" where no voice can speak the language (Hebrew, now) */
             _("No voice for this language yet"));
}

static gboolean
on_refresh (gpointer data)
{
  Page *p = data;

  p->refreshing = 0;
  refresh (p);
  return G_SOURCE_REMOVE;
}

/* the rows made again once the tap, the dialog's answer or the change that asks for it is over: the row tapped is
 * one of those that go */
static void
schedule_refresh (Page *p)
{
  if (!p->refreshing)
    p->refreshing = g_idle_add (on_refresh, p);
}

void
dictate_models_page_refresh (GtkWidget *page)
{
  Page *p = g_object_get_data (G_OBJECT (page), "dictate-models");

  if (p)
    schedule_refresh (p);
}

/* a choice made elsewhere (Dictate's, another window's) */
static void
on_choice_changed (GSettings *settings, const char *key, Page *p)
{
  if (g_str_equal (key, DICTATE_CHOICE_MODELS) || g_str_equal (key, DICTATE_CHOICE_VOICES)
      || g_str_equal (key, "talk-voice") || g_str_equal (key, "talk-english-voice")
      || g_str_equal (key, "talk-voice-gender"))
    schedule_refresh (p);
}

/* back in view: a download or an installation may have finished meanwhile */
static void
on_map (GtkWidget *page, Page *p)
{
  schedule_refresh (p);
}

static void
page_free (gpointer data)
{
  Page *p = data;

  g_clear_handle_id (&p->refreshing, g_source_remove);
  g_signal_handlers_disconnect_by_data (p->hooks.settings, p);
  g_clear_object (&p->hooks.settings);
  g_clear_object (&p->hooks.talk);
  g_free (p->language);
  g_free (p->focus_id);
  g_free (p);
}

GtkWidget *
dictate_models_page_new (GtkWidget *window, const DictateSettingsHooks *hooks, const char *language)
{
  Page *p = g_new0 (Page, 1);
  const DictateLanguage *known = dictate_language_lookup (language);

  p->hooks = *hooks;
  g_object_ref (p->hooks.settings);
  if (p->hooks.talk)
    g_object_ref (p->hooks.talk);
  p->window = window;
  p->language = g_strdup (language);
  p->page = dictate_settings_subpage_new (hooks->pages, known ? known->name : language, NULL, &p->cards);
  g_object_set_data_full (G_OBJECT (p->page), "dictate-models", p, page_free);
  g_signal_connect (p->hooks.settings, "changed", G_CALLBACK (on_choice_changed), p);
  g_signal_connect (p->page, "map", G_CALLBACK (on_map), p);
  refresh (p);
  return p->page;
}
