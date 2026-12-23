#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# cpd-cusd-test.sh [DEB | EXYNOS-CPD]: on the desk, exynos-cpd's USSD (s10e/exynos-cpd-cusd.diff) against a fake CP,
# with synthetic frames as libsec-ril's IpcProtocol41Ss sends and reads them:
#   - AT+CUSD=? (ModemManager's check), +CUSD? and +CUSD=0/1; AT+CSCS offers IRA and UTF-8 and keeps the one set
#   - AT+CUSD=1,"<hex>",15 (ModemManager's way, hex of the text in the +CSCS set) or the plain text sends SS 0c:08
#     EXEC, 185 bytes: state 1, DCS 0f, the length, the text in packed GSM 7-bit (*100# = AA180C3602), and is OK at
#     once; the CP's refusal or no answer in 10 s is +CUSD: 4
#   - the network's 0c:08: +CUSD: <state - 1>,"<hex in the +CSCS set>",<dcs>, its text decoded by its DCS (GSM 7-bit
#     with the extension table and the CR pad, UCS2, 8-bit, the language-prefixed ones; compressed: none); a release
#     with text answers the code; with IRA, the text in ASCII
#   - a menu: the network's question (+CUSD: 1), the answer sent as state 2, the next menu, and the end; AT+CUSD=2
#     ends the session at the CP (state 3)
#   - the codes, answers and texts never reach the log, with or without -v; a wake lock keeps the phone up for them
# EXYNOS-CPD: an exynos-cpd with or without the USSD (without, the repository's diffs are applied to a copy); DEB: a
# built vibeos-device-s10e, whose exynos-cpd must have the diff. Without either, S10E_STAGE's exynos-cpd with
# s10e/exynos-cpd-private.diff, -model.diff, -ws46.diff and -cusd.diff applied, or a skip (exit 77). Prints one
# line per check and "all passed" or the failures; exit 0 when all passed. Needs python3.
set -u
H=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0
check() {
	what=$1; shift
	if "$@"; then echo "ok   $what"; else echo "FAIL $what"; fails=$((fails + 1)); fi
}
mkdir -p "$T/root/usr/local/sbin"
CPD=$T/root/usr/local/sbin/exynos-cpd
case ${1:-} in
*.deb)
	dpkg-deb -R "$1" "$T/pkg" || exit 2
	cp "$T/pkg/usr/local/sbin/exynos-cpd" "$CPD"
	# the diffs build-device.sh applies after this one taken off first, where the package has them
	for d in airplane cfun; do
		patch -R --dry-run -s -p1 -d "$T/pkg" < "$H/s10e/exynos-cpd-$d.diff" > /dev/null 2>&1 &&
			patch -R --no-backup-if-mismatch -s -p1 -d "$T/pkg" < "$H/s10e/exynos-cpd-$d.diff"
	done
	check "the package's exynos-cpd has s10e/exynos-cpd-cusd.diff" \
		sh -c "patch -R --dry-run -s -p1 -d '$T/pkg' < '$H/s10e/exynos-cpd-cusd.diff' > /dev/null" ;;
'')
	[ -n "${S10E_STAGE:-}" ] && [ -f "$S10E_STAGE/usr/local/sbin/exynos-cpd" ] ||
		{ echo "skip: no exynos-cpd (give one, a vibeos-device-s10e .deb, or set S10E_STAGE)"; exit 77; }
	cp "$S10E_STAGE/usr/local/sbin/exynos-cpd" "$CPD"
	grep -q '^def at_log' "$CPD" || patch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-private.diff" || exit 2
	grep -q '^MODEL = phone_model()$' "$CPD" || patch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-model.diff" || exit 2
	grep -q '^WS46_MODE = ' "$CPD" || patch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-ws46.diff" || exit 2 ;;
*)
	cp "$1" "$CPD" || exit 2 ;;
esac
if ! grep -q '^CUSD_SET = ' "$CPD"; then
	check "s10e/exynos-cpd-cusd.diff applies" sh -c "patch --no-backup-if-mismatch -s -p1 -d '$T/root' < '$H/s10e/exynos-cpd-cusd.diff'"
fi

python3 -I - "$CPD" "$T" <<'PY' > "$T/py.out" 2>&1
import importlib.machinery, importlib.util, os, struct, sys, time as real_time
CPD, T = sys.argv[1], sys.argv[2]
loader = importlib.machinery.SourceFileLoader('cpd', CPD)
spec = importlib.util.spec_from_loader('cpd', loader)
cpd = importlib.util.module_from_spec(spec)
loader.exec_module(cpd)

