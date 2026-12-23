// key-click-latency.js (run by sounds-pipewire.sh SOURCE_DIR key-click-latency.js; meson's benchmark
// key-click-latency): how long the keyboard's click takes to be heard, and what it costs the main loop, through the
// test's own PipeWire with WirePlumber's defaults (an idle output is suspended after 5 s).
//
//   heard      a tap every 400 ms (typing): the time from keyTap() to the first sample of the click at the default
//              sink's monitor (above 1 % of full scale), stamped with the monotonic clock as it is captured
//              (GStreamer's pulsesrc, re-timestamped on the system clock), and how long keyTap() itself took. The
//              recorder asks for 1024 frames, so that it does not set the graph's cycle itself. Recording keeps the
//              output running, so this is what a tap costs in the middle of typing.
//   paused     a tap after 6 s of nothing (a pause in typing), no recorder: the time from keyTap() to the click having
//              played, with the output's state just before the tap.
//
// The clicks as they are played now (sounds.js: held ready while the keyboard is up, with its stream of silence), and
// as they were before 2026-12-22, for comparison: libcanberra's play_full() of the sample in the server's cache
// (GSound), which the main loop waited for. It prints what it measured and fails only when it could not measure.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {CLICKS_HELD, KEY_SAMPLE, Sounds} from './sounds.js';

const RATE = 48000;
let Gst = null;
try {
    Gst = (await import('gi://Gst?version=1.0')).default;
    await import('gi://GstApp?version=1.0');
    Gst.init(null);
} catch (e) {
    print(`skipped: no GStreamer for the recorder (${e.message})`);
    System.exit(77);
}
for (const element of ['pulsesrc', 'appsink']) {
    if (!Gst.ElementFactory.find(element)) {
        print(`skipped: no ${element}`);
        System.exit(77);
    }
}

const sleep = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));

function run(argv) {
    const p = Gio.Subprocess.new(argv, Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE);
    return p.communicate_utf8(null, null)[1] ?? '';
}

// the graph's quantum as pw-top shows it for sink-a (its second sample: the first is taken before any cycle)
function quantum() {
    const rows = run(['pw-top', '-b', '-n', '2']).split('\n').filter(l => / sink-a$/.test(l));
    return rows.at(-1)?.trim().split(/\s+/)[2] ?? '?';
}

// sink-a's state as PipeWire has it: running, idle or suspended
function sinkState() {
    for (const o of JSON.parse(run(['pw-dump']) || '[]')) {
        if (o.info?.props?.['node.name'] === 'sink-a')
            return o.info.state;
    }
    return '?';
}

// the default sink's monitor, each buffer stamped with the monotonic clock at its capture
class Recorder {
    constructor() {
        this._pipeline = Gst.parse_launch('pulsesrc device=sink-a.monitor slave-method=re-timestamp ' +
            'latency-time=42666 buffer-time=170666 ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! ' +
            'appsink name=out sync=false emit-signals=false max-buffers=0');
        this._pipeline.use_clock(Gst.SystemClock.obtain());
        this._out = this._pipeline.get_by_name('out');
        this._chunks = [];
        this._pipeline.set_state(Gst.State.PLAYING);
        this._id = GLib.timeout_add(GLib.PRIORITY_HIGH, 2, () => {
            this._pull();
            return GLib.SOURCE_CONTINUE;
        });
    }

    _pull() {
        for (let sample = this._out.try_pull_sample(0); sample; sample = this._out.try_pull_sample(0)) {
            const buffer = sample.get_buffer();
            const [, map] = buffer.map(Gst.MapFlags.READ);
            const bytes = map.data;
            const data = new Int16Array(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength));
            buffer.unmap(map);
            this._chunks.push({t: Number(this._pipeline.get_base_time()) + Number(buffer.pts), data});
        }
        // a few seconds are enough
        while (this._chunks.length > 2000)
            this._chunks.shift();
    }

    // the monotonic ns of the first sample at or after @t0 (ns) above 1 % of full scale, or null
    heardAfter(t0) {
        this._pull();
        for (const c of this._chunks) {
            for (let i = 0; i < c.data.length; i++) {
                const t = c.t + i * 1e9 / RATE;
                if (t >= t0 && Math.abs(c.data[i]) > 328)
                    return t;
            }
        }
        return null;
    }

    stop() {
        GLib.source_remove(this._id);
        this._pipeline.set_state(Gst.State.NULL);
    }
}

