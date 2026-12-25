/* A swipe to the left on a chat (SPEC A1 §4: DialogsActivity's SwipeController, DialogCell's drawing), in the app on
 * a headless weston (run-ui.sh) on the fake TDLib:
 *   unset, with folders: Change Folder, so the rows never swipe (the list swipes between the folders);
 *   Archive: on All Chats a row goes out, into the archive, with "Chat archived." and Undo, which brings it back;
 *   Pin and Mute: the row comes back, then it is pinned, muted; not as far as 0.45 of the width: nothing;
 *   in the archive: Unarchive, whatever the setting.
 * And the header's snap: a list left with the search field part scrolled away scrolls back to show it (less than
 * half gone) or on to hide it.
 * The shots (VIBEGRAM_TEST_SHOTS) are a row held half way with Archive under it, and Unarchive in the archive. */
#include "vg-app.h"
#include "vg-chat-row.h"
#include "vg-pages.h"
#include "vg-window.h"

#include <glib/gstdio.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

static GtkWidget *window;
static guint warnings;

static GLogWriterOutput
log_writer (GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
  const char *message = "";

  for (gsize i = 0; i < n_fields; i++)
    if (g_str_equal (fields[i].key, "MESSAGE") && fields[i].length < 0)
      message = fields[i].value;
  if ((level & G_LOG_LEVEL_WARNING) && gtk_get_minor_version () < 20 && strstr (message, "Unknown @ rule"))
    return G_LOG_WRITER_HANDLED;
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    warnings++;
  return g_log_writer_default (level, fields, n_fields, data);
}

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
step (const char *what)
{
  gint64 end = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;

  while (vg_window_step (window, what, NULL, NULL) == 0)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (50);
    }
  pump (150);
}

#define WAIT_FOR(cond, seconds)                                                                                       \
  G_STMT_START {                                                                                                      \
    gint64 wait_end = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;                                           \
    while (!(cond))                                                                                                   \
      {                                                                                                               \
        if (g_get_monotonic_time () > wait_end)                                                                       \
          g_error ("%s:%d: still not so after %d s: %s", __FILE__, __LINE__, (int) (seconds), #cond);              \
        pump (20);                                                                                                    \
      }                                                                                                               \
  } G_STMT_END

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  if (!dir || !*dir)
    return;
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("row-swipe-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("row-swipe: %s\n", path);
}

/* ---- the widgets ---- */

/* the row moved by a swipe, or NULL */
static VgChatRow *
swiped_row (GtkWidget *widget)
{
  if (VG_IS_CHAT_ROW (widget) && gtk_widget_get_mapped (widget) && vg_chat_row_get_swipe (VG_CHAT_ROW (widget)) < 0)
    return VG_CHAT_ROW (widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      VgChatRow *found = swiped_row (child);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_label (GtkWidget *widget, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) && g_strcmp0 (gtk_label_get_text (GTK_LABEL (widget)), text) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_label (child, text);

      if (found)
        return found;
    }
  return NULL;
}

static void
set_action (const char *action)
{
  g_settings_set_string (vg_app ()->settings, "chat-swipe-action", action);
}

static VgChat *
chat (gint64 id)
{
  return vg_store_get_chat (vg_app ()->store, id);
}

static gboolean
in_list (gint64 id, int list)
{
  VgChat *c = chat (id);

  return c && vg_chat_get_position (c, list) != NULL;
}

static gboolean
pinned (gint64 id)
{
  const VgPosition *pos = chat (id) ? vg_chat_get_position (chat (id), VG_LIST_MAIN) : NULL;

  return pos && pos->pinned;
}

/* row N held DX across: the chat under it */
static gint64
hold (int n, int dx)
{
  g_autofree char *arg = g_strdup_printf ("list:rowswipe:%d:%d:hold", n, dx);
  VgChatRow *row;

  step (arg);
  pump (400);
  row = swiped_row (window);
  g_assert_nonnull (row);
  g_assert_nonnull (vg_chat_row_get_chat (row));
  return vg_chat_row_get_chat (row)->id;
}

static void
lift (void)
{
  step ("list:rowswipeend");
  pump (500);
}

/* ---- the checks ---- */

static void
check_folders (void)
{
  /* unset with folders: the rows stay */
  set_action ("default");
  step ("list:rowswipe:3:-300:hold");
  pump (300);
  g_assert_null (swiped_row (window));
}

static void
check_archive (void)
{
  gint64 id;

  set_action ("archive");
  id = hold (3, -200);
  g_assert_true (in_list (id, VG_LIST_MAIN));
  shot ("archive");
  lift ();
  WAIT_FOR (in_list (id, VG_LIST_ARCHIVE) && !in_list (id, VG_LIST_MAIN), 10);
  WAIT_FOR (find_label (window, "Chat archived.") != NULL, 5);
  /* Undo (the snackbar's text button): back where it was */
  {
    GtkWidget *undo = find_label (window, "Undo");

    g_assert_nonnull (undo);
    g_signal_emit_by_name (gtk_widget_get_ancestor (undo, VIBEOS_TYPE_PRESSABLE), "clicked");
  }
  WAIT_FOR (in_list (id, VG_LIST_MAIN) && !in_list (id, VG_LIST_ARCHIVE), 10);
  pump (600);
}

static void
check_pin_and_mute (void)
{
  gint64 id;
  gboolean muted;

  set_action ("pin");
  id = hold (5, -300);
  g_assert_false (pinned (id));
  lift ();
  WAIT_FOR (pinned (id), 10);
  /* back in place */
  WAIT_FOR (swiped_row (window) == NULL, 5);

  /* not far enough: nothing */
  set_action ("mute");
  id = hold (6, -80);
  muted = vg_chat_is_muted (chat (id));
  lift ();
  pump (800);
  g_assert_true (vg_chat_is_muted (chat (id)) == muted);
  WAIT_FOR (swiped_row (window) == NULL, 5);

  id = hold (6, -300);
  lift ();
  WAIT_FOR (vg_chat_is_muted (chat (id)) != muted, 10);
}

static void
check_unarchive (void)
{
  gint64 id;

  /* whatever the setting: Unarchive */
  set_action ("pin");
  step ("archive");
  pump (1500);
  id = hold (0, -200);
  g_assert_true (in_list (id, VG_LIST_ARCHIVE));
  shot ("unarchive");
  lift ();
  WAIT_FOR (in_list (id, VG_LIST_MAIN) && !in_list (id, VG_LIST_ARCHIVE), 10);
  step ("back");
  pump (800);
}

static double
list_offset (void)
{
  GtkWidget *list = vg_window_get_list_page (window);
  GtkWidget *scroller = list ? vg_chat_list_page_get_scroller (list) : NULL;

  g_assert_nonnull (scroller);
  return gtk_adjustment_get_value (spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (scroller)));
}

static void
check_snap (void)
{
  step ("list:scrollto:20");
  WAIT_FOR (list_offset () < 0.5, 5);
  step ("list:scrollto:30");
  WAIT_FOR (fabs (list_offset () - 48) < 0.5, 5);
  /* past the field: left where it is */
  step ("list:scrollto:200");
  pump (600);
  g_assert_cmpfloat (fabs (list_offset () - 200), <, 0.5);
  step ("list:scrollto:0");
  pump (400);
}

static void
on_activate (GApplication *app, gpointer data)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");

  app = gtk_application_new ("vibeos.VibeGramRowSwipeTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  g_settings_set_boolean (vg_app ()->settings, "archive-hint-shown", TRUE);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1500);

  check_snap ();
  check_folders ();
  check_archive ();
  check_pin_and_mute ();
  check_unarchive ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
