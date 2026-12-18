// GNOME Shell's media players (ui/mpris.js MprisPlayer, one for every org.mpris.MediaPlayer2.* name on the session
// bus, in each MprisSource: the shell's media controls and media.js's card) make two D-Bus proxies each, and close
// themselves (both proxies dropped) when the first is ready and the name is gone already. The second's ready callback
// then reads its proxy, now null, and throws, inside GJS's proxy wrapper's promise: "Unhandled promise rejection" in
// the journal, with no stack but the main loop's (init.js:20:20). A player on the bus for under a second does it:
// Podcasts' hourly refresh in the background (vibeos-podcasts --refresh, also the one missed while the tablet slept,
// at its wake), two at a time on the Mi Pad 5 (12-18), one per MprisSource; on the desk 23 in 160 short-lived players
// (fx-mpris2). Those callbacks are skipped once the player is closed: guardMprisPlayers(), until the function it
// returns is called.
import * as Mpris from 'resource:///org/gnome/shell/ui/mpris.js';

// each callback, and the proxy it reads
const READY = [['_onMprisProxyReady', '_mprisProxy'], ['_onPlayerProxyReady', '_playerProxy']];

export function guardMprisPlayers(player = Mpris.MprisPlayer) {
    const proto = player?.prototype;
    const saved = [];
    for (const [name, proxy] of READY) {
        const own = proto && Object.getOwnPropertyDescriptor(proto, name);
        const ready = own?.value;
        if (typeof ready !== 'function')
            continue;
        saved.push([name, own]);
        // (a player made from now on binds this one: MprisPlayer's constructor)
        Object.defineProperty(proto, name, {...own, value: function (...args) {
            if (!this[proxy])
                return undefined;
            return ready.apply(this, args);
        }});
    }
    return () => {
        for (const [name, own] of saved)
            Object.defineProperty(proto, name, own);
        saved.length = 0;
    };
}
