/* dictate-settings: see dictate-settings.h. */
#include "dictate-settings.h"
#include "dictate-access.h"
#include "dictate-debuglog-page.h"
#include "dictate-dev-page.h"
#include "dictate-l10n.h"
#include "dictate-language-page.h"
#include "dictate-lock.h"
#include "dictate-memory.h"
#include "dictate-models.h"
#include "dictate-offline.h"
#include "dictate-provider.h"
#include "dictate-settings-rows.h"
#include "dictate-speech-page.h"
#include "dictate-tools.h"
#include "dictate-vision.h"
#include "dictate-voicematch.h"
#include "dictate-voicematch-page.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

/* the shell's: the app a double press of the power button opens (Settings > System > Gestures), where the shell is
 * installed; Vibe's by default */
#define SHELL_SCHEMA "vibeos.Shell"
#define TWICE_KEY    "power-double-press-app"
#define VIBE_DESKTOP "vibeos.Agent.desktop"

typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *window, *page;
  GtkWidget *language, *speech, *privacy, *access, *memory, *dev;
  GtkWidget *vision, *vision_switch;  /* Vision help, where libvibeos has its key */
  GtkWidget *speak, *speak_switch, *announce, *announce_switch;  /* Vision help turns these on (dictate-vision.h) */
  GtkWidget *twice, *twice_switch;
  gulong vision_watch;
  GSettings *shell;             /* vibeos.Shell, NULL where it has no power-double-press-app */
  gboolean syncing;
  GtkWidget *language_page;     /* (weak) open over this one */
} Page;

/* ---------------- what each sub-page's row says ---------------- */

static char *
privacy_summary (GSettings *settings)
{
  g_autofree char *how = g_settings_get_string (settings, "outward-confirm");
  gboolean private = g_settings_get_boolean (settings, "talk-private");

  /* Vision help has no countdown: everything waits for volume up (normal-r1 P2-22) */
  return g_strdup_printf ("%s · %s", private ? _("Private mode on") : _("Private mode off"),
                          g_strcmp0 (how, "wait") && !dictate_vision_help () ? _("messages send after 3 seconds")
                                                                             : _("messages wait for you"));
}

static char *
access_summary (GSettings *settings)
{
  guint n;
  const DictateAccess *access = dictate_access_list (&n);
  g_autoptr (GPtrArray) off = g_ptr_array_new ();

  for (guint i = 0; i < n; i++)
    if (dictate_tools_area_has_tools (access[i].key) && !g_settings_get_boolean (settings, access[i].key))
      g_ptr_array_add (off, (gpointer) _(access[i].title));
  if (!off->len)
    return g_strdup (_("All turned on"));
  g_ptr_array_add (off, NULL);
  {
    g_autofree char *list = g_strjoinv (", ", (char **) off->pdata);

    /* TRANSLATORS: under "What Vibe can use" in Vibe's settings; %s lists what is turned off: Calls, Android apps */
    return g_strdup_printf (_("Off: %s"), list);
  }
}

static void
show (Page *p)
{
  const DictateLanguage *now = dictate_language_lookup (p->hooks.language (p->hooks.data));
  g_autofree char *speech = dictate_speech_summary (p->hooks.settings);
  g_autofree char *privacy = privacy_summary (p->hooks.settings);
  g_autofree char *access = access_summary (p->hooks.settings);
  g_autofree char *dev = dictate_dev_summary (p->hooks.settings);

  gboolean vision = dictate_vision_help ();

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (p->language), now ? now->name : NULL);
  p->syncing = TRUE;
  if (p->vision)
    g_object_set (p->vision_switch, "active", vision, NULL);
  /* the switches Vision help turns on: on and dimmed while it is, their own values kept for after */
  g_object_set (p->speak_switch, "active", dictate_setting_on (p->hooks.settings, "talk-speak"), NULL);
  g_object_set (p->announce_switch, "active", dictate_setting_on (p->hooks.settings, "announce-calls"), NULL);
  p->syncing = FALSE;
  gtk_widget_set_sensitive (p->speak, !vision);
  gtk_widget_set_sensitive (p->announce, !vision);
  /* U12: what the switch does, as it is now */
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->speak),
                               vision ? _("On while Vision help is on")
                               : g_settings_get_boolean (p->hooks.settings, "talk-speak")
                               ? _("Replies are spoken") : _("Replies are only written"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->announce),
                               vision ? _("On while Vision help is on")
                               : _("Vibe says who is calling, also when it is closed"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->speech), speech);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->privacy), privacy);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->access), access);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->memory),
                               g_settings_get_boolean (p->hooks.settings, "memory")
                               ? _("Vibe keeps notes about you") : C_("memory", "Off"));
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->dev), dev);
  if (p->shell)
    {
      g_autofree char *app = g_settings_get_string (p->shell, TWICE_KEY);

      p->syncing = TRUE;
      g_object_set (p->twice_switch, "active", g_str_equal (app, VIBE_DESKTOP), NULL);
      p->syncing = FALSE;
    }
}

