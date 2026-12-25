/* vg-sessions: Devices (vg-sessions.h), SessionsActivity's rows on Telegram's sectioned list (vg-tg-cells.h). */
#include "vg-sessions.h"

#include "vg-app.h"
#include "vg-format.h"
#include "vg-json.h"
#include "vg-td.h"
#include "vg-tg-action-bar.h"
#include "vg-tg-cells.h"
#include "vg-tg-theme.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <string.h>
#include <vibeos.h>

typedef struct {
  gint64   id;
  gboolean current;
  char    *device, *app, *place, *platform, *system;
  gint64   active;
} Session;

typedef struct {
  GtkWidget *page, *column;
  GPtrArray *sessions;        /* Session; NULL before they come */
  int        ttl_days;
  char      *pending;         /* a test's step, run once they come */
} Sessions;

static const int ttl_days[] = { 7, 30, 90, 180, 365 };
static const char *const ttl_names[] = { N_("1 week"), N_("1 month"), N_("3 months"), N_("6 months"), N_("1 year") };

static Sessions *
sessions_of (GtkWidget *page)
{
  return page ? g_object_get_data (G_OBJECT (page), "vg-sessions") : NULL;
}

static void
session_free (gpointer data)
{
  Session *s = data;

  g_free (s->device);
  g_free (s->app);
  g_free (s->place);
  g_free (s->platform);
  g_free (s->system);
  g_free (s);
}

static void load (Sessions *s);
static void run_pending (Sessions *s);

/* SessionCell.createDrawable: the device's icon and its circle's colours, by its model, platform and app */
static void
device_icon (Session *session, const char **icon, VgTgKey *top, VgTgKey *bottom)
{
  g_autofree char *platform = g_utf8_strdown (*session->platform ? session->platform : session->system, -1);
  g_autofree char *model = g_utf8_strdown (session->device, -1);
  g_autofree char *app = g_utf8_strdown (session->app, -1);
  static const struct {
    const char *model;
    const char *icon;
  } browsers[] = {
    { "safari", "device_web_safari" }, { "edge", "device_web_edge" }, { "chrome", "device_web_chrome" },
    { "opera", "device_web_opera" }, { "firefox", "device_web_firefox" }, { "vivaldi", "device_web_other" },
  };

  for (guint i = 0; i < G_N_ELEMENTS (browsers); i++)
    if (strstr (model, browsers[i].model))
      {
        *icon = browsers[i].icon;
        *top = VG_TG_AVATAR_BACKGROUND_PINK;
        *bottom = VG_TG_AVATAR_BACKGROUND2_PINK;
        return;
      }
  if (strstr (platform, "ios"))
    {
      *icon = strstr (model, "ipad") ? "device_tablet_ios" : "device_phone_ios";
      *top = VG_TG_AVATAR_BACKGROUND_BLUE;
      *bottom = VG_TG_AVATAR_BACKGROUND2_BLUE;
    }
  else if (strstr (platform, "windows") || strstr (platform, "macos"))
    {
      *icon = strstr (platform, "windows") ? "device_desktop_win" : "device_desktop_osx";
      *top = VG_TG_AVATAR_BACKGROUND_CYAN;
      *bottom = VG_TG_AVATAR_BACKGROUND2_CYAN;
    }
  else if (strstr (platform, "android"))
    {
      *icon = strstr (model, "tab") ? "device_tablet_android" : "device_phone_android";
      *top = VG_TG_AVATAR_BACKGROUND_GREEN;
      *bottom = VG_TG_AVATAR_BACKGROUND2_GREEN;
    }
  else if (strstr (app, "desktop"))
    {
      *icon = "device_desktop_other";
      *top = VG_TG_AVATAR_BACKGROUND_CYAN;
      *bottom = VG_TG_AVATAR_BACKGROUND2_CYAN;
    }
  else
    {
      *icon = "device_web_other";
      *top = VG_TG_AVATAR_BACKGROUND_PINK;
      *bottom = VG_TG_AVATAR_BACKGROUND2_PINK;
    }
}

/* ---- terminating ---- */

static void
on_terminated (VgEvent *answer, gpointer owner)
{
  Sessions *s = sessions_of (owner);

  if (!s)
    return;
  if (g_strcmp0 (answer->type, "error") == 0)
    vg_ui_toast (s->page, answer->text ? answer->text : _("Unknown error"));
  load (s);
}

static void
on_all_terminated (VgEvent *answer, gpointer owner)
{
  Sessions *s = sessions_of (owner);

  if (!s)
    return;
  if (g_strcmp0 (answer->type, "error") == 0)
    vg_ui_toast (s->page, answer->text ? answer->text : _("Unknown error"));
  else
    vg_ui_toast (s->page, _("All other sessions terminated."));
  load (s);
}

static void
terminate_all_confirmed (gpointer data)
{
  Sessions *s = data;

  vg_td_send (vg_app ()->td, vg_req ("terminateAllOtherSessions"), on_all_terminated, s->page);
}

