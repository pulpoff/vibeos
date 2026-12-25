/* vg-window: VibeGram's window (vg-window.h).
 *
 * Its pages: signing in while the account is not ready; then the chat list and the chat open, side by side on a
 * window at least 840 dp wide, one over the other below that. The settings and the PIN pad open over everything.
 *
 * VIBEGRAM_START in the environment walks it through screens, for the tests and the pictures (vg_window_step). */
#include "vg-window.h"

#include "vg-about.h"
#include "vg-archive.h"
#include "vg-emoji-panel.h"
#include "vg-folders.h"
#include "vg-attach.h"
#include "vg-bubble.h"
#include "vg-chat-row.h"
#include "vg-draw.h"
#include "vg-warm.h"
#include "vg-forward.h"
#include "vg-frames.h"
#include "vg-main-tabs.h"
#include "vg-notify.h"
#include "vg-pages.h"
#include "vg-text-size.h"
#include "vg-ui.h"
#include "vg-viewer.h"
#include "vg-tg-item-options.h"
#include "vg-tg-wallpaper.h"

#include <glib/gi18n.h>
#include <stdlib.h>
#include <vibeos.h>

#define SPLIT_WIDTH 840

typedef struct {
  GtkWidget  *window, *root_stack, *mode, *list_detail, *main_tabs, *list_page, *login, *snackbar;
  gint64      open_chat;
  GtkWidget  *chat_page;
  char      **steps;
  guint       step;
  guint       step_id;
  guint       relock_id;
  /* a picture asked for (the shot step) while the window's last frame is out of date: taken right after the next is
   * drawn, when it is not (a video playing invalidates it between frames) */
  char       *shot_path;
  int         shot_result;   /* 0 while waiting, else save_shot's */
  gulong      shot_id;
  GdkFrameClock *shot_clock;  /* held weakly */
} Win;

static Win *
win_of (GtkWidget *widget)
{
  GtkRoot *root = gtk_widget_get_root (widget);

  return root ? g_object_get_data (G_OBJECT (root), "vg-win") : NULL;
}

static void update_shown (Win *win);

/* ---- the ⋮ menu's last items ---- */

/* Settings and About end every screen's menu (vg-about.c); there is no Exit. Running in the background, closing the
 * window leaves the app running for its notifications; with Settings > Run in the background off, closing the window
 * ends it */
void
vg_window_menu_common (GtkWidget *from, gpointer menu)
{
  vg_about_menu_append (menu, from);
}

/* ---- the pages over everything ---- */

static void
push_page (GtkWidget *window, GtkWidget *page)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");

  vibeos_page_stack_push (VIBEOS_PAGE_STACK (win->root_stack), page);
}

static GtkWidget *
list_stack (Win *win)
{
  return win->list_detail ? GTK_WIDGET (vibeos_list_detail_get_list_stack (VIBEOS_LIST_DETAIL (win->list_detail)))
                          : NULL;
}

/* the chat list on top of the list's side: the main one (under the main tabs) or the archive's */
static GtkWidget *
top_list_page (Win *win)
{
  GtkWidget *top = win->list_detail ? vibeos_page_stack_get_top (VIBEOS_PAGE_STACK (list_stack (win))) : NULL;

  return top && top == win->main_tabs ? win->list_page : top;
}

static void
pop_page (GtkWidget *window, GtkWidget *from)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");
  VibeosListDetail *ld = win->list_detail ? VIBEOS_LIST_DETAIL (win->list_detail) : NULL;

  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->root_stack)) > 1 &&
      !(ld && gtk_widget_is_ancestor (from, win->list_detail)))
    vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->root_stack));
  else if (ld && (gtk_widget_is_ancestor (from, GTK_WIDGET (vibeos_list_detail_get_detail_stack (ld))) ||
                  gtk_widget_is_ancestor (from, vibeos_list_detail_get_detail_pane (ld))))
    vibeos_list_detail_back (ld);
  else if (ld && gtk_widget_is_ancestor (from, list_stack (win)) &&
           vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (list_stack (win))) > 1)
    vibeos_page_stack_pop (VIBEOS_PAGE_STACK (list_stack (win)));
}

