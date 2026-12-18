/* Recordings: a voice note recorded with what was said written under it by the phone's own speech recognition
 * (libvibeos-speech, nothing sent anywhere), and a recording's player in the editor. */
#pragma once

#include <gtk/gtk.h>

#include "nt-app.h"

G_BEGIN_DECLS

/* the recorder over the window: it listens until the speaker stops (or Done is tapped), then adds the recording to
 * `note` and what was said to its text; `done` runs after (with nothing added when it was cancelled) */
void       nt_voice_record (GtkWidget *parent, NtApp *app, NtNote *note, GCallback done, gpointer data);
/* a recording's row: play and pause, where it is, its length; `remove` (or NULL) gets a delete button */
GtkWidget *nt_audio_row    (const char *path, double duration, GCallback remove, gpointer data);

G_END_DECLS
