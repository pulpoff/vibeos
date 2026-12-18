// lock-route.js (run by lock-route.sh): GNOME Shell's screen shield as 51.1 wires it (a stand-in: logind's Lock and
// Unlock signals to lock() and deactivate(), lock() making itself modal and building its own UnlockDialog, which takes
// the top modal grab), under power.js. Checked:
//   ours      org.gnome.ScreenSaver at /org/gnome/ScreenSaver is the extension's, the shell's own object gone
//   Lock      logind's Lock (`loginctl lock-session`) locks the VibeOS keyguard; the shield builds no UnlockDialog,
//             takes no modal grab and pushes no session mode
//   Unlock    logind's Unlock is left to the keyguard: it stays locked, and the shield does nothing
//   others    the shell's lock action (lock(true)), its dialog (showDialog()), the session going idle
//             (_onStatusChanged) and org.gnome.ScreenSaver's Lock: no UnlockDialog, the keyguard's lock or sleep
//   dark      a Lock with the screen asleep: the keyguard locks under the black layer, whose grab stays the top one
//   gap       the extension disabled (Power destroyed): org.gnome.ScreenSaver still ours, not the shell's, and a Lock
//             builds no UnlockDialog
//   again     enabled again (a new Power): the next Lock is its keyguard's
//   other     a ScreenLock without ownsShellLock (screenlock.js), run first: the shield keeps its own lock(), a sleep
//             still locks through the interface, and org.gnome.ScreenSaver stays the shell's
// On power.js before 11-30 "Lock", "gap" and "again" fail: the shield built its UnlockDialog over the keyguard (the S20's
// lock screen that took no touch) and destroy gave org.gnome.ScreenSaver back to the shell.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import * as Main from './main.js';
import {Power} from './power.js';

let failures = 0;
function check(name, got, want) {
    const ok = JSON.stringify(got) === JSON.stringify(want);
    print(ok ? 'PASS' : 'FAIL', name, ok ? '' : `got ${JSON.stringify(got)}, want ${JSON.stringify(want)}`);
    if (!ok)
        failures++;
}

// ---- GNOME Shell's side, as 51.1 has it ---------------------------------------------------------------------------

// shellDBus.js ScreenSaverDBus: the shell's own org.gnome.ScreenSaver (ShellOnly tells it from the extension's)
const SHELL_IFACE = `<node>
  <interface name="org.gnome.ScreenSaver">
    <method name="GetActive"><arg type="b" direction="out"/></method>
    <method name="ShellOnly"><arg type="s" direction="out"/></method>
  </interface>
</node>`;
const shellScreenSaver = Gio.DBusExportedObject.wrapJSObject(SHELL_IFACE, {
    GetActive: () => false,
    ShellOnly: () => 'the shell',
});
shellScreenSaver.export(Gio.DBus.session, '/org/gnome/ScreenSaver');

// logind's session object: its Lock and Unlock signals
const loginSession = {
    handlers: new Map(),
    connectSignal(name, handler) {
        this.handlers.set(name, [...this.handlers.get(name) ?? [], handler]);
    },
    emit(name) {
        for (const handler of this.handlers.get(name) ?? [])
            handler();
    },
};

let dialogsBuilt = 0;
let deactivated = 0;
class UnlockDialog {
    constructor() {
        dialogsBuilt++;
        this.grab = Main.pushModal(this, {});
    }
}

// ui/screenShield.js, its ways into a lock screen as 51.1 has them
class ScreenShield {
    constructor() {
        this._screenSaverDBus = {_dbusImpl: shellScreenSaver};
        this._grab = null;
        this._dialog = null;
        this._isActive = false;
        loginSession.connectSignal('Lock', () => this.lock(false));
        loginSession.connectSignal('Unlock', () => this.deactivate(false));
    }

    _becomeModal() {
        this._grab ??= Main.pushModal('uiGroup', {});
    }

    _ensureUnlockDialog() {
        this._dialog ??= new UnlockDialog();
        return true;
    }

    activate() {
        this._becomeModal();
        if (!this._isActive)
            Main.sessionMode.pushMode('unlock-dialog');
        this._isActive = true;
        this._ensureUnlockDialog();
    }

    showDialog() {
        this._becomeModal();
        this._ensureUnlockDialog();
    }

    lock() {
        this._becomeModal();
        this.activate();
    }

    deactivate() {
        deactivated++;
    }

    _onStatusChanged(status) {
        if (status === 3)   // gnome-session's presence: idle
            this.activate();
    }
}
const shield = new ScreenShield();
Main.setScreenShield(shield);

// ---- the extension's side -----------------------------------------------------------------------------------------

function keyguard() {
    return {
        showing: false,
        ownsShellLock: true,
        locks: 0,
        lock() {
            this.locks++;
            this.showing = true;
        },
        connectObject() {},
        disconnectObject() {},
    };
}

