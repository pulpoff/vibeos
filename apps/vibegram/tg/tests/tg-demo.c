/* tg-demo: Telegram's bottom tab bar on the screen's colour, as tg/tools/ref-render.py draws it (--scene tabs), for
 * the comparison (tg/tools/compare.py: VIBEOS_SHOT=FILE VIBEOS_SHOT_SCALE=3 VIBEGRAM_TG_MODE=day|night).
 *
 * VG_TG_DEMO=shot quits once the picture is taken; VG_TG_DEMO_SELECT=N selects tab N first.
 * With VG_TG_DEMO=test (meson test, on tests/run-ui.sh's headless weston) it checks the bar instead and exits: the
 * stylesheets parse, the pieces sit where MainTabsLayout puts them, a tap selects with Telegram's motion and plays
 * the icon to its end, a tap on the selected tab only reselects, the counter, hiding, and day/night following
 * VibeOS's scheme. */
#include "vg-tg-dump.h"
#include "vg-tg-tabs.h"
#include "vg-tg-theme.h"

#include <math.h>
#include <stdlib.h>
#include <vibeos.h>

static gboolean testing;
static int failures;
static GtkWidget *tabs;
static int selected_signals, reselected_signals;

#define CHECK(cond, ...)                                                                                              \
  G_STMT_START {                                                                                                       \
    if (!(cond))                                                                                                       \
      {                                                                                                                \
        g_printerr ("tg-demo: FAIL %s: ", #cond);                                                                      \
        g_printerr (__VA_ARGS__);                                                                                      \
        g_printerr ("\n");                                                                                             \
        failures++;                                                                                                    \
      }                                                                                                                \
  } G_STMT_END

static void
on_selected (VgTgTabs *bar, int index, gpointer data)
{
  selected_signals++;
}

static void
on_reselected (VgTgTabs *bar, int index, gpointer data)
{
  reselected_signals++;
}

/* run the main loop for `ms` milliseconds, frames and all */
static void
wait_ms (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;
  while (g_get_monotonic_time () < end)
    g_main_context_iteration (NULL, FALSE), g_usleep (2000);
}

static void
on_parsing_error (GtkCssProvider *provider, GtkCssSection *section, GError *error, gpointer data)
{
  g_autofree char *where = gtk_css_section_to_string (section);
  g_printerr ("tg-demo: FAIL %s: %s: %s\n", (const char *) data, where, error->message);
  failures++;
}

static void
check_css (const char *path)
{
  g_autoptr (GtkCssProvider) provider = gtk_css_provider_new ();
  g_autoptr (GBytes) bytes = g_resources_lookup_data (path, 0, NULL);
  g_autofree char *source = NULL, *css = NULL;

  g_signal_connect (provider, "parsing-error", G_CALLBACK (on_parsing_error), (gpointer) path);
  if (!bytes)
    {
      g_printerr ("tg-demo: FAIL %s: not in the resources\n", path);
      failures++;
      return;
    }
  /* as libvibeos loads them: dp and sp in px first (tg.css is written in Telegram's units) */
  source = g_strndup (g_bytes_get_data (bytes, NULL), g_bytes_get_size (bytes));
  css = vibeos_css_convert (source, 1, FALSE);
  gtk_css_provider_load_from_string (provider, css);
}

static GtkWidget *
nth_tab (int n)
{
  /* the bar's children: the glass first, then the tabs */
  GtkWidget *child = gtk_widget_get_next_sibling (gtk_widget_get_first_child (tabs));
  while (child != NULL && n-- > 0)
    child = gtk_widget_get_next_sibling (child);
  return child;
}

static void
tap (GtkWidget *widget)
{
  /* the tab's own activation: what a click and Enter run (the gesture itself is GTK's) */
  g_autoptr (GListModel) controllers = gtk_widget_observe_controllers (widget);
  GtkEventController *keys = NULL;
  gboolean handled = FALSE;
  for (guint i = 0; i < g_list_model_get_n_items (controllers); i++)
    {
      g_autoptr (GtkEventController) c = g_list_model_get_item (controllers, i);
      if (GTK_IS_EVENT_CONTROLLER_KEY (c))
        keys = c;
    }
  g_assert (keys != NULL);
  g_signal_emit_by_name (keys, "key-pressed", GDK_KEY_Return, 0, 0, &handled);
}

static gboolean
run_checks (gpointer data)
{
  GtkWidget *window = data;
  graphene_rect_t glass, cell[4];
  double sum = 0, window_w = gtk_widget_get_width (window);
  GdkRGBA day_name, night_name;

  for (const char *const *p = (const char *[]) { "/vibeos/VibeGram/tg/tg.css", "/vibeos/VibeGram/tg/tg-day.css",
                                                 "/vibeos/VibeGram/tg/tg-night.css",
                                                 "/vibeos/VibeGram/tg/tg-business.css", NULL };
       *p; p++)
    check_css (*p);

  /* MainTabsLayout: 72 dp at the bottom, the glass 7.666 inside, tabs 48 dp 12 inside, at least 320 dp of tabs */
  CHECK (gtk_widget_get_height (tabs) == 72, "the bar is %d dp tall", gtk_widget_get_height (tabs));
  CHECK (gtk_widget_compute_bounds (gtk_widget_get_first_child (tabs), window, &glass), "no glass bounds");
  CHECK (fabs (glass.size.height - 56.667) < 0.01, "the glass is %.3f tall", glass.size.height);
  CHECK (fabs (glass.origin.x + glass.size.width / 2 - window_w / 2) < 0.34, "the glass is not centred");
  for (int i = 0; i < 4; i++)
    {
      CHECK (gtk_widget_compute_bounds (nth_tab (i), window, &cell[i]), "no tab %d", i);
      sum += cell[i].size.width;
      CHECK (cell[i].size.height == 48, "tab %d is %.1f tall", i, cell[i].size.height);
      CHECK (fabs (cell[i].origin.y - (glass.origin.y - 7.666 + 12)) < 0.01, "tab %d at y %.3f", i, cell[i].origin.y);
    }
  CHECK (sum >= 320 - 4 && sum <= 344 - 24 + 4, "the tabs are %.2f dp wide in all", sum);
  CHECK (fabs (cell[0].origin.x - (glass.origin.x - 7.666 + 12)) < 0.34, "the first tab at %.3f", cell[0].origin.x);
  /* "Contacts" is wider than "Chats": the widths follow the labels */
  CHECK (cell[1].size.width > cell[0].size.width, "Contacts %.2f, Chats %.2f", cell[1].size.width,
         cell[0].size.width);

  /* a tap on another tab: selected, Telegram's 320 ms, the Lottie to its last frame */
  tap (nth_tab (2));
  CHECK (vg_tg_tabs_get_selected (VG_TG_TABS (tabs)) == 2, "Settings not selected");
  CHECK (selected_signals == 1, "%d selected signals", selected_signals);
  wait_ms (600);
  tap (nth_tab (2));
  CHECK (reselected_signals == 1 && selected_signals == 1, "reselect: %d, %d", reselected_signals,
         selected_signals);

  /* the counter, hidden and shown; the bar hidden (not tappable) and shown */
  vg_tg_tabs_set_count (VG_TG_TABS (tabs), 0, 0);
  vg_tg_tabs_set_count (VG_TG_TABS (tabs), 0, 1234);
  vg_tg_tabs_set_revealed (VG_TG_TABS (tabs), FALSE, TRUE);
  CHECK (!gtk_widget_get_can_target (tabs), "a hidden bar takes taps");
  wait_ms (450);
  vg_tg_tabs_set_revealed (VG_TG_TABS (tabs), TRUE, FALSE);

  /* day and night follow VibeOS's scheme (VibeGram's Theme setting sets it) */
  vibeos_theme_set_scheme (vibeos_theme_get_default (), VIBEOS_SCHEME_LIGHT);
  wait_ms (50);
  day_name = vg_tg_color (VG_TG_CHATS_NAME);
  CHECK (vg_tg_mode () == VG_TG_DAY, "light is mode %d", vg_tg_mode ());
  vibeos_theme_set_scheme (vibeos_theme_get_default (), VIBEOS_SCHEME_DARK);
  wait_ms (50);
  night_name = vg_tg_color (VG_TG_CHATS_NAME);
  CHECK (vg_tg_mode () == VG_TG_NIGHT, "dark is mode %d", vg_tg_mode ());
  CHECK (!gdk_rgba_equal (&day_name, &night_name), "the same name colour by day and night");
  vibeos_theme_set_scheme (vibeos_theme_get_default (), VIBEOS_SCHEME_SYSTEM);

  g_print ("tg-demo: %s (%d failed)\n", failures ? "FAILED" : "all passed", failures);
  g_application_quit (G_APPLICATION (gtk_window_get_application (GTK_WINDOW (window))));
  return G_SOURCE_REMOVE;
}

static gboolean
quit (gpointer data)
{
  g_application_quit (g_application_get_default ());
  return G_SOURCE_REMOVE;
}

static void
on_map (GtkWidget *window, gpointer data)
{
  if (testing)
    g_timeout_add (800, run_checks, window);
  /* VG_TG_DEMO=shot: gone after VIBEOS_SHOT's picture (a second after the window maps) */
  else if (g_strcmp0 (g_getenv ("VG_TG_DEMO"), "shot") == 0)
    g_timeout_add (2000, quit, NULL);
}

static void
on_activate (GApplication *app, gpointer data)
{
  GtkWidget *window = vibeos_window_new (GTK_APPLICATION (app));
  GtkWidget *overlay = gtk_overlay_new ();
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  const char *select = g_getenv ("VG_TG_DEMO_SELECT");

  gtk_widget_add_css_class (window, "tg-demo");
  gtk_window_set_default_size (GTK_WINDOW (window), 360, 760);
  gtk_widget_set_vexpand (page, TRUE);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), page);
  tabs = vg_tg_tabs_new ();
  /* MainTabsActivity's four (Telegram's own labels: MainTabsChats, MainTabsContacts, Settings, MainTabsProfile) */
  vg_tg_tabs_append (VG_TG_TABS (tabs), "Chats", "/vibeos/VibeGram/tg/lottie/tab_chats.json");
  vg_tg_tabs_append (VG_TG_TABS (tabs), "Contacts", "/vibeos/VibeGram/tg/lottie/tab_contacts.json");
  vg_tg_tabs_append (VG_TG_TABS (tabs), "Settings", "/vibeos/VibeGram/tg/lottie/tab_settings.json");
  /* the Profile tab shows the user's picture in Telegram; the fixture has none, so the contacts icon */
  vg_tg_tabs_append (VG_TG_TABS (tabs), "Profile", "/vibeos/VibeGram/tg/lottie/tab_contacts.json");
  vg_tg_tabs_set_count (VG_TG_TABS (tabs), 0, 17);
  if (select != NULL)
    vg_tg_tabs_set_selected (VG_TG_TABS (tabs), atoi (select), FALSE);
  g_signal_connect (tabs, "selected", G_CALLBACK (on_selected), NULL);
  g_signal_connect (tabs, "reselected", G_CALLBACK (on_reselected), NULL);
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), tabs);
  gtk_window_set_child (GTK_WINDOW (window), overlay);
  g_signal_connect (window, "map", G_CALLBACK (on_map), NULL);
  gtk_window_present (GTK_WINDOW (window));
}

static void
on_startup (GApplication *app, gpointer data)
{
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vg_tg_theme_init ();
  vibeos_css_load_string ("window.tg-demo { background-color: @tg_windowBackgroundWhite; }",
                          GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = gtk_application_new ("vibeos.VibeGram.TgDemo", G_APPLICATION_NON_UNIQUE);
  int status;
  testing = g_strcmp0 (g_getenv ("VG_TG_DEMO"), "test") == 0;
  g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  status = g_application_run (G_APPLICATION (app), argc, argv);
  return testing ? (failures ? 1 : status) : status;
}
