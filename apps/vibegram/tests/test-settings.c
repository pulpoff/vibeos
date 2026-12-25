/* Settings as Telegram Android's (vg-settings.c, vg-storage-page.c, vg-sessions.c), in the app on a headless weston
 * (run-ui.sh) on the fake backend:
 *   the Settings tab: the account's name and "+phone • @username" over the list, its rows (Account, Chat Settings,
 *   Privacy and Security, Notifications, Data and Storage, Chat Folders, Devices; Telegram FAQ, Privacy Policy), the bar's title
 *   hidden at the top and shown once scrolled;
 *   Account: the name as TDLib has it, a new one sent as the page closes (setName) and shown in Settings;
 *   Chat Settings: Night Mode's choice (the theme), the swipe's;
 *   Privacy and Security, Passcode Lock, Notifications, Data and Storage, Storage Usage, Log Out: their pages;
 *   Devices: the four sessions (this one first), one terminated after its alert, then all the others, the time an
 *   unused session lives changed;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of them in DIR. */
#include "vg-app.h"
#include "vg-config.h"
#include "vg-format.h"
#include "vg-pages.h"
#include "vg-sessions.h"
#include "vg-tg-cells.h"
#include "vg-window.h"

#include <glib/gstdio.h>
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
  file = g_strdup_printf ("settings-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  /* the page's slide in done */
  pump (400);
  step (arg);
  g_print ("settings: %s\n", path);
}

/* ---- the widgets ---- */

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

static guint
count_class (GtkWidget *widget, const char *name)
{
  guint n = gtk_widget_has_css_class (widget, name) && gtk_widget_get_mapped (widget);

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    n += count_class (child, name);
  return n;
}

static GtkWidget *
label_is (GtkWidget *widget, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) && g_str_equal (gtk_label_get_text (GTK_LABEL (widget)), text))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = label_is (child, text);

      if (found)
        return found;
    }
  return NULL;
}

/* a mapped cell of vg-tg-cells.h by its title */
static GtkWidget *
cell_titled (GtkWidget *widget, const char *title)
{
  if (gtk_widget_has_css_class (widget, "tg-cell") && gtk_widget_get_mapped (widget) &&
      g_strcmp0 (vg_tg_cell_get_title (widget), title) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = cell_titled (child, title);

      if (found)
        return found;
    }
  return NULL;
}

/* the mapped widget holding `key` */
static GtkWidget *
with_data (GtkWidget *widget, const char *key)
{
  if (gtk_widget_get_mapped (widget) && g_object_get_data (G_OBJECT (widget), key))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = with_data (child, key);

      if (found)
        return found;
    }
  return NULL;
}

/* the alert open now (the last), or NULL */
static GtkWidget *
dialog (void)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = gtk_widget_get_last_child (GTK_WIDGET (overlay)); child;
       child = gtk_widget_get_prev_sibling (child))
    if (VIBEOS_IS_DIALOG (child) && gtk_widget_get_mapped (child) && !g_object_get_data (G_OBJECT (child), "vg-backed") &&
        !g_object_get_data (G_OBJECT (child), "test-answered"))
      return child;
  return NULL;
}

/* the open alert's button `label` pressed */
static void
press (const char *label)
{
  GtkWidget *d = dialog (), *text, *button;

  g_assert_nonnull (d);
  text = label_is (d, label);
  g_assert_nonnull (text);
  button = gtk_widget_get_ancestor (text, VIBEOS_TYPE_PRESSABLE);
  g_assert_nonnull (button);
  g_object_set_data (G_OBJECT (d), "test-answered", GINT_TO_POINTER (1));
  g_signal_emit_by_name (button, "clicked");
  /* its fade out */
  pump (400);
}

static GtkWidget *
settings_page (void)
{
  return first_class (window, "tg-settings");
}

static GtkAdjustment *
settings_adjustment (void)
{
  GtkWidget *list = first_class (settings_page (), "tg-list-view");

  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (list));
}