void
dictate_settings_page_refresh (GtkWidget *page)
{
  Page *p = g_object_get_data (G_OBJECT (page), "dictate-settings");

  if (!p)
    return;
  show (p);
  if (p->language_page)
    dictate_language_page_refresh (p->language_page);
}

static void
on_setting_changed (GSettings *settings, const char *key, Page *p)
{
  /* (the language is the window's to say, dictate_settings_page_refresh: its setting changes before the engine's) */
  show (p);
}

/* back on this page from one over it */
static void
on_map (GtkWidget *page, Page *p)
{
  show (p);
}

static void
page_free (gpointer data)
{
  Page *p = data;

  if (g_object_get_data (G_OBJECT (p->window), "dictate-settings-page") == p->page)
    g_object_set_data (G_OBJECT (p->window), "dictate-settings-page", NULL);
  g_signal_handlers_disconnect_by_data (p->hooks.settings, p);
  dictate_vision_unwatch (p->vision_watch);
  if (p->shell)
    g_signal_handlers_disconnect_by_data (p->shell, p);
  g_clear_weak_pointer (&p->language_page);
  g_clear_object (&p->shell);
  g_clear_object (&p->hooks.settings);
  g_clear_object (&p->hooks.talk);
  g_free (p);
}

/* ---------------- Privacy ---------------- */

/* when Vibe says nothing on its own (quiet-hours) */
static const struct { const char *value, *label; } QUIET[] = {
  { "", N_("Off") }, { "22:00-07:00", "22:00–07:00" }, { "23:00-07:00", "23:00–07:00" },
  { "21:00-06:00", "21:00–06:00" }, { "00:00-08:00", "00:00–08:00" },
};

typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *window;
  GtkWidget *no_pin, *quiet, *quiet_calls, *send, *send_switch, *where, *voice;
  gboolean syncing;
  gulong vision_watch;
} Privacy;

/* the quiet hours' row, or -1 for a range not among them (set some other way) */
static int
quiet_index (GSettings *settings)
{
  g_autofree char *value = g_settings_get_string (settings, "quiet-hours");

  for (guint i = 0; i < G_N_ELEMENTS (QUIET); i++)
    if (!g_strcmp0 (QUIET[i].value, value))
      return i;
  return -1;
}

/* where what Vibe reads goes: it depends on whose model answers (dictate-provider.h) */
static void
show_where (GtkWidget *row)
{
  const DictateProvider *provider = dictate_provider_chosen ();

  if (provider)
    {
      /* TRANSLATORS: %s is a company: Anthropic */
      g_autofree char *title = g_strdup_printf (_("To %s"), provider->company);
      g_autofree char *where = g_strdup_printf (_("What Vibe reads on the phone to answer goes to %s, under your own "
                                                  "account. Web searches go through VibeOS's server, and for the "
                                                  "weather, the town's rough position goes to Open-Meteo, as from "
                                                  "the Weather app"), provider->company);

      vibeos_list_row_set_title (VIBEOS_LIST_ROW (row), title);
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row), where);
    }
  else
    {
      vibeos_list_row_set_title (VIBEOS_LIST_ROW (row), _("Only to VibeOS"));
      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (row),
                                   _("What Vibe reads on the phone goes only to VibeOS's own model server, never to "
                                     "anyone else. For the weather, the town's rough position goes to Open-Meteo, as "
                                     "from the Weather app"));
    }
}