static gboolean
back (Win *win)
{
  GtkWidget *list = top_list_page (win);
  GtkOverlay *overlay = vibeos_window_get_overlay (win->window);

  /* an alert or a sheet over everything goes first (Settings' choices, the archive's How does it work?); VibeGram's
   * alerts can all be dismissed, as Escape dismisses them */
  for (GtkWidget *child = overlay ? gtk_widget_get_last_child (GTK_WIDGET (overlay)) : NULL; child;
       child = gtk_widget_get_prev_sibling (child))
    if (VIBEOS_IS_DIALOG (child) && gtk_widget_get_mapped (child) && !g_object_get_data (G_OBJECT (child), "vg-backed"))
      {
        /* (marked: it stays a moment as it fades out, and the next back is for what is under it) */
        g_object_set_data (G_OBJECT (child), "vg-backed", GINT_TO_POINTER (1));
        vibeos_dialog_respond (VIBEOS_DIALOG (child), VIBEOS_RESPONSE_CANCEL);
        return TRUE;
      }
    else if (VIBEOS_IS_SHEET (child) && gtk_widget_get_mapped (child))
      {
        vibeos_sheet_close (VIBEOS_SHEET (child));
        return TRUE;
      }
  /* a chat's emoji panel, in the keyboard's place: back closes it, as Android's closes the keyboard */
  if (vg_emoji_panel_back (GTK_WIDGET (win->window)))
    return TRUE;
  if (list && vg_chat_list_page_back (list))
    return TRUE;
  /* then a page's search (Contacts') */
  for (GtkWidget *child = overlay ? gtk_widget_get_last_child (GTK_WIDGET (overlay)) : NULL; child;
       child = gtk_widget_get_prev_sibling (child))
    if (VIBEOS_IS_SEARCH_VIEW (child) && gtk_widget_get_mapped (child))
      {
        vibeos_search_view_close (VIBEOS_SEARCH_VIEW (child));
        return TRUE;
      }
  if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (win->root_stack)) > 1)
    {
      /* unless the page asks first (a folder's editor with changes: vg_ui_page_set_back) */
      if (!vg_ui_page_back (vibeos_page_stack_get_top (VIBEOS_PAGE_STACK (win->root_stack))))
        vibeos_page_stack_pop (VIBEOS_PAGE_STACK (win->root_stack));
      return TRUE;
    }
  if (win->list_detail)
    {
      if (vibeos_list_detail_back (VIBEOS_LIST_DETAIL (win->list_detail)))
        return TRUE;
      if (vibeos_page_stack_get_depth (VIBEOS_PAGE_STACK (list_stack (win))) > 1)
        {
          vibeos_page_stack_pop (VIBEOS_PAGE_STACK (list_stack (win)));
          return TRUE;
        }
      /* Telegram's: from another tab back to Chats, then out */
      if (win->main_tabs && vg_main_tabs_back (win->main_tabs))
        return TRUE;
    }
  gtk_window_close (GTK_WINDOW (win->window));
  return TRUE;
}

static gboolean
on_back_key (GtkWidget *widget, GVariant *args, gpointer data)
{
  return back (data);
}

/* ---- chats ---- */

static gboolean
is_split (Win *win)
{
  return win->list_detail && vibeos_list_detail_is_split (VIBEOS_LIST_DETAIL (win->list_detail));
}

static void
mark_current (Win *win)
{
  vg_chat_row_set_current (is_split (win) ? win->open_chat : 0);
}

static void
show_chat (Win *win, gint64 chat_id, gint64 message, GtkWidget *row)
{
  VibeosListDetail *ld;
  GtkWidget *page;

  if (!win->list_detail)
    return;
  ld = VIBEOS_LIST_DETAIL (win->list_detail);
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->root_stack));
  if (win->open_chat == chat_id && win->chat_page && !message && vibeos_list_detail_has_detail (ld))
    return;
  page = vg_chat_page_new (chat_id, message);
  if (!page)
    return;
  if (!is_split (win) && vibeos_list_detail_has_detail (ld))
    vibeos_list_detail_close_detail (ld);
  win->open_chat = chat_id;
  g_set_weak_pointer (&win->chat_page, page);
  if (row && !is_split (win))
    vibeos_list_detail_show_from (ld, page, row);
  else
    vibeos_list_detail_show (ld, page);
  mark_current (win);
  update_shown (win);
  vg_notify_chat_shown (chat_id);
}

typedef struct {
  GWeakRef window;
  gint64   chat, message;
} Opening;

static void
opening_free (gpointer data)
{
  Opening *o = data;

  g_weak_ref_clear (&o->window);
  g_free (o);
}

static void
on_pin_given (gboolean ok, gpointer data)
{
  Opening *o = data;
  g_autoptr (GtkWidget) window = g_weak_ref_get (&o->window);

  if (ok && window)
    show_chat (g_object_get_data (G_OBJECT (window), "vg-win"), o->chat, o->message, NULL);
}

