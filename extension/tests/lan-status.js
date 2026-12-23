// lan-status.js: run by lan-status.sh beside the modules under test and their stand-ins
import Cairo from 'cairo';
import GdkPixbuf from 'gi://GdkPixbuf';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Pango from 'gi://Pango';
import PangoCairo from 'gi://PangoCairo';

import {devtypes} from './gi-GUdev.js';
import NM from './gi-NM.js';
import {Color, font, fontName, setSource, Type} from './palette.js';
import {_TILES, QSPanel} from './qs.js';
import {DEFAULT_ORDER, sized} from './tileorder.js';
import {SystemState} from './state.js';
import {fitSystemIcons, paintSystemIcons, StatusBar, SYSTEM_SPAN} from './statusbar.js';

const SHOTS = GLib.getenv('LAN_SHOTS');
const ethTile = () => _TILES.find(spec => spec.id === 'ethernet');
let failures = 0;
function check(ok, what) {
    print(`${ok ? 'ok' : 'FAIL'}: ${what}`);
    if (!ok)
        failures++;
}

// --- state.js on a stand-in NetworkManager client

class Fake {
    constructor() {
        this.handlers = [];
        this.calls = [];
    }

    connectObject(...args) {
        args.pop();
        for (let i = 0; i + 1 < args.length; i += 2)
            this.handlers.push([args[i], args[i + 1]]);
    }

    disconnectObject() {
        this.handlers = [];
    }

    fire(name) {
        for (const [n, fn] of [...this.handlers]) {
            if (n === name)
                fn();
        }
    }
}
let paths = 0;
class FakeDevice extends Fake {
    constructor({type = NM.DeviceType.ETHERNET, managed = true, state = NM.DeviceState.UNAVAILABLE, udi = '',
        iface = ''} = {}) {
        super();
        Object.assign(this, {type, managed, state, udi, iface, active_connection: null, current_capabilities: 0,
            dbusPath: `/org/freedesktop/NetworkManager/Devices/${++paths}`});
        this.path = this.dbusPath;
    }

    // NM.Device's get_path: the port's sysfs path, not the D-Bus one (NM.Object's, which it hides)
    get_path() {
        return `platform-11110000.usb-usb-0:1.${paths}:1.0`;
    }

    get_device_type() {
        return this.type;
    }

    get_managed() {
        return this.managed;
    }

    get_iface() {
        return this.iface;
    }

    disconnect_async() {
        this.calls.push('disconnect');
    }
}
const wifi = new FakeDevice({type: NM.DeviceType.WIFI, state: NM.DeviceState.ACTIVATED});
wifi.active_access_point = null;
// instanceof NM.DeviceWifi / NM.DeviceModem (gi-NM.js's plain classes): a prototype of theirs with the stand-in's
// methods
function as(cls, d) {
    const proto = Object.create(cls.prototype);
    for (const name of ['get_device_type', 'get_managed', 'disconnect_async', 'connectObject', 'disconnectObject',
        'fire'])
        proto[name] = FakeDevice.prototype[name] ?? Fake.prototype[name];
    Object.setPrototypeOf(d, proto);
    return d;
}
as(NM.DeviceWifi, wifi);
const modem = as(NM.DeviceModem, new FakeDevice({type: NM.DeviceType.MODEM, state: NM.DeviceState.ACTIVATED,
    udi: 'test-modem'}));
const gadget = new FakeDevice({managed: false, iface: 'usb0'}); // usb0 to a PC: unmanaged (a device's NM conf)
devtypes.set('usb0', 'gadget');
const veth = new FakeDevice({type: NM.DeviceType.VETH});
const lan = new FakeDevice();

