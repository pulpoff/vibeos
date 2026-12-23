// sounds-pipewire.js (run by sounds-pipewire.sh): sounds.js's sounds held ready (readysound.js: GStreamer, pulsesink)
// against a private PipeWire with two null sinks, "sink-a" (the default) and "sink-b", each recorded at its monitor,
// and the shell's own Gvc mixer (when it is installed) for the streams.
//
//   held       with the keyboard up and the screen on, three clicks and two volume sounds held ready for the default
//              sink, and the output still free to suspend (a held sound is corked).
//   click      the key's click is heard on the default sink only, from one held ready, and the next made.
//   volume     the volume sound is heard on the sink whose volume changes: the default one and, from its second step,
//              another one, and on the new default one after the default moves.
//   no wait    no tap, no step and no letting go of a sound that played costs the main loop 25 ms (their own times in
//              the sounds' log), against libcanberra's play_full(), timed for comparison (INFO).
//   throttle   twenty steps of a drag in 400 ms play a few times, not twenty.
//   silent     a muted sink and a sink at zero play nothing (counted at the player, since a muted sink is silent anyway).
//   untouched  no volume, mute or default sink changed through all of it.
//
// VIBEOS_TEST_EMULATED=1 (a package build under qemu-user, where a play is sent up to a second after the tap and ends
// after the recording window, so a recording can miss it): the checks of what the sinks recorded and of the timings
// are skipped, each one logged with what it saw, and the test ends with 77 (skipped) when everything else passed. The
// others run as everywhere.
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import System from 'system';

import {loadGst} from './readysound.js';
import {CLICKS_HELD, KEY_SAMPLE, Sounds, VOLUME_HELD} from './sounds.js';

let failures = 0;
function check(name, ok, detail = '') {
    print(ok ? 'PASS' : 'FAIL', name, detail);
    if (!ok)
        failures++;
}

const emulated = GLib.getenv('VIBEOS_TEST_EMULATED') === '1';
let skipped = 0;
// a check of what a sink recorded or of how long playing took: skipped under emulation, logged with what it saw
function checkHeard(name, ok, detail = '') {
    if (!emulated) {
        check(name, ok, detail);
        return;
    }
    print('SKIP', name, `(VIBEOS_TEST_EMULATED=1: ${ok ? 'passed' : 'failed'} as it ran)`, detail);
    skipped++;
}
if (emulated)
    print('INFO VIBEOS_TEST_EMULATED=1: what the sinks record and the throttle\'s timing are not checked here (under ' +
        'qemu-user a play can end after the recording window); the other checks run');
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
    const [, out] = p.communicate_utf8(null, null);
    return out;
}

// ---- what the sinks hold: pw-dump's volume, mute and the default sink ------------------------------------------------

function snapshot() {
    const objects = JSON.parse(run(['pw-dump']));
    const out = {};
    for (const o of objects) {
        const props = o.info?.props;
        if (props?.['node.name']?.startsWith('sink-')) {
            const p = (o.info.params?.Props ?? []).find(x => 'channelVolumes' in x || 'mute' in x) ?? {};
            out[props['node.name']] = JSON.stringify({volume: p.volume, mute: p.mute, channelVolumes: p.channelVolumes});
        }
        if (o.type === 'PipeWire:Interface:Metadata' && o.props?.['metadata.name'] === 'default')
            out.default = JSON.stringify((o.metadata ?? []).filter(m => m.key === 'default.audio.sink' ||
                m.key === 'default.configured.audio.sink'));
    }
    return JSON.stringify(out);
}

// ---- recording a monitor ---------------------------------------------------------------------------------------------

class Recorder {
    constructor(sink, path) {
        this.path = path;
        this.process = Gio.Subprocess.new(['pw-record', '-P', 'stream.capture.sink=true', '--target', sink,
            '--rate', '48000', '--channels', '2', '--format', 's16', path], Gio.SubprocessFlags.STDERR_SILENCE);
    }

