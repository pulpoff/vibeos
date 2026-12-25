/* vg-files: the files of messages (documents, audio files, videos, photos) received in a chat: their downloads,
 * opening them and saving copies of them, and the icon of their type.
 *
 * A download asked for goes into TDLib's list of downloads (addFileToDownloads, TDLib 1.8.72's DownloadManager),
 * which TDLib keeps in its database: one under way when the app ends goes on by itself at the next start, and one
 * paused stays paused (toggleDownloadIsPaused). Cancel takes it out of the list and deletes what came of it
 * (removeFileFromDownloads). The list is read once signed in (searchFileDownloads), so that a download is known as
 * paused after a restart too.
 *
 * Downloaded, a file is TDLib's, in its files folder, and Settings > Storage's limit and Keep media apply to it as to
 * any other (vg-storage.h). Saved (Save to Downloads, Save as…) it is a copy outside TDLib's folder, never deleted by
 * VibeGram: a file over the storage limit says so as it starts to download. */
#pragma once

#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VG_FILE_REMOTE,             /* not downloaded */
  VG_FILE_DOWNLOADING,
  VG_FILE_PAUSED,             /* partly downloaded, not going on */
  VG_FILE_DONE,               /* all here */
} VgFileState;

/* the message's file: a photo's largest size, else its file */
const VgFileInfo *vg_files_of        (VgMessage *message);
/* where the file is (the store's newer copy of it), and how much of it has come (0..1) */
VgFileState vg_files_state           (VgMessage *message, double *progress);

/* downloads it, or goes on with a paused download */
void        vg_files_download        (GtkWidget *from, VgMessage *message);
void        vg_files_pause           (VgMessage *message);
/* stops it, and deletes what has come */
void        vg_files_cancel          (VgMessage *message);
/* a tap on a file: opened when it is here, paused while it downloads, downloaded (or resumed) otherwise */
void        vg_files_activate        (GtkWidget *from, VgMessage *message);
/* opened in the app the system has for it */
void        vg_files_open            (GtkWidget *from, VgMessage *message);
/* a copy in the Downloads folder, under a name not taken yet ("Report (1).pdf"); downloaded first when it is not
 * here, and copied once it is */
void        vg_files_save_to_downloads (GtkWidget *from, VgMessage *message);
/* a copy where the file dialog says */
void        vg_files_save_as         (GtkWidget *from, VgMessage *message);
/* a copy at `dest` (Save as…'s end, and the tests'); downloaded first when it is not here */
void        vg_files_save_to         (GtkWidget *from, VgMessage *message, GFile *dest);

/* the Downloads folder (XDG's, else ~/Downloads) */
char       *vg_files_downloads_dir   (void);
/* `dir`/`name`, or "NAME (1).EXT" ... when that is taken; a name with a folder in it loses it */
char       *vg_files_unique_path     (const char *dir, const char *name);
/* the icon of the file's type, by its name's extension or its MIME type: vg-file-pdf-symbolic ... vg-file-symbolic */
const char *vg_files_type_icon       (const char *name, const char *mime);
/* its type in a word, for the size's line ("PDF", "ZIP"); NULL when the name says nothing */
char       *vg_files_type_label      (const char *name);

/* TDLib's list of downloads read again (once signed in, vg-app.c) */
void        vg_files_restore         (void);
/* saves waiting for their download, for the tests */
guint       vg_files_pending_saves   (void);

G_END_DECLS
