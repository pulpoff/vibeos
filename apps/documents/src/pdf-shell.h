/* PdfShell: what the window's parts share: the window, its pages (the library at the root, a document read over it,
 * Settings and Text view over that), the settings, the recent files, the snackbar. pdf-window.c makes it. */
#pragma once

#include <gtk/gtk.h>
#include <vibeos.h>

#include "pdf-recent.h"

G_BEGIN_DECLS

typedef struct _PdfShell PdfShell;

struct _PdfShell {
  GtkWindow *window;
  GtkApplication *app;
  GSettings *settings;           /* NULL in a build tree without the schema */
  PdfRecent *recent;
  VibeosPageStack *pages;
  GtkWidget *library;
  GtkWidget *snackbar;
  VibeosLayout *layout;
  char *cover_dir;               /* the first pages kept as covers, by the file's URI */
};

/* opens a file: asks for its password if it has one, says so if it cannot be read */
void        pdf_shell_open          (PdfShell *shell, GFile *file);
/* the recent files written soon (a moment's changes at once) */
void        pdf_shell_save_recent   (PdfShell *shell);
gboolean    pdf_shell_remembers     (PdfShell *shell);
void        pdf_shell_open_settings (PdfShell *shell);
void        pdf_shell_snackbar      (PdfShell *shell, const char *text);
/* the cover kept for a file (a PNG), NULL when there is none */
char       *pdf_shell_cover_path    (PdfShell *shell, const char *uri);
gboolean    pdf_shell_get_boolean   (PdfShell *shell, const char *key, gboolean fallback);
char       *pdf_shell_get_string    (PdfShell *shell, const char *key, const char *fallback);

extern const VibeosAboutInfo pdf_about;

G_END_DECLS
