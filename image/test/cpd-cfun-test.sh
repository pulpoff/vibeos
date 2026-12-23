#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# cpd-cfun-test.sh [EXYNOS-CPD]: on the desk, exynos-cpd's radio switch (s10e/exynos-cpd-cfun.diff) against a fake CP:
#   - AT+CFUN=? lists 0, 1 and 4; AT+CFUN? is 1 after the boot's normal
#   - AT+CFUN=4 and AT+CFUN=0 send PWR 01:07 EXEC 01 00 (low power), AT+CFUN=1 sends 02 02 (normal), as Samsung's
#     RIL does for airplane mode: OK on the CP's 0x8000, an error on a refusal or no answer in 10 s, and the
#     +CFUN? after it the CP's own PWR 01:07 state (01 low power: 4 or 0, 02 normal: 1)
#   - any other value is refused with no frame
#   - with the radio off and the CP unregistered, no attach APN is tried
#   - s10e-airplane's words on the command FIFO (s10e/exynos-cpd-airplane.diff): "radio off" sends the low power with
#     no AT output and +CFUN? is 4 after it, "radio on" the normal; a hex frame line still goes out as it did; with
#     RADIO_OFF there, the boot's PWR_PHONE_STATE is the low power and nothing else in POWER_ON changes
#   - requests that overlap (ModemManager's +CFUN=1 and s10e-airplane's "radio on" as airplane mode goes off): one
#     for the state the CP is in is OK at once with no frame; one for the state a request on its way asks for sends
#     nothing and gets that one's answer, in either order; a refusal with the CP in the state asked for is an OK, one
#     with the CP elsewhere an error; a request for the other state while one is on its way is sent
# EXYNOS-CPD: an exynos-cpd with or without the switch (without, the repository's diff is applied to a copy);
# without it, S10E_STAGE's exynos-cpd with the earlier diffs (private, model, ws46, cusd) applied, or a skip
# (exit 77). Prints one line per check and "all passed" or the failures; exit 0 when all passed. Needs python3.
set -u
H=$(cd "$(dirname "$0")/.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/root/usr/local/sbin"
CPD=$T/root/usr/local/sbin/exynos-cpd
case ${1:-} in
'')
	[ -n "${S10E_STAGE:-}" ] && [ -f "$S10E_STAGE/usr/local/sbin/exynos-cpd" ] ||
		{ echo "skip: no exynos-cpd (give one, or set S10E_STAGE)"; exit 77; }
	cp "$S10E_STAGE/usr/local/sbin/exynos-cpd" "$CPD"
	for d in private model ws46 cusd; do
		patch -R --dry-run -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-$d.diff" > /dev/null 2>&1 ||
			patch --no-backup-if-mismatch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-$d.diff" || exit 2
	done ;;
*)
	cp "$1" "$CPD" || exit 2 ;;
esac
if ! grep -q 'def cfun_set' "$CPD"; then
	patch --no-backup-if-mismatch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-cfun.diff" ||
		{ echo "FAIL s10e/exynos-cpd-cfun.diff applies"; exit 1; }
fi
if ! grep -q 'def radio_set' "$CPD"; then
	patch --no-backup-if-mismatch -s -p1 -d "$T/root" < "$H/s10e/exynos-cpd-airplane.diff" ||
		{ echo "FAIL s10e/exynos-cpd-airplane.diff applies"; exit 1; }
fi

python3 -I - "$CPD" "$T" <<'PY'
import importlib.machinery, importlib.util, os, struct, sys, time as real_time
CPD, T = sys.argv[1], sys.argv[2]
loader = importlib.machinery.SourceFileLoader('cpd', CPD)
spec = importlib.util.spec_from_loader('cpd', loader)
cpd = importlib.util.module_from_spec(spec)
loader.exec_module(cpd)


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
fails = 0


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


def lines(out):
    return [x for x in out.replace('\r', '\n').split('\n') if x]


def check(what, ok, why=''):
    global fails
    print(('ok   %s' % what) if ok else ('FAIL %s: %s' % (what, why)), flush=True)
    fails += not ok


out = cmd('AT+CFUN=?')
check('AT+CFUN=? lists 0, 1 and 4', lines(out) == ['+CFUN: (0,1,4),(0)', 'OK'] and not cp.sent, repr(out))
out = cmd('AT+CFUN?')
check('AT+CFUN? is 1 after the boot', lines(out) == ['+CFUN: 1', 'OK'] and not cp.sent, repr(out))

