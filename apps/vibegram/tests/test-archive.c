/* The archive's own screens (vg-archive.h, SPEC A1 §9), in the app on a headless weston (run-ui.sh) on the fake
 * backend:
 *   the first opening of a non-empty archive: How does it work? by itself, Got it closes it, and it is not again;
 *   the archive's ⋮: Archive Settings and How does it work?, nothing else;
 *   Archive Settings: its three switches (the fake has folders) as TDLib has them, a change sent and read back;
 *   archiving new chats from unknown users without Premium (the server's option off): it stays off;
 *   the archive's row in the main list: pinned by default (SharedConfig.archiveHidden false); its long press's Hide
 *   above the list takes it up under the header and says so; pulled down a little and let go it goes back; pulled
 *   past 0.85 of itself for long enough ("Release for archive") and let go it shows; scrolled away and at rest it is
 *   hidden again, the list where it was; pulled out again, Pin in the list keeps it;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of them in DIR. */
#include "vg-app.h"
#include "vg-chat-row.h"
#include "vg-pages.h"
#include "vg-tg-item-options.h"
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
  file = g_strdup_printf ("archive-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("archive: %s\n", path);
}

/* ---- the widgets ---- */

static GtkWidget *
find_type (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_type (child, type);

      if (found)
        return found;
    }
  return NULL;
}

static guint
count_class (GtkWidget *widget, const char *name)
{
  guint n = gtk_widget_has_css_class (widget, name) && gtk_widget_get_mapped (widget);

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    n += count_class (child, name);
  return n;
}

static GtkWidget *
first_class (GtkWidget *widget, const char *name)
{
  if (gtk_widget_has_css_class (widget, name) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = first_class (child, name);

      if (found)
        return found;
    }
  return NULL;
}

static VgTgItemOptions *
open_menu (void)
{
  GtkWidget *menu = find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VG_TYPE_TG_ITEM_OPTIONS);

  return menu ? VG_TG_ITEM_OPTIONS (menu) : NULL;
}

static GtkWidget *
find_sheet (void)
{
  return find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VIBEOS_TYPE_SHEET);
}

static GtkWidget *
settings_page (void)
{
  return first_class (window, "vg-archive-settings");
}

static void
switches (GtkWidget *widget, GPtrArray *out)
{
  if (VIBEOS_IS_SWITCH (widget) && gtk_widget_get_mapped (widget))
    g_ptr_array_add (out, widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    switches (child, out);
}

static void
pressables (GtkWidget *widget, GPtrArray *out)
{
  if (VIBEOS_IS_PRESSABLE (widget))
    g_ptr_array_add (out, widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    pressables (child, out);
}

/* ---- the checks ---- */

static void
check_hint (void)
{
  GtkWidget *got_it;

  g_assert_false (g_settings_get_boolean (vg_app ()->settings, "archive-hint-shown"));
  step ("archive");
  WAIT_FOR (find_sheet () && first_class (find_sheet (), "tg-archive-help"), 10);
  g_assert_nonnull (first_class (find_sheet (), "tg-archive-help-subtitle"));
  g_assert_cmpuint (count_class (find_sheet (), "tg-archive-section"), ==, 2);
  pump (800);
  shot ("help");
  got_it = first_class (find_sheet (), "tg-archive-help-button");
  g_assert_nonnull (got_it);
  g_signal_emit_by_name (got_it, "clicked");
  WAIT_FOR (find_sheet () == NULL, 5);
  g_assert_true (g_settings_get_boolean (vg_app ()->settings, "archive-hint-shown"));
  /* not again */
  step ("back");
  pump (800);
  step ("archive");
  pump (1500);
  g_assert_null (find_sheet ());
}

static void
check_menu (void)
{
  VgTgItemOptions *menu;
  g_autoptr (GPtrArray) rows = g_ptr_array_new ();

  step ("list:menu");
  WAIT_FOR ((menu = open_menu ()) != NULL, 5);
  g_assert_cmpuint (vg_tg_item_options_get_n_items (menu), ==, 2);
  pump (400);
  shot ("menu");
  /* Archive Settings, the first */
  pressables (GTK_WIDGET (menu), rows);
  g_assert_cmpuint (rows->len, >=, 2);
  g_signal_emit_by_name (rows->pdata[0], "clicked");
  WAIT_FOR (settings_page () != NULL, 5);
  WAIT_FOR (open_menu () == NULL, 5);
}

static void
check_settings (void)
{
  g_autoptr (GPtrArray) sw = g_ptr_array_new ();

  pump (800);
  switches (settings_page (), sw);
  /* Unmuted chats, Chats from folders (the fake has folders), New chats from unknown users */
  g_assert_cmpuint (sw->len, ==, 3);
  shot ("settings");
  g_assert_false (vibeos_switch_get_active (sw->pdata[0]));
  vibeos_switch_set_active (sw->pdata[0], TRUE);
  /* without Premium and with the server's option off: back off, and a word why */
  vibeos_switch_set_active (sw->pdata[2], TRUE);
  pump (600);
  g_assert_false (vibeos_switch_get_active (sw->pdata[2]));
  step ("back");
  WAIT_FOR (settings_page () == NULL, 5);

  /* again: as TDLib keeps it */
  step ("list:menu");
  {
    VgTgItemOptions *menu;
    g_autoptr (GPtrArray) rows = g_ptr_array_new ();

    WAIT_FOR ((menu = open_menu ()) != NULL, 5);
    pressables (GTK_WIDGET (menu), rows);
    g_signal_emit_by_name (rows->pdata[0], "clicked");
  }
  WAIT_FOR (settings_page () != NULL, 5);
  pump (800);
  g_ptr_array_set_size (sw, 0);
  switches (settings_page (), sw);
  g_assert_cmpuint (sw->len, ==, 3);
  WAIT_FOR (vibeos_switch_get_active (sw->pdata[0]), 5);
  g_assert_false (vibeos_switch_get_active (sw->pdata[1]));
  g_assert_false (vibeos_switch_get_active (sw->pdata[2]));
  step ("back");
  WAIT_FOR (settings_page () == NULL, 5);

  /* How does it work? from the ⋮ */
  step ("list:menu");
  {
    VgTgItemOptions *menu;
    g_autoptr (GPtrArray) rows = g_ptr_array_new ();

    WAIT_FOR ((menu = open_menu ()) != NULL, 5);
    pressables (GTK_WIDGET (menu), rows);
    g_signal_emit_by_name (rows->pdata[1], "clicked");
  }
  WAIT_FOR (find_sheet () != NULL, 5);
  step ("back");
  WAIT_FOR (find_sheet () == NULL, 5);
  step ("back");
  pump (800);
}

/* ---- the archive's row hidden above the list ---- */

static GtkWidget *
archive_row_in (GtkWidget *widget)
{
  if (VG_IS_CHAT_ROW (widget) && gtk_widget_get_mapped (widget) && vg_chat_row_get_chat (VG_CHAT_ROW (widget)) &&
      vg_chat_row_get_chat (VG_CHAT_ROW (widget))->id == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = archive_row_in (child);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
archive_row (void)
{
  return archive_row_in (window);
}

static int
archive_height (void)
{
  GtkWidget *row = archive_row ();

  return row ? gtk_widget_get_height (row) : -1;
}

static GtkWidget *
label_starting (GtkWidget *widget, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) &&
      g_str_has_prefix (gtk_label_get_text (GTK_LABEL (widget)), text))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = label_starting (child, text);

      if (found)
        return found;
    }
  return NULL;
}

/* the archive row's long press menu, and the item `text` in it pressed */
static void
archive_menu_choose (const char *text)
{
  GtkWidget *label;

  step ("list:archivemenu");
  WAIT_FOR ((label = label_starting (GTK_WIDGET (vibeos_window_get_overlay (window)), text)) != NULL, 5);
  pump (300);
  g_signal_emit_by_name (gtk_widget_get_ancestor (label, VIBEOS_TYPE_PRESSABLE), "clicked");
  pump (400);
}

/* the chat list page shown (its Page is held on it as "vg-chat-list-page") */
static GtkWidget *
list_page_in (GtkWidget *widget)
{
  if (gtk_widget_get_mapped (widget) && g_object_get_data (G_OBJECT (widget), "vg-chat-list-page"))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = list_page_in (child);

      if (found)
        return found;
    }
  return NULL;
}