    // the peak of what was recorded, as a share of full scale, and the bursts of sound in it (runs above a hundredth of
    // full scale, apart by at least 50 ms of quiet)
    async stop() {
        this.process.send_signal(2);
        await new Promise(resolve => this.process.wait_async(null, () => resolve()));
        const [, bytes] = GLib.file_get_contents(this.path);
        let at = 0;
        for (let i = 12; i + 8 <= bytes.length;) {
            const id = String.fromCharCode(...bytes.slice(i, i + 4));
            const size = new DataView(bytes.buffer, bytes.byteOffset + i + 4, 4).getUint32(0, true);
            if (id === 'data') {
                at = i + 8;
                break;
            }
            i += 8 + size + (size & 1);
        }
        const samples = new Int16Array(bytes.buffer.slice(bytes.byteOffset + at,
            bytes.byteOffset + at + ((bytes.length - at) & ~1)));
        let peak = 0;
        let bursts = 0;
        let quiet = 1e9;
        const gap = 48000 * 2 * 0.05;
        for (let i = 0; i < samples.length; i++) {
            const v = Math.abs(samples[i]) / 32768;
            peak = Math.max(peak, v);
            if (v > 0.01) {
                if (quiet >= gap)
                    bursts++;
                quiet = 0;
            } else {
                quiet++;
            }
        }
        return {peak, bursts};
    }
}

async function record(action) {
    const a = new Recorder('sink-a', `${GLib.get_user_cache_dir()}/a-${GLib.get_monotonic_time()}.wav`);
    const b = new Recorder('sink-b', `${GLib.get_user_cache_dir()}/b-${GLib.get_monotonic_time()}.wav`);
    await sleep(700);
    await action();
    await sleep(900);
    return {a: await a.stop(), b: await b.stop()};
}

// ---- the shell's mixer ---------------------------------------------------------------------------------------------------

let control = null;
try {
    const Gvc = (await import('gi://Gvc')).default;
    control = new Gvc.MixerControl({name: 'sounds-pipewire'});
    control.open();
    await waitFor(() => control.get_state() === Gvc.MixerControlState.READY);
    await waitFor(() => control.get_sinks().length >= 2 && control.get_default_sink());
} catch (e) {
    print(`FAIL the shell's Gvc mixer: ${e.message}`);
    failures++;
}
const sinkOf = name => control.get_sinks().find(s => s.name === name);
const sinkA = control ? sinkOf('sink-a') : null;
const sinkB = control ? sinkOf('sink-b') : null;
check('mixer: the default sink is sink-a and the sinks are named as PipeWire names them',
    control?.get_default_sink()?.name === 'sink-a' && sinkA && sinkB, `${control?.get_default_sink()?.name}`);

if (!await loadGst()) {
    print('skipped: no GStreamer with pulsesink and the Ogg and Vorbis decoders');
    System.exit(77);
}

const logs = [];
const sounds = new Sounds({settings: null, feedbackd: null, motor: false, calls: {busy: false}, mixer: control,
    log: line => logs.push(line)});
const count = () => logs.filter(l => / started /.test(l)).length;
// the sounds' own times: what a tap or a step cost (its "(N us)"), and each letting go of a sound ("let go in N us")
const costs = from => logs.slice(from).map(l => {
    const own = l.match(/^(?:tap|volume) t=\d+ (?:started|left out).*\((\d+) us\)$/);
    const letGo = l.match(/let go (?:unplayed )?in (\d+) us/);
    return own ? Number(own[1]) : letGo ? Number(letGo[1]) : null;
}).filter(x => x !== null);
const nodeState = name => {
    const node = JSON.parse(run(['pw-dump'])).find(o => o.info?.props?.['node.name'] === name);
    return node?.info?.state ?? '?';
};

sounds.screenOn(true);
sounds.keyboardShown(true);
const allHeld = () => sounds.held.clicks === CLICKS_HELD && sounds.held.volume === VOLUME_HELD;
check('held: with the keyboard up and the screen on, three clicks and two volume sounds ready',
    await waitFor(allHeld, 10000), JSON.stringify(sounds.held));