// a Power as far as its lock and destroy go (power-keys.js builds them the same way)
function power(guard) {
    const p = Object.create(Power.prototype);
    Object.assign(p, {
        _keyguard: guard, _state: 'awake', _active: false, _grab: null, _lockId: 0, _longPressId: 0,
        _agentHeld: false, _wakeWaitId: 0, _plugWaitId: 0, _system: null, _activeId: 0, _fadeAnim: null,
        _idleWatch: 0, _idleMonitor: {remove_watch() {}}, _sessionManager: null, _keys: {destroy() {}},
        _coverCancellable: null, _upower: null, _panel: {hasLowPower: true, wakeGesture() {}, lowPower() {}},
        _aod: {destroy() {}}, _monitors: {power_save_blocked: false, disconnectObject() {}}, _vibeos: null,
        _session: {disconnectObject() {}}, layer: {show() {}, hide() {}, destroy() {}, disconnectObject() {},
            opacity: 0},
        // the charging animations (power.js's MiuiCharge and OneUiCharge), which destroy stops
        _charge: {stop() {}}, _chargeBar: {stop() {}}, _chargeNow: null, _chargeOver: false,
        slept: [],
    });
    p.goToSleep = reason => p.slept.push(reason);
    p._exportScreenSaver();
    return p;
}

// which object answers at /org/gnome/ScreenSaver: 'the shell', 'ours' (no ShellOnly, a GetActive) or 'none'
function call(method) {
    return new Promise(resolve => Gio.DBus.session.call('org.gnome.ScreenSaver', '/org/gnome/ScreenSaver',
        'org.gnome.ScreenSaver', method, null, null, Gio.DBusCallFlags.NONE, 5000, null, (bus, res) => {
            try {
                resolve({value: bus.call_finish(res).deepUnpack()[0]});
            } catch (e) {
                resolve({error: e.message});
            }
        }));
}
async function answering() {
    const shellOnly = await call('ShellOnly');
    if ('value' in shellOnly)
        return shellOnly.value;
    const active = await call('GetActive');
    return 'value' in active ? 'ours' : 'none';
}
const stock = () => ({dialogs: dialogsBuilt, shieldGrab: !!shield._grab, modes: Main.sessionMode.modes.join('>')});
const noStock = {dialogs: 0, shieldGrab: false, modes: 'vibeos'};

Gio.bus_own_name_on_connection(Gio.DBus.session, 'org.gnome.ScreenSaver', Gio.BusNameOwnerFlags.ALLOW_REPLACEMENT,
    null, null);

// a lock that does not own GNOME's, first: the held shield and name are for the life of the shell, so after a Power that
// holds them there is no shell's own left to look at
const shieldOwn = [shield.lock, shield.activate, shield.showDialog, shield._onStatusChanged];
const foreign = keyguard();
foreign.ownsShellLock = false;
const holdsNothing = power(foreign);
check('other: org.gnome.ScreenSaver stays the shell\'s', await answering(), 'the shell');
check('other: the shield keeps its own lock(), activate(), showDialog() and idle path',
    [shield.lock, shield.activate, shield.showDialog, shield._onStatusChanged].map((f, k) => f === shieldOwn[k]),
    [true, true, true, true]);
holdsNothing._lockNow();
check('other: a sleep still locks through the lock', [foreign.locks, foreign.showing], [1, true]);

let guard = keyguard();
let p = power(guard);
check('ours: org.gnome.ScreenSaver is the extension\'s', await answering(), 'ours');

loginSession.emit('Lock');
check('Lock: logind\'s Lock locks the VibeOS keyguard', [guard.locks, guard.showing], [1, true]);
check('Lock: GNOME\'s own lock screen is never built, nor made modal', stock(), noStock);
check('Lock: no modal grab is left of it', Main.modals.length, 0);

loginSession.emit('Unlock');
check('Unlock: the keyguard stays locked, the shield does nothing', [guard.showing, deactivated], [true, 0]);

shield.lock(true);
shield.showDialog();
shield._onStatusChanged(3);
check('others: the lock action and the dialog lock the keyguard, idle does nothing', guard.locks, 3);
const viaBus = await call('Lock');
check('others: org.gnome.ScreenSaver\'s Lock puts the screen to sleep (power.js)', [!viaBus.error, p.slept], [true,
    ['lock']]);
check('others: still no GNOME lock screen', stock(), noStock);

// asleep: the black layer's grab up (power.js _showLayer); the keyguard locks under it, and it stays the top one
guard.showing = false;
p._grab = Main.pushModal(p.layer, {});
loginSession.emit('Lock');
check('dark: locked under the black layer, whose grab stays the top one',
    [guard.locks, Main.modals.length, Main.modals[Main.modals.length - 1]?.actor === p.layer], [4, 1, true]);
Main.popModal(p._grab);
p._grab = null;

// the extension disabled
p.destroy();
check('gap: org.gnome.ScreenSaver stays the extension\'s, not the shell\'s', await answering(), 'ours');
const locksBefore = guard.locks;
loginSession.emit('Lock');
check('gap: a Lock builds no GNOME lock screen', stock(), noStock);
check('gap: and reaches no keyguard that is gone', guard.locks, locksBefore);

// enabled again
guard = keyguard();
p = power(guard);
check('again: org.gnome.ScreenSaver is the new one\'s', await answering(), 'ours');
loginSession.emit('Lock');
check('again: the next Lock is the new keyguard\'s', [guard.locks, stock()], [1, noStock]);

print(failures ? `${failures} FAILED` : 'ALL PASSED');
System.exit(failures ? 1 : 0);
