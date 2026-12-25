/* The Profile tab as Telegram Android's own profile (vg-profile.c), in the app on a headless weston (run-ui.sh) on the
 * fake backend, upright and sideways:
 *   the header: the account's name and "online", the whole header (226 dp) at first;
 *   the rows: the number and the username (no bio yet), their menus copying them, the row bright over the menu's
 *   dim, ⋮ copying the profile's link;
 *   Edit Info: a bio typed there shows as a row of its own, with Edit bio in its menu;
 *   the header folding as the list scrolls, where it can (sideways): let go in between, it settles to the action row
 *   alone, to none (the bar then in the header's colour, opaque), or back to the whole;
 *   Settings from the action row, over the tab;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of them in DIR. */
#include "vg-app.h"
#include "vg-config.h"
#include "vg-format.h"
#include "vg-pages.h"
#include "vg-tg-cells.h"
#include "vg-tg-item-options.h"
#include "vg-window.h"

#include <glib/gstdio.h>
#include <math.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

static GtkWidget *window;
static guint warnings;
static const char *size_name = "phone";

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
  file = g_strdup_printf ("profile-%s-%s.png", size_name, screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  pump (400);
  step (arg);
  g_print ("profile: %s\n", path);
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

static GtkWidget *
profile_page (void)
{
  return first_class (window, "tg-profile");
}

static VgProfileState
state (void)
{
  VgProfileState st;

  g_assert_true (vg_profile_get_state (profile_page (), &st));
  return st;
}

static GtkAdjustment *
adjustment (void)
{
  return spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (first_class (profile_page (), "tg-list-view")));
}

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

static VgTgItemOptions *
open_menu (void)
{
  GtkWidget *menu = find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VG_TYPE_TG_ITEM_OPTIONS);

  return menu ? VG_TG_ITEM_OPTIONS (menu) : NULL;
}

/* a menu's row (vg_tg_item_options_add's), by its label */
static GtkWidget *
find_item (GtkWidget *widget, const char *text)
{
  if (VIBEOS_IS_PRESSABLE (widget) && g_strcmp0 (g_object_get_data (G_OBJECT (widget), "tg-item-label"), text) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_item (child, text);

      if (found)
        return found;
    }
  return NULL;
}

/* the page as it is drawn now, its pixels (BGRA, premultiplied, its width and height in dp); free with g_free */
static guchar *
page_pixels (GtkWidget *page, int *w, int *h)
{
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (page);
  GtkSnapshot *snapshot = gtk_snapshot_new ();
  g_autoptr (GskRenderNode) node = NULL;
  g_autoptr (GdkTexture) texture = NULL;
  guchar *data;

  *w = gtk_widget_get_width (page);
  *h = gtk_widget_get_height (page);
  gdk_paintable_snapshot (paintable, snapshot, *w, *h);
  node = gtk_snapshot_free_to_node (snapshot);
  g_assert_nonnull (node);
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (gtk_widget_get_native (page)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, *w, *h));
  *w = gdk_texture_get_width (texture);
  *h = gdk_texture_get_height (texture);
  data = g_malloc ((gsize) *w * *h * 4);
  gdk_texture_download (texture, data, (gsize) *w * 4);
  return data;
}

/* folded, the bar (56 dp) is one colour where its back arrow, its title and its ⋮ are not: no list under it showing
 * through; strips from 60 dp to 100 dp short of the middle and from 100 dp past it to 60 dp short of the end */
static void
assert_bar_opaque (GtkWidget *page)
{
  int w, h;
  g_autofree guchar *px = page_pixels (page, &w, &h);
  const guchar *first = NULL;
  guint checked = 0;

  for (int y = 4; y < 52; y++)
    for (int x = 60; x < w - 60; x++)
      {
        const guchar *p = px + ((gsize) y * w + x) * 4;

        if (x >= w / 2 - 100 && x < w / 2 + 100)
          continue;
        if (!first)
          first = p;
        for (int c = 0; c < 4; c++)
          if (ABS ((int) p[c] - (int) first[c]) > 2)
            g_error ("the bar at (%d, %d) is %02x%02x%02x%02x, at the strip's start %02x%02x%02x%02x", x, y, p[2], p[1],
                     p[0], p[3], first[2], first[1], first[0], first[3]);
        checked++;
      }
  g_assert_cmpuint (checked, >, 1000);
  /* opaque */
  g_assert_cmpint (first[3], ==, 255);
}

static char *clipboard_text;

static void
on_clipboard (GObject *source, GAsyncResult *result, gpointer data)
{
  clipboard_text = gdk_clipboard_read_text_finish (GDK_CLIPBOARD (source), result, NULL);
  if (!clipboard_text)
    clipboard_text = g_strdup ("");
}

/* the open menu's row `label` pressed: what it put on the clipboard */
static char *
press_item (const char *label)
{
  VgTgItemOptions *menu;
  GtkWidget *item;

  WAIT_FOR ((menu = open_menu ()) != NULL, 5);
  item = find_item (GTK_WIDGET (menu), label);
  g_assert_nonnull (item);
  g_clear_pointer (&clipboard_text, g_free);
  g_signal_emit_by_name (item, "clicked");
  WAIT_FOR (open_menu () == NULL, 5);
  gdk_clipboard_read_text_async (gtk_widget_get_clipboard (window), NULL, on_clipboard, NULL);
  WAIT_FOR (clipboard_text != NULL, 5);
  return g_steal_pointer (&clipboard_text);
}

