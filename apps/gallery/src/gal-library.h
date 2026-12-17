/* GalLibrary: every photo and video on the device (gal-media.h's scan), kept up to date.
 *
 * The scan runs in a thread, with the cache of when each file was taken, so that only new and changed files are read.
 * Every folder it went through is watched (GFileMonitor), and the folders searched from too, for one that is made
 * later (a first photo makes ~/Pictures/Camera); so are mounts, for a card's DCIM folder. A change scans again, once,
 * half a second after the last one, and "changed" says the media are new. */
#pragma once

#include <gio/gio.h>
#include "gal-media.h"

G_BEGIN_DECLS

#define GAL_TYPE_LIBRARY (gal_library_get_type ())
G_DECLARE_FINAL_TYPE (GalLibrary, gal_library, GAL, LIBRARY, GObject)

GalLibrary *gal_library_get_default (void);
/* every item, newest first (borrowed; replaced at each "changed"), or NULL before the first scan has ended */
GPtrArray  *gal_library_get_media   (GalLibrary *self);
/* scans again, soon */
void        gal_library_refresh     (GalLibrary *self);
/* items deleted by the app (their paths): out of the media at once, together, without waiting for the folders' change */
void        gal_library_remove      (GalLibrary *self, GPtrArray *paths);

/* Signals: "changed" () */

G_END_DECLS
