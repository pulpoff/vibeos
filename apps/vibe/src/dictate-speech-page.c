/* dictate-speech-page: see dictate-speech-page.h. */
#include "dictate-speech-page.h"
#include "dictate-catalogue.h"
#include "dictate-models-page.h"
#include "dictate-settings-rows.h"
#include "dictate-vision.h"
#include "dictate-voice.h"

#include <glib/gi18n.h>

/* how fast Vibe speaks (talk-speed): up to three times its voice's pace, for people used to fast speech */
static const struct { double speed; const char *label; } RATES[] = {
  { 0.75, NC_("speech speed", "Slower") }, { 1.0, NC_("speech speed", "Normal") }, { 1.25, "1.25×" },
  { 1.5, "1.5×" }, { 2.0, "2×" }, { 2.5, "2.5×" }, { 3.0, "3×" },
};

/* how much Vibe says (talk-verbosity) */
static const struct { const char *value, *label, *summary; } VERBOSITY[] = {
  { "short", NC_("reply length", "Short"), N_("A sentence") },
  { "normal", NC_("reply length", "Normal"), N_("One to three sentences") },
  { "detailed", NC_("reply length", "Detailed"), N_("More, when the question needs it") },
};

/* who speaks (talk-voice-gender), where the voice has a man and a woman */
static const char *const GENDERS[] = { "male", "female" };

static const char *
gender_label (guint i)
{
  if (i)
    /* TRANSLATORS: Vibe's voice in Settings: a woman speaks (Russian's voice has a man's and a woman's) */
    return C_("voice gender", "Female");
  /* TRANSLATORS: Vibe's voice in Settings: a man speaks (Russian's voice has a man's and a woman's) */
  return C_("voice gender", "Male");
}

static guint
gender_index (GSettings *settings)
{
  g_autofree char *value = g_settings_get_string (settings, "talk-voice-gender");

  return !g_strcmp0 (value, GENDERS[1]);
}

const char *
dictate_voice_gender_label (GSettings *settings)
{
  return gender_label (gender_index (settings));
}

static void
gender_chosen (GSettings *settings, guint index)
{
  /* the voice takes it from its next sentence */
  g_settings_set_string (settings, "talk-voice-gender", GENDERS[index]);
}

void
dictate_voice_gender_choose (GtkWidget *window, GSettings *settings)
{
  const char *labels[G_N_ELEMENTS (GENDERS)];

  for (guint i = 0; i < G_N_ELEMENTS (GENDERS); i++)
    labels[i] = gender_label (i);
  /* TRANSLATORS: the dialog choosing whether a man or a woman speaks for Vibe */
  dictate_settings_choose (window, settings, _("Voice"), labels, NULL, G_N_ELEMENTS (GENDERS),
                           gender_index (settings), gender_chosen);
}

typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *window;
  GSettings *settings;
  GtkWidget *rate, *voice, *verbosity, *cues, *cues_switch, *listen, *listen_switch;
  gboolean syncing;
  gulong vision_watch;
} Page;

static guint
rate_index (GSettings *settings)
{
  double speed = g_settings_get_double (settings, "talk-speed");
  guint best = 1;

  for (guint i = 0; i < G_N_ELEMENTS (RATES); i++)
    if (ABS (RATES[i].speed - speed) < ABS (RATES[best].speed - speed))
      best = i;
  return best;
}

static guint
verbosity_index (GSettings *settings)
{
  g_autofree char *value = g_settings_get_string (settings, "talk-verbosity");

  for (guint i = 0; i < G_N_ELEMENTS (VERBOSITY); i++)
    if (!g_strcmp0 (VERBOSITY[i].value, value))
      return i;
  return 1;
}

/* the short sounds and vibrations are one switch: on while either is on (Vision help turns both on) */
static gboolean
cues_on (GSettings *settings)
{
  return dictate_setting_on (settings, "cue-sounds") || dictate_setting_on (settings, "cue-haptics");
}

char *
dictate_speech_summary (GSettings *settings)
{
  const char *rate = g_dpgettext2 (NULL, "speech speed", RATES[rate_index (settings)].label);

  if (cues_on (settings))
    /* TRANSLATORS: under "Voice and sounds" in Vibe's settings; %s is how fast Vibe speaks: Normal, 1.5× */
    return g_strdup_printf (_("Speed: %s · Sounds on"), rate);
  /* TRANSLATORS: under "Voice and sounds" in Vibe's settings; %s is how fast Vibe speaks: Normal, 1.5× */
  return g_strdup_printf (_("Speed: %s · Sounds off"), rate);
}

/* the voice Vibe speaks the language with now, by its name, and who speaks where it has a man and a woman */
static char *
voice_summary (Page *p)
{
  const char *language = p->hooks.language (p->hooks.data);
  g_autofree char *id = dictate_catalogue_in_use (p->settings, language, DICTATE_OPTION_VOICE);
  g_autoptr (DictateOption) option = id ? dictate_catalogue_find (language, DICTATE_OPTION_VOICE, id) : NULL;
  const char *name = option ? option->title : id;

  if (!name)
    return g_strdup (_("No voice for this language yet"));
  if (!dictate_voice_has_genders (language))
    return g_strdup (name);
  return g_strdup_printf ("%s · %s", name, dictate_voice_gender_label (p->settings));
}

