/* vibeos-vibe: Vibe (its app id vibeos.Agent, from when it was called Agent), a spoken conversation with a language
 * model, heard on the phone by the speech code Dictate has too (apps/dictate/src: Moonshine or Vosk, by the language)
 * and answered in a voice (dictate-talk.h).
 *
 * Vibe also watches the phone's calls (dictate-calls.h): one that rings is said aloud while Agent's window is open,
 * or always with Announce calls on, when Vibe keeps running with no window (--background starts it so).
 *
 * The session starts it once, at login (--login, data/vibeos.Agent-login.desktop), for Announce calls only: on, it
 * stays with no window; off, it ends at once. It never brings a window up at login, not even Vibe's introduction:
 * that comes when Vibe is opened from the apps (vibe-window.c), and stays due until then (the first-run key). The
 * owner, 2026-12-07: "lets NOT start vibe on first boot". Before, the introduction came up as the phone started, so a
 * phone just installed opened an assistant nobody had asked for. Nothing else is loaded at login: the models come
 * with a window, and go with it. It looks at the setting itself because the session applies no condition:
 * systemd's xdg-autostart generator, which starts the session's entries, reads no X-GNOME-AutostartCondition
 * (tests/test-login.sh). Two entries started it before, one for the introduction and one for Announce calls, and so
 * both started at every login: one took the bus name and the other ended, and whichever took it brought Vibe's window
 * up, the introduction or the conversation, under the lock screen; nothing closed it, and it kept its voice and its
 * models for as long as the session lasted. A window out of sight and idle now closes (vibe-window.c), and Vibe with
 * it unless Announce calls keeps it.
 *
 * The shell has Agent listen from when the power key is held (its "hold" action: extension/keylaunch.js) until the
 * speaker pauses after it is let go, its window opened, or on a locked phone with no window, answering aloud and only
 * reading until the phone is unlocked. A hold the shell gives up ("hold-cancel": the key became part of a chord)
 * sends nothing. */
#include "dictate-calls.h"
#include "dictate-lock.h"
#include "dictate-vision.h"
#include "dictate-device.h"
#include "dictate-download-dialog.h"
#include "dictate-env.h"
#include "dictate-l10n.h"
#include "dictate-models.h"
#include "dictate-talk.h"
#include "dictate-tools.h"
#include "vibe-watchdog.h"
#include "vibe-window.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <string.h>
#include <vibeos.h>

#define APP_ID          "vibeos.Agent"

static gboolean background;     /* --background: Agent for Announce calls, no window until a call rings */
static gboolean login;          /* --login: as the session starts it, for Announce calls only (see above) */
static DictateCallWatch *watch;
static GSettings *settings;
static gboolean held;           /* the app kept running with no window: Announce calls is on */
static gint64 last_message;     /* a11y-r3 item 10: the newest text told of, or there when Vibe started (bugle_db) */
static guint message_check_id;

/* Agent's window, shown or not */
static GtkWidget *
agent_window (GtkApplication *app)
{
  GList *windows = gtk_application_get_windows (app);

  return windows ? windows->data : NULL;
}

typedef struct {
  gint64 id;
  char *from, *text;
  gboolean contacts;            /* "Vibe can use: Contacts": a number is named as the contact it is */
} NewText;

static void
new_text_free (gpointer data)
{
  NewText *t = data;

  g_free (t->from);
  g_free (t->text);
  g_free (t);
}

/* a number from the contacts is said as the person's name (a11y-r5 #4): Messages names a new conversation after its
 * number. The address books are not read on the main thread */
static void
text_name_thread (GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  NewText *t = data;
  gboolean letters = FALSE;

  for (const char *p = t->from ? t->from : ""; *p && !letters; p = g_utf8_next_char (p))
    letters = g_unichar_isalpha (g_utf8_get_char (p));
  if (t->contacts && !letters)
    {
      char *name = dictate_tools_contact_name (t->from);

      if (name)
        {
          g_free (t->from);
          t->from = name;
        }
    }
  g_task_return_boolean (task, TRUE);
}

