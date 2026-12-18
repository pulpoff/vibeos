// tvpad.js's virtual mouse, against stand-ins of the seat, the layout manager and the TV (tvpad.sh runs it). Mutter counts
// a virtual pointer as a mouse plugged in and leaves touch mode with it, which on a phone stops its panel turning and puts
// the × in every app's title bar: made at the shell's start, it did both on every phone from 0.2.2 to 0.2.4 (the S10e,
// 2026-12-17). So the mouse is made only while a controller works a TV, and goes with the TV or the controller.
//
//   start     the shell starts, no TV, no controller: a virtual keyboard, and no pointer.
//   tv        a click on the TV makes the pointer (once), a move and a scroll use the same one.
//   unplug    the TV unplugged with the controller left alone: monitors-changed takes the pointer away.
//   pad gone  the TV still there and the last controller gone (_releaseAll): the pointer goes too.
//   destroy   the keyboard and any pointer disposed, the layout manager let go.
import GLib from 'gi://GLib';
import System from 'system';

import {state} from './stand-ins.js';
import {TvPad} from './tvpad.js';

let failures = 0;
function check(what, ok) {
    print(`${ok ? 'ok' : 'FAIL'}  ${what}`);
    if (!ok)
        failures++;
}

const pointers = () => state.devices.filter(d => d.type === 'pointer');
const live = () => pointers().filter(d => !d.disposed);

// start
const pad = new TvPad(null);
check('start: one virtual keyboard', state.devices.length === 1 && state.devices[0].type === 'keyboard');
check('start: no virtual pointer', pointers().length === 0);
state.emitMonitorsChanged();
check('start: a monitors-changed with no TV makes none', pointers().length === 0);

// tv: the TV at index 1, the pointer on the phone's screen
state.tv = {index: 1, connector: 'HDMI-A-1'};
state.pointerAt = [100, 100];
pad._click(1, true);
check('tv: the first click makes the pointer', live().length === 1);
const p = live()[0];
check('tv: and brings it to the TV\'s middle', p.events.at(-1)?.join() === 'motion,1920,540');
state.pointerAt = [1920, 540];
pad._click(1, true);
pad._click(1, false);
check('tv: a click there presses and lets go', p.events.slice(-2).map(e => e.join()).join(' ') ===
    'button,1,1 button,1,0');
pad._left = {x: 1, y: 0};
pad._movePointer(1, 0.016);
pad._right = {x: 0, y: 1};
pad._scroll(GLib.get_monotonic_time());
check('tv: a move and a scroll use the same pointer', pointers().length === 1 &&
    p.events.at(-2)?.[0] === 'motion' && p.events.at(-1)?.[0] === 'scroll');
pad._left = {x: 0, y: 0};
pad._right = {x: 0, y: 0};

// unplug
state.tv = null;
state.emitMonitorsChanged();
check('unplug: the pointer is disposed', p.disposed && live().length === 0 && pad._pointer === null);

// pad gone: the TV back, a click, then the last controller gone
state.tv = {index: 1, connector: 'HDMI-A-1'};
state.pointerAt = [100, 100];
pad._click(1, true);
check('pad gone: a click on the TV makes a new pointer', live().length === 1 && pointers().length === 2);
pad._releaseAll();
check('pad gone: no controller left, the pointer is disposed', live().length === 0);

// destroy
state.pointerAt = [100, 100];
pad._click(1, true);
pad.destroy();
check('destroy: every device disposed', state.devices.every(d => d.disposed));
check('destroy: the layout manager let go', state.monitorsChanged.size === 0);

if (failures) {
    print(`${failures} failed`);
    System.exit(1);
}
print('all passed');