static void
privacy_show (Privacy *q)
{
  GSettings *settings = q->hooks.settings;
  int quiet = quiet_index (settings);
  g_autofree char *hours = g_settings_get_string (settings, "quiet-hours");
  g_autofree char *how = g_settings_get_string (settings, "outward-confirm");
  gboolean vision = dictate_vision_help ();
  gboolean countdown = g_strcmp0 (how, "wait") != 0;

  vibeos_list_row_set_value (VIBEOS_LIST_ROW (q->quiet), quiet < 0 ? hours : _(QUIET[quiet].label));
  /* U12: "Calls in quiet hours" means something only while there are quiet hours */
  gtk_widget_set_visible (q->quiet_calls, hours && *hours);
  /* Vision help sends nothing on a countdown, whatever the switch says: off and dimmed while it is on, the user's own
   * choice kept for after (normal-r1 P2-22) */
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (q->send),
                               vision ? _("Off while Vision help is on: you confirm with volume up")
                               : countdown ? _("Messages and calls go after 3 seconds unless you say cancel")
                                           : _("Messages and calls wait for you to say or tap send"));
  gtk_widget_set_sensitive (q->send, !vision);
  q->syncing = TRUE;
  g_object_set (q->send_switch, "active", countdown && !vision, NULL);
  q->syncing = FALSE;
  if (q->voice)
    {
      g_autofree char *voice = dictate_voicematch_summary (settings);
      /* A3a: no voice model on the phone and no sample made: nothing there to turn on, so no row that promises it.
       * It comes back once the model is installed (and a sample made before stays, to be removed) */
      gboolean can = dictate_voice_match_ready () || dictate_voice_match_enrolled ();

      vibeos_list_row_set_summary (VIBEOS_LIST_ROW (q->voice), voice);
      gtk_widget_set_visible (q->voice, can);
    }
  show_where (q->where);
  /* plan 2.1: a swipe lock keeps nothing from Vibe, as it keeps nothing from the apps */
  gtk_widget_set_visible (q->no_pin, !dictate_lock_has_secret ());
}

static void
on_privacy_setting (GSettings *settings, const char *key, Privacy *q)
{
  privacy_show (q);
}

static void
on_privacy_map (GtkWidget *page, Privacy *q)
{
  privacy_show (q);
}

static void
privacy_free (gpointer data)
{
  Privacy *q = data;

  g_signal_handlers_disconnect_by_data (q->hooks.settings, q);
  dictate_vision_unwatch (q->vision_watch);
  g_object_unref (q->hooks.settings);
  g_clear_object (&q->hooks.talk);
  g_free (q);
}

static void
quiet_chosen (GSettings *settings, guint index)
{
  g_settings_set_string (settings, "quiet-hours", QUIET[index].value);
}

static void
on_quiet (VibeosListRow *row, Privacy *q)
{
  const char *labels[G_N_ELEMENTS (QUIET)];

  for (guint i = 0; i < G_N_ELEMENTS (QUIET); i++)
    labels[i] = _(QUIET[i].label);
  dictate_settings_choose (q->window, q->hooks.settings, _("Quiet hours"), labels, NULL, G_N_ELEMENTS (QUIET),
                           MAX (quiet_index (q->hooks.settings), 0), quiet_chosen);
}

/* on: a message or call read back goes after 3 seconds unless cancelled (countdown); off: it waits for "send" */
static void
on_send (GObject *toggle, GParamSpec *pspec, Privacy *q)
{
  gboolean active = FALSE;

  if (q->syncing || dictate_vision_help ())
    return;
  g_object_get (toggle, "active", &active, NULL);
  g_settings_set_string (q->hooks.settings, "outward-confirm", active ? "countdown" : "wait");
}

static void
on_voice (VibeosListRow *row, Privacy *q)
{
  vibeos_page_stack_push (q->hooks.pages,
                          dictate_voicematch_page_new (q->window, q->hooks.pages, q->hooks.settings, q->hooks.talk,
                                                       q->hooks.language (q->hooks.data)));
}

static void
on_privacy (VibeosListRow *row, Page *p)
{
  Privacy *q = g_new0 (Privacy, 1);
  GtkWidget *cards, *page = dictate_settings_subpage_new (p->hooks.pages, _("Privacy"), NULL, &cards);

  q->hooks = p->hooks;
  g_object_ref (q->hooks.settings);
  if (q->hooks.talk)
    g_object_ref (q->hooks.talk);
  q->window = p->window;
  q->no_pin = dictate_settings_info_row (cards, _("Your phone has no PIN"),
                                         _("Anyone who picks it up can ask Vibe to read your messages, as they can "
                                           "open the apps. A PIN or pattern is set in the system Settings, under "
                                           "Lock screen"));
  dictate_settings_switch_row (q->hooks.settings, cards, _("Private mode"),
                               _("Replies only in headphones; on the speaker short, with no names or messages read "
                                 "out"),
                               "talk-private");
  q->quiet = dictate_settings_link_row (cards, _("Quiet hours"), _("Vibe says nothing and plays no sound on its own"),
                                        G_CALLBACK (on_quiet), q);
  q->quiet_calls = dictate_settings_switch_row (q->hooks.settings, cards, _("Calls in quiet hours"),
                                                _("Calls are still announced"), "quiet-calls");
  q->send = dictate_settings_toggle_row (cards, _("Send after 3 seconds"), NULL, &q->send_switch);
  g_signal_connect (q->send_switch, "notify::active", G_CALLBACK (on_send), q);
  q->voice = dictate_settings_link_row (cards, _("Voice match"), NULL, G_CALLBACK (on_voice), q);
  {
    GdkRGBA fill = vibeos_color (VIBEOS_SECONDARY_CONTAINER), glyph = vibeos_color (VIBEOS_ON_SECONDARY_CONTAINER);

    vibeos_list_row_set_icon_circle (VIBEOS_LIST_ROW (q->voice), "dictate-mic-symbolic", &fill, &glyph);
  }
  /* where what it reads goes */
  q->where = dictate_settings_info_row (cards, _("Only to VibeOS"), NULL);
  g_signal_connect (q->hooks.settings, "changed", G_CALLBACK (on_privacy_setting), q);
  q->vision_watch = dictate_vision_watch (G_CALLBACK (on_privacy_setting), q);
  /* back from Voice match, its summary may have changed */
  g_signal_connect (page, "map", G_CALLBACK (on_privacy_map), q);
  g_object_set_data_full (G_OBJECT (page), "dictate-privacy", q, privacy_free);
  privacy_show (q);
  vibeos_page_stack_push (p->hooks.pages, page);
}

