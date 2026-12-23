/* One style in every app (the owner, 2026-12-19: "one title style and one search bar height", "not multiple"), on a
 * display (test-live-theme.sh: a headless weston of the test's own, 360 dp wide):
 *   - a title is 22 sp regular, the top bar's and the app bar's alike, 24 dp from the start, or 72 dp after a back
 *     arrow whose glyph's centre is 28 dp in (it was a tonal circle, the title 84 dp in);
 *   - the last button at a bar's end has its glyph's centre 22 dp from the end, in the top bar and in a bar an app
 *     lays out itself (they were 22.17 and 22.0);
 *   - medium is 500 everywhere: a selected row's title too (it was 600);
 *   - a search bar, the open search's row and a search field an app makes itself are 52 dp tall (the bar was 56, the
 *     row 72), their text 16 sp, as every field's (an entry's was 18 sp);
 *   - a filled, a tonal and an outlined button are 40 dp tall, a text button 48 (the dialog's), all 14 sp medium;
 *     a chip is 32 dp, a tab 48, both 14 sp medium;
 *   - one back arrow, libvibeos's (the apps' Material arrow; the bar's was the icon theme's chevron);
 *   - on a tablet's wide screen (the one-style-wide run, 1280 x 800) a search field is a phone's, 360 dp, in the
 *     middle of its row (it took the whole width). */
#include "vibeos.h"

