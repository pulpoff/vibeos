#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# cpd-ws46-test.sh [DEB | EXYNOS-CPD]: on the desk, exynos-cpd's network mode (s10e/exynos-cpd-ws46.diff) against a
# fake CP, and the AT port's ID_MM_WS46_MODES tag (s10e/78-exynos-cp-net.rules):
#   - AT+WS46=? lists 12, 25, 28 and 29: Settings' Automatic, 2G only, 4G only and 2G/3G (the owner, 2026-12-21)
#   - AT+WS46? sends NET 08:0a GET and answers each mode byte the CP may hold (GSM 01, WCDMA 02, LTE 08 and their
#     unions; the RATs not this phone's ignored), an error for none of them; a GET refused or unanswered is asked once
#     more, then an error
#   - AT+WS46=<n> sends NET 08:0a SET with the byte Samsung's RIL sends for that set (LTE/WCDMA/GSM 0b, LTE 08, GSM
#     01, GSM/WCDMA 03): OK on the CP's 0x8000, an error on a refusal or no answer in 10 s; anything else (22 and 31,
#     which are read but not offered, 30, 13, none, text) refused without a frame, as is any change during a call
#   - a GET's 80:01 0x8000 waits for the data; other frames and other answers still go where they went
#   - the rule: udevadm verify; the tag on the CP's wwan AT port only, rmnet0's +CGACT tag as it was
# EXYNOS-CPD: an exynos-cpd with or without the network mode (without, the repository's diff is applied to a copy);
# DEB: a built vibeos-device-s10e, whose rule must be the repository's and whose exynos-cpd must have the diff.
# Without either, S10E_STAGE's exynos-cpd with s10e/exynos-cpd-private.diff, -model.diff and the network mode
# applied, or a skip (exit 77). Prints one line per check and "all passed" or the failures; exit 0 when all passed.
# Needs python3 and udevadm (systemd 254 or later).
set -u
H=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
fails=0
check() {
	what=$1; shift
	if "$@"; then echo "ok   $what"; else echo "FAIL $what"; fails=$((fails + 1)); fi
}
RULE=$H/s10e/78-exynos-cp-net.rules
mkdir -p "$T/root/usr/local/sbin"
CPD=$T/root/usr/local/sbin/exynos-cpd
case ${1:-} in
*.deb)
	dpkg-deb -R "$1" "$T/pkg" || exit 2
	cp "$T/pkg/usr/local/sbin/exynos-cpd" "$CPD"
	check "the package's 78-exynos-cp-net.rules is the repository's" cmp -s "$T/pkg/etc/udev/rules.d/78-exynos-cp-net.rules" "$RULE"
	# the diffs build-device.sh applies after this one taken off first, where the package has them
	for d in airplane cfun cusd; do
		patch -R --dry-run -s -p1 -d "$T/pkg" < "$H/s10e/exynos-cpd-$d.diff" > /dev/null 2>&1 &&
			patch -R --no-backup-if-mismatch -s -p1 -d "$T/pkg" < "$H/s10e/exynos-cpd-$d.diff"
	done
	check "the package's exynos-cpd has s10e/exynos-cpd-ws46.diff" \
		sh -c "patch -R --dry-run -s -p1 -d '$T/pkg' < '$H/s10e/exynos-cpd-ws46.diff' > /dev/null" ;;
'')
	[ -n "${S10E_STAGE:-}" ] && [ -f "$S10E_STAGE/usr/local/sbin/exynos-cpd" ] ||
		{ echo "skip: no exynos-cpd (give one, a vibeos-device-s10e .deb, or set S10E_STAGE)"; exit 77; }
	cp "$S10E_STAGE/usr/local/sbin/exynos-cpd" "$CPD"
	grep -q '^def at_log' "$CPD" || patch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-private.diff" || exit 2
	grep -q '^MODEL = phone_model()$' "$CPD" || patch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-model.diff" || exit 2 ;;
*)
	cp "$1" "$CPD" || exit 2 ;;
