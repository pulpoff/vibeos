// A sound held ready to start the moment it is wanted: a GStreamer pipeline that decodes its file into a pulsesink
// (PipeWire's pulse server, the way libcanberra's sounds go), paused on its first sample. Pausing it makes the stream,
// has WirePlumber link it to the output and decodes the first buffer, all in GStreamer's own threads; play() then
// uncorks a stream that is already linked, and the sound starts in the audio graph's next cycle (or as soon as the
// output has started again, when it was suspended).
//
// Why not libcanberra (GSound), as the keyboard's click: libcanberra's play does not return until the server has the
// new stream ready, and a stream made at the moment of the sound starts late. On the Tab S5e (2026-12-05, a stream of
// zeros, the speakers already running) play_full took 382 ms to return, the shell's main loop standing still all that
// time, and the stream's first sample came about 0.45 s after it was asked for; pw-cat's own stream was as slow.
//
// A paused stream is corked: it plays nothing and keeps nothing running, and the output suspends after WirePlumber's
// timeout as with no stream at all (tests/sounds-pipewire.js checks both). What it holds is a client of the pulse
// server and a pipeline of a few small buffers.
//
// set_state() returns at once both ways here, as long as a PulseConnection is held: a pulsesink opening waits on the
// calling thread for its connection to the pulse server (33 to 154 ms on the Tab S5e), and pulsesink shares one
// connection between all of its sinks in a process, so one held open makes every other's open immediate. Everything
// else that waits for the server runs in the pipeline's streaming thread. The bus's messages come to the main loop (a
// signal watch).
import GLib from 'gi://GLib';

// what a ready sound needs of GStreamer: plugins-base (decodebin, audioconvert, audioresample, and the Ogg and Vorbis
// decoders decodebin finds) and plugins-good (pulsesink)
const NEEDS = ['filesrc', 'decodebin', 'audioconvert', 'audioresample', 'pulsesink'];

let loading = null;

// GStreamer, initialised, with what a ready sound needs; null without it (the caller is then silent). Once.
export function loadGst() {
    loading ??= (async () => {
        try {
            const Gst = (await import('gi://Gst?version=1.0')).default;
            if (!Gst.is_initialized())
                Gst.init(null);
            const missing = NEEDS.filter(name => !Gst.ElementFactory.find(name));
            if (missing.length) {
                console.warn(`vibeos: GStreamer has no ${missing.join(', ')}: no ready sounds`);
                return null;
            }
            return Gst;
        } catch (e) {
            console.warn(`vibeos: no GStreamer, no ready sounds: ${e.message}`);
            return null;
        }
    })();
    return loading;
}

// a GstStructure "props" of @props, string values, for pulsesink's stream-properties (the stream's proplist)
export function streamProperties(Gst, props) {
    const quote = v => `"${String(v).replace(/["\\]/g, c => `\\${c}`)}"`;
    const text = ['props', ...Object.entries(props).map(([k, v]) => `${k}=(string)${quote(v)}`)].join(', ');
    if (Gst.Structure.new_from_string)
        return Gst.Structure.new_from_string(text);
    const made = Gst.Structure.from_string(text);
    return Array.isArray(made) ? made[0] : made;
}

// The process's connection to the pulse server, held open: an idle pulsesink in READY (a connection, no stream), which
// every pulsesink after it shares (pulsesink keeps one context per client name). Making it waits for the server, once;
// ok is false when there was none (the pulse server not up yet): make another later.
export class PulseConnection {
    constructor(Gst) {
        this._Gst = Gst;
        this._sink = Gst.ElementFactory.make('pulsesink', null);
        this.ok = !!this._sink && this._sink.set_state(Gst.State.READY) !== Gst.StateChangeReturn.FAILURE;
        if (!this.ok)
            this.destroy();
    }

    destroy() {
        this._sink?.set_state(this._Gst.State.NULL);
        this._sink = null;
        this.ok = false;
    }
}

