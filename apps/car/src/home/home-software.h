/* home-software: an app the car screen offers that the phone may not have. Navi comes from Software (from 0.2.6; it
 * came with VibeOS before), so the home's Navi (the rail, the dashboard's "Where to?", the Apps page) may have nothing
 * to open: then Software opens on Navi's page, on the phone, where installing it is the user's tap. No GTK: the tests
 * link it alone. */
#pragma once

#include <gio/gio.h>

/* whether the app `desktop_id` ("vibeos.Navi.desktop") is installed */
gboolean home_app_installed (const char *desktop_id);

/* the app's id in the store, its desktop id without ".desktop" ("vibeos.Navi"), and what Software searches for while
 * the store has no app of that id: the id's last part ("Navi") */
char *home_store_id (const char *desktop_id);
char *home_store_search (const char *desktop_id);

/* Software on the session bus `bus`, opened on the app's page in the store (its "show-app" action, D-Bus started), or
 * as it is when it is a Software from before that action. `done` (or NULL) gets whether Software answered either
 * way, on the thread-default main context. */
typedef void (*HomeSoftwareDone) (gboolean shown, gpointer data);
void home_software_show (GDBusConnection *bus, const char *desktop_id, HomeSoftwareDone done, gpointer data);