static double
titles_shown (void)
{
  return gtk_widget_get_opacity (first_class (settings_page (), "tg-settings-fade"));
}

/* the account's number as shown: "+44 20 7946 0000" with libphonenumber, the digits after a + without it */
static const char *
phone (void)
{
  static char *shown;

  if (!shown)
    shown = vg_format_phone ("442079460000");
#if VG_HAVE_EPHONE
  g_assert_cmpstr (shown, ==, "+44 20 7946 0000");
#endif
  return shown;
}

/* ---- the Settings tab ---- */

static void
check_main (void)
{
  GtkWidget *page;

  step ("settings");
  pump (600);
  page = settings_page ();
  g_assert_nonnull (page);
  g_assert_nonnull (label_is (page, "Pat Example"));
  {
    g_autofree char *line = g_strdup_printf ("%s • @user1000000", phone ());

    g_assert_nonnull (label_is (page, line));
  }
  for (const char **t = (const char *[]) { "Account", "Chat Settings", "Privacy and Security", "Notifications",
                                           "Data and Storage", "Chat Folders", "Devices", "Telegram FAQ",
                                           "Privacy Policy", NULL };
       *t; t++)
    if (!cell_titled (page, *t))
      g_error ("no %s in Settings", *t);
  g_assert_cmpuint (count_class (page, "tg-cell"), ==, 9);
  g_assert_cmpuint (count_class (page, "tg-section"), ==, 2);
  /* nothing bought, no power saving, no language */
  g_assert_null (cell_titled (page, "Telegram Premium"));
  g_assert_null (cell_titled (page, "Power Saving"));
  g_assert_cmpfloat (titles_shown (), ==, 0);
  shot ("main");

  /* scrolled to the end: the account's block under the bar (its bottom, 12 + 188 dp down, above the bar's 56), its
   * title shown; where the list is too short to take it there, not */
  {
    GtkAdjustment *adj = settings_adjustment ();
    double end = gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj);

    g_print ("settings: the list scrolls %.0f\n", end);
    gtk_adjustment_set_value (adj, end);
    if (12 + 188 - end < 56)
      WAIT_FOR (titles_shown () == 1, 3);
    else
      {
        pump (600);
        g_assert_cmpfloat (titles_shown (), ==, 0);
      }
  }
  shot ("scrolled");
  gtk_adjustment_set_value (settings_adjustment (), 0);
  WAIT_FOR (titles_shown () == 0, 3);
}

/* ---- Account ---- */

static void
check_account (void)
{
  GtkWidget *page, *first;

  step ("settings:account");
  pump (600);
  page = vg_window_get_top_page (window);
  first = first_class (page, "tg-edit-cell");
  g_assert_nonnull (first);
  g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (first)), ==, "Pat");
  g_assert_nonnull (cell_titled (page, phone ()));
  g_assert_nonnull (cell_titled (page, "@user1000000"));
  g_assert_nonnull (cell_titled (page, "Log Out"));
  /* the bio's count of what is left of its 70, once there is text */
  {
    GtkWidget *bio = first_class (first_class (page, "tg-edit-row"), "tg-edit-cell");
    GtkWidget *left = first_class (page, "tg-limit");

    g_assert_cmpstr (gtk_editable_get_text (GTK_EDITABLE (bio)), ==, "");
    g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (left)), ==, "");
    gtk_editable_set_text (GTK_EDITABLE (bio), "Tea, maps and long walks");
    g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (left)), ==, "46");
    shot ("account");
    gtk_editable_set_text (GTK_EDITABLE (bio), "");
    g_assert_cmpstr (gtk_label_get_text (GTK_LABEL (left)), ==, "");
  }
  /* a new name, sent as the page closes */
  gtk_editable_set_text (GTK_EDITABLE (first), "Robin");
  step ("back");
  pump (600);
  WAIT_FOR (label_is (settings_page (), "Robin Example") != NULL, 5);
  /* and back as it was */
  step ("settings:account");
  pump (600);
  gtk_editable_set_text (GTK_EDITABLE (first_class (vg_window_get_top_page (window), "tg-edit-cell")), "Pat");
  step ("back");
  WAIT_FOR (label_is (settings_page (), "Pat Example") != NULL, 5);
}