NOTI, RESP = 3, 2


class Clock:
    off = 0.0
    def __getattr__(self, n):
        return getattr(real_time, n)
    def time(self):
        return real_time.time() + self.off


class CP:
    def __init__(self):
        self.mseq, self.sent = 0, []
    def send(self, group, index, typ, data=b''):
        self.mseq = (self.mseq + 1) & 0xff or 1
        self.sent.append((self.mseq, group, index, typ, bytes(data)))
        # what Ipc.send logs of it
        cpd.log('ipc >', '%02x:%02x' % (group, index), cpd.payload(bytes(data), (group, index)))
        return self.mseq


logged, locks = [], []
clock = Clock()
cpd.time = clock
cpd.log = lambda *a: logged.append(' '.join(str(x) for x in a))
cpd.wake_lock = lambda name, ms: locks.append((name, ms))
r, w = os.pipe()
os.set_blocking(r, False)
cp = CP()
at = cpd.Atd(w, cp, T)
at.echo = False
at.cmee = 1
GEN_RES = lambda m, code: at.ipc_rx(0x80, 0x01, 2, m, bytes([0x0c, 0x08, cpd.EXEC]) + struct.pack('<H', code))


def read():
    try:
        return os.read(r, 65536).decode()
    except BlockingIOError:
        return ''


def cmd(line):
    read()
    cp.sent.clear()
    at.feed(line.encode() + b'\r')
    return read()


def check(what, ok, why=''):
    print(('ok   %s' % what) if ok else ('FAIL %s: %s' % (what, why)), flush=True)


def lines(out):
    return [x for x in out.replace('\r', '\n').split('\n') if x]


def pack(text):
    """GSM 7-bit packing, written again here: the default alphabet's ASCII part and the CR pad"""
    septets = [ord(c) for c in text]
    if len(septets) % 8 == 7:
        septets.append(13)
    out, acc, bits = bytearray(), 0, 0
    for s in septets:
        acc |= s << bits
        bits += 7
        while bits >= 8:
            out.append(acc & 0xff); acc >>= 8; bits -= 8
    if bits:
        out.append(acc)
    return bytes(out)


def frame(state, dcs, data):
    return bytes([state, dcs, len(data)]) + data + bytes(182 - len(data))


def cusd(out, charset='utf-8'):
    """the +CUSD URCs in out, as (m, text, dcs)"""
    got = []
    for l in lines(out):
        if l.startswith('+CUSD: '):
            f = l[7:].split(',')
            text = bytes.fromhex(f[1].strip('"')).decode(charset) if len(f) > 1 else None
            got.append((int(f[0]), text) + ((int(f[2]),) if len(f) > 2 else ()))
    return got


def sent_ussd():
    """the one 0c:08 frame cpd sent: (type, state, dcs, packed)"""
    assert len(cp.sent) == 1, cp.sent
    m, g, i, t, d = cp.sent[0]
    assert (g, i) == (0x0c, 0x08) and len(d) == 185 and len(d) + 7 == 0xc0, (g, i, len(d))
    return t, d[0], d[1], d[3:3 + d[2]], d[3 + d[2]:]


hexs = lambda s: s.encode('utf-8').hex().upper()

# --- the commands ModemManager sends
out = cmd('AT+CUSD=?')
check('AT+CUSD=? answers (0-2): ModemManager has USSD', lines(out) == ['+CUSD: (0-2)', 'OK'] and not cp.sent, repr(out))
out = cmd('AT+CUSD?')
check('AT+CUSD? is 0 at first', lines(out) == ['+CUSD: 0', 'OK'], repr(out))
out = cmd('AT+CUSD=1')
out2 = cmd('AT+CUSD?')
check('AT+CUSD=1: OK, the result codes on', lines(out) == ['OK'] and lines(out2) == ['+CUSD: 1', 'OK'] and not cp.sent,
      '%r %r' % (out, out2))
out = cmd('AT+CSCS=?')
check('AT+CSCS=? offers IRA and UTF-8', lines(out) == ['+CSCS: ("IRA","UTF-8")', 'OK'], repr(out))
out = cmd('AT+CSCS?')
check('AT+CSCS? is IRA at first', lines(out) == ['+CSCS: "IRA"', 'OK'], repr(out))
for bad in ('"UCS2"', '"GSM"', '"HEX"'):
    out = cmd('AT+CSCS=%s' % bad)
    check('AT+CSCS=%s refused' % bad, lines(out) == ['+CME ERROR: 4'], repr(out))
