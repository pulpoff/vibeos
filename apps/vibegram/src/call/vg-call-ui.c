/* VibeGram's calls on screen (vg-call-ui.h). */
#include "vg-call-ui.h"
#include "vg-call-ringer.h"
#include "vg-call-window.h"
#include "vg-calls.h"
#include "vg-app.h"
#include "vg-avatar.h"
#include "vg-lock.h"
#include "vg-notify.h"
#include "vg-ui.h"

#include <glib/gi18n.h>
#include <vibeos.h>

#define ENDED_SHOWN_MS 1800        /* "Call ended" (or why) stays this long before the window goes */
#define NOTIFICATION_ID "call"

typedef struct {
  GtkApplication *app;
  VgCallManager  *m;
  VgCallRinger   *ringer;
  GtkWidget      *window;        /* the call's window, while there is a call */
  VgCallPhase     phase;         /* the phase last seen */
  guint           close_id;
  gboolean        notified;      /* the call's notification is up */
  gboolean        full_screen_asked;
} Ui;

static Ui ui;

/* the caller's chat is behind a PIN: nothing of them shows, on the lock screen or in a notification (as
 * vg-notify.c keeps a locked chat's notifications) */
static gboolean
hidden (gint64 user)
{
  VgApp *app = vg_app ();

  return user && vg_store_get_chat (app->store, user) && vg_lock_is_locked (app->lock, user) &&
         vg_lock_has_pin (app->lock);
}

static char *
peer_name (gint64 user)
{
  g_autofree char *name = NULL;

  if (hidden (user))
    return g_strdup (_("VibeGram"));
  name = user ? vg_store_user_name (vg_app ()->store, user) : NULL;
  return g_strdup (name && *name ? name : _("Someone"));
}

static void
withdraw (void)
{
  if (ui.notified)
    g_application_withdraw_notification (G_APPLICATION (ui.app), NOTIFICATION_ID);
  ui.notified = FALSE;
}

/* a call coming with the phone in use: the heads-up, Decline and Answer on it; a call under way with its window
 * closed: End Call, and its tap brings the window back. Telegram's words, as on the call screen */
static void
notify (gboolean ringing)
{
  g_autofree char *name = peer_name (vg_call_manager_user (ui.m));
  g_autoptr (GNotification) n = g_notification_new (name);

  if (ringing)
    {
      g_notification_set_body (n, vg_call_manager_is_video (ui.m) ? _("Telegram Video Call") : _("Telegram Call"));
      g_notification_set_priority (n, G_NOTIFICATION_PRIORITY_URGENT);
      g_notification_add_button (n, _("Decline"), "app.call-decline");
      /* TRANSLATORS: tg:AnswerCall */
      g_notification_add_button (n, _("Answer"), "app.call-answer");
    }
  else
    {
      g_notification_set_body (n, _("VibeGram call: tap to return to it"));
      g_notification_set_priority (n, G_NOTIFICATION_PRIORITY_HIGH);
      g_notification_add_button (n, _("End Call"), "app.call-hang-up");
    }
  g_notification_set_category (n, ringing ? "call.incoming" : "call.ongoing");
  g_notification_set_default_action (n, "app.show-call");
  g_application_send_notification (G_APPLICATION (ui.app), NOTIFICATION_ID, n);
  ui.notified = TRUE;
}

/* ---- the window ---- */

static void destroy_window (void);

static gboolean
on_close_request (GtkWindow *window, gpointer data)
{
  VgCallPhase phase = vg_call_manager_phase (ui.m);

  if (phase == VG_CALL_ENDED || phase == VG_CALL_IDLE)
    {
      vg_call_manager_dismiss (ui.m);
      return FALSE;
    }
  /* the call goes on: its window hidden, a notification to come back to it */
  gtk_widget_set_visible (GTK_WIDGET (window), FALSE);
  notify (phase == VG_CALL_RINGING);
  return TRUE;
}

static void
on_window_destroyed (GtkWidget *window, gpointer data)
{
  if (ui.window == window)
    ui.window = NULL;
}