const client = Object.assign(new Fake(), {
    devices: [wifi, modem, gadget, veth],
    acs: [],
    primary_connection: null,
    wireless_enabled: true,
    wwan_enabled: true,
    get_devices() {
        return this.devices;
    },
    get_active_connections() {
        return this.acs;
    },
    activate_connection_async(conn, dev) {
        this.calls.push(['activate', conn, dev]);
    },
    // the device's Autoconnect, by its path
    autoconnect: {},
    dbus_set_property(path, iface, name, value) {
        // GDBus asserts on a path that is not an object path, and the call never goes out
        if (!GLib.Variant.is_object_path(path)) {
            this.badPaths = (this.badPaths ?? 0) + 1;
            return;
        }
        if (iface === 'org.freedesktop.NetworkManager.Device' && name === 'Autoconnect')
            this.autoconnect[path] = value.deepUnpack();
    },
});
function active(type, state, devices = [], vpn = false) {
    return Object.assign(new Fake(), {vpn, state, get_connection_type: () => type, get_devices: () => devices,
        get_id: () => 'Wired connection 1'});
}

const shellSettings = new Gio.Settings({schema_id: 'vibeos.Shell'});
// SystemState as the shell makes it, as far as the network: the switch from the settings, then the devices
function newState() {
    const st = Object.create(SystemState.prototype);
    st._client = client;
    st._cancellable = null;
    st._changed = () => {};
    st._initEthernetSwitch();
    st._syncDevices();
    return st;
}
let s = newState();
check(s.ethernet.on && shellSettings.get_boolean('ethernet-enabled'), 'a fresh install: Ethernet on');
check(!s.ethernet.present, 'no Ethernet: an unmanaged gadget port and a veth do not count');

// a gadget port NetworkManager manages and addresses (Mobian's 90-nm-gadget-managed.rules; the POCO's link to a PC,
// its connection 802-3-ethernet and maybe the primary one): DEVTYPE=gadget, never Ethernet, and the switch never
// touches it
const managedGadget = new FakeDevice({state: NM.DeviceState.ACTIVATED, iface: 'usb1'});
devtypes.set('usb1', 'gadget');
const usbLink = active('802-3-ethernet', NM.ActiveConnectionState.ACTIVATED, [managedGadget]);
managedGadget.active_connection = usbLink;
client.devices.push(managedGadget);
client.acs = [usbLink];
client.primary_connection = usbLink;
s._syncDevices();
check(!s.ethernet.present && !s.ethernet.connected && !s.ethernet.default && !ethTile().present(s),
    'a managed gadget port, connected and the primary connection: not Ethernet, no tile, not the default network');
s.setEthernet(false);
check(!managedGadget.calls.includes('disconnect') && !(managedGadget.path in client.autoconnect),
    'the switch off: the gadget port left alone (no Disconnect, its Autoconnect untouched)');
s.setEthernet(true);
check(!(managedGadget.path in client.autoconnect) && client.calls.length === 0, 'on again: the gadget port left alone');
client.devices = client.devices.filter(d => d !== managedGadget);
client.acs = [];
client.primary_connection = null;
s._syncDevices();

client.devices.push(lan);
s._syncDevices();
check(s.ethernet.present && !s.ethernet.enabled && !s.ethernet.connected,
    'an adapter without a cable: present, off');
lan.state = NM.DeviceState.IP_CONFIG;
lan.fire('state-changed');
check(s.ethernet.enabled && !s.ethernet.connected, 'getting an address: on, not connected yet');
const wired = active('802-3-ethernet', NM.ActiveConnectionState.ACTIVATED, [lan]);
lan.state = NM.DeviceState.ACTIVATED;
lan.active_connection = wired;
client.acs = [wired];
client.primary_connection = wired;
lan.fire('state-changed');
check(s.ethernet.connected && s.ethernet.default && s.ethernet.name === 'Wired connection 1',
    'connected, the default network');

// the client's signals as NetworkManager sends them: the list changes as a VPN starts, its state as it connects
const vpn = active('vpn', NM.ActiveConnectionState.ACTIVATING, [], true);
client.acs = [wired, vpn];
s._syncActiveConnections();
check(!s.vpn.connected, 'a VPN still connecting: no shield');
vpn.state = NM.ActiveConnectionState.ACTIVATED;
vpn.fire('notify::state');
check(s.vpn.connected, 'a VPN connected (its notify::state only): the shield');
const wg = active('wireguard', NM.ActiveConnectionState.ACTIVATING);
client.acs = [wired, wg];
s._syncActiveConnections();
check(!s.vpn.connected && vpn.handlers.length === 0, 'WireGuard connecting: no shield; the VPN gone is let go');
wg.state = NM.ActiveConnectionState.ACTIVATED;
wg.fire('notify::state');
check(s.vpn.connected, 'WireGuard connected (no default route, its notify::state only): the shield');
client.acs = [wired];
s._syncActiveConnections();
check(!s.vpn.connected, 'no VPN: no shield');

