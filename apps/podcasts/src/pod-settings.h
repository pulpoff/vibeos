/* pod-settings: the app's settings (the vibeos.Podcasts schema), and where it keeps its files.
 *
 * The data directory is ~/.local/share/vibeos-podcasts (the database, the episodes), the cache ~/.cache/vibeos-podcasts
 * (pictures, chapters fetched). POD_DATA_DIR and POD_CACHE_DIR in the environment put them elsewhere (the tests). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

typedef enum {
  POD_ENQUEUE_BACK,
  POD_ENQUEUE_FRONT,
  POD_ENQUEUE_AFTER_CURRENT,
} PodEnqueuePosition;

/* what may go over a network that counts the data (mobile data, a hotspot) */
typedef enum {
  POD_NET_REFRESH,
  POD_NET_DOWNLOAD,
  POD_NET_AUTO_DOWNLOAD,
  POD_NET_STREAM,
  POD_NET_IMAGES,
} PodNetUse;

GSettings  *pod_settings            (void);
/* whether the vibeos.Podcasts schema is installed and compiled with every key the app reads (pod_settings aborts the
 * app if it is not); `why` not, in English for the log. Not so while the package is unpacked and dpkg's trigger has
 * not compiled the schemas yet. */
gboolean    pod_settings_available  (char **why);
/* those keys, NULL-terminated */
const char *const *pod_settings_keys (void);
const char *pod_data_dir            (void);
const char *pod_cache_dir           (void);
/* where episodes are downloaded: download-folder, or the data directory's episodes/ */
char       *pod_download_dir        (void);

/* whether `use` may go over the network as it is now: any use on a network that does not count the data, and on one
 * that does what the mobile-* settings allow (or what was allowed for this run of the app, pod_settings_allow_once) */
gboolean    pod_settings_net_allowed (PodNetUse use);
gboolean    pod_settings_net_metered (void);
void        pod_settings_allow_once  (PodNetUse use);

G_END_DECLS