static GtkWidget *
ensure_window (void)
{
  gint64 user = vg_call_manager_user (ui.m);
  g_autofree char *name = NULL;
  const char *first = NULL;
  VgChat *chat;
  GtkWidget *avatar = NULL;

  if (ui.window)
    return ui.window;
  name = peer_name (user);
  /* a private chat's id is its user's */
  chat = user ? vg_store_get_chat (vg_app ()->store, user) : NULL;
  if (hidden (user))
    {
      /* the app's own picture, and no name in the screen's texts */
      avatar = gtk_image_new_from_icon_name ("vibeos.VibeGram");
      gtk_image_set_pixel_size (GTK_IMAGE (avatar), 135);
    }
  else
    {
      const VgUserData *data = user ? vg_store_get_user (vg_app ()->store, user) : NULL;

      first = data && data->first_name && *data->first_name ? data->first_name : name;
      if (chat)
        {
          avatar = vg_avatar_new (135);
          vg_avatar_set_chat (VG_AVATAR (avatar), chat);
        }
    }
  ui.window = vg_call_window_new (ui.m, name, first, avatar);
  gtk_application_add_window (ui.app, GTK_WINDOW (ui.window));
  g_signal_connect (ui.window, "close-request", G_CALLBACK (on_close_request), NULL);
  g_signal_connect (ui.window, "destroy", G_CALLBACK (on_window_destroyed), NULL);
  return ui.window;
}

static void
present (void)
{
  withdraw ();
  gtk_window_present (GTK_WINDOW (ensure_window ()));
}

static void
destroy_window (void)
{
  g_clear_handle_id (&ui.close_id, g_source_remove);
  if (ui.window)
    gtk_window_destroy (GTK_WINDOW (ui.window));
  ui.window = NULL;
}

static gboolean
close_ended (gpointer data)
{
  ui.close_id = 0;
  destroy_window ();
  vg_call_manager_dismiss (ui.m);
  return G_SOURCE_REMOVE;
}

/* the shell's answer to LaunchFullScreen: started (the phone was asleep or locked: the screen comes on, and the
 * desktop file's --show-call asks for the window), or not (the phone is in use: the heads-up), or no such shell
 * (a desk): the window at once */
static void
on_full_screen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  gboolean started = FALSE;

  if (vg_call_manager_phase (ui.m) != VG_CALL_RINGING)
    return;
  if (reply)
    g_variant_get (reply, "(b)", &started);
  if (!reply || started)
    present ();
  else
    {
      ensure_window ();
      notify (TRUE);
    }
}

static void
ring (void)
{
  GDBusConnection *bus = g_application_get_dbus_connection (G_APPLICATION (ui.app));

  vg_call_ringer_ring (ui.ringer, TRUE);
  if (ui.full_screen_asked)
    return;
  ui.full_screen_asked = TRUE;
  if (!bus || vg_call_media_test_mode ())
    {
      present ();
      return;
    }
  g_dbus_connection_call (bus, "vibeos.Shell", "/vibeos/Shell", "vibeos.Shell", "LaunchFullScreen",
                          g_variant_new ("(s)", VG_CALL_APP_ID), G_VARIANT_TYPE ("(b)"),
                          G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000, NULL, on_full_screen, NULL);
}

static void
on_changed (VgCallManager *m, gpointer data)
{
  VgCallPhase phase = vg_call_manager_phase (m), was = ui.phase;

  ui.phase = phase;
  if (phase != VG_CALL_RINGING)
    vg_call_ringer_ring (ui.ringer, FALSE);
  vg_call_ringer_ringback (ui.ringer, phase == VG_CALL_WAITING && vg_call_manager_received (m));
  switch (phase)
    {
    case VG_CALL_IDLE:
      ui.full_screen_asked = FALSE;
      withdraw ();
      destroy_window ();
      break;
    case VG_CALL_RINGING:
      if (was != VG_CALL_RINGING)
        {
          destroy_window ();
          ui.full_screen_asked = FALSE;
        }
      ring ();
      break;
    case VG_CALL_ENDED:
      if (was == VG_CALL_ENDED)
        break;
      ui.full_screen_asked = FALSE;
      withdraw ();
      if (ui.window && gtk_widget_get_visible (ui.window))
        {
          /* the far end hung up, or the call failed: three beeps, as the official apps end a call */
          if (!vg_call_window_hung_up_here (VG_CALL_WINDOW (ui.window)) && was != VG_CALL_RINGING)
            vg_call_ringer_ended (ui.ringer);
          g_clear_handle_id (&ui.close_id, g_source_remove);
          ui.close_id = g_timeout_add (ENDED_SHOWN_MS, close_ended, NULL);
        }
      else
        {
          destroy_window ();
          vg_call_manager_dismiss (m);
        }
      break;
    case VG_CALL_REQUESTING:
      present ();
      break;
    default:
      /* answered from the notification: its window now */
      if (was == VG_CALL_RINGING)
        present ();
      else
        ensure_window ();
      break;
    }
}