static void
show (Page *p)
{
  g_autofree char *voice = voice_summary (p);

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (p->rate),
                             g_dpgettext2 (NULL, "speech speed", RATES[rate_index (p->settings)].label));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->voice), voice);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (p->verbosity),
                             g_dpgettext2 (NULL, "reply length", VERBOSITY[verbosity_index (p->settings)].label));
  gboolean vision = dictate_vision_help ();

  p->syncing = TRUE;
  g_object_set (p->cues_switch, "active", cues_on (p->settings), NULL);
  g_object_set (p->listen_switch, "active", dictate_setting_on (p->settings, "talk-listen-again"), NULL);
  p->syncing = FALSE;
  /* on and dimmed while Vision help turns them on; their own values kept for after */
  gtk_widget_set_sensitive (p->cues, !vision);
  gtk_widget_set_sensitive (p->listen, !vision);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->cues),
                               vision ? _("On while Vision help is on")
                               : _("A short sound and vibration when Vibe listens, works, is done or fails"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->listen),
                               vision ? _("On while Vision help is on")
                               : _("Once a reply has been spoken, Vibe listens for your answer"));
}

static void
on_setting (GSettings *settings, const char *key, Page *p)
{
  show (p);
}

static void
page_free (gpointer data)
{
  Page *p = data;

  g_signal_handlers_disconnect_by_data (p->settings, p);
  dictate_vision_unwatch (p->vision_watch);
  g_object_unref (p->settings);
  g_clear_object (&p->hooks.settings);
  g_clear_object (&p->hooks.talk);
  g_free (p);
}

static void
rate_chosen (GSettings *settings, guint index)
{
  g_settings_set_double (settings, "talk-speed", RATES[index].speed);
}

static void
on_rate (VibeosListRow *row, Page *p)
{
  const char *labels[G_N_ELEMENTS (RATES)];

  for (guint i = 0; i < G_N_ELEMENTS (RATES); i++)
    labels[i] = g_dpgettext2 (NULL, "speech speed", RATES[i].label);
  dictate_settings_choose (p->window, p->settings, _("Speech rate"), labels, NULL, G_N_ELEMENTS (RATES),
                           rate_index (p->settings), rate_chosen);
}

/* the voice is chosen where all of the language's voices are, its Models page; a man's or a woman's too, where it
 * has both (normal-r1 P2-21: "Voice" had two places, and this one only chose who speaks) */
static void
on_voice (VibeosListRow *row, Page *p)
{
  vibeos_page_stack_push (p->hooks.pages,
                          dictate_models_page_new (p->window, &p->hooks, p->hooks.language (p->hooks.data)));
}

static void
verbosity_chosen (GSettings *settings, guint index)
{
  g_settings_set_string (settings, "talk-verbosity", VERBOSITY[index].value);
}

static void
on_verbosity (VibeosListRow *row, Page *p)
{
  const char *labels[G_N_ELEMENTS (VERBOSITY)], *summaries[G_N_ELEMENTS (VERBOSITY)];

  for (guint i = 0; i < G_N_ELEMENTS (VERBOSITY); i++)
    {
      labels[i] = g_dpgettext2 (NULL, "reply length", VERBOSITY[i].label);
      summaries[i] = _(VERBOSITY[i].summary);
    }
  dictate_settings_choose (p->window, p->settings, _("Answers"), labels, summaries, G_N_ELEMENTS (VERBOSITY),
                           verbosity_index (p->settings), verbosity_chosen);
}

/* one switch, both keys */
static void
on_cues (GObject *toggle, GParamSpec *pspec, Page *p)
{
  gboolean active = FALSE;

  if (p->syncing || dictate_vision_help ())
    return;
  g_object_get (toggle, "active", &active, NULL);
  /* (not g_settings_delay: these are the window's settings, which would stay delayed) */
  g_settings_set_boolean (p->settings, "cue-sounds", active);
  g_settings_set_boolean (p->settings, "cue-haptics", active);
}

static void
on_listen (GObject *toggle, GParamSpec *pspec, Page *p)
{
  gboolean active = FALSE;

  if (p->syncing || dictate_vision_help ())
    return;
  g_object_get (toggle, "active", &active, NULL);
  g_settings_set_boolean (p->settings, "talk-listen-again", active);
}

GtkWidget *
dictate_speech_page_new (GtkWidget *window, const DictateSettingsHooks *hooks)
{
  Page *p = g_new0 (Page, 1);
  GSettings *settings = hooks->settings;
  GtkWidget *cards, *page = dictate_settings_subpage_new (hooks->pages, _("Voice and sounds"), NULL, &cards);

  p->hooks = *hooks;
  g_object_ref (p->hooks.settings);
  if (p->hooks.talk)
    g_object_ref (p->hooks.talk);
  p->window = window;
  p->settings = g_object_ref (settings);
  p->rate = dictate_settings_link_row (cards, _("Speech rate"), _("How fast Vibe speaks"), G_CALLBACK (on_rate), p);
  /* TRANSLATORS: a row in Vibe's settings, under Speech rate: the voice Vibe speaks with, whose name is under it; it
   * opens the language's voices */
  p->voice = dictate_settings_link_row (cards, _("Voice"), NULL, G_CALLBACK (on_voice), p);
  p->verbosity = dictate_settings_link_row (cards, _("Answers"), _("How much Vibe says"), G_CALLBACK (on_verbosity),
                                            p);
  p->listen = dictate_settings_toggle_row (cards, _("Listen after a reply"), NULL, &p->listen_switch);
  g_signal_connect (p->listen_switch, "notify::active", G_CALLBACK (on_listen), p);
  p->cues = dictate_settings_toggle_row (cards, _("Sounds and vibration"), NULL, &p->cues_switch);
  g_signal_connect (p->cues_switch, "notify::active", G_CALLBACK (on_cues), p);
  g_signal_connect (settings, "changed", G_CALLBACK (on_setting), p);
  p->vision_watch = dictate_vision_watch (G_CALLBACK (on_setting), p);
  g_object_set_data_full (G_OBJECT (page), "dictate-speech", p, page_free);
  show (p);
  return page;
}
