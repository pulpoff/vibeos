/* FmPicker: a Files window as the file chooser of other apps (the portal's FileChooser, fm-portal.c): the same
 * browser, the same list, with the type filter an app asked for, and a bar at the bottom instead of the selection's
 * actions.
 *
 *   OPEN       a tap on a file returns it; with `multiple`, a tap starts a selection and the bar's button returns it
 *   FOLDER     only folders show; the bar's button returns the folder the window is in
 *   SAVE       the bar has the name to save under (a tap on a file puts its name there); an existing file asks first
 *   SAVE_FILES as FOLDER: the folder the files go in (the names were asked for by the app)
 *
 * The result is given once: the files (GFile), or NULL when the user cancelled or closed the window. */
#pragma once

#include <gio/gio.h>

#include "fm-filter.h"
#include "fm-item.h"
#include "fm-window.h"

G_BEGIN_DECLS

typedef struct _FmPicker FmPicker;

typedef enum {
  FM_PICK_OPEN,
  FM_PICK_FOLDER,
  FM_PICK_SAVE,
  FM_PICK_SAVE_FILES,
} FmPickMode;

typedef struct {
  FmPickMode mode;
  gboolean multiple;            /* OPEN: more than one file */
  char *accept_label;           /* the bar's button, or NULL for the mode's own */
  GPtrArray *filters;           /* FmFilter, owned by the request */
  int filter;                   /* the one in use: an index in @filters, or -1 for every file */
  char *folder;                 /* the folder to start in (a path), or NULL */
  char *name;                   /* SAVE: the name to start with, or NULL */
  GPtrArray *names;             /* SAVE_FILES: the names (char *) the files will have */
} FmPickRequest;

/* @files: GFile, or NULL; @filter: the filter in use (an index in the request's filters, or -1) */
typedef void (*FmPickDone) (GPtrArray *files, int filter, gpointer data);

FmPickRequest *fm_pick_request_new  (FmPickMode mode);
void           fm_pick_request_free (FmPickRequest *request);

/* makes the window @shell's a chooser; @request is the picker's from then on */
FmPicker  *fm_picker_attach   (FmShell *shell, FmPickRequest *request, FmPickDone done, gpointer data);
/* the window is going: an answer not given yet is "cancelled" */
void       fm_picker_free     (FmPicker *picker);
/* the user (or the app, with Request.Close) cancelled */
void       fm_picker_cancel   (FmPicker *picker);

/* what the window's lists and bars tell the picker */
gboolean   fm_picker_activate (FmPicker *picker, FmItem *item);   /* TRUE: the picker took the tap */
void       fm_picker_update   (FmPicker *picker);                 /* the bars again */

G_END_DECLS
