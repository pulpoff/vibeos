// task.js's plateColour, against stand-ins of the shell (plate-colour.sh runs it with the folder it made, which has a
// FIFO named slow.png). The colour behind the icon a window flies home into is read from the launcher's icon file:
// that must never be done on the shell's main loop, which GdkPixbuf's loader (glycin's, out of process) can hold for
// as long as it takes. So:
//
//   icon      plateColour(path, cb) answers at once with undefined, reads the file in the background, calls cb with
//             the edge colour, and gives that colour at once from then on, without reading the file again.
//   missing   a file that is not there: cb gets null (no plate), soon.
//   cut       an icon cut off half-way (as one being written): cb is called, soon, never an exception (with null, or
//             with what the loader made of the half it had).
//   slow      a file that takes its time (a FIFO whose writer sends half a PNG and waits): plateColour answers at
//             once, the main loop goes on (a 20 ms timer never stops for long), and cb gets null after the
//             time-out; the next call gives null at once.
// Whether the PNG decoder works here at all (glycin under qemu may not) is checked first; where it does not, the
// colour itself is not checked, only that cb is called.
import Cairo from 'cairo';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GdkPixbuf from 'gi://GdkPixbuf';
import System from 'system';

import {plateColour} from './task.js';

const dir = ARGV[0];
let failures = 0;
function check(what, ok) {
    print(`${ok ? 'ok' : 'FAIL'}  ${what}`);
    if (!ok)
        failures++;
}

// the icon: a 96 px square, its edges #3366CC
const png = GLib.build_filenamev([dir, 'icon.png']);
const surface = new Cairo.ImageSurface(Cairo.Format.ARGB32, 96, 96);
const cr = new Cairo.Context(surface);
cr.setSourceRGB(0x33 / 255, 0x66 / 255, 0xCC / 255);
cr.paint();
cr.setSourceRGB(1, 1, 1);
cr.rectangle(32, 32, 32, 32);
cr.fill();
cr.$dispose();
surface.writeToPNG(png);
const [, bytes] = GLib.file_get_contents(png);
const cut = GLib.build_filenamev([dir, 'cut.png']);
GLib.file_set_contents(cut, bytes.slice(0, Math.floor(bytes.length / 2)));

let decodes = false;
try {
    decodes = GdkPixbuf.Pixbuf.new_from_file(png).get_width() === 96;
} catch (e) {
    print(`note: GdkPixbuf cannot read a PNG here (${e.message}): the colour itself is not checked`);
}

// the main loop's pulse: the longest gap between two ticks of a 20 ms timer
let last = GLib.get_monotonic_time(), worst = 0;
GLib.timeout_add(GLib.PRIORITY_DEFAULT, 20, () => {
    const now = GLib.get_monotonic_time();
    worst = Math.max(worst, (now - last) / 1000);
    last = now;
    return GLib.SOURCE_CONTINUE;
});

const loop = new GLib.MainLoop(null, false);
function wait(ms) {
    return new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
        resolve();
        return GLib.SOURCE_REMOVE;
    }));
}
// plateColour(path) with a callback: [what it returned, ms it took, a promise of the callback's colour]
function ask(path) {
    let got;
    const known = new Promise(resolve => {
        got = resolve;
    });
    const t0 = GLib.get_monotonic_time();
    const now = plateColour(path, c => got(c));
    return [now, (GLib.get_monotonic_time() - t0) / 1000, known];
}
function within(promise, ms) {
    return Promise.race([promise, wait(ms).then(() => 'late')]);
}

async function main() {
    // icon
    let [now, ms, known] = ask(png);
    check(`icon: answered at once (${ms.toFixed(1)} ms), not read on the main loop`, now === undefined && ms < 100);
    let colour = await within(known, 5000);
    if (decodes)
        check(`icon: the edge colour came (${JSON.stringify(colour)})`, JSON.stringify(colour) === '[51,102,204]');
    else
        check(`icon: the callback came (${JSON.stringify(colour)})`, colour !== 'late');
    const again = plateColour(png);
    check('icon: known from then on', JSON.stringify(again) === JSON.stringify(colour));

    // missing
    [now, ms, known] = ask(GLib.build_filenamev([dir, 'none.png']));
    check(`missing: answered at once (${ms.toFixed(1)} ms)`, now === undefined && ms < 100);
    check('missing: no plate', await within(known, 5000) === null);

    // cut
    [now, ms, known] = ask(cut);
    check(`cut: answered at once (${ms.toFixed(1)} ms)`, now === undefined && ms < 100);
    colour = await within(known, 5000);
    check(`cut: the callback came (${JSON.stringify(colour)})`, colour !== 'late' && colour !== undefined);

    // slow: half the PNG, then the writer waits 6 s with the FIFO open
    const fifo = GLib.build_filenamev([dir, 'slow.png']);
    worst = 0;
    last = GLib.get_monotonic_time();
    [now, ms, known] = ask(fifo);
    check(`slow: answered at once (${ms.toFixed(1)} ms)`, now === undefined && ms < 100);
    const writer = Gio.Subprocess.new(['sh', '-c', 'exec 3>"$2"; head -c 200 "$1" >&3; sleep 6', 'sh', png, fifo],
        Gio.SubprocessFlags.NONE);
    const t0 = GLib.get_monotonic_time();
    colour = await within(known, 5000);
    const took = (GLib.get_monotonic_time() - t0) / 1000;
    check(`slow: no plate after the time-out (${JSON.stringify(colour)} after ${Math.round(took)} ms)`, colour === null);
    check(`slow: the main loop went on (its longest pause ${Math.round(worst)} ms)`, worst < 1000);
    const t1 = GLib.get_monotonic_time();
    check('slow: no plate at once the next time', plateColour(fifo) === null &&
        (GLib.get_monotonic_time() - t1) / 1000 < 100);
    writer.force_exit();
}

main().catch(e => {
    logError(e);
    failures++;
}).finally(() => loop.quit());
loop.run();
print(failures ? `${failures} FAILED` : 'all ok');
System.exit(failures ? 1 : 0);
