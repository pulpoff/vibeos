#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 pulpoff <pashkovsky@gmail.com>
#
# s10-family-test.sh [DEB [WORKDIR]]: on the desk, what vibeos-device-s10e does differently on the Galaxy S10e, S10
# and S10+, against fake devicetrees (s10e-model's S10E_DT), a fake firmware tree and vendor partition (s10e-firstboot
# with mount and umount in PATH), a fake root for the postinst's names, and exynos-cpd's model:
#   - s10e-model: the key, the udev line and the name for each compatible, the S10e for anything else
#   - 61-s10e-sensors.rules: udevadm verify, and the matrix each phone gets (the rule's lines applied as udev would,
#     IMPORT{program} run with that phone's devicetree) on a kernel that sends every phone the S10e's sensor formation
#     and on one that sends each its own and has the hub's sensor_formation attribute; both matrices rotations
#   - s10e-firstboot: the S10e's ext4 vendor as before; the S10's EROFS; no "no audio" claim while the firmware is all
#     there; what is missing named when it is not; a missing file copied; the S10's one-time comparison
#   - the postinst: the S10's and S10+'s names on a new install and over an S10 test zip's S10e names; the S10e's and a
#     name the user gave left alone
#   - exynos-cpd: the model for AT+CGMM and ATI
#   - with DEB: s10e-inform and its units are the repository's, enabled, started by the postinst; inform-test.sh on it
# Without DEB the repository's files (image/s10e, image/build-device.sh's postinst lines); with DEB (a built
# vibeos-device-s10e) that package's, which must also be the repository's. Prints one line per check and "all passed"
# or the failures; exit 0 when all passed. Needs udevadm (systemd 254 or later) and python3.
set -u
H=$(cd "$(dirname "$0")/.." && pwd)
DEB=${1:-}
T=${2:-$(mktemp -d)}
rm -rf "$T/pkg" "$T/dt" "$T/f"; mkdir -p "$T/dt" "$T/f/bin"
fails=0
check() {
	what=$1; shift
	if "$@"; then echo "ok   $what"; else echo "FAIL $what"; fails=$((fails + 1)); fi
}

# the files under test: the package's, or the repository's
if [ -n "$DEB" ]; then
	dpkg-deb -R "$DEB" "$T/pkg" || exit 2
	MODEL=$T/pkg/usr/local/sbin/s10e-model FB=$T/pkg/usr/local/sbin/s10e-firstboot
	RULES=$T/pkg/etc/udev/rules.d/61-s10e-sensors.rules CPD=$T/pkg/usr/local/sbin/exynos-cpd PI=$T/pkg/DEBIAN/postinst
	check "the package's s10e-model, s10e-firstboot and rule are the repository's" \
		sh -c "cmp -s '$MODEL' '$H/s10e/s10e-model' && cmp -s '$FB' '$H/s10e/s10e-firstboot' && cmp -s '$RULES' '$H/s10e/61-s10e-sensors.rules'"
	check "s10e-model and s10e-firstboot executable" test -x "$MODEL" -a -x "$FB"
	check "exynos-cpd has the model patch" grep -q '^MODEL = phone_model()$' "$CPD"
else
	MODEL=$H/s10e/s10e-model FB=$H/s10e/s10e-firstboot RULES=$H/s10e/61-s10e-sensors.rules PI=
	CPD=$T/exynos-cpd
	# the stage's exynos-cpd is not in the repository: the patch's new lines, as a module (the rest is not used here)
	sed -n 's/^+//p' "$H/s10e/exynos-cpd-model.diff" | sed '/^++ /d' | sed -n '/^def phone_model/,/^MODEL = /p' > "$CPD"
	sed -i '1i import os' "$CPD"
fi

# fake devicetrees: the three phones, one with another compatible, one with none
dt() { mkdir -p "$T/dt/$1"; [ -z "$2" ] || printf '%s\0samsung,exynos9820\0' "$2" > "$T/dt/$1/compatible"; }
dt s10e samsung,beyond0lte; dt s10 samsung,beyond1lte; dt s10plus samsung,beyond2lte; dt other samsung,beyondx; dt none ""
m() { S10E_DT=$T/dt/$1 sh "$MODEL" ${2:-}; }
check "s10e-model: S10e, S10, S10+" test "$(m s10e) $(m s10) $(m s10plus)" = "s10e s10 s10plus"
check "s10e-model: another compatible and no devicetree are the S10e" test "$(m other) $(m none)" = "s10e s10e"
check "s10e-model udev" test "$(m s10 udev)" = "S10E_MODEL=s10"
check "s10e-model name" test "$(m s10e name)|$(m s10 name)|$(m s10plus name)" = "Galaxy S10e|Galaxy S10|Galaxy S10+"
check "s10e-model: a wrong argument is refused" sh -c "! S10E_DT=$T/dt/s10 sh '$MODEL' x 2>/dev/null"