// the switch, as Wi-Fi's: off until it is turned on, across a replug and a restart
s.setEthernet(false);
check(lan.calls.includes('disconnect') && client.autoconnect[lan.path] === false,
    'the switch off: NetworkManager Disconnect on the adapter, and no Autoconnect');
check(!s.ethernet.on && !shellSettings.get_boolean('ethernet-enabled'), 'off: kept in vibeos.Shell ethernet-enabled');
lan.state = NM.DeviceState.DISCONNECTED;
lan.active_connection = null;
client.acs = [];
client.primary_connection = null;
lan.fire('state-changed');
check(s.ethernet.present && !s.ethernet.enabled && ethTile().state(s) === 'inactive', 'off: the tile is off');

// replugged while off: a new device, NetworkManager already starting its connection
client.devices = client.devices.filter(d => d !== lan);
s._syncDevices();
check(!s.ethernet.present, 'unplugged: no tile');
const lan2 = new FakeDevice({state: NM.DeviceState.PREPARE});
client.devices.push(lan2);
s._syncDevices();
check(lan2.calls.includes('disconnect') && client.autoconnect[lan2.path] === false,
    'replugged while off: held down (Disconnect, no Autoconnect)');
lan2.state = NM.DeviceState.DISCONNECTED;
lan2.fire('state-changed');
check(!s.ethernet.on && ethTile().state(s) === 'inactive', 'replugged while off: the tile stays off');

// a connection started by hand while off (Settings' Network and VPN): let be, and the tile shows it on
lan2.calls = [];
lan2.state = NM.DeviceState.ACTIVATED;
lan2.fire('state-changed');
check(!lan2.calls.includes('disconnect') && ethTile().state(s) === 'active',
    'off, then connected by hand: not taken down again, the tile on');
ethTile().toggle(s);
check(lan2.calls.includes('disconnect') && !s.ethernet.on, 'its tap: off again');
lan2.state = NM.DeviceState.DISCONNECTED;
lan2.fire('state-changed');

// the shell restarted (or the phone) while off: an adapter NetworkManager brought up before the shell is held
lan2.calls = [];
lan2.state = NM.DeviceState.ACTIVATED;
delete client.autoconnect[lan2.path];
s = newState();
check(!s.ethernet.on && lan2.calls.includes('disconnect') && client.autoconnect[lan2.path] === false,
    'a restart while off: still off, the adapter held down');
lan2.state = NM.DeviceState.DISCONNECTED;
lan2.fire('state-changed');

// on again: Autoconnect back, its best connection activated, kept
client.calls = [];
ethTile().toggle(s);
check(s.ethernet.on && shellSettings.get_boolean('ethernet-enabled') && client.autoconnect[lan2.path] === true &&
    client.calls.some(([what, conn, dev]) => what === 'activate' && conn === null && dev === lan2),
'the tap on: Autoconnect again, its best connection activated on the adapter, kept on');
check(ethTile().state(s) === 'active', 'on: the tile on, before the connection is up too');
const lan3 = new FakeDevice({state: NM.DeviceState.PREPARE});
client.devices.push(lan3);
s._syncDevices();
check(!lan3.calls.includes('disconnect') && !(lan3.path in client.autoconnect),
    'a second adapter while on: let connect');
client.devices = client.devices.filter(d => d !== lan2 && d !== lan3);

// an adapter NetworkManager manages a moment after it shows up
const late = new FakeDevice({managed: false});
client.devices = [wifi, modem, late];
client.acs = [];
client.primary_connection = null;
s._syncDevices();
check(!s.ethernet.present, 'an adapter not managed yet: no tile');
late.managed = true;
late.fire('notify::managed');
check(s.ethernet.present, 'managed now: the tile');

check(!client.badPaths, `every Autoconnect at a D-Bus object path (${client.badPaths ?? 0} not)`);

