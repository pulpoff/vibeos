// free-keys.js's window: a header bar (a drag on it moves the window), a text field under it, and a page that takes no
// focus (a touch on it leaves the field's). Run as `gjs -m free-keys-client.js APP_ID`. Says "client up" once its
// window is shown and "field has the focus" when the field takes it. Driven by lines on stdin: focus (the field takes
// the focus), unfocus (nothing has it), wide (its content's least width 800 px: the window grows of its own), quit.
import GLib from 'gi://GLib';
import Gio from 'gi://Gio';
import Gtk from 'gi://Gtk?version=4.0';
import System from 'system';

const app = new Gtk.Application({application_id: System.programArgs[0] ?? 'test.vibeos.FreeKeys'});

app.connect('activate', () => {
    const win = new Gtk.ApplicationWindow({application: app, title: 'free-keys'});
    win.set_titlebar(new Gtk.HeaderBar());
    const box = new Gtk.Box({orientation: Gtk.Orientation.VERTICAL, margin_top: 12, margin_bottom: 12,
        margin_start: 12, margin_end: 12, spacing: 12});
    const field = new Gtk.Entry({placeholder_text: 'type here'});
    const page = new Gtk.Label({label: 'page', vexpand: true});
    box.append(field);
    box.append(page);
    win.set_child(box);
    field.connect('notify::has-focus', () => {
        if (field.has_focus)
            print('field has the focus');
    });
    win.maximize();
    win.present();
    win.set_focus(null);
    print('client up');

    const input = new Gio.DataInputStream({base_stream: new Gio.UnixInputStream({fd: 0})});
    const read = () => input.read_line_async(GLib.PRIORITY_DEFAULT, null, (stream, res) => {
        const [line] = stream.read_line_finish_utf8(res);
        switch (line?.trim()) {
        case 'focus':
            field.grab_focus();
            break;
        case 'unfocus':
            win.set_focus(null);
            break;
        case 'wide':
            box.set_size_request(800, -1);
            break;
        default:
            app.quit();
            return;
        }
        read();
    });
    read();
});

app.run([]);