/* ---------------- What Vibe can use ---------------- */

/* Under each switch, what it is for, so what stops working while it is off (normal-r1 P1-7). The Android apps' says
 * more: what Vibe does there, and what it asks first */
static const struct { const char *key, *summary; } ACCESS_SUMMARY[] = {
  /* TRANSLATORS: under the switch "Phone calls" in "What Vibe can use" (Vibe's settings): what it lets Vibe do */
  { "access-calls", N_("Calling, answering by voice, the call log, and saying who is calling") },
  /* TRANSLATORS: under the switch "Messages" in "What Vibe can use" */
  { "access-messages", N_("Reading and sending texts, and saying when one comes") },
  /* TRANSLATORS: under the switch "Contacts" in "What Vibe can use" */
  { "access-contacts", N_("Finding people and their numbers, and adding new ones") },
  /* TRANSLATORS: under the switch "Calendar" in "What Vibe can use" */
  { "access-calendar", N_("Reading your events and adding new ones") },
  /* TRANSLATORS: under the switch "Alarms and timers" in "What Vibe can use" */
  { "access-alarms", N_("Setting, listing and cancelling alarms and timers") },
  /* TRANSLATORS: under the switch "Settings" in "What Vibe can use": the phone's settings Vibe may change */
  { "access-settings", N_("Wi-Fi, Bluetooth, mobile data, brightness, volume and the flashlight") },
  /* TRANSLATORS: under the switch "Apps" in "What Vibe can use" */
  { "access-apps", N_("Opening apps, and pausing or skipping what plays") },
  /* TRANSLATORS: under the switch "Android apps" in "What Vibe can use" */
  { "access-android", N_("Vibe reads their screens and taps for you. It asks before it sends, orders or pays") },
  /* TRANSLATORS: under the switch "Files" in "What Vibe can use" */
  { "access-files", N_("Finding, opening, reading and writing your files") },
  /* TRANSLATORS: under the switch "Location and maps" in "What Vibe can use" */
  { "access-location", N_("Where you are, the weather, opening hours and directions") },
  /* TRANSLATORS: under the switch "Web" in "What Vibe can use" */
  { "access-web", N_("Searching the web") },
};

static const char *
access_summary_of (const char *key)
{
  for (guint i = 0; i < G_N_ELEMENTS (ACCESS_SUMMARY); i++)
    if (g_str_equal (ACCESS_SUMMARY[i].key, key))
      return _(ACCESS_SUMMARY[i].summary);
  return NULL;
}

/* The two switches a blind user's day hangs on: calls announced and answered by voice, texts announced and read. In
 * Vision help, turning one off is asked first, and once it is off Vibe says so (normal-r1 P1-7) */
typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *window, *page;
  GtkWidget *calls, *messages;  /* their switches */
  gboolean syncing;
} Access;

static void
access_free (gpointer data)
{
  Access *a = data;

  g_signal_handlers_disconnect_by_data (a->hooks.settings, a);
  g_clear_object (&a->hooks.settings);
  g_clear_object (&a->hooks.talk);
  g_free (a);
}

static void
access_show (Access *a)
{
  a->syncing = TRUE;
  if (a->calls)
    g_object_set (a->calls, "active", g_settings_get_boolean (a->hooks.settings, "access-calls"), NULL);
  if (a->messages)
    g_object_set (a->messages, "active", g_settings_get_boolean (a->hooks.settings, "access-messages"), NULL);
  a->syncing = FALSE;
}

static void
on_access_setting (GSettings *settings, const char *key, Access *a)
{
  if (g_str_equal (key, "access-calls") || g_str_equal (key, "access-messages"))
    access_show (a);
}