static void
open_chat (Win *win, gint64 chat_id, gint64 message, GtkWidget *row)
{
  VgChat *chat = vg_store_get_chat (vg_app ()->store, chat_id);

  if (!chat)
    return;
  if (vg_lock_needs_pin (vg_app ()->lock, chat_id))
    {
      Opening *o = g_new0 (Opening, 1);

      g_weak_ref_init (&o->window, win->window);
      o->chat = chat_id;
      o->message = message;
      vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->root_stack));
      push_page (win->window, vg_lock_page_new (TRUE, chat->title, on_pin_given, o, opening_free));
      return;
    }
  show_chat (win, chat_id, message, row);
}

void
vg_window_open_chat (GtkWidget *from, gint64 chat_id, gint64 message, GtkWidget *row)
{
  Win *win = win_of (from);

  if (win)
    open_chat (win, chat_id, message, row);
}

gint64
vg_window_get_open_chat (GtkWidget *from)
{
  Win *win = win_of (from);

  return win ? win->open_chat : 0;
}

/* signed in, Settings is a tab: everything over the main tabs closed, and the tab chosen */
static GtkWidget *
show_settings_tab (Win *win)
{
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->root_stack));
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (list_stack (win)));
  if (!is_split (win))
    vibeos_list_detail_back (VIBEOS_LIST_DETAIL (win->list_detail));
  vg_main_tabs_select (win->main_tabs, VG_MAIN_TAB_SETTINGS, TRUE);
  return vg_main_tabs_get_page (win->main_tabs, VG_MAIN_TAB_SETTINGS);
}

void
vg_window_open_chat_alone (GtkWidget *from, gint64 chat_id)
{
  Win *win = win_of (from);

  if (!win)
    return;
  vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->root_stack));
  open_chat (win, chat_id, 0, NULL);
}

void
vg_window_open_settings (GtkWidget *from)
{
  Win *win = win_of (from);

  if (win && win->main_tabs)
    show_settings_tab (win);
  else if (win)
    push_page (win->window, vg_settings_page_new ());
}

void
vg_window_open_archive (GtkWidget *from)
{
  Win *win = win_of (from);

  GtkWidget *page;

  if (!win || !win->list_detail)
    return;
  page = vg_chat_list_page_new (VG_LIST_ARCHIVE);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (list_stack (win)), page);
  /* How does it work? by itself the first time */
  vg_archive_opened (page, g_list_model_get_n_items (G_LIST_MODEL (vg_store_get_list (vg_app ()->store,
                                                                                       VG_LIST_ARCHIVE))) == 0);
}

static void
on_detail_closed (GtkWidget *ld, Win *win)
{
  win->open_chat = 0;
  mark_current (win);
  update_shown (win);
}

static void
on_split (GObject *ld, GParamSpec *pspec, Win *win)
{
  mark_current (win);
  update_shown (win);
}

/* the chat on screen, for the notifications; online while a window has the focus */
static void
update_shown (Win *win)
{
  gboolean active = gtk_window_is_active (GTK_WINDOW (win->window));
  GList *windows = gtk_application_get_windows (vg_app ()->app);
  gboolean any = FALSE;

  if (active)
    vg_app ()->shown_chat = win->open_chat;
  else if (vg_app ()->shown_chat == win->open_chat)
    vg_app ()->shown_chat = 0;
  for (GList *l = windows; l; l = l->next)
    any |= gtk_window_is_active (l->data);
  vg_app_update_online (any);
}

/* ---- the lock: locked chats close again a while after the window lost the focus ---- */

static gboolean
relock (gpointer data)
{
  Win *win = data;

  win->relock_id = 0;
  vg_lock_relock (vg_app ()->lock, 0);
  return G_SOURCE_REMOVE;
}

static void
on_active (GtkWindow *window, GParamSpec *pspec, Win *win)
{
  update_shown (win);
  g_clear_handle_id (&win->relock_id, g_source_remove);
  if (!gtk_window_is_active (window) && vg_lock_has_pin (vg_app ()->lock))
    win->relock_id = g_timeout_add_seconds (MAX (1, g_settings_get_int (vg_app ()->settings, "lock-after")), relock,
                                            win);
  if (gtk_window_is_active (window) && win->open_chat)
    vg_notify_chat_shown (win->open_chat);
}

