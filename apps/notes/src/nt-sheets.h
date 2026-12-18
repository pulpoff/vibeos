/* The bottom sheets the editor and the main screen's selection open: colours and backgrounds, the + sheet, the ⋮
 * sheet, and Send. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

typedef void (*NtSheetColor) (int color, int background, gpointer data);

/* the colour row and, with `backgrounds`, the background row; `picked` gets each pick at once (-1 for the one that
 * did not change). `color` and `background`: the current ones (-1: none, for several notes that differ) */
GtkWidget *nt_sheet_colors      (GtkWidget *parent, int color, int background, gboolean backgrounds,
                                 NtSheetColor picked, gpointer data);

/* a sheet of rows: an icon, a label, an action each; ends at NULL label */
typedef struct {
  const char *icon;
  const char *label;
  void      (*action) (gpointer data);
} NtSheetRow;

GtkWidget *nt_sheet_rows        (GtkWidget *parent, const char *title, const NtSheetRow *rows, gpointer data);

/* Send: as an email (the system's mail app, by the portal), copied as text, or saved as a text file */
void       nt_sheet_send        (GtkWidget *parent, NtStore *store, NtNote *note);

G_END_DECLS