static void
on_terminate_all (GtkWidget *cell, Sessions *s)
{
  vg_ui_confirm (s->page, _("Terminate sessions"), _("Are you sure you want to terminate all other sessions?"),
                 _("Terminate"), terminate_all_confirmed, s);
}

typedef struct {
  Sessions *s;
  gint64    id;
} Terminate;

static void
terminate_confirmed (gpointer data)
{
  Terminate *t = data;
  JsonObject *req = vg_req ("terminateSession");

  json_object_set_int_member (req, "session_id", t->id);
  vg_td_send (vg_app ()->td, req, on_terminated, t->s->page);
}

static void
on_session (GtkWidget *cell, Sessions *s)
{
  Terminate *t = g_object_get_data (G_OBJECT (cell), "vg-terminate");

  vg_ui_confirm (s->page, _("Terminate session"), _("Are you sure you want to terminate this session?"),
                 _("Terminate"), terminate_confirmed, t);
}

/* ---- the time an unused session lives ---- */

static guint
ttl_index (Sessions *s)
{
  for (guint i = 0; i < G_N_ELEMENTS (ttl_days); i++)
    if (s->ttl_days <= ttl_days[i])
      return i;
  return G_N_ELEMENTS (ttl_days) - 1;
}

static void
on_ttl_set (VgEvent *answer, gpointer owner)
{
  Sessions *s = sessions_of (owner);

  if (s)
    load (s);
}

static void
on_ttl_picked (guint index, gpointer data)
{
  Sessions *s = data;
  JsonObject *req = vg_req ("setInactiveSessionTtl");

  json_object_set_int_member (req, "inactive_session_ttl_days", ttl_days[index]);
  vg_td_send (vg_app ()->td, req, on_ttl_set, s->page);
}

static void
open_ttl (Sessions *s)
{
  const char *labels[G_N_ELEMENTS (ttl_days) + 1] = { NULL };

  for (guint i = 0; i < G_N_ELEMENTS (ttl_days); i++)
    labels[i] = _(ttl_names[i]);
  vg_tg_choice_new (s->page, _("Sessions self-destruct"), labels, ttl_index (s), on_ttl_picked, s);
}

static void
on_ttl (GtkWidget *cell, Sessions *s)
{
  open_ttl (s);
}

/* ---- the list ---- */

static GtkWidget *
session_cell (GtkWidget *section, Session *session)
{
  GtkWidget *cell = vg_tg_session_cell_new (section);
  g_autofree char *time = session->current ? NULL : vg_format_list_time (session->active);
  const char *icon;
  VgTgKey top, bottom;

  device_icon (session, &icon, &top, &bottom);
  vg_tg_cell_set_circle (cell, icon, top, bottom);
  vg_tg_cell_set_title (cell, *session->device ? session->device : session->platform);
  vg_tg_cell_set_subtitle (cell, session->app);
  /* SessionCell's: "country · time", the time "online" for this one; nothing at the end */
  if (*session->place)
    {
      g_autofree char *detail = g_strdup_printf ("%s · %s", session->place, session->current ? _("online") : time);

      vg_tg_cell_set_detail (cell, detail);
    }
  else
    vg_tg_cell_set_detail (cell, session->current ? _("online") : time);
  return cell;
}

static void
fill (Sessions *s)
{
  GtkWidget *column = s->column, *section, *cell, *child;
  Session *current = NULL;
  guint others = 0;

  while ((child = gtk_widget_get_first_child (column)))
    gtk_box_remove (GTK_BOX (column), child);
  for (guint i = 0; i < s->sessions->len; i++)
    if (((Session *) s->sessions->pdata[i])->current)
      current = s->sessions->pdata[i];
    else
      others++;
  if (current)
    {
      section = vg_tg_section_new (column);
      vg_tg_header_new (section, _("Current session"));
      cell = session_cell (section, current);
      gtk_widget_set_can_target (cell, FALSE);
      if (others)
        {
          cell = vg_tg_cell_new (section, "msg_block2", _("Terminate All Other Sessions"));
          vg_tg_cell_set_color (cell, VG_TG_TEXT_RED_REGULAR);
          g_signal_connect (cell, "clicked", G_CALLBACK (on_terminate_all), s);
          vg_tg_shadow_new (column, _("Logs out all devices except for this one."));
        }
      else
        vg_tg_shadow_new (column, NULL);
    }
  if (others)
    {
      section = vg_tg_section_new (column);
      vg_tg_header_new (section, _("Active sessions"));
      for (guint i = 0; i < s->sessions->len; i++)
        {
          Session *session = s->sessions->pdata[i];
          Terminate *t;

          if (session->current)
            continue;
          cell = session_cell (section, session);
          t = g_new0 (Terminate, 1);
          t->s = s;
          t->id = session->id;
          g_object_set_data_full (G_OBJECT (cell), "vg-terminate", t, g_free);
          g_signal_connect (cell, "clicked", G_CALLBACK (on_session), s);
        }
      vg_tg_shadow_new (column, _("Tap on a session to terminate it."));
    }
  if (s->ttl_days > 0)
    {
      section = vg_tg_section_new (column);
      vg_tg_header_new (section, _("Automatically terminate old sessions"));
      cell = vg_tg_cell_new (section, NULL, _("If inactive for"));
      vg_tg_cell_set_value (cell, _(ttl_names[ttl_index (s)]));
      g_signal_connect (cell, "clicked", G_CALLBACK (on_ttl), s);
      vg_tg_shadow_new (column, NULL);
    }
}

