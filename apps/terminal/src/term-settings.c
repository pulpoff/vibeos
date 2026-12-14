/* The Terminal's Settings: see term-settings.h */
#include "term-settings.h"

#include "term-appearance.h"

#include <glib/gi18n.h>
#include <pango/pangocairo.h>

typedef struct {
  VibeosPageStack *pages;
  GSettings *settings;
  const char *key;
  char *title;
  GStrv labels, values;         /* what the list shows, and what each stores */
  gboolean integer;             /* the key is an integer (the font's size), else a string */
  GtkWidget *row;
} Choice;

static void
choice_free (gpointer data)
{
  Choice *c = data;

  g_object_unref (c->settings);
  g_free (c->title);
  g_strfreev (c->labels);
  g_strfreev (c->values);
  g_free (c);
}

static char *
stored (Choice *c)
{
  return c->integer ? g_strdup_printf ("%d", g_settings_get_int (c->settings, c->key))
                    : g_settings_get_string (c->settings, c->key);
}

/* the position of what is stored in the list (the first, "Default" or black, for a value that is none) */
static guint
position (Choice *c)
{
  g_autofree char *value = stored (c);

  for (guint i = 0; c->values[i]; i++)
    if (!g_strcmp0 (c->values[i], value))
      return i;
  return 0;
}

static void
show (Choice *c)
{
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->row), c->labels[position (c)]);
}

static void
on_picked (GtkWidget *picker, guint index, gpointer data)
{
  Choice *c = data;

  if (c->integer)
    {
      g_settings_set_int (c->settings, c->key, atoi (c->values[index]));
      /* a size chosen here is the text's size: the pinch starts again from it */
      g_settings_reset (c->settings, "font-scale");
    }
  else
    g_settings_set_string (c->settings, c->key, c->values[index]);
  show (c);
}

static void
on_picker_back (VibeosTopBar *bar, VibeosPageStack *pages)
{
  vibeos_page_stack_pop (pages);
}

static void
on_row (VibeosListRow *row, Choice *c)
{
  GtkWidget *picker = vibeos_settings_picker_new (c->title, (const char *const *) c->labels, position (c), on_picked, c);

  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_picker_back), c->pages);
  vibeos_page_stack_push (c->pages, picker);
}

/* a row in @group that picks one of @labels (each storing the same place of @values, both NULL-terminated; taken) */
static void
choice_row (GtkWidget *group, VibeosPageStack *pages, GSettings *settings, const char *key, const char *title,
            GStrv labels, GStrv values, gboolean integer)
{
  Choice *c = g_new0 (Choice, 1);

  c->pages = pages;
  c->settings = g_object_ref (settings);
  c->key = key;
  c->title = g_strdup (title);
  c->labels = labels;
  c->values = values;
  c->integer = integer;
  c->row = vibeos_list_row_new (title, NULL);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (c->row));
  g_object_set_data_full (G_OBJECT (c->row), "term-choice", c, choice_free);
  g_signal_connect (c->row, "clicked", G_CALLBACK (on_row), c);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), c->row);
  show (c);
}

static void
backgrounds (GtkWidget *group, VibeosPageStack *pages, GSettings *settings)
{
  g_autoptr (GStrvBuilder) labels = g_strv_builder_new (), values = g_strv_builder_new ();

  for (guint i = 0; i < term_n_backgrounds; i++)
    {
      g_strv_builder_add (labels, _(term_backgrounds[i].name));
      g_strv_builder_add (values, term_backgrounds[i].id);
    }
  choice_row (group, pages, settings, "background", _("Background"), g_strv_builder_end (labels),
              g_strv_builder_end (values), FALSE);
}

static void
colour_schemes (GtkWidget *group, VibeosPageStack *pages, GSettings *settings)
{
  g_autoptr (GStrvBuilder) labels = g_strv_builder_new (), values = g_strv_builder_new ();

  for (guint i = 0; i < term_n_colour_schemes; i++)
    {
      /* TRANSLATORS: the first colour scheme is the one GNOME's terminal has; the others are named for their makers */
      g_strv_builder_add (labels, i == 0 ? _("GNOME (default)") : term_colour_schemes[i].name);
      g_strv_builder_add (values, term_colour_schemes[i].id);
    }
  choice_row (group, pages, settings, "colors", _("Colours"), g_strv_builder_end (labels),
              g_strv_builder_end (values), FALSE);
}

/* g_ptr_array_sort_values: the compare function is given the elements themselves (g_ptr_array_sort gives pointers to
 * them) */
static int
by_name (gconstpointer a, gconstpointer b)
{
  return g_utf8_collate (a, b);
}

/* the monospace families installed, by name */
static GPtrArray *
monospace_families (void)
{
  GPtrArray *names = g_ptr_array_new_with_free_func (g_free);
  PangoFontFamily **families;
  int n;

  pango_font_map_list_families (pango_cairo_font_map_get_default (), &families, &n);
  for (int i = 0; i < n; i++)
    if (pango_font_family_is_monospace (families[i]))
      g_ptr_array_add (names, g_strdup (pango_font_family_get_name (families[i])));
  g_free (families);
  g_ptr_array_sort_values (names, by_name);
  return names;
}

static void
fonts (GtkWidget *group, VibeosPageStack *pages, GSettings *settings)
{
  g_autoptr (GStrvBuilder) labels = g_strv_builder_new (), values = g_strv_builder_new ();
  g_autoptr (GPtrArray) families = monospace_families ();
  g_autofree char *now = g_settings_get_string (settings, "font-family");

  g_strv_builder_add (labels, _("Default"));
  g_strv_builder_add (values, "");
  /* a family chosen before and not installed now still shows, as itself */
  if (*now)
    {
      gboolean found = FALSE;

      for (guint i = 0; i < families->len; i++)
        found |= !g_strcmp0 (families->pdata[i], now);
      if (!found)
        g_ptr_array_add (families, g_strdup (now));
    }
  for (guint i = 0; i < families->len; i++)
    {
      g_strv_builder_add (labels, families->pdata[i]);
      g_strv_builder_add (values, families->pdata[i]);
    }
  choice_row (group, pages, settings, "font-family", _("Font"), g_strv_builder_end (labels),
              g_strv_builder_end (values), FALSE);
}

static void
sizes (GtkWidget *group, VibeosPageStack *pages, GSettings *settings)
{
  g_autoptr (GStrvBuilder) labels = g_strv_builder_new (), values = g_strv_builder_new ();

  g_strv_builder_add (labels, _("Default"));
  g_strv_builder_add (values, "0");
  for (guint i = 0; i < term_n_font_sizes; i++)
    {
      g_autofree char *number = g_strdup_printf ("%d", term_font_sizes[i]);

      g_strv_builder_add (labels, number);
      g_strv_builder_add (values, number);
    }
  choice_row (group, pages, settings, "font-size", _("Font size"), g_strv_builder_end (labels),
              g_strv_builder_end (values), TRUE);
}

void
term_settings_open (VibeosPageStack *pages, GSettings *settings)
{
  GtkWidget *content, *group;
  GtkWidget *page;

  if (!settings)
    return;
  page = vibeos_settings_page_new (_("Settings"), &content);
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (on_picker_back), pages);
  group = vibeos_settings_group (content, _("Colours"));
  backgrounds (group, pages, settings);
  colour_schemes (group, pages, settings);
  group = vibeos_settings_group (content, _("Text"));
  fonts (group, pages, settings);
  sizes (group, pages, settings);
  vibeos_page_stack_push (pages, page);
}
