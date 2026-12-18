/* What Info's window knows that the kernel's files do not say (InfoEnv, info-tabs.h): OpenGL's names for the GPU, the
 * monitor the window is on, GTK's and libvibeos's versions, and on the system bus UPower's battery and
 * iio-sensor-proxy's sensors.
 *
 * The sensors are claimed (iio-sensor-proxy then reads them) only while the Sensors tab shows: info_bus_set_claimed.
 * Without a system bus (a sandbox, a test) every answer is "not there", and the tabs read the kernel's files alone. */
#pragma once

#include "info-tabs.h"

#include <gtk/gtk.h>

G_BEGIN_DECLS

/* OpenGL's vendor, renderer and version, from a context made on `display` and dropped again */
void     info_env_read_gl      (InfoEnv *env, GdkDisplay *display);
/* the monitor `window` is on (or the first): its mode in pixels, its size, its scale, its refresh rate */
void     info_env_read_monitor (InfoEnv *env, GtkWidget *window);
void     info_env_read_versions (InfoEnv *env);

typedef struct _InfoBus InfoBus;

/* `changed` runs when a sensor or the battery says something new */
InfoBus *info_bus_new          (GCallback changed, gpointer data);
void     info_bus_free         (InfoBus *bus);
void     info_bus_set_claimed  (InfoBus *bus, gboolean claimed);
/* their latest answers into `env` */
void     info_bus_read         (InfoBus *bus, InfoEnv *env);

G_END_DECLS
