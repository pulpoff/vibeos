// stack-dialogs.js's windows: `gjs -m stack-dialogs-client.js KIND`, KIND one of
//   app     an app's window (resizable, with a header bar)
//   fixed   an app's window that cannot be resized, 500 x 300
//   dialog  a modal dialog with no parent, 420 x 320 (as zenity's are)
//   child   an app's window and a modal dialog over it, 400 x 240
//   gtk3    GTK 3's dialog with no parent that cannot be resized, 480 x 200 (IBus's windows: GtkDialog, fixed size)
// Each its own application (test.vibeos.StackKIND). Says "client up" once its windows are shown.
import System from 'system';

const kind = System.programArgs[0] ?? 'app';
const {default: Gtk} = kind === 'gtk3' ? await import('gi://Gtk?version=3.0') : await import('gi://Gtk?version=4.0');
const app = new Gtk.Application({application_id: `test.vibeos.Stack${kind}`});
app.connect('activate', () => {
    if (kind === 'gtk3') {
        const dialog = new Gtk.Dialog({application: app, title: 'stack-gtk3', resizable: false, modal: true});
        dialog.get_content_area().add(new Gtk.Label({label: 'fixed', width_request: 480, height_request: 200}));
        dialog.show_all();
        print('client up');
        return;
    }
    const win = new Gtk.ApplicationWindow({application: app, title: `stack-${kind}`});
    win.set_titlebar(new Gtk.HeaderBar());
    win.set_child(new Gtk.Label({label: kind}));
    if (kind === 'fixed') {
        win.set_default_size(500, 300);
        win.set_resizable(false);
    } else if (kind === 'dialog') {
        win.set_modal(true);
        win.set_default_size(420, 320);
    }
    win.present();
    if (kind === 'child') {
        const dialog = new Gtk.Window({title: 'stack-child-dialog', transient_for: win, modal: true});
        dialog.set_default_size(400, 240);
        dialog.set_child(new Gtk.Label({label: 'over it'}));
        dialog.present();
    }
    print('client up');
});
app.run([]);
