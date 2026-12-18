// gnome-settings-daemon's ears in volume-keys.js's dconf run: a process of its own, told of its media keys' changes as
// dconf tells another process (not the writer, which hears of each of its own writes at once), each one a line,
// "changed KEY", on the standard output. "ready" once it is listening.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';

const settings = new Gio.Settings({schema_id: 'org.gnome.settings-daemon.plugins.media-keys'});
settings.connect('changed', (s, key) => print(`changed ${key}`));
settings.get_strv('volume-up');
// dconf's match rule is on the bus before anything is written: a round trip after it, on the same connection
Gio.DBus.session.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus', 'GetId', null,
    null, Gio.DBusCallFlags.NONE, -1, null);
print('ready');
new GLib.MainLoop(null, false).run();