static void
on_lock_changed (VgLock *lock, Win *win)
{
  /* the chat open was locked again (or just now): closed, its messages off the screen */
  if (win->open_chat && vg_lock_needs_pin (lock, win->open_chat) && win->list_detail)
    vibeos_list_detail_close_detail (VIBEOS_LIST_DETAIL (win->list_detail));
}

/* ---- signing in, or the chats ---- */

static void
build_main (Win *win)
{
  GtkWidget *placeholder;

  win->list_detail = vibeos_list_detail_new ();
  vibeos_list_detail_set_min_split_width (VIBEOS_LIST_DETAIL (win->list_detail), SPLIT_WIDTH);
  win->list_page = vg_chat_list_page_new (VG_LIST_MAIN);
  win->main_tabs = vg_main_tabs_new (win->list_page);
  vibeos_list_detail_set_list (VIBEOS_LIST_DETAIL (win->list_detail), win->main_tabs);
  /* in a scrolled window, which can be as narrow as anything: one pane lays the placeholder out at no width */
  placeholder = gtk_scrolled_window_new ();
  gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (placeholder), GTK_POLICY_EXTERNAL, GTK_POLICY_EXTERNAL);
  gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (placeholder),
                                 vg_ui_empty_state ("vg-chats-symbolic", _("No chat chosen"),
                                                    _("Choose a chat to read it here.")));
  vibeos_list_detail_set_placeholder (VIBEOS_LIST_DETAIL (win->list_detail), placeholder);
  g_signal_connect (win->list_detail, "detail-closed", G_CALLBACK (on_detail_closed), win);
  g_signal_connect (win->list_detail, "notify::split", G_CALLBACK (on_split), win);
  gtk_stack_add_named (GTK_STACK (win->mode), win->list_detail, "main");
}

static void
drop_main (Win *win)
{
  if (!win->list_detail)
    return;
  win->open_chat = 0;
  vg_chat_row_set_current (0);
  gtk_stack_remove (GTK_STACK (win->mode), win->list_detail);
  win->list_detail = NULL;
  win->main_tabs = NULL;
  win->list_page = NULL;
}

static void
update_mode (Win *win)
{
  const char *auth = vg_store_get_auth (vg_app ()->store);
  gboolean ready = g_str_equal (auth, "authorizationStateReady");
  gboolean signing_in = g_str_has_prefix (auth, "authorizationStateWait") &&
                        !g_str_equal (auth, "authorizationStateWaitTdlibParameters");

  if (ready && (vg_app ()->has_credentials || vg_app ()->fake))
    {
      if (!win->list_detail)
        build_main (win);
      gtk_stack_set_visible_child (GTK_STACK (win->mode), win->list_detail);
      return;
    }
  if (win->list_detail && !ready)
    {
      vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->root_stack));
      drop_main (win);
    }
  if (signing_in || vg_app ()->td_error || (!vg_app ()->has_credentials && !vg_app ()->fake))
    {
      if (!win->login)
        {
          win->login = vg_login_new ();
          gtk_stack_add_named (GTK_STACK (win->mode), win->login, "login");
        }
      gtk_stack_set_visible_child (GTK_STACK (win->mode), win->login);
    }
  else
    gtk_stack_set_visible_child_name (GTK_STACK (win->mode), "wait");
}

static void
on_auth (VgStore *store, Win *win)
{
  update_mode (win);
}

/* ---- VIBEGRAM_START: screens walked to, ';' between the steps ---- */

static gboolean run_steps (gpointer data);

static void
next_step (gpointer data)
{
  Win *win = data;

  if (!win->step_id)
    win->step_id = g_timeout_add (300, run_steps, win);
}

/* 1: saved; 0: the window has no frame drawn to read yet (a moment after it changed), again later; -1: failed */
static int
save_shot (Win *win, const char *path)
{
  int w = gtk_widget_get_width (win->window), h = gtk_widget_get_height (win->window);
  double scale = gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (win->window)));
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (win->window);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  GskRenderNode *node;
  g_autoptr (GdkTexture) texture = NULL;
  g_autoptr (GBytes) bytes = NULL;
  g_autoptr (GError) error = NULL;

  gtk_snapshot_scale (snapshot, scale, scale);
  gdk_paintable_snapshot (paintable, snapshot, w, h);
  node = gtk_snapshot_free_to_node (snapshot);
  if (!node)
    return 0;
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (win->window)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, round (w * scale), round (h * scale)));
  gsk_render_node_unref (node);
  if (!texture)
    {
      g_warning ("Could not draw the window (%dx%d) for a picture", w, h);
      return -1;
    }
  bytes = gdk_texture_save_to_png_bytes (texture);
  if (!bytes || !g_file_set_contents (path, g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes), &error))
    {
      g_warning ("Could not save the window's picture (%dx%d, %s): %s", gdk_texture_get_width (texture),
                 gdk_texture_get_height (texture), bytes ? "encoded" : "not encoded",
                 error ? error->message : "no PNG");
      return -1;
    }
  return 1;
}

