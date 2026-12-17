# modules.sh DIR: the stand-ins power.js, chord.js, keylaunch.js and volumegrabs.js import, written into DIR beside copies of them
# (power-keys.sh), each a small module re-exporting mock/shell.js or saying what the real one would
d=$1
for m in Clutter Meta Shell St; do
	printf "import {%s as m} from './shell.js';\nexport default m;\n" "$m" > "$d/gi-$m.js"
done
printf "import {Main} from './shell.js';\nexport const {layoutManager, wm} = Main;\n" > "$d/main.js"
printf "export class EventEmitter {\n    emit() {}\n}\n" > "$d/signals.js"
printf "export const captureScreenshot = async () => {};\n" > "$d/screenshot.js"
printf "export class Aod {}\nexport class Panel {}\n" > "$d/aod.js"
printf "export class HardwareKeys {}\n" > "$d/keys.js"
printf "export const animate = () => ({stop() {}});\nexport const bezier = () => t => t;\nexport const LINEAR = t => t;\nexport const FAST_OUT_SLOW_IN = t => t;\n" > "$d/motion.js"
printf "export const displayConfig = async () => null;\nexport const STATE_TYPE = null;\nexport const ORIENTATION_TAGS = false;\n" > "$d/rotation.js"
printf "export const geometry = {connectObject() {}, disconnectObject() {}};\nexport const TABLET = false;\n" > "$d/units.js"
printf "export const Color = {white: 0};\nexport const cogl = () => null;\n" > "$d/palette.js"
printf "export const overWindows = () => {};\n" > "$d/scanout.js"
# the apps' idle inhibitors (idleinhibit.js, its own test idle-inhibit.sh): none, and no org.freedesktop.ScreenSaver
printf "export function serveScreenSaver() {}\nexport class IdleInhibitors {\n    constructor() {\n        this.inhibited = false;\n    }\n\n    connectObject() {}\n\n    disconnectObject() {}\n\n    destroy() {}\n}\n" > "$d/idleinhibit.js"
printf "export const panelIndex = () => 0;\nexport const externalMonitor = () => null;\n" > "$d/screens.js"
# the charging looks (chargemiui.js, chargeoneui.js) and which one shows (shellthemes.js): none on the screen here
for c in MiuiCharge OneUiCharge; do
	printf "export class %s {\n    constructor() {\n        this.actor = {connectObject() {}};\n    }\n\n    start() {}\n\n    stop() {}\n}\n" "$c" > "$d/charge-$c.js"
done
printf "export {MiuiCharge} from './charge-MiuiCharge.js';\n" > "$d/chargemiui.js"
printf "export {OneUiCharge} from './charge-OneUiCharge.js';\n" > "$d/chargeoneui.js"
printf "export const chargeLook = () => 'gnome';\n" > "$d/shellthemes.js"
