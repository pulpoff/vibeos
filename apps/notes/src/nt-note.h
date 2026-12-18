/* A note: its title and text or its checklist, its colour and background, labels, pin, archive and trash, its
 * reminder and its attachments (pictures, drawings, recordings), and how it is written to and read from its file.
 *
 * Plain data, no GTK, so the tests link it alone. A note is reference counted; the store (nt-store.h) owns the notes
 * it has loaded and the app changes them in the main thread only, then asks the store to save them. */
#pragma once

#include <glib.h>
#include <json-glib/json-glib.h>

G_BEGIN_DECLS

/* the format of a note's file; a newer one is read as far as it is understood */
#define NT_NOTE_FORMAT 1

/* the note colours, in the palette's order (the editor's colour row and the search's colours) */
typedef enum {
  NT_COLOR_DEFAULT,
  NT_COLOR_RED,
  NT_COLOR_ORANGE,
  NT_COLOR_YELLOW,
  NT_COLOR_GREEN,
  NT_COLOR_TEAL,
  NT_COLOR_BLUE,
  NT_COLOR_DARK_BLUE,
  NT_COLOR_PURPLE,
  NT_COLOR_PINK,
  NT_COLOR_BROWN,
  NT_COLOR_GREY,
  NT_N_COLORS
} NtColor;

/* the backgrounds: a band of drawings at the foot of the note, on its colour */
typedef enum {
  NT_BACKGROUND_NONE,
  NT_BACKGROUND_GROCERIES,
  NT_BACKGROUND_FOOD,
  NT_BACKGROUND_MUSIC,
  NT_BACKGROUND_RECIPES,
  NT_BACKGROUND_NOTES,
  NT_BACKGROUND_PLACES,
  NT_BACKGROUND_TRAVEL,
  NT_BACKGROUND_VIDEO,
  NT_BACKGROUND_CELEBRATION,
  NT_N_BACKGROUNDS
} NtBackground;

typedef enum {
  NT_REPEAT_NONE,
  NT_REPEAT_DAILY,
  NT_REPEAT_WEEKLY,
  NT_REPEAT_MONTHLY,
  NT_REPEAT_YEARLY,
  NT_N_REPEATS
} NtRepeat;

typedef enum {
  NT_ATTACHMENT_IMAGE,
  NT_ATTACHMENT_DRAWING,
  NT_ATTACHMENT_AUDIO,
} NtAttachmentKind;

/* a checklist's item */
typedef struct {
  char    *id;
  char    *text;
  gboolean checked;
  int      indent;        /* 0, or 1 for an item under the one before it */
} NtItem;

typedef struct {
  NtAttachmentKind kind;
  char   *file;           /* its name in the note's folder of attachments */
  char   *strokes;        /* a drawing's strokes (nt-ink.h), to draw on again; NULL for the others */
  int     width, height;  /* a picture's or a drawing's size, for its place before it is loaded */
  double  duration;       /* a recording's, in seconds */
  gint64  created;        /* µs since the epoch */
} NtAttachment;

typedef struct {
  gint64   time;          /* seconds since the epoch; 0: no reminder */
  NtRepeat repeat;
  gint64   fired;         /* the occurrence last notified (seconds), 0 for none */
} NtReminder;

typedef struct _NtNote NtNote;

struct _NtNote {
  char        *id;
  char        *title;
  char        *text;
  gboolean     is_list;
  GPtrArray   *items;          /* NtItem, in their order */
  NtColor      color;
  NtBackground background;
  GPtrArray   *labels;         /* the labels' ids (char *) */
  gboolean     pinned;
  gboolean     archived;
  gint64       trashed;        /* when it went to the Trash, seconds; 0 while it is not there */
  gint64       created;        /* µs */
  gint64       edited;         /* µs */
  double       order;          /* its place among the notes: the larger, the nearer the top */
  gboolean     checked_collapsed;  /* its checked items folded away */
  NtReminder   reminder;
  GPtrArray   *attachments;    /* NtAttachment */
  /* the store's: what was last written or read, to tell its own writes from another program's */
  char        *saved;
};

