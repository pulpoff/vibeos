/* The emoji panel (vg-emoji-panel.c), in the app on a headless weston (run-ui.sh) on the fake backend:
 *   the input island's emoji button at its start, the field's text 52 dp in;
 *   tapped: the panel under the island (200 dp with no keyboard measured), the island over it, the button's icon the
 *   keyboard's;
 *   an emoji tapped goes into the field at the cursor; the backspace deletes it again;
 *   a pick goes into the recents (the setting), the grid's rows staying as they were while it is open; reopened,
 *   most used first;
 *   a category's tab scrolls the grid to its header and is selected; scrolling selects the tab at the top;
 *   back closes the panel and leaves the chat open; the emoji button opens it again and closes it, the field focused;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of the panel (day, night) in DIR. */
#include "vg-app.h"
#include "vg-emoji-panel.h"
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
  file = g_strdup_printf ("emoji-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("emoji: %s\n", path);
}

/* ---- the widgets ---- */

static GtkWidget *
find_class (GtkWidget *widget, const char *css)
{
  if (gtk_widget_has_css_class (widget, css))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_class (child, css);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_type (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_type (child, type);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
chat_page (void)
{
  return vg_window_get_chat_page (window);
}

static GtkWidget *
panel (void)
{
  GtkWidget *page = chat_page ();

  return page ? find_type (page, VG_TYPE_EMOJI_PANEL) : NULL;
}

static GtkWidget *
entry (void)
{
  GtkWidget *page = chat_page ();

  return page ? find_class (page, "vg-entry") : NULL;
}

static char *
entry_text (void)
{
  GtkTextBuffer *buffer = gtk_text_view_get_buffer (GTK_TEXT_VIEW (entry ()));
  GtkTextIter start, end;

  gtk_text_buffer_get_bounds (buffer, &start, &end);
  return gtk_text_buffer_get_text (buffer, &start, &end, FALSE);
}

static gboolean
panel_open (void)
{
  GtkWidget *w = panel ();

  return w && vg_emoji_panel_is_open (VG_EMOJI_PANEL (w)) && gtk_widget_get_mapped (w);
}

static GtkAdjustment *
grid_adjustment (void)
{
  GtkWidget *scroll = find_type (panel (), SPONGY_TYPE_SCROLL_VIEW);

  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (scroll));
}

/* a recent's count in the setting, 0 when it is not there */
static guint
recent_count (const char *emoji)
{
  g_autoptr (GVariant) saved = g_settings_get_value (vg_app ()->settings, "recent-emoji");
  GVariantIter iter;
  const char *e;
  guint32 count;

  g_variant_iter_init (&iter, saved);
  while (g_variant_iter_next (&iter, "(&su)", &e, &count))
    if (g_str_equal (e, emoji))
      return count;
  return 0;
}

/* ---- the checks ---- */

static void
check_button (void)
{
  GtkWidget *button, *field, *island;
  graphene_point_t at;

  step ("chat:0");
  WAIT_FOR (chat_page () && entry () && gtk_widget_get_mapped (entry ()), 10);
  button = find_class (chat_page (), "vg-emoji-button");
  field = find_class (chat_page (), "vg-field");
  island = find_class (chat_page (), "tg-input-island");
  g_assert_nonnull (button);
  g_assert_nonnull (field);
  g_assert_nonnull (island);
  /* ChatActivityEnterView: emojiButton 44 dp, 2 in; messageEditText 52 in */
  g_assert_cmpint (gtk_widget_get_width (button), ==, 44);
  g_assert_true (gtk_widget_compute_point (button, island, &GRAPHENE_POINT_INIT (0, 0), &at));
  g_assert_cmpfloat_with_epsilon (at.x, 2, 0.5);
  g_assert_true (gtk_widget_compute_point (entry (), island, &GRAPHENE_POINT_INIT (0, 0), &at));
  g_assert_cmpfloat_with_epsilon (at.x, 52, 0.5);
  g_assert_false (panel_open ());
}

static void
check_open (void)
{
  GtkWidget *button = find_class (chat_page (), "vg-emoji-button");
  GtkWidget *island = find_class (chat_page (), "tg-input-island");
  graphene_rect_t island_box, panel_box;
  g_autofree char *text = NULL, *after = NULL;
  const char *first, *monkey;

  gtk_widget_grab_focus (entry ());
  g_signal_emit_by_name (button, "clicked");
  WAIT_FOR (panel_open (), 5);
  pump (400);
  /* in the keyboard's place: the field no longer focused, the panel 200 dp under the island */
  g_assert_false (gtk_widget_is_focus (entry ()));
  g_assert_cmpint (gtk_widget_get_height (panel ()), ==, 200);
  g_assert_true (gtk_widget_compute_bounds (island, chat_page (), &island_box));
  g_assert_true (gtk_widget_compute_bounds (panel (), chat_page (), &panel_box));
  g_assert_cmpfloat (island_box.origin.y + island_box.size.height, <=, panel_box.origin.y);
  g_assert_cmpfloat (panel_box.origin.y + panel_box.size.height, <=, gtk_widget_get_height (chat_page ()) + 0.5);
  g_assert_cmpint (vg_emoji_panel_get_tab (VG_EMOJI_PANEL (panel ())), ==, 0);
  shot ("open");

  /* a tap: into the field at the cursor */
  first = vg_emoji_panel_pick (VG_EMOJI_PANEL (panel ()), 0);
  g_assert_cmpstr (first, ==, "\U0001F602");
  pump (100);
  text = entry_text ();
  g_assert_cmpstr (text, ==, "\U0001F602");
  /* the recents: one more use of the default's first, and the first animal (Unicode's 🐵) new at the end */
  g_assert_cmpuint (recent_count ("\U0001F602"), ==, 35);
  monkey = vg_emoji_panel_pick (VG_EMOJI_PANEL (panel ()), 34 + 553);
  g_assert_cmpstr (monkey, ==, "\U0001F435");
  g_assert_cmpuint (recent_count ("\U0001F435"), ==, 1);
  pump (100);
  g_free (text);
  text = entry_text ();
  g_assert_cmpstr (text, ==, "\U0001F602\U0001F435");
  /* the grid as it was while open: index 34 is still the first smiley, not the monkey */
  g_assert_cmpstr (vg_emoji_panel_pick (VG_EMOJI_PANEL (panel ()), 34), ==, "\U0001F600");
  /* the backspace: one emoji at a time */
  g_signal_emit_by_name (panel (), "backspace");
  g_signal_emit_by_name (panel (), "backspace");
  pump (100);
  after = entry_text ();
  g_assert_cmpstr (after, ==, "\U0001F602");
}

/* the grid at rest: a tab's scroll (and the scroll view's own) done, however slowly a loaded machine draws */
static void
scroll_rest (GtkAdjustment *adj)
{
  gint64 end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  double was;

  do
    {
      was = gtk_adjustment_get_value (adj);
      pump (200);
    }
  while (gtk_adjustment_get_value (adj) != was && g_get_monotonic_time () < end);
}

static void
check_tabs (void)
{
  GtkAdjustment *adj = grid_adjustment ();
  double food;

  /* all of it to scroll through: ~1900 emoji in 8 columns of 43.75 dp, 8 headers */
  g_print ("emoji: grid %.0f tall, %.0f shown\n", gtk_adjustment_get_upper (adj), gtk_adjustment_get_page_size (adj));
  g_assert_cmpfloat (gtk_adjustment_get_upper (adj), >, 9000);
  g_assert_cmpfloat_with_epsilon (gtk_adjustment_get_page_size (adj), 200 - 36, 1);
  /* Food and drink's tab: the grid to its header */
  vg_emoji_panel_select (VG_EMOJI_PANEL (panel ()), 3);
  pump (700);
  scroll_rest (adj);
  g_assert_cmpint (vg_emoji_panel_get_tab (VG_EMOJI_PANEL (panel ())), ==, 3);
  food = gtk_adjustment_get_value (adj);
  g_assert_cmpfloat (food, >, 0);
  shot ("food");
  /* scrolled back up to the top: the recents' tab */
  gtk_adjustment_set_value (adj, 0);
  pump (500);
  scroll_rest (adj);
  g_assert_cmpfloat (gtk_adjustment_get_value (adj), ==, 0);
  g_assert_cmpint (vg_emoji_panel_get_tab (VG_EMOJI_PANEL (panel ())), ==, 0);
  /* scrolled down a little past Food's start: Food's */
  gtk_adjustment_set_value (adj, food + 10);
  pump (500);
  g_assert_cmpint (vg_emoji_panel_get_tab (VG_EMOJI_PANEL (panel ())), ==, 3);
  gtk_adjustment_set_value (adj, 0);
  pump (200);
}

static void
check_back (void)
{
  GtkWidget *button = find_class (chat_page (), "vg-emoji-button");
  GtkWidget *page = chat_page ();

  /* back: the panel goes, the chat stays */
  step ("back");
  pump (300);
  g_assert_false (panel_open ());
  g_assert_true (chat_page () == page);
  g_assert_true (gtk_widget_get_mapped (page));
  /* reopened: sorted again, the monkey (one use) after the defaults' last with one, 😂 still first */
  g_signal_emit_by_name (button, "clicked");
  WAIT_FOR (panel_open (), 5);
  pump (300);
  g_assert_cmpstr (vg_emoji_panel_pick (VG_EMOJI_PANEL (panel ()), 0), ==, "\U0001F602");
  g_signal_emit_by_name (panel (), "backspace");
  g_assert_cmpstr (vg_emoji_panel_pick (VG_EMOJI_PANEL (panel ()), 34), ==, "\U0001F435");
  g_signal_emit_by_name (panel (), "backspace");
  /* the button again: the keyboard's turn, the field focused */
  g_signal_emit_by_name (button, "clicked");
  pump (300);
  g_assert_false (panel_open ());
  g_assert_true (gtk_widget_is_focus (entry ()));
  /* the night theme's panel */
  g_signal_emit_by_name (button, "clicked");
  WAIT_FOR (panel_open (), 5);
  step ("theme:dark");
  pump (600);
  shot ("night");
  step ("back");
  pump (300);
  g_assert_false (panel_open ());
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

  app = gtk_application_new ("vibeos.VibeGramEmojiTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  g_settings_reset (vg_app ()->settings, "recent-emoji");
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1000);

  check_button ();
  check_open ();
  check_tabs ();
  check_back ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
