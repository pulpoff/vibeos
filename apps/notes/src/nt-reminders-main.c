/* vibeos-notes-reminders: the service that rings the notes' reminders.
 *
 * It runs from login, whether or not Notes is open (a systemd user service, vibeos.Notes.Reminders on the session bus),
 * as the Calendar's does (apps/calendar/src/reminders-main.c, whose ways this follows). It reads the notes (only
 * reads: the app alone writes them) and follows their files as they change; at a reminder's time it posts a
 * notification: the note's title and the start of its text, a tap opening the note in the app, with Snooze (an hour)
 * and Done. The phone may be asleep then: vibeos-wakeup wakes it at the next reminder's time (the RTC), and a
 * CLOCK_REALTIME timerfd here does the rest.
 *
 * What was notified is kept in $XDG_STATE_HOME/vibeos-notes/reminders.ini, so a restart does not notify it again; a
 * reminder that came due while nothing ran (the phone was off) still notifies within a week. The first start
 * notifies nothing that is already past. */
#include "nt-remind.h"
#include "nt-store.h"

#include <errno.h>
#include <glib/gi18n.h>
#include <glib-unix.h>
#include <locale.h>
#include <string.h>
#include <sys/timerfd.h>
#include <unistd.h>

#define BUS_NAME        "vibeos.Notes.Reminders"
#define OBJECT_PATH     "/vibeos/Notes/Reminders"
#define APP_ID          "vibeos.Notes"
#define APP_PATH        "/vibeos/Notes"
#define NOTIFICATIONS   "org.freedesktop.Notifications"
#define NOTIFICATIONS_PATH "/org/freedesktop/Notifications"
#define LOOK_BACK       (7 * 24 * 3600)         /* a reminder missed while the phone was off still notifies */
#define REREAD          (6 * 3600)              /* look again at least this often */
#define SNOOZE          (60 * 60)

typedef struct {
  GMainLoop *loop;
  NtStore *store;
  GDBusConnection *session, *system;
  GHashTable *fired;            /* note id -> gint64 *: the occurrence last notified */
  GHashTable *snoozed;          /* note id -> gint64 *: when to notify again */
  GHashTable *posted;           /* notification id -> note id */
  char *state_path;
  gboolean first_run;
  int timer_fd;
  gint64 sent_wakeup;
  guint object_id, action_signal, closed_signal, wakeup_watch, idle_id;
} Service;

static void schedule (Service *self);

static gint64
now_seconds (void)
{
  return g_get_real_time () / G_USEC_PER_SEC;
}

static gint64 *
boxed (gint64 value)
{
  gint64 *p = g_new (gint64, 1);

  *p = value;
  return p;
}

/* ---- the state --------------------------------------------------------------------------------------------------- */

static void
load_table (GKeyFile *file, const char *group, GHashTable *table)
{
  g_auto(GStrv) keys = g_key_file_get_keys (file, group, NULL, NULL);

  for (guint i = 0; keys && keys[i]; i++)
    g_hash_table_replace (table, g_strdup (keys[i]), boxed (g_key_file_get_int64 (file, group, keys[i], NULL)));
}

static void
load_state (Service *self)
{
  g_autoptr(GKeyFile) file = g_key_file_new ();

  if (!g_key_file_load_from_file (file, self->state_path, G_KEY_FILE_NONE, NULL))
    {
      self->first_run = TRUE;
      return;
    }
  load_table (file, "fired", self->fired);
  load_table (file, "snoozed", self->snoozed);
}

static void
save_table (GKeyFile *file, const char *group, GHashTable *table)
{
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, table);
  while (g_hash_table_iter_next (&iter, &key, &value))
    g_key_file_set_int64 (file, group, key, *(gint64 *) value);
}

static void
save_state (Service *self)
{
  g_autoptr(GKeyFile) file = g_key_file_new ();
  g_autofree char *dir = g_path_get_dirname (self->state_path);
  g_autoptr(GError) error = NULL;

  /* the notes that are gone are forgotten */
  {
    GHashTableIter iter;
    gpointer key;

    g_hash_table_iter_init (&iter, self->fired);
    while (g_hash_table_iter_next (&iter, &key, NULL))
      if (!nt_store_lookup (self->store, key))
        g_hash_table_iter_remove (&iter);
  }
  g_key_file_set_string (file, "state", "version", "1");
  save_table (file, "fired", self->fired);
  save_table (file, "snoozed", self->snoozed);
  g_mkdir_with_parents (dir, 0700);
  if (!g_key_file_save_to_file (file, self->state_path, &error))
    g_warning ("%s: %s", self->state_path, error->message);
}

/* ---- notifying --------------------------------------------------------------------------------------------------- */

