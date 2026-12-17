#!/bin/sh
# Agent's state cues (dictate-cues.c), made with SoX: short sine notes with a soft attack and decay, quieter than the
# phone's own sounds. Run it here to make them again; the .wav files are what is installed. Each has its own interval
# and rhythm, so that without the screen one is not taken for another.
set -e
# the dither's random numbers seeded the same each time, so that a run makes the same bytes; the first four were made
# before this, and a run moves their samples by the dither's 1 to 3 in 32767, which nobody hears
export SOX_OPTS=-R
note () {   # FILE FREQ SECONDS [DECAY]: one note
  sox -n -r 24000 -c 1 -b 16 "$1" synth "$3" sine "$2" fade q 0.008 "$3" "${4:-0.05}" vol 0.35
}
gap () { sox -n -r 24000 -c 1 -b 16 "$1" trim 0 "$2"; }
t=$(mktemp -d)
# listening: two notes going up, a fifth
note $t/a.wav 660 0.07; note $t/b.wav 990 0.09
sox $t/a.wav $t/b.wav agent-listening.wav
# working: one soft low tick
note $t/c.wav 520 0.05
sox $t/c.wav agent-working.wav vol 0.7
# done: a third up, then the octave
note $t/d.wav 784 0.07; gap $t/g.wav 0.02; note $t/e.wav 1175 0.11
sox $t/d.wav $t/g.wav $t/e.wav agent-done.wav
# failed: two low notes going down
note $t/f.wav 440 0.10; note $t/h.wav 330 0.16
sox $t/f.wav $t/g.wav $t/h.wav agent-failed.wav
# your turn (a yes or no is asked): two notes going up a sixth, short then long like its buzz, a question's rise; the
# wider leap and the longer wait between them keep it apart from listening's and done's fifths
note $t/i.wav 523 0.06; gap $t/j.wav 0.06; note $t/k.wav 880 0.18
sox $t/i.wav $t/j.wav $t/k.wav agent-your-turn.wav
# message (a text, a missed call): a chime, high and a third down, each note left to ring; failed's fall is lower,
# slower and a fourth
note $t/l.wav 1319 0.12 0.09; note $t/m.wav 1047 0.24 0.2
sox $t/l.wav $t/m.wav agent-message.wav
# offline: one low tone, longer than any note and fading slowly, news to hear once and not to act on
note $t/n.wav 392 0.26 0.15
sox $t/n.wav agent-offline.wav
# tick (still working, every 2 s): working's octave, so it is heard as its echo, 35 ms and 12 dB under the notes, so
# that a long wait is not a nag
note $t/o.wav 1040 0.035 0.027
sox $t/o.wav agent-tick.wav vol 0.25
rm -r "${t:?}"