/* the window as drawn, at the screen's scale */
static GdkTexture *
render (double *scale)
{
  g_autoptr (GdkPaintable) paintable = gtk_widget_paintable_new (window);
  gint64 end = g_get_monotonic_time () + 5 * G_USEC_PER_SEC;
  GskRenderNode *node = NULL;
  GdkTexture *texture;
  int w = 0, h = 0;

  /* a widget's paintable has a picture once the widget has been drawn since the paintable was made */
  while (!node)
    {
      GtkSnapshot *snapshot;

      g_assert_cmpint (g_get_monotonic_time (), <, end);
      gtk_widget_queue_draw (window);
      pump (100);
      w = gtk_widget_get_width (window);
      h = gtk_widget_get_height (window);
      *scale = gdk_surface_get_scale (gtk_native_get_surface (GTK_NATIVE (window)));
      snapshot = gtk_snapshot_new ();
      gtk_snapshot_scale (snapshot, *scale, *scale);
      gdk_paintable_snapshot (paintable, snapshot, w, h);
      node = gtk_snapshot_free_to_node (snapshot);
    }
  texture = gsk_renderer_render_texture (gtk_native_get_renderer (GTK_NATIVE (window)), node,
                                         &GRAPHENE_RECT_INIT (0, 0, round (w * *scale), round (h * *scale)));
  gsk_render_node_unref (node);
  return texture;
}

/* the colour at (x, y) dp of the window */
static GdkRGBA
pixel (GdkTexture *texture, double scale, double x, double y)
{
  int px = (int) (x * scale), py = (int) (y * scale);
  gsize stride = gdk_texture_get_width (texture) * 4;

  g_assert_true (px >= 0 && px < gdk_texture_get_width (texture) && py >= 0 && py < gdk_texture_get_height (texture));
  g_autofree guchar *data = g_malloc (stride * gdk_texture_get_height (texture));
  guchar *at;

  gdk_texture_download (texture, data, stride);
  at = data + py * stride + px * 4;
  /* GDK_MEMORY_DEFAULT: B, G, R, A premultiplied, an opaque window */
  return (GdkRGBA) { at[2] / 255.0, at[1] / 255.0, at[0] / 255.0, at[3] / 255.0 };
}

static void
assert_color (GdkRGBA got, GdkRGBA want, const char *what)
{
  if (fabs (got.red - want.red) > 0.02 || fabs (got.green - want.green) > 0.02 || fabs (got.blue - want.blue) > 0.02)
    g_error ("%s: %.3f %.3f %.3f, not %.3f %.3f %.3f", what, got.red, got.green, got.blue, want.red, want.green,
             want.blue);
}

/* the cell that reads `title` */
static GtkWidget *
find_cell (GtkWidget *widget, const char *title)
{
  if (gtk_widget_has_css_class (widget, "tg-cell") && gtk_widget_get_mapped (widget) &&
      g_strcmp0 (vg_tg_cell_get_title (widget), title) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_cell (child, title);

      if (found)
        return found;
    }
  return NULL;
}

/* where `title`'s row is seen, under the header and in the window (sideways the rows go on under its foot): the
 * middle of that, FALSE when too little of it shows */
static gboolean
row_seen (const char *title, graphene_point_t *at_end, graphene_point_t *beside)
{
  GtkWidget *cell = find_cell (profile_page (), title);
  graphene_rect_t at;
  double top, bottom;

  g_assert_nonnull (cell);
  g_assert_true (gtk_widget_compute_bounds (cell, window, &at));
  top = MAX (at.origin.y, 56 + state ().extra);
  bottom = MIN (at.origin.y + at.size.height, gtk_widget_get_height (window));
  if (bottom - top < 4)
    return FALSE;
  *at_end = GRAPHENE_POINT_INIT (at.origin.x + at.size.width - 6, (top + bottom) / 2);
  *beside = GRAPHENE_POINT_INIT (4, (top + bottom) / 2);
  return TRUE;
}

/* the open menu's row stays as it was before the menu (ItemOptions' scrim view): its end as it was, where the list
 * beside it is dimmed by the menu's 0x1A; `before` is the window before the menu */
static void
check_scrim (const char *title, GdkTexture *before, double scale)
{
  g_autoptr (GdkTexture) after = NULL;
  graphene_point_t at_end, beside;
  GdkRGBA was;
  double dim = 0x1A / 255.0, s;

  if (!row_seen (title, &at_end, &beside))
    {
      g_print ("profile: %s is not seen, its scrim not checked\n", title);
      return;
    }
  after = render (&s);
  assert_color (pixel (after, s, at_end.x, at_end.y), pixel (before, scale, at_end.x, at_end.y), "the row under its menu");
  was = pixel (before, scale, beside.x, beside.y);
  was.red *= 1 - dim;
  was.green *= 1 - dim;
  was.blue *= 1 - dim;
  assert_color (pixel (after, s, beside.x, beside.y), was, "the list beside it");
}