static void
on_text_named (GObject *source, GAsyncResult *result, gpointer app)
{
  NewText *t = g_task_get_task_data (G_TASK (result));
  GtkWidget *window = agent_window (app);

  /* still in the mode */
  if (!dictate_vision_help ())
    return;
  /* a window made now is told of a call first, so that it holds the text back until the call is over */
  if (!window)
    {
      window = vibe_window_new (GTK_APPLICATION (app));
      vibe_window_calls_changed (window, dictate_call_watch_calls (watch));
    }
  vibe_window_announce_message (window, t->id, t->from, t->text);
}

/* a11y-r3 item 10: a new text, in Vision help, is said ("New message from Anna. Say read it to hear it"); never
 * while a call is on or rings (what_did_i_miss has it), nor in quiet hours */
static gboolean
message_check (gpointer data)
{
  GtkApplication *app = data;
  g_autofree char *from = NULL;
  g_autofree char *text = NULL;
  gint64 id;
  GPtrArray *calls = dictate_call_watch_calls (watch);

  message_check_id = 0;
  if (!(id = dictate_tools_newest_incoming (last_message, &from, &text)))
    return G_SOURCE_REMOVE;
  last_message = id;
  if (!dictate_vision_help ())
    return G_SOURCE_REMOVE;
  /* "Vibe can use: Messages" off, or quiet hours (no exception for texts): not said (arch-a11y-b5 P1-i). During a
   * call it is held by the window, and said once the call is over (a11y-r6 P1-2) */
  if (!g_settings_get_boolean (settings, "access-messages") || dictate_calls_quiet_now (settings))
    {
      g_message ("messages: a new text, not said (no access, or quiet hours)");
      return G_SOURCE_REMOVE;
    }
  if (calls && calls->len)
    g_message ("messages: a new text during a call: held for after it");
  g_message ("messages: a new text: said");
  {
    NewText *t = g_new0 (NewText, 1);
    g_autoptr (GTask) task = g_task_new (NULL, NULL, on_text_named, app);

    t->id = id;
    t->from = g_steal_pointer (&from);
    t->text = g_steal_pointer (&text);
    t->contacts = g_settings_get_boolean (settings, "access-contacts");
    g_task_set_task_data (task, t, new_text_free);
    g_task_run_in_thread (task, text_name_thread);
  }
  return G_SOURCE_REMOVE;
}

/* the Messages service's Changed (a text came, was sent, or read): looked at once it has settled */
static void
on_messages_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                     const char *signal, GVariant *parameters, gpointer app)
{
  if (!message_check_id)
    message_check_id = g_timeout_add (700, message_check, app);
}

static void
on_ringing (DictateCallWatch *w, guint id, GtkApplication *app)
{
  GtkWidget *window = agent_window (app);
  gboolean open = window && gtk_widget_get_visible (window);

  if (!dictate_calls_may_announce (settings, open))
    {
      g_message ("calls: call %u rings, not said (Announce calls off, quiet hours, or calls not to be read)", id);
      return;
    }
  g_message ("calls: call %u rings: said aloud", id);
  /* not open: a window that is never shown, to say it and to listen */
  if (!window)
    window = vibe_window_new (app);
  {
    GPtrArray *calls = dictate_call_watch_calls (w);
    gint64 created = 0;

    for (guint i = 0; calls && i < calls->len; i++)
      if (((DictateCall *) calls->pdata[i])->id == id)
        created = ((DictateCall *) calls->pdata[i])->created;
    vibe_window_announce_call (window, id, created);
  }
}

static void
on_stopped (DictateCallWatch *w, guint id, GtkApplication *app)
{
  GtkWidget *window = agent_window (app);
  GPtrArray *calls = dictate_call_watch_calls (w);
  gboolean gone = TRUE;

  for (guint i = 0; calls && i < calls->len; i++)
    gone &= ((DictateCall *) calls->pdata[i])->id != id;
  if (window)
    vibe_window_call_stopped (window, id, gone);
}

