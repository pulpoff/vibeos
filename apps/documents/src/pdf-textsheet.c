/* The Text sheet: see pdf-textsheet.h */
#include "pdf-textsheet.h"

#include <fontconfig/fontconfig.h>
#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <string.h>

#include "pdf-engine.h"

#define SIZE_STEP 2

static const char *const margin_values[] = { "narrow", "normal", "wide", NULL };
/* "Normal" twice, in two contexts: a language may say it of margins and of a spacing in two ways */
static const char *const margin_labels[] = { NC_("margins", "Narrow"), NC_("margins", "Normal"),
                                             NC_("margins", "Wide"), NULL };
static const char *const spacing_values[] = { "compact", "normal", "relaxed", "loose", NULL };
static const char *const spacing_labels[] = { NC_("line spacing", "Compact"), NC_("line spacing", "Normal"),
                                              NC_("line spacing", "Relaxed"), NC_("line spacing", "Loose"), NULL };

static guint
index_of (const char *const *values, const char *value)
{
  for (guint i = 0; values[i]; i++)
    if (!g_strcmp0 (values[i], value))
      return i;
  return 1;
}

void
pdf_text_style_read (PdfShell *shell, PdfTextStyle *style, char **style_font)
{
  g_autofree char *margins = pdf_shell_get_string (shell, "text-margins", "normal");
  g_autofree char *spacing = pdf_shell_get_string (shell, "line-spacing", "normal");

  *style_font = pdf_shell_get_string (shell, "text-font", "");
  style->font = *style_font;
  style->size = shell->settings ? g_settings_get_int (shell->settings, "text-size") : PDF_STYLE_DEFAULT_SIZE;
  style->size = CLAMP (style->size, PDF_STYLE_MIN_SIZE, PDF_STYLE_MAX_SIZE);
  style->margins = index_of (margin_values, margins);
  style->spacing = index_of (spacing_values, spacing);
  style->justify = pdf_shell_get_boolean (shell, "text-justify", TRUE);
  style->hyphenate = pdf_shell_get_boolean (shell, "hyphenation", TRUE);
}

/* ---- the fonts --------------------------------------------------------------------------------------------------- */

static char *
user_language (void)
{
  const char *name = g_get_language_names ()[0];
  gsize length = strcspn (name, ".@");
  char *code;

  if (length == 0 || !strncmp (name, "C", length) || !strncmp (name, "POSIX", length))
    return g_strdup ("en");
  code = g_strndup (name, length);
  /* fontconfig's languages: "pt-br", not "pt_BR" */
  for (char *p = code; *p; p++)
    *p = *p == '_' ? '-' : g_ascii_tolower (*p);
  return code;
}

/* `family` installed, with the letters of `lang` (as Settings checks its fonts) */
static gboolean
covers (const char *family, const char *lang)
{
  FcPattern *pattern = FcPatternBuild (NULL, FC_FAMILY, FcTypeString, (const FcChar8 *) family, (char *) NULL);
  FcObjectSet *objects = FcObjectSetBuild (FC_FAMILY, FC_LANG, (char *) NULL);
  FcFontSet *set = FcFontList (NULL, pattern, objects);
  gboolean found = FALSE;

  for (int i = 0; set && i < set->nfont && !found; i++)
    {
      FcLangSet *langs = NULL;

      if (FcPatternGetLangSet (set->fonts[i], FC_LANG, 0, &langs) == FcResultMatch)
        found = FcLangSetHasLang (langs, (const FcChar8 *) lang) != FcLangDifferentLang;
    }
  if (set)
    FcFontSetDestroy (set);
  FcObjectSetDestroy (objects);
  FcPatternDestroy (pattern);
  return found;
}

GPtrArray *
pdf_text_fonts (void)
{
  g_autofree char *lang = user_language ();
  GPtrArray *fonts = g_ptr_array_new ();

  for (const char *const *f = pdf_reader_fonts; *f; f++)
    if (covers (*f, lang))
      g_ptr_array_add (fonts, (gpointer) *f);
  return fonts;
}

/* ---- the sheet ----------------------------------------------------------------------------------------------------- */

