/* The drawer: Notes, Reminders, the labels (with Edit to change them, and Create new label), Archive, Trash and
 * Settings. On a phone (a window under 600 dp) it slides over the screen from ☰ and is dragged away; on a wider window
 * a rail of its icons stands at the window's start, its ☰ opening the whole drawer over it, as a tablet's notes app
 * has it. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"
#include "nt-query.h"

G_BEGIN_DECLS

typedef struct _NtDrawer NtDrawer;

typedef enum {
  NT_DRAWER_VIEW,               /* a view (and its label) */
  NT_DRAWER_EDIT_LABELS,
  NT_DRAWER_SETTINGS,
} NtDrawerPick;

typedef void (*NtDrawerPicked) (NtDrawerPick pick, NtView view, const char *label_id, gpointer data);

NtDrawer  *nt_drawer_new         (NtApp *app, NtDrawerPicked picked, gpointer data);
void       nt_drawer_free        (NtDrawer *self);
/* the layer over the window's content (the scrim and the panel) */
GtkWidget *nt_drawer_get_layer   (NtDrawer *self);
/* the rail of a wide window, for the window to place at its start */
GtkWidget *nt_drawer_get_rail    (NtDrawer *self);
void       nt_drawer_open        (NtDrawer *self, gboolean open);
gboolean   nt_drawer_is_open     (NtDrawer *self);
void       nt_drawer_set_current (NtDrawer *self, NtView view, const char *label_id);
/* the labels changed */
void       nt_drawer_refresh     (NtDrawer *self);

G_END_DECLS