static gboolean
timed_out (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

/* the main loop run until `widget` is laid out, for at most 5 s */
static void
lay_out (GtkWidget *widget)
{
  gboolean late = FALSE;
  guint timeout = g_timeout_add (5000, timed_out, &late);

  while (!late && gtk_widget_get_width (widget) <= 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (late);
  g_source_remove (timeout);
  /* and what that allocation queued */
  while (g_main_context_pending (NULL))
    g_main_context_iteration (NULL, FALSE);
}

static GtkWidget *
window_with (GtkWidget *child)
{
  GtkWidget *window = gtk_window_new ();

  gtk_widget_add_css_class (window, "vibeos");
  gtk_window_set_child (GTK_WINDOW (window), child);
  gtk_window_present (GTK_WINDOW (window));
  lay_out (child);
  return window;
}

/* a widget's box in `ancestor`'s coordinates */
static graphene_rect_t
bounds (GtkWidget *widget, GtkWidget *ancestor)
{
  graphene_rect_t r;

  g_assert_true (gtk_widget_compute_bounds (widget, ancestor, &r));
  return r;
}

/* a label's font: its size in px and its weight */
static void
font_of (GtkWidget *label, double *px, int *weight)
{
  PangoContext *context = gtk_widget_get_pango_context (label);
  const PangoFontDescription *font = pango_context_get_font_description (context);

  *px = pango_font_description_get_size (font) / (double) PANGO_SCALE;
  if (!pango_font_description_get_size_is_absolute (font))
    *px *= 96.0 / 72.0;
  *weight = pango_font_description_get_weight (font);
}

/* a weight as drawn: Bold text adds 300 (vibeos-text.h) */
static int
drawn (int weight)
{
  return weight + (vibeos_bold_text () ? 300 : 0);
}

static GtkWidget *
labelled (const char *text, const char *classes)
{
  GtkWidget *label = gtk_label_new (text);
  g_auto(GStrv) names = g_strsplit (classes, " ", -1);

  for (int i = 0; names[i]; i++)
    gtk_widget_add_css_class (label, names[i]);
  return label;
}

static GtkWidget *
find_class (GtkWidget *widget, const char *css_class)
{
  if (gtk_widget_has_css_class (widget, css_class))
    return widget;
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_class (c, css_class);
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
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    {
      GtkWidget *found = find_type (c, type);
      if (found)
        return found;
    }
  return NULL;
}

static double
scale_sp (void)
{
  return vibeos_font_scale ();
}

/* the titles: one size, one weight, one start */
static void
test_title (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *plain = vibeos_top_bar_new ("Settings"), *sub = vibeos_top_bar_new ("Display");
  GtkWidget *app_bar = labelled ("Clock", "vibeos-app-bar-title"), *window, *title, *back;
  double px, app_px;
  int weight, app_weight;

  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (sub), TRUE);
  /* a settings page's bar asks for the large title, which goes first in its content: no second title style, the
   * large one stays hidden and the bar's own shows from the top of the page */
  vibeos_top_bar_set_large (VIBEOS_TOP_BAR (sub), TRUE);
  gtk_box_append (GTK_BOX (box), plain);
  gtk_box_append (GTK_BOX (box), sub);
  gtk_box_append (GTK_BOX (box), vibeos_top_bar_get_large_title (VIBEOS_TOP_BAR (sub)));
  gtk_box_append (GTK_BOX (box), app_bar);
  window = window_with (box);
  g_assert_false (gtk_widget_get_visible (vibeos_top_bar_get_large_title (VIBEOS_TOP_BAR (sub))));
  g_assert_true (gtk_widget_get_child_visible (find_class (sub, "vibeos-top-bar-title")));
  g_assert_cmpfloat (gtk_widget_get_opacity (find_class (sub, "vibeos-top-bar-title")), ==, 1);

  title = find_class (plain, "vibeos-top-bar-title");
  font_of (title, &px, &weight);
  g_assert_cmpfloat_with_epsilon (px, 22 * scale_sp (), 0.01);
  g_assert_cmpint (weight, ==, drawn (400));
  font_of (app_bar, &app_px, &app_weight);
  g_assert_cmpfloat_with_epsilon (app_px, px, 0.01);
  g_assert_cmpint (app_weight, ==, weight);

  /* without a back arrow 24 dp in; after one 72, the arrow a plain 48 dp target round its glyph, centred 28 dp in */
  g_assert_cmpfloat_with_epsilon (bounds (title, plain).origin.x, 24, 0.01);
  g_assert_cmpfloat_with_epsilon (bounds (find_class (sub, "vibeos-top-bar-title"), sub).origin.x, 72, 0.01);
  back = find_class (sub, "vibeos-top-bar-back");
  g_assert_nonnull (back);
  g_assert_cmpfloat_with_epsilon (bounds (back, sub).size.width, 48, 0.01);
  g_assert_cmpfloat_with_epsilon (bounds (back, sub).size.height, 48, 0.01);
  {
    graphene_rect_t glyph = bounds (find_type (back, GTK_TYPE_IMAGE), sub);
    g_assert_cmpfloat_with_epsilon (glyph.origin.x + glyph.size.width / 2, 28, 0.01);
  }
  gtk_window_destroy (GTK_WINDOW (window));
}

/* the last button at a bar's end: one inset, 22 dp to its glyph's centre */
static void
test_end_inset (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new ("Clock"), *own = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *more, *own_more, *window, *title = labelled ("Clock", "vibeos-top-bar-title");
  graphene_rect_t a, b;

  more = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (bar), "vibeos-more-symbolic");
  gtk_widget_add_css_class (own, "vibeos-app-bar");
  gtk_widget_set_hexpand (title, TRUE);
  gtk_box_append (GTK_BOX (own), title);
  own_more = vibeos_icon_button_new ("vibeos-more-symbolic");
  gtk_widget_add_css_class (own_more, "vibeos-top-bar-end");
  gtk_box_append (GTK_BOX (own), own_more);
  gtk_box_append (GTK_BOX (box), bar);
  gtk_box_append (GTK_BOX (box), own);
  window = window_with (box);

  a = bounds (find_type (more, GTK_TYPE_IMAGE), bar);
  b = bounds (find_type (own_more, GTK_TYPE_IMAGE), own);
  g_assert_cmpfloat_with_epsilon (gtk_widget_get_width (bar) - (a.origin.x + a.size.width / 2), 22, 0.01);
  g_assert_cmpfloat_with_epsilon (gtk_widget_get_width (own) - (b.origin.x + b.size.width / 2), 22, 0.01);
  g_assert_cmpfloat_with_epsilon (VIBEOS_TOP_BAR_END_CENTRE, 22, 0.001);
  gtk_window_destroy (GTK_WINDOW (window));
}

/* medium is 500: a selected row's title as every medium label */
static void
test_medium (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *selected = labelled ("Wi-Fi", "vibeos-list-row-title selected");
  GtkWidget *medium = labelled ("Label", "vibeos-label-large"), *window;
  double px;
  int weight, medium_weight;

  gtk_box_append (GTK_BOX (box), selected);
  gtk_box_append (GTK_BOX (box), medium);
  window = window_with (box);
  font_of (medium, &px, &medium_weight);
  g_assert_cmpint (medium_weight, ==, drawn (500));
  font_of (selected, &px, &weight);
  g_assert_cmpint (weight, ==, medium_weight);
  gtk_window_destroy (GTK_WINDOW (window));
}