# the rule: syntax, then its accelerometer lines applied in order for each phone
check "61-s10e-sensors.rules: udevadm verify" sh -c "udevadm verify '$RULES' > /dev/null 2>&1"
# matrix PHONE [own]: own, a kernel that sends the phone its own sensor formation (the hub, the IIO device's parent,
# has sensor_formation: 4 4 7 on the S10 and S10+, 7 7 7 on the S10e); without, an older one (no such attribute)
matrix() {
	python3 -I - "$RULES" "$MODEL" "$T/dt/$1" "${2:-}" <<'EOF'
import fnmatch, os, re, subprocess, sys
rules, model, dt, own = sys.argv[1:]
env, attrs = {'SUBSYSTEM': 'iio'}, {'name': 'bcm4775-accel'}
parent = {'sensor_formation': '4 4 7'} if own else {}
for line in open(rules):
    line = line.strip()
    if not line or line.startswith('#'):
        continue
    ok = True
    for k, op, v in re.findall(r'([A-Z]+(?:\{[^}]*\})?)\s*(==|!=|=)\s*"([^"]*)"', line):
        if op != '==':
            continue
        if k == 'SUBSYSTEM':
            have = env['SUBSYSTEM']
        elif k.startswith('ATTR{'):
            have = attrs.get(k[5:-1], '')
        elif k.startswith('ATTRS{'):
            # the device or a parent: the IIO device has no such attribute, the hub may
            have = parent.get(k[6:-1], attrs.get(k[6:-1], ''))
        elif k.startswith('ENV{'):
            have = env.get(k[4:-1], '')
        else:
            raise SystemExit('a match the test does not know: ' + k)
        if not any(fnmatch.fnmatchcase(have, a) for a in v.split('|')):
            ok = False
    if not ok:
        continue
    for k, op, v in re.findall(r'([A-Z]+(?:\{[^}]*\})?)\s*(==|!=|=)\s*"([^"]*)"', line):
        if op != '=':
            continue
        if k.startswith('ENV{'):
            env[k[4:-1]] = v
        elif k == 'IMPORT{program}':
            prog = v.split()
            assert prog[0] == '/usr/local/sbin/s10e-model', prog
            out = subprocess.run(['sh', model] + prog[1:], env={'S10E_DT': dt, 'PATH': os.environ['PATH']},
                                 capture_output=True, text=True).stdout
            for l in out.splitlines():
                a, _, b = l.partition('=')
                env[a] = b
        else:
            raise SystemExit('an assignment the test does not know: ' + k)
print(env.get('ACCEL_MOUNT_MATRIX', 'none'))
EOF
}
S10E_MX="-1, 0, 0; 0, -1, 0; 0, 0, 1"
check "the S10e's matrix as before" test "$(matrix s10e)" = "$S10E_MX"
check "no devicetree: the S10e's matrix" test "$(matrix none)" = "$S10E_MX"
S10_MX=$(matrix s10)
check "the S10's matrix is not the S10e's" test "$S10_MX" != "$S10E_MX" -a "$S10_MX" != none
check "the S10+ gets the S10's matrix" test "$(matrix s10plus)" = "$S10_MX"
check "one line sets the S10's and S10+'s matrix" test "$(grep -c 'ENV{S10E_MODEL}=="s10|s10plus", ENV{ACCEL_MOUNT_MATRIX}=' "$RULES")" = 1
# a kernel that sends each phone its own formation: the hub gives all three the S10e's axes
check "own formation: the S10e's matrix as before" test "$(matrix s10e own)" = "$S10E_MX"
check "own formation: the S10 gets the S10e's matrix" test "$(matrix s10 own)" = "$S10E_MX"
check "own formation: the S10+ gets the S10e's matrix" test "$(matrix s10plus own)" = "$S10E_MX"
check "own formation: no devicetree, the S10e's matrix" test "$(matrix none own)" = "$S10E_MX"
rot() {
	python3 -I -c '
import sys
m = [[int(x) for x in r.split(",")] for r in sys.argv[1].split(";")]
t = [[m[j][i] for j in range(3)] for i in range(3)]
ident = all(sum(m[i][k] * t[k][j] for k in range(3)) == (i == j) for i in range(3) for j in range(3))
det = (m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
       + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]))
