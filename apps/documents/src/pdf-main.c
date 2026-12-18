/* vibeos-documents: Documents. One window; a file given (by Files, on the command line) opens in it. Started by its
 * D-Bus name too (DBusActivatable). */
#include <glib/gi18n.h>
#include <locale.h>
#include <vibeos.h>

#include "pdf-window.h"

static PdfShell *
window_of (GtkApplication *app)
{
  GtkWindow *window = gtk_application_get_active_window (app);

  if (window)
    return pdf_window_get_shell (window);
  return pdf_window_new (app);
}

static void
startup (GApplication *app)
{
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/Documents/style.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()), "/vibeos/Documents/icons");
}

static void
activate (GApplication *app)
{
  PdfShell *shell = window_of (GTK_APPLICATION (app));

  gtk_window_present (shell->window);
}

static void
open_files (GApplication *app, GFile **files, int n_files, const char *hint)
{
  PdfShell *shell = window_of (GTK_APPLICATION (app));

  gtk_window_present (shell->window);
  /* one document at a time: the first */
  if (n_files > 0)
    pdf_shell_open (shell, files[0]);
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  setlocale (LC_ALL, "");
  bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
  bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
  textdomain (GETTEXT_PACKAGE);
  g_set_application_name (_("Documents"));
  app = gtk_application_new ("vibeos.Documents", G_APPLICATION_HANDLES_OPEN);
  g_signal_connect (app, "startup", G_CALLBACK (startup), NULL);
  g_signal_connect (app, "activate", G_CALLBACK (activate), NULL);
  g_signal_connect (app, "open", G_CALLBACK (open_files), NULL);
  return g_application_run (G_APPLICATION (app), argc, argv);
}
