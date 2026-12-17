/* dictate-dev-page: see dictate-dev-page.h. */
#include "dictate-dev-page.h"
#include "dictate-access.h"
#include "dictate-settings-rows.h"

#include <glib/gi18n.h>

typedef struct {
  GtkWidget *window;
  VibeosPageStack *pages;
  GSettings *settings;
  DictateAgentShowCard show_card;
  void (*open_projects) (gpointer data);
  gpointer data;
  /* the switch's row and switch, and while it is on the coding agent's and the projects' */
  GtkWidget *dev, *dev_switch, *agent, *projects;
  /* devd's texts for the switch: what turning it on means and what turning it off does (vibeos.Devd1.Sessions
   * GetDevMode) */
  char *disclosure, *switch_off;
  gboolean syncing;
  gboolean fetching, fetched;   /* devd's texts: asked for, answered (or not) */
  gboolean pending;             /* turned on meanwhile: asked once they come */
  GCancellable *cancellable;
} Page;

/* the coding agent's name from its id (devd's profile ids: claude-code, codex): "Claude Code", "Codex" */
static char *
agent_title (const char *id)
{
  GString *title = g_string_new (NULL);
  gboolean start = TRUE;

  for (const char *c = id; *c; c = g_utf8_next_char (c))
    {
      gunichar u = g_utf8_get_char (c);

      if (u == '-' || u == '_')
        {
          g_string_append_c (title, ' ');
          start = TRUE;
          continue;
        }
      g_string_append_unichar (title, start ? g_unichar_totitle (u) : u);
      start = FALSE;
    }
  return g_string_free (title, FALSE);
}

char *
dictate_dev_summary (GSettings *settings)
{
  g_autofree char *agent = NULL;

  if (!dictate_dev_tools_installed ())
    return g_strdup (_("Needs the Vibe developer tools"));
  /* (a switch left on when the developer tools were removed gates nothing: dictate_dev_mode_on ()) */
  if (!g_settings_get_boolean (settings, DICTATE_DEV_MODE))
    return g_strdup (C_("Vibe Dev mode", "Off"));
  agent = g_settings_get_string (settings, "dev-agent");
  if (agent && *agent)
    {
      g_autofree char *title = agent_title (agent);

      /* TRANSLATORS: under "Making apps" in Vibe's settings; %s is a coding agent: Codex, Claude Code */
      return g_strdup_printf (_("On · %s"), title);
    }
  return g_strdup (C_("Vibe Dev mode", "On"));
}

/* the switch as the key is, and what turning it off does while it is on, as devd says it (A13e) */
static void
show (Page *p)
{
  gboolean installed = dictate_dev_tools_installed ();
  gboolean on = installed && g_settings_get_boolean (p->settings, DICTATE_DEV_MODE);
  const char *summary;
  g_autofree char *both = NULL;

  p->syncing = TRUE;
  g_object_set (p->dev_switch, "active", on, NULL);
  p->syncing = FALSE;
  gtk_widget_set_visible (p->agent, on);
  gtk_widget_set_visible (p->projects, on && p->open_projects);
  if (!installed)
    summary = _("Needs the Vibe developer tools, from Software");
  else
    {
      /* devd's long text on what it means goes in the dialog that turns it on, not here */
      summary = _("Vibe makes apps for VibeOS with a coding agent");
      if (on && p->switch_off)
        summary = both = g_strdup_printf ("%s\n%s", summary, p->switch_off);
    }
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (p->dev), summary);
}

static char *
dev_text (GVariant *info, const char *key)
{
  const char *text = NULL;

  return g_variant_lookup (info, key, "&s", &text) && *text ? g_strdup (text) : NULL;
}

static void
on_dev_response (VibeosDialog *dialog, int response, GSettings *settings)
{
  if (response == VIBEOS_RESPONSE_OK)
    g_settings_set_boolean (settings, DICTATE_DEV_MODE, TRUE);
}

/* what turning it on means, in devd's words, and the user's yes to it */
static void
ask (Page *p)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Turn on Vibe Dev mode?"));

  vibeos_dialog_set_message (dialog, p->disclosure);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Turn on"), VIBEOS_RESPONSE_OK);
  /* (the answer may come after the page has gone) */
  g_object_set_data_full (G_OBJECT (dialog), "dictate-dev-settings", g_object_ref (p->settings), g_object_unref);
  g_signal_connect (dialog, "response", G_CALLBACK (on_dev_response), p->settings);
  vibeos_dialog_present (dialog, p->window);
}

static void
on_texts (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  g_autoptr (GVariant) info = NULL;
  Page *p = data;

  /* the page has gone */
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  p->fetching = FALSE;
  p->fetched = TRUE;
  if (!reply)
    {
      /* devd is from before the switch's texts, or not there: a switch turned on meanwhile goes on as without them
       * (on_switch) */
      g_message ("settings: Vibe Dev mode's texts: %s", error->message);
      if (p->pending)
        g_settings_set_boolean (p->settings, DICTATE_DEV_MODE, TRUE);
      p->pending = FALSE;
      return;
    }
  info = g_variant_get_child_value (reply, 0);
  g_free (p->disclosure), p->disclosure = dev_text (info, "disclosure");
  g_free (p->switch_off), p->switch_off = dev_text (info, "switch-off");
  show (p);
  if (p->pending)
    {
      p->pending = FALSE;
      if (p->disclosure)
        ask (p);
      else
        g_settings_set_boolean (p->settings, DICTATE_DEV_MODE, TRUE);
    }
}