static GtkAdjustment *
list_adjustment (void)
{
  GtkWidget *page = list_page_in (window);

  g_assert_nonnull (page);
  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (vg_chat_list_page_get_scroller (page)));
}

static void
check_hidden (void)
{
  GSettings *settings = vg_app ()->settings;
  double value;

  /* pinned by default */
  g_assert_false (g_settings_get_boolean (settings, "archive-hidden"));
  WAIT_FOR (archive_height () == VG_CHAT_ROW_HEIGHT, 5);
  /* Hide above the list */
  archive_menu_choose ("Hide above the list");
  WAIT_FOR (archive_height () == 0, 5);
  g_assert_true (g_settings_get_boolean (settings, "archive-hidden"));
  WAIT_FOR (label_starting (window, "Archive hidden.") != NULL, 5);
  shot ("hidden");
  /* a little pull, let go: back up */
  step ("list:archivepull:60:400");
  pump (500);
  g_assert_cmpint (archive_height (), ==, 0);
  /* far enough for long enough: Release for archive, then shown */
  step ("list:archivepull:220:400:hold");
  pump (400);
  g_assert_cmpint (archive_height (), >, (int) (0.85 * VG_CHAT_ROW_HEIGHT));
  shot ("pulled");
  step ("list:archivepullend");
  WAIT_FOR (archive_height () == VG_CHAT_ROW_HEIGHT, 5);
  pump (500);
  g_assert_cmpint (archive_height (), ==, VG_CHAT_ROW_HEIGHT);
  shot ("shown");
  /* scrolled away and at rest: hidden again, the rows under the header where they were (the list 70 dp less) */
  step ("list:scrollto:300");
  pump (800);
  value = gtk_adjustment_get_value (list_adjustment ());
  g_assert_cmpfloat (fabs (value - (300 - VG_CHAT_ROW_HEIGHT)), <, 2);
  step ("list:scrollto:0");
  pump (800);
  g_assert_cmpint (archive_height (), ==, 0);
  /* pulled out again, Pin in the list: kept, also once scrolled away */
  step ("list:archivepull:220:400");
  WAIT_FOR (archive_height () == VG_CHAT_ROW_HEIGHT, 5);
  pump (400);
  archive_menu_choose ("Pin in the list");
  g_assert_false (g_settings_get_boolean (settings, "archive-hidden"));
  WAIT_FOR (label_starting (window, "Archive pinned.") != NULL, 5);
  step ("list:scrollto:300");
  pump (800);
  g_assert_cmpfloat (gtk_adjustment_get_value (list_adjustment ()), ==, 300);
  step ("list:scrollto:0");
  pump (800);
  g_assert_cmpint (archive_height (), ==, VG_CHAT_ROW_HEIGHT);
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

  app = gtk_application_new ("vibeos.VibeGramArchiveTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1500);

  check_hint ();
  check_menu ();
  check_settings ();
  check_hidden ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