/* ---- Chat Settings, Privacy and Security, Notifications, Data and Storage, Log Out ---- */

static void
check_pages (void)
{
  GSettings *settings = vg_app ()->settings;
  GtkWidget *page;

  step ("settings:chat");
  page = vg_window_get_top_page (window);
  g_assert_nonnull (cell_titled (page, "Night Mode"));
  g_assert_nonnull (cell_titled (page, "Swipe to the left"));
  shot ("chat");
  step ("back");

  /* Night Mode's choice: System default, Off, On */
  step ("settings:theme");
  g_assert_nonnull (dialog ());
  g_assert_cmpuint (count_class (dialog (), "tg-cell"), ==, 3);
  shot ("night-mode");
  g_assert_true (vg_tg_choice_pick (window, 2));
  pump (400);
  {
    g_autofree char *theme = g_settings_get_string (settings, "theme");

    g_assert_cmpstr (theme, ==, "dark");
  }
  g_assert_cmpstr (vg_tg_cell_get_value (cell_titled (vg_window_get_top_page (window), "Night Mode")), ==, "On");
  shot ("chat-dark");
  g_settings_set_string (settings, "theme", "light");
  pump (300);
  step ("back");

  step ("settings:swipe");
  g_assert_cmpuint (count_class (dialog (), "tg-cell"), ==, 6);
  shot ("swipe");
  step ("back");
  g_assert_null (dialog ());
  step ("back");

  step ("settings:privacy");
  page = vg_window_get_top_page (window);
  g_assert_cmpstr (vg_tg_cell_get_value (cell_titled (page, "Passcode Lock")), ==, "Off");
  g_assert_nonnull (cell_titled (page, "Delete what was kept"));
  shot ("privacy");
  step ("back");
  step ("settings:passcode");
  g_assert_nonnull (cell_titled (vg_window_get_top_page (window), "Set a PIN"));
  shot ("passcode");
  step ("back");
  step ("back");

  step ("settings:notifications");
  g_assert_nonnull (cell_titled (vg_window_get_top_page (window), "Message Preview"));
  shot ("notifications");
  step ("back");

  step ("settings:data");
  page = vg_window_get_top_page (window);
  g_assert_nonnull (cell_titled (page, "Storage Usage"));
  g_assert_nonnull (cell_titled (page, "When using mobile data"));
  g_assert_nonnull (cell_titled (page, "When connected on Wi-Fi"));
  /* the auto-download as it comes: nothing to reset */
  g_assert_null (cell_titled (page, "Reset Auto-Download Settings"));
  shot ("data");
  g_settings_set_string (settings, "download-photos-wifi", "never");
  pump (200);
  g_assert_nonnull (cell_titled (page, "Reset Auto-Download Settings"));
  g_settings_reset (settings, "download-photos-wifi");
  pump (200);
  g_assert_null (cell_titled (page, "Reset Auto-Download Settings"));
  step ("back");

  step ("settings:storage");
  page = vg_window_get_top_page (window);
  g_assert_nonnull (cell_titled (page, "Clear Cache"));
  g_assert_nonnull (first_class (page, "tg-slider-row"));
  shot ("storage");
  step ("back");
  step ("settings:download-wifi");
  shot ("download-wifi");
  step ("back");
  step ("back");

  step ("settings:logout");
  page = vg_window_get_top_page (window);
  g_assert_nonnull (cell_titled (page, "Set a Passcode"));
  g_assert_nonnull (cell_titled (page, "Clear Cache"));
  g_assert_nonnull (cell_titled (page, "Log Out"));
  shot ("logout");
  step ("back");
}

/* ---- Devices ---- */

static int
sessions (void)
{
  GtkWidget *page = with_data (window, "vg-sessions");

  return page ? vg_sessions_page_count (page) : -1;
}