/* one search bar: 52 dp, libvibeos's and an app's own field alike, their text and every field's 16 sp */
static void
test_search (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_search_bar_new ("Search settings"), *field = gtk_entry_new (), *entry = gtk_entry_new ();
  GtkWidget *open = vibeos_search_view_new ("Search settings");
  GtkWidget *hint, *window, *field_text, *entry_text;
  double px, field_px, entry_px;
  int weight;

  vibeos_search_view_set_text (VIBEOS_SEARCH_VIEW (open), "a");   /* its ✕ shows */

  gtk_widget_add_css_class (field, "vibeos-search-field");
  gtk_widget_add_css_class (entry, "vibeos-entry");
  gtk_widget_set_valign (field, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (box), bar);
  gtk_box_append (GTK_BOX (box), field);
  gtk_box_append (GTK_BOX (box), entry);
  gtk_box_append (GTK_BOX (box), open);
  window = window_with (box);

  g_assert_cmpint (gtk_widget_get_height (bar), ==, 52);
  /* the hint, and the query once the search is open, where a title starts after the back arrow: 72 dp in */
  g_assert_cmpfloat_with_epsilon (bounds (find_class (bar, "vibeos-search-hint"), bar).origin.x, 72, 0.01);
  g_assert_cmpfloat_with_epsilon (bounds (find_type (open, GTK_TYPE_TEXT), open).origin.x, 72, 0.01);
  /* and its ✕, the row's last button, 22 dp from the end as a bar's */
  {
    GtkWidget *clear = NULL;
    graphene_rect_t r;

    for (GtkWidget *c = gtk_widget_get_first_child (open); c; c = gtk_widget_get_next_sibling (c))
      if (gtk_widget_get_visible (c) && find_type (c, GTK_TYPE_IMAGE) && bounds (c, open).origin.x > 180)
        clear = find_type (c, GTK_TYPE_IMAGE);
    g_assert_nonnull (clear);
    r = bounds (clear, open);
    g_assert_cmpfloat_with_epsilon (gtk_widget_get_width (open) - (r.origin.x + r.size.width / 2), 22, 0.01);
  }
  g_assert_cmpint (gtk_widget_get_height (field), ==, 52);
#ifdef VIBEOS_SEARCH_BAR_HEIGHT
  g_assert_cmpint (VIBEOS_SEARCH_BAR_HEIGHT, ==, 52);
#endif
  /* the open search's row, the back arrow and the field, too */
  {
    GtkWidget *view = g_object_ref_sink (vibeos_search_view_new ("Search settings"));
    int min, nat;

    gtk_widget_measure (view, GTK_ORIENTATION_VERTICAL, 360, &min, &nat, NULL, NULL);
    g_assert_cmpint (nat, ==, 52);
    g_object_unref (view);
  }
  hint = find_class (bar, "vibeos-search-hint");
  font_of (hint, &px, &weight);
  g_assert_cmpfloat_with_epsilon (px, 16 * scale_sp (), 0.01);
  field_text = find_type (field, GTK_TYPE_TEXT);
  entry_text = find_type (entry, GTK_TYPE_TEXT);
  font_of (field_text, &field_px, &weight);
  font_of (entry_text, &entry_px, &weight);
  g_assert_cmpfloat_with_epsilon (field_px, 16 * scale_sp (), 0.01);
  g_assert_cmpfloat_with_epsilon (entry_px, 16 * scale_sp (), 0.01);
  gtk_window_destroy (GTK_WINDOW (window));
}

/* one back arrow: the top bar's and the open search's are libvibeos's own, the apps' Material arrow (not the icon
 * theme's chevron), found, and its mirror image in a right-to-left language */
