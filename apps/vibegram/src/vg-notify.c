/* vg-notify: new messages as notifications (GNotification, through the shell): one per chat, replaced by its next
 * message and withdrawn when the chat is read. None for a muted chat, for the chat on screen, or for one's own
 * messages; a locked chat's say only that a message came. VibeGram has no push service: these come while it runs. */
#include "vg-notify.h"

#include "vg-format.h"

#include <glib/gi18n.h>

typedef struct {
  VgApp      *app;
  GHashTable *shown;          /* gint64 chat -> count of messages in its notification */
  GHashTable *missed;         /* gint64 chat -> count of missed calls in its notification */
} Notify;

static char *
notification_id (gint64 chat)
{
  return g_strdup_printf ("chat-%" G_GINT64_FORMAT, chat);
}

static void
withdraw (Notify *n, gint64 chat)
{
  g_autofree char *id = NULL;

  if (!g_hash_table_remove (n->shown, &chat))
    return;
  id = notification_id (chat);
  g_application_withdraw_notification (G_APPLICATION (n->app->app), id);
}

static void
on_new_message (VgStore *store, VgMessage *message, Notify *n)
{
  VgChat *chat = vg_store_get_chat (store, message->chat_id);
  gboolean locked, preview;
  g_autoptr (GNotification) notification = NULL;
  g_autofree char *id = NULL, *body = NULL, *title = NULL;
  int count;

  /* a call's message: the call rang (src/call), and a missed one has a notification of its own */
  if (!chat || message->outgoing || message->kind == VG_CONTENT_SERVICE || message->kind == VG_CONTENT_CALL ||
      message->id <= chat->last_read_inbox ||
      vg_chat_is_muted (chat) || !g_settings_get_boolean (n->app->settings, "notifications") ||
      message->chat_id == n->app->shown_chat || message->date < g_get_real_time () / G_USEC_PER_SEC - 600)
    return;
  locked = vg_lock_is_locked (n->app->lock, chat->id) && vg_lock_has_pin (n->app->lock);
  preview = g_settings_get_boolean (n->app->settings, "notification-preview") && !locked;
  count = GPOINTER_TO_INT (g_hash_table_lookup (n->shown, &chat->id)) + 1;
  g_hash_table_insert (n->shown, g_memdup2 (&chat->id, sizeof (gint64)), GINT_TO_POINTER (count));
  if (locked)
    title = g_strdup (_("VibeGram"));
  else if (count > 1)
    title = g_strdup_printf ("%s (%d)", chat->title, count);
  else
    title = g_strdup (chat->title);
  if (preview)
    {
      g_autofree char *text = vg_format_preview (store, message);

      if (chat->kind == VG_CHAT_GROUP || chat->kind == VG_CHAT_SUPERGROUP)
        {
          g_autofree char *sender = vg_store_sender_name (store, message, FALSE);

          body = *sender ? g_strdup_printf ("%s: %s", sender, text) : g_steal_pointer (&text);
        }
      else
        body = g_steal_pointer (&text);
    }
  else
    body = g_strdup_printf (ngettext ("%d new message", "%d new messages", count), count);
  notification = g_notification_new (title);
  g_notification_set_body (notification, body);
  g_notification_set_category (notification, "im.received");
  g_notification_set_default_action_and_target (notification, "app.open-chat", "x", chat->id);
  id = notification_id (chat->id);
  g_application_send_notification (G_APPLICATION (n->app->app), id, notification);
}

static char *
missed_id (gint64 chat)
{
  return g_strdup_printf ("missed-call-%" G_GINT64_FORMAT, chat);
}

static void
withdraw_missed (Notify *n, gint64 chat)
{
  g_autofree char *id = NULL;

  if (!g_hash_table_remove (n->missed, &chat))
    return;
  id = missed_id (chat);
  g_application_withdraw_notification (G_APPLICATION (n->app->app), id);
}

static Notify *notify;

void
vg_notify_missed_call (gint64 user, gboolean video)
{
  /* a private chat's id is its user's */
  gint64 chat_id = user;
  VgChat *chat = notify && user ? vg_store_get_chat (notify->app->store, chat_id) : NULL;
  g_autoptr (GNotification) notification = NULL;
  g_autofree char *id = NULL, *title = NULL, *body = NULL;
  gboolean locked;
  int count;

  if (!notify || !user || !g_settings_get_boolean (notify->app->settings, "notifications"))
    return;
  locked = chat && vg_lock_is_locked (notify->app->lock, chat_id) && vg_lock_has_pin (notify->app->lock);
  count = GPOINTER_TO_INT (g_hash_table_lookup (notify->missed, &chat_id)) + 1;
  g_hash_table_insert (notify->missed, g_memdup2 (&chat_id, sizeof (gint64)), GINT_TO_POINTER (count));
  if (locked)
    title = g_strdup (_("VibeGram"));
  else
    {
      g_autofree char *name = vg_store_user_name (notify->app->store, user);

      title = g_strdup (name && *name ? name : _("VibeGram"));
    }
  if (count > 1)
    body = g_strdup_printf (ngettext ("%d missed call", "%d missed calls", count), count);
  else
    /* TRANSLATORS: tg:CallMessageVideoIncomingMissed and tg:CallMessageIncomingMissed */
    body = g_strdup (video ? _("Missed Video Call") : _("Missed Call"));
  notification = g_notification_new (title);
  g_notification_set_body (notification, body);
  g_notification_set_category (notification, "call.unanswered");
  g_notification_set_default_action_and_target (notification, "app.open-chat", "x", chat_id);
  id = missed_id (chat_id);
  g_application_send_notification (G_APPLICATION (notify->app->app), id, notification);
}

static void
on_chat_read (VgStore *store, VgChat *chat, Notify *n)
{
  if (chat->unread_count == 0)
    withdraw (n, chat->id);
}

void
vg_notify_init (VgApp *app)
{
  notify = g_new0 (Notify, 1);
  notify->app = app;
  notify->shown = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  notify->missed = g_hash_table_new_full (g_int64_hash, g_int64_equal, g_free, NULL);
  g_signal_connect (app->store, "new-message", G_CALLBACK (on_new_message), notify);
  g_signal_connect (app->store, "chat-read", G_CALLBACK (on_chat_read), notify);
}

void
vg_notify_chat_shown (gint64 chat)
{
  if (notify && chat)
    {
      withdraw (notify, chat);
      withdraw_missed (notify, chat);
    }
}

void
vg_notify_clear (void)
{
  GHashTableIter iter;
  gpointer key;

  if (!notify)
    return;
  g_hash_table_iter_init (&iter, notify->shown);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      g_autofree char *id = notification_id (*(gint64 *) key);

      g_application_withdraw_notification (G_APPLICATION (notify->app->app), id);
    }
  g_hash_table_remove_all (notify->shown);
  g_hash_table_iter_init (&iter, notify->missed);
  while (g_hash_table_iter_next (&iter, &key, NULL))
    {
      g_autofree char *id = missed_id (*(gint64 *) key);

      g_application_withdraw_notification (G_APPLICATION (notify->app->app), id);
    }
  g_hash_table_remove_all (notify->missed);
}