static void
vibrate (Service *self)
{
  GVariantBuilder pattern;
  g_autoptr(GVariant) profile = NULL;

  profile = g_dbus_connection_call_sync (self->session, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback",
                                         "org.freedesktop.DBus.Properties", "Get",
                                         g_variant_new ("(ss)", "org.sigxcpu.Feedback", "Profile"),
                                         G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL);
  if (!profile)
    return;                     /* no feedbackd: nothing to vibrate with */
  {
    g_autoptr(GVariant) value = NULL;

    g_variant_get (profile, "(v)", &value);
    if (g_variant_is_of_type (value, G_VARIANT_TYPE_STRING) && g_str_equal (g_variant_get_string (value, NULL),
                                                                            "silent"))
      return;
  }
  g_variant_builder_init (&pattern, G_VARIANT_TYPE ("a(du)"));
  g_variant_builder_add (&pattern, "(du)", 1.0, 250);
  g_variant_builder_add (&pattern, "(du)", 0.0, 250);
  g_variant_builder_add (&pattern, "(du)", 1.0, 250);
  g_dbus_connection_call (self->session, "org.sigxcpu.Feedback", "/org/sigxcpu/Feedback",
                          "org.sigxcpu.Feedback.Haptic", "Vibrate", g_variant_new ("(sa(du))", APP_ID, &pattern),
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* the app's actions (it is D-Bus activatable: this starts it when it is not running) */
static void
app_action (Service *self, const char *name, GVariant *parameter)
{
  GVariantBuilder parameters;

  g_variant_builder_init (&parameters, G_VARIANT_TYPE ("av"));
  if (parameter)
    g_variant_builder_add (&parameters, "v", parameter);
  g_dbus_connection_call (self->session, APP_ID, APP_PATH, "org.freedesktop.Application", "ActivateAction",
                          g_variant_new ("(sava{sv})", name, &parameters, NULL), NULL, G_DBUS_CALL_FLAGS_NONE, -1,
                          NULL, NULL, NULL);
}

static guint32
posted_for (Service *self, const char *id)
{
  GHashTableIter iter;
  gpointer key, value;

  g_hash_table_iter_init (&iter, self->posted);
  while (g_hash_table_iter_next (&iter, &key, &value))
    if (g_str_equal (value, id))
      return GPOINTER_TO_UINT (key);
  return 0;
}

/* the note's title, or its first line; under it the next lines of its text, or its items to do */
static void
describe (NtNote *note, char **summary, char **body)
{
  g_autofree char *plain = nt_note_to_plain_text (note);
  g_auto(GStrv) lines = g_strsplit (plain, "\n", -1);
  GString *rest = g_string_new (NULL);
  guint first = 0, shown = 0;

  while (lines[first] && !*g_strstrip (lines[first]))
    first++;
  *summary = g_strdup (lines[first] && *lines[first] ? lines[first] : _ ("Reminder"));
  for (guint i = lines[first] ? first + 1 : first; lines[i] && shown < 3; i++)
    {
      if (!*g_strstrip (lines[i]))
        continue;
      if (rest->len)
        g_string_append_c (rest, '\n');
      g_string_append (rest, lines[i]);
      shown++;
    }
  *body = g_string_free (rest, FALSE);
}

static void
notify (Service *self, NtNote *note)
{
  g_autofree char *summary = NULL, *body = NULL, *markup = NULL;
  const char *buttons[] = { "default", _ ("Open"), "snooze", _ ("Snooze"), "done", _ ("Done"), NULL };
  GVariantBuilder hints;
  g_autoptr(GVariant) reply = NULL;
  g_autoptr(GError) error = NULL;
  guint32 id;

  describe (note, &summary, &body);
  markup = g_markup_escape_text (body, -1);
  g_variant_builder_init (&hints, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&hints, "{sv}", "sound-name", g_variant_new_string ("message-new-instant"));
  g_variant_builder_add (&hints, "{sv}", "desktop-entry", g_variant_new_string (APP_ID));
  g_variant_builder_add (&hints, "{sv}", "x-gnome-privacy-scope", g_variant_new_string ("system"));
  g_variant_builder_add (&hints, "{sv}", "urgency", g_variant_new_byte (1));
  g_variant_builder_add (&hints, "{sv}", "resident", g_variant_new_boolean (TRUE));
  reply = g_dbus_connection_call_sync (self->session, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "Notify",
                                       g_variant_new ("(susss^asa{sv}i)", _ ("Notes"), posted_for (self, note->id), "",
                                                      summary, markup, buttons, &hints, -1),
                                       G_VARIANT_TYPE ("(u)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, &error);
  if (!reply)
    {
      g_warning ("notify: %s", error->message);
      return;
    }
  g_variant_get (reply, "(u)", &id);
  g_hash_table_replace (self->posted, GUINT_TO_POINTER (id), g_strdup (note->id));
  vibrate (self);
}

static void
close_notification (Service *self, guint32 id)
{
  g_dbus_connection_call (self->session, NOTIFICATIONS, NOTIFICATIONS_PATH, NOTIFICATIONS, "CloseNotification",
                          g_variant_new ("(u)", id), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
  g_hash_table_remove (self->posted, GUINT_TO_POINTER (id));
}

static void
on_action (GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *signal,
           GVariant *parameters, gpointer data)
{
  Service *self = data;
  guint32 id;
  const char *action;
  g_autofree char *note = NULL;

  if (!g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(us)")))
    return;
  g_variant_get (parameters, "(u&s)", &id, &action);
  note = g_strdup (g_hash_table_lookup (self->posted, GUINT_TO_POINTER (id)));
  if (!note)
    return;
  if (g_str_equal (action, "default"))
    app_action (self, "open-note", g_variant_new_string (note));
  else if (g_str_equal (action, "snooze"))
    {
      g_hash_table_replace (self->snoozed, g_strdup (note), boxed (now_seconds () + SNOOZE));
      save_state (self);
      schedule (self);
    }
  close_notification (self, id);
}

static void
on_closed (GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *signal,
           GVariant *parameters, gpointer data)
{
  Service *self = data;
  guint32 id, reason;

  if (!g_variant_is_of_type (parameters, G_VARIANT_TYPE ("(uu)")))
    return;
  g_variant_get (parameters, "(uu)", &id, &reason);
  g_hash_table_remove (self->posted, GUINT_TO_POINTER (id));
}

/* ---- the times --------------------------------------------------------------------------------------------------- */

static void
tell_wakeup (Service *self, gint64 time)
{
  GVariantBuilder options;

  if (!self->system || time == self->sent_wakeup)
    return;
  self->sent_wakeup = time;
  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&options, "{sv}", "app", g_variant_new_string (APP_ID));
  g_dbus_connection_call (self->system, "vibeos.Wakeup", "/vibeos/Wakeup", "vibeos.Wakeup", "Set",
                          g_variant_new ("(sxa{sv})", g_getenv ("NT_RIG_DIR") ? "notes-reminder-rig" : "notes-reminder",
                                         time, &options),
                          NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void
on_wakeup_appeared (GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
  Service *self = data;

  self->sent_wakeup = -1;
  schedule (self);
}

/* notify what is due, then set the timer (and the RTC) for what comes next */
static void
schedule (Service *self)
{
  gint64 now = now_seconds (), next_alert = 0, next;
  g_autoptr(GPtrArray) notes = nt_store_get_notes (self->store);
  g_autoptr(GPtrArray) due = g_ptr_array_new_with_free_func ((GDestroyNotify) nt_due_free);
  struct itimerspec at = { 0 };
  GHashTableIter iter;
  gpointer key, value;
  gboolean changed = FALSE;

  nt_remind_due (notes, self->fired, now, LOOK_BACK, due, &next_alert);
  for (guint i = 0; i < due->len; i++)
    {
      NtDue *d = due->pdata[i];
      NtNote *note = nt_store_lookup (self->store, d->note);

      /* the first start notifies nothing past: handled, quietly */
      if (note && !self->first_run)
        notify (self, note);
      g_hash_table_replace (self->fired, g_strdup (d->note), boxed (d->time));
      g_hash_table_remove (self->snoozed, d->note);
      changed = TRUE;
    }
  if (self->first_run)
    {
      self->first_run = FALSE;
      changed = TRUE;
    }
  g_hash_table_iter_init (&iter, self->snoozed);
  while (g_hash_table_iter_next (&iter, &key, &value))
    {
      gint64 time = *(gint64 *) value;
      NtNote *note = nt_store_lookup (self->store, key);

      if (!note || note->trashed || !note->reminder.time)
        {
          g_hash_table_iter_remove (&iter);
          changed = TRUE;
        }
      else if (time <= now)
        {
          notify (self, note);
          g_hash_table_iter_remove (&iter);
          changed = TRUE;
        }
      else if (!next_alert || time < next_alert)
        next_alert = time;
    }
  if (changed)
    save_state (self);
  next = now + REREAD;
  if (next_alert && next_alert < next)
    next = next_alert;
  at.it_value.tv_sec = next;
  if (timerfd_settime (self->timer_fd, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &at, NULL) < 0)
    g_warning ("timerfd: %s", g_strerror (errno));
  tell_wakeup (self, next_alert);
}

static gboolean
on_timer (int fd, GIOCondition condition, gpointer data)
{
  guint64 expirations;

  if (read (fd, &expirations, sizeof expirations) < 0 && errno != ECANCELED && errno != EAGAIN)
    g_warning ("timerfd: %s", g_strerror (errno));
  schedule (data);
  return G_SOURCE_CONTINUE;
}

static void
on_idle (gpointer data)
{
  Service *self = data;

  self->idle_id = 0;
  schedule (self);
}

/* a note changed in the app: its reminder may be new (it is looked at once the burst of writes is over) */
static void
on_notes_changed (Service *self)
{
  if (!self->idle_id)
    self->idle_id = g_timeout_add_once (300, on_idle, self);
}

/* ---- the bus ----------------------------------------------------------------------------------------------------- */

static const char introspection[] =
  "<node>"
  "  <interface name='vibeos.Notes.Reminders'>"
  /* the app tells of a change it made (the file monitor would also see it) */
  "    <method name='Check'/>"
  "  </interface>"
  "</node>";

static void
on_method (GDBusConnection *bus, const char *sender, const char *path, const char *interface, const char *method,
           GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  on_notes_changed (data);
  g_dbus_method_invocation_return_value (invocation, NULL);
}

static const GDBusInterfaceVTable vtable = { on_method, NULL, NULL, { 0 } };

static void
on_name_lost (GDBusConnection *bus, const char *name, gpointer data)
{
  g_message ("%s lost", name);
  g_main_loop_quit (((Service *) data)->loop);
}

static gboolean
on_term (gpointer data)
{
  g_main_loop_quit (((Service *) data)->loop);
  return G_SOURCE_REMOVE;
}

int
main (int argc, char **argv)
{
  Service service = { 0 }, *self = &service;
  g_autoptr(GError) error = NULL;
  g_autofree char *dir = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);

  self->session = g_bus_get_sync (G_BUS_TYPE_SESSION, NULL, &error);
  if (!self->session)
    g_error ("session bus: %s", error->message);
  self->system = g_bus_get_sync (G_BUS_TYPE_SYSTEM, NULL, NULL);
  self->loop = g_main_loop_new (NULL, FALSE);
  self->fired = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  self->snoozed = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_free);
  self->posted = g_hash_table_new_full (NULL, NULL, NULL, g_free);
  self->state_path = g_build_filename (g_get_user_state_dir (), "vibeos-notes", "reminders.ini", NULL);
  self->sent_wakeup = -1;
  dir = nt_store_default_dir ();
  self->store = nt_store_new_reader (dir, &error);
  if (!self->store)
    g_error ("%s: %s", dir, error->message);
  nt_store_watch (self->store);
  g_signal_connect_swapped (self->store, "note-added", G_CALLBACK (on_notes_changed), self);
  g_signal_connect_swapped (self->store, "note-changed", G_CALLBACK (on_notes_changed), self);
  g_signal_connect_swapped (self->store, "note-removed", G_CALLBACK (on_notes_changed), self);
  load_state (self);

  self->timer_fd = timerfd_create (CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
  g_unix_fd_add (self->timer_fd, G_IO_IN, on_timer, self);
  self->action_signal = g_dbus_connection_signal_subscribe (self->session, NULL, NOTIFICATIONS, "ActionInvoked",
                                                            NOTIFICATIONS_PATH, NULL, G_DBUS_SIGNAL_FLAGS_NONE,
                                                            on_action, self, NULL);
  self->closed_signal = g_dbus_connection_signal_subscribe (self->session, NULL, NOTIFICATIONS,
                                                            "NotificationClosed", NOTIFICATIONS_PATH, NULL,
                                                            G_DBUS_SIGNAL_FLAGS_NONE, on_closed, self, NULL);
  if (self->system)
    self->wakeup_watch = g_bus_watch_name_on_connection (self->system, "vibeos.Wakeup", G_BUS_NAME_WATCHER_FLAGS_NONE,
                                                         on_wakeup_appeared, NULL, self, NULL);
  {
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml (introspection, &error);

    g_assert (node);
    self->object_id = g_dbus_connection_register_object (self->session, OBJECT_PATH, node->interfaces[0], &vtable,
                                                         self, NULL, &error);
    if (!self->object_id)
      g_error ("%s: %s", OBJECT_PATH, error->message);
  }
  g_bus_own_name_on_connection (self->session, BUS_NAME, G_BUS_NAME_OWNER_FLAGS_NONE, NULL, on_name_lost, self,
                                NULL);
  g_unix_signal_add (SIGTERM, on_term, self);
  g_unix_signal_add (SIGINT, on_term, self);
  schedule (self);

  g_main_loop_run (self->loop);

  save_state (self);
  g_dbus_connection_unregister_object (self->session, self->object_id);
  g_clear_object (&self->store);
  g_hash_table_unref (self->posted);
  g_hash_table_unref (self->snoozed);
  g_hash_table_unref (self->fired);
  g_free (self->state_path);
  return 0;
}
