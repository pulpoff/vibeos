/* The Settings page and its pickers, built and clicked through on a display: every row of the page, then every row
 * of the list it opens. Needs a display (GDK_BACKEND=broadway under gtk4-broadwayd, or any); without one it is
 * skipped. GSETTINGS_SCHEMA_DIR names the folder with the compiled schema, GSETTINGS_BACKEND=memory keeps it off the
 * user's settings. */
#include "term-settings.h"

#include <gtk/gtk.h>

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    g_main_context_iteration (NULL, FALSE);
}

static void
collect (GtkWidget *widget, GPtrArray *rows)
{
  if (VIBEOS_IS_LIST_ROW (widget))
    g_ptr_array_add (rows, g_object_ref (widget));
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    collect (c, rows);
}

int
main (void)
{
  GSettingsSchemaSource *source;
  g_autoptr (GSettingsSchema) schema = NULL;
  g_autoptr (GSettings) settings = NULL;
  GtkWidget *window, *stack;
  g_autoptr (GPtrArray) rows = g_ptr_array_new_with_free_func (g_object_unref);

  if (!gtk_init_check ())
    return 77;
  source = g_settings_schema_source_get_default ();
  schema = source ? g_settings_schema_source_lookup (source, "vibeos.Terminal", TRUE) : NULL;
  if (!schema)
    return 77;
  settings = g_settings_new_full (schema, NULL, NULL);

  window = gtk_window_new ();
  gtk_window_set_default_size (GTK_WINDOW (window), 360, 720);
  stack = vibeos_page_stack_new ();
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (stack), gtk_label_new ("the terminal"));
  gtk_window_set_child (GTK_WINDOW (window), stack);
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  term_settings_open (VIBEOS_PAGE_STACK (stack), settings);
  pump (800);
  collect (stack, rows);
  g_printerr ("the page has %u rows\n", rows->len);
  g_assert_cmpuint (rows->len, >=, 4);

  for (guint i = 0; i < rows->len; i++)
    {
      g_autoptr (GPtrArray) options = g_ptr_array_new_with_free_func (g_object_unref);

      g_signal_emit_by_name (g_ptr_array_index (rows, i), "clicked");
      pump (800);
      collect (stack, options);
      g_printerr ("row %u opened a list: %u rows in the tree\n", i, options->len);
      for (guint j = rows->len; j < options->len && j < rows->len + 40; j++)
        {
          g_signal_emit_by_name (g_ptr_array_index (options, j), "clicked");
          pump (100);
        }
      vibeos_page_stack_pop (VIBEOS_PAGE_STACK (stack));
      pump (800);
    }
  g_printerr ("done\n");
  return 0;
}