static void
on_calls_changed (DictateCallWatch *w, GtkApplication *app)
{
  GtkWidget *window = agent_window (app);

  if (window)
    vibe_window_calls_changed (window, dictate_call_watch_calls (w));
}

/* ---- normal-r1 P2-1: an alarm or a timer ringing. The Clock's klaxon would go into Vibe's mic as a turn and under
 * its voice, so the window stops listening and talking, and a card's countdown waits, while either rings */

static gboolean alarm_rings, timer_rings;

static void
tell_ringing (GApplication *app)
{
  GtkWidget *window = agent_window (GTK_APPLICATION (app));

  if (window)
    vibe_window_alarm (window, alarm_rings || timer_rings);
}

static void
on_alarms_changed (GDBusConnection *bus, const char *sender, const char *path, const char *interface,
                   const char *signal, GVariant *parameters, gpointer data)
{
  g_autoptr (GVariant) changed = NULL;
  g_autoptr (GVariant) ringing = NULL;
  const char *iface = NULL;

  g_variant_get (parameters, "(&s@a{sv}@as)", &iface, &changed, NULL);
  if (g_strcmp0 (iface, "vibeos.Clock.Alarms") != 0)
    return;
  ringing = g_variant_lookup_value (changed, "Ringing", G_VARIANT_TYPE_VARDICT);
  if (!ringing)
    return;
  /* an empty dictionary: nothing rings */
  alarm_rings = g_variant_n_children (ringing) > 0;
  tell_ringing (G_APPLICATION (data));
}

static void
on_timers_got (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GApplication) app = data;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
  g_autoptr (GVariantIter) timers = NULL;
  GVariant *timer;
  gboolean rings = FALSE;

  if (!reply)
    return;
  g_variant_get (reply, "(aa{sv})", &timers);
  while ((timer = g_variant_iter_next_value (timers)))
    {
      guint32 state = 0;

      /* TimerState 3: expired, ringing (timer-service.c) */
      if (g_variant_lookup (timer, "state", "u", &state) && state == 3)
        rings = TRUE;
      g_variant_unref (timer);
    }
  if (rings != timer_rings)
    {
      timer_rings = rings;
      tell_ringing (app);
    }
}

