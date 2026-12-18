/* What the Gallery does with its photos beyond showing them:
 *
 *   Share       as every VibeOS app shares (Files' Share): the files to the desktop portal's Email interface, as
 *               attachments, the one "send to" the portal backends on Mobian have
 *   wallpaper   asked first (Settings' words), then a copy in ~/.local/share/backgrounds (so that the photo can be
 *               deleted or moved) as the home screen's and the lock screen's picture, light and dark, in place of the
 *               moving one
 *   play        a video handed to the Video Player (or the default app for its type) */
#pragma once

#include <gtk/gtk.h>
#include "gal-media.h"

G_BEGIN_DECLS

/* the window's way to say something short (a snackbar) */
typedef void (*GalToast) (GtkWidget *from, const char *text);

void     gal_actions_init      (GalToast toast);
void     gal_share             (GtkWidget *parent, GPtrArray *media);
void     gal_wallpaper_ask     (GtkWidget *parent, GalMedia *media);
/* sets it without asking (the confirmed part); the copy's path, or NULL with `error` set */
char    *gal_wallpaper_set     (const char *path, GError **error);
void     gal_play              (GtkWidget *parent, GalMedia *media);

G_END_DECLS
