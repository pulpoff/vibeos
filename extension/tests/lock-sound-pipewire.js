// lock-sound-pipewire.js (run by sounds-pipewire.sh SOURCE_DIR lock-sound-pipewire.js; meson test lock-sound-pipewire):
// a tablet's lock sound as locksound.js plays it (readysound.js: GStreamer, pulsesink, held ready), vibeos-sounds'
// Lock.ogg, through the test's own PipeWire with WirePlumber's defaults (an idle output suspended after 5 s).
//
//   suspends   a sound held ready (made, linked and paused on its first sample: its stream there, an event sound
//              with the lock sound's event id) keeps no output running: the default sink is "suspended" within WirePlumber's timeout
//              and a little, as with nothing held (checked first).
//   no wait    with the connection held (PulseConnection), making a ready sound costs the main loop under 25 ms and
//              playing it under 5 ms (the Tab S5e: under 2 ms); libcanberra's play of the same file, a stream made at
//              the moment, is shown for comparison (it does not return before its stream is ready: 382 ms there).
//   heard      from play() to the first sample at the default sink's monitor (above 1 % of full scale, stamped with the
//              monotonic clock as it is captured, as key-click-latency.js does): held ready, under 150 ms; one made at
//              the moment of its play is shown for comparison. The recording keeps the sink running.
//   loud       6 dB down: about half the peak of the same sound held ready and played at full (LOCK_SOUND_VOLUME on
//              its stream, as Android's config_lockSoundVolumeDb).
//   once       a ready sound plays once: a second play() is refused; stop() on a held one lets go of its stream.
//
// VIBEOS_TEST_EMULATED=1 (a package build under qemu-user): the timings are not checked, only logged, and the test
// ends with 77 (skipped) when everything else passed, as sounds-pipewire.js.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {KEY_SAMPLE} from './sounds.js';
import {LOCK, LOCK_SOUND_VOLUME, lockSoundProps} from './locksound.js';
import {PulseConnection, ReadySound, loadGst} from './readysound.js';

const RATE = 48000;
const Gst = await loadGst();
if (!Gst) {
    print('skipped: no GStreamer with pulsesink and the decoders');
    System.exit(77);
}
try {
    await import('gi://GstApp?version=1.0');
} catch (e) {
    print(`skipped: no GstApp for the recorder (${e.message})`);
    System.exit(77);
}
for (const element of ['pulsesrc', 'appsink']) {
    if (!Gst.ElementFactory.find(element)) {
        print(`skipped: no ${element}`);
        System.exit(77);
    }
}

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}
const emulated = GLib.getenv('VIBEOS_TEST_EMULATED') === '1';
let skipped = 0;
function checkTimed(name, ok, detail = '') {
    if (!emulated) {
        check(name, ok, detail);
        return;
    }
    print('SKIP', name, `(VIBEOS_TEST_EMULATED=1: ${ok ? 'passed' : 'failed'} as it ran)`, detail);
    skipped++;
}

const sleep = ms => new Promise(resolve => GLib.timeout_add(GLib.PRIORITY_DEFAULT, ms, () => {
    resolve();
    return GLib.SOURCE_REMOVE;
}));
async function waitFor(cond, ms = 5000) {
    const end = GLib.get_monotonic_time() + ms * 1000;
    while (!cond() && GLib.get_monotonic_time() < end)
        await sleep(20); // eslint-disable-line no-await-in-loop
    return cond();
}
function run(argv) {
    const p = Gio.Subprocess.new(argv, Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_MERGE);
    return p.communicate_utf8(null, null)[1] ?? '';
}
// sink-a's state as PipeWire has it: running, idle or suspended
function sinkState() {
    for (const o of JSON.parse(run(['pw-dump']) || '[]')) {
        if (o.info?.props?.['node.name'] === 'sink-a')
            return o.info.state;
    }
    return '?';
}
// the sinks' volumes and mutes, and the default sink
function snapshot() {
    const out = {};
    for (const o of JSON.parse(run(['pw-dump']) || '[]')) {
        const props = o.info?.props;
        if (props?.['node.name']?.startsWith('sink-')) {
            const p = (o.info.params?.Props ?? []).find(x => 'channelVolumes' in x || 'mute' in x) ?? {};
            out[props['node.name']] = JSON.stringify({volume: p.volume, mute: p.mute, channelVolumes: p.channelVolumes});
        }
    }
    return JSON.stringify(out);
}
const ms = us => (us / 1000).toFixed(1);