typedef struct {
  Access *a;
  const char *key;
} AccessOff;

static void
access_off (gpointer data)
{
  AccessOff *off = data;
  Access *a = off->a;
  const char *language = a->hooks.language (a->hooks.data);

  g_settings_set_boolean (a->hooks.settings, off->key, FALSE);
  /* (asked only in Vision help, where it is said too) */
  if (a->hooks.say && dictate_vision_help ())
    a->hooks.say (language,
                  g_str_equal (off->key, "access-calls")
                    /* TRANSLATORS: said by Vibe, in the language it speaks, once "Phone calls" is turned off in its
                     * settings while Vision help is on */
                    ? dictate_l10n (language, N_("Vibe won't announce calls now."))
                    /* TRANSLATORS: said by Vibe, in the language it speaks, once "Messages" is turned off in its
                     * settings while Vision help is on */
                    : dictate_l10n (language, N_("Vibe won't announce or read your messages now.")),
                  a->hooks.data);
}

static void
on_access_toggle (GObject *toggle, GParamSpec *pspec, Access *a)
{
  const char *key = g_object_get_data (toggle, "dictate-key");
  gboolean calls = g_str_equal (key, "access-calls");
  gboolean active = FALSE;
  AccessOff *off;

  if (a->syncing)
    return;
  g_object_get (toggle, "active", &active, NULL);
  if (active || !dictate_vision_help ())
    {
      g_settings_set_boolean (a->hooks.settings, key, active);
      return;
    }
  /* the switch stays on until it is agreed */
  access_show (a);
  off = g_new0 (AccessOff, 1);
  off->a = a;
  off->key = key;
  dictate_settings_ask (a->window, a->page, calls ? _("Turn off Phone calls?") : _("Turn off Messages?"),
                        calls ? _("Vibe will stop announcing calls, and can't answer or make them for you.")
                              : _("Vibe will stop announcing new messages, and can't read or send them for you."),
                        _("Turn off"), access_off, off, g_free);
}

static void
on_access (VibeosListRow *row, Page *p)
{
  GtkWidget *cards, *page = dictate_settings_subpage_new (p->hooks.pages, _("What Vibe can use"), NULL, &cards);
  Access *a = g_new0 (Access, 1);
  guint n;
  const DictateAccess *access = dictate_access_list (&n);

  a->hooks = p->hooks;
  g_object_ref (a->hooks.settings);
  if (a->hooks.talk)
    g_object_ref (a->hooks.talk);
  a->window = p->window;
  a->page = page;
  /* a switch only for what Vibe has tools for */
  for (guint i = 0; i < n; i++)
    {
      const char *key = access[i].key;
      GtkWidget *toggle = NULL;

      if (!dictate_tools_area_has_tools (key))
        continue;
      if (!g_str_equal (key, "access-calls") && !g_str_equal (key, "access-messages"))
        {
          dictate_settings_switch_row (p->hooks.settings, cards, _(access[i].title), access_summary_of (key), key);
          continue;
        }
      dictate_settings_toggle_row (cards, _(access[i].title), access_summary_of (key), &toggle);
      g_object_set_data (G_OBJECT (toggle), "dictate-key", (gpointer) key);
      g_signal_connect (toggle, "notify::active", G_CALLBACK (on_access_toggle), a);
      if (g_str_equal (key, "access-calls"))
        a->calls = toggle;
      else
        a->messages = toggle;
    }
  g_signal_connect (a->hooks.settings, "changed", G_CALLBACK (on_access_setting), a);
  g_object_set_data_full (G_OBJECT (page), "dictate-access", a, access_free);
  access_show (a);
  vibeos_page_stack_push (p->hooks.pages, page);
}

/* ---------------- Memory and conversation ---------------- */

static void
forget (gpointer data)
{
  dictate_memory_forget ();
}

/* "Forget all" asks again: it sits beside Close, and nothing brings the notes back (normal-r1 P2-23) */
static void
on_forget (VibeosDialog *dialog, int response, gpointer data)
{
  GtkWidget *window = data;

  if (response == VIBEOS_RESPONSE_OK)
    dictate_settings_ask (window, window, _("Forget everything Vibe knows about you?"),
                          _("The notes Vibe keeps about you are deleted from the phone. They can't be brought back."),
                          _("Forget"), forget, NULL, NULL);
}

