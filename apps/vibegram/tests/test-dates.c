/* The chat's date pills (vg-message-view.c), in the app on a headless weston (run-ui.sh) on the fake backend:
 *   each day's first message under a pill with LocaleController.formatDateChat's text: today's "December 23" too, not
 *   "Today" (the day and month within a year, the year past one);
 *   no floating date while the chat is still;
 *   scrolled: the day at the top in a floating pill of its own (vg-day-floating, its background at 75 %), at the top
 *   under the header, with the day of the message there;
 *   still again: the floating pill gone within a second (150 ms after 500 ms still), unless a day's pill is crossing
 *   the top (then it stays in its place);
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of the chat still and while scrolling in DIR. */
#include "vg-app.h"
#include "vg-message-view.h"
#include "vg-pages.h"
#include "vg-window.h"

#include <execinfo.h>
#include <glib/gstdio.h>
#include <gst/gst.h>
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
  file = g_strdup_printf ("dates-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("dates: %s\n", path);
}

/* ---- the widgets ---- */

static void
collect_class (GtkWidget *widget, const char *css, GPtrArray *out)
{
  if (gtk_widget_has_css_class (widget, css))
    g_ptr_array_add (out, widget);
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    collect_class (child, css, out);
}

static GtkWidget *
message_view (void)
{
  GtkWidget *page = vg_window_get_chat_page (window);
  GtkWidget *scroller = page ? vg_chat_page_get_scroller (page) : NULL;
  GtkWidget *child = scroller ? spongy_scroll_view_get_child (SPONGY_SCROLL_VIEW (scroller)) : NULL;

  return child && VG_IS_MESSAGE_VIEW (child) ? child : NULL;
}

static GtkAdjustment *
vadjustment (void)
{
  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (vg_chat_page_get_scroller (
    vg_window_get_chat_page (window))));
}

/* the pills on screen: the days' own (not the floating one) */
static GPtrArray *
own_pills (GtkWidget *view)
{
  GPtrArray *all = g_ptr_array_new (), *shown = g_ptr_array_new ();

  collect_class (view, "vg-day", all);
  for (guint i = 0; i < all->len; i++)
    {
      GtkWidget *w = all->pdata[i];

      if (!gtk_widget_has_css_class (w, "vg-day-floating") && gtk_widget_get_child_visible (w) &&
          gtk_widget_get_mapped (w))
        g_ptr_array_add (shown, w);
    }
  g_ptr_array_unref (all);
  return shown;
}

static GtkWidget *
floating (GtkWidget *view)
{
  g_autoptr (GPtrArray) all = g_ptr_array_new ();

  collect_class (view, "vg-day-floating", all);
  g_assert_cmpuint (all->len, <=, 1);
  return all->len ? all->pdata[0] : NULL;
}

static gboolean
floating_shown (GtkWidget *view)
{
  GtkWidget *f = floating (view);

  return f && gtk_widget_get_child_visible (f) && gtk_widget_get_opacity (f) > 0.01;
}

/* ---- the checks ---- */

static void
check_pills (void)
{
  g_autoptr (GDateTime) newest = NULL;
  g_autofree char *newest_day = NULL;
  g_autoptr (GPtrArray) seen = g_ptr_array_new_with_free_func (g_free);
  GtkAdjustment *adj;
  GtkWidget *view;
  VgChat *chat;

  step ("chat:0");
  /* a few screens of history loaded */
  WAIT_FOR ((view = message_view ()) != NULL &&
            gtk_adjustment_get_upper (vadjustment ()) > 3 * gtk_adjustment_get_page_size (vadjustment ()), 10);
  chat = vg_store_get_chat (vg_app ()->store, vg_window_get_open_chat (window));
  g_assert_nonnull (chat);
  g_assert_nonnull (chat->last_message);
  /* the newest message's day (the fake's newest is minutes old: today's), as Telegram writes it */
  newest = g_date_time_new_from_unix_local (chat->last_message->date);
  newest_day = g_date_time_format (newest, "%B %-d");
  pump (1500);
  /* still: no floating date */
  g_assert_false (floating_shown (view));
  shot ("still");
  /* up from there, the pills as they come */
  adj = vadjustment ();
  for (int i = 0; i < 60 && seen->len < 3; i++)
    {
      g_autoptr (GPtrArray) pills = own_pills (view);

      for (guint k = 0; k < pills->len; k++)
        {
          const char *text = gtk_label_get_text (GTK_LABEL (pills->pdata[k]));

          if (!seen->len || !g_str_equal (seen->pdata[seen->len - 1], text))
            {
              gboolean known = FALSE;

              for (guint j = 0; j < seen->len; j++)
                known |= g_str_equal (seen->pdata[j], text);
              if (!known)
                g_ptr_array_add (seen, g_strdup (text));
            }
        }
      gtk_adjustment_set_value (adj, gtk_adjustment_get_value (adj) - 120);
      pump (40);
    }
  /* the chat opens at its first unread message, today's: the first pill up from it is today's (the fake's history
   * may all be today's) */
  g_assert_cmpuint (seen->len, >=, 1);
  for (guint j = 0; j < seen->len; j++)
    {
      g_assert_cmpstr (seen->pdata[j], !=, "Today");
      g_assert_cmpstr (seen->pdata[j], !=, "Yesterday");
    }
  g_assert_cmpstr (seen->pdata[0], ==, newest_day);
}

static void
check_floating (void)
{
  GtkWidget *view = message_view (), *f;
  GtkAdjustment *adj = vadjustment ();
  gboolean hidden = FALSE;
  graphene_point_t at;

  /* scrolled up, a frame's worth at a time */
  for (int i = 0; i < 40; i++)
    {
      gtk_adjustment_set_value (adj, gtk_adjustment_get_value (adj) - 40);
      pump (16);
    }
  pump (60);
  g_assert_true (floating_shown (view));
  f = floating (view);
  g_assert_true (gtk_widget_compute_point (f, view, &GRAPHENE_POINT_INIT (0, 0), &at));
  /* at the top, or just over a day's pill pushing it up */
  g_assert_cmpfloat (at.y, <=, 80);
  g_assert_cmpfloat (at.y, >=, -gtk_widget_get_height (f));
  g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (f)), !=, "");
  shot ("floating");
  /* still: gone, unless pinned in a crossing pill's place; a few places tried */
  for (int i = 0; i < 6 && !hidden; i++)
    {
      pump (1100);
      hidden = !floating_shown (view);
      if (!hidden)
        {
          gtk_adjustment_set_value (adj, gtk_adjustment_get_value (adj) - 157);
          pump (16);
        }
    }
  g_assert_true (hidden);
  step ("back");
  pump (600);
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

  app = gtk_application_new ("vibeos.VibeGramDatesTest", G_APPLICATION_NON_UNIQUE);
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

  check_pills ();
  check_floating ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
