/* vg-app: what VibeGram's windows share, made once at startup (vg-main.c): the TDLib client, the store of chats and
 * users, the pictures, the local history, the chat lock, the voice player and the settings. */
#pragma once

#include "vg-history.h"
#include "vg-lock.h"
#include "vg-media.h"
#include "vg-store.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

typedef struct _VgVoice VgVoice;

typedef struct {
  GtkApplication *app;
  GSettings      *settings;
  VgTd           *td;
  VgStore        *store;
  VgMedia        *media;
  VgHistory      *history;
  VgLock         *lock;
  VgVoice        *voice;
  char           *data_dir;     /* ~/.local/share/vibeos-vibegram (VIBEGRAM_DATA_DIR) */
  char           *cache_dir;    /* ~/.cache/vibeos-vibegram (VIBEGRAM_CACHE_DIR) */
  gboolean        fake;         /* the fake backend, not TDLib */
  gboolean        has_credentials;
  char           *td_error;     /* why TDLib could not be loaded, or NULL */
  gint64          shown_chat;   /* the chat on screen, in a window that has the focus (no notification for it) */
  gboolean        held;         /* the app holds itself to run with no window */
  double          text_scale;   /* Settings > Text size: a chat's messages at this many times the system's size */
  guint           text_layouts; /* counts the changes of the text (its size, the system's Font size, Bold text or
                                 * font): a layout made before the last one is made again */
} VgApp;

VgApp   *vg_app             (void);

/* ghost mode's parts: each is the mode on and that part of it on */
gboolean vg_ghost_read      (void);
gboolean vg_ghost_typing    (void);
gboolean vg_ghost_online    (void);
/* the online status as the windows' focus and ghost mode say */
void     vg_app_update_online (gboolean active);

/* everything made, and TDLib started (vg-main.c, the UI test) */
void     vg_app_setup       (GtkApplication *app);
/* TDLib closed, the history pruned: the app ends */
void     vg_app_shutdown    (void);
/* the autostart entry, there while running in the background is on and an account is signed in */
void     vg_app_update_autostart (void);

G_END_DECLS
