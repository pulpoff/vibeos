/* The keyboard focus around libvibeos's pressables and switches, on a display (test-live-theme.sh: a headless weston
 * of the test's own). They take the focus, so that Tab, Space and Enter and a screen reader reach every one of them
 * (normal-r1 P1-5), but the focus GTK and libvibeos hand out by themselves passes them by, as it did before they took
 * it at all (vibeos-focus-private.h):
 *   - a window first shown focuses its text field, under Back and rows, or nothing where it has none;
 *   - Tab then reaches Back, every row and the switch of a split row, in that order, and the focused one is pressed
 *     by its activate signal (Space and Enter);
 *   - a page pushed by touch whose own grab_focus looks into it focuses its field, not a button before it, or leaves
 *     the focus alone; pushed from the keyboard, its first control;
 *   - a dialog presented by touch takes the focus itself; from the keyboard, its first button has it. */
#include "vibeos.h"

static int clicks;

/* a page whose grab_focus gives the focus to the first of its children that takes it, as an app's page may */
typedef GtkBox TestPage;
typedef GtkBoxClass TestPageClass;
G_DEFINE_TYPE (TestPage, test_page, GTK_TYPE_BOX)

static gboolean
test_page_grab_focus (GtkWidget *widget)
{
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    if (gtk_widget_grab_focus (c))
      return TRUE;
  return FALSE;
}

static void
test_page_class_init (TestPageClass *klass)
{
  GTK_WIDGET_CLASS (klass)->grab_focus = test_page_grab_focus;
}

static void
test_page_init (TestPage *self)
{
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self), GTK_ORIENTATION_VERTICAL);
}

/* such a page: a button and, with `field`, an entry under it */
static GtkWidget *
form_new (gboolean field, GtkWidget **button, GtkWidget **entry)
{
  GtkWidget *page = g_object_new (test_page_get_type (), NULL);

  *button = vibeos_pressable_new (gtk_label_new ("Edit"));
  gtk_box_append (GTK_BOX (page), *button);
  *entry = NULL;
  if (field)
    {
      *entry = gtk_entry_new ();
      gtk_box_append (GTK_BOX (page), *entry);
    }
  return page;
}

static void
on_clicked (GtkWidget *widget, gpointer data)
{
  clicks++;
}

static gboolean
timed_out (gpointer data)
{
  *(gboolean *) data = TRUE;
  return G_SOURCE_REMOVE;
}

/* the main loop run until `widget` is laid out (Tab goes by where things are), for at most 5 s */
static void
lay_out (GtkWidget *widget)
{
  gboolean late = FALSE;
  guint timeout = g_timeout_add (5000, timed_out, &late);

  while (!late && gtk_widget_get_width (widget) <= 0)
    g_main_context_iteration (NULL, TRUE);
  g_assert_false (late);
  g_source_remove (timeout);
}

/* the window shown, as GTK does it: its first focus is given then; then laid out */
static void
show (GtkWidget *window)
{
  gtk_window_present (GTK_WINDOW (window));
  lay_out (gtk_window_get_child (GTK_WINDOW (window)));
}

/* a page: its top bar with Back, a switch row, a row, a split switch row and, with `field`, an entry under them */
static GtkWidget *
page_new (gboolean field, GtkWidget **back, GtkWidget **rows, GtkWidget **entry)
{
  GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *bar = vibeos_top_bar_new ("Page");
  GtkWidget *cards = vibeos_card_list_new ();

  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  gtk_box_append (GTK_BOX (page), bar);
  rows[0] = vibeos_list_row_new ("Speak", "Replies are spoken");
  vibeos_list_row_set_switch (VIBEOS_LIST_ROW (rows[0]), FALSE);
  rows[1] = vibeos_list_row_new ("Language", "What Vibe hears");
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (rows[1]));
  g_signal_connect (rows[1], "clicked", G_CALLBACK (on_clicked), NULL);
  rows[2] = vibeos_list_row_new ("Hotspot", NULL);
  vibeos_list_row_set_switch (VIBEOS_LIST_ROW (rows[2]), TRUE);
  for (int i = 0; i < 3; i++)
    vibeos_card_list_append (VIBEOS_CARD_LIST (cards), rows[i]);
  gtk_box_append (GTK_BOX (page), cards);
  if (field)
    {
      *entry = gtk_entry_new ();
      gtk_box_append (GTK_BOX (page), *entry);
    }
  /* Back: the top bar's only pressable */
  *back = NULL;
  for (GtkWidget *c = gtk_widget_get_first_child (bar); c && !*back; c = gtk_widget_get_next_sibling (c))
    if (VIBEOS_IS_PRESSABLE (c))
      *back = c;
  g_assert_nonnull (*back);
  return page;
}

static GtkWidget *
focus_of (GtkWidget *window)
{
  return gtk_window_get_focus (GTK_WINDOW (window));
}

/* where Tab goes next, as the key does it */
static GtkWidget *
tab (GtkWidget *window)
{
  gtk_window_set_focus_visible (GTK_WINDOW (window), TRUE);
  g_assert_true (gtk_widget_child_focus (window, GTK_DIR_TAB_FORWARD));
  return focus_of (window);
}

static gboolean
inside (GtkWidget *widget, GtkWidget *ancestor)
{
  return widget && (widget == ancestor || gtk_widget_is_ancestor (widget, ancestor));
}

