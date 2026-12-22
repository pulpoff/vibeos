/* vg-format: VibeGram's words for times, previews and service messages (vg-format.h). */
#include "vg-format.h"

#include <glib/gi18n.h>
#include <vibeos.h>

static GDateTime *
local (gint64 unix_time)
{
  return g_date_time_new_from_unix_local (unix_time);
}

static int
days_ago (GDateTime *then)
{
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  GDate a, b;

  g_date_clear (&a, 1);
  g_date_clear (&b, 1);
  g_date_set_dmy (&a, g_date_time_get_day_of_month (then), g_date_time_get_month (then), g_date_time_get_year (then));
  g_date_set_dmy (&b, g_date_time_get_day_of_month (now), g_date_time_get_month (now), g_date_time_get_year (now));
  return g_date_get_julian (&b) - g_date_get_julian (&a);
}

char *
vg_format_clock (gint64 unix_time)
{
  g_autoptr (GDateTime) t = local (unix_time);

  return vibeos_format_time (t);
}

char *
vg_format_list_time (gint64 unix_time)
{
  g_autoptr (GDateTime) t = NULL;
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int ago;

  if (unix_time <= 0)
    return g_strdup ("");
  t = local (unix_time);
  ago = days_ago (t);
  if (ago <= 0)
    return vibeos_format_time (t);
  if (ago < 7)
    return vibeos_format_date (t, "EEE");
  if (g_date_time_get_year (t) == g_date_time_get_year (now))
    return vibeos_format_date (t, "MMMd");
  return vibeos_format_date (t, "yMd");
}

char *
vg_format_day (gint64 unix_time)
{
  g_autoptr (GDateTime) t = local (unix_time);
  g_autoptr (GDateTime) now = g_date_time_new_now_local ();
  int ago = days_ago (t);

  if (ago == 0)
    return g_strdup (_("Today"));
  if (ago == 1)
    return g_strdup (_("Yesterday"));
  if (g_date_time_get_year (t) == g_date_time_get_year (now))
    return vibeos_format_date (t, "MMMMd");
  return vibeos_format_date (t, "yMMMMd");
}

char *
vg_format_size (gint64 bytes)
{
  return g_format_size (bytes);
}

char *
vg_format_duration (int seconds)
{
  if (seconds >= 3600)
    return g_strdup_printf ("%d:%02d:%02d", seconds / 3600, seconds / 60 % 60, seconds % 60);
  return g_strdup_printf ("%d:%02d", seconds / 60, seconds % 60);
}

char *
vg_format_count (int count)
{
  return count > 999 ? g_strdup ("999+") : g_strdup_printf ("%d", count);
}

char *
vg_format_initials (const char *title)
{
  GString *s = g_string_new (NULL);
  gboolean start = TRUE;
  int n = 0;

  for (const char *p = title ? title : ""; *p && n < 2; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);

      if (g_unichar_isspace (c))
        {
          start = TRUE;
          continue;
        }
      if (start && g_unichar_isalnum (c))
        {
          g_string_append_unichar (s, g_unichar_toupper (c));
          n++;
        }
      start = FALSE;
    }
  return g_string_free (s, FALSE);
}

/* a message's text on one line: its line breaks as spaces */
static char *
one_line (const char *text)
{
  char *line = g_strdup (text ? text : "");

  for (char *p = line; *p; p++)
    if (*p == '\n' || *p == '\r' || *p == '\t')
      *p = ' ';
  return g_strstrip (line);
}

static char *
with_caption (const char *what, VgMessage *m)
{
  g_autofree char *caption = one_line (m->text.text);

  return *caption ? g_strdup_printf ("%s, %s", what, caption) : g_strdup (what);
}

char *
vg_format_preview (VgStore *store, VgMessage *m)
{
  if (!m)
    return g_strdup ("");
  switch (m->kind)
    {
    case VG_CONTENT_TEXT:
      return one_line (m->text.text);
    case VG_CONTENT_PHOTO:
      return with_caption (_("Photo"), m);
    case VG_CONTENT_VIDEO:
      return with_caption (_("Video"), m);
    case VG_CONTENT_ANIMATION:
      return with_caption (_("GIF"), m);
    case VG_CONTENT_STICKER:
      return g_strdup_printf ("%s%s%s", m->emoji ? m->emoji : "", m->emoji ? " " : "", _("Sticker"));
    case VG_CONTENT_VOICE:
      return with_caption (_("Voice message"), m);
    case VG_CONTENT_VIDEO_NOTE:
      return g_strdup (_("Video message"));
    case VG_CONTENT_AUDIO:
      return with_caption (m->file_name && *m->file_name ? m->file_name : _("Music"), m);
    case VG_CONTENT_DOCUMENT:
      return with_caption (m->file_name && *m->file_name ? m->file_name : _("File"), m);
    case VG_CONTENT_LOCATION:
      return g_strdup (_("Location"));
    case VG_CONTENT_CONTACT:
      return g_strdup_printf ("%s: %s", _("Contact"), m->service_text ? m->service_text : "");
    case VG_CONTENT_POLL:
      return g_strdup_printf ("%s: %s", _("Poll"), m->text.text ? m->text.text : "");
    case VG_CONTENT_CALL:
      return g_strdup (m->outgoing ? _("Outgoing call") : _("Incoming call"));
    case VG_CONTENT_SERVICE:
      return vg_format_service (store, m);
    case VG_CONTENT_UNSUPPORTED:
    default:
      return g_strdup (_("Message not supported yet"));
    }
}

static char *
users_list (VgStore *store, VgMessage *m)
{
  GString *s = g_string_new (NULL);

  for (guint i = 0; i < m->n_service_users; i++)
    {
      g_autofree char *name = vg_store_user_name (store, m->service_users[i]);

      if (i)
        g_string_append (s, ", ");
      g_string_append (s, name);
    }
  return g_string_free (s, FALSE);
}