export class ReadySound {
    // @Gst loadGst()'s; @file the sound; @props the stream's properties (media.role, media.name, event.id...);
    // @volume the stream's volume, linear (1 is full: the output's and the role's volumes apply on top, as for
    // libcanberra's canberra.volume); @log a function that takes a line. It starts pausing (pre-rolling) at once.
    constructor(Gst, file, {props = {}, volume = 1, log = null} = {}) {
        this._Gst = Gst;
        this._log = log ?? (() => {});
        this._made = GLib.get_monotonic_time();
        this._done = null;
        this._state = 'preparing';      // preparing, ready, playing, over
        this._busId = 0;
        this._bus = null;
        this._pipeline = Gst.parse_launch(
            'filesrc name=src ! decodebin ! audioconvert ! audioresample ! pulsesink name=sink');
        this._pipeline.get_by_name('src').location = file;
        const sink = this._pipeline.get_by_name('sink');
        sink.volume = volume;
        sink.stream_properties = streamProperties(Gst, props);
        this._bus = this._pipeline.get_bus();
        this._bus.add_signal_watch();
        this._busId = this._bus.connect('message', (bus, message) => this._message(message));
        if (this._pipeline.set_state(Gst.State.PAUSED) === Gst.StateChangeReturn.FAILURE)
            this._end(new Error('it cannot pause (no pulse server?)'));
    }

    // pre-rolled: its stream made, linked and paused on the first sample
    get ready() {
        return this._state === 'ready';
    }

    // played, stopped or failed: of no more use
    get over() {
        return this._state === 'over';
    }

    get playing() {
        return this._state === 'playing';
    }

    // Starts it: at once when it is ready, else as soon as it is. @done(error) once, when it has played (null), was
    // stopped (an error that says so) or failed. A sound plays once; false when it cannot.
    play(done = null) {
        if (this._state === 'over' || this._state === 'playing')
            return false;
        this._done = done;
        const was = this._state;
        this._state = 'playing';
        this._played = GLib.get_monotonic_time();
        this._log(`playing (${was}) t=${this._played}`);
        if (this._pipeline.set_state(this._Gst.State.PLAYING) === this._Gst.StateChangeReturn.FAILURE) {
            this._end(new Error('it cannot play'));
            return false;
        }
        return true;
    }

    // Lets go of it: a sound held ready lets go of its stream, one that plays stops (its done() says stopped)
    stop() {
        if (this._state !== 'over')
            this._end(this._state === 'playing' ? new Error('stopped') : null, true);
    }

    _message(message) {
        const Type = this._Gst.MessageType;
        if (this._state === 'over')
            return;
        switch (message.type) {
        case Type.ASYNC_DONE:
            if (this._state === 'preparing') {
                this._state = 'ready';
                this._log(`ready in ${Math.round((GLib.get_monotonic_time() - this._made) / 1000)} ms`);
            }
            break;
        case Type.EOS:
            this._end(null);
            break;
        case Type.ERROR: {
            const [error] = message.parse_error();
            this._end(new Error(error?.message ?? 'error'));
            break;
        }
        default:
            break;
        }
    }

    _end(error, stopped = false) {
        const playing = this._state === 'playing';
        this._state = 'over';
        if (this._busId)
            this._bus.disconnect(this._busId);
        this._busId = 0;
        this._bus?.remove_signal_watch();
        this._bus = null;
        // what this waits for on the calling thread: pulsesink's cork (from PLAYING) and flush, answered by the pulse
        // server at once
        const letGo = GLib.get_monotonic_time();
        this._pipeline?.set_state(this._Gst.State.NULL);
        const at = GLib.get_monotonic_time();
        this._pipeline = null;
        if (playing) {
            this._log(`${stopped ? 'stopped' : error ? `error ${error.message}` : 'played'} ` +
                `${Math.round((letGo - this._played) / 1000)} ms after its play t=${letGo}, let go in ${at - letGo} us`);
        } else if (error) {
            this._log(`not ready: ${error.message}`);
        } else {
            this._log(`let go unplayed in ${at - letGo} us`);
        }
        const done = this._done;
        this._done = null;
        if (playing)
            done?.(error);
    }
}