for fun, word, state, after in ((4, b'\x01\x00', 0x01, 4), (1, b'\x02\x02', 0x02, 1), (0, b'\x01\x00', 0x01, 0),
                                (1, b'\x02\x02', 0x02, 1)):
    out = cmd('AT+CFUN=%d' % fun)
    sent = list(cp.sent)
    ok = len(sent) == 1 and sent[0][1:] == (0x01, 0x07, cpd.EXEC, word) and out == ''
    if ok:
        GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
        out = read()
        ok = lines(out) == ['OK']
    check('AT+CFUN=%d sends PWR 01:07 %s and says OK on 0x8000' % (fun, word.hex()), ok, '%r %r' % (sent, out))
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, bytes([state]))
    out = cmd('AT+CFUN?')
    check('AT+CFUN? after it, with the CP at %02x: %d' % (state, after), lines(out) == ['+CFUN: %d' % after, 'OK'],
          repr(out))

at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x01')
out = cmd('AT+CFUN=1,1')
sent = list(cp.sent)
if sent:
    GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
out = read()
check('AT+CFUN=1,1 (a reset asked for) is a plain normal', len(sent) == 1 and sent[0][4] == b'\x02\x02' and
      lines(out) == ['OK'], '%r %r' % (sent, out))
at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x02')    # the CP's own word after it

for bad in ('2', '5', '', 'x'):
    out = cmd('AT+CFUN=%s' % bad)
    check('AT+CFUN=%s refused with no frame' % bad, lines(out) == ['+CME ERROR: 50'] and not cp.sent,
          '%r %r' % (cp.sent, out))

out = cmd('AT+CFUN=4')
GEN_RES(cp.sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8003)
out = read()
check('a refused low power: an error, +CFUN? still 1', lines(out) == ['+CME ERROR: 100'] and
      lines(cmd('AT+CFUN?')) == ['+CFUN: 1', 'OK'], repr(out))

out = cmd('AT+CFUN=4')
clock.off += 11
at.tick()
out = read()
check('no answer in 10 s: an error', lines(out) == ['+CME ERROR: 100'], repr(out))

