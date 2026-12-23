/* An app's icon as the home screen shows it: from the launcher's icon pack picked (vibeos.Shell icon-pack, a folder
 * vibeos-launcher/iconpacks/ID in the user's data dir or a system one) when the pack draws the app, else the app's
 * own. A pack names its drawables in gnome-map.json (desktop id -> drawable) and, for Waydroid's Android apps
 * (waydroid.PACKAGE.desktop), in appfilter.json (package -> drawable); a drawable is icons/DRAWABLE.png. For Settings'
 * app lists and App info, and for any other app that shows apps (Software, notifications, recents). */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

/* the pack's picture for the app with that desktop id ("vibeos.Settings.desktop"), or NULL: the pack picked has none
 * (or no pack is picked) */
GIcon *vibeos_app_icon_from_pack (const char *desktop_id);
/* the icon to show for app: the pack's, else its own, else a generic application's; never NULL */
GIcon *vibeos_app_icon           (GAppInfo *app);

G_END_DECLS
