/* NtStore: the notes and labels, kept on the phone in files of their own, read at start and written as they change.
 *
 *   DIR/notes/ID.json        one note (nt-note.h), written whole: a temporary file, synced, renamed over it, so a
 *                            crash or a full disk leaves the old note or the new one, never half of one
 *   DIR/notes/ID.json.bak    the note as it was before its last write (a hard link to the old file: no copy)
 *   DIR/attachments/ID/      its pictures, drawings and recordings
 *   DIR/labels.json          the labels, written the same way
 *   DIR/damaged/             a file that could not be read, moved there (never deleted) when the note came back
 *                            from its .bak or could not
 *
 * DIR is ~/.local/share/vibeos-notes. Writes are queued to one thread of their own, in order, the newest of a file's
 * pending writes replacing the older ones; nt_store_flush () waits for them. Notes in the Trash for seven days are
 * deleted for good (nt_store_expire_trash).
 *
 * Another program's change to a note's file (a second store on the same folder) is read again and announced, told
 * from the store's own writes by their content.
 *
 * Signals: "note-added" (NtNote *), "note-changed" (NtNote *), "note-removed" (const char *id), "labels-changed" (). */
#pragma once

#include <gio/gio.h>

#include "nt-note.h"

G_BEGIN_DECLS

#define NT_TRASH_DAYS 7

typedef struct {
  char *id;
  char *name;
} NtLabel;

#define NT_TYPE_STORE (nt_store_get_type ())
G_DECLARE_FINAL_TYPE (NtStore, nt_store, NT, STORE, GObject)

/* the store of the notes in `dir`, read now (made when missing) */
NtStore    *nt_store_new                 (const char *dir, GError **error);
/* the same for a program that only reads them beside the app (the reminder service): nothing is ever written,
 * renamed or deleted, a damaged note is read from its backup in memory only */
NtStore    *nt_store_new_reader          (const char *dir, GError **error);
/* ~/.local/share/vibeos-notes */
char       *nt_store_default_dir         (void);
const char *nt_store_get_dir             (NtStore *self);
/* follows other programs' changes to the folder (a GFileMonitor; the app's own store, not the tests') */
void        nt_store_watch               (NtStore *self);

/* every note (NtNote, the store's), in no order */
GPtrArray  *nt_store_get_notes           (NtStore *self);
NtNote     *nt_store_lookup              (NtStore *self, const char *id);
/* the notes whose files could not be read at start: brought back from their backup, and lost (their files kept in
 * damaged/) */
guint       nt_store_get_recovered       (NtStore *self);
guint       nt_store_get_lost            (NtStore *self);

/* a new note, at the top of the others, the store's from now on (not written until saved) */
NtNote     *nt_store_create              (NtStore *self);
/* writes the note (queued), as it is now; "note-changed" is emitted */
void        nt_store_save                (NtStore *self, NtNote *note);
/* the same, its edited time now */
void        nt_store_touch               (NtStore *self, NtNote *note);
/* gone for good, with its attachments; "note-removed" */
void        nt_store_delete              (NtStore *self, NtNote *note);
/* a copy at the top of the others, its attachments copied, saved; returned (the store's) */
NtNote     *nt_store_copy                (NtStore *self, NtNote *note);
/* the Trash: in (now, unpinned) and out again */
void        nt_store_trash               (NtStore *self, NtNote *note, gint64 now);
void        nt_store_restore             (NtStore *self, NtNote *note);
/* the notes in the Trash for NT_TRASH_DAYS days or more by `now` deleted; how many. And when the next will be
 * (seconds, 0 for none) */
guint       nt_store_expire_trash        (NtStore *self, gint64 now);
gint64      nt_store_next_expiry         (NtStore *self);
/* every note in the Trash deleted */
void        nt_store_empty_trash         (NtStore *self);
/* puts the note at the top (the largest order) or right above `before` */
void        nt_store_move_to_top         (NtStore *self, NtNote *note);
void        nt_store_move_before         (NtStore *self, NtNote *note, NtNote *before);

/* waits for the queued writes */
void        nt_store_flush               (NtStore *self);

/* ---- attachments ---- */
/* the folder of a note's attachments, made */
char       *nt_store_attachment_dir      (NtStore *self, NtNote *note);
char       *nt_store_attachment_path     (NtStore *self, NtNote *note, const char *file);
/* a new name for a file in the note's folder: PREFIX-TIME-RANDOM.EXT */
char       *nt_store_new_attachment_name (NtStore *self, NtNote *note, const char *prefix, const char *ext);
/* `source` copied into the note's folder and added to it; the attachment, or NULL with `error` set */
NtAttachment *nt_store_import            (NtStore *self, NtNote *note, NtAttachmentKind kind, const char *source,
                                          GError **error);
/* the attachment taken off the note and its files deleted (the note is not saved) */
void        nt_store_remove_attachment   (NtStore *self, NtNote *note, NtAttachment *attachment);

/* ---- labels ---- */
/* NtLabel, by name */
GPtrArray  *nt_store_get_labels          (NtStore *self);
NtLabel    *nt_store_find_label          (NtStore *self, const char *id);
/* by name, ignoring case */
NtLabel    *nt_store_find_label_by_name  (NtStore *self, const char *name);
/* a new label, or the one with that name already; NULL for an empty name */
NtLabel    *nt_store_add_label           (NtStore *self, const char *name);
/* FALSE when another label has that name, or it is empty */
gboolean    nt_store_rename_label        (NtStore *self, NtLabel *label, const char *name);
/* gone from every note too (those are saved) */
void        nt_store_delete_label        (NtStore *self, NtLabel *label);

/* ---- for the tests ---- */
/* writes `data` to `path` as the store does (the backup link, then the atomic replace) */
gboolean    nt_store_write_file          (const char *path, const char *data, GError **error);

G_END_DECLS