// --- the status bar's system icons

function measure(text, desc, scale) {
    const layout = PangoCairo.FontMap.get_default().create_context();
    const l = Pango.Layout.new(layout);
    const d = Pango.FontDescription.from_string(fontName(desc));
    d.set_absolute_size(d.get_size() * scale);
    l.set_font_description(d);
    l.set_text(text, -1);
    return [l, l.get_pixel_extents()[0]];
}

const BATTERY = {present: true, level: 76, plugged: true};
const base = {battery: BATTERY, powerSave: false, wifi: {connected: false, level: 4},
    mobile: {present: true, level: 3, dataType: ''}, bluetooth: {connected: false}, micOff: false, cameraOff: false,
    ethernet: {connected: false, default: false}, vpn: {connected: false}, gps: {inUse: false}};
const LTE = {present: true, level: 3, dataType: 'LTE'};
const scenarios = {
    'today-worst': {mobile: LTE, bluetooth: {connected: true}, micOff: true, cameraOff: true},
    'lan': {ethernet: {connected: true, default: true}, wifi: {connected: true, level: 4}},
    'lan-everything': {ethernet: {connected: true, default: true}, wifi: {connected: true, level: 4},
        bluetooth: {connected: true}, micOff: true, cameraOff: true, vpn: {connected: true}},
    'vpn-over-mobile': {mobile: LTE, bluetooth: {connected: true}, micOff: true, cameraOff: true,
        vpn: {connected: true}},
    'vpn-over-wifi': {wifi: {connected: true, level: 4}, bluetooth: {connected: true}, vpn: {connected: true}},
    'lan-no-gateway-wifi-vpn': {ethernet: {connected: true, default: false}, wifi: {connected: true, level: 4},
        bluetooth: {connected: true}, micOff: true, cameraOff: true, vpn: {connected: true}},
    // an app using the position: alone beside the networks, and with all that can be on at once
    'gps': {wifi: {connected: true, level: 4}, gps: {inUse: true}},
    'gps-everything': {ethernet: {connected: true, default: false}, wifi: {connected: true, level: 4},
        bluetooth: {connected: true}, micOff: true, cameraOff: true, vpn: {connected: true}, gps: {inUse: true}},
    // the battery: its cap, the charging bolt, the battery saver's plus on the charger and off it
    'on-battery': {battery: {...BATTERY, plugged: false}},
    'saver-charging': {powerSave: true},
    'saver-on-battery': {battery: {...BATTERY, plugged: false}, powerSave: true},
};
const tablet = {'tablet-wifi-lan-vpn': {mobile: {present: false}, wifi: {connected: true, level: 4},
    ethernet: {connected: true, default: true}, bluetooth: {connected: true}, micOff: true, cameraOff: true,
    vpn: {connected: true}}};
// the bars: [width, end, start limit], screen px. The S10e's hole is at the end (statusbar.js systemEnd: 889); the
// S20 FE's in the middle, LineageOS's box [480, 0, 120, 120] (cutout.js), so the icons start 42 px past it at most
const bars = {
    s10e: [1080, 889, 889 - SYSTEM_SPAN, null],
    s20: [1080, 995, Math.max(480 + 120 + 42, 995 - SYSTEM_SPAN), [480, 0, 120, 120]],
    tablet: [2560, 2560 - 74, 2560 - 74 - SYSTEM_SPAN, null],
};

// where the notification icons go: StatusBar._layoutNotifications on stand-in actors (px: logical = screen / 3)
function notifications(clockInkRight, systemLeft, holeEnd) {
    const kids = [];
    for (let i = 0; i < 5; i++)
        kids.push({visible: true, x: 0, set_position(x) {
            this.x = x * 3;
        }});
    const dot = {visible: false, x: 0, set_position(x) {
        this.x = x * 3;
    }};
    const bar = {_notifications: [...kids, dot], _dot: dot, _clockInkRight: clockInkRight, _notificationCount: 5,
        _notificationsEnd: holeEnd, _system: {left: systemLeft}, _raise: 0};
    StatusBar.prototype._layoutNotifications.call(bar);
    return {icons: kids.filter(k => k.visible).map(k => k.x), dot: dot.visible ? dot.x : null};
}

