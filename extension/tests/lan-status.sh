#!/bin/sh
# lan-status.sh SOURCE_DIR [SHOTS_DIR]: the LAN and the VPN in the status bar and the quick settings. state.js's
# ethernet and vpn on a stand-in NetworkManager client (managed Ethernet only, never a USB gadget's link to a PC even
# when it is managed, a VPN only once connected, the
# Ethernet switch, off kept across a replug and a restart in vibeos.Shell's ethernet-enabled); statusbar.js's system icons drawn with cairo into PNGs (SHOTS_DIR, else the test's own) on the
# S10e's, the S20 FE's and a tablet's bars: the order, Wi-Fi left out beside a LAN that is the default network, and
# nothing past the S20's punch hole or into the clock and notification icons, the rest a dot; qs.js's Ethernet tile
# (shown only with an adapter, after Mobile data, Modes then the first small tile). GNOME Shell's modules are
# stand-ins; GLib, Gio, GObject, Pango, PangoCairo and cairo are real. No device, no NetworkManager, no shell.
set -eu
src=$1
here=$(cd "$(dirname "$0")" && pwd)
# Pango, PangoCairo and GdkPixbuf's typelibs: without them, skipped (77)
gjs -c "imports.gi.PangoCairo; imports.gi.GdkPixbuf; imports.cairo;" 2>/dev/null ||
	{ echo "lan-status.sh: no PangoCairo, GdkPixbuf or cairo for gjs: skipped"; exit 77; }
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
shots=${2:-$t/shots}
mkdir -p "$t/m" "$shots"

# the repository's Google Sans Flex and Roboto, nothing of the system's
roboto=$(cd "$src/../libvibeos/fonts" 2>/dev/null && pwd || true)
sansflex=$(cd "$src/../fonts/sansflex" 2>/dev/null && pwd || true)
cat > "$t/fonts.conf" <<EOF
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  ${sansflex:+<dir>$sansflex</dir>}
  ${roboto:+<dir>$roboto</dir>}
  <cachedir>$t/fc-cache</cachedir>
</fontconfig>
EOF
export FONTCONFIG_FILE="$t/fonts.conf"

# the modules under test, their imports moved to the stand-ins
for f in statusbar.js palette.js state.js qs.js icondata.js faicondata.js; do
	sed -E -e "s#^import 'gi://GnomeBluetooth\?version=3.0';##" \
	    -e "s#'gi://(Clutter|Cogl|GnomeBluetooth|GnomeDesktop|GUdev|Gvc|Meta|NM|Shell|St)'#'./gi-\1.js'#" \
	    -e "s#'resource:///org/gnome/shell/(ui|misc|ui/status)/([a-zA-Z]+\.js)'#'./shell-\2'#" \
	    "$src/$f" > "$t/m/$f"
done
grep -q "'./gi-St.js'" "$t/m/statusbar.js" && grep -q "'./gi-NM.js'" "$t/m/state.js" ||
	{ echo "lan-status.sh: the imports were not moved" >&2; exit 1; }
# qs.js's tile specs for the test
printf "\nexport {TILES as _TILES};\n" >> "$t/m/qs.js"
# the tiles' order as it is (its default and sizes), the edit mode a stand-in
cp "$src/tileorder.js" "$t/m/"
# Material's geometry (shadematerial.js: plain arithmetic), as it is
cp "$src/shadematerial.js" "$t/m/"
printf "export class TileEditPage {}\n" > "$t/m/tileedit.js"
# icons.js: its painters as they are, its actor classes (St.DrawingArea's virtual functions) stand-ins
sed -E -e "s#'gi://St'#'./gi-St.js'#" -e '/^\/\/ St.DrawingArea draws its picture again/,$d' "$src/icons.js" \
	> "$t/m/icons.js"
cat >> "$t/m/icons.js" <<'EOF'
export const Canvas = GObject.registerClass({GTypeName: 'LanTestCanvas'}, class Canvas extends GObject.Object {
    constructor() {
        super();
    }

    queue_repaint() {}

    set_position() {}

    set_width() {}
});
export const VectorIcon = GObject.registerClass({GTypeName: 'LanTestVectorIcon'},
    class VectorIcon extends GObject.Object {});
EOF
grep -q 'export function paintIconData' "$t/m/icons.js" ||
	{ echo "lan-status.sh: icons.js's painters were cut" >&2; exit 1; }

# gi stand-ins: any class or enum the modules ask for, a GObject class of its own (they subclass some at load)
for m in Clutter Cogl GnomeBluetooth GnomeDesktop Gvc Meta Shell St; do
	cat > "$t/m/gi-$m.js" <<EOF
import {stub} from './stub.js';
export default stub('$m');
EOF
done
cat > "$t/m/stub.js" <<'EOF'
import GObject from 'gi://GObject';
let n = 0;
export function stub(ns) {
    const made = {};
    return new Proxy(made, {
        get(o, k) {
            if (typeof k !== 'string')
                return undefined;
            return o[k] ??= GObject.registerClass({GTypeName: `LanTest${ns}${k}${n++}`},
                class extends GObject.Object {
                    constructor() {
                        super();
                    }
                });
        },
    });
}
EOF
# GUdev: a client that knows a net device's DEVTYPE from the test's table (devtypes) and no other device
cat > "$t/m/gi-GUdev.js" <<'EOF'
export const devtypes = new Map();
class Device {
    constructor(devtype) {
        this._devtype = devtype;
    }

    get_devtype() {
        return this._devtype;
    }
}
class Client {
    query_by_subsystem() {
        return [];
    }

