/* vg-app: what VibeGram's windows share (vg-app.h), made once at startup. */
#include "vg-app.h"
#include "call/vg-calls.h"
#include "vg-bubble.h"
#include "vg-draw.h"
#include "vg-message-view.h"
#include "vg-text-size.h"
#include "vg-tg-theme.h"

#include "vg-config.h"
#include "vg-files.h"
#include "vg-notify.h"
#include "vg-storage.h"
#include "vg-voice.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <vibeos.h>

static VgApp app;

VgApp *
vg_app (void)
{
  return &app;
}

/* ---- online ---- */

static int online_sent = -1;

void
vg_app_update_online (gboolean active)
{
  gboolean online = active;
  JsonObject *req, *value;

  if (!app.td || !g_str_equal (vg_store_get_auth (app.store), "authorizationStateReady") || online == online_sent)
    return;
  online_sent = online;
  req = vg_req ("setOption");
  json_object_set_string_member (req, "name", "online");
  value = vg_req_child (req, "value", "optionValueBoolean");
  json_object_set_boolean_member (value, "value", online);
  vg_td_send (app.td, req, NULL, NULL);
}

/* online as a window of VibeGram's is active: told again once signed in */
static void
update_online_now (void)
{
  GList *windows = gtk_application_get_windows (app.app);
  gboolean active = FALSE;

  for (GList *l = windows; l; l = l->next)
    active |= gtk_window_is_active (l->data);
  online_sent = -1;
  vg_app_update_online (active);
}

/* ---- TDLib's start ---- */

static char *
language_code (void)
{
  const char *const *names = g_get_language_names ();

  for (; *names; names++)
    if (g_ascii_isalpha ((*names)[0]) && g_ascii_isalpha ((*names)[1]) && !g_str_equal (*names, "C"))
      return g_ascii_strdown (*names, 2);
  return g_strdup ("en");
}

static void
send_parameters (void)
{
  JsonObject *req = vg_req ("setTdlibParameters");
  g_autofree char *db = g_build_filename (app.data_dir, "td", NULL);
  g_autofree char *files = g_build_filename (app.data_dir, "td", "files", NULL);
  g_autofree char *language = language_code ();

  g_mkdir_with_parents (db, 0700);
  json_object_set_boolean_member (req, "use_test_dc", FALSE);
  json_object_set_string_member (req, "database_directory", db);
  json_object_set_string_member (req, "files_directory", files);
  json_object_set_string_member (req, "database_encryption_key", "");
  json_object_set_boolean_member (req, "use_file_database", TRUE);
  json_object_set_boolean_member (req, "use_chat_info_database", TRUE);
  json_object_set_boolean_member (req, "use_message_database", TRUE);
  json_object_set_boolean_member (req, "use_secret_chats", FALSE);
  json_object_set_int_member (req, "api_id", VG_API_ID);
  json_object_set_string_member (req, "api_hash", VG_API_HASH);
  json_object_set_string_member (req, "system_language_code", language);
  json_object_set_string_member (req, "device_model", "VibeOS");
  json_object_set_string_member (req, "system_version", "");
  json_object_set_string_member (req, "application_version", VG_VERSION);
  vg_td_send (app.td, req, NULL, NULL);
}

static gboolean quitting;

static void
on_auth (VgStore *store, gpointer data)
{
  const char *auth = vg_store_get_auth (store);

  if (g_str_equal (auth, "authorizationStateWaitTdlibParameters"))
    {
      if (app.has_credentials || app.fake)
        send_parameters ();
    }
  else if (g_str_equal (auth, "authorizationStateReady"))
    {
      update_online_now ();
      vg_app_update_autostart ();
      /* the downloads TDLib keeps: which are paused */
      vg_files_restore ();
    }
  else if (g_str_equal (auth, "authorizationStateClosed") && !quitting)
    {
      /* logged out: the next account starts afresh */
      vg_notify_clear ();
      vg_voice_stop (app.voice);
      online_sent = -1;
      vg_store_reset (store);
      vg_td_restart (app.td);
      vg_app_update_autostart ();
    }
}

/* ---- running in the background ---- */

static void
update_hold (void)
{
  gboolean want = g_settings_get_boolean (app.settings, "background");

  if (want && !app.held)
    g_application_hold (G_APPLICATION (app.app));
  else if (!want && app.held)
    g_application_release (G_APPLICATION (app.app));
  app.held = want;
}

void
vg_app_update_autostart (void)
{
  g_autofree char *dir = g_build_filename (g_get_user_config_dir (), "autostart", NULL);
  g_autofree char *path = g_build_filename (dir, "vibeos.VibeGram.desktop", NULL);
  gboolean want = !app.fake && g_settings_get_boolean (app.settings, "background") &&
                  g_str_equal (vg_store_get_auth (app.store), "authorizationStateReady");

  if (!want)
    {
      g_unlink (path);
      return;
    }
  if (g_file_test (path, G_FILE_TEST_EXISTS))
    return;
  g_mkdir_with_parents (dir, 0700);
  if (!g_file_set_contents (path,
                            "[Desktop Entry]\n"
                            "Type=Application\n"
                            "Name=VibeGram\n"
                            "Exec=vibeos-vibegram --background\n"
                            "Icon=vibeos.VibeGram\n"
                            "NoDisplay=true\n"
                            "X-GNOME-Autostart-enabled=true\n",
                            -1, NULL))
    g_warning ("Could not write %s", path);
}

/* ---- the text: Settings > Message text size and corners, the system's Font size, Bold text and font ---- */