sys.exit(0 if ident and det == 1 else 1)' "$1"
}
check "the S10e's matrix is a rotation (orthonormal, determinant 1)" rot "$S10E_MX"
check "the S10's matrix is a rotation (orthonormal, determinant 1)" rot "$S10_MX"

# s10e-firstboot: fake mount and umount; FAKE_FS is the vendor partition's file system, FAKE_VENDOR its files
cat > "$T/f/bin/mount" <<'EOF'
#!/bin/sh
t=; while [ $# -gt 2 ]; do case $1 in -t) t=$2; shift ;; esac; shift; done
echo "mount $t" >> "$FAKE_LOG"
[ "$t" = "$FAKE_FS" ] || { echo "mount: wrong fs type" >&2; exit 32; }
cp -r "$FAKE_VENDOR/." "$2/"
EOF
cat > "$T/f/bin/umount" <<'EOF'
#!/bin/sh
rm -rf "${1:?}"/*
EOF
chmod 755 "$T/f/bin/mount" "$T/f/bin/umount"
FWLIST="brcm/bcm4375B1_semco.hcd brcm/brcmfmac4375b1-pcie.bin brcm/brcmfmac4375b1-pcie.clm_blob brcm/nvram.txt_CS01_semco_b1
	AP_AUDIO_SLSI.bin calliope_sram.bin calliope_dram.bin s5p-mfc-v13.fw"
# fb CASE FS PHONE [missing-file]: a run with the firmware the package has (less one), on that phone
fb() {
	c=$T/fb/$1; rm -rf "$c"; mkdir -p "$c/fw/brcm" "$c/v" "$c/vendor/firmware" "$c/cp" "$c/st"
	for f in $FWLIST; do [ "$f" = "${4:-}" ] || echo "package $f" > "$c/fw/$f"; done
	echo "the vendor's own nvram" > "$c/vendor/firmware/nvram.txt_CS01_semco_b1"
	echo "package brcm/bcm4375B1_semco.hcd" > "$c/vendor/firmware/bcm4375B1_semco.hcd"
	echo "vendor AP" > "$c/vendor/firmware/AP_AUDIO_SLSI.bin"
	echo "vendor mfc" > "$c/vendor/firmware/mfc_fw.bin"
	: > "$c/mount.log"
	PATH=$T/f/bin:$PATH FAKE_LOG=$c/mount.log FAKE_FS=$2 FAKE_VENDOR=$c/vendor FW=$c/fw CP=$c/cp ST=$c/st V=$c/v VD=/dev/null \
		NOREBOOT=1 S10E_MODEL_CMD="env S10E_DT=$T/dt/$3 sh $MODEL" sh "$FB" > "$c/out" 2>&1
}
fb s10e ext4 s10e
check "S10e: ext4 first, nothing else tried" test "$(cat "$T/fb/s10e/mount.log")" = "mount ext4"
check "S10e: nothing copied, no reboot, no vendor line" sh -c "! grep -q -e rebooting -e 'cannot mount' -e 'vendor partition' '$T/fb/s10e/out'"
check "S10e: no comparison mark" test ! -e "$T/fb/s10e/st/vendor-compared"
fb s10 erofs s10
check "S10: ext4, then EROFS" test "$(tr '\n' ' ' < "$T/fb/s10/mount.log")" = "mount ext4 mount erofs "
check "S10: no 'no audio' claim, no 'cannot mount'" sh -c "! grep -q -e 'no audio' -e 'cannot mount' '$T/fb/s10/out'"
check "S10: the comparison names the vendor's nvram that differs, and only it" \
	grep -q "s10: the vendor partition's bcm4375B1_semco.hcd nvram.txt_CS01_semco_b1; differing from this package's (the S10e's): nvram.txt_CS01_semco_b1$" "$T/fb/s10/out"
check "S10: the comparison is made once" sh -c "test -e '$T/fb/s10/st/vendor-compared'"
check "S10: the package's firmware kept" grep -q '^package AP_AUDIO_SLSI.bin$' "$T/fb/s10/fw/AP_AUDIO_SLSI.bin"
check "S10: nothing copied, no reboot" sh -c "! grep -q rebooting '$T/fb/s10/out'"
fb s10b erofs s10; mkdir -p "$T/fb/s10b/st"; : > "$T/fb/s10b/st/vendor-compared"
PATH=$T/f/bin:$PATH FAKE_LOG=$T/fb/s10b/mount.log FAKE_FS=erofs FAKE_VENDOR=$T/fb/s10b/vendor FW=$T/fb/s10b/fw CP=$T/fb/s10b/cp \
	ST=$T/fb/s10b/st V=$T/fb/s10b/v VD=/dev/null NOREBOOT=1 S10E_MODEL_CMD="env S10E_DT=$T/dt/s10 sh $MODEL" sh "$FB" > "$T/fb/s10b/out2" 2>&1
check "S10: no comparison at the next boot" sh -c "! grep -q differing '$T/fb/s10b/out2'"
fb nomount none s10
check "no vendor mount, firmware all there: says nothing is needed" grep -q 'the firmware is in place: nothing needed from it' "$T/fb/nomount/out"
check "no vendor mount, firmware all there: no 'no audio' claim" sh -c "! grep -q 'no audio' '$T/fb/nomount/out'"
fb nomount2 none s10e s5p-mfc-v13.fw
check "no vendor mount, a file missing: it is named" grep -q 'cannot mount the vendor partition, and this firmware is missing: s5p-mfc-v13.fw$' "$T/fb/nomount2/out"
fb copy erofs s10 s5p-mfc-v13.fw
check "a missing file comes from the vendor, and a reboot follows" sh -c "grep -q '^vendor mfc$' '$T/fb/copy/fw/s5p-mfc-v13.fw' && grep -q 'rebooting once' '$T/fb/copy/out'"
check "s10e-firstboot parses" sh -n "$FB"

# the postinst's names: its first lines (the generic name) and the S10e's own block, on a fake root
names() {
	# names CASE PHONE HOSTNAME [MACHINE-INFO]: the root before; prints hostname|machine-info's names|hosts line
	r=$T/root/$1; rm -rf "$r"; mkdir -p "$r/etc" "$r/usr/share/vibeos-device"
	echo s10e > "$r/usr/share/vibeos-device/hostname"
	printf 'PRETTY_HOSTNAME="Galaxy S10e"\nCHASSIS=handset\nHARDWARE_VENDOR=Samsung\nHARDWARE_MODEL="Galaxy S10e"\n' > "$r/usr/share/vibeos-device/machine-info"
	echo "$3" > "$r/etc/hostname"; printf '127.0.0.1\tlocalhost\n127.0.1.1\t%s\n' "$3" > "$r/etc/hosts"
	case ${4:-} in
	s10e) cp "$r/usr/share/vibeos-device/machine-info" "$r/etc/machine-info" ;;
	user) printf 'PRETTY_HOSTNAME="My phone"\n' > "$r/etc/machine-info" ;;
	esac
	# the lines under test, their paths moved into the fake root and s10e-model to this phone's devicetree
	{ echo 'set -e'; cat "$T/names.sh"; } | sed -e "s|/usr/local/sbin/s10e-model|env S10E_DT=$T/dt/$2 sh $MODEL|g" \
		-e "s| /etc/| $r/etc/|g" -e "s|/usr/share/vibeos-device/|$r/usr/share/vibeos-device/|g" > "$r.sh"
	sh "$r.sh" || echo "the lines failed"
	echo "$(cat "$r/etc/hostname")|$(sed -n 's/^PRETTY_HOSTNAME=//p;s/^HARDWARE_MODEL=//p' "$r/etc/machine-info" 2>/dev/null | tr '\n' ' ')|$(sed -n 's/^127\.0\.1\.1\t//p' "$r/etc/hosts")"
}
if [ -n "$PI" ]; then
	# the package's: the generic block and the S10 one, from its postinst
	sed -n '/^	# the device.s name, while the system image.s generic one is set$/,/^	fi$/p' "$PI" > "$T/names.sh"
	sed -n '/^	m=\$(\/usr\/local\/sbin\/s10e-model/,/^	fi$/p' "$PI" >> "$T/names.sh"
	cat > "$T/blk.py" <<'EOF'
import re, sys
pi, bd = open(sys.argv[1]).read(), open(sys.argv[2]).read()
blk = re.search(r"POSTINST_SH=\$POSTINST_SH'\n(\tm=\$\(/usr/local/sbin/s10e-model.*?\n\tfi)'\n", bd, re.S).group(1)
sys.exit(0 if blk + '\n' in pi else 1)
EOF
	check "the postinst's S10 lines are build-device.sh's" python3 -I "$T/blk.py" "$PI" "$H/build-device.sh"
else
	# the repository's: the generic block as build-device.sh writes it, and the S10 one from its POSTINST_SH
	python3 -I - "$H/build-device.sh" > "$T/names.sh" <<'EOF'
import re, sys
bd = open(sys.argv[1]).read()
gen = re.search(r'\n(\t# the device\'s name, while the system image\'s generic one is set\n.*?\n\tfi)\n', bd, re.S).group(1)
gen = gen.replace('\\$', '$')	# (an unquoted here-document there)
print(gen)
print(re.search(r"POSTINST_SH=\$POSTINST_SH'\n(\tm=\$\(/usr/local/sbin/s10e-model.*?\n\tfi)'\n", bd, re.S).group(1))
EOF
fi
check "a new S10: s10, Galaxy S10" test "$(names new10 s10 vibeos)" = 's10|"Galaxy S10" "Galaxy S10" |s10'
check "a new S10+: s10plus, Galaxy S10+" test "$(names new10p s10plus vibeos)" = 's10plus|"Galaxy S10+" "Galaxy S10+" |s10plus'
check "a new S10e: s10e, Galaxy S10e (as before)" test "$(names new10e s10e vibeos)" = 's10e|"Galaxy S10e" "Galaxy S10e" |s10e'
check "an S10 the test zip named s10e: s10, Galaxy S10" test "$(names was10 s10 s10e s10e)" = 's10|"Galaxy S10" "Galaxy S10" |s10'
check "an S10 the user named: left alone" test "$(names user10 s10 s10e user)" = 's10e|"My phone" |s10e'
check "an S10 with its own host name: left alone" test "$(names host10 s10 myphone s10e)" = 'myphone|"Galaxy S10e" "Galaxy S10e" |myphone'
check "an S10e installed before: left alone" test "$(names old10e s10e s10e s10e)" = 's10e|"Galaxy S10e" "Galaxy S10e" |s10e'
check "no devicetree (the desk's chroot): the S10e's" test "$(names chroot none vibeos)" = 's10e|"Galaxy S10e" "Galaxy S10e" |s10e'

# exynos-cpd's model
cpd() {
	python3 -I - "$CPD" "$T/dt/$1" <<'EOF'
import importlib.machinery, importlib.util, sys
loader = importlib.machinery.SourceFileLoader('cpd', sys.argv[1])
spec = importlib.util.spec_from_loader('cpd', loader)
mod = importlib.util.module_from_spec(spec)
loader.exec_module(mod)
print(mod.phone_model(sys.argv[2]))
EOF
}
check "exynos-cpd: SM-G970F, SM-G973F, SM-G975F; the S10e's for anything else" \
	test "$(cpd s10e) $(cpd s10) $(cpd s10plus) $(cpd other) $(cpd none)" = "SM-G970F SM-G973F SM-G975F SM-G970F SM-G970F"
if [ -n "$DEB" ]; then
	check "exynos-cpd: ATI gives MODEL" grep -qF "Samsung %s (Exynos 9820 CP)" "$CPD"
	check "exynos-cpd: AT+CGMM gives MODEL" grep -qx "            info(MODEL)" "$CPD"
	check "exynos-cpd: SM-G970F only in phone_model" test "$(grep -c SM-G970F "$CPD")" = 1
	# the crash-restart fix: the repository's files, enabled as the other units, started by the postinst; its own test
	for f in usr/local/sbin/s10e-inform etc/systemd/system/s10e-inform.service etc/systemd/system/s10e-inform-check.service \
		etc/systemd/system/s10e-inform-check.timer; do
		check "the package's /$f is the repository's" cmp -s "$T/pkg/$f" "$H/s10e/${f##*/}"
	done
	check "s10e-inform enabled (sysinit.target.wants, timers.target.wants)" test \
		"$(readlink "$T/pkg/etc/systemd/system/sysinit.target.wants/s10e-inform.service") $(readlink "$T/pkg/etc/systemd/system/timers.target.wants/s10e-inform-check.timer")" = \
		"/etc/systemd/system/s10e-inform.service /etc/systemd/system/s10e-inform-check.timer"
	check "the postinst starts s10e-inform and its timer" grep -q 'systemctl start s10e-inform.service s10e-inform-check.timer' "$PI"
	check "inform-test.sh on the package's s10e-inform" sh -c "bash '$H/test/inform-test.sh' '$T/pkg/usr/local/sbin/s10e-inform' > '$T/inform-test.out' 2>&1"
fi

echo
[ $fails = 0 ] && { echo "all passed ($T)"; exit 0; }
echo "$fails failed ($T)"; exit 1