static void
on_shot_painted (GdkFrameClock *clock, Win *win)
{
  win->shot_result = save_shot (win, win->shot_path);
  if (win->shot_result != 0)
    {
      g_clear_signal_handler (&win->shot_id, clock);
      g_clear_weak_pointer (&win->shot_clock);
    }
}

/* save_shot, waiting for a drawn frame: 0 until it is taken */
static int
take_shot (Win *win, const char *path)
{
  GdkFrameClock *clock = gtk_widget_get_frame_clock (win->window);
  int result;

  if (win->shot_path && g_str_equal (win->shot_path, path))
    {
      if (win->shot_result == 0)
        return 0;
      result = win->shot_result;
      g_clear_pointer (&win->shot_path, g_free);
      return result;
    }
  result = save_shot (win, path);
  if (result != 0 || !clock)
    return result;
  g_free (win->shot_path);
  win->shot_path = g_strdup (path);
  win->shot_result = 0;
  if (!win->shot_id)
    {
      win->shot_id = g_signal_connect (clock, "after-paint", G_CALLBACK (on_shot_painted), win);
      g_set_weak_pointer (&win->shot_clock, clock);
    }
  gtk_widget_queue_draw (win->window);
  return 0;
}

/* the window's render nodes now, at the screen's scale (so a renderer given them draws as many pixels as the screen
 * has), written for gtk4-rendernode-tool: what the GPU is given in a frame, to time it with each renderer */
static gboolean
save_nodes (Win *win, const char *path)
{
  int w = gtk_widget_get_width (win->window), h = gtk_widget_get_height (win->window);
  double scale = gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (win->window)));
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (win->window);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  GskRenderNode *node;
  g_autoptr (GError) error = NULL;
  gboolean saved;

  gtk_snapshot_scale (snapshot, scale, scale);
  gdk_paintable_snapshot (paintable, snapshot, w, h);
  node = gtk_snapshot_free_to_node (snapshot);
  if (!node)
    return FALSE;
  saved = gsk_render_node_write_to_file (node, path, &error);
  if (!saved)
    g_warning ("%s", error->message);
  gsk_render_node_unref (node);
  return saved;
}

static void
close_window (gpointer window)
{
  gtk_window_close (GTK_WINDOW (window));
  g_object_unref (window);
}

GtkWidget *
vg_window_get_list_page (GtkWidget *window)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");

  return win ? top_list_page (win) : NULL;
}

GtkWidget *
vg_window_get_top_page (GtkWidget *window)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");

  return win && win->root_stack ? vibeos_page_stack_get_top (VIBEOS_PAGE_STACK (win->root_stack)) : NULL;
}

GtkWidget *
vg_window_get_chat_page (GtkWidget *window)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");

  return win ? win->chat_page : NULL;
}

