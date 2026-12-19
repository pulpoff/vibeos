/* What Info hears on the system bus (no GTK, so the tests link it alone): UPower's battery, and iio-sensor-proxy's
 * sensors, claimed (iio-sensor-proxy then reads them) only while the Sensors tab shows: info_bus_set_claimed.
 *
 * iio-sensor-proxy is sent one call at a time and each is answered before the next goes. Its SSC sensors (Qualcomm's
 * sensor hub) wait for the hub inside a call, and a release or another claim that came in meanwhile crashed
 * 3.9-1+vibeos1 or left it reading forever (the Xiaomi Pad 5, 2026-12-19). So a claim is released only once it is
 * answered, and not until the tab has been away INFO_RELEASE_DELAY_MS: a swipe past the tab and back claims nothing
 * twice. A window that goes keeps the application (g_application_hold) until its releases are answered, and a new
 * iio-sensor-proxy (one that crashed and started again) is sent the claims again.
 * Without a system bus (a sandbox, a test) every answer is "not there". */
#pragma once

#include "info-tabs.h"

#include <gio/gio.h>

G_BEGIN_DECLS

typedef struct _InfoBus InfoBus;

/* `changed` runs when a sensor or the battery says something new */
InfoBus *info_bus_new          (GCallback changed, gpointer data);
/* the claims are released (once answered) before the last of it goes */
void     info_bus_free         (InfoBus *bus);
void     info_bus_set_claimed  (InfoBus *bus, gboolean claimed);
/* their latest answers into `env` */
void     info_bus_read         (InfoBus *bus, InfoEnv *env);

G_END_DECLS
