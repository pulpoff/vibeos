// The Material top shade (shade-material.sh): Android's shade maths against what a POCO X3 NFC showed frame by frame
// (1080 x 2400, 2.5 px to a dp: the QQS's bottom, the stack's top at rest, 538 px; the first card at 578; its rows
// to the footer's buttons 1454 px), and the layout the look gives an upright phone.
//
//   stack     the stack comes down from the screen's top to the QQS's bottom with the overshoot, and on the second
//             pull slides to the screen's end
//   squeeze   the rows' share of their height over the pull, as the POCO's cards were spaced at four moments
//   travel    the pull's way is the QQS's and the stack's, within the screen's
//   squish    the QQS tiles: a tenth of their height at the least, their content centred, their rows closer
//   layout    the Material phone's quick settings sit higher; the VibeOS look's, a phone's turned sideways and a
//             tablet's are what they were
import System from 'system';

import {shadeLayout} from './shadelayout.js';
import {qqsRowY, squished, stackEndHeight, stackFraction, stackTop, stackTopQs, tileSquish, travel}
    from './shadematerial.js';
import {setScreen} from './units.js';

let failures = 0;
function check(name, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    print(ok ? 'PASS' : 'FAIL', name, ok ? '' : `got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
    if (!ok)
        failures++;
}
// a measurement off the video, read to within @tol
function near(name, got, want, tol) {
    const ok = Math.abs(got - want) <= tol;
    print(ok ? 'PASS' : 'FAIL', name, ok ? '' : `got ${got}, want ${want} ± ${tol}`);
    if (!ok)
        failures++;
}
const r2 = v => Math.round(v * 100) / 100;
const r0 = v => Math.round(v);

// --- the POCO's stack
const T = 538, PAD = 40, ROWS = 1454, POCO_H = 2400, CAP = 2400 - 80;
const E = stackEndHeight(T, PAD, ROWS, CAP);
check('stack: its end height, the inset and the rows', E, 1494);
check('stack: shut, at the screen\'s top', stackTop(0, T), 0);
check('stack: open, at the QQS\'s bottom', stackTop(1, T), 538);
check('stack: half way', stackTop(0.5, T), 269);
check('stack: the overshoot moves it', stackTop(1, T, 40), 578);
check('stack: the second pull halfway', stackTopQs(0.5, T, POCO_H), 1469);
check('stack: the second pull ends at the screen\'s end', stackTopQs(1, T, POCO_H), 2400);

// the POCO's first slow pull: f from the calendar card's icon (84 px under the stack's top: the 40 px inset and its
// own 44), the rows' share from the silent section's header under it (743 px apart at rest)
for (const [ms, icon, measured] of [[2707, 368, 0.756], [2847, 421, 0.809], [2916, 469, 0.851], [2990, 580, 0.945]]) {
    const f = (icon - 84) / T;
    near(`squeeze: at ${ms} ms (f ${r2(f)})`, r2(stackFraction(Math.min(f, 1), E, PAD)), measured, 0.02);
}
check('squeeze: shut, under half', r2(stackFraction(0, E, PAD)), 0.49);
check('squeeze: open, all of it', stackFraction(1, E, PAD), 1);
check('squeeze: never below none', stackFraction(0, 60, 40), 0);
check('squeeze: no rows, nothing to squeeze', stackFraction(0.3, 40, 40), 1);

check('travel: the QQS, the inset and the rows', travel(T, PAD, ROWS, CAP), 2032);
check('travel: few rows, a short pull', travel(T, PAD, 400, CAP), 978);
check('travel: a long stack, the screen\'s', travel(T, PAD, 5000, CAP), CAP);
check('travel: no rows, the QQS and the inset', travel(T, PAD, 0, CAP), 578);

// the Bluetooth tile's icon square (140 px) on the same pull: 102 px at f ~0.35, 123 at f ~0.82 (the Compose quick
// settings draw a frame behind the stack)
check('squish: at the least a tenth', tileSquish(0), 0.1);
check('squish: whole', tileSquish(1), 1);
near('squish: the icon square early in the pull', r0(140 * tileSquish(stackFraction(0.35, E, PAD))), 102, 5);
near('squish: ... and later', r0(140 * tileSquish(stackFraction(0.82, E, PAD))), 123, 6);
check('squish: a box\'s height and its content\'s offset', squished(216, 0.5), {height: 108, offset: -54});
check('squish: the second row comes up', qqsRowY(116, 1, 216, 24, 0.5), 248);
check('squish: whole, a row\'s pitch', qqsRowY(116, 1, 216, 24, 1), 356);

// --- the layout
const BAR = 116, DP = 3;
const none = {top: 0, right: 0, bottom: 0, left: 0};
setScreen(1080, 2280);
const vibeos = shadeLayout(BAR, none), material = shadeLayout(BAR, none, false, true);
check('layout: the look is marked', [!!vibeos.material, material.material], [false, true]);
check('layout: the first pull is the same', [material.panel, material.qs.qqsTop, material.travel, material.qsTravel],
    [vibeos.panel, vibeos.qs.qqsTop, vibeos.travel, vibeos.qsTravel]);
check('layout: VibeOS\'s quick settings as they were',
    [vibeos.header.clockInkTop, vibeos.header.dateInkTop, vibeos.header.iconsCY, vibeos.qs.brightnessCY,
        vibeos.qs.gridTop], [54 * DP, 99 * DP, 103 * DP, 174 * DP, 214 * DP]);
check('layout: Material\'s as high as the POCO\'s',
    [material.header.clockInkTop, material.header.dateInkTop, material.header.carrierInkTop, material.header.iconsCY,
        material.qs.brightnessCY, material.qs.gridTop].map(r2), [134.4, 258, 163.2, 269.4, 501, 621.6]);
check('layout: Material\'s carrier and icons from the end', [1080 - material.header.carrierEnd,
    1080 - material.header.iconsEnd].map(r2), [64.8, 50.4]);
setScreen(2280, 1080);
check('layout: sideways, the pages either way', JSON.stringify(shadeLayout(84, none, false, true)),
    JSON.stringify(shadeLayout(84, none)));
setScreen(1600, 2560, true);
check('layout: a tablet\'s either way', JSON.stringify(shadeLayout(BAR, none, false, true)),
    JSON.stringify(shadeLayout(BAR, none)));
setScreen(1080, 2280);
check('layout: MIUI wins over Material', !!shadeLayout(BAR, none, true, true).miui, true);

if (failures > 0) {
    print(`${failures} failed`);
    System.exit(1);
}
print('all passed');