out = cmd('AT+CSCS="UTF-8"')
out2 = cmd('AT+CSCS?')
check('AT+CSCS="UTF-8" kept', lines(out) == ['OK'] and lines(out2) == ['+CSCS: "UTF-8"', 'OK'], '%r %r' % (out, out2))

# --- a code and its answer: *100# (the well-known AA180C3602)
out = cmd('AT+CUSD=1,"%s",15' % hexs('*100#'))
t, state, dcs, packed, pad = sent_ussd()
check('*100# in hex: SS 0c:08 EXEC, state 1, DCS 0f, AA180C3602, zero-padded; OK at once',
      (t, state, dcs, packed.hex().upper(), set(pad) <= {0}, lines(out)) == (cpd.EXEC, 1, 0x0f, 'AA180C3602', True, ['OK']),
      repr((t, state, dcs, packed.hex(), out)))
m = cp.sent[0][0]
GEN_RES(m, 0x8000)
out = read()
check("the CP's 0x8000 for it: nothing more", out == '', repr(out))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('Guthaben: 5,00 EUR')))
out = read()
check('the answer (state 1, GSM 7-bit): +CUSD: 0 with the text in UTF-8 hex',
      cusd(out) == [(0, 'Guthaben: 5,00 EUR', 15)], repr(out))
check('the session over', at.ussd is None, repr(at.ussd))

# the plain text too (ModemManager's second try after an ERROR, which cpd does not give)
out = cmd('AT+CUSD=1,"*131*1234567890123456#",15')
t, state, dcs, packed, pad = sent_ussd()
check('a code as plain text is sent as it is', packed == pack('*131*1234567890123456#') and lines(out) == ['OK'],
      repr((packed.hex(), out)))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('Aufgeladen')))
read()
# digits only, which also read as hex: what they mean as text decides
out = cmd('AT+CUSD=1,"%s",15' % hexs('94#'))
t, state, dcs, packed, pad = sent_ussd()
check('94# in hex', packed == pack('94#'), packed.hex())
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('ok')))
read()

# --- a menu: *177#, a choice, the next menu, a choice, the end with a text
out = cmd('AT+CUSD=1,"%s",15' % hexs('*177#'))
GEN_RES(cp.sent[0][0], 0x8000)
menu1 = '1 Aufladen\n2 Hilfe'
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(2, 0x0f, cpd.gsm7_pack(menu1)))
out = read()
check("the network's question (state 2): +CUSD: 1 with the menu", cusd(out) == [(1, menu1, 15)], repr(out))
out = cmd('AT+CUSD=1,"%s",15' % hexs('1'))
t, state, dcs, packed, pad = sent_ussd()
check('the answer goes as state 2 (the user\'s response), OK at once',
      (state, dcs, packed, lines(out)) == (2, 0x0f, pack('1'), ['OK']), repr((state, packed.hex(), out)))
GEN_RES(cp.sent[0][0], 0x8000)
menu2 = 'Betrag:\n1 5 EUR\n2 10 EUR'
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(2, 0x0f, cpd.gsm7_pack(menu2)))
out = read()
check('the next menu: +CUSD: 1 again', cusd(out) == [(1, menu2, 15)], repr(out))
out = cmd('AT+CUSD=1,"%s",15' % hexs('2'))
t, state, dcs, packed, pad = sent_ussd()
check('the second answer: state 2 too', (state, packed) == (2, pack('2')), repr((state, packed.hex())))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(3, 0x0f, pack('Danke. Auftrag angenommen.')))
out = read()
check('released with a text after an answer: +CUSD: 0 with it', cusd(out) == [(0, 'Danke. Auftrag angenommen.', 15)],
      repr(out))
check('the session over after the release', at.ussd is None, repr(at.ussd))

# --- cancel: in a menu, AT+CUSD=2 ends it at the CP; the CP's own release that follows is +CUSD: 2
cmd('AT+CUSD=1,"%s",15' % hexs('*187#'))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(2, 0x0f, pack('1 Mailbox an\n2 Mailbox aus')))
read()
out = cmd('AT+CUSD=2')
t, state, dcs, packed, pad = sent_ussd()
check('AT+CUSD=2: SS 0c:08 EXEC state 3, the rest zero, OK',
      (t, state, dcs, packed, set(pad) <= {0}, lines(out)) == (cpd.EXEC, 3, 0, b'', True, ['OK']),
      repr((t, state, dcs, packed, out)))