const logs = [];
// a tablet's defaults (no motor: the clicks on); the sink stands in for the shell's mixer, which only says it is loud
const mixer = {get_default_sink: () => ({name: 'sink-a', volume: 65536, is_muted: false}),
    get_event_sink_input: () => null};
const sounds = new Sounds({settings: null, feedbackd: null, motor: false, calls: {busy: false}, mixer,
    log: line => logs.push(line)});
await sleep(1500);

// before 2026-12-22: libcanberra's play_full() of the click's sample, cached in the server at the start
let GSound = null;
let context = null;
try {
    GSound = (await import('gi://GSound')).default;
    context = new GSound.Context();
    context.init(null);
    context.cache({'event.id': 'vibeos-key-tap', 'media.filename': KEY_SAMPLE, 'canberra.cache-control': 'permanent'});
} catch (e) {
    print(`no GSound: libcanberra's clicks not measured (${e.message})`);
    context = null;
}
const oldTap = done => {
    const t0 = GLib.get_monotonic_time();
    context.play_full({'event.id': 'vibeos-key-tap', 'media.filename': KEY_SAMPLE, 'media.role': 'event',
        'canberra.cache-control': 'permanent'}, null, () => done?.());
    return GLib.get_monotonic_time() - t0;
};
const newTap = () => {
    const n = logs.length;
    sounds.keyTap();
    const own = logs.slice(n).find(l => / started /.test(l))?.match(/\((\d+) us\)$/);
    return own ? Number(own[1]) : null;
};

const summary = ms => {
    const s = [...ms].sort((a, b) => a - b);
    if (!s.length)
        return 'nothing measured';
    return `median ${s[s.length >> 1].toFixed(1)} ms, ${s[0].toFixed(1)} to ${s.at(-1).toFixed(1)} (${s.length})`;
};
let measured = 0;

async function heard(label, recorder, tap) {
    const ms = [];
    const own = [];
    for (let i = 0; i < 16; i++) {
        await sleep(400); // eslint-disable-line no-await-in-loop
        const t0 = GLib.get_monotonic_time() * 1000;
        const cost = tap();
        if (cost !== null)
            own.push(cost / 1000);
        await sleep(300); // eslint-disable-line no-await-in-loop
        const t = recorder.heardAfter(t0);
        if (t !== null)
            ms.push((t - t0) / 1e6);
    }
    measured += ms.length;
    print(`heard  ${label}: tap to the first sample ${summary(ms)}; the tap itself (the main loop) ${summary(own)}; ` +
        `quantum ${quantum()}`);
}

async function paused(label) {
    const ms = [];
    const states = [];
    for (let i = 0; i < 4; i++) {
        await sleep(6000); // eslint-disable-line no-await-in-loop
        states.push(sinkState());
        const n = logs.length;
        sounds.keyTap();
        await sleep(600); // eslint-disable-line no-await-in-loop
        const done = logs.slice(n).find(l => l.includes(' done '))?.match(/\((\d+) us\)/);
        if (done)
            ms.push(Number(done[1]) / 1000);
    }
    measured += ms.length;
    print(`paused ${label}: the output ${[...new Set(states)].join('/')} before the tap; tap to played ` +
        `${summary(ms)}; quantum ${quantum()}`);
}

sounds.keyboardShown(true);
await sleep(1500);
const recorder = new Recorder();
await sleep(1000);
print(`held ready: ${sounds.held.clicks} of ${CLICKS_HELD} clicks`);
await heard('now (held ready, the keyboard\'s stream held)', recorder, newTap);
if (context)
    await heard('before (libcanberra, from the cache, the stream held)', recorder, () => oldTap());
recorder.stop();
await paused('now (held ready, the keyboard\'s stream held)');
sounds.keyboardShown(false);
await sleep(500);
print(`the keyboard's stream held after the keyboard hid: ${sounds._stream.held}; clicks held: ${sounds.held.clicks}`);
sounds.destroy();
if (!measured) {
    print('FAIL nothing was measured');
    System.exit(1);
}
System.exit(0);
