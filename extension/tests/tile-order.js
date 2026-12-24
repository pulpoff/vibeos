// The quick settings tiles' order and the edit mode's grid (tile-order.sh):
//
//   default      the schema's default is DEFAULT_ORDER, every tile shown, none available
//   unknown      an id no tile has is skipped, a repeat too
//   new tile     a tile the saved list does not name is available, at its place in DEFAULT_ORDER
//   persistence  a list set is read back by another reader of the setting, and told to a listener
//   reset        the default again
//   no schema    an older vibeos.Shell without the key: the default order, changes kept in memory for the session
//   reorder      a tile moved before another, to the end, to the first slot; a tile not there now (Ethernet)
//                keeps its place among the others and takes no slot
//   add, remove  an available tile added at a slot or at the end; a shown one removed
//   sizes        the first four tiles there now are large, the rest small
//   grid         upright and sideways: two or four large a row, four or eight small, the available ones under a line;
//                a drop above it goes to the nearest slot, one under it removes the tile
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {editGeometry, placeTiles, previewOrder} from './tilegrid.js';
import {DEFAULT_ORDER, KEY, LARGE, placeAt, remove, resolve, SCHEMA, sized, TileOrder} from './tileorder.js';

let failures = 0;
function check(name, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    print(ok ? 'PASS' : 'FAIL', name, ok ? '' : `got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
    if (!ok)
        failures++;
}

// the schema file's default is the code's
const [, xml] = GLib.file_get_contents(GLib.getenv('VIBEOS_SHELL_SCHEMA_XML'));
const text = new TextDecoder().decode(xml);
const m = text.match(/<key name="qs-tiles" type="as">[\s\S]*?<default>([^<]*)<\/default>/);
check('default: the schema\'s is DEFAULT_ORDER', m ? GLib.Variant.parse(new GLib.VariantType('as'), m[1], null,
    null).deepUnpack() : null, DEFAULT_ORDER);

const settings = new Gio.Settings({schema_id: SCHEMA});
const order = new TileOrder(settings);
check('default: every tile shown', order.get(), {shown: DEFAULT_ORDER, available: []});

check('unknown: skipped, and a repeat', resolve(['wifi', 'teleport', 'dnd', 'wifi', 'dark']),
    {shown: ['wifi', 'dnd', 'dark'], available: DEFAULT_ORDER.filter(id => !['wifi', 'dnd', 'dark'].includes(id))});
check('new tile: available, in the default order', resolve(['dnd', 'wifi'], [...DEFAULT_ORDER, 'hotspot']).available,
    [...DEFAULT_ORDER.filter(id => id !== 'dnd' && id !== 'wifi'), 'hotspot']);

// persistence: through one reader, read by another; the listener told
let told = null;
order.connectChanged(o => {
    told = o.shown;
});
order.set(['dark', 'wifi', 'flashlight']);
const other = new TileOrder(new Gio.Settings({schema_id: SCHEMA}));
check('persistence: read back by another reader', other.get().shown, ['dark', 'wifi', 'flashlight']);
check('persistence: the strv as written', settings.get_strv(KEY), ['dark', 'wifi', 'flashlight']);
check('persistence: the listener told', told, ['dark', 'wifi', 'flashlight']);
settings.set_strv(KEY, ['wifi', 'from-a-later-version', 'dnd']);
check('persistence: an unknown id written elsewhere skipped', order.get().shown, ['wifi', 'dnd']);

order.reset();
check('reset: the default again', order.get(), {shown: DEFAULT_ORDER, available: []});
check('reset: the listener told', told, DEFAULT_ORDER);

// without the schema's key (an older launcher package): kept in memory, told all the same
const memory = new TileOrder(null);
let memoryTold = null;
memory.connectChanged(o => {
    memoryTold = o.shown;
});
check('no schema: the default order', memory.get(), {shown: DEFAULT_ORDER, available: []});
memory.set(['wifi', 'dnd']);
check('no schema: a change kept and told', [memory.get().shown, memoryTold], [['wifi', 'dnd'], ['wifi', 'dnd']]);
check('no schema: the setting untouched', settings.get_strv(KEY), DEFAULT_ORDER);
memory.reset();
check('no schema: reset', [memory.get().shown, memoryTold], [DEFAULT_ORDER, DEFAULT_ORDER]);
memory.destroy();

// reorder, with Ethernet not there
const noEthernet = id => id !== 'ethernet';
const shown = ['wifi', 'bluetooth', 'mobile', 'ethernet', 'dnd', 'airplane', 'rotation'];
check('reorder: before another', placeAt(shown, 'rotation', 1, noEthernet),
    ['wifi', 'rotation', 'bluetooth', 'mobile', 'ethernet', 'dnd', 'airplane']);
check('reorder: to the first slot', placeAt(shown, 'dnd', 0, noEthernet),
    ['dnd', 'wifi', 'bluetooth', 'mobile', 'ethernet', 'airplane', 'rotation']);
check('reorder: to the end', placeAt(shown, 'wifi', 99, noEthernet),
    ['bluetooth', 'mobile', 'ethernet', 'dnd', 'airplane', 'rotation', 'wifi']);
check('reorder: Ethernet keeps its place, takes no slot', placeAt(shown, 'airplane', 3, noEthernet),
    ['wifi', 'bluetooth', 'mobile', 'ethernet', 'airplane', 'dnd', 'rotation']);
check('reorder: Ethernet there takes its slot', placeAt(shown, 'airplane', 3),
    ['wifi', 'bluetooth', 'mobile', 'airplane', 'ethernet', 'dnd', 'rotation']);

check('add: at a slot', placeAt(shown, 'flashlight', 2, noEthernet),
    ['wifi', 'bluetooth', 'flashlight', 'mobile', 'ethernet', 'dnd', 'airplane', 'rotation']);
check('add: at the end', placeAt(shown, 'flashlight', Infinity, noEthernet), [...shown, 'flashlight']);
check('add: to an empty list', placeAt([], 'flashlight', 0), ['flashlight']);
check('remove', remove(shown, 'mobile'), ['wifi', 'bluetooth', 'ethernet', 'dnd', 'airplane', 'rotation']);

check('sizes: the first four there now large', sized(shown, noEthernet), [['wifi', 'large'], ['bluetooth', 'large'],
    ['mobile', 'large'], ['dnd', 'large'], ['airplane', 'small'], ['rotation', 'small']]);
check('sizes: with Ethernet in, Do Not Disturb small', sized(shown).slice(LARGE - 1, LARGE + 1),
    [['ethernet', 'large'], ['dnd', 'small']]);

// the grid: upright (1080x2280, the status bar 116 px) and sideways (2280x1080), as shadelayout.js has them
const DP = 3, look = {tileH: 216}, nameH = 96;
const upright = editGeometry({
    pages: false, height: 2280, header: {height: 116},
    qs: {left: 48, width: 984, gap: 24, columns: 2, smallColumns: 4},
}, look);
const sideways = editGeometry({
    pages: true, height: 1080,
    qs: {left: 205, width: 1870, gap: 24, top: 156, actionsCY: 78, large: 4, perRow: 8, toggle: 156},
}, look);
const present = noEthernet;
const known = DEFAULT_ORDER;
const ctx = (g, s) => ({g, shown: s, known, present, nameH});
const all = DEFAULT_ORDER.filter(present);
const arr = s => [sized(s, present), resolve(s, known).available.filter(present)];

let placed = placeTiles(upright, ...arr(all), nameH);
check('grid upright: two large a row', [placed.pos.get('wifi'), placed.pos.get('bluetooth').x,
    placed.pos.get('mobile').y - placed.pos.get('wifi').y], [{x: 48, y: 116 + 36 + 168 + 132, w: 480, h: 216,
    kind: 'large'}, 48 + 480 + 24, 216 + 24]);
check('grid upright: four small a row', ['airplane', 'rotation', 'flashlight', 'saver', 'location'].map(id =>
    placed.pos.get(id).x), [48, 300, 552, 804, 48]);
check('grid upright: nothing available, nothing under the line', placed.end - placed.sectionY, 56 * DP);

placed = placeTiles(sideways, ...arr(all), nameH);
check('grid sideways: four large in a row', ['wifi', 'bluetooth', 'mobile', 'dnd'].map(id => placed.pos.get(id).y),
    [156, 156, 156, 156]);
check('grid sideways: the toggles eight a row, centred in their slots',
    [placed.pos.get('airplane').x, placed.pos.get('nightlight').y > placed.pos.get('airplane').y],
    [205 + (1870 / 8 - 156) / 2, false]);

// drops, upright: Wi-Fi onto the third small slot's place; Dark theme up into the first slot; Night Light under the
// line; Location from the available ones into the large row
let p = placeTiles(upright, ...arr(all), nameH).pos.get('flashlight');
check('drop: onto a slot', previewOrder(ctx(upright, all), 'wifi', p.x + p.w / 2, p.y + p.h / 2).filter(present)
    .indexOf('wifi'), all.indexOf('flashlight'));
p = placeTiles(upright, ...arr(all), nameH).pos.get('wifi');
check('drop: into the first slot', previewOrder(ctx(upright, all), 'dark', p.x + 10, p.y + 10)[0], 'dark');
placed = placeTiles(upright, ...arr(all), nameH);
check('drop: under the line removes it', previewOrder(ctx(upright, all), 'nightlight', 300,
    placed.sectionY + 200).includes('nightlight'), false);
const fewer = all.filter(id => id !== 'location');
p = placeTiles(upright, ...arr(fewer), nameH).pos.get('mobile');
check('drop: an available tile into the large row', previewOrder(ctx(upright, fewer), 'location',
    p.x + p.w / 2, p.y + p.h / 2).filter(present).slice(0, 4), ['wifi', 'bluetooth', 'location', 'mobile']);
p = placeTiles(sideways, ...arr(fewer), nameH).pos.get('dnd');
check('drop sideways: into the large row\'s last slot', previewOrder(ctx(sideways, fewer), 'location',
    p.x + p.w / 2, p.y + p.h / 2).filter(present).slice(0, 4), ['wifi', 'bluetooth', 'mobile', 'location']);

if (failures)
    System.exit(1);
