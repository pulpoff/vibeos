// swipe-rules.js RULES_DIR [SOURCE_ROOT]: 45-vibeos-swipe.rules and 50-vibeos-set-screen-lock.rules as polkitd runs
// them, against a stand-in of its polkit object and of its subjects. Runs under node or gjs (meson runs whichever it
// finds).
//
//   - with Swipe (the user in vibeos-swipe and in sudo, in the active local session on seat0), install, uninstall and
//     the Settings actions are YES, at once and without a prompt;
//   - every exception is left to polkit as before (NOT_HANDLED), pkexec running a program too (but VibeOS's own
//     helpers, each under its own action: the system update, the SSH switch), and so is any action the rule does not
//     list;
//   - every admin action of VibeOS's own: each org.vibeos.* action in the policies under SOURCE_ROOT (its */data and
//     */*/data) that polkit would ask for in the active session (allow_active auth_*) is YES with Swipe, for the
//     program its policy names (pkexec's), and only for that one; the walk finds at least the system update's and
//     the SSH switch's (the owner, 12-05: the SSH switch asked for a password with Swipe, "same as installing apps");
//   - the same for a process outside any session (no seat, no session: App Installer started by D-Bus activation, an
//     app from the launcher), which polkit counts as the user's graphical session, local and active as that is;
//   - nothing is granted to an ssh login (not local), a session in the background (not active), another seat, root, a
//     user not in vibeos-swipe, or one in it who is not an administrator; nor to a process outside any session when
//     the user's graphical session is not local or not active;
//   - set-screen-lock: YES for the active local session, NO for anything else;
//   - both files are ES5, as polkitd's duktape needs: no arrow functions, let, const, classes or template strings.
/* eslint-disable no-var */
var isNode = typeof process !== 'undefined' && !!(process.versions && process.versions.node);
var readFile, args, out;
if (isNode) {
    var fs = require('fs');
    readFile = function (p) { return fs.readFileSync(p, 'utf8'); };
    args = process.argv.slice(2);
    out = function (s) { console.log(s); };
} else {
    var GLib = imports.gi.GLib;
    readFile = function (p) { return new TextDecoder().decode(GLib.file_get_contents(p)[1]); };
    args = ARGV;
    out = function (s) { print(s); };
}

var dir = args[0];
var failures = 0;
function check(name, ok, detail) {
    out((ok ? 'PASS ' : 'FAIL ') + name + (detail ? ' ' + detail : ''));
    if (!ok)
        failures++;
}

var Result = {NOT_HANDLED: 'NOT_HANDLED', YES: 'YES', NO: 'NO', AUTH_SELF: 'AUTH_SELF', AUTH_ADMIN: 'AUTH_ADMIN'};