GEN_RES(cp.sent[0][0], 0x8000)
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(3, 0x0f, b''))
out = read()
check("the network's release with no text: +CUSD: 2", cusd(out) == [(2, None)], repr(out))
out = cmd('AT+CUSD=1,"%s",15' % hexs('*131#'))
t, state, dcs, packed, pad = sent_ussd()
check('after a cancel, a new code is state 1 again', state == 1, repr(state))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('x')))
read()
# a cancel with nothing going on is still sent (ModemManager's Cancel after a timeout)
out = cmd('AT+CUSD=2')
check('AT+CUSD=2 with no session: sent, OK', len(cp.sent) == 1 and lines(out) == ['OK'], repr(out))
GEN_RES(cp.sent[0][0], 0x8000)

# --- failures
out = cmd('AT+CUSD=1,"%s",15' % hexs('*101#'))
GEN_RES(cp.sent[0][0], 0x8001)
out = read()
check('the CP refuses the code: +CUSD: 4 (ModemManager: not supported)', cusd(out) == [(4, None)], repr(out))
out = cmd('AT+CUSD=1,"%s",15' % hexs('*101#'))
clock.off += 9.5; at.tick(); o1 = read()
clock.off += 1.0; at.tick(); o2 = read()
check('no answer from the CP in 10 s: +CUSD: 4', o1 == '' and cusd(o2) == [(4, None)], '%r %r' % (o1, o2))
check('nothing left waiting', not at.pending and not at.give_up and at.ussd is None,
      repr((at.pending, at.give_up, at.ussd)))
for state, want in ((4, 3), (5, 4), (6, 5)):
    cmd('AT+CUSD=1,"%s",15' % hexs('*101#'))
    at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(state, 0x0f, b''))
    out = read()
    check('the CP\'s state %d: +CUSD: %d' % (state, want), cusd(out) == [(want, None)] and at.ussd is None, repr(out))
cmd('AT+CUSD=1,"%s",15' % hexs('*101#'))
at.ipc_rx(0x0c, 0x08, RESP, 0x00, frame(1, 0x0f, pack('not this')))
out = read()
check("a RESP 0c:08 is not the network's answer", out == '' and at.ussd == 'sent', repr(out))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('this')))
read()

for bad in ('AT+CUSD=3', 'AT+CUSD=1,""', 'AT+CUSD=1,"%s",15' % hexs('1' * 200), 'AT+CUSD=x', 'AT+CUSD=1,"*100#'):
    out = cmd(bad)
    check('%s refused without a frame' % bad[:24], lines(out) == ['+CME ERROR: 50'] and not cp.sent, repr(out))

# --- the network's texts by their DCS
cases = [
    ('GSM 7-bit with the extension table', 0x0f, cpd.gsm7_pack('Preis: 5 € [Tarif] {x} ~ | ^ \\'), 'Preis: 5 € [Tarif] {x} ~ | ^ \\'),
    ('GSM 7-bit, 7 characters and the CR pad', 0x0f, pack('Balance'), 'Balance'),
    ('GSM 7-bit, 8 characters', 0x0f, pack('Balances'), 'Balances'),
    ('GSM 7-bit with its own alphabet', 0x0f, cpd.gsm7_pack('Müller ß äöü ÄÖÜ é @ £'), 'Müller ß äöü ÄÖÜ é @ £'),
    ('UCS2 (48)', 0x48, 'Guthaben 5,00 € – Grüße'.encode('utf-16-be'), 'Guthaben 5,00 € – Grüße'),
    ('UCS2 (58, general group)', 0x58, 'Баланс: 100 ₽'.encode('utf-16-be'), 'Баланс: 100 ₽'),
    ('GSM 7-bit, Portuguese (08: CBS, not SMS)', 0x08, pack('Saldo'), 'Saldo'),
    ('UCS2 with a language first (11)', 0x11, b'\xe4\x32' + 'שלום'.encode('utf-16-be'), 'שלום'),
    ('GSM 7-bit with a language first (10)', 0x10, pack('de\rHallo'), 'Hallo'),
    ('GSM 7-bit, German (00)', 0x00, pack('Hallo'), 'Hallo'),
    ('8-bit (44)', 0x44, 'Grüße'.encode('latin-1'), 'Grüße'),
    ('8-bit (f4)', 0xf4, b'abc', 'abc'),
]
for what, dcs, data, want in cases:
    cmd('AT+CUSD=1,"%s",15' % hexs('*101#'))
    at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, dcs, data))
    out = read()
    check('the network\'s text, %s' % what, cusd(out) == [(0, want, dcs)], repr(out))
