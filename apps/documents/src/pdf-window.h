/* The app's window (pdf-shell.h's PdfShell is what its parts share) */
#pragma once

#include "pdf-shell.h"

G_BEGIN_DECLS

PdfShell *pdf_window_new       (GtkApplication *app);
PdfShell *pdf_window_get_shell (GtkWindow *window);

G_END_DECLS