// the rules of a file, as polkitd collects them (every file in one global scope)
function load(file) {
    var text = readFile(dir + '/' + file);
    var rules = [];
    var polkit = {
        Result: Result,
        addRule: function (f) { rules.push(f); },
        addAdminRule: function () {},
        log: function () {},
        spawn: function () { throw new Error('the rules spawn nothing'); },
    };
    // eslint-disable-next-line no-new-func
    new Function('polkit', text)(polkit);
    // the ES5 that duktape takes: none of ES2015's syntax (comments aside)
    var code = text.split('\n').map(function (l) { return l.replace(/\/\/.*$/, ''); }).join('\n');
    check(file + ': ES5 only', !/=>|\blet\s|\bconst\s|\bclass\s|`/.test(code));
    return function (action, subject) {
        for (var i = 0; i < rules.length; i++) {
            var r = rules[i](action, subject);
            if (r !== undefined && r !== Result.NOT_HANDLED)
                return r;
        }
        return Result.NOT_HANDLED;
    };
}

function action(id, details) {
    return {id: id, lookup: function (k) { return details && Object.prototype.hasOwnProperty.call(details, k) ? details[k] : undefined; }};
}

// the phone's owner, in its own session on its own screen, with Swipe
function subject(over) {
    var s = {user: 'user', groups: ['user', 'sudo', 'vibeos-swipe'], seat: 'seat0', session: '2', local: true,
        active: true, pid: 4242};
    for (var k in over)
        s[k] = over[k];
    s.isInGroup = function (g) { return s.groups.indexOf(g) >= 0; };
    s.isInNetGroup = function () { return false; };
    return s;
}

var swipe = load('45-vibeos-swipe.rules');

var granted = [
    'org.freedesktop.packagekit.package-install',
    'org.freedesktop.packagekit.package-remove',
    'org.freedesktop.packagekit.system-update',
    'org.freedesktop.packagekit.package-reinstall',
    'org.freedesktop.packagekit.package-downgrade',
    'org.freedesktop.packagekit.repair-system',
    'org.freedesktop.packagekit.cancel-foreign',
    'org.freedesktop.timedate1.set-timezone',
    'org.freedesktop.timedate1.set-ntp',
    'org.freedesktop.timedate1.set-time',
    'org.freedesktop.hostname1.set-machine-info',
    'org.freedesktop.hostname1.set-static-hostname',
    'org.freedesktop.locale1.set-locale',
    'org.freedesktop.NetworkManager.settings.modify.system',
    'org.freedesktop.ModemManager1.Device.Control',
    'org.opensuse.cupspkhelper.mechanism.all-edit',
    'org.freedesktop.login1.reboot-multiple-sessions',
    'org.freedesktop.login1.power-off-ignore-inhibit',
    'org.freedesktop.udisks2.filesystem-mount',
    'org.freedesktop.udisks2.eject-media',
    'org.freedesktop.accounts.set-login-option',
];
granted.forEach(function (id) {
    check('swipe: ' + id + ' needs no prompt', swipe(action(id), subject({})) === Result.YES);
});

var exceptions = [
    'org.freedesktop.policykit.exec',
    'org.freedesktop.packagekit.package-install-untrusted',
    'org.freedesktop.packagekit.system-trust-signing-key',
    'org.freedesktop.packagekit.system-sources-configure',
    'org.freedesktop.systemd1.manage-units',
    'org.freedesktop.systemd1.manage-unit-files',
    'org.freedesktop.systemd1.set-environment',
    'org.freedesktop.systemd1.reload-daemon',
    'org.freedesktop.accounts.user-administration',
    'org.freedesktop.accounts.change-own-password',
    'org.freedesktop.udisks2.open-device',
    'org.freedesktop.udisks2.open-device-system',
    'org.freedesktop.udisks2.modify-device',
    'org.freedesktop.udisks2.modify-device-system',
    'org.freedesktop.udisks2.modify-system-configuration',
    'org.freedesktop.udisks2.filesystem-fstab',
    'org.freedesktop.udisks2.filesystem-mount-system',
    'org.freedesktop.udisks2.read-system-configuration-secrets',
    'org.freedesktop.udisks2.ata-secure-erase',
    'org.freedesktop.udisks2.nvme-format-namespace',
    'org.freedesktop.udisks2.nvme-sanitize',
    'org.freedesktop.udisks2.manage-swapspace',
    'org.freedesktop.udisks2.manage-md-raid',
    'org.freedesktop.fwupd.update-internal',
    'org.freedesktop.fwupd.modify-remote',
    'org.freedesktop.fwupd.self-sign',
    'org.freedesktop.ModemManager1.Firmware',
    'org.freedesktop.login1.manage',
    'org.freedesktop.login1.attach-device',
    'org.gnome.controlcenter.remote-login-helper',
    'org.gnome.controlcenter.remote-session-helper',
    'org.gnome.remotedesktop.configure-system-daemon',
    'org.gnome.remotedesktop.enable-system-daemon',
    'org.freedesktop.realmd.configure-realm',
    'com.mesonbuild.install.run',
    'org.freedesktop.MalcontentControl.administration',
    // not listed at all: asked about as before
    'org.freedesktop.bolt.enroll',
    'org.example.unknown-action',
];
exceptions.forEach(function (id) {
    check('swipe: ' + id + ' is still asked for', swipe(action(id), subject({})) === Result.NOT_HANDLED);
});

// pkexec running a program, whatever its action is called
check('swipe: pkexec running a program is still asked for',
    swipe(action('org.freedesktop.timedate1.set-time', {program: '/usr/bin/bash'}), subject({})) === Result.NOT_HANDLED);

// the SSH switch (Settings' vibeos-ssh, on and off): its own helper only, as the system update's below
['on', 'off'].forEach(function (how) {
    var id = 'org.vibeos.ssh.' + how;
    check('swipe: SSH ' + how + ' needs no prompt',
        swipe(action(id, {program: '/usr/libexec/vibeos-ssh', command_line: '/usr/libexec/vibeos-ssh ' + how}),
            subject({})) === Result.YES);
    check('swipe: SSH ' + how + ' outside any session (Settings started from the launcher) needs no prompt',
        swipe(action(id, {program: '/usr/libexec/vibeos-ssh'}), subject({seat: undefined, session: undefined})) ===
            Result.YES);
    check('swipe: the SSH ' + how + ' action running another program is still asked for',
        swipe(action(id, {program: '/usr/bin/bash'}), subject({})) === Result.NOT_HANDLED);
    check('swipe: SSH ' + how + ' over ssh is still asked for',
        swipe(action(id, {program: '/usr/libexec/vibeos-ssh'}), subject({local: false})) === Result.NOT_HANDLED);
    check('swipe: SSH ' + how + ' with a PIN or pattern is asked for (the shell\'s PIN pad or pattern)',
        swipe(action(id, {program: '/usr/libexec/vibeos-ssh'}), subject({groups: ['user', 'sudo']})) ===
            Result.NOT_HANDLED);
});
check('swipe: another action naming the SSH helper is still asked for',
    swipe(action('org.freedesktop.policykit.exec', {program: '/usr/libexec/vibeos-ssh'}), subject({})) ===
        Result.NOT_HANDLED);

// the system update: its own helper only
check('swipe: the system update needs no prompt',
    swipe(action('org.vibeos.system-update', {program: '/usr/libexec/vibeos-system-update'}), subject({})) === Result.YES);
check('swipe: the system update action running another program is still asked for',
    swipe(action('org.vibeos.system-update', {program: '/usr/bin/bash'}), subject({})) === Result.NOT_HANDLED);
check('swipe: another action naming the helper is still asked for',
    swipe(action('org.freedesktop.policykit.exec', {program: '/usr/libexec/vibeos-system-update'}), subject({})) ===
        Result.NOT_HANDLED);
check('swipe: the system update over ssh is still asked for',
    swipe(action('org.vibeos.system-update', {program: '/usr/libexec/vibeos-system-update'}), subject({local: false})) ===
        Result.NOT_HANDLED);

// a process outside any logind session: polkit leaves its seat and session unset (sd_pid_get_session fails) and takes
// local and active from the user's graphical session. App Installer, started by D-Bus activation, is one: every
// install, update and uninstall comes from it
var seatless = {
    'no seat at all (App Installer, D-Bus activated)': {seat: undefined, session: undefined},
    'seat null': {seat: null, session: null},
    'seat empty': {seat: '', session: ''},
};
Object.keys(seatless).forEach(function (how) {
    ['org.freedesktop.packagekit.package-install', 'org.freedesktop.packagekit.package-remove',
        'org.freedesktop.packagekit.system-update', 'org.freedesktop.timedate1.set-timezone'].forEach(function (id) {
        check('swipe, outside any session, ' + how + ': ' + id + ' needs no prompt',
            swipe(action(id), subject(seatless[how])) === Result.YES);
    });
    check('swipe, outside any session, ' + how + ': a package from a file is still asked for',
        swipe(action('org.freedesktop.packagekit.package-install-untrusted'), subject(seatless[how])) ===
            Result.NOT_HANDLED);
});
check('swipe, outside any session: nothing when the graphical session is not local (an ssh login\'s own)',
    swipe(action('org.freedesktop.packagekit.package-install'), subject({seat: undefined, session: undefined,
        local: false})) === Result.NOT_HANDLED);
check('swipe, outside any session: nothing when the graphical session is in the background',
    swipe(action('org.freedesktop.packagekit.package-install'), subject({seat: undefined, session: undefined,
        active: false})) === Result.NOT_HANDLED);

// who is never let through
var others = {
    'an ssh login (not local)': {local: false},
    'a session in the background': {active: false},
    'a session on another seat': {seat: 'seat1'},
    'an ssh login on no seat': {seat: undefined, session: '7', local: false},
    'root': {user: 'root', groups: ['root', 'sudo', 'vibeos-swipe']},
    'a user with a secure lock': {groups: ['user', 'sudo']},
    'another user, not an administrator': {user: 'guest', groups: ['guest', 'vibeos-swipe']},
};
Object.keys(others).forEach(function (who) {
    check('swipe: nothing for ' + who,
        swipe(action('org.freedesktop.packagekit.package-install'), subject(others[who])) === Result.NOT_HANDLED);
});

// every admin action of VibeOS's own, from its policy as polkitd reads it: what polkit would ask for in the active
// session asks nothing with Swipe, as an install
var root = args[1];
var isDir, list;
if (isNode) {
    isDir = function (p) { try { return fs.statSync(p).isDirectory(); } catch (e) { return false; } };
    list = function (p) { try { return fs.readdirSync(p); } catch (e) { return []; } };
} else {
    isDir = function (p) { return GLib.file_test(p, GLib.FileTest.IS_DIR); };
    list = function (p) {
        var names = [];
        var d;
        try {
            d = GLib.Dir.open(p, 0);
        } catch (e) {
            return names;
        }
        for (var n = d.read_name(); n !== null; n = d.read_name())
            names.push(n);
        d.close();
        return names;
    };
}
// the policies in ROOT/*/data and ROOT/*/*/data: org.vibeos.*.policy(.in)
function policies(top) {
    var found = [];
    function look(d) {
        list(d).sort().forEach(function (n) {
            if (/^org\.vibeos\..*\.policy(\.in)?$/.test(n))
                found.push(d + '/' + n);
        });
    }
    list(top).sort().forEach(function (a) {
        if (a.charAt(0) === '.' || !isDir(top + '/' + a))
            return;
        if (isDir(top + '/' + a + '/data'))
            look(top + '/' + a + '/data');
        list(top + '/' + a).sort().forEach(function (b) {
            if (b.charAt(0) !== '.' && isDir(top + '/' + a + '/' + b + '/data'))
                look(top + '/' + a + '/' + b + '/data');
        });
    });
    return found;
}
// policies a build leaves out by a meson option that is off by default: their actions are on no phone, so Swipe has
// nothing to answer for. The option is read here: turned on, its action must be decided in 45-vibeos-swipe.rules
var leftOut = {
    // "Connect to car by USB", not offered yet: vibeos-car-usbd and its policy are not installed
    'org.vibeos.car-usb': ['apps/car/meson.options', /option\('usb', type: 'boolean', value: false,/],
};
if (root) {
    var seen = {};
    policies(root).forEach(function (file) {
        var text = readFile(file);
        var name = file.slice(root.length + 1);
        var re = /<action id="([^"]+)">([\s\S]*?)<\/action>/g;
        for (var m = re.exec(text); m !== null; m = re.exec(text)) {
            var id = m[1], body = m[2];
            var active = (/<allow_active>\s*([^<\s]*)\s*<\/allow_active>/.exec(body) || [])[1];
            var path = (/key="org\.freedesktop\.policykit\.exec\.path">\s*([^<\s]*)\s*</.exec(body) || [])[1];
            if (path)
                path = path.replace('@libexecdir@', '/usr/libexec');
            seen[id] = true;
            if (leftOut[id]) {
                var off = leftOut[id][1].test(readFile(root + '/' + leftOut[id][0]));
                check('policies: ' + id + ' (' + name + ') is left out of the packages (' + leftOut[id][0] +
                    ': off by default)', off);
                if (off)
                    continue;
            }
            if (id.indexOf('org.vibeos.') !== 0 || !/^auth_/.test(active || '')) {
                out('INFO ' + name + ': ' + id + ' is ' + active + ' in the active session, polkit asks nothing');
                continue;
            }
            check('policies, swipe: ' + id + ' (' + name + ', ' + active + ') asks nothing, as an install',
                swipe(action(id, path ? {program: path} : undefined), subject({})) === Result.YES,
                path ? 'for ' + path : '');
            check('policies, a PIN or pattern: ' + id + ' is asked for on the shell\'s prompt',
                swipe(action(id, path ? {program: path} : undefined), subject({groups: ['user', 'sudo']})) ===
                    Result.NOT_HANDLED);
            if (path) {
                check('policies, swipe: ' + id + ' for another program is still asked for',
                    swipe(action(id, {program: '/usr/bin/bash'}), subject({})) === Result.NOT_HANDLED);
            }
        }
    });
    ['org.vibeos.system-update', 'org.vibeos.ssh.on', 'org.vibeos.ssh.off'].forEach(function (id) {
        check('policies: ' + id + ' found under ' + root, seen[id] === true);
    });
} else {
    out('INFO no SOURCE_ROOT: the policies not checked');
}

var setLock = load('50-vibeos-set-screen-lock.rules');
check('set-screen-lock: the active local session without a prompt',
    setLock(action('org.vibeos.set-screen-lock'), subject({groups: ['user']})) === Result.YES);
check('set-screen-lock: no for an ssh login', setLock(action('org.vibeos.set-screen-lock'), subject({local: false})) === Result.NO);
check('set-screen-lock: no for a session in the background',
    setLock(action('org.vibeos.set-screen-lock'), subject({active: false})) === Result.NO);
check('set-screen-lock: other actions are not its business',
    setLock(action('org.freedesktop.packagekit.package-install'), subject({})) === Result.NOT_HANDLED);

out(failures ? failures + ' FAILED' : 'ALL PASSED');
if (failures) {
    if (isNode)
        process.exit(1);
    else
        imports.system.exit(1);
}