NtNote     *nt_note_new                (const char *id);
NtNote     *nt_note_ref                (NtNote *note);
void        nt_note_unref              (NtNote *note);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (NtNote, nt_note_unref)

/* a copy with a new id and everything else the same (the attachments' names too: the store copies the files) */
NtNote     *nt_note_copy               (const NtNote *note, const char *new_id);

/* nothing in it worth keeping: no title, text, items, attachments or reminder */
gboolean    nt_note_is_empty           (const NtNote *note);
gboolean    nt_note_has_label          (const NtNote *note, const char *label_id);
void        nt_note_set_label          (NtNote *note, const char *label_id, gboolean on);
gboolean    nt_note_has_attachment     (const NtNote *note, NtAttachmentKind kind);
/* http(s) links in its title, text or items */
gboolean    nt_note_has_url            (const NtNote *note);

/* ---- the checklist ---- */
NtItem     *nt_item_new                (const char *text, gboolean checked);
void        nt_item_free               (NtItem *item);
/* a new item at `index` (-1: the end) */
NtItem     *nt_note_insert_item        (NtNote *note, int index, const char *text);
int         nt_note_item_index         (const NtNote *note, const char *item_id);
NtItem     *nt_note_find_item          (const NtNote *note, const char *item_id);
void        nt_note_remove_item        (NtNote *note, const char *item_id);
/* moves the item (and the items indented under it) to just before `before_id` (NULL: the end) */
void        nt_note_move_item          (NtNote *note, const char *item_id, const char *before_id);
/* checks or unchecks; an item with items under it takes them along, and checking one under another that is
 * checked leaves it be */
void        nt_note_check_item         (NtNote *note, const char *item_id, gboolean checked);
void        nt_note_set_indent         (NtNote *note, const char *item_id, int indent);
void        nt_note_uncheck_all        (NtNote *note);
void        nt_note_delete_checked     (NtNote *note);
guint       nt_note_count_checked      (const NtNote *note);
/* the order to show the items in: with `checked_last`, the unchecked first and the checked after them, each in
 * their own order; otherwise the note's order. An array of NtItem (not owned) */
GPtrArray  *nt_note_items_in_view      (const NtNote *note, gboolean checked_last);
/* "Show checkboxes": each line of the text an item. "Hide checkboxes": the items as lines of text, the checked ones
 * too (their checks are lost, as when a list is made text) */
void        nt_note_to_list            (NtNote *note);
void        nt_note_to_text            (NtNote *note);

/* the note as text: its title, a blank line and its text or items ("☐ milk", "☑ eggs"), for sending */
char       *nt_note_to_plain_text      (const NtNote *note);

/* ---- attachments ---- */
NtAttachment *nt_attachment_new        (NtAttachmentKind kind, const char *file);
void        nt_attachment_free         (NtAttachment *attachment);
NtAttachment *nt_note_find_attachment  (const NtNote *note, const char *file);

/* ---- its file ---- */
char       *nt_note_to_json            (const NtNote *note);
/* NULL with `error` set when `json` is not a note */
NtNote     *nt_note_from_json          (const char *json, gssize length, GError **error);
/* the note's editable content (title, text, items, colour, background) as a string, for the editor's undo */
char       *nt_note_content_snapshot   (const NtNote *note);
gboolean    nt_note_restore_snapshot   (NtNote *note, const char *snapshot);

/* the names written in the files */
const char *nt_color_to_string         (NtColor color);
NtColor     nt_color_from_string       (const char *name);
const char *nt_background_to_string    (NtBackground background);
NtBackground nt_background_from_string (const char *name);
const char *nt_repeat_to_string        (NtRepeat repeat);
NtRepeat    nt_repeat_from_string      (const char *name);

G_END_DECLS