typedef struct {
  PdfShell *shell;
  GtkWidget *sheet;
  GtkWidget *size_row, *smaller, *larger, *font_row, *margins_row, *spacing_row;
  gulong changed;
} Sheet;

static void
update (Sheet *s)
{
  PdfTextStyle style;
  g_autofree char *font = NULL, *size = NULL;

  pdf_text_style_read (s->shell, &style, &font);
  /* Translators: the size of a book's text, in pixels: "18 px" */
  size = g_strdup_printf (_("%d px"), style.size);
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (s->size_row), size);
  gtk_widget_set_sensitive (s->smaller, style.size > PDF_STYLE_MIN_SIZE);
  gtk_widget_set_sensitive (s->larger, style.size < PDF_STYLE_MAX_SIZE);
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->font_row), *font ? font : _("The book's own"));
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->margins_row),
                             g_dpgettext2 (NULL, "margins", margin_labels[style.margins]));
  vibeos_list_row_set_value (VIBEOS_LIST_ROW (s->spacing_row),
                             g_dpgettext2 (NULL, "line spacing", spacing_labels[style.spacing]));
}

static void
on_changed (GSettings *settings, const char *key, Sheet *s)
{
  update (s);
}

static void
sheet_free (Sheet *s)
{
  if (s->changed && s->shell->settings)
    g_signal_handler_disconnect (s->shell->settings, s->changed);
  g_free (s);
}

static void
step_size (Sheet *s, int step)
{
  int size;

  if (!s->shell->settings)
    return;
  size = g_settings_get_int (s->shell->settings, "text-size") + step;
  g_settings_set_int (s->shell->settings, "text-size", CLAMP (size, PDF_STYLE_MIN_SIZE, PDF_STYLE_MAX_SIZE));
}

static void
on_smaller (GtkWidget *button, Sheet *s)
{
  step_size (s, -SIZE_STEP);
}

static void
on_larger (GtkWidget *button, Sheet *s)
{
  step_size (s, SIZE_STEP);
}

/* a page of choices pushed over the sheet's first: a tap sets the key and goes back */
typedef struct {
  Sheet *sheet;
  const char *key;
  char *value;
} Pick;

static void
pick_free (Pick *p)
{
  g_free (p->value);
  g_free (p);
}

static void
on_pick (VibeosListRow *row, Pick *p)
{
  if (p->sheet->shell->settings)
    g_settings_set_string (p->sheet->shell->settings, p->key, p->value);
  vibeos_settings_mark_only (GTK_WIDGET (row));
  vibeos_sheet_back (VIBEOS_SHEET (p->sheet->sheet));
}

static GtkWidget *
pick_row (Sheet *s, GtkWidget *list, const char *key, const char *value, const char *label, gboolean on)
{
  GtkWidget *row = vibeos_list_row_new (label, NULL);
  Pick *p = g_new0 (Pick, 1);

  p->sheet = s;
  p->key = key;
  p->value = g_strdup (value);
  g_object_set_data_full (G_OBJECT (row), "pdf-pick", p, (GDestroyNotify) pick_free);
  vibeos_settings_row_set_mark (row, vibeos_settings_mark_new (on));
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (row), TRUE);
  g_signal_connect (row, "clicked", G_CALLBACK (on_pick), p);
  vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
  return row;
}

static GtkWidget *
pick_page (GtkWidget *list)
{
  GtkWidget *scroller = spongy_scroll_view_new ();

  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 24);
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), list);
  gtk_widget_set_vexpand (scroller, TRUE);
  return scroller;
}

static void
on_font (VibeosListRow *row, Sheet *s)
{
  g_autofree char *now = pdf_shell_get_string (s->shell, "text-font", "");
  g_autoptr (GPtrArray) fonts = pdf_text_fonts ();
  GtkWidget *list = vibeos_card_list_new ();

  pick_row (s, list, "text-font", "", _("The book's own"), !*now);
  for (guint i = 0; i < fonts->len; i++)
    pick_row (s, list, "text-font", fonts->pdata[i], fonts->pdata[i], g_str_equal (now, fonts->pdata[i]));
  vibeos_sheet_push (VIBEOS_SHEET (s->sheet), _("Font"), pick_page (list));
}

