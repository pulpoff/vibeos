#!/bin/bash
# inform-test.sh [S10E-INFORM]: s10e-inform (default: the repository's, s10e/s10e-inform; or a package's) on the desk,
# against a file standing in for the PMU's page. Prints one line per check; exit 0 when all passed.
S=${1:-$(cd "$(dirname "$0")/.." && pwd)/s10e/s10e-inform}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
export S10E_INFORM_MEM=$T/pmu S10E_INFORM_BASE=0 S10E_INFORM_STATE=$T/state S10E_INFORM_DT=$T/compat S10E_INFORM_STATS=$T/stats
export S10E_INFORM_PMIC="$T/regmap/*pmic-1-pmic/registers"
mkdir -p "$T/regmap/firmware:power-management:pmic-1-pmic"
printf '07: ff\n10: 08\n11: 40\n1d: d8\n' > "$T/regmap/firmware:power-management:pmic-1-pmic/registers"
pass=0 fail=0
ok() { pass=$((pass + 1)); echo "ok   $*"; }
bad() { fail=$((fail + 1)); echo "FAIL $*"; }
setregs() { python3 -I - "$T/pmu" "$@" <<'PY'
import mmap, os, sys
f, v = sys.argv[1], [int(x, 0) for x in sys.argv[2:]]
if not os.path.exists(f): open(f, "wb").write(b"\xa5" * 0x4000)
fd = os.open(f, os.O_RDWR); m = mmap.mmap(fd, 0x1000); w = memoryview(m).cast("I")
w[0x808 // 4], w[0x80c // 4], w[0x810 // 4] = v
w.release(); m.close()
PY
}
word() { python3 -I -c "import sys,struct; print('0x%08x' % struct.unpack_from('<I', open(sys.argv[1],'rb').read(), int(sys.argv[2],0))[0])" "$T/pmu" "$1"; }
mkdir -p $T/stats; echo 5 > $T/stats/success; echo 0 > $T/stats/fail
printf 'samsung,beyond0lte\0samsung,exynos9820\0' > $T/compat

setregs 0x4e4e0000 0x12345674 0xff
before=$(md5sum < $T/pmu)
out=$($S show); [ "$(md5sum < $T/pmu)" = "$before" ] && echo "$out" | grep -q 'INFORM3 0x12345674 SYSIP_DAT0 0x000000ff .*not normal' &&
	ok "show reads the R1 values and writes nothing" || bad "show: $out"

out=$($S normal boot); rc=$?
[ $rc = 0 ] && echo "$out" | grep -q '^s10e-inform: boot: found INFORM3 0x12345674 SYSIP_DAT0 0x000000ff INFORM2 0x4e4e0000; set INFORM3 0x12345670 SYSIP_DAT0 0x00000000 INFORM2 0x4e4e0000$' &&
	ok "boot: found recovery, set normal (one line)" || bad "boot rc=$rc: $out"
[ "$(word 0x80c)" = 0x12345670 ] && [ "$(word 0x810)" = 0x00000000 ] && [ "$(word 0x808)" = 0x4e4e0000 ] &&
	ok "the registers hold U-Boot's s10e_normal values" || bad "registers $(word 0x808) $(word 0x80c) $(word 0x810)"
echo "$out" | head -n 1 | grep -qx 's10e-inform: boot: reset traces as found: s2mps19 PWRONSRC 0x08 OFFSRC 0x40; PMU INFORM0 0xa5a5a5a5 INFORM1 0xa5a5a5a5 INFORM2 0x4e4e0000 INFORM3 0x12345674 SYSIP_DAT0 0x000000ff CPU_INFORM0 0xa5a5a5a5 WAKEUP_STAT 0xa5a5a5a5 WAKEUP2_STAT 0xa5a5a5a5' &&
	ok "boot: first the reset's traces as found (the PMIC's sources, the PMU's words before any write)" || bad "traces: $out"
[ "$(word 0x800)" = 0xa5a5a5a5 ] && [ "$(word 0x804)" = 0xa5a5a5a5 ] && [ "$(word 0x814)" = 0xa5a5a5a5 ] && ok "neighbours (INFORM0, INFORM1, SYSIP_DAT1) untouched" || bad "neighbours changed"
cmp -s <(head -c 2048 $T/pmu) <(head -c 2048 /dev/zero | tr '\0' '\245') && cmp -s <(tail -c +2069 $T/pmu) <(head -c $((16384 - 2068)) /dev/zero | tr '\0' '\245') &&
	ok "nothing outside 0x808-0x813 written" || bad "bytes outside the three registers changed"

out=$($S normal timer); [ $? = 0 ] && echo "$out" | grep -q '^s10e-inform: timer: INFORM3 0x12345670 .*already S-Boot.s normal boot$' && ! echo "$out" | grep -q CHANGED &&
	ok "timer: already normal, no CHANGED" || bad "timer: $out"

setregs 0x4e4e0000 0x12345674 0xff; echo 7 > $T/stats/success; echo 1 > $T/stats/fail
out=$($S normal resume); echo "$out" | grep -q '^s10e-inform: CHANGED since this set them at .* (timer, 3 sleeps between): resume: found INFORM3 0x12345674 SYSIP_DAT0 0x000000ff' &&
	[ "$(word 0x80c)" = 0x12345670 ] && ok "a rewrite is logged as CHANGED with the sleeps between, and undone" || bad "rewrite: $out"

setregs 0x12aa3456 0x12345674 0x0
$S normal timer > /dev/null; [ "$(word 0x808)" = 0x124e3456 ] && ok "INFORM2: only bits 16-23 set to 0x4e, the rest kept" || bad "INFORM2 $(word 0x808)"

setregs 0x4e4e0000 0x12345674 0xff; before=$(md5sum < $T/pmu)
printf 'qcom,sm8250\0' > $T/compat; out=$($S normal boot); rc=$?
[ $rc = 2 ] && [ "$(md5sum < $T/pmu)" = "$before" ] && ok "not an Exynos 9820: exit 2, nothing written" || bad "other SoC rc=$rc $out"
printf 'samsung,beyond0lte\0samsung,exynos9820\0' > $T/compat
$S normal > /dev/null 2>&1; [ $? = 2 ] && $S bogus > /dev/null 2>&1; [ $? = 2 ] && ok "usage errors: exit 2" || bad "usage"

rm -f $T/state; rm -rf $T/stats; setregs 0x4e4e0000 0x12345670 0x0
out=$($S normal boot); echo "$out" | grep -q 'boot: INFORM3 0x12345670 .*already' && python3 -I -c "import json,sys; d=json.load(open(sys.argv[1])); assert d['sleeps'] is None" $T/state &&
	ok "no suspend_stats: still works, sleeps unknown" || bad "no stats: $out"

python3 -I - "$T/pmu" <<'PY2'
import mmap, os, sys
fd = os.open(sys.argv[1], os.O_RDWR); m = mmap.mmap(fd, 0x4000); w = memoryview(m).cast("I")
w[0x860 // 4], w[0x3950 // 4], w[0x3954 // 4] = 4, 0x100, 0
w.release(); m.close()
PY2
mv "$T/regmap" "$T/regmap.away"; setregs 0x4e4e0000 0x12345674 0xff
out=$($S normal boot); echo "$out" | grep -q '^s10e-inform: boot: reset traces as found: s2mps19 PWRONSRC ? OFFSRC ?; .* CPU_INFORM0 0x00000004 (a SoC sleep armed) WAKEUP_STAT 0x00000100 WAKEUP2_STAT 0x00000000$' &&
	ok "CPU_INFORM0 4 named, WAKEUP_STAT read, no PMIC regmap: ?" || bad "traces 2: $out"
mv "$T/regmap.away" "$T/regmap"
out=$($S normal timer); ! echo "$out" | grep -q 'reset traces' && out=$($S show) && ! echo "$out" | grep -q 'reset traces' &&
	ok "the traces only at boot" || bad "traces outside boot: $out"
cp $T/pmu $T/pmu.4p; head -c 4096 $T/pmu.4p > $T/pmu
out=$($S normal boot); rc=$?; [ $rc = 0 ] && echo "$out" | grep -q 'WAKEUP_STAT ? WAKEUP2_STAT ?$' && ok "a page it cannot map: ?, the rest as before" || bad "one page rc=$rc: $out"
mv $T/pmu.4p $T/pmu
grep -q 'm\[:\]\|struct' "$S" && bad "s10e-inform has a slice or struct access" || ok "s10e-inform uses word accesses only"
echo "$pass passed, $fail failed"; [ $fail = 0 ]