static void
on_text_changed (void)
{
  app.text_scale = vg_text_size_scale (vg_text_size_from_scale (g_settings_get_double (app.settings, "text-scale")));
  app.corners = g_settings_get_int (app.settings, "message-corners");
  app.text_layouts++;
  /* the chats' messages laid out again where they show, and the rest when they next do */
  vg_message_view_text_changed ();
  vg_bubble_text_changed ();
}

static void
on_background_changed (GSettings *settings, const char *key, gpointer data)
{
  update_hold ();
  vg_app_update_autostart ();
}

/* ---- the start ---- */

static void
on_keep_changed (GSettings *settings, const char *key, gpointer data)
{
  if (app.history)
    vg_history_set_keep (app.history, g_settings_get_boolean (app.settings, "keep-deleted"),
                         g_settings_get_boolean (app.settings, "keep-edits"));
}

static char *
dir_from (const char *env, const char *base)
{
  const char *value = g_getenv (env);

  return value && *value ? g_strdup (value) : g_build_filename (base, "vibeos-vibegram", NULL);
}

void
vg_app_setup (GtkApplication *application)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *history = NULL, *lock = NULL;
  const char *tdjson = g_getenv ("VIBEGRAM_TDJSON");

  app.app = application;
  /* Telegram's colours (@tg_* in the stylesheets) and its metrics (tg.css), under VibeGram's own sheet */
  if (gdk_display_get_default ())
    vg_tg_theme_init ();
  app.settings = g_settings_new ("vibeos.VibeGram");
  app.fake = g_strcmp0 (g_getenv ("VIBEGRAM_FAKE"), "1") == 0;
  if (vg_draw_set_flags (g_getenv ("VIBEGRAM_DRAW")))
    g_message ("Drawing without: %s", g_getenv ("VIBEGRAM_DRAW"));
  app.has_credentials = VG_API_ID != 0 && *VG_API_HASH;
  app.data_dir = dir_from ("VIBEGRAM_DATA_DIR", g_get_user_data_dir ());
  app.cache_dir = dir_from ("VIBEGRAM_CACHE_DIR", g_get_user_cache_dir ());
  if (app.fake)
    {
      /* the fake account's own folders: never the real one's */
      char *data = g_build_filename (app.data_dir, "fake", NULL), *cache = g_build_filename (app.cache_dir, "fake", NULL);

      g_free (app.data_dir);
      g_free (app.cache_dir);
      app.data_dir = data;
      app.cache_dir = cache;
      if (!tdjson || !*tdjson)
        tdjson = VG_FAKE_TDJSON_PATH;
      if (!g_getenv ("VIBEGRAM_FAKE_DIR"))
        {
          g_autofree char *files = g_build_filename (app.cache_dir, "fake-files", NULL);

          g_setenv ("VIBEGRAM_FAKE_DIR", files, TRUE);
        }
    }
  g_mkdir_with_parents (app.data_dir, 0700);
  g_mkdir_with_parents (app.cache_dir, 0700);

  app.td = vg_td_new (tdjson && *tdjson ? tdjson : NULL, &error);
  if (!app.td)
    {
      app.td_error = g_strdup_printf (_("Its messaging library could not be loaded: %s"), error->message);
      g_warning ("%s", app.td_error);
      g_clear_error (&error);
    }
  app.store = app.td ? vg_store_new (app.td) : g_object_new (VG_TYPE_STORE, NULL);
  /* calls: their updates come through the store, before TDLib starts */
  if (app.td)
    vg_calls_init (app.td, app.store);
  app.media = vg_media_new (app.store);
  history = g_build_filename (app.data_dir, "history.sqlite", NULL);
  app.history = vg_history_open (history, &error);
  if (!app.history)
    {
      g_warning ("The local history could not be opened: %s", error->message);
      g_clear_error (&error);
    }
  else
    {
      on_keep_changed (NULL, NULL, NULL);
      if (app.td)
        vg_td_set_thread_hook (app.td, vg_history_hook, app.history);
    }
  lock = g_build_filename (app.data_dir, "lock.ini", NULL);
  app.lock = vg_lock_new (lock);
  app.voice = vg_voice_new (app.store);
  /* Settings > Storage's runs: at the start once signed in, daily, and past the limit (vg_storage_get_default) */
  if (app.td)
    vg_storage_new (app.store, app.settings);
  vg_notify_init (&app);
  g_signal_connect (app.store, "auth-changed", G_CALLBACK (on_auth), NULL);
  g_signal_connect (app.settings, "changed::background", G_CALLBACK (on_background_changed), NULL);
  app.text_scale = vg_text_size_scale (vg_text_size_from_scale (g_settings_get_double (app.settings, "text-scale")));
  app.corners = g_settings_get_int (app.settings, "message-corners");
  app.text_layouts = 1;
  g_signal_connect_swapped (app.settings, "changed::text-scale", G_CALLBACK (on_text_changed), NULL);
  g_signal_connect_swapped (app.settings, "changed::message-corners", G_CALLBACK (on_text_changed), NULL);
  g_signal_connect_swapped (vibeos_text_get_default (), "changed", G_CALLBACK (on_text_changed), NULL);
  g_signal_connect (app.settings, "changed::keep-deleted", G_CALLBACK (on_keep_changed), NULL);
  g_signal_connect (app.settings, "changed::keep-edits", G_CALLBACK (on_keep_changed), NULL);
  if (!app.fake)
    update_hold ();
  /* TDLib's thread: the hook and the handlers are in place */
  if (app.td)
    vg_td_start (app.td);
}

void
vg_app_shutdown (void)
{
  quitting = TRUE;
  if (app.voice)
    vg_voice_stop (app.voice);
  vg_calls_shutdown ();
  if (app.td)
    vg_td_close (app.td);
  if (app.history)
    {
      vg_history_prune (app.history);
      vg_history_close (app.history);
      app.history = NULL;
    }
}