    query_by_subsystem_and_name(subsystem, name) {
        return subsystem === 'net' && devtypes.has(name) ? new Device(devtypes.get(name)) : null;
    }

    connectObject() {}

    disconnectObject() {}
}
export default {Client, Device};
EOF
# NetworkManager: the enums state.js reads (libnm's values) and its device classes, for instanceof
cat > "$t/m/gi-NM.js" <<'EOF'
// NM.Object's get_path is the D-Bus object path; NM.Device's own, which hides it, the port's sysfs path
class NMObject {
    get_path() {
        return this.dbusPath;
    }
}
class Device extends NMObject {}
export default {
    Object: NMObject,
    DeviceType: {ETHERNET: 1, WIFI: 2, MODEM: 8, VETH: 20, BRIDGE: 13},
    DeviceState: {UNKNOWN: 0, UNMANAGED: 10, UNAVAILABLE: 20, DISCONNECTED: 30, PREPARE: 40, CONFIG: 50,
        NEED_AUTH: 60, IP_CONFIG: 70, IP_CHECK: 80, SECONDARIES: 90, ACTIVATED: 100, DEACTIVATING: 110, FAILED: 120},
    ActiveConnectionState: {UNKNOWN: 0, ACTIVATING: 1, ACTIVATED: 2, DEACTIVATING: 3, DEACTIVATED: 4},
    Device,
    DeviceWifi: class DeviceWifi extends Device {},
    DeviceModem: class DeviceModem extends Device {},
    DeviceEthernet: class DeviceEthernet extends Device {},
    // Gio._promisify at load
    Client: class Client {
        static new_async() {}

        static new_finish() {}
    },
    utils_ssid_to_utf8: () => '',
};
EOF
cat > "$t/m/shell-main.js" <<'EOF'
export const layoutManager = {};
export const messageTray = {getSources: () => []};
export const brightnessManager = {globalScale: null};
EOF
printf "export class BroadbandModem {\n    connectObject() {}\n\n    disconnectObject() {}\n}\n" > "$t/m/shell-modemManager.js"
printf "export const getRfkillManager = () => null;\n" > "$t/m/shell-rfkill.js"
printf "export const getDefault = () => null;\n" > "$t/m/shell-systemActions.js"
printf "export const getMixerControl = () => null;\n" > "$t/m/shell-volume.js"
printf "export class Brightness {}\n" > "$t/m/brightness.js"
printf "export class ChargeMeter {}\n" > "$t/m/chargepower.js"
printf "export class PrivacySwitches {}\n" > "$t/m/privacy.js"
printf "export const setUserOrientationLock = () => {};\nexport const userOrientationLock = () => false;\n" \
	> "$t/m/rotation.js"
printf "export const addEndMark = () => {};\n" > "$t/m/endmark.js"
printf "export class MediaCard {}\n" > "$t/m/media.js"
# the Top shade's sculpted looks (qsskin.js): none chosen here
cat > "$t/m/qsskin.js" <<'EOF'
export class ButtonSkin {}
export class PanelSkin {}
export class PillSkin {}
export class SliderSkin {}
export class TileSkin {}
export const dropSkinCaches = () => {};
export const prebake = () => () => {};
EOF
printf "export class SpongyList {}\n" > "$t/m/spongy.js"
cat > "$t/m/volume.js" <<'EOF'
export const RINGER_MODES = [{profile: 'full', icon: 'ic_volume_ringer'},
    {profile: 'silent', icon: 'ic_volume_ringer_mute'}, {profile: 'quiet', icon: 'ic_volume_ringer_vibrate'}];
export const FEEDBACKD_SCHEMA = 'org.sigxcpu.feedbackd';
EOF
cat > "$t/m/l10n.js" <<'EOF'
export const _ = s => s;
export const N_ = s => s;
export const pgettext = (c, s) => s;
export const ngettext = (a, b, n) => n === 1 ? a : b;
export const formatDate = () => '';
export const formatNumber = n => `${n}`;
export const formatPercent = n => `${n}%`;
export const DATE_SHORT = '';
EOF
cat > "$t/m/motion.js" <<'EOF'
export const animate = () => ({stop() {}});
export const animateSpring = () => ({stop() {}});
export const clamp = (v, a = 0, b = 1) => Math.min(Math.max(v, a), b);
export const lerp = (a, b, t) => a + (b - a) * t;
export class Spring {}
export class Animator {}
EOF
cat > "$t/m/settings.js" <<'EOF'
export const opened = [];
export const openSettings = panel => opened.push(panel);
EOF
cat > "$t/m/appicon.js" <<'EOF'
export const appCircle = () => null;
export const sourceApp = () => null;
EOF
# the reference phone's units (units.js: 1080 px wide, 3 px a dp)
cat > "$t/m/units.js" <<'EOF'
export const SCALE = 3;
export const SCREEN_SCALE = 3;
export const SCREEN_W = 1080;
export const SCREEN_H = 2280;
export const TABLET = false;
export const px = v => v / SCALE;
export const dp = v => v;
export const sp = dp;
export const screenPixels = () => {};
EOF

# vibeos.Shell's ethernet-enabled, the repository's schema in memory
mkdir -p "$t/schemas"
cp "$src/../vibeos-launcher/data/vibeos.Shell.gschema.xml" "$t/schemas/"
glib-compile-schemas "$t/schemas"

cp "$here/lan-status.js" "$t/m/"
cd "$t/m"
GSETTINGS_BACKEND=memory GSETTINGS_SCHEMA_DIR="$t/schemas" LAN_SHOTS="$shots" gjs -m lan-status.js