// the last white ink: where the battery ends
function inkRight(file, width, height) {
    const pb = GdkPixbuf.Pixbuf.new_from_file(file);
    const px = pb.get_pixels(), stride = pb.get_rowstride(), n = pb.get_n_channels();
    let right = -1;
    for (let y = 0; y < height; y++) {
        for (let x = width - 1; x > right; x--) {
            const i = y * stride + x * n;
            if (px[i] > 120 && px[i + 1] > 120 && px[i + 2] > 120) {
                right = x;
                break;
            }
        }
    }
    return right;
}

// the first white ink at or after @from: the system icons' start, past the clock and the notification icons
function inkLeft(file, from, width, height) {
    const pb = GdkPixbuf.Pixbuf.new_from_file(file);
    const px = pb.get_pixels(), stride = pb.get_rowstride(), n = pb.get_n_channels();
    let left = width;
    for (let y = 0; y < height; y++) {
        for (let x = Math.ceil(from); x < left; x++) {
            const i = y * stride + x * n;
            // the icons are white on the dark bar: anything well above the background is ink
            if (px[i] > 120 && px[i + 1] > 120 && px[i + 2] > 120) {
                left = x;
                break;
            }
        }
    }
    return left;
}

const H = 116, CY = 57.5;
const [clockLayout, clockInk] = measure('23:58', font(...Type.labelLargeEmphasized), 3);
const CLOCK_X = 26, CLOCK_TOP = 40;
function draw(name, state, [W, end, start, hole]) {
    const surface = new Cairo.ImageSurface(Cairo.Format.RGB24, W, H);
    const cr = new Cairo.Context(surface);
    cr.setSourceRGB(0.13, 0.13, 0.14);
    cr.paint();
    if (hole) {
        // the hole's box, dark grey, and the camera in it
        cr.rectangle(...hole);
        cr.setSourceRGB(0.2, 0.2, 0.2);
        cr.fill();
        cr.arc(hole[0] + hole[2] / 2, 40, 22, 0, 2 * Math.PI);
        cr.setSourceRGB(0, 0, 0);
        cr.fill();
    }
    const fit = fitSystemIcons(state, end, start);
    const left = paintSystemIcons(cr, state, end, CY, start);
    // the clock, and up to four notification icons where the bar puts them
    cr.moveTo(CLOCK_X - clockInk.x, CLOCK_TOP - clockInk.y);
    setSource(cr, Color.white);
    PangoCairo.show_layout(cr, clockLayout);
    const clockRight = CLOCK_X + clockInk.width;
    const notes = notifications(clockRight, left, hole ? hole[0] - 42 : Infinity);
    for (const x of notes.icons) {
        cr.arc(x + 45 / 2, CY, 19, 0, 2 * Math.PI);
        cr.setSourceRGB(0.55, 0.75, 1);
        cr.fill();
    }
    cr.$dispose();
    const file = `${SHOTS}/${name}.png`;
    surface.writeToPNG(file);
    const lastNote = notes.icons.length ? Math.max(...notes.icons) + 45 : clockRight;
    const from = Math.max(lastNote, hole ? hole[0] + hole[2] : 0) + 1;
    return {fit, left, file, notes, lastNote, ink: inkLeft(file, from, W, H), inkEnd: inkRight(file, W, H)};
}

