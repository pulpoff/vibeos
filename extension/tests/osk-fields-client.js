// osk-fields.js's window: one field for the input method over the whole window, as LibreOffice's (gtk3) is, and named
// as its are (libreoffice-osk-fields). A GTK 3 window without decorations, all of it one drawing area with an input
// method context of its own (GTK 3's text input, version 1 of the protocol: enabled again by every click on the area
// and by every return of its focus, and each time asking for the keyboard). It tells no caret until text is typed (its
// rectangle is GTK's empty one), and the caret's place in its text as a tap moves it (its surrounding text), not where
// the caret went. Its regions, from its top left: the menu (0..150 x 0..50: a press opens a menu at the finger, whose
// item closes it), the dialog (the last 150 px of the width, 0..100: a release opens a dialog of its own with a text
// field, focused, and a Close button under it), the toolbar (the rest of 0..100: nothing), the document (below 100: a
// press puts the caret at the character under the finger's x, 10 px a character from x = 20; the text is drawn at y =
// 110, 17 px high). Run as `gjs -m osk-fields-client.js`. Says "client up" once shown, "typed TEXT" after a commit,
// "caret N" as a tap moves it, "menu", "menu item", "dialog" and "dialog closed". Driven by lines on stdin: quit.
import Gdk from 'gi://Gdk?version=3.0';
import GLib from 'gi://GLib';
import Gio from 'gi://Gio';
import Gtk from 'gi://Gtk?version=3.0';

// (LibreOffice's windows are known by their class, its prgname on Wayland as GTK 3 has it)
GLib.set_prgname('libreoffice-osk-fields');
Gtk.init(null);
const encoder = new TextEncoder();
const win = new Gtk.Window({title: 'osk-fields'});
win.set_decorated(false);
win.set_default_size(900, 600);
const area = new Gtk.DrawingArea({can_focus: true, hexpand: true, vexpand: true});
area.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK);
win.add(area);

let text = '';
let caret = 0;
const im = new Gtk.IMMulticontext();
im.connect('commit', (_im, str) => {
    text = text.slice(0, caret) + str + text.slice(caret);
    caret += str.length;
    // (LibreOffice tells where its caret is as text is typed)
    const rect = new Gdk.Rectangle({x: 20 + 10 * caret, y: 110, width: 1, height: 17});
    im.set_cursor_location(rect);
    area.queue_draw();
    print(`typed ${text}`);
});
im.connect('retrieve-surrounding', () => {
    im.set_surrounding(text, -1, encoder.encode(text.slice(0, caret)).length);
    return true;
});
area.connect('realize', () => im.set_client_window(area.get_window()));
area.connect('focus-in-event', () => {
    im.focus_in();
    return false;
});
area.connect('focus-out-event', () => {
    im.focus_out();
    return false;
});

const menu = new Gtk.Menu();
const item = new Gtk.MenuItem({label: 'Item'});
item.connect('activate', () => print('menu item'));
menu.append(item);
menu.show_all();
menu.attach_to_widget(area, null);

function openDialog() {
    const dialog = new Gtk.Window({title: 'osk-fields dialog', transient_for: win, modal: true,
        type_hint: Gdk.WindowTypeHint.DIALOG});
    dialog.set_decorated(false);
    dialog.set_default_size(400, 240);
    const box = new Gtk.Box({orientation: Gtk.Orientation.VERTICAL, spacing: 12, margin: 12});
    const field = new Gtk.Entry({text: 'name'});
    const close = new Gtk.Button({label: 'Close', vexpand: true});
    close.connect('clicked', () => {
        dialog.destroy();
        print('dialog closed');
    });
    box.add(field);
    box.add(close);
    dialog.add(box);
    dialog.show_all();
    field.grab_focus();
    print('dialog');
}

area.connect('button-press-event', (_area, event) => {
    const [, x, y] = event.get_coords();
    if (y < 50 && x < 150) {
        menu.popup_at_pointer(event);
        print('menu');
    } else if (y >= 100) {
        caret = Math.max(0, Math.min(text.length, Math.round((x - 20) / 10)));
        area.queue_draw();
        print(`caret ${caret}`);
    }
    return false;
});
// (LibreOffice's toolbar buttons act on the release)
area.connect('button-release-event', (_area, event) => {
    const [, x, y] = event.get_coords();
    if (y < 100 && x >= area.get_allocated_width() - 150) {
        GLib.idle_add(GLib.PRIORITY_DEFAULT, () => {
            openDialog();
            return GLib.SOURCE_REMOVE;
        });
    }
    return false;
});
area.connect('draw', (_area, cr) => {
    cr.setSourceRGB(0.9, 0.9, 0.9);
    cr.rectangle(0, 0, area.get_allocated_width(), 100);
    cr.fill();
    cr.setSourceRGB(0, 0, 0);
    cr.moveTo(20, 124);
    cr.showText(text);
    cr.$dispose();
    return false;
});
win.connect('destroy', () => Gtk.main_quit());
win.show_all();
area.grab_focus();
print('client up');

const input = new Gio.DataInputStream({base_stream: new Gio.UnixInputStream({fd: 0})});
const read = () => input.read_line_async(GLib.PRIORITY_DEFAULT, null, (stream, res) => {
    const [line] = stream.read_line_finish_utf8(res);
    if (line === null || line.trim() === 'quit') {
        Gtk.main_quit();
        return;
    }
    read();
});
read();
Gtk.main();
