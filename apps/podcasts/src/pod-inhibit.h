/* pod-inhibit: logind's sleep inhibitor, in "block" mode, held while it is wanted.
 *
 * Held, the phone does not suspend: logind refuses to, and VibeOS's own sleep daemon (s10e-sleepd) looks for such an
 * inhibitor before it suspends with the screen off, before it turns the Wi-Fi off. The player holds one while an
 * episode plays, the downloader while a download runs. The descriptor is asked for once at a time, and let go as soon
 * as it is no longer wanted, also when logind's answer comes after that.
 *
 * POD_NO_INHIBIT: logind is not asked (tests); what is wanted is still kept. POD_LOGIND_BUS=session: logind is asked
 * on the session bus (a test's own, with a logind of its own). An inhibitor lives as long as the app. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct _PodInhibit PodInhibit;

/* `why`: what logind lists it as ("An episode is playing") */
PodInhibit *pod_inhibit_new    (const char *why);
void        pod_inhibit_set    (PodInhibit *self, gboolean wanted);
gboolean    pod_inhibit_wanted (PodInhibit *self);
/* logind's descriptor is held now */
gboolean    pod_inhibit_held   (PodInhibit *self);

G_END_DECLS