esac
if ! grep -q '^WS46_MODE = ' "$CPD"; then
	check "s10e/exynos-cpd-ws46.diff applies" sh -c "patch --no-backup-if-mismatch -s -p1 -d '$T/root' < '$H/s10e/exynos-cpd-ws46.diff'"
fi

# the AT side against a fake CP: each check is one line of the script's output, "ok <what>" or "FAIL <what>: <why>"
python3 -I - "$CPD" "$T" <<'PY' > "$T/py.out" 2>&1
import importlib.machinery, importlib.util, os, struct, sys, time as real_time
CPD, T = sys.argv[1], sys.argv[2]
loader = importlib.machinery.SourceFileLoader('cpd', CPD)
spec = importlib.util.spec_from_loader('cpd', loader)
cpd = importlib.util.module_from_spec(spec)
loader.exec_module(cpd)


class Clock:
    """cpd's time, moved on by the test"""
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
        return self.mseq


clock = Clock()
cpd.time = clock
cpd.log = lambda *a: None
r, w = os.pipe()
os.set_blocking(r, False)
cp = CP()
at = cpd.Atd(w, cp, T)
at.echo = False
at.cmee = 1
reg = (0x02, 0x07, 0x1234, 0x0012345)
at.st.update(sim=0x00, imsi='001010123456789', cs=reg, ps=reg, plmn='00101')
GEN_RES = lambda m, g, i, t, code: at.ipc_rx(0x80, 0x01, 2, m, bytes([g, i, t]) + struct.pack('<H', code))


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


out = cmd('AT+WS46=?')
check('AT+WS46=? lists the four modes', lines(out) == ['+WS46: (12,25,28,29)', 'OK'] and not cp.sent, repr(out))

for byte, ws46 in ((0x01, 12), (0x02, 22), (0x08, 28), (0x03, 29), (0x0a, 31), (0x0b, 25), (0x09, 30),
                   (0x2f, 25), (0x4b, 25), (0x4a, 31), (0x13, 29)):
    out = cmd('AT+WS46?')
    sent = list(cp.sent)
    ok = len(sent) == 1 and sent[0][1:] == (0x08, 0x0a, cpd.GET, b'') and out == ''
    if ok:
        at.ipc_rx(0x08, 0x0a, 2, sent[0][0], bytes([byte]))
        out = read()
        ok = lines(out) == ['+WS46: %d' % ws46, 'OK']
    check('AT+WS46? with the CP at %02x: %d' % (byte, ws46), ok, '%r %r' % (sent, out))

for byte in (0x04, 0x00, 0x10):
    cmd('AT+WS46?')
    at.ipc_rx(0x08, 0x0a, 2, cp.sent[0][0], bytes([byte]))
    out = read()
    check('AT+WS46? with the CP at %02x (none of GSM, WCDMA, LTE): an error' % byte, lines(out) == ['+CME ERROR: 100'], repr(out))
cmd('AT+WS46?')
at.ipc_rx(0x08, 0x0a, 2, cp.sent[0][0], b'')
out = read()
check('AT+WS46? answered with no byte: an error', lines(out) == ['+CME ERROR: 100'], repr(out))

# the GET's 80:01 0x8000 first, then its data
cmd('AT+WS46?')
m = cp.sent[0][0]
GEN_RES(m, 0x08, 0x0a, cpd.GET, 0x8000)
out1 = read()
at.ipc_rx(0x08, 0x0a, 2, m, b'\x0a')
out2 = read()
check("a GET's 80:01 0x8000 waits for its data", out1 == '' and lines(out2) == ['+WS46: 31', 'OK'], '%r %r' % (out1, out2))

# another sequence number's or another group's answer is not the mode
cmd('AT+WS46?')
m = cp.sent[0][0]
at.ipc_rx(0x08, 0x0a, 2, (m + 7) & 0xff, b'\x01')
at.ipc_rx(0x08, 0x02, 2, m, b'\x02')
out1 = read()
at.ipc_rx(0x08, 0x0a, 2, m, b'\x08')
out2 = read()
check("another request's answer is not taken for the mode", out1 == '' and lines(out2) == ['+WS46: 28', 'OK'],
      '%r %r' % (out1, out2))

