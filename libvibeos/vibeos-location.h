/* vibeos-location: Location (org.gnome.system.location enabled), the one switch every app's position goes through, and
 * the system's offer to turn it on, as Android's location settings dialog makes it. It is off on a fresh install.
 * With it off GeoClue turns every app down ("Geolocation disabled for UID 1000"), and so does the Location portal
 * ("Location services disabled"). An app then asks the shell (vibeos.Shell AskLocation), which offers "Turn on
 * Location?" with Turn on, Not now and Settings, and starts GeoClue again once Location is on, however it went on (the
 * offer, the quick settings' tile, Settings): no restart. Apps never turn the switch on themselves.
 *
 * When to ask: user_action FALSE for the app's own need (at its start, a page that needs the position); the shell asks
 * only while the app is in front, and never again after its Not now until Location is next turned on. user_action
 * TRUE for a tap of the user's that wants the position (the app's "Location is off" line, its my-location button, a
 * reload): the shell always asks.
 *
 * Only GLib and GIO: an app's GTK-free core builds this file in too (Navi's). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* whether Location is on; TRUE where there is no such switch (no gsettings-desktop-schemas: nothing turns GeoClue down
 * for it), and in a sandbox, whose settings are its own (the portal's refusal says it there) */
gboolean  vibeos_location_enabled     (void);

/* whether @error, GeoClue's or the Location portal's answer to a start, is Location being off: a refusal (D-Bus's
 * AccessDenied, the portal's NotAllowed) while the switch is off. A refusal with it on is the app's alone (Settings,
 * Location: its access). In a sandbox: the portal's NotAllowed */
gboolean  vibeos_location_error_is_off (const GError *error);

/* the shell's "Turn on Location?" for @app_id (the caller's desktop file id without ".desktop", which the question
 * names). Completes once the question is over, which may take as long as the user does; vibeos_location_ask_finish
 * gives TRUE when Location is on then. FALSE without an error when it stays off (Not now, Settings, not asked); FALSE
 * with one when the shell could not be asked (none running, or one without the offer: for a @user_action, Settings'
 * Location page opens then instead). TRUE at once when Location is on already. */
void      vibeos_location_ask         (const char          *app_id,
                                       gboolean             user_action,
                                       GCancellable        *cancellable,
                                       GAsyncReadyCallback  callback,
                                       gpointer             user_data);
gboolean  vibeos_location_ask_finish  (GAsyncResult        *result,
                                       GError             **error);

/* Location going on, followed for an app that waits for it (it is off, or GeoClue turned the app down): @on runs
 * VIBEOS_LOCATION_SETTLE_MS after the switch reads on, the moment to start GeoClue again; GNOME Shell's location agent
 * tells GeoClue the new level a little after the switch changes. */
#define VIBEOS_LOCATION_SETTLE_MS 500

typedef struct _VibeosLocationWatch VibeosLocationWatch;
typedef void (*VibeosLocationOn) (gpointer user_data);

VibeosLocationWatch *vibeos_location_watch_new (VibeosLocationOn on, gpointer user_data);
void      vibeos_location_watch_free  (VibeosLocationWatch *watch);
/* GeoClue turned the app down: TRUE when Location went on moments ago (VIBEOS_LOCATION_RETRY_S), so GeoClue may not
 * have heard yet, and the watch runs @on once more a second later (once per time it goes on); FALSE otherwise: the
 * refusal stands (vibeos_location_error_is_off says whose it is) */
#define VIBEOS_LOCATION_RETRY_S 5
gboolean  vibeos_location_watch_refused (VibeosLocationWatch *watch);

G_DEFINE_AUTOPTR_CLEANUP_FUNC (VibeosLocationWatch, vibeos_location_watch_free)

G_END_DECLS
