/* The app's Settings: see pdf-settings.h */
#include "pdf-settings.h"

#include <glib/gi18n.h>

#include "pdf-library.h"

typedef struct {
  PdfShell *shell;
  const char *key;
  const char *title;
  const char *const *values;
  const char *const *labels;     /* untranslated: N_() */
  GtkWidget *row;
} Choice;

static const char *const modes[] = { "continuous", "paged", NULL };
static const char *const mode_labels[] = { N_("Continuous"), N_("Page by page"), NULL };
static const char *const colors[] = { "system", "original", "dark", "sepia", NULL };
static const char *const color_labels[] = { N_("As the system's theme"), N_("Original"), N_("Dark"), N_("Sepia"), NULL };

static guint
position (Choice *c)
{
  g_autofree char *value = g_settings_get_string (c->shell->settings, c->key);

  for (guint i = 0; c->values[i]; i++)
    if (g_str_equal (c->values[i], value))
      return i;
  return 0;
}

static void
show (Choice *c)
{
  vibeos_list_row_set_summary (VIBEOS_LIST_ROW (c->row), _(c->labels[position (c)]));
}

static void
on_picked (GtkWidget *picker, guint index, gpointer data)
{
  Choice *c = data;

  g_settings_set_string (c->shell->settings, c->key, c->values[index]);
  show (c);
}

static void
on_back (VibeosTopBar *bar, PdfShell *shell)
{
  vibeos_page_stack_pop (shell->pages);
}

static void
on_choice (VibeosListRow *row, Choice *c)
{
  g_autoptr (GStrvBuilder) builder = g_strv_builder_new ();
  g_auto (GStrv) labels = NULL;
  GtkWidget *picker;

  for (guint i = 0; c->labels[i]; i++)
    g_strv_builder_add (builder, _(c->labels[i]));
  labels = g_strv_builder_end (builder);
  picker = vibeos_settings_picker_new (_(c->title), (const char *const *) labels, position (c), on_picked, c);
  g_signal_connect (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (on_back), c->shell);
  vibeos_page_stack_push (c->shell->pages, picker);
}

static void
choice_row (GtkWidget *group, PdfShell *shell, const char *key, const char *title, const char *const *values,
            const char *const *labels)
{
  Choice *c = g_new0 (Choice, 1);

  c->shell = shell;
  c->key = key;
  c->title = title;
  c->values = values;
  c->labels = labels;
  c->row = vibeos_list_row_new (_(title), NULL);
  vibeos_list_row_set_chevron (VIBEOS_LIST_ROW (c->row));
  g_object_set_data_full (G_OBJECT (c->row), "pdf-choice", c, g_free);
  g_signal_connect (c->row, "clicked", G_CALLBACK (on_choice), c);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), c->row);
  show (c);
}

static void
on_clear_answer (VibeosDialog *dialog, int response, PdfShell *shell)
{
  if (response != VIBEOS_RESPONSE_OK)
    return;
  pdf_recent_clear (shell->recent);
  pdf_shell_save_recent (shell);
  pdf_library_refresh (PDF_LIBRARY (shell->library));
  pdf_shell_snackbar (shell, _("Recent files cleared"));
}

static void
on_clear (VibeosListRow *row, PdfShell *shell)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Clear recent files?"));

  vibeos_dialog_set_message (dialog, _("The list is emptied, with where you were in each file and its bookmarks. "
                                       "The files themselves stay where they are."));
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Clear"), VIBEOS_RESPONSE_OK);
  g_signal_connect (dialog, "response", G_CALLBACK (on_clear_answer), shell);
  vibeos_dialog_present (dialog, GTK_WIDGET (row));
}

void
pdf_settings_open (PdfShell *shell)
{
  GtkWidget *page, *content, *group, *row;

  if (!shell->settings)
    return;
  page = vibeos_settings_page_new (_("Settings"), &content);
  g_signal_connect (vibeos_settings_page_get_bar (page), "back", G_CALLBACK (on_back), shell);

  group = vibeos_settings_group (content, _("Reading"));
  choice_row (group, shell, "reading-mode", N_("Scrolling"), modes, mode_labels);
  choice_row (group, shell, "page-colors", N_("Page colours"), colors, color_labels);
  vibeos_settings_row_switch (group, NULL, _("Two pages side by side"),
                              _("On a wide screen held sideways, as a book lies open"), shell->settings, "spreads");
  vibeos_settings_row_switch (group, NULL, _("Keep the screen on"), _("While a document is open"), shell->settings,
                              "keep-screen-on");

  group = vibeos_settings_group (content, _("Library"));
  vibeos_settings_row_switch (group, NULL, _("Remember recent files"),
                              _("Where you left each file, its bookmarks and its first page"), shell->settings,
                              "remember-recent");
  vibeos_settings_row_switch (group, NULL, _("Show the documents on this phone"), _("From Documents and Download"),
                              shell->settings, "show-phone-pdfs");
  row = vibeos_list_row_new (_("Clear recent files"), NULL);
  g_signal_connect (row, "clicked", G_CALLBACK (on_clear), shell);
  vibeos_card_list_append (VIBEOS_CARD_LIST (group), row);
  vibeos_settings_footnote (content, _("A password is never kept. A protected file is listed without its first "
                                       "page, and asks for its password each time it is opened."));
  vibeos_page_stack_push (shell->pages, page);
}