// the keyboard's stream of silence keeps the output running; without the keyboard, the held volume sounds do not
sounds.keyboardShown(false);
await sleep(6500);
checkHeard('held: the output still suspends while the volume sounds are held (they are corked)',
    nodeState('sink-a') === 'suspended' || nodeState('sink-a') === 'idle', nodeState('sink-a'));
sounds.keyboardShown(true);
await waitFor(allHeld, 10000);

const before = snapshot();
const libcanberra = [];

// ---- the click ----------------------------------------------------------------------------------------------------------

{
    const mark = logs.length;
    const heard = await record(async () => {
        sounds.keyTap();
    });
    checkHeard('click: heard on the default sink', heard.a.peak > 0.005 && heard.a.bursts >= 1,
        `a: peak ${heard.a.peak.toFixed(3)} bursts ${heard.a.bursts}`);
    checkHeard('click: and not on the other sink', heard.b.peak < 0.001, `b: peak ${heard.b.peak.toFixed(4)}`);
    const sent = logs.slice(mark).find(l => l.startsWith('tap') && l.includes(' started '));
    check('click: one held ready was started', !!sent, logs.slice(mark).join(' | '));
    check('click: and the next one made', await waitFor(() => sounds.held.clicks === CLICKS_HELD, 5000));
    for (let i = 0; i < 5; i++) {
        const n = logs.length;
        sounds.keyTap();
        await sleep(300); // eslint-disable-line no-await-in-loop
        print(`INFO ${logs.slice(n).join(' | ')}`);
    }
}

// ---- the volume sound ----------------------------------------------------------------------------------------------------

{
    await sleep(300);
    const onA = await record(async () => {
        sounds.volumeChanged(sinkA);
    });
    checkHeard('volume: heard on the sink whose volume changes, the default one',
        onA.a.peak > 0.005 && onA.b.peak < 0.001, `a ${onA.a.peak.toFixed(3)} b ${onA.b.peak.toFixed(4)}`);
    await sleep(300);
    // another sink: its first step makes its own, which its next step plays
    sounds.volumeChanged(sinkB);
    await waitFor(() => sounds.held.volume === VOLUME_HELD, 5000);
    await sleep(300);
    const onB = await record(async () => {
        sounds.volumeChanged(sinkB);
    });
    checkHeard('volume: and on another sink when that one\'s volume changes, not on the default',
        onB.b.peak > 0.005 && onB.a.peak < 0.001, `a ${onB.a.peak.toFixed(4)} b ${onB.b.peak.toFixed(3)}`);
}

// ---- no wait ------------------------------------------------------------------------------------------------------------

{
    await sleep(500);
    const mark = logs.length;
    // taps as quick as typing, steps of a key, and what was played let go as each ends
    for (let i = 0; i < 8; i++) {
        sounds.keyTap();
        await sleep(120); // eslint-disable-line no-await-in-loop
    }
    for (let i = 0; i < 4; i++) {
        sounds.volumeChanged(sinkB);
        await sleep(250); // eslint-disable-line no-await-in-loop
    }
    await sleep(800);
    const times = costs(mark);
    const worst = Math.max(...times);
    checkHeard('no wait: no tap, step or letting go cost the main loop 25 ms', times.length >= 12 && worst < 25000,
        `${times.length} timed, the longest ${(worst / 1000).toFixed(1)} ms: ${times.map(t => (t / 1000).toFixed(1))
            .join(' ')}`);
    try {
        const GSound = (await import('gi://GSound')).default;
        const context = new GSound.Context();
        context.init(null);
        for (let i = 0; i < 3; i++) {
            const t0 = GLib.get_monotonic_time();
            context.play_full({'media.filename': KEY_SAMPLE, 'media.role': 'event', 'canberra.cache-control': 'never'},
                null, () => {});
            libcanberra.push((GLib.get_monotonic_time() - t0) / 1000);
            await sleep(300); // eslint-disable-line no-await-in-loop
        }
        print(`INFO libcanberra (GSound), as the sounds were played before: play_full() returned in ` +
            `${libcanberra.map(x => x.toFixed(1)).join(', ')} ms, the main loop standing still that long`);
    } catch (e) {
        print(`INFO no GSound to compare with (${e.message})`);
    }
}