char *
vg_format_service (VgStore *store, VgMessage *m)
{
  g_autofree char *who = vg_store_sender_name (store, m, TRUE);
  g_autofree char *users = NULL;

  switch (m->service)
    {
    case VG_SERVICE_CREATED:
      /* TRANSLATORS: %s is the group's name */
      return g_strdup_printf (_("Group “%s” created"), m->service_text ? m->service_text : "");
    case VG_SERVICE_ADDED:
      users = users_list (store, m);
      if (m->n_service_users == 1 && m->service_users[0] == m->sender_id)
        return g_strdup_printf (_("%s joined the group"), who);
      /* TRANSLATORS: the first %s adds the people of the second */
      return g_strdup_printf (_("%s added %s"), who, users);
    case VG_SERVICE_JOINED:
      return g_strdup_printf (_("%s joined the group"), who);
    case VG_SERVICE_LEFT:
      users = users_list (store, m);
      if (m->n_service_users == 1 && m->service_users[0] == m->sender_id)
        return g_strdup_printf (_("%s left the group"), who);
      return g_strdup_printf (_("%s removed %s"), who, users);
    case VG_SERVICE_TITLE:
      return g_strdup_printf (_("%s changed the name to “%s”"), who, m->service_text ? m->service_text : "");
    case VG_SERVICE_PHOTO:
      return g_strdup_printf (_("%s changed the group photo"), who);
    case VG_SERVICE_PHOTO_REMOVED:
      return g_strdup_printf (_("%s removed the group photo"), who);
    case VG_SERVICE_PINNED:
      return g_strdup_printf (_("%s pinned a message"), who);
    case VG_SERVICE_SCREENSHOT:
      return g_strdup_printf (_("%s took a screenshot"), who);
    case VG_SERVICE_REGISTERED:
      return g_strdup_printf (_("%s joined"), who);
    case VG_SERVICE_OTHER:
    case VG_SERVICE_NONE:
    default:
      return g_strdup (m->service_text && *m->service_text ? m->service_text : _("Service message"));
    }
}

char *
vg_format_action (VgStore *store, VgChat *chat)
{
  const char *what;
  g_autofree char *who = NULL;

  if (!chat->action)
    return NULL;
  if (g_str_equal (chat->action, "chatActionRecordingVoiceNote"))
    what = chat->kind == VG_CHAT_PRIVATE ? _("recording a voice message…") : _("%s is recording a voice message…");
  else if (g_str_equal (chat->action, "chatActionUploadingPhoto"))
    what = chat->kind == VG_CHAT_PRIVATE ? _("sending a photo…") : _("%s is sending a photo…");
  else if (g_str_equal (chat->action, "chatActionUploadingDocument"))
    what = chat->kind == VG_CHAT_PRIVATE ? _("sending a file…") : _("%s is sending a file…");
  else if (g_str_equal (chat->action, "chatActionChoosingSticker"))
    what = chat->kind == VG_CHAT_PRIVATE ? _("choosing a sticker…") : _("%s is choosing a sticker…");
  else
    what = chat->kind == VG_CHAT_PRIVATE ? _("typing…") : _("%s is typing…");
  if (chat->kind == VG_CHAT_PRIVATE)
    return g_strdup (what);
  {
    const VgUserData *user = vg_store_get_user (store, chat->action_sender);

    who = g_strdup (user && *user->first_name ? user->first_name : "");
  }
  return g_strdup_printf (what, who);
}

char *
vg_format_chat_status (VgStore *store, VgChat *chat)
{
  char *action = vg_format_action (store, chat);
  int members;

  if (action)
    return action;
  if (chat->kind == VG_CHAT_PRIVATE || chat->kind == VG_CHAT_SECRET)
    {
      const VgUserData *user = vg_store_get_user (store, chat->type_id);

      if (!user)
        return g_strdup ("");
      if (user->bot)
        return g_strdup (_("bot"));
      if (chat->type_id == vg_store_get_my_id (store))
        return g_strdup ("");
      switch (user->status)
        {
        case VG_STATUS_ONLINE:
          return g_strdup (_("online"));
        case VG_STATUS_OFFLINE:
          {
            g_autoptr (GDateTime) t = g_date_time_new_from_unix_local (user->status_time);
            g_autofree char *when = NULL;
            gint64 ago = g_get_real_time () / G_USEC_PER_SEC - user->status_time;

            if (ago < 60)
              return g_strdup (_("last seen just now"));
            if (ago < 3600)
              return g_strdup_printf (ngettext ("last seen %d minute ago", "last seen %d minutes ago",
                                                (int) (ago / 60)), (int) (ago / 60));
            when = vg_format_list_time (user->status_time);
            if (days_ago (t) == 0)
              return g_strdup_printf (_("last seen at %s"), when);
            return g_strdup_printf (_("last seen %s"), when);
          }
        case VG_STATUS_RECENTLY:
          return g_strdup (_("last seen recently"));
        case VG_STATUS_LAST_WEEK:
          return g_strdup (_("last seen within a week"));
        case VG_STATUS_LAST_MONTH:
          return g_strdup (_("last seen within a month"));
        default:
          return g_strdup (_("last seen a long time ago"));
        }
    }
  members = vg_store_member_count (store, chat);
  if (members < 0)
    return g_strdup (chat->kind == VG_CHAT_CHANNEL ? _("channel") : _("group"));
  if (chat->kind == VG_CHAT_CHANNEL)
    return g_strdup_printf (ngettext ("%d subscriber", "%d subscribers", members), members);
  return g_strdup_printf (ngettext ("%d member", "%d members", members), members);
}