# radio off and unregistered: no attach APN walk
out = cmd('AT+CFUN=4')
GEN_RES(cp.sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
read()
at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x01')
unreg = (0x01, 0xff, 0, 0)
at.st.update(cs=unreg, ps=unreg)
cp.sent.clear()
for _ in range(4):
    clock.off += 31
    at.tick()
check('radio off: no attach APN tried', not [s for s in cp.sent if s[1:3] == (0x0d, 0x14)], repr(cp.sent))
out = cmd('AT+CFUN=1')
GEN_RES(cp.sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
read()
cp.sent.clear()
at.tick()
check('radio on again: no attach APN in the first 30 s', not [s for s in cp.sent if s[1:3] == (0x0d, 0x14)], repr(cp.sent))

# s10e-airplane's FIFO words
at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x02')
read()
cp.sent.clear()
cpd.fifo_line('radio off', cp, at)
sent = list(cp.sent)
ok = len(sent) == 1 and sent[0][1:] == (0x01, 0x07, cpd.EXEC, b'\x01\x00')
if ok:
    GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x01')
check('FIFO "radio off": PWR 01:07 0100, no AT output', ok and read() == '', repr(sent))
check('AT+CFUN? after "radio off": 4', lines(cmd('AT+CFUN?')) == ['+CFUN: 4', 'OK'])
cp.sent.clear()
cpd.fifo_line('radio on', cp, at)
sent = list(cp.sent)
ok = len(sent) == 1 and sent[0][1:] == (0x01, 0x07, cpd.EXEC, b'\x02\x02')
if ok:
    GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x02')
check('FIFO "radio on": PWR 01:07 0202, +CFUN? 1', ok and read() == '' and
      lines(cmd('AT+CFUN?')) == ['+CFUN: 1', 'OK'], repr(sent))
cp.sent.clear()
cpd.fifo_line('radio sideways', cp, at)
cpd.fifo_line('05 01 02', cp, at)
check('FIFO: an unknown word sends nothing, a hex line its frame',
      [s[1:] for s in cp.sent] == [(0x05, 0x01, 0x02, b'')], repr(cp.sent))
cp.sent.clear()
cpd.fifo_line('radio off', cp, None)
check('FIFO "radio off" with no AT side: nothing sent', not cp.sent, repr(cp.sent))

# the boot's PWR_PHONE_STATE, looked at as it is sent
pwr = [f for f in cpd.POWER_ON if f[:2] == (0x01, 0x07)]
other = [f for f in cpd.POWER_ON if f[:2] != (0x01, 0x07)]
real_flag, cpd.RADIO_OFF = cpd.RADIO_OFF, os.path.join(T, 'radio-off')
at.cfun = 1
check('no RADIO_OFF: the boot\'s frames unchanged', [cpd.power_on_frame(f, at) for f in cpd.POWER_ON] == cpd.POWER_ON
      and at.cfun == 1)
open(cpd.RADIO_OFF, 'w').close()
check('RADIO_OFF there: the boot\'s PWR_PHONE_STATE is the low power, +CFUN? 4, the other frames as they were',
      pwr == [(0x01, 0x07, cpd.EXEC, b'\x02\x02')] and
      [cpd.power_on_frame(f, at) for f in pwr] == [(0x01, 0x07, cpd.EXEC, b'\x01\x00')] and
      [cpd.power_on_frame(f, at) for f in other] == other and at.cfun == 4, repr(pwr))
check('RADIO_OFF there, no AT side: the low power all the same',
      cpd.power_on_frame(pwr[0], None) == (0x01, 0x07, cpd.EXEC, b'\x01\x00'))
os.unlink(cpd.RADIO_OFF)
cpd.RADIO_OFF = real_flag
check('RADIO_OFF is in /run', cpd.RADIO_OFF == '/run/exynos-cpd.radio-off', cpd.RADIO_OFF)


# overlapping requests
def cp_state(word):
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, word)
    read()
    cp.sent.clear()


at.radio_wait = None
cp_state(b'\x02')
out = cmd('AT+CFUN=1')
check('AT+CFUN=1 with the CP in normal already: OK at once, no frame', lines(out) == ['OK'] and not cp.sent,
      '%r %r' % (cp.sent, out))
cpd.fifo_line('radio on', cp, at)
check('"radio on" with the CP in normal already: no frame', not cp.sent and read() == '', repr(cp.sent))

for first_fifo in (True, False):
    at.radio_wait = None
    cp_state(b'\x01')
    if first_fifo:
        cpd.fifo_line('radio on', cp, at)
        at.feed(b'AT+CFUN=1\r')
    else:
        at.feed(b'AT+CFUN=1\r')
        cpd.fifo_line('radio on', cp, at)
    sent, before = list(cp.sent), read()
    if sent:
        GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
        at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x02')
    after = read()
    check('%s first, the other while it is on its way: one frame, AT+CFUN=1 OK on its answer' %
          ('"radio on"' if first_fifo else 'AT+CFUN=1'),
          len(sent) == 1 and sent[0][4] == b'\x02\x02' and before == '' and lines(after) == ['OK'] and
          at.radio_wait is None, '%r %r %r' % (sent, before, after))
check('  and AT+CFUN? 1 after it', lines(cmd('AT+CFUN?')) == ['+CFUN: 1', 'OK'])

# a refusal that comes with the CP in normal already (8005, as on the S10e at 11:27:16), and one with it still in
# low power
for word, want, what in ((b'\x02', ['OK'], 'the CP in normal by then: OK'),
                         (b'\x01', ['+CME ERROR: 100'], 'the CP still in low power: an error')):
    at.radio_wait = None
    cp_state(b'\x01')
    out = cmd('AT+CFUN=1')
    sent = list(cp.sent)
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, word)
    if sent:
        GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8005)
    check('a refusal 8005 with %s' % what, len(sent) == 1 and lines(read()) == want and at.radio_wait is None,
          repr(sent))

# the other state asked for while one is on its way: sent, and each gets its own answer
at.radio_wait = None
cp_state(b'\x02')
cpd.fifo_line('radio off', cp, at)
at.feed(b'AT+CFUN=1\r')
sent, before = list(cp.sent), read()
ok = len(sent) == 2 and [s[4] for s in sent] == [b'\x01\x00', b'\x02\x02'] and before == ''
if ok:
    GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x01')
    mid = read()
    GEN_RES(sent[1][0], 0x01, 0x07, cpd.EXEC, 0x8000)
    at.ipc_rx(0x01, 0x07, cpd.SET, 0, b'\x02')
    ok = mid == '' and lines(read()) == ['OK'] and at.radio_wait is None
check('"radio off" on its way, then AT+CFUN=1: both sent, OK on the second answer', ok, repr(sent))
print('all passed' if not fails else '%d failed' % fails)
sys.exit(1 if fails else 0)
PY