static void
test_back (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_top_bar_new ("Display"), *open = vibeos_search_view_new ("Search settings"), *window;
  GtkIconTheme *theme = gtk_icon_theme_get_for_display (gdk_display_get_default ());

  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  gtk_box_append (GTK_BOX (box), bar);
  gtk_box_append (GTK_BOX (box), open);
  window = window_with (box);
  g_assert_cmpstr (gtk_image_get_icon_name (GTK_IMAGE (find_type (find_class (bar, "vibeos-top-bar-back"),
                                                                  GTK_TYPE_IMAGE))), ==, "vibeos-back-symbolic");
  g_assert_cmpstr (gtk_image_get_icon_name (GTK_IMAGE (find_type (open, GTK_TYPE_IMAGE))), ==, "vibeos-back-symbolic");
  for (int rtl = 0; rtl < 2; rtl++)
    {
      g_autoptr(GtkIconPaintable) icon = gtk_icon_theme_lookup_icon (theme, "vibeos-back-symbolic", NULL, 24, 1,
                                                                     rtl ? GTK_TEXT_DIR_RTL : GTK_TEXT_DIR_LTR, 0);
      g_autofree char *name = g_file_get_basename (gtk_icon_paintable_get_file (icon));

      g_assert_cmpstr (name, ==, rtl ? "vibeos-back-symbolic-rtl.svg" : "vibeos-back-symbolic.svg");
    }
  gtk_window_destroy (GTK_WINDOW (window));
}

/* a search field: on a phone its row's width; on a tablet's wide screen a phone's, in the middle of its row, where the
 * header keeps room on both sides to take hold of the window by (the owner, 12-19), the bar's pill, an app's own
 * (vibeos_search_clamp_new) and the open search's row alike; the display is the test's (VIBEOS_TEST_WIDTH) */
static void
test_search_width (void)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *bar = vibeos_search_bar_new ("Search settings"), *open = vibeos_search_view_new ("Search settings");
  GtkWidget *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *clamp = vibeos_search_clamp_new (pill), *window;
  graphene_rect_t r;
  double width, row, start;

  gtk_widget_set_hexpand (pill, TRUE);
  gtk_widget_set_size_request (pill, -1, 52);
  vibeos_search_view_set_text (VIBEOS_SEARCH_VIEW (open), "a");
  gtk_box_append (GTK_BOX (box), bar);
  gtk_box_append (GTK_BOX (box), clamp);
  gtk_box_append (GTK_BOX (box), open);
  window = window_with (box);
  width = gtk_widget_get_width (window);
  row = width > VIBEOS_SEARCH_WIDE_WINDOW ? VIBEOS_SEARCH_FIELD_MAX : width;
  start = (width - row) / 2;
  g_assert_cmpint (VIBEOS_SEARCH_WIDE_WINDOW, ==, 720);
  g_assert_cmpint (VIBEOS_SEARCH_FIELD_MAX, ==, 360);
  g_test_message ("window %g wide: the field's row %g, from %g", width, row, start);

  /* the bar's pill: 16 dp in from its row's ends */
  r = bounds (find_class (bar, "vibeos-search-pill"), bar);
  g_assert_cmpfloat_with_epsilon (r.origin.x, start + 16, 0.01);
  g_assert_cmpfloat_with_epsilon (r.size.width, row - 32, 0.01);
  g_assert_cmpfloat_with_epsilon (bounds (find_class (bar, "vibeos-search-hint"), bar).origin.x, start + 72, 0.01);
  /* an app's own */
  r = bounds (pill, clamp);
  g_assert_cmpfloat_with_epsilon (r.origin.x, start, 0.01);
  g_assert_cmpfloat_with_epsilon (r.size.width, row, 0.01);
  /* the open search: a phone's row, in the middle on a tablet: the back arrow's glyph 28 dp in, the query 72, the ✕'s
   * glyph 22 dp from the row's end */
  r = bounds (find_type (open, GTK_TYPE_IMAGE), open);
  g_assert_cmpfloat_with_epsilon (r.origin.x + r.size.width / 2, start + 28, 0.01);
  g_assert_cmpfloat_with_epsilon (bounds (find_type (open, GTK_TYPE_TEXT), open).origin.x, start + 72, 0.01);
  {
    GtkWidget *clear = NULL;

    for (GtkWidget *c = gtk_widget_get_first_child (open); c; c = gtk_widget_get_next_sibling (c))
      if (gtk_widget_get_visible (c) && find_type (c, GTK_TYPE_IMAGE) && bounds (c, open).origin.x > 180)
        clear = find_type (c, GTK_TYPE_IMAGE);
    g_assert_nonnull (clear);
    r = bounds (clear, open);
    g_assert_cmpfloat_with_epsilon (start + row - (r.origin.x + r.size.width / 2), 22, 0.01);
  }
  /* on a tablet the header keeps more than 200 dp beside the field */
  if (row < width)
    g_assert_cmpfloat (width - row, >=, 200);
  gtk_window_destroy (GTK_WINDOW (window));
}