static void
on_missed (VgCallManager *m, gint64 user, gboolean video, gpointer data)
{
  vg_notify_missed_call (user, video);
}

/* ---- the actions ---- */

static void
on_show_call (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  VgCallPhase phase = vg_call_manager_phase (ui.m);

  if (phase != VG_CALL_IDLE && phase != VG_CALL_ENDED)
    present ();
}

static void
on_answer (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  g_autoptr (GError) error = NULL;

  if (!vg_call_manager_accept (ui.m, vg_call_manager_is_video (ui.m), &error))
    g_message ("[call] not answered: %s", error->message);
}

static void
on_decline (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  if (vg_call_manager_phase (ui.m) == VG_CALL_RINGING)
    vg_call_manager_hang_up (ui.m);
}

static void
on_hang_up (GSimpleAction *action, GVariant *parameter, gpointer data)
{
  vg_call_manager_hang_up (ui.m);
}

void
vg_call_ui_init (GtkApplication *app)
{
  static const GActionEntry actions[] = {
    { "show-call", on_show_call, NULL, NULL, NULL, { 0 } },
    { "call-answer", on_answer, NULL, NULL, NULL, { 0 } },
    { "call-decline", on_decline, NULL, NULL, NULL, { 0 } },
    { "call-hang-up", on_hang_up, NULL, NULL, NULL, { 0 } },
  };

  ui.app = app;
  ui.m = vg_calls_get ();
  if (!ui.m)
    return;
  g_action_map_add_action_entries (G_ACTION_MAP (app), actions, G_N_ELEMENTS (actions), NULL);
  vibeos_css_load_resource ("/vibeos/VibeGram/call.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
  ui.ringer = vg_call_ringer_new ();
  g_signal_connect (ui.m, "changed", G_CALLBACK (on_changed), NULL);
  g_signal_connect (ui.m, "missed", G_CALLBACK (on_missed), NULL);
}

/* ---- placing a call ---- */

gboolean
vg_call_ui_can_call (VgChat *chat)
{
  const VgUserData *user;

  if (!chat || chat->kind != VG_CHAT_PRIVATE || !vg_calls_get ())
    return FALSE;
  user = vg_store_get_user (vg_app ()->store, chat->type_id);
  return !(user && (user->bot || user->deleted)) && chat->type_id != vg_store_get_my_id (vg_app ()->store);
}

void
vg_call_ui_call (GtkWidget *from, gint64 user_id, gboolean video)
{
  g_autoptr (GError) error = NULL;
  VgCallManager *m = vg_calls_get ();

  if (!m)
    return;
  if (!vg_call_manager_call (m, user_id, video, &error))
    vg_ui_toast (from, error->message);
}

static void
on_call_clicked (GtkWidget *button, gpointer data)
{
  vg_call_ui_call (button, *(gint64 *) data, FALSE);
}

gboolean
vg_call_ui_available (void)
{
  return vg_call_media_available ();
}

GtkWidget *
vg_call_ui_chat_button (VgChat *chat)
{
  GtkWidget *button;

  if (!vg_call_ui_can_call (chat))
    return NULL;
  button = vg_ui_icon_button ("vg-call-symbolic", _("Call"));
  gtk_widget_set_valign (button, GTK_ALIGN_CENTER);
  gtk_widget_set_opacity (button, vg_call_ui_available () ? 1.0 : 0.4);
  g_signal_connect_data (button, "clicked", G_CALLBACK (on_call_clicked), g_memdup2 (&chat->type_id, sizeof (gint64)),
                         (GClosureNotify) (void (*) (void)) g_free, 0);
  return button;
}
