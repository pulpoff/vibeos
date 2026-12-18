/* What the app's parts share: the store, the settings, the window. One app, one window. */
#pragma once

#include <gtk/gtk.h>

#include "nt-store.h"

G_BEGIN_DECLS

#define NT_APP_ID "vibeos.Notes"

typedef struct {
  GtkApplication *app;
  GSettings      *settings;
  NtStore        *store;
  GtkWidget      *window;
} NtApp;

NtApp     *nt_app_get (void);

/* what a new note starts as: the main screen's bar and the editor's + sheet */
typedef enum {
  NT_NEW_TEXT,
  NT_NEW_LIST,
  NT_NEW_DRAWING,
  NT_NEW_RECORDING,
  NT_NEW_IMAGE,
  NT_NEW_PHOTO,
} NtNewKind;

/* GSettings keys */
#define NT_KEY_NEW_ITEMS_BOTTOM   "new-items-bottom"
#define NT_KEY_CHECKED_BOTTOM     "checked-bottom"
#define NT_KEY_THEME              "theme"
#define NT_KEY_LIST_VIEW          "list-view"
#define NT_KEY_MORNING            "morning"
#define NT_KEY_AFTERNOON          "afternoon"
#define NT_KEY_EVENING            "evening"

G_END_DECLS