/* the notes, as they are, and forgetting them */
static void
on_remembered (VibeosListRow *row, GtkWidget *window)
{
  g_autofree char *notes = dictate_memory_notes ();
  VibeosDialog *dialog = vibeos_dialog_new (_("What Vibe remembers"));

  if (notes)
    {
      GtkWidget *text = gtk_label_new (notes);
      GtkWidget *scroll = gtk_scrolled_window_new ();

      gtk_label_set_xalign (GTK_LABEL (text), 0);
      gtk_label_set_wrap (GTK_LABEL (text), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (text), PANGO_WRAP_WORD_CHAR);
      gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
      gtk_scrolled_window_set_propagate_natural_height (GTK_SCROLLED_WINDOW (scroll), TRUE);
      gtk_scrolled_window_set_max_content_height (GTK_SCROLLED_WINDOW (scroll), 360);
      gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), text);
      vibeos_dialog_set_content (dialog, scroll);
      vibeos_dialog_add_button (dialog, _("Forget all"), VIBEOS_RESPONSE_OK);
      g_signal_connect (dialog, "response", G_CALLBACK (on_forget), window);
    }
  else
    vibeos_dialog_set_message (dialog, _("Nothing yet. Vibe takes notes about you as you talk with it."));
  vibeos_dialog_add_button (dialog, _("Close"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_present (dialog, window);
}

typedef struct {
  DictateSettingsHooks hooks;
  GtkWidget *clear;
} Memory;

static void
on_clear (VibeosListRow *row, Memory *m)
{
  m->hooks.clear_conversation (m->hooks.data);
}

/* whether there is a conversation to clear, each time the page shows */
static void
on_memory_map (GtkWidget *page, Memory *m)
{
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (m->clear), m->hooks.has_conversation (m->hooks.data));
}

static void
on_memory (VibeosListRow *row, Page *p)
{
  Memory *m = g_new0 (Memory, 1);
  GtkWidget *cards, *page = dictate_settings_subpage_new (p->hooks.pages, _("Memory and conversation"), NULL, &cards);

  m->hooks = p->hooks;
  dictate_settings_switch_row (p->hooks.settings, cards, _("Memory"),
                               _("Vibe keeps notes about you on this phone, so that it still knows you later"),
                               "memory");
  dictate_settings_link_row (cards, _("What Vibe remembers"), _("Read it, or have it forgotten"),
                             G_CALLBACK (on_remembered), p->window);
  m->clear = vibeos_list_row_new (_("Clear conversation"), _("Deletes it from the phone; the notes about you stay"));
  g_signal_connect (m->clear, "clicked", G_CALLBACK (on_clear), m);
  vibeos_card_list_append (VIBEOS_CARD_LIST (cards), m->clear);
  /* (the window, whose hooks these are, outlives its pages) */
  g_object_set_data_full (G_OBJECT (page), "dictate-memory", m, g_free);
  g_signal_connect (page, "map", G_CALLBACK (on_memory_map), m);
  on_memory_map (page, m);
  vibeos_page_stack_push (p->hooks.pages, page);
}

/* ---------------- About Vibe ---------------- */

static void
viewer_back (gpointer data)
{
  vibeos_page_stack_pop (data);
}

static void
on_viewer (VibeosListRow *row, Page *p)
{
  vibeos_page_stack_push (p->hooks.pages, dictate_debuglog_page_new (p->window, p->hooks.pages, viewer_back,
                                                                     p->hooks.pages));
}

static void
on_about_dialog (VibeosListRow *row, Page *p)
{
  p->hooks.about (p->hooks.data);
}

/* the introduction again, for whoever skipped it, or wants to hear it once more (normal-r1 P2-27) */
static void
on_introduction (VibeosListRow *row, Page *p)
{
  if (p->hooks.introduction)
    p->hooks.introduction (p->hooks.data);
}

static void
on_about (VibeosListRow *row, Page *p)
{
  GtkWidget *cards, *page = dictate_settings_subpage_new (p->hooks.pages, _("About Vibe"), NULL, &cards);

  dictate_settings_link_row (cards, _("About Vibe"), _("Version, licence and who made it"),
                             G_CALLBACK (on_about_dialog), p);
  /* TRANSLATORS: a row in Settings › About Vibe that starts Vibe's first-run introduction again */
  dictate_settings_link_row (cards, _("Introduction"), _("Hear Vibe's introduction again"),
                             G_CALLBACK (on_introduction), p);
  dictate_settings_switch_row (p->hooks.settings, cards, _("Debug log"),
                               _("Each turn is recorded on the phone, and only there, to find what went wrong"),
                               "debug-log");
  dictate_settings_link_row (cards, _("View debug log"), NULL, G_CALLBACK (on_viewer), p);
  vibeos_page_stack_push (p->hooks.pages, page);
}

/* ---------------- the first page ---------------- */

static void
on_back (VibeosTopBar *bar, Page *p)
{
  p->hooks.back (p->hooks.data);
}