int
vg_window_step (GtkWidget *window, const char *step, VgFramesDone done, gpointer data)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");
  g_auto (GStrv) parts = g_strsplit (step, ":", 2);
  const char *what = parts[0], *arg = parts[1] ? parts[1] : "";

  if (g_str_equal (what, "ready"))
    {
      /* signed in, and chats in the list */
      VgChatList *list = vg_store_get_list (vg_app ()->store, VG_LIST_MAIN);

      return win->list_detail && g_list_model_get_n_items (G_LIST_MODEL (list)) > 0 ? 1 : 0;
    }
  if (g_str_equal (what, "login"))
    {
      if (!win->login || gtk_stack_get_visible_child (GTK_STACK (win->mode)) != win->login)
        return 0;
      vg_login_start (win->login, arg);
    }
  else if (g_str_equal (what, "chat"))
    {
      /* the Nth chat of the main list, or chat:id=ID[@MESSAGE] */
      if (g_str_has_prefix (arg, "id="))
        {
          const char *at = strchr (arg, '@');

          open_chat (win, g_ascii_strtoll (arg + 3, NULL, 10), at ? g_ascii_strtoll (at + 1, NULL, 10) : 0, NULL);
        }
      else
        {
          g_autoptr (VgChat) chat = g_list_model_get_item (G_LIST_MODEL (vg_store_get_list (vg_app ()->store,
                                                                                            VG_LIST_MAIN)),
                                                           atoi (arg));

          if (chat)
            open_chat (win, chat->id, 0, NULL);
        }
    }
  else if (g_str_equal (what, "list") && top_list_page (win))
    vg_chat_list_page_start (top_list_page (win), arg);
  else if (g_str_equal (what, "chatpage") && win->chat_page)
    vg_chat_page_start (win->chat_page, arg);
  else if (g_str_equal (what, "archive") && win->list_detail)
    vg_window_open_archive (win->list_page);
  else if (g_str_equal (what, "settings"))
    {
      GtkWidget *page = win->main_tabs ? show_settings_tab (win) : vg_settings_page_new ();

      if (!win->main_tabs)
        push_page (win->window, page);
      if (*arg)
        vg_settings_page_open (page, arg);
    }
  else if (g_str_equal (what, "profile") && win->main_tabs)
    {
      /* profile[:STEP]: the Profile tab over everything closed (vg_profile_page_start) */
      GtkWidget *page;

      vibeos_page_stack_pop_to_root (VIBEOS_PAGE_STACK (win->root_stack));
      vg_main_tabs_select (win->main_tabs, VG_MAIN_TAB_PROFILE, FALSE);
      page = vg_main_tabs_get_page (win->main_tabs, VG_MAIN_TAB_PROFILE);
      if (*arg && !vg_profile_page_start (page, arg))
        return 0;
    }
  else if (g_str_equal (what, "back"))
    back (win);
  else if (g_str_equal (what, "maintab") && win->main_tabs)   /* maintab:N, the bottom bar's */
    vg_main_tabs_select (win->main_tabs, atoi (arg), FALSE);
  else if (g_str_equal (what, "viewer"))
    {
      /* viewer:next|prev|zoom|play|pause|seek:S|fullscreen|chrome, on the viewer open */
      if (!vg_viewer_step (win->window, arg))
        return 0;
    }
  else if (g_str_equal (what, "attach"))
    {
      /* attach:select:N|caption:TEXT|send|close, on the gallery or the picked files' sheet open */
      if (!vg_attach_step (win->window, arg))
        return 0;
    }
  else if (g_str_equal (what, "info"))
    {
      /* info:STEP, on a chat's info page on top (vg_chat_info_page_start) */
      if (!vg_chat_info_page_start (vg_window_get_top_page (win->window), arg))
        return 0;
    }
  else if (g_str_equal (what, "folders"))
    {
      /* folders:STEP, on Chat Folders' page on top, its editor or its picker (vg_folders_step) */
      if (!vg_folders_step (win->window, arg))
        return 0;
    }
  else if (g_str_equal (what, "forward"))
    {
      /* forward:search:TEXT|chat:ID, on the forward sheet open */
      if (!vg_forward_step (win->window, arg))
        return 0;
    }
  else if (g_str_equal (what, "loginmenu"))
    {
      if (!win->login || gtk_stack_get_visible_child (GTK_STACK (win->mode)) != win->login)
        return 0;
      vg_login_start (win->login, "menu");
    }
  else if (g_str_equal (what, "dismiss"))
    {
      /* the menu or the sheet over the window, closed as a tap outside it closes it */
      GtkOverlay *overlay = vibeos_window_get_overlay (win->window);
      GtkWidget *child = overlay ? gtk_widget_get_last_child (GTK_WIDGET (overlay)) : NULL;

      for (; child; child = gtk_widget_get_prev_sibling (child))
        if (VIBEOS_IS_MENU (child) || VG_IS_TG_ITEM_OPTIONS (child))
          {
            gtk_overlay_remove_overlay (overlay, child);
            break;
          }
        else if (VIBEOS_IS_SHEET (child))
          {
            vibeos_sheet_close (VIBEOS_SHEET (child));
            break;
          }
    }
  else if (g_str_equal (what, "about"))
    vg_about_present (win->window);
  else if (g_str_equal (what, "theme"))
    g_settings_set_string (vg_app ()->settings, "theme", arg);
  else if (g_str_equal (what, "text-size"))     /* text-size:SIZE, Telegram's 12..30 */
    g_settings_set_double (vg_app ()->settings, "text-scale", vg_text_size_scale (atoi (arg)));
  else if (g_str_equal (what, "corners"))       /* corners:RADIUS, 0..17 */
    g_settings_set_int (vg_app ()->settings, "message-corners", CLAMP (atoi (arg), 0, VG_CORNERS_MAX));
  else if (g_str_equal (what, "shot"))
    {
      int saved = take_shot (win, arg);

      if (saved == 0)
        return 0;
      if (saved < 0)
        g_warning ("Could not save a picture to %s", arg);
    }
  else if (g_str_equal (what, "nodes"))
    {
      if (!save_nodes (win, arg))
        g_warning ("Could not save the render nodes to %s", arg);
    }
  else if (g_str_equal (what, "bench"))
    {
      vg_frames_bench (win->window, *arg ? atoi (arg) : 15, done, data);
      return -1;
    }
  else if (g_str_equal (what, "draw"))
    {
      /* draw:no-pictures,no-text,... (VIBEGRAM_DRAW), or draw: for all of it */
      vg_draw_set_flags (arg);
      vg_bubble_redraw_all ();
      gtk_widget_queue_draw (win->window);
    }
  else if (g_str_equal (what, "scroll"))
    {
      /* scroll:list|chat[:SECONDS[:SPEED]] (px a second; up in a chat, from its end) */
      g_auto (GStrv) a = g_strsplit (arg, ":", 3);
      gboolean chat = g_str_equal (a[0], "chat");
      GtkWidget *scroller = chat ? (win->chat_page ? vg_chat_page_get_scroller (win->chat_page) : NULL)
                                 : (top_list_page (win) ? vg_chat_list_page_get_scroller (top_list_page (win)) : NULL);
      double seconds = a[1] ? g_ascii_strtod (a[1], NULL) : 10, speed = a[1] && a[2] ? g_ascii_strtod (a[2], NULL) : 3000;

      if (!scroller)
        return 1;
      vg_frames_scroll (scroller, chat ? "chat" : "list", chat ? -speed : speed, seconds, done, data);
      return -1;
    }
  else if (g_str_equal (what, "close"))
    /* as its user closes it, once this step is over: with Settings > Run in the background off the app ends, on it
     * keeps running */
    g_idle_add_once (close_window, g_object_ref (win->window));
  else if (g_str_equal (what, "quit"))
    g_application_quit (G_APPLICATION (vg_app ()->app));
  return 1;
}