/* the timers are served beside the alarms, under the Clock service's one name (clock-service.c) */
static void
on_timers_changed (GDBusConnection *bus, const char *sender, const char *path, const char *interface,
                   const char *signal, GVariant *parameters, gpointer data)
{
  g_dbus_connection_call (bus, "vibeos.Clock.Alarms", "/vibeos/Clock/Timers", "vibeos.Clock.Timers", "GetTimers",
                          NULL, G_VARIANT_TYPE ("(aa{sv})"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, on_timers_got,
                          g_object_ref (data));
}

/* ---- a new language (vibeos-restart.h): Agent kept running with no window (Announce calls) was started in the
 * language of its day and stayed in it, its window opened later in that language too (Vibe in German on a phone
 * switched to Russian, 2026-11-25). It starts over in the new one once it has no window: none shown, and none made
 * for a call it announces or for the power key held, which go when all is quiet. */

static gboolean
agent_busy (gpointer app)
{
  return agent_window (app) != NULL;
}

/* as the session starts it for Announce calls: with no window */
static char **
agent_restart_arguments (gboolean going, gpointer app)
{
  return going ? g_strdupv ((char *[]) { "--background", NULL }) : NULL;
}

static void
on_window_removed (GtkApplication *app, GtkWindow *window, gpointer data)
{
  vibeos_restart_check ();
}

/* Announce calls on (or Vision help, which turns it on: dictate-vision.h): Agent stays when its window closes; off, it
 * goes with it */
static void
on_announce_changed (GSettings *s, const char *key, GApplication *app)
{
  gboolean on = dictate_setting_on (settings, "announce-calls");

  if (on && !held)
    g_application_hold (app);
  else if (!on && held)
    g_application_release (app);
  held = on;
}

/* ---- a language's download (dictate-download-dialog.h): what it needs of the conversation */

static gboolean
download_has_voice (DictateTalk *talk, const char *language)
{
  return dictate_talk_has_voice (talk, language);
}

static const char *
language_name (const char *language)
{
  const DictateLanguage *known = dictate_language_lookup (language);

  return known ? known->name : language;
}

/* G5: Vibe says how far the download is, at each quarter, in the language it speaks until then; not while it says
 * something else, nor in the quiet hours, nor with the replies only written */
static void
download_progress (DictateTalk *talk, const char *language, guint quarters)
{
  static const char *const SAID[] = {
    /* TRANSLATORS: said aloud while a language downloads; %s is its name for itself (Deutsch) */
    N_("Downloading %s: a quarter done."),
    /* TRANSLATORS: said aloud while a language downloads; %s is its name for itself (Deutsch) */
    N_("Downloading %s: half done."),
    /* TRANSLATORS: said aloud while a language downloads; %s is its name for itself (Deutsch) */
    N_("Downloading %s: three quarters done."),
  };
  g_autoptr (GSettings) settings = NULL;
  g_autofree char *speaking = NULL, *line = NULL;

  if (quarters < 1 || quarters > G_N_ELEMENTS (SAID))
    return;
  settings = g_settings_new ("vibeos.Dictate");
  if (!dictate_talk_get_speak (talk) || dictate_talk_get_state (talk) != DICTATE_TALK_IDLE
      || dictate_calls_quiet_now (settings))
    return;
  speaking = g_settings_get_string (settings, "language");
  if (!*speaking)
    {
      g_free (speaking);
      speaking = dictate_language_default ();
    }
  line = g_strdup_printf (dictate_l10n (speaking, SAID[quarters - 1]), language_name (language));
  dictate_talk_announce (talk, speaking, line);
}

static const DictateDownloadTalk download_talk = { download_has_voice, download_progress };

static void
on_startup (GApplication *app, gpointer data)
{
  GtkCssProvider *css;

  /* a main loop that stands still is said in the journal, with what the main thread waits for (vibe-watchdog.h):
   * watched while a window is there, not while Vibe only waits for calls to announce */
  vibe_watchdog_start (0);
  /* the text follows Font size and Bold text; the stylesheet in sp and dp, over libvibeos's */
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  /* told to the Agent's gateway when the phone enrolls */
  dictate_device_set_release (vibeos_release ());
  /* Vision help's settings and logind's session made here, on the main thread, whose context their signals then come
   * to (another thread may be the first to ask: arch-a11y-b2) */
  dictate_vision_available ();
  dictate_lock_hint ();
  /* Dictate's stylesheet for what the apps share (the language and download dialogs, the notice), then Vibe's own
   * over it */
  for (guint i = 0; i < 2; i++)
    {
      css = vibeos_css_load_resource (i ? "/vibeos/Agent/vibe.css" : "/vibeos/Agent/dictate.css",
                                      GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1 + i);
#if GTK_CHECK_VERSION (4, 20, 0)
      /* its @media (prefers-contrast: more) rules follow High contrast, which libvibeos sets on GTK's settings: a
       * provider of the app's own is not told by GTK */
      if (css)
        g_object_bind_property (gtk_settings_get_default (), "gtk-interface-contrast", css, "prefers-contrast",
                                G_BINDING_SYNC_CREATE);
#endif
    }
  /* GStreamer's start-up, the sound server and the network, none waited for: the windows say what is missing */
  dictate_env_start ();
  dictate_download_set_talk (&download_talk);
  settings = g_settings_new ("vibeos.Dictate");
  g_signal_connect (settings, "changed::announce-calls", G_CALLBACK (on_announce_changed), app);
  dictate_vision_watch (G_CALLBACK (on_announce_changed), app);
  on_announce_changed (settings, "announce-calls", app);
  watch = dictate_call_watch_new ();
  g_signal_connect (watch, "ringing", G_CALLBACK (on_ringing), app);
  g_signal_connect (watch, "stopped", G_CALLBACK (on_stopped), app);
  g_signal_connect (watch, "changed", G_CALLBACK (on_calls_changed), app);
  /* texts: where counting starts, then each Changed */
  {
    g_autofree char *from = NULL;
    g_autofree char *text = NULL;
    GDBusConnection *bus = g_application_get_dbus_connection (app);

    last_message = dictate_tools_newest_incoming (0, &from, &text);
    if (bus)
      g_dbus_connection_signal_subscribe (bus, NULL, "vibeos.Messaging.Sms", "Changed", "/vibeos/Messaging/Sms",
                                          NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_messages_changed, app, NULL);
    /* the Clock's alarms and timers ringing (normal-r1 P2-1) */
    if (bus)
      {
        g_dbus_connection_signal_subscribe (bus, NULL, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                            "/vibeos/Clock/Alarms", NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                            on_alarms_changed, app, NULL);
        g_dbus_connection_signal_subscribe (bus, NULL, "vibeos.Clock.Timers", "Changed", "/vibeos/Clock/Timers",
                                            NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_timers_changed, app, NULL);
      }
  }
  /* a call that rings while it starts over is read from the call service as it comes back, and said then */
  g_signal_connect (app, "window-removed", G_CALLBACK (on_window_removed), NULL);
  vibeos_restart_follow_language (agent_busy, agent_restart_arguments, app);
}

static void
on_shutdown (GApplication *app, gpointer data)
{
  if (watch)
    g_signal_handlers_disconnect_by_data (watch, app);
  g_clear_object (&watch);
  if (settings)
    g_signal_handlers_disconnect_by_data (settings, app);
  g_clear_object (&settings);
}

static void
on_activate (GApplication *app, gpointer data)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

  /* started for Announce calls: no window yet */
  if (background)
    {
      background = FALSE;
      return;
    }
  if (!window)
    window = GTK_WINDOW (agent_window (GTK_APPLICATION (app)));
  if (!window)
    window = GTK_WINDOW (vibe_window_new (GTK_APPLICATION (app)));
  gtk_window_present (window);
  if (dictate_vision_help ())
    vibe_window_listen (GTK_WIDGET (window));
}

