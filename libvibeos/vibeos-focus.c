/* vibeos-focus: see vibeos-focus-private.h. */
#include "vibeos-focus-private.h"
#include "vibeos-pressable.h"
#include "vibeos-switch.h"

/* the window whose focus is being handed out by itself now: its pressables and switches decline it */
static GtkRoot *quiet;

gboolean
vibeos_focus_declined (GtkWidget *widget)
{
  return quiet && gtk_widget_get_root (widget) == quiet;
}

/* The keyboard is in use in `root`: its focus ring shows, or a pressable or switch has the focus, which only Tab, a
 * screen reader or the app itself gives one (a tap never does: focus-on-click is off) */
static gboolean
keyboard_in_use (GtkRoot *root)
{
  GtkWidget *focus = gtk_root_get_focus (root);

  if (GTK_IS_WINDOW (root) && gtk_window_get_focus_visible (GTK_WINDOW (root)))
    return TRUE;
  return focus && (VIBEOS_IS_PRESSABLE (focus) || VIBEOS_IS_SWITCH (focus));
}

gboolean
vibeos_focus_grab_quietly (GtkWidget *widget)
{
  GtkRoot *root = gtk_widget_get_root (widget), *was = quiet;
  gboolean done;

  if (!root || keyboard_in_use (root))
    return gtk_widget_grab_focus (widget);
  quiet = root;
  done = gtk_widget_grab_focus (widget);
  quiet = was;
  return done;
}

gboolean
vibeos_focus_child_quietly (GtkWidget *widget, GtkDirectionType direction)
{
  GtkRoot *root = gtk_widget_get_root (widget), *was = quiet;
  gboolean done;

  if (!root || keyboard_in_use (root))
    return gtk_widget_child_focus (widget, direction);
  quiet = root;
  done = gtk_widget_child_focus (widget, direction);
  quiet = was;
  return done;
}

/* ---- a window's first focus ------------------------------------------------------------------------------------ */

/* (should the window map without being shown, which GTK does not do) */
static gboolean
end_quiet (gpointer window)
{
  if (quiet == window)
    quiet = NULL;
  g_object_unref (window);
  return G_SOURCE_REMOVE;
}

/* GTK shows a window by mapping it and then, when nothing has the focus, giving it to the first widget that takes it
 * (gtk_window_show): from the map to the end of the show, pressables and switches decline it */
static void
on_window_map (GtkWidget *window, gpointer data)
{
  if (gtk_window_get_focus (GTK_WINDOW (window)) || keyboard_in_use (GTK_ROOT (window)))
    return;
  quiet = GTK_ROOT (window);
  g_idle_add_full (G_PRIORITY_HIGH, end_quiet, g_object_ref (window), NULL);
}

/* (a handler of "show" runs after GTK's own, which has given the focus) */
static void
on_window_show (GtkWidget *window, gpointer data)
{
  if (quiet == GTK_ROOT (window))
    quiet = NULL;
}

void
vibeos_focus_watch_root (GtkWidget *widget)
{
  GtkRoot *root = gtk_widget_get_root (widget);

  if (!GTK_IS_WINDOW (root) || g_object_get_data (G_OBJECT (root), "vibeos-focus-watched"))
    return;
  g_object_set_data (G_OBJECT (root), "vibeos-focus-watched", GINT_TO_POINTER (TRUE));
  g_signal_connect (root, "map", G_CALLBACK (on_window_map), NULL);
  g_signal_connect (root, "show", G_CALLBACK (on_window_show), NULL);
}