static void
on_language (VibeosListRow *row, Page *p)
{
  GtkWidget *page = dictate_language_page_new (p->window, &p->hooks);

  g_set_weak_pointer (&p->language_page, page);
  vibeos_page_stack_push (p->hooks.pages, page);
}

static void
on_speech (VibeosListRow *row, Page *p)
{
  vibeos_page_stack_push (p->hooks.pages, dictate_speech_page_new (p->window, &p->hooks));
}

static void
on_dev (VibeosListRow *row, Page *p)
{
  vibeos_page_stack_push (p->hooks.pages,
                          dictate_dev_page_new (p->window, p->hooks.pages, p->hooks.settings, p->hooks.show_card,
                                                p->hooks.open_projects, p->hooks.data));
}

/* Vision help agreed off: then said, though the replies may be only written from now on, with how to have it back
 * (normal-r1 P1-6), as when its card turns it off */
static void
vision_off (gpointer data)
{
  Page *p = data;
  const char *language = p->hooks.language (p->hooks.data);

  dictate_vision_set_help (FALSE);
  if (p->hooks.say)
    p->hooks.say (language, dictate_offline_vision_line (language, dictate_vision_way_back ()), p->hooks.data);
}

/* Vision help, phone-wide. On at once; off is asked first (normal-r1 P1-6): the row is the page's first, Settings is
 * one swipe from the face, and a stray tap anywhere on it would leave a blind user without Vibe's voice, with nothing
 * said */
static void
on_vision (GObject *toggle, GParamSpec *pspec, Page *p)
{
  gboolean active = FALSE;

  if (p->syncing)
    return;
  g_object_get (toggle, "active", &active, NULL);
  if (active || !dictate_vision_help ())
    {
      dictate_vision_set_help (active);
      return;
    }
  /* the switch stays on until it is agreed */
  p->syncing = TRUE;
  g_object_set (toggle, "active", TRUE, NULL);
  p->syncing = FALSE;
  dictate_settings_ask (p->window, p->page, _("Turn off Vision help?"),
                        _("Vibe will stop reading everything aloud, and the volume keys go back to the volume."),
                        _("Turn off"), vision_off, p, NULL);
}

static void
on_vision_changed (GSettings *settings, const char *key, Page *p)
{
  show (p);
}

/* a switch Vision help may force: the user's own choice, written only while the mode leaves it to them */
static void
on_forced (GObject *toggle, GParamSpec *pspec, Page *p)
{
  gboolean active = FALSE;

  if (p->syncing || dictate_vision_help ())
    return;
  g_object_get (toggle, "active", &active, NULL);
  g_settings_set_boolean (p->hooks.settings, g_object_get_data (toggle, "dictate-key"), active);
}

static GtkWidget *
forced_row (Page *p, GtkWidget *cards, const char *title, const char *key, GtkWidget **toggle)
{
  GtkWidget *row = dictate_settings_toggle_row (cards, title, NULL, toggle);

  g_object_set_data (G_OBJECT (*toggle), "dictate-key", (gpointer) key);
  g_signal_connect (*toggle, "notify::active", G_CALLBACK (on_forced), p);
  return row;
}

/* power twice agreed off in Vision help: said, in the language Vibe speaks (normal-r1 P1-7) */
static void
twice_off (gpointer data)
{
  Page *p = data;
  const char *language = p->hooks.language (p->hooks.data);

  g_settings_set_string (p->shell, TWICE_KEY, "");
  if (p->hooks.say)
    /* TRANSLATORS: said by Vibe, in the language it speaks, once "Press the power button twice" is turned off in its
     * settings while Vision help is on */
    p->hooks.say (language, dictate_l10n (language, N_("Pressing the power button twice won't open Vibe now.")),
                  p->hooks.data);
}

/* a double press of the power button: Vibe opens, or nothing (another app chosen in Settings is replaced by Vibe when
 * this is turned on). In Vision help it is a blind user's way in, and back once the mode is off: turning it off is
 * asked first (normal-r1 P1-7) */
static void
on_twice (GObject *toggle, GParamSpec *pspec, Page *p)
{
  gboolean active = FALSE;

  if (p->syncing)
    return;
  g_object_get (toggle, "active", &active, NULL);
  if (active || !dictate_vision_help ())
    {
      g_settings_set_string (p->shell, TWICE_KEY, active ? VIBE_DESKTOP : "");
      return;
    }
  /* the switch stays on until it is agreed */
  p->syncing = TRUE;
  g_object_set (toggle, "active", TRUE, NULL);
  p->syncing = FALSE;
  dictate_settings_ask (p->window, p->page, _("Turn off the power button shortcut?"),
                        _("Pressing the power button twice won't open Vibe any more, also on the lock screen."),
                        _("Turn off"), twice_off, p, NULL);
}