// the default sink's monitor, each buffer stamped with the monotonic clock at its capture (key-click-latency.js's)
class Recorder {
    constructor() {
        this._pipeline = Gst.parse_launch('pulsesrc device=sink-a.monitor slave-method=re-timestamp ' +
            'latency-time=10666 buffer-time=85333 ! audio/x-raw,format=S16LE,rate=48000,channels=1 ! ' +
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
        while (this._chunks.length > 4000)
            this._chunks.shift();
    }

    // the monotonic ns of the first sample at or after @t0 (ns) above 1 % of full scale, or null; and the peak after
    // @t0, as a share of full scale
    heardAfter(t0) {
        this._pull();
        let first = null;
        let peak = 0;
        for (const c of this._chunks) {
            for (let i = 0; i < c.data.length; i++) {
                const t = c.t + i * 1e9 / RATE;
                if (t < t0)
                    continue;
                const v = Math.abs(c.data[i]);
                if (first === null && v > 328)
                    first = t;
                peak = Math.max(peak, v / 32768);
            }
        }
        return {first, peak};
    }

    stop() {
        GLib.source_remove(this._id);
        this._pipeline.set_state(Gst.State.NULL);
    }
}

const file = `${GLib.path_get_dirname(KEY_SAMPLE)}/../ui/Lock.ogg`;
check('the lock sound is there to play', GLib.file_test(file, GLib.FileTest.EXISTS), file);
const logs = [];
const make = (volume = LOCK_SOUND_VOLUME) => new ReadySound(Gst, file, {props: lockSoundProps(LOCK), volume,
    log: line => logs.push(line)});
const before = snapshot();

// ---- suspends ---------------------------------------------------------------------------------------------------------

const connection = new PulseConnection(Gst);
check('suspends: the connection to the server is held (an idle pulsesink in READY)', connection.ok);
{
    const alone = await waitFor(() => sinkState() === 'suspended', 9000);
    if (!alone) {
        print(`SKIP suspends: sink-a does not suspend here with nothing held (${sinkState()}): nothing to compare with`);
        skipped++;
    } else {
        const held = make();
        const ready = await waitFor(() => held.ready, 5000);
        check('suspends: a sound made is held ready (pre-rolled) in time', ready, logs.slice(-2).join(' | '));
        // (pipewire-pulse gives PipeWire's name to the pulse role "event": Notification, as for libcanberra's)
        const node = JSON.parse(run(['pw-dump']) || '[]').map(o => o.info?.props ?? {})
            .find(p => p['event.id'] === 'vibeos-lock');
        check('suspends: its stream is there, an event sound, its event id the lock sound\'s',
            node?.['media.class'] === 'Stream/Output/Audio' && /^(event|notification)$/i.test(node?.['media.role'] ?? ''),
            JSON.stringify(node ? {class: node['media.class'], role: node['media.role'], id: node['event.id']} : null));
        // whatever its making woke goes back to sleep: WirePlumber's 5 s and a little
        const suspended = await waitFor(() => sinkState() === 'suspended', 9000);
        check('suspends: with a sound held ready, the default sink still suspends', suspended && held.ready,
            `${sinkState()}, ${held.ready ? 'held ready' : 'not ready'}`);
        held.stop();
        check('suspends: stop() on a held sound lets go of it, and it cannot play then', held.over && !held.play());
    }
}

// ---- no wait, heard, loud -----------------------------------------------------------------------------------------------

const recorder = new Recorder();
await sleep(800);
{
    // held ready, played: the main loop's cost of making it and of playing it, and the time to the first sample
    const timings = [];
    for (let i = 0; i < 3; i++) {
        let t = GLib.get_monotonic_time();
        const sound = make();
        const madeUs = GLib.get_monotonic_time() - t;
        await waitFor(() => sound.ready, 5000); // eslint-disable-line no-await-in-loop
        await sleep(300); // eslint-disable-line no-await-in-loop
        let done = null;
        t = GLib.get_monotonic_time();
        const sent = sound.play(error => {
            done = error ?? 'played';
        });
        const playUs = GLib.get_monotonic_time() - t;
        await waitFor(() => done !== null, 3000); // eslint-disable-line no-await-in-loop
        await sleep(200); // eslint-disable-line no-await-in-loop
        const {first, peak} = recorder.heardAfter(t * 1000);
        timings.push({madeUs, playUs, sent, done, heardMs: first === null ? null : (first - t * 1000) / 1e6, peak,
            again: sound.play()});
    }
    print(`INFO held ready: ${timings.map(x => `made in ${ms(x.madeUs)} ms, play() in ${ms(x.playUs)} ms, heard ` +
        `${x.heardMs?.toFixed(1)} ms after, peak ${x.peak.toFixed(3)}, ${x.done}`).join('; ')}`);
    check('heard: held ready, each play was sent and played to its end', timings.every(x => x.sent && x.done === 'played'),
        JSON.stringify(timings.map(x => x.done)));
    check('once: a sound that has played cannot play again', timings.every(x => x.again === false));
    checkTimed('no wait: making a ready sound costs the main loop under 25 ms, with the connection held',
        timings.every(x => x.madeUs < 25000), timings.map(x => ms(x.madeUs)).join(' '));
    checkTimed('no wait: play() returns in under 5 ms', timings.every(x => x.playUs < 5000),
        timings.map(x => ms(x.playUs)).join(' '));
    checkTimed('heard: held ready, the first sample under 150 ms after play()',
        timings.every(x => x.heardMs !== null && x.heardMs < 150), timings.map(x => x.heardMs?.toFixed(1)).join(' '));

    // the same at full, held ready: twice the peak (10^(6/20))
    const full = make(1);
    await waitFor(() => full.ready, 5000);
    await sleep(300);
    let fullDone = null;
    const tf = GLib.get_monotonic_time();
    full.play(error => {
        fullDone = error ?? 'played';
    });
    await waitFor(() => fullDone !== null, 3000);
    await sleep(200);
    const loud = recorder.heardAfter(tf * 1000).peak;
    const quiet = timings[0].peak;
    check('loud: 6 dB down, about half the peak of the same at full', loud > 0.02 && quiet / loud > 0.42 &&
        quiet / loud < 0.6, `-6 dB ${quiet.toFixed(4)}, 0 dB ${loud.toFixed(4)}, ratio ${(quiet / loud).toFixed(3)}`);

    // for comparison: one made at the moment of its play, and libcanberra's play of the file (a stream of its own)
    let nowDone = null;
    const tn = GLib.get_monotonic_time();
    const now = make();
    now.play(error => {
        nowDone = error ?? 'played';
    });
    const nowUs = GLib.get_monotonic_time() - tn;
    await waitFor(() => nowDone !== null, 5000);
    await sleep(200);
    const nowHeard = recorder.heardAfter(tn * 1000).first;
    print(`INFO made at the moment of its play: made and play() in ${ms(nowUs)} ms, heard ` +
        `${nowHeard === null ? '-' : ((nowHeard - tn * 1000) / 1e6).toFixed(1)} ms after, ${nowDone}`);
    // libcanberra (GSound), which the shell's sounds played through before 2026-12-22, for comparison
    let context = null;
    try {
        const GSound = (await import('gi://GSound')).default;
        context = new GSound.Context();
        context.init(null);
    } catch (e) {
        print(`INFO no GSound to compare with (${e.message})`);
        context = null;
    }
    const player = {
        play: (attrs, done) => context.play_full(attrs, null, (c, res) => {
            try {
                c.play_full_finish(res);
                done?.(null);
            } catch (e) {
                done?.(e);
            }
        }),
        destroy: () => {},
    };
    if (context) {
        player.play({'event.id': 'vibeos-test', 'media.role': 'event', 'media.name': 'canberra',
            'canberra.cache-control': 'never'}, null);
        await sleep(200);
        let cDone = null;
        const tc = GLib.get_monotonic_time();
        player.play({'event.id': 'vibeos-lock-canberra', 'media.filename': file, 'media.role': 'event',
            'media.name': 'Screen lock (libcanberra)', 'canberra.cache-control': 'never', 'canberra.volume': '-6'},
        error => {
            cDone = error ? error.message : 'played';
        });
        const cUs = GLib.get_monotonic_time() - tc;
        await waitFor(() => cDone !== null, 5000);
        await sleep(200);
        const cHeard = recorder.heardAfter(tc * 1000).first;
        print(`INFO libcanberra, a stream made at the moment: play_full() returned in ${ms(cUs)} ms (the main loop ` +
            `waits that long), heard ${cHeard === null ? '-' : ((cHeard - tc * 1000) / 1e6).toFixed(1)} ms after, ` +
            `${cDone}`);
        player.destroy();
    }
}
recorder.stop();
connection.destroy();
check('untouched: no sink\'s volume or mute was changed', before === snapshot(), before);
print(`INFO the sounds' log: ${logs.join(' | ')}`);

if (failures) {
    print(`${failures} FAILED`);
    System.exit(1);
}
if (skipped) {
    print(`all the others passed; ${skipped} skipped`);
    System.exit(77);
}
print('all passed');
System.exit(0);