static void
test_window_field (void)
{
  GtkWidget *window = gtk_window_new (), *back, *rows[3], *entry;

  gtk_window_set_child (GTK_WINDOW (window), page_new (TRUE, &back, rows, &entry));
  show (window);
  /* the field, as before the pressables above it took the focus; no ring */
  g_assert_true (inside (focus_of (window), entry));
  g_assert_false (gtk_window_get_focus_visible (GTK_WINDOW (window)));
  gtk_window_destroy (GTK_WINDOW (window));
}

static void
test_window_none (void)
{
  GtkWidget *window = gtk_window_new (), *back, *rows[3], *entry, *focus;

  gtk_window_set_child (GTK_WINDOW (window), page_new (FALSE, &back, rows, &entry));
  show (window);
  /* nothing focused, as before: no pressable or switch took it */
  g_assert_null (focus_of (window));

  /* Tab: Back, the switch row, the row, the split row and its switch */
  g_assert_true (tab (window) == back);
  focus = tab (window);
  g_assert_true (inside (focus, rows[0]) && VIBEOS_IS_PRESSABLE (focus));
  g_assert_cmpint (gtk_accessible_get_accessible_role (GTK_ACCESSIBLE (focus)), ==, GTK_ACCESSIBLE_ROLE_SWITCH);
  focus = tab (window);
  g_assert_true (inside (focus, rows[1]));
  /* Space and Enter: the activate signal */
  clicks = 0;
  g_assert_true (gtk_widget_activate (focus));
  g_assert_cmpint (clicks, ==, 1);
  focus = tab (window);
  g_assert_true (inside (focus, rows[2]) && VIBEOS_IS_PRESSABLE (focus));
  focus = tab (window);
  g_assert_true (inside (focus, rows[2]) && VIBEOS_IS_SWITCH (focus));
  /* and round again */
  g_assert_true (tab (window) == back);
  gtk_window_destroy (GTK_WINDOW (window));
}

static void
test_pages (void)
{
  GtkWidget *window = gtk_window_new (), *stack = vibeos_page_stack_new ();
  GtkWidget *back, *rows[3], *entry = NULL, *page, *button;

  vibeos_page_stack_set_transition (VIBEOS_PAGE_STACK (stack), VIBEOS_PAGE_TRANSITION_NONE);
  gtk_window_set_child (GTK_WINDOW (window), stack);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (stack), page_new (FALSE, &back, rows, &entry));
  show (window);
  g_assert_null (focus_of (window));

  /* by touch: the page's field, not the button before it */
  page = form_new (TRUE, &button, &entry);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (stack), page);
  g_assert_true (inside (focus_of (window), entry));
  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (stack));

  /* by touch, a page with no field: its button does not take the focus */
  gtk_window_set_focus (GTK_WINDOW (window), NULL);
  page = form_new (FALSE, &button, &entry);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (stack), page);
  g_assert_false (inside (focus_of (window), page));
  vibeos_page_stack_pop (VIBEOS_PAGE_STACK (stack));

  /* from the keyboard (Back focused by Tab): the page's first control */
  gtk_window_set_focus (GTK_WINDOW (window), NULL);
  g_assert_true (tab (window) == back);
  page = form_new (TRUE, &button, &entry);
  vibeos_page_stack_push (VIBEOS_PAGE_STACK (stack), page);
  g_assert_true (focus_of (window) == button);
  gtk_window_destroy (GTK_WINDOW (window));
}

/* a window showing a page, with a dialog presented over it once the focus is `keyboard`'s: Back's after Tab, or none */
static VibeosDialog *
dialog_over (gboolean keyboard, GtkWidget **window)
{
  GtkWidget *back, *rows[3], *entry;
  VibeosDialog *dialog = vibeos_dialog_new ("Delete?");

  *window = gtk_window_new ();
  vibeos_window_set_content (GTK_WINDOW (*window), page_new (FALSE, &back, rows, &entry));
  show (*window);
  if (keyboard)
    g_assert_true (tab (*window) == back);
  vibeos_dialog_add_button (dialog, "Cancel", VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, "Delete", VIBEOS_RESPONSE_OK);
  vibeos_dialog_present (dialog, *window);
  return dialog;
}

static void
test_dialog (void)
{
  GtkWidget *window, *focus;
  VibeosDialog *dialog;

  /* by touch: the dialog itself, as before its buttons took the focus */
  dialog = dialog_over (FALSE, &window);
  g_assert_true (focus_of (window) == GTK_WIDGET (dialog));
  gtk_window_destroy (GTK_WINDOW (window));

  /* from the keyboard: one of its buttons */
  dialog = dialog_over (TRUE, &window);
  focus = focus_of (window);
  g_assert_true (VIBEOS_IS_PRESSABLE (focus) && inside (focus, GTK_WIDGET (dialog)));
  gtk_window_destroy (GTK_WINDOW (window));
}

int
main (int argc, char **argv)
{
  if (!gtk_init_check ())
    {
      g_printerr ("test-focus: no display\n");
      return 77;
    }
  g_test_init (&argc, &argv, NULL);
  /* (as test-live-theme: libvibeos's @media rules are a warning on GTK before 4.20, not the test's failure) */
  g_log_set_always_fatal (G_LOG_FATAL_MASK | G_LOG_LEVEL_CRITICAL);
  vibeos_init ();
  g_test_add_func ("/focus/window-field", test_window_field);
  g_test_add_func ("/focus/window-none", test_window_none);
  g_test_add_func ("/focus/pages", test_pages);
  g_test_add_func ("/focus/dialog", test_dialog);
  return g_test_run ();
}