static char *
dup_string (JsonObject *o, const char *member)
{
  const char *v = vg_json_string (o, member);

  return g_strdup (v ? v : "");
}

static void
on_sessions (VgEvent *answer, gpointer owner)
{
  Sessions *s = sessions_of (owner);
  JsonObject *o = answer->json && JSON_NODE_HOLDS_OBJECT (answer->json) ? json_node_get_object (answer->json) : NULL;
  JsonArray *list = vg_json_array (o, "sessions");

  if (!s || g_strcmp0 (answer->type, "sessions") != 0)
    return;
  g_clear_pointer (&s->sessions, g_ptr_array_unref);
  s->sessions = g_ptr_array_new_with_free_func (session_free);
  s->ttl_days = (int) vg_json_int (o, "inactive_session_ttl_days");
  for (guint i = 0; list && i < json_array_get_length (list); i++)
    {
      JsonObject *item = json_array_get_object_element (list, i);
      Session *session = g_new0 (Session, 1);

      session->id = vg_json_int (item, "id");
      session->current = vg_json_bool (item, "is_current");
      session->device = dup_string (item, "device_model");
      session->platform = dup_string (item, "platform");
      session->system = dup_string (item, "system_version");
      session->place = dup_string (item, "location");
      session->active = vg_json_int (item, "last_active_date");
      {
        const char *name = vg_json_string (item, "application_name");
        const char *version = vg_json_string (item, "application_version");

        session->app = g_strdup_printf ("%s%s%s", name ? name : "", version && *version ? " " : "",
                                        version ? version : "");
      }
      if (session->current)
        g_ptr_array_insert (s->sessions, 0, session);
      else
        g_ptr_array_add (s->sessions, session);
    }
  fill (s);
  run_pending (s);
}

static void
load (Sessions *s)
{
  vg_td_send (vg_app ()->td, vg_req ("getActiveSessions"), on_sessions, s->page);
}

static void
sessions_free (gpointer data)
{
  Sessions *s = data;

  g_clear_pointer (&s->sessions, g_ptr_array_unref);
  g_free (s->pending);
  g_free (s);
}

GtkWidget *
vg_sessions_page_new (void)
{
  Sessions *s = g_new0 (Sessions, 1);
  GtkWidget *bar;

  s->page = vg_ui_page_new (_("Devices"), TRUE, vg_tg_list_new (&s->column), &bar);
  vg_tg_action_bar_set_simple (VG_TG_ACTION_BAR (bar), TRUE);
  gtk_widget_add_css_class (s->page, "tg-settings-page");
  g_object_set_data_full (G_OBJECT (s->page), "vg-sessions", s, sessions_free);
  load (s);
  return s->page;
}

int
vg_sessions_page_count (GtkWidget *page)
{
  Sessions *s = sessions_of (page);

  return s && s->sessions ? (int) s->sessions->len : -1;
}

/* the Nth other session's cell */
static GtkWidget *
other_cell (Sessions *s, int n)
{
  for (GtkWidget *section = gtk_widget_get_first_child (s->column); section;
       section = gtk_widget_get_next_sibling (section))
    for (GtkWidget *cell = gtk_widget_get_first_child (section); cell; cell = gtk_widget_get_next_sibling (cell))
      if (g_object_get_data (G_OBJECT (cell), "vg-terminate") && n-- == 0)
        return cell;
  return NULL;
}

static void
run_pending (Sessions *s)
{
  g_autofree char *what = g_steal_pointer (&s->pending);

  if (!what)
    return;
  if (g_str_equal (what, "terminate-all") && s->sessions->len > 1)
    on_terminate_all (NULL, s);
  else if (g_str_has_prefix (what, "terminate:"))
    {
      GtkWidget *cell = other_cell (s, atoi (what + 10));

      if (cell)
        on_session (cell, s);
    }
  else if (g_str_equal (what, "ttl"))
    open_ttl (s);
}

gboolean
vg_sessions_page_open (GtkWidget *page, const char *what)
{
  GtkWidget *sessions;

  if (!g_str_equal (what, "devices") && !g_str_has_prefix (what, "devices-"))
    return FALSE;
  sessions = vg_sessions_page_new ();
  vg_ui_push (page, sessions);
  if (g_str_has_prefix (what, "devices-"))
    sessions_of (sessions)->pending = g_strdup (what + 8);
  return TRUE;
}