/* "hold" (bb): the power key held (pressed) and let go, the phone locked or not (the shell's extension/keylaunch.js).
 * Held, Agent listens, and let go, listens on until the speaker pauses: its window opened on an unlocked phone (the
 * shell opens it too), none on a locked one, where Agent answers aloud and only reads */
static void
on_hold (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  GtkApplication *app = data;
  GtkWidget *window = agent_window (app);
  gboolean pressed, locked;

  g_variant_get (parameter, "(bb)", &pressed, &locked);
  if (!window && !pressed)
    return;
  if (!window)
    window = vibe_window_new (app);
  if (pressed && !locked)
    gtk_window_present (GTK_WINDOW (window));
  vibe_window_hold (window, pressed, locked);
}

/* "hold-cancel": the hold given up while the key is still down (power and volume up for the power menu): Agent
 * stops listening and sends nothing; no window is made for it */
static void
on_hold_cancel (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  GtkWidget *window = agent_window (data);

  if (window)
    vibe_window_hold_cancel (window);
}

/* "quiet": the power key pressed once in Vision help (the shell's keylaunch.js, never starting Agent for it): Agent
 * stops speaking and listening, and what it was writing ends there (a11y-r3 item 4, "press it once to stop me") */
static void
on_quiet (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  GtkApplication *app = data;

  for (GList *w = gtk_application_get_windows (app); w; w = w->next)
    vibe_window_quiet (GTK_WIDGET (w->data));
}