const full = (extra, overrides = {}) => ({...base, ...overrides, ...extra});
for (const [barName, bar] of Object.entries(bars)) {
    const set = barName === 'tablet' ? tablet : scenarios;
    for (const [name, extra] of Object.entries(set)) {
        const state = full(extra);
        const r = draw(`${barName}-${name}`, state, bar);
        const [, end, start, hole] = bar;
        print(`  ${barName} ${name}: icons ${Math.round(end - r.left)} px from ${Math.round(r.left)}` +
            `${r.fit.dot ? ` (${r.fit.shown.length} shown, the rest a dot)` : ''}, notification icons ` +
            `${r.notes.icons.length} to ${Math.round(r.lastNote)}`);
        check(r.left >= start - 0.5, `${barName} ${name}: nothing before ${Math.round(start)}`);
        // the hole's box is drawn grey: the scan looks for white ink only
        if (hole) {
            const camera = hole[0] + hole[2];
            check(r.left >= camera, `${barName} ${name}: clear of the punch hole`);
        }
        check(r.lastNote + 22 <= r.left + 0.5, `${barName} ${name}: the notification icons stop before the system icons`);
        check(Math.abs(r.ink - r.left) <= 3, `${barName} ${name}: drawn where it says (ink from ${r.ink})`);
        // the battery's end, with its antialiased edge (statusbar.js ICONS_TAIL): the S10e's hole begins at @end
        check(r.inkEnd <= end + 2, `${barName} ${name}: nothing past ${end} (ink to ${r.inkEnd})`);
    }
}
// on the S10e and a tablet everything that can be on at once fits without a dot
for (const name of ['today-worst', 'lan', 'lan-everything', 'vpn-over-mobile', 'vpn-over-wifi', 'gps', 'gps-everything'])
    check(!fitSystemIcons(full(scenarios[name]), 889, 889 - SYSTEM_SPAN).dot, `s10e ${name}: all shown`);
check(!fitSystemIcons(full(tablet['tablet-wifi-lan-vpn']), 2486, 2486 - SYSTEM_SPAN).dot, 'tablet: all shown');
// the order: LAN left of the mobile signal, the shield leftmost; Wi-Fi gone beside a LAN that is the default network
const order = st => fitSystemIcons(st, 889, 889 - SYSTEM_SPAN).shown.map(([w]) => Math.round(w));
const lanFirst = order(full({ethernet: {connected: true, default: true}, wifi: {connected: true, level: 4},
    vpn: {connected: true}}));
check(lanFirst.length === 4, `LAN default on a phone: battery, signal, LAN, shield (${lanFirst.join(' ')})`);
// the GPS arrow: there only while the position is in use, left of the networks and right of Bluetooth
const withGps = order(full({wifi: {connected: true, level: 4}, bluetooth: {connected: true}, gps: {inUse: true}}));
const noArrow = order(full({wifi: {connected: true, level: 4}, bluetooth: {connected: true}}));
check(withGps.length === noArrow.length + 1 && withGps[3] === 32 && withGps[4] === 42,
    `the GPS arrow between the networks and Bluetooth (${withGps.join(' ')} / ${noArrow.join(' ')})`);
// ... light blue once the GPS has a fix, white while it is looking: the bar drawn both ways, its blue pixels counted
function bluePixels(file) {
    const pb = GdkPixbuf.Pixbuf.new_from_file(file);
    const px = pb.get_pixels(), stride = pb.get_rowstride(), n = pb.get_n_channels();
    let count = 0;
    for (let y = 0; y < pb.get_height(); y++) {
        // the system icons' half of the bar: the notification icons' stand-ins are blue too
        for (let x = 560; x < pb.get_width(); x++) {
            const i = y * stride + x * n;
            if (Math.abs(px[i] - 100) < 12 && Math.abs(px[i + 1] - 181) < 12 && Math.abs(px[i + 2] - 246) < 12)
                count++;
        }
    }
    return count;
}
const gpsState = locked => full({wifi: {connected: true, level: 4}, gps: {inUse: true, locked}});
const surfaces = [false, true].map(locked => {
    const surface = new Cairo.ImageSurface(Cairo.Format.RGB24, 1080, H);
    const cr = new Cairo.Context(surface);
    cr.setSourceRGB(0.13, 0.13, 0.14);
    cr.paint();
    paintSystemIcons(cr, gpsState(locked), 889, CY, 889 - SYSTEM_SPAN);
    cr.$dispose();
    const file = `${SHOTS}/s10e-gps-${locked ? 'locked' : 'looking'}.png`;
    surface.writeToPNG(file);
    return bluePixels(file);
});
check(surfaces[0] === 0, `looking for a fix: the arrow is not blue (${surfaces[0]} blue pixels)`);
check(surfaces[1] > 150, `a fix: the arrow is light blue (${surfaces[1]} blue pixels)`);
const noModem = order(full({mobile: {present: false}, ethernet: {connected: true, default: true},
    wifi: {connected: true, level: 4}}));