cmd('AT+CUSD=1,"%s",15' % hexs('*101#'))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x6f, b'\x01\x02'))
out = read()
check('a compressed text (6f): the end, +CUSD: 2', cusd(out) == [(2, None)], repr(out))

for text in ('*131#', '1', '*185*0123456789012345*10#', 'x' * 182, 'Fill 7c', '[€]'):
    check('packed and unpacked again: %s' % text[:20], cpd.gsm7_unpack(cpd.gsm7_pack(text)) == text,
          repr(cpd.gsm7_unpack(cpd.gsm7_pack(text))))

# --- the network on its own: a notice and a question with no code sent
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('Ihr Guthaben ist niedrig')))
out = read()
check("the network's notice: +CUSD: 0", cusd(out) == [(0, 'Ihr Guthaben ist niedrig', 15)], repr(out))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(2, 0x0f, pack('Antworten? 1 Ja')))
out = read()
check("the network's question: +CUSD: 1, and the answer goes as state 2", cusd(out) == [(1, 'Antworten? 1 Ja', 15)]
      and at.ussd == 'request', repr(out))
cmd('AT+CUSD=1,"%s",15' % hexs('1'))
t, state, dcs, packed, pad = sent_ussd()
check('the answer to it: state 2', state == 2, repr(state))
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(3, 0x0f, b''))
read()

# --- IRA: the text in ASCII
cmd('AT+CSCS="IRA"')
cmd('AT+CUSD=1,"%s",15' % '*101#'.encode().hex())
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x48, 'Guthaben: 5,00 € für Müller, Straße'.encode('utf-16-be')))
out = read()
check('with IRA, the text in ASCII', cusd(out, 'ascii') == [(0, 'Guthaben: 5,00 EUR fur Muller, Strasse', 0x48)], repr(out))
cmd('AT+CSCS="UTF-8"')

# --- +CUSD=0: no result codes
cmd('AT+CUSD=0')
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('quiet')))
out = read()
check('with +CUSD=0 no +CUSD', out == '', repr(out))
cmd('AT+CUSD=1')

# --- the log and the wake lock
check('a wake lock for each code and each text from the network',
      locks.count(('cpd-ussd', 30000)) >= 10 and locks.count(('cpd-ussd', 10000)) >= 10, repr(locks[:4]))
secret = ('1234567890123456', '0123456789012345', 'Guthaben', 'Aufladen', 'Mailbox', 'AA180C3602', '2A313030',
          hexs('Guthaben: 5,00 EUR'), '*100#', '*131', '*177', '*187')
bad = [l for l in logged if any(s.lower() in l.lower() for s in secret)]
check('no code, answer or text in the log', not bad, repr(bad[:3]))
check('the log says what happened', any('USSD: a code, 5 characters' in l for l in logged)
      and any('USSD: an answer, 1 characters' in l for l in logged), repr([l for l in logged if 'USSD' in l][:5]))
cpd.VERBOSE = True
logged.clear()
cmd('AT+CUSD=1,"*131*1234567890123456#",15')
at.ipc_rx(0x0c, 0x08, NOTI, 0x00, frame(1, 0x0f, pack('Guthaben 1234567')))
read()
bad = [l for l in logged if any(s.lower() in l.lower() for s in secret + ('1234567',))]
check('nor with -v', not bad and logged, repr(bad[:3] or logged[:3]))
cpd.VERBOSE = False
clock.off += 11; at.tick(); out = read()
check("the CP's answers that never came: given up on, quietly", out == '' and not at.pending and not at.pending_get
      and not at.give_up, repr((out, at.pending, at.give_up)))
print('done', flush=True)
PY
cat "$T/py.out"
check "the fake-CP checks ran to the end" grep -qx "done" "$T/py.out"
fails=$((fails + $(grep -c '^FAIL' "$T/py.out")))
if [ $fails = 0 ]; then echo "all passed"; else echo "$fails failed"; fi
[ $fails = 0 ]