/* "volume-key" (i): a volume key the shell passed on, Vibe having taken them (vibe_window_volume_key ()) */
static void
on_volume_key (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (data));

  if (window)
    vibe_window_volume_key (GTK_WIDGET (window), g_variant_get_int32 (parameter));
}

/* "dictate": a tap's listen and stop, for other programs over D-Bus (org.gtk.Actions on /vibeos/Agent) */
static void
on_dictate (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  GtkApplication *app = data;
  GtkWindow *window = gtk_application_get_active_window (app);

  if (!window)
    window = GTK_WINDOW (vibe_window_new (app));
  gtk_window_present (window);
  vibe_window_toggle (GTK_WIDGET (window));
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);

  /* Moonshine's ONNX Runtime on one thread: on both reference phones that recognises faster than on all eight
   * cores (0.22 against 0.32 s of work per second of speech on the S10e), and leaves the others idle. Set before
   * any thread starts. */
  g_setenv ("MOONSHINE_ORT_SINGLE_THREAD", "1", FALSE);
  /* no gst_init () here: with no plugin registry it forks the plugin scanner, and a driver that hangs under it
   * would keep the app from registering on the bus. It runs on a thread once the app is up (dictate_env_start) */

  /* --background: Vibe with no window, for Announce calls; --login: as the session starts it, the same while Announce
   * calls is on and nothing while it is off; --agent, which made vibeos-dictate Vibe before Vibe was an app of its
   * own, means nothing now. All taken out before GApplication parses */
  for (int i = 1; i < argc;)
    if (g_str_equal (argv[i], "--agent") || g_str_equal (argv[i], "--background") || g_str_equal (argv[i], "--login"))
      {
        if (g_str_equal (argv[i], "--background"))
          background = TRUE;
        else if (g_str_equal (argv[i], "--login"))
          login = TRUE;
        memmove (argv + i, argv + i + 1, (argc - i) * sizeof *argv);
        argc--;
      }
    else
      i++;
  /* at login, no window ever: an introduction still due waits for Vibe to be opened from the apps (first-run stays
   * true until it is shown there) */
  if (login)
    {
      g_autoptr (GSettings) s = g_settings_new ("vibeos.Dictate");

      if (!dictate_setting_on (s, "announce-calls"))
        {
          g_message ("login: nothing to do: Announce calls is off%s",
                     g_settings_get_boolean (s, "first-run") ? " (the introduction waits for Vibe to be opened)" : "");
          return 0;
        }
      g_message ("login: Announce calls (or Vision help) is on: Vibe stays, with no window");
      background = TRUE;
    }
  /* its icons and stylesheets are found under the app's resource path, /vibeos/Agent (+ /icons) */
  app = gtk_application_new (APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  {
    static const GActionEntry actions[] = {
      { .name = "dictate", .activate = on_dictate },
      { .name = "hold", .activate = on_hold, .parameter_type = "(bb)" },
      { .name = "hold-cancel", .activate = on_hold_cancel },
      { .name = "quiet", .activate = on_quiet },
      { .name = "volume-key", .activate = on_volume_key, .parameter_type = "i" },
    };

    g_action_map_add_action_entries (G_ACTION_MAP (app), actions, G_N_ELEMENTS (actions), app);
  }
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_signal_connect (app, "shutdown", G_CALLBACK (on_shutdown), NULL);
  /* --background (or --login, with Announce calls on) while Vibe runs already (a restart in a new language, or
   * opened as the session starts): nothing to do, and no window brought up */
  if (background)
    {
      g_autoptr (GError) error = NULL;

      if (!g_application_register (G_APPLICATION (app), NULL, &error))
        {
          g_warning ("%s", error->message);
          return 1;
        }
      if (g_application_get_is_remote (G_APPLICATION (app)))
        return 0;
    }
  return g_application_run (G_APPLICATION (app), argc, argv);
}