/* one set of buttons, one chip, one tab */
static void
test_buttons (void)
{
  const char *pills[] = { "vibeos-filled-button", "vibeos-tonal-button", "vibeos-outlined-button" };
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *buttons[3], *text, *chip, *tab, *window;
  double px;
  int weight;

  for (int i = 0; i < 3; i++)
    {
      buttons[i] = gtk_button_new_with_label ("Install");
      gtk_widget_add_css_class (buttons[i], pills[i]);
      gtk_widget_set_halign (buttons[i], GTK_ALIGN_START);
      gtk_box_append (GTK_BOX (box), buttons[i]);
    }
  text = vibeos_text_button_new ("Cancel");
  gtk_widget_set_halign (text, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (box), text);
  chip = gtk_toggle_button_new_with_label ("Unplayed");
  gtk_widget_add_css_class (chip, "vibeos-chip");
  gtk_widget_set_halign (chip, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (box), chip);
  tab = gtk_toggle_button_new_with_label ("Apps");
  gtk_widget_add_css_class (tab, "vibeos-tab");
  gtk_widget_set_halign (tab, GTK_ALIGN_START);
  gtk_box_append (GTK_BOX (box), tab);
  window = window_with (box);

  for (int i = 0; i < 3; i++)
    {
      g_assert_cmpint (gtk_widget_get_height (buttons[i]), ==, 40);
      font_of (gtk_button_get_child (GTK_BUTTON (buttons[i])), &px, &weight);
      g_assert_cmpfloat_with_epsilon (px, 14 * scale_sp (), 0.01);
      g_assert_cmpint (weight, ==, drawn (500));
    }
  g_assert_cmpint (gtk_widget_get_height (text), ==, 48);
  font_of (vibeos_pressable_get_child (VIBEOS_PRESSABLE (text)), &px, &weight);
  g_assert_cmpfloat_with_epsilon (px, 14 * scale_sp (), 0.01);
  g_assert_cmpint (weight, ==, drawn (500));
  g_assert_cmpint (gtk_widget_get_height (chip), ==, 32);
  g_assert_cmpint (gtk_widget_get_height (tab), ==, 48);
  font_of (gtk_button_get_child (GTK_BUTTON (chip)), &px, &weight);
  g_assert_cmpfloat_with_epsilon (px, 14 * scale_sp (), 0.01);
  g_assert_cmpint (weight, ==, drawn (500));
  font_of (gtk_button_get_child (GTK_BUTTON (tab)), &px, &weight);
  g_assert_cmpfloat_with_epsilon (px, 14 * scale_sp (), 0.01);
  g_assert_cmpint (weight, ==, drawn (500));
  gtk_window_destroy (GTK_WINDOW (window));
}

int
main (int argc, char **argv)
{
  if (!gtk_init_check ())
    {
      g_printerr ("test-one-style: no display\n");
      return 77;
    }
  g_test_init (&argc, &argv, NULL);
  /* (as test-live-theme: libvibeos's @media rules are a warning on GTK before 4.20, not the test's failure) */
  g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
  vibeos_init ();
  {
    g_autoptr(GdkMonitor) monitor = g_list_model_get_item (gdk_display_get_monitors (gdk_display_get_default ()), 0);
    GdkRectangle screen = { 0 };

    if (monitor)
      gdk_monitor_get_geometry (monitor, &screen);
    /* on a tablet's screen (the one-style-wide run) the search's width only: the rest is a phone's */
    if (screen.width <= VIBEOS_SEARCH_WIDE_WINDOW)
      {
        g_test_add_func ("/one-style/title", test_title);
        g_test_add_func ("/one-style/end-inset", test_end_inset);
        g_test_add_func ("/one-style/medium", test_medium);
        g_test_add_func ("/one-style/search", test_search);
        g_test_add_func ("/one-style/buttons", test_buttons);
        g_test_add_func ("/one-style/back", test_back);
      }
    g_test_add_func ("/one-style/search-width", test_search_width);
  }
  return g_test_run ();
}