static void
choices (Sheet *s, const char *key, const char *title, const char *context, const char *const *values,
         const char *const *labels)
{
  g_autofree char *now = pdf_shell_get_string (s->shell, key, "normal");
  GtkWidget *list = vibeos_card_list_new ();

  for (guint i = 0; values[i]; i++)
    pick_row (s, list, key, values[i], g_dpgettext2 (NULL, context, labels[i]), g_str_equal (now, values[i]));
  vibeos_sheet_push (VIBEOS_SHEET (s->sheet), title, pick_page (list));
}

static void
on_margins (VibeosListRow *row, Sheet *s)
{
  choices (s, "text-margins", _("Margins"), "margins", margin_values, margin_labels);
}

static void
on_spacing (VibeosListRow *row, Sheet *s)
{
  choices (s, "line-spacing", _("Line spacing"), "line spacing", spacing_values, spacing_labels);
}

static GtkWidget *
chevron_row (GtkWidget *group, const char *title, GCallback clicked, Sheet *s)
{
  GtkWidget *row = vibeos_list_row_new (title, NULL);

  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (row));
  g_signal_connect (row, "clicked", clicked, s);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  return row;
}

void
pdf_text_sheet_present (PdfShell *shell, GtkWidget *parent)
{
  Sheet *s = g_new0 (Sheet, 1);
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *group, *buttons, *scroller;

  s->shell = shell;
  s->sheet = vibeos_sheet_new (_("Text"));
  g_object_set_data_full (G_OBJECT (s->sheet), "pdf-text-sheet", s, (GDestroyNotify) sheet_free);
  gtk_widget_add_css_class (content, "pdf-text-sheet");

  group = vibeos_settings_group (content, NULL);
  s->size_row = vibeos_list_row_new (_("Text size"), NULL);
  vibeos_list_row_set_activatable (VIBEOS_LIST_ROW (s->size_row), FALSE);
  buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 4);
  /* Translators: makes a book's text smaller; read out as "Smaller text" */
  s->smaller = vibeos_text_button_new (_("A−"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (s->smaller), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Smaller text"), -1);
  gtk_widget_add_css_class (s->smaller, "pdf-size-smaller");
  g_signal_connect (s->smaller, "clicked", G_CALLBACK (on_smaller), s);
  /* Translators: makes a book's text larger; read out as "Larger text" */
  s->larger = vibeos_text_button_new (_("A+"));
  gtk_accessible_update_property (GTK_ACCESSIBLE (s->larger), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Larger text"), -1);
  gtk_widget_add_css_class (s->larger, "pdf-size-larger");
  g_signal_connect (s->larger, "clicked", G_CALLBACK (on_larger), s);
  gtk_box_append (GTK_BOX (buttons), s->smaller);
  gtk_box_append (GTK_BOX (buttons), s->larger);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), s->size_row);
  s->font_row = chevron_row (group, _("Font"), G_CALLBACK (on_font), s);
  s->margins_row = chevron_row (group, _("Margins"), G_CALLBACK (on_margins), s);
  s->spacing_row = chevron_row (group, _("Line spacing"), G_CALLBACK (on_spacing), s);
  if (shell->settings)
    {
      group = vibeos_settings_group (content, NULL);
      vibeos_settings_row_switch (group, NULL, _("Justify"), _("Lines of a paragraph as wide as the page"),
                                  shell->settings, "text-justify");
      vibeos_settings_row_switch (group, NULL, _("Hyphenation"), _("Long words broken at the end of a line"),
                                  shell->settings, "hyphenation");
    }
  vibeos_list_row_set_end_widget (VIBEOS_LIST_ROW (s->size_row), buttons);
  update (s);
  if (shell->settings)
    s->changed = g_signal_connect (shell->settings, "changed", G_CALLBACK (on_changed), s);
  scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroller), content);
  vibeos_sheet_set_content (VIBEOS_SHEET (s->sheet), scroller);
  vibeos_sheet_present (VIBEOS_SHEET (s->sheet), parent);
}