static void
check_devices (void)
{
  GtkWidget *page;

  step ("settings:devices");
  WAIT_FOR (sessions () == 4, 5);
  pump (300);
  page = with_data (window, "vg-sessions");
  g_assert_nonnull (cell_titled (page, "VibeOS"));
  g_assert_nonnull (cell_titled (page, "iPhone 15"));
  g_assert_nonnull (cell_titled (page, "Terminate All Other Sessions"));
  g_assert_cmpstr (vg_tg_cell_get_value (cell_titled (page, "If inactive for")), ==, "6 months");
  shot ("devices");

  /* the first other one: its alert, terminated */
  step ("settings:devices-terminate:0");
  WAIT_FOR (dialog () != NULL, 5);
  shot ("terminate");
  press ("Terminate");
  WAIT_FOR (sessions () == 3, 5);
  pump (200);
  g_assert_null (cell_titled (with_data (window, "vg-sessions"), "iPhone 15"));
  step ("back");

  /* the time an unused one lives */
  step ("settings:devices-ttl");
  WAIT_FOR (dialog () != NULL, 5);
  g_assert_cmpuint (count_class (dialog (), "tg-cell"), ==, 5);
  shot ("ttl");
  g_assert_true (vg_tg_choice_pick (window, 1));
  WAIT_FOR (g_strcmp0 (vg_tg_cell_get_value (cell_titled (with_data (window, "vg-sessions"), "If inactive for")),
                       "1 month") == 0, 5);
  pump (300);
  step ("back");

  /* all the others */
  step ("settings:devices-terminate-all");
  WAIT_FOR (dialog () != NULL, 5);
  press ("Terminate");
  WAIT_FOR (sessions () == 1, 5);
  pump (300);
  page = with_data (window, "vg-sessions");
  g_assert_null (cell_titled (page, "Terminate All Other Sessions"));
  g_assert_null (cell_titled (page, "MacBook Pro"));
  shot ("devices-alone");
  step ("back");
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

  app = gtk_application_new ("vibeos.VibeGramSettingsTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  /* the day theme for the pictures (the system's may be night here), the night one at the end */
  g_settings_set_string (vg_app ()->settings, "theme", "light");
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  /* before signing in: Settings without the account's parts */
  step ("login:");
  step ("settings");
  pump (400);
  g_assert_null (cell_titled (window, "Account"));
  g_assert_null (cell_titled (window, "Devices"));
  g_assert_null (cell_titled (window, "Chat Folders"));
  g_assert_nonnull (cell_titled (window, "Chat Settings"));
  shot ("signed-out");
  step ("back");

  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1500);

  check_main ();
  check_account ();
  check_pages ();
  /* right to left, as in Hebrew: the cells mirrored */
  gtk_widget_set_default_direction (GTK_TEXT_DIR_RTL);
  step ("settings");
  shot ("rtl-main");
  step ("settings:privacy");
  /* a note in English goes to the right too (TextInfoPrivacyCell's gravity RIGHT), not to its own start */
  g_assert_cmpint (gtk_label_get_justify (GTK_LABEL (first_class (vg_window_get_top_page (window), "tg-info-cell"))),
                   ==, GTK_JUSTIFY_RIGHT);
  shot ("rtl-privacy");
  step ("settings:devices");
  pump (600);
  shot ("rtl-devices");
  step ("settings:theme");
  shot ("rtl-night-mode");
  step ("back");
  gtk_widget_set_default_direction (GTK_TEXT_DIR_LTR);
  step ("settings:privacy");
  g_assert_cmpint (gtk_label_get_justify (GTK_LABEL (first_class (vg_window_get_top_page (window), "tg-info-cell"))),
                   ==, GTK_JUSTIFY_LEFT);
  step ("back");
  check_devices ();
  g_settings_set_string (vg_app ()->settings, "theme", "dark");
  step ("settings");
  pump (600);
  shot ("main-dark");
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