static gboolean
run_steps (gpointer data)
{
  Win *win = data;
  const char *step;
  int result;

  win->step_id = 0;
  if (!win->steps || !(step = win->steps[win->step]))
    return G_SOURCE_REMOVE;
  if (g_str_has_prefix (step, "wait:"))
    {
      win->step++;
      win->step_id = g_timeout_add (atoi (step + 5), run_steps, win);
      return G_SOURCE_REMOVE;
    }
  result = vg_window_step (win->window, step, next_step, win);
  if (result == 0)
    {
      win->step_id = g_timeout_add (100, run_steps, win);
      return G_SOURCE_REMOVE;
    }
  win->step++;
  if (result > 0)
    next_step (win);
  return G_SOURCE_REMOVE;
}

/* ---- the window ---- */

static void
apply_theme (GSettings *settings, const char *key, gpointer data)
{
  g_autofree char *theme = g_settings_get_string (settings, "theme");

  vibeos_theme_set_scheme (vibeos_theme_get_default (), g_str_equal (theme, "light") ? VIBEOS_SCHEME_LIGHT
                                                        : g_str_equal (theme, "dark") ? VIBEOS_SCHEME_DARK
                                                        : VIBEOS_SCHEME_SYSTEM);
}

static void
win_free (gpointer data)
{
  Win *win = data;

  g_clear_handle_id (&win->step_id, g_source_remove);
  g_clear_handle_id (&win->relock_id, g_source_remove);
  g_signal_handlers_disconnect_by_data (vg_app ()->store, win);
  g_signal_handlers_disconnect_by_data (vg_app ()->lock, win);
  g_signal_handlers_disconnect_by_data (vg_app ()->settings, win);
  g_clear_weak_pointer (&win->chat_page);
  if (win->shot_clock)
    g_clear_signal_handler (&win->shot_id, win->shot_clock);
  g_clear_weak_pointer (&win->shot_clock);
  g_free (win->shot_path);
  g_strfreev (win->steps);
  g_free (win);
}

static void
on_destroy (GtkWidget *window, Win *win)
{
  if (vg_app ()->shown_chat == win->open_chat)
    vg_app ()->shown_chat = 0;
  g_clear_handle_id (&win->step_id, g_source_remove);
  /* the window gone: locked chats close at once */
  vg_lock_relock (vg_app ()->lock, 0);
  g_signal_handlers_disconnect_by_data (vg_app ()->store, win);
  g_signal_handlers_disconnect_by_data (vg_app ()->lock, win);
}

