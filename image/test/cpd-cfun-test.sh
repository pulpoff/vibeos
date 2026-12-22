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
# EXYNOS-CPD: an exynos-cpd with or without the switch (without, the repository's diff is applied to a copy);
# without it, S10E_STAGE's exynos-cpd with the earlier diffs applied, or a skip (exit 77). Prints one line per check
# and "all passed" or the failures; exit 0 when all passed. Needs python3.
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
	for d in model ws46 cusd; do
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

out = cmd('AT+CFUN=1,1')
sent = list(cp.sent)
if sent:
    GEN_RES(sent[0][0], 0x01, 0x07, cpd.EXEC, 0x8000)
out = read()
check('AT+CFUN=1,1 (a reset asked for) is a plain normal', len(sent) == 1 and sent[0][4] == b'\x02\x02' and
      lines(out) == ['OK'], '%r %r' % (sent, out))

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
print('all passed' if not fails else '%d failed' % fails)
sys.exit(1 if fails else 0)
PY
