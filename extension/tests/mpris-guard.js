// mprisguard.js (mpris-guard.sh): a media player gone from the bus before both its proxies are ready closes itself, and
// the other proxy's ready callback, which comes after, does nothing, never throwing; a player that stays works as
// before; and the shell's own callbacks come back once the guard goes.
import {MprisPlayer} from './mpris.js';
import {guardMprisPlayers} from './mprisguard.js';

let failures = 0;
function check(what, ok) {
    print(`${ok ? 'ok' : 'FAIL'}  ${what}`);
    if (!ok)
        failures++;
}
const proxy = owner => ({g_name_owner: owner, connected: 0, connectObject() {
    this.connected++;
}, disconnectObject() {}});
const throws = f => {
    try {
        f();
        return false;
    } catch (e) {
        return e instanceof TypeError;
    }
};

const shells = [MprisPlayer.prototype._onMprisProxyReady, MprisPlayer.prototype._onPlayerProxyReady];
// the shell's own: the name gone before the player's proxy is ready, its callback throws (the journal's rejection)
let p = new MprisPlayer(proxy(null), proxy(null));
p.ready.mpris();
check('unguarded: the second callback throws', throws(() => p.ready.player()));

const unguard = guardMprisPlayers(MprisPlayer);
// gone: closed by the first, the second does nothing, in either order
p = new MprisPlayer(proxy(null), proxy(null));
check('gone, Mpris first: closed', !throws(() => p.ready.mpris()) && p._playerProxy === null);
check('gone, then Player: no throw', !throws(() => p.ready.player()) && p.updated === 0);
p = new MprisPlayer(proxy(null), proxy(null));
check('gone, Player first: as the shell has it', !throws(() => p.ready.player()) && p.updated === 1);
check('gone, then Mpris: closed, no throw', !throws(() => p.ready.mpris()) && p._mprisProxy === null);
// there: both callbacks run as the shell's
const m = proxy(':1.42'), q = proxy(':1.42');
p = new MprisPlayer(m, q);
p.ready.mpris();
p.ready.player();
check('there: both ran', m.connected === 1 && q.connected === 1 && p.updated === 1 && p._mprisProxy === m);
// the shell's own back
unguard();
check('unguarded again: the shell\'s callbacks', MprisPlayer.prototype._onMprisProxyReady === shells[0] &&
    MprisPlayer.prototype._onPlayerProxyReady === shells[1]);
p = new MprisPlayer(proxy(null), proxy(null));
p.ready.mpris();
check('unguarded again: throws as before', throws(() => p.ready.player()));
// a shell without the class (or the callbacks renamed): nothing done, nothing to undo
check('no class: nothing', !throws(() => guardMprisPlayers(undefined)()));
check('no callbacks: nothing', !throws(() => guardMprisPlayers(class {})()));

if (failures) {
    print(`${failures} failed`);
    imports.system.exit(1);
}
print('ok');