check(noModem.length === 3, `LAN default without a modem: battery, Wi-Fi, LAN (${noModem.join(' ')})`);
const noGateway = order(full({ethernet: {connected: true, default: false}, wifi: {connected: true, level: 4}}));
check(noGateway.length === 4, `a LAN that is not the default: Wi-Fi stays (${noGateway.join(' ')})`);

// --- the quick settings' Ethernet tile

const largeOnes = present => sized(DEFAULT_ORDER, id => id !== 'ethernet' || present)
    .filter(([, kind]) => kind === 'large').map(([id]) => id).join();
check(largeOnes(true) === 'wifi,bluetooth,mobile,ethernet' && largeOnes(false) === 'wifi,bluetooth,mobile,dnd',
    `a phone's large tiles by default: ${largeOnes(true)}; without an adapter ${largeOnes(false)}`);
const ids = _TILES.map(spec => spec.id);
check(ids.indexOf('ethernet') === ids.indexOf('mobile') + 1, 'a tablet\'s: Ethernet right after Mobile data');
const eth = _TILES.find(spec => spec.id === 'ethernet');
const tileState = ethernet => ({ethernet, setEthernet(on) {
    this.set = on;
}});
check(!eth.present(tileState({present: false})), 'no adapter: no tile');
check(eth.present(tileState({present: true})), 'an adapter: the tile');
check(eth.state(tileState({present: true, on: true, enabled: false})) === 'active' &&
    eth.state(tileState({present: true, on: false, enabled: true})) === 'active' &&
    eth.state(tileState({present: true, on: false, enabled: false})) === 'inactive',
'on as the switch is, or while a connection is up');
check(eth.secondary(tileState({enabled: true, connected: true})) === 'Connected' &&
    eth.secondary(tileState({enabled: true, connected: false})) === 'Connecting…' &&
    eth.secondary(tileState({enabled: false})) === '', 'its second line');
const ts = tileState({present: true, on: true, enabled: true});
eth.toggle(ts);
const ts2 = tileState({present: true, on: false, enabled: false});
eth.toggle(ts2);
check(ts.set === false && ts2.set === true, 'a tap turns it off, and on again');
check(eth.panel === 'ethernet' && eth.icon() === 'fa_network_wired', 'long press: Settings\' "ethernet"; the LAN icon');

// the phone's grid with and without the tile
function grid(present) {
    const byId = id => _TILES.find(spec => spec.id === id);
    const kinds = new Map(sized(DEFAULT_ORDER, id => id !== 'ethernet' || present));
    const tiles = DEFAULT_ORDER.map(id => ({spec: byId(id), kind: kinds.get(id) ?? 'small', visible: true,
        setWidthPx() {}}));
    const panel = {
        _tiles: tiles, _state: {ethernet: {present}},
        _header: {setPhone() {}}, _brightness: {setSpan() {}}, _footer: {set_size() {}},
        _settingsButton: {}, _powerButton: {}, _editButton: {}, set_size() {}, _leaveLand() {},
        _placeSmallPanel() {},
    };
    panel._shownTiles = QSPanel.prototype._shownTiles;
    const layout = {qs: {width: 984, columns: 2, smallColumns: 4, gap: 24, left: 48, trackEnd: 0, autoSize: 0,
        settingsCX: 0, powerCX: 0}, header: {}, width: 1080, height: 2280};
    QSPanel.prototype._setPhone.call(panel, layout);
    return Object.fromEntries(tiles.filter(t => !t._hidden).map(t => [t.spec.id, t._row]));
}
const withLan = grid(true), without = grid(false);
check(withLan.ethernet === 1 && withLan.mobile === 1 && withLan.dnd === 2 && withLan.airplane === 2,
    `with an adapter: Mobile data and Ethernet on the second row, Modes the first small tile ${
        JSON.stringify(withLan)}`);
check(!('ethernet' in without) && without.dnd === 1 && without.airplane === 2,
    `without one: no tile, the grid as before (${JSON.stringify(without)})`);

print(failures ? `${failures} FAILED` : 'all passed');
print(`shots: ${SHOTS}`);
if (failures)
    imports.system.exit(1);