/* devd's texts for the switch, once */
static void
fetch (Page *p)
{
  g_autoptr (GDBusConnection) bus = NULL;

  if (p->fetching || p->fetched || !(bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL)))
    return;
  p->fetching = TRUE;
  g_dbus_connection_call (bus, "vibeos.Devd", "/vibeos/Devd", "vibeos.Devd1.Sessions", "GetDevMode", NULL,
                          G_VARIANT_TYPE ("(a{sv})"), G_DBUS_CALL_FLAGS_NONE, 8000, p->cancellable, on_texts, p);
}

/* the Vibe developer tools in Software: their page there, by their AppStream id, which is their id in the store
 * (devtools/vibeos-sdk/data/top.vibeos.Sdk.metainfo.xml), and Software's search for them while the store has no
 * listing of that id */
static const char DEV_TOOLS_ID[] = "top.vibeos.Sdk";
static const char DEV_TOOLS_SEARCH[] = "developer tools";

/* a Software from before its "show-app" action: it opens as it is */
static void
on_software_shown (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);

  if (reply)
    return;
  g_message ("settings: Software did not open on the developer tools: %s", error->message);
  g_dbus_connection_call (G_DBUS_CONNECTION (source), "vibeos.Software", "/vibeos/Software",
                          "org.freedesktop.Application", "Activate", g_variant_new_parsed ("(@a{sv} {},)"), NULL,
                          G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
on_tools_response (VibeosDialog *dialog, int response, gpointer data)
{
  g_autoptr (GDBusConnection) bus = NULL;

  if (response != VIBEOS_RESPONSE_OK || !(bus = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, NULL)))
    return;
  /* Software, on them: installing them is the user's tap there, never Vibe's */
  g_dbus_connection_call (bus, "vibeos.Software", "/vibeos/Software", "org.freedesktop.Application", "ActivateAction",
                          g_variant_new_parsed ("(%s, [<(%s, %s)>], @a{sv} {})", "show-app", DEV_TOOLS_ID,
                                                DEV_TOOLS_SEARCH),
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, on_software_shown, NULL);
}

/* the switch turned on where the developer tools are not installed: it stays off, and Vibe says what it needs and
 * where to get it */
static void
tools_dialog (Page *p)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Get the Vibe developer tools?"));

  vibeos_dialog_set_message (dialog, _("Vibe Dev mode needs the Vibe developer tools, which are not on this phone. "
                                       "Software has them, and nothing is installed until you install them there."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Open Software"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_tools_response), NULL);
  vibeos_dialog_present (dialog, p->window);
}

/* the switch: off at once; on only once what it means has been shown and the user has said yes to it */
static void
on_switch (GObject *toggle, GParamSpec *pspec, Page *p)
{
  gboolean active = FALSE;

  if (p->syncing)
    return;
  g_object_get (toggle, "active", &active, NULL);
  if (active && !dictate_dev_tools_installed ())
    {
      show (p);
      tools_dialog (p);
      return;
    }
  if (active && !p->disclosure && !p->fetched)
    {
      /* installed since the page was made (from Software), or its texts still on their way: asked once they come */
      show (p);
      p->pending = TRUE;
      fetch (p);
      return;
    }
  if (!active || !p->disclosure)
    {
      /* (without devd's text there is nothing it could run: its sessions are devd's) */
      g_settings_set_boolean (p->settings, DICTATE_DEV_MODE, active);
      return;
    }
  /* back off until the user has said yes */
  show (p);
  ask (p);
}

static void
on_agent (VibeosListRow *row, Page *p)
{
  vibeos_page_stack_push (p->pages, dictate_agent_page_new (p->window, p->pages, p->settings, p->show_card, p->data));
}

static void
on_projects (VibeosListRow *row, Page *p)
{
  p->open_projects (p->data);
}

static void
on_setting (GSettings *settings, const char *key, Page *p)
{
  if (g_str_equal (key, DICTATE_DEV_MODE))
    show (p);
}

static void
page_free (gpointer data)
{
  Page *p = data;

  g_signal_handlers_disconnect_by_data (p->settings, p);
  g_cancellable_cancel (p->cancellable);
  g_clear_object (&p->cancellable);
  g_free (p->disclosure);
  g_free (p->switch_off);
  g_object_unref (p->settings);
  g_free (p);
}

GtkWidget *
dictate_dev_page_new (GtkWidget *window, VibeosPageStack *pages, GSettings *settings, DictateAgentShowCard show_card,
                      void (*open_projects) (gpointer data), gpointer data)
{
  Page *p = g_new0 (Page, 1);
  GtkWidget *cards, *page = dictate_settings_subpage_new (pages, _("Making apps"), NULL, &cards);

  p->window = window;
  p->pages = pages;
  p->settings = g_object_ref (settings);
  p->show_card = show_card;
  p->open_projects = open_projects;
  p->data = data;
  p->cancellable = g_cancellable_new ();
  /* off until the user turns it on; where the developer tools are not installed, turning it on offers them
   * (docs/developer/architecture.md, A13, §5 rule 1) */
  p->dev = dictate_settings_toggle_row (cards, _("Vibe Dev mode"), NULL, &p->dev_switch);
  p->agent = dictate_settings_link_row (cards, _("Coding agent"), _("Who writes your apps: install it, sign in, pick one"),
                                        G_CALLBACK (on_agent), p);
  p->projects = dictate_settings_link_row (cards, _("Projects"), _("The apps you are making"), G_CALLBACK (on_projects),
                                           p);
  show (p);
  g_signal_connect (p->dev_switch, "notify::active", G_CALLBACK (on_switch), p);
  g_signal_connect (settings, "changed", G_CALLBACK (on_setting), p);
  if (dictate_dev_tools_installed ())
    fetch (p);
  g_object_set_data_full (G_OBJECT (page), "dictate-dev", p, page_free);
  return page;
}