# refused once: asked again; refused twice: an error
cmd('AT+WS46?')
m1 = cp.sent[0][0]
GEN_RES(m1, 0x08, 0x0a, cpd.GET, 0x8001)
out1 = read()
again = len(cp.sent) == 2 and cp.sent[1][1:4] == (0x08, 0x0a, cpd.GET)
m2 = cp.sent[-1][0]
at.ipc_rx(0x08, 0x0a, 2, m2, b'\x0b')
out2 = read()
check('a refused GET is asked once more', out1 == '' and again and lines(out2) == ['+WS46: 25', 'OK'],
      '%r %r %r' % (out1, cp.sent, out2))
cmd('AT+WS46?')
GEN_RES(cp.sent[0][0], 0x08, 0x0a, cpd.GET, 0x8001)
GEN_RES(cp.sent[-1][0], 0x08, 0x0a, cpd.GET, 0x8001)
out = read()
check('a GET refused twice: an error', len(cp.sent) == 2 and lines(out) == ['+CME ERROR: 100'], '%r %r' % (cp.sent, out))

# unanswered: asked again after 1.5 s, an error after 3 s; the late answer then changes nothing
cmd('AT+WS46?')
m1 = cp.sent[0][0]
clock.off += 1.0; at.tick(); o1 = read(); n1 = len(cp.sent)
clock.off += 0.6; at.tick(); o2 = read(); n2 = len(cp.sent)
clock.off += 1.0; at.tick(); o3 = read()
clock.off += 0.6; at.tick(); o4 = read()
at.ipc_rx(0x08, 0x0a, 2, m1, b'\x0b'); at.ipc_rx(0x08, 0x0a, 2, cp.sent[-1][0], b'\x0b'); o5 = read()
check('an unanswered GET: asked again at 1.5 s, an error at 3 s, late answers ignored',
      (o1, n1, o2, n2, o3, lines(o4), o5) == ('', 1, '', 2, '', ['+CME ERROR: 100'], ''),
      repr((o1, n1, o2, n2, o3, o4, o5)))
check('nothing left waiting', not at.pending and not at.pending_get and not at.give_up,
      repr((at.pending, at.pending_get, at.give_up)))

for ws46, byte in ((12, 0x01), (28, 0x08), (29, 0x03), (25, 0x0b)):
    out = cmd('AT+WS46=%d' % ws46)
    sent = list(cp.sent)
    ok = out == '' and len(sent) == 1 and sent[0][1:] == (0x08, 0x0a, cpd.SET, bytes([byte]))
    if ok:
        GEN_RES(sent[0][0], 0x08, 0x0a, cpd.SET, 0x8000)
        out = read()
        ok = lines(out) == ['OK']
    check('AT+WS46=%d: SET 08:0a %02x, OK' % (ws46, byte), ok, '%r %r' % (sent, out))

cmd('AT+WS46=28')
GEN_RES(cp.sent[0][0], 0x08, 0x0a, cpd.SET, 0x8002)
out = read()
check('a SET the CP refuses: an error', lines(out) == ['+CME ERROR: 100'], repr(out))
cmd('AT+WS46=28')
clock.off += 9.5; at.tick(); o1 = read()
clock.off += 1.0; at.tick(); o2 = read()
check('a SET unanswered for 10 s: an error', o1 == '' and lines(o2) == ['+CME ERROR: 100'], '%r %r' % (o1, o2))
check('nothing left waiting after the SETs', not at.pending and not at.give_up, repr((at.pending, at.give_up)))

for bad in ('22', '31', '30', '13', '2', '', 'x', '25,1', '-1'):
    out = cmd('AT+WS46=%s' % bad)
    check('AT+WS46=%s refused without a frame' % bad, lines(out) == ['+CME ERROR: 50'] and not cp.sent, '%r %r' % (out, cp.sent))

