/* Settings (nt-settings.h). */
#include "nt-settings.h"
#include "nt-window.h"

#include <glib/gi18n.h>
#include <vibeos.h>
#include <vibeos-locale.h>

typedef struct {
  NtApp *app;
  GtkWidget *page, *theme_row, *time_rows[3];
} Page;

static const char *const time_keys[3] = { NT_KEY_MORNING, NT_KEY_AFTERNOON, NT_KEY_EVENING };
static const char *const themes[] = { "system", "light", "dark" };

static void
page_free (Page *p)
{
  g_signal_handlers_disconnect_by_data (p->app->settings, p);
  g_free (p);
}

static const char *
theme_name (guint i)
{
  const char *names[] = { _ ("System default"), _ ("Light"), _ ("Dark") };

  return names[MIN (i, 2)];
}

static guint
theme_index (Page *p)
{
  g_autofree char *theme = g_settings_get_string (p->app->settings, NT_KEY_THEME);

  for (guint i = 0; i < G_N_ELEMENTS (themes); i++)
    if (!g_strcmp0 (theme, themes[i]))
      return i;
  return 0;
}

static char *
time_text (Page *p, guint i)
{
  g_autofree char *value = g_settings_get_string (p->app->settings, time_keys[i]);
  int hour = 8, minute = 0;
  g_autoptr(GDateTime) t = NULL;

  sscanf (value ? value : "", "%d:%d", &hour, &minute);
  t = g_date_time_new_local (2026, 1, 1, CLAMP (hour, 0, 23), CLAMP (minute, 0, 59), 0);
  return vibeos_format_time (t);
}

static void
show_values (Page *p)
{
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (p->theme_row), theme_name (theme_index (p)));
  for (guint i = 0; i < 3; i++)
    {
      g_autofree char *text = time_text (p, i);

      vibeos_list_row_set_value (VIBEOS_LIST_ROW (p->time_rows[i]), text);
    }
}

static void
on_theme_picked (GtkWidget *picker, guint index, gpointer data)
{
  Page *p = data;

  g_settings_set_string (p->app->settings, NT_KEY_THEME, themes[MIN (index, 2)]);
}

static void
on_theme_back (GtkWidget *picker)
{
  nt_window_pop (picker);
}

static void
on_theme_row (GtkWidget *row, Page *p)
{
  const char *labels[] = { theme_name (0), theme_name (1), theme_name (2), NULL };
  GtkWidget *picker = vibeos_settings_picker_new (_ ("Theme"), labels, theme_index (p), on_theme_picked, p);

  nt_window_push (p->page, picker);
}

typedef struct {
  Page *page;
  guint index;
} TimeRow;

static void
on_time_chosen (int hour, int minute, gpointer data)
{
  TimeRow *t = data;
  g_autofree char *value = g_strdup_printf ("%02d:%02d", hour, minute);

  g_settings_set_string (t->page->app->settings, time_keys[t->index], value);
}

static void
on_time_row (GtkWidget *row, Page *p)
{
  guint i = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "nt-index"));
  g_autofree char *value = g_settings_get_string (p->app->settings, time_keys[i]);
  int hour = 8, minute = 0;
  TimeRow *t = g_new0 (TimeRow, 1);

  sscanf (value ? value : "", "%d:%d", &hour, &minute);
  t->page = p;
  t->index = i;
  vibeos_time_picker_dialog (row, CLAMP (hour, 0, 23), CLAMP (minute, 0, 59), on_time_chosen, t, g_free);
}

static void
on_changed (GSettings *settings, const char *key, Page *p)
{
  show_values (p);
}

GtkWidget *
nt_settings_page (NtApp *app)
{
  Page *p = g_new0 (Page, 1);
  GtkWidget *content, *group;
  const char *time_names[3] = { _ ("Morning"), _ ("Afternoon"), _ ("Evening") };

  p->app = app;
  p->page = vibeos_settings_page_new (_ ("Settings"), &content);
  g_object_set_data_full (G_OBJECT (p->page), "nt-settings", p, (GDestroyNotify) page_free);

  group = vibeos_settings_group (content, _ ("Display options"));
  vibeos_settings_row_switch (group, NULL, _ ("Add new items to bottom"), NULL, app->settings, NT_KEY_NEW_ITEMS_BOTTOM);
  vibeos_settings_row_switch (group, NULL, _ ("Move ticked items to bottom"), NULL, app->settings,
                              NT_KEY_CHECKED_BOTTOM);
  p->theme_row = vibeos_list_row_new (_ ("Theme"), NULL);
  g_signal_connect (p->theme_row, "clicked", G_CALLBACK (on_theme_row), p);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), p->theme_row);

  group = vibeos_settings_group (content, _ ("Reminder defaults"));
  for (guint i = 0; i < 3; i++)
    {
      p->time_rows[i] = vibeos_list_row_new (time_names[i], NULL);
      g_object_set_data (G_OBJECT (p->time_rows[i]), "nt-index", GUINT_TO_POINTER (i));
      g_signal_connect (p->time_rows[i], "clicked", G_CALLBACK (on_time_row), p);
      vibeos_card_list_append (VIBEOS_CARD_LIST (group), p->time_rows[i]);
    }
  vibeos_settings_note (content, _ ("Your notes are kept on this device only, in your home folder."));
  g_signal_connect (app->settings, "changed", G_CALLBACK (on_changed), p);
  show_values (p);
  (void) on_theme_back;
  return p->page;
}