/* The window closed. libvibeos's list-detail holds its window while it is in it (until 0.2.6), so a closed window
 * with its content in it would stay, unseen, while the app runs on in the background: still following the sign-in,
 * and freed in the middle of that when TDLib closed. Its content goes now, with what it listens to; the window
 * follows */
static gboolean
on_close_request (GtkWindow *window, Win *win)
{
  on_destroy (GTK_WIDGET (window), win);
  g_signal_handlers_disconnect_by_data (vg_app ()->settings, win);
  g_signal_handlers_disconnect_by_func (window, on_active, win);
  g_clear_handle_id (&win->relock_id, g_source_remove);
  if (win->list_detail)
    g_signal_handlers_disconnect_by_data (win->list_detail, win);
  g_clear_weak_pointer (&win->chat_page);
  win->root_stack = win->mode = win->list_detail = win->main_tabs = win->list_page = win->login = win->snackbar = NULL;
  gtk_window_set_child (window, NULL);
  return FALSE;
}

GtkWidget *
vg_window_new (void)
{
  Win *win = g_new0 (Win, 1);
  GtkWidget *window = vibeos_window_new (vg_app ()->app), *content = gtk_overlay_new (), *wait = gtk_spinner_new ();
  GtkEventController *shortcuts = gtk_shortcut_controller_new ();
  GtkShortcutAction *action;
  const char *start = g_getenv ("VIBEGRAM_START");

  win->window = window;
  g_object_set_data_full (G_OBJECT (window), "vg-win", win, win_free);
  g_object_set_data (G_OBJECT (window), "vg-push", push_page);
  g_object_set_data (G_OBJECT (window), "vg-pop", pop_page);
  gtk_window_set_title (GTK_WINDOW (window), _("VibeGram"));
  gtk_widget_add_css_class (window, "vg-window");

  win->mode = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (win->mode), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_spinner_set_spinning (GTK_SPINNER (wait), TRUE);
  gtk_widget_set_size_request (wait, 40, 40);
  gtk_widget_set_halign (wait, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (wait, GTK_ALIGN_CENTER);
  gtk_stack_add_named (GTK_STACK (win->mode), wait, "wait");
  win->root_stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_backdrop (VIBEOS_PAGE_STACK (win->root_stack), VIBEOS_SURFACE);
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (win->root_stack), win->mode);
  gtk_overlay_set_child (GTK_OVERLAY (content), win->root_stack);
  win->snackbar = vibeos_snackbar_new ();
  gtk_overlay_add_overlay (GTK_OVERLAY (content), win->snackbar);
  g_object_set_data (G_OBJECT (window), "vg-snackbar", win->snackbar);
  vibeos_window_set_content (GTK_WINDOW (window), content);
  vg_warm_up (window, content);
  vg_tg_wallpaper_warm (window);

  action = gtk_callback_action_new (on_back_key, win, NULL);
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Escape, 0),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Left, GDK_ALT_MASK),
                                                          g_object_ref (action)));
  gtk_shortcut_controller_add_shortcut (GTK_SHORTCUT_CONTROLLER (shortcuts),
                                        gtk_shortcut_new (gtk_keyval_trigger_new (GDK_KEY_Back, 0), action));
  gtk_widget_add_controller (window, shortcuts);

  g_signal_connect (vg_app ()->settings, "changed::theme", G_CALLBACK (apply_theme), win);
  apply_theme (vg_app ()->settings, "theme", NULL);
  g_signal_connect (vg_app ()->store, "auth-changed", G_CALLBACK (on_auth), win);
  g_signal_connect (vg_app ()->lock, "changed", G_CALLBACK (on_lock_changed), win);
  g_signal_connect (window, "notify::is-active", G_CALLBACK (on_active), win);
  g_signal_connect (window, "destroy", G_CALLBACK (on_destroy), win);
  g_signal_connect (window, "close-request", G_CALLBACK (on_close_request), win);
  update_mode (win);
  if (start && *start)
    {
      win->steps = g_strsplit (start, ";", -1);
      win->step_id = g_timeout_add (500, run_steps, win);
    }
  return window;
}

void
vg_window_show_chat (GtkWidget *window, gint64 chat_id)
{
  Win *win = g_object_get_data (G_OBJECT (window), "vg-win");

  if (win->list_detail)
    open_chat (win, chat_id, 0, NULL);
}