// ---- the throttle ---------------------------------------------------------------------------------------------------------

{
    await sleep(500);
    await waitFor(() => sounds.held.volume === VOLUME_HELD, 5000);
    const mark = count();
    const marked = logs.length;
    const start = GLib.get_monotonic_time();
    await record(async () => {
        for (let i = 0; i < 20; i++) {
            sounds.volumeChanged(sinkB);
            await sleep(20); // eslint-disable-line no-await-in-loop
        }
    });
    const played = count() - mark;
    const throttled = logs.slice(marked).filter(l => l.includes('throttled')).length;
    // the steps took 20 ms each: one sound per 100 ms of them at most, the first at once
    const elapsedMs = (GLib.get_monotonic_time() - start) / 1000 - 1600;
    checkHeard('throttle: twenty steps of a drag play at most once per 100 ms, and not once per step',
        played >= 2 && played < 20 && played <= Math.floor(elapsedMs / 100) + 1,
        `played ${played}, throttled ${throttled}, in about ${Math.round(elapsedMs)} ms`);
}

// ---- untouched ---------------------------------------------------------------------------------------------------------

check('untouched: no volume, mute or default sink was changed by playing', before === snapshot(), `${before}`);

// ---- silent -------------------------------------------------------------------------------------------------------------

{
    const mark = count();
    const oldVolume = sinkA.volume;
    sinkA.change_is_muted(true);
    await waitFor(() => sinkA.is_muted);
    sounds.volumeChanged(sinkA);
    sounds.keyTap();
    check('silent: a muted sink plays nothing', count() === mark && logs.some(l => l.includes('silent (muted)')),
        logs.slice(-2).join(' | '));
    sinkA.change_is_muted(false);
    await waitFor(() => !sinkA.is_muted);
    sinkA.volume = 0;
    sinkA.push_volume();
    await waitFor(() => sinkA.volume === 0);
    await sleep(300);
    sounds.volumeChanged(sinkA);
    sounds.keyTap();
    check('silent: a sink at zero plays nothing', count() === mark && logs.some(l => l.includes('silent (volume 0)')),
        logs.slice(-2).join(' | '));
    sinkA.volume = oldVolume;
    sinkA.push_volume();
    await sleep(500);
}

// ---- another default -----------------------------------------------------------------------------------------------------

{
    run(['pw-metadata', '-n', 'default', '0', 'default.configured.audio.sink', '{ "name": "sink-b" }']);
    const moved = await waitFor(() => control.get_default_sink()?.name === 'sink-b');
    check('default: the mixer follows the default sink to sink-b', moved);
    await sleep(800);
    await waitFor(allHeld, 5000);
    const heard = await record(async () => {
        sounds.volumeChanged(sinkB);
    });
    checkHeard('default: now it is sink-b whose volume change is heard, and sink-a\'s is not', heard.b.peak > 0.005 &&
        heard.a.peak < 0.001, `a ${heard.a.peak.toFixed(4)} b ${heard.b.peak.toFixed(3)}`);
    // the clicks held before the move were linked to sink-a: let them go and hold new ones, as the keyboard hiding and
    // showing again does
    const keys = await record(async () => {
        sounds.keyTap();
    });
    print(`INFO a click held before the default moved: a ${keys.a.peak.toFixed(4)} b ${keys.b.peak.toFixed(3)} ` +
        '(WirePlumber moves a stream with no target to the new default)');
    checkHeard('default: and the click follows it', keys.b.peak > 0.005 && keys.a.peak < 0.001,
        `a ${keys.a.peak.toFixed(4)} b ${keys.b.peak.toFixed(3)}`);
}

sounds.destroy();
if (failures) {
    print(`${failures} FAILED`);
    System.exit(1);
}
if (skipped) {
    print(`all the others passed; ${skipped} skipped (VIBEOS_TEST_EMULATED=1)`);
    System.exit(77);
}
print('all passed');
System.exit(0);