at.calls = {1: (0, 0, '0')}
out = cmd('AT+WS46=12')
check('AT+WS46=12 during a call refused without a frame', lines(out) == ['+CME ERROR: 3'] and not cp.sent, '%r %r' % (out, cp.sent))
out = cmd('AT+WS46=?')
check('AT+WS46=? during a call answered', lines(out)[-1:] == ['OK'], repr(out))
at.calls = {}

at.cmee = 0
cmd('AT+WS46=28')
GEN_RES(cp.sent[0][0], 0x08, 0x0a, cpd.SET, 0x8002)
out = read()
check('with +CMEE=0 a refusal is a plain ERROR', lines(out) == ['ERROR'], repr(out))

# the rest of cpd's answers still flow: a SET elsewhere answered 0x8000 is OK (wait_res), a SIM read waits for its data
cmd('AT+WS46=29')
GEN_RES(cp.sent[0][0], 0x08, 0x0a, cpd.SET, 0x8000)
out = read()
check('a SET after the GETs and errors still OK', lines(out) == ['OK'], repr(out))
PY
cat "$T/py.out"
check "the fake-CP checks ran to the end" grep -q "a SET after the GETs and errors still OK" "$T/py.out"
fails=$((fails + $(grep -c '^FAIL' "$T/py.out")))

# the rule: syntax, then its lines for the CP's wwan AT port, rmnet0 and other devices
check "78-exynos-cp-net.rules: udevadm verify" sh -c "udevadm verify '$RULE' > /dev/null 2>&1"
check "78-exynos-cp-net.rules: rmnet0's +CGACT line as before" \
	grep -qx 'ACTION=="add|change", SUBSYSTEM=="net", KERNEL=="rmnet0", DRIVERS=="exynos9820-cp", ENV{ID_MM_NET_CGACT}="1"' "$RULE"
# the rule's lines applied as udev would, to the S10e's devices (udevadm info, 12-21) and to others
python3 -I - "$RULE" <<'PY' > "$T/rule.out"
import fnmatch, re, sys
rules = [l for l in open(sys.argv[1]) if l.strip() and not l.lstrip().startswith('#')]
def props(dev):
    env = {}
    for l in rules:
        keys = re.findall(r'(\w+)(?:\{(\w+)\})?(==|=)"([^"]*)"', l)
        if all(any(fnmatch.fnmatchcase(dev.get(k, ''), p) for p in v.split('|')) for k, a, op, v in keys if op == '=='):
            env.update({a: v for k, a, op, v in keys if op == '=' and k == 'ENV'})
    return env
S10E_AT = dict(ACTION='add', SUBSYSTEM='wwan', KERNEL='wwan0at0', DRIVERS='exynos9820-cp')
cases = [
    ('the S10e AT port wwan0at0 gets ID_MM_WS46_MODES=1 only', S10E_AT, {'ID_MM_WS46_MODES': '1'}),
    ('on change too', dict(S10E_AT, ACTION='change'), {'ID_MM_WS46_MODES': '1'}),
    ('not on remove', dict(S10E_AT, ACTION='remove'), {}),
    ('rmnet0 gets ID_MM_NET_CGACT=1 only', dict(ACTION='add', SUBSYSTEM='net', KERNEL='rmnet0', DRIVERS='exynos9820-cp'),
     {'ID_MM_NET_CGACT': '1'}),
    ("another driver's wwan AT port: nothing", dict(S10E_AT, DRIVERS='mhi-pci-generic'), {}),
    ('the S20 FE (s5123-cp): nothing', dict(S10E_AT, DRIVERS='s5123-cp'), {}),
    ("the CP's other wwan ports: nothing", dict(S10E_AT, KERNEL='wwan0qmi0'), {}),
]
for what, dev, want in cases:
    got = props(dev)
    print(('ok   rule: %s' % what) if got == want else ('FAIL rule: %s: %r' % (what, got)))
PY
cat "$T/rule.out"
check "the rule checks ran" test "$(grep -c . "$T/rule.out")" = 7
fails=$((fails + $(grep -c '^FAIL' "$T/rule.out")))

if [ $fails = 0 ]; then echo "all passed"; else echo "$fails failed"; fi
[ $fails = 0 ]