/* ---- the checks ---- */

static void
check_header (void)
{
  VgProfileState st;
  g_autofree char *phone = vg_format_phone ("442079460000");

  step ("profile");
  pump (500);
  g_assert_nonnull (profile_page ());
  st = state ();
  g_assert_cmpstr (st.name, ==, "Pat Example");
  g_assert_cmpstr (st.status, ==, "online");
  g_assert_cmpfloat (st.extra, ==, 226);
  /* the number and the username; no bio yet */
  g_assert_cmpuint (st.n_rows, ==, 2);
  g_assert_cmpstr (st.rows[0], ==, phone);
  g_assert_cmpstr (st.rows[1], ==, "@user1000000");
  g_assert_true (st.more);
  shot ("main");
}

static void
check_menus (void)
{
  g_autofree char *username = NULL, *number = NULL, *link = NULL;
  g_autoptr (GdkTexture) before = NULL;
  double scale;

  before = render (&scale);
  step ("profile:row:1");
  WAIT_FOR (open_menu () != NULL, 5);
  g_assert_cmpuint (vg_tg_item_options_get_n_items (open_menu ()), ==, 1);
  pump (500);
  check_scrim ("@user1000000", before, scale);
  shot ("row-menu");
  username = press_item ("Copy Username");
  g_assert_cmpstr (username, ==, "@user1000000");
  /* editRow copies the number as TDLib has it */
  step ("profile:row:0");
  number = press_item ("Copy");
  g_assert_cmpstr (number, ==, "442079460000");
  step ("profile:more");
  WAIT_FOR (open_menu () != NULL, 5);
  pump (500);
  shot ("more");
  link = press_item ("Copy link to profile");
  g_assert_cmpstr (link, ==, "t.me/user1000000");
}

static void
check_bio (void)
{
  GtkWidget *bio;
  VgProfileState st;

  step ("profile:edit-info");
  pump (600);
  bio = first_class (first_class (vg_window_get_top_page (window), "tg-edit-row"), "tg-edit-cell");
  g_assert_nonnull (bio);
  gtk_editable_set_text (GTK_EDITABLE (bio), "Tea, maps and long walks");
  step ("back");
  WAIT_FOR (state ().n_rows == 3, 5);
  st = state ();
  g_assert_cmpstr (st.rows[1], ==, "Tea, maps and long walks");
  shot ("bio");
  step ("profile:row:1");
  WAIT_FOR (open_menu () != NULL, 5);
  g_assert_cmpuint (vg_tg_item_options_get_n_items (open_menu ()), ==, 2);
  g_assert_nonnull (find_item (GTK_WIDGET (open_menu ()), "Edit bio"));
  vg_tg_item_options_dismiss (open_menu ());
  WAIT_FOR (open_menu () == NULL, 5);
}

/* scrolled to `to` and let go: the header settles at `extra` */
static void
settle_at (double to, double extra)
{
  g_autofree char *arg = g_strdup_printf ("profile:scroll:%g", to);

  step (arg);
  WAIT_FOR (state ().extra == extra, 5);
  pump (300);
}

static void
check_folding (void)
{
  GtkAdjustment *adj = adjustment ();
  double range = gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj);

  g_print ("profile: the list scrolls %g\n", range);
  if (range < 226)
    {
      /* upright the rows leave more room than the header's: the bottom padding is none and the header stays */
      step ("profile:scroll:100");
      pump (500);
      g_assert_cmpfloat (state ().extra, ==, MAX (0, 226 - MIN (100, range)));
      step ("profile:scroll:0");
      return;
    }
  /* 226 - 100 = 126: under 60 % of the header, over 60 % of the row: the row alone */
  settle_at (100, 74);
  shot ("actions-only");
  /* 26: under 60 % of the row: none; the bar in the header's colour, the rows under it */
  settle_at (200, 0);
  assert_bar_opaque (profile_page ());
  shot ("folded");
  /* 176: the whole header again */
  settle_at (50, 226);
}

static void
check_settings (void)
{
  step ("profile:settings");
  pump (600);
  g_assert_true (gtk_widget_has_css_class (vg_window_get_top_page (window), "tg-settings"));
  step ("back");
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

  app = gtk_application_new ("vibeos.VibeGramProfileTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  g_settings_set_string (vg_app ()->settings, "theme", "light");
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);
  if (gtk_widget_get_width (window) > gtk_widget_get_height (window))
    size_name = "sideways";

  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1500);

  check_header ();
  check_menus ();
  check_bio ();
  check_folding ();
  check_settings ();
  /* right to left, as in Hebrew: the rows mirrored */
  gtk_widget_set_default_direction (GTK_TEXT_DIR_RTL);
  step ("profile");
  shot ("rtl");
  gtk_widget_set_default_direction (GTK_TEXT_DIR_LTR);
  g_settings_set_string (vg_app ()->settings, "theme", "dark");
  step ("profile");
  pump (400);
  shot ("dark");
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