static void
on_shell_changed (GSettings *settings, const char *key, Page *p)
{
  if (g_str_equal (key, TWICE_KEY))
    show (p);
}

/* vibeos.Shell where it has power-double-press-app (the shell's package may be older, or not installed) */
static GSettings *
shell_settings (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, SHELL_SCHEMA, TRUE) : NULL;

  return schema && g_settings_schema_has_key (schema, TWICE_KEY) ? g_settings_new (SHELL_SCHEMA) : NULL;
}

GtkWidget *
dictate_settings_page_new (GtkWidget *window, const DictateSettingsHooks *hooks)
{
  Page *p = g_new0 (Page, 1);
  GtkWidget *bar = vibeos_top_bar_new (_("Settings"));
  GtkWidget *cards = vibeos_card_list_new (), *scroll = spongy_scroll_view_new ();

  p->hooks = *hooks;
  g_object_ref (p->hooks.settings);
  if (p->hooks.talk)
    g_object_ref (p->hooks.talk);
  p->window = window;
  p->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (p->page, "dictate-settings");
  vibeos_top_bar_set_compact (VIBEOS_TOP_BAR (bar), TRUE);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect (bar, "back", G_CALLBACK (on_back), p);
  gtk_box_append (GTK_BOX (p->page), bar);

  /* first, where a helper finds it at once: Vision help (dictate-vision.h) */
  if (dictate_vision_available ())
    {
      GdkRGBA fill = vibeos_color (VIBEOS_PRIMARY_CONTAINER), glyph = vibeos_color (VIBEOS_ON_PRIMARY_CONTAINER);

      p->vision = dictate_settings_toggle_row (cards, _("Vision help"),
                                               _("For blind and low-vision users: Vibe speaks everything, and "
                                                 "nothing needs the screen"),
                                               &p->vision_switch);
      vibeos_list_row_set_icon_circle (VIBEOS_LIST_ROW (p->vision), "dictate-eye-symbolic", &fill, &glyph);
      g_signal_connect (p->vision_switch, "notify::active", G_CALLBACK (on_vision), p);
      p->vision_watch = dictate_vision_watch (G_CALLBACK (on_vision_changed), p);
    }
  /* what most people change: the language, whether replies are spoken, calls, and how to start Vibe */
  p->language = dictate_settings_link_row (cards, _("Language"), _("What Vibe hears and speaks"),
                                           G_CALLBACK (on_language), p);
  p->speak = forced_row (p, cards, _("Speak the replies"), "talk-speak", &p->speak_switch);
  p->announce = forced_row (p, cards, _("Announce calls"), "announce-calls", &p->announce_switch);
  if ((p->shell = shell_settings ()))
    {
      p->twice = dictate_settings_toggle_row (cards, _("Press the power button twice"),
                                              _("Vibe listens at once, also on the lock screen"), &p->twice_switch);
      g_signal_connect (p->twice_switch, "notify::active", G_CALLBACK (on_twice), p);
      g_signal_connect (p->shell, "changed", G_CALLBACK (on_shell_changed), p);
    }
  /* the rest, a page each, with how it is set now */
  p->speech = dictate_settings_link_row (cards, _("Voice and sounds"), NULL, G_CALLBACK (on_speech), p);
  p->privacy = dictate_settings_link_row (cards, _("Privacy"), NULL, G_CALLBACK (on_privacy), p);
  p->access = dictate_settings_link_row (cards, _("What Vibe can use"), NULL, G_CALLBACK (on_access), p);
  p->memory = dictate_settings_link_row (cards, _("Memory and conversation"), NULL, G_CALLBACK (on_memory), p);
  p->dev = dictate_settings_link_row (cards, _("Making apps"), NULL, G_CALLBACK (on_dev), p);
  dictate_settings_link_row (cards, _("About Vibe"), NULL, G_CALLBACK (on_about), p);

  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (cards), 8, 24);
  /* on a tablet the rows are a column in the middle, their switches near their text */
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), vibeos_clamp_new (cards, VIBEOS_CLAMP_SETTINGS));
  gtk_widget_set_vexpand (scroll, TRUE);
  gtk_box_append (GTK_BOX (p->page), scroll);
  g_signal_connect (p->hooks.settings, "changed", G_CALLBACK (on_setting_changed), p);
  g_object_set_data_full (G_OBJECT (p->page), "dictate-settings", p, page_free);
  g_object_set_data (G_OBJECT (window), "dictate-settings-page", p->page);
  g_signal_connect (p->page, "map", G_CALLBACK (on_map), p);
  show (p);
  return p->page;
}
