/* vg-attach: photos, videos, sounds and files sent from the device, from the composer's paperclip (vg-chat-page.c).
 *
 *   the menu      Gallery, File, Audio
 *   Gallery       a sheet of the newest photos and videos on the device (the Camera's, the screenshots, the Pictures
 *                 and Videos folders), thumbnails decoded off the main thread and cached (vg_media_get_local); a tap
 *                 selects (in order, numbered), and Send sends them with a caption: two or more as albums of ten at
 *                 most. "Browse files…" picks others (GtkFileDialog: on VibeOS, the Files app's picker)
 *   File          GtkFileDialog, any file: sent as a document
 *   Audio         GtkFileDialog, sounds: sent as audio, its length, title and performer from its tags
 *   before Send   what was picked, its size, and why it cannot go: a file over Telegram's limit (2000 MiB, 4000 with
 *                 Premium) is refused before anything is uploaded; a picture too large for a photo (over 10 MB, its
 *                 sides over 10000 px together, or longer than 20 times its width) goes as a file
 *   sending       the file as it is (no conversion): inputMessagePhoto, inputMessageVideo (its size, length, a frame
 *                 of it as the thumbnail, streamable when it is an MP4), inputMessageAudio, inputMessageDocument;
 *                 its bubble shows the upload, with a ring that cancels it (deleteMessages), and a message that
 *                 failed sends again from its bubble (resendMessages)
 *
 * Nothing is sent before Send. */
#pragma once

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef enum {
  VG_ATTACH_MEDIA,            /* photos and videos (other files among them go as documents) */
  VG_ATTACH_FILE,             /* any file, as a document */
  VG_ATTACH_AUDIO,            /* sounds, as audio */
} VgAttachKind;

/* something was sent from `page`: its reply is cleared and its end shown. The page is held weakly: no call once it is
 * gone */
typedef void (*VgAttachSent) (GtkWidget *page);

/* the paperclip's menu, at `anchor` */
void      vg_attach_menu      (GtkWidget *anchor, GtkWidget *page, gint64 chat_id, gint64 reply_to, VgAttachSent sent);
/* one of its entries: "gallery", "file" or "audio" */
void      vg_attach_open      (GtkWidget *page, const char *entry, gint64 chat_id, gint64 reply_to, VgAttachSent sent);
/* files picked (the file dialog's, or a test's): the sheet that shows them, with a caption and Send */
void      vg_attach_picked    (GtkWidget *page, VgAttachKind kind, const char *const *paths, gint64 chat_id,
                               gint64 reply_to, VgAttachSent sent);
/* the largest file the account may send */
gint64    vg_attach_limit     (void);

/* a message not sent yet, not sent after all (its upload stopped); one that failed, sent again */
void      vg_attach_cancel    (gint64 chat_id, gint64 message_id);
void      vg_attach_retry     (GtkWidget *from, gint64 chat_id, gint64 message_id);

/* the tests: a step on the sheet open in `window` (select:N, caption:TEXT, send, close); FALSE when there is none, or
 * Send cannot be pressed */
gboolean  vg_attach_step      (GtkWidget *window, const char *what);

typedef struct {
  guint     items;            /* the gallery's, or the files picked */
  guint     pictures;         /* those whose picture shows */
  guint     durations;        /* the videos whose length shows on them */
  guint     selected;
  gboolean  can_send;
  char     *note;             /* the line over Send ("" for none) */
  char    **paths;            /* the items', in order */
} VgAttachState;

/* the sheet open in `window`: FALSE when there is none; clear it with vg_attach_state_clear */
gboolean  vg_attach_get_state   (GtkWidget *window, VgAttachState *state);
void      vg_attach_state_clear (VgAttachState *state);

G_END_DECLS
