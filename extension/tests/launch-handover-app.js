// An app of launch-handover.js's that starts as LibreOffice does: its first window is a splash screen of its own, of a
// fixed size, which it closes as its main window opens. Here the splash screen closes when it is asked to close (the
// test's win.delete(), as the test decides when), and the main window opens right after, maximized. A GTK 4 app,
// D-Bus activatable (vibeos.RigHandover), run as a service from the start: each launch is an activation of the one
// instance, whose first window comes fast enough for the test to close it while the shell's splash still grows. Every
// step is said on stdout ("app: ...").
import GLib from 'gi://GLib';
import Gio from 'gi://Gio';
import Gtk from 'gi://Gtk?version=4.0';
import System from 'system';

const app = new Gtk.Application({application_id: 'vibeos.RigHandover', flags: Gio.ApplicationFlags.DEFAULT_FLAGS});

function openMain() {
    const win = new Gtk.ApplicationWindow({application: app, title: 'main', default_width: 360, default_height: 640});
    win.set_child(new Gtk.Label({label: 'main'}));
    win.maximize();
    win.present();
    print('app: main window');
}

// the app stays without a window between its splash screen and its main window, and between launches
app.connect('startup', () => app.hold());
app.connect('activate', () => {
    const first = new Gtk.Window({application: app, title: 'first', resizable: false, default_width: 320,
        default_height: 160});
    first.set_child(new Gtk.Label({label: 'first'}));
    first.connect('close-request', () => {
        print('app: first window closed');
        // as LibreOffice: the splash screen gone, then the main window
        GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            openMain();
            return GLib.SOURCE_REMOVE;
        });
        return false;
    });
    first.present();
    print('app: first window');
});
app.run([System.programInvocationName, ...ARGV]);
