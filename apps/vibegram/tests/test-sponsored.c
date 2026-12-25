/* A channel's sponsored message (vg-sponsored.h, owner decision D2; the API's terms require them), in the app on a
 * headless weston (run-ui.sh) on the fake backend, whose second channel has a reportable ad (vg-fake-td.c):
 *   shown under the channel's newest post once it is loaded, labelled "Ad", and reported seen (viewMessages) once it
 *   is on screen over the island;
 *   its menu: Sponsor Info (it has the sponsor's info), About These Ads and Report Ad (no Remove Ads without Premium);
 *   About These Ads in a dialog;
 *   reported: the reasons TDLib asks for in a dialog, one chosen, the report sent with it, the ad taken away;
 *   opened again with the chat, then pressed: the click reported, its t.me link opened as the chat it names;
 *   no ad in a private chat, nor in the first channel (it has none);
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, a picture of the ad in DIR. */
#include "vg-app.h"
#include "vg-pages.h"
#include "vg-tg-item-options.h"
#include "vg-window.h"

#include <execinfo.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
#include <string.h>
#include <vibeos.h>

#define AD_CHANNEL    "-1000000000518"   /* the fake backend's 19th chat: its second channel */
#define FIRST_CHANNEL "-1000000000508"
#define LINKED_CHAT   2000002            /* t.me/user2000002 */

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
  /* where a critical came from, for addr2line */
  if (level & G_LOG_LEVEL_CRITICAL)
    {
      void *frames[32];
      int n = backtrace (frames, G_N_ELEMENTS (frames));

      g_log_writer_default (level, fields, n_fields, data);
      backtrace_symbols_fd (frames, n, 2);
      return G_LOG_WRITER_HANDLED;
    }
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
  file = g_strdup_printf ("sponsored-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("sponsored: %s\n", path);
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

/* the chat page on top (the open chat's) */
static GtkWidget *
chat_page (void)
{
  GtkWidget *found = NULL;
  GQueue todo = G_QUEUE_INIT;

  g_queue_push_tail (&todo, window);
  while (!g_queue_is_empty (&todo))
    {
      GtkWidget *w = g_queue_pop_head (&todo);

      if (gtk_widget_has_css_class (w, "vg-chat-page") && gtk_widget_get_mapped (w) &&
          vg_chat_page_get_chat (w) == vg_window_get_open_chat (window))
        found = w;
      for (GtkWidget *child = gtk_widget_get_first_child (w); child; child = gtk_widget_get_next_sibling (child))
        g_queue_push_tail (&todo, child);
    }
  return found;
}

static gboolean
ad (VgSponsoredState *st)
{
  GtkWidget *page = chat_page ();

  memset (st, 0, sizeof *st);
  return page && vg_chat_page_get_sponsored (page, st);
}

static VgTgItemOptions *
open_menu (void)
{
  GtkWidget *menu = find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VG_TYPE_TG_ITEM_OPTIONS);

  return menu ? VG_TG_ITEM_OPTIONS (menu) : NULL;
}

/* ---- the checks ---- */

static void
check_shown (void)
{
  VgSponsoredState st;

  g_message ("test-sponsored: shown");

  step ("chat:id=" AD_CHANNEL);
  WAIT_FOR (ad (&st), 10);
  g_assert_cmpstr (st.label, ==, "Ad");
  g_assert_cmpint (st.id, ==, 7);
  /* at the end of the channel the ad is on screen over the island: seen */
  WAIT_FOR (ad (&st) && st.viewed, 10);
  pump (600);
  shot ("ad");
}

static void
check_menu (void)
{
  VgTgItemOptions *menu;

  g_message ("test-sponsored: menu");

  step ("chatpage:sponsored:menu");
  WAIT_FOR ((menu = open_menu ()) != NULL, 5);
  g_assert_cmpuint (vg_tg_item_options_get_n_items (menu), ==, 3);
  pump (700);
  shot ("menu");
  vg_tg_item_options_dismiss (menu);
  WAIT_FOR (open_menu () == NULL, 5);
  /* About These Ads */
  step ("chatpage:sponsored:about");
  WAIT_FOR (find_type (window, VIBEOS_TYPE_DIALOG), 5);
  g_assert_nonnull (first_class (window, "vg-sponsored-info"));
  vibeos_dialog_respond (VIBEOS_DIALOG (find_type (window, VIBEOS_TYPE_DIALOG)), VIBEOS_RESPONSE_OK);
  WAIT_FOR (!find_type (window, VIBEOS_TYPE_DIALOG), 5);
}

static void
check_report (void)
{
  VgSponsoredState st;
  GtkWidget *option;

  g_message ("test-sponsored: report");

  step ("chatpage:sponsored:report");
  WAIT_FOR (count_class (window, "vg-report-option") == 2, 5);
  option = first_class (window, "vg-report-option");
  g_signal_emit_by_name (option, "clicked");
  /* sent with the reason, and the ad gone */
  WAIT_FOR (!ad (&st) && st.reports == 1, 5);
  WAIT_FOR (!find_type (window, VIBEOS_TYPE_DIALOG), 5);
}

static void
check_open (void)
{
  VgSponsoredState st;

  g_message ("test-sponsored: open");

  /* the chat again: the ad again */
  step ("back");
  pump (800);
  step ("chat:id=" AD_CHANNEL);
  WAIT_FOR (ad (&st), 10);
  step ("chatpage:sponsored:open");
  WAIT_FOR (vg_window_get_open_chat (window) == LINKED_CHAT, 10);
  pump (800);
  /* a private chat has none; it took the channel's place (a chat opened from a chat replaces it), so one back is
   * the list */
  g_assert_false (ad (&st));
  step ("back");
  pump (800);
  /* nor has the first channel */
  step ("chat:id=" FIRST_CHANNEL);
  pump (3000);
  g_assert_false (ad (&st));
  step ("back");
  pump (800);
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
  gst_init (NULL, NULL);
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");

  app = gtk_application_new ("vibeos.VibeGramSponsoredTest", G_APPLICATION_NON_UNIQUE);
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
  pump (1000);

  check_shown ();
  check_menu ();
  check_report ();
  check_open ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
