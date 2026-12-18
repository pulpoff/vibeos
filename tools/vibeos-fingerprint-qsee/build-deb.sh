#!/bin/sh
# build-deb.sh OUTDIR: vibeos-fingerprint-qsee, the system's side of a fingerprint sensor behind a QSEECOM trusted
# app (the POCO X3 NFC's Goodix side sensor), Architecture all. It puts together, around Debian's fprintd and
# libpam-fprintd, VibeOS's libfprint (patches/libfprint: the goodixqsee driver) and qsee-supplicant
# (patches/qsee-supplicant):
#
#   /usr/lib/systemd/system/fprintd.service.d/vibeos-qsee.conf   fprintd --no-timeout (one process, so one TA load,
#                                     per boot; at most ten starts per boot), after the supplicant, with
#                                     /dev/goodix_fp and the TEE devices in its device list and
#                                     GOODIX_QSEE_IDLE_POWER=off (the sensor powered only while a claim holds it)
#   /usr/lib/udev/rules.d/60-vibeos-qsee.rules   /dev/tee*, /dev/teepriv* and /dev/goodix_fp: 0600 root:root, final
#   /etc/apt/preferences.d/vibeos-fingerprint-qsee.pref   libfprint's +suryaN over Debian's (a conffile), until
#                                     vibeos-archive-keyring's vibeos-builds.pref takes it at its next release
#   /usr/lib/systemd/system/vibeos-qsee-ta-import.service, /usr/libexec/vibeos-fingerprint-qsee/ta-import
#                                     at every start, before fprintd: the TAs from the phone's own modem partition
#                                     (read-only) into /usr/lib/firmware/updates when they are not there; on a POCO
#                                     X3 only, nothing anywhere else (see ta-import)
#
# The postinst enables the import and, on a running system, applies the rules, starts the supplicant where the
# QSEECOM TEE is, runs the import and restarts a running fprintd. Purge removes the copied TAs (the ones
# /var/lib/vibeos-fingerprint-qsee/ta.sha256 lists). fprintd's own state (/var/lib/fprint) and the supplicant's
# (/var/lib/qsee-supplicant: the TA's enrolled prints) are theirs, never touched here.
set -eu
umask 022
OUT=${1:?usage: build-deb.sh OUTDIR}
# The next build's version must be above 1:0.1.8+2, the one published (2026-12-07) with an MIT copyright file: this
# package's copyright is PolyForm Noncommercial's since 2026-12-17, so the same version would be a different package.
# Give it, e.g. VERSION=1:0.2.5 build-deb.sh OUTDIR; anything not above 1:0.1.8+2 is refused.
VERSION=${VERSION:-}
dpkg --compare-versions "$VERSION" gt 1:0.1.8+2 ||
	{ echo "build-deb.sh: VERSION must be above 1:0.1.8+2 (the last version under the MIT License)" >&2; exit 1; }
MAINTAINER="pulpoff <pashkovsky@gmail.com>"
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT"
R=$(mktemp -d "${TMPDIR:-/tmp}/vibeos-fingerprint-qsee.XXXXXX")
chmod 0755 "$R"
trap 'rm -rf "$R"' EXIT
install -D -m 0644 "$here/fprintd.conf" "$R/usr/lib/systemd/system/fprintd.service.d/vibeos-qsee.conf"
install -D -m 0644 "$here/60-vibeos-qsee.rules" "$R/usr/lib/udev/rules.d/60-vibeos-qsee.rules"
install -D -m 0644 "$here/vibeos-qsee-ta-import.service" "$R/usr/lib/systemd/system/vibeos-qsee-ta-import.service"
install -D -m 0755 "$here/ta-import" "$R/usr/libexec/vibeos-fingerprint-qsee/ta-import"
install -D -m 0644 "$here/vibeos-fingerprint-qsee.pref" "$R/etc/apt/preferences.d/vibeos-fingerprint-qsee.pref"
sh -n "$R/usr/libexec/vibeos-fingerprint-qsee/ta-import"
D=$R/usr/share/doc/vibeos-fingerprint-qsee
install -d "$D"
cat > "$D/copyright" <<-EOF
	Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
	Upstream-Name: vibeos-fingerprint-qsee
	Source: https://github.com/pulpoff/vibeos (tools/vibeos-fingerprint-qsee)

	Files: *
	Copyright: 2026 pulpoff <pashkovsky@gmail.com>
	License: PolyForm-Noncommercial-1.0.0
	Comment:
	 Source-available, PolyForm Noncommercial 1.0.0 (MIT before 2026-12-10): the versions published before
	 2026-12-10 (up to 1:0.1.8+2) stay under the MIT License.

	EOF
# the licence's text, the stand-alone paragraph of VibeOS's debian/copyright
awk '/^License: PolyForm-Noncommercial-1.0.0$/ && prev == "" { p = 1 } p && /^$/ { exit } p { print } { prev = $0 }' \
	"$here/../../debian/copyright" >> "$D/copyright"
grep -q '^ ## Acceptance$' "$D/copyright" || { echo "no PolyForm text in debian/copyright" >&2; exit 1; }
cat > "$D/changelog.Debian" <<-EOF
	vibeos-fingerprint-qsee ($VERSION) unstable; urgency=medium

	  * fprintd, udev and the TA import for the POCO X3 NFC's Goodix side sensor.

	 -- $MAINTAINER  $(LC_ALL=C date -R -d @"${SOURCE_DATE_EPOCH:-$(date +%s)}")
	EOF
gzip -n -9 "$D/changelog.Debian"
install -d "$R/DEBIAN"
cat > "$R/DEBIAN/control" <<-EOF
	Package: vibeos-fingerprint-qsee
	Version: $VERSION
	Architecture: all
	Maintainer: $MAINTAINER
	Section: admin
	Priority: optional
	Depends: fprintd, libpam-fprintd, libfprint-2-2 (>= 1:1.94.100-1+surya2), qsee-supplicant (>= 0.1.1-1+vibeos1), mount, util-linux
	Homepage: https://vibeos.top
	Description: fingerprint sensor behind a QSEECOM trusted app (POCO X3 NFC)
	 fprintd as one process per boot (each process loads the sensor's trusted app
	 once), after the QSEECOM supplicant, with the sensor and TEE devices in its
	 device list and the sensor powered only while a verify or an enrolment
	 holds it; the TEE and sensor devices kept root's alone; and at every start
	 the trusted apps copied from the phone's own modem partition (read-only)
	 into /usr/lib/firmware/updates when they are not there. On a POCO X3 only:
	 on any other phone the copy does nothing.
	EOF
cat > "$R/DEBIAN/postinst" <<-'EOF'
	#!/bin/sh
	set -e
	if [ "$1" = configure ]; then
	    if command -v deb-systemd-helper > /dev/null; then
	        deb-systemd-helper unmask vibeos-qsee-ta-import.service > /dev/null || true
	        deb-systemd-helper enable vibeos-qsee-ta-import.service > /dev/null || true
	    else
	        mkdir -p /etc/systemd/system/multi-user.target.wants
	        ln -sf /usr/lib/systemd/system/vibeos-qsee-ta-import.service \
	            /etc/systemd/system/multi-user.target.wants/vibeos-qsee-ta-import.service
	    fi
	    if [ -d /run/systemd/system ]; then
	        systemctl daemon-reload || true
	        udevadm control --reload-rules 2>/dev/null || true
	        udevadm trigger --action=change --subsystem-match=tee 2>/dev/null || true
	        udevadm trigger --action=change --subsystem-match=misc --sysname-match=goodix_fp 2>/dev/null || true
	        if ls -d /sys/bus/platform/drivers/qcom_qseecom_tee/*/tee/teepriv* > /dev/null 2>&1; then
	            systemctl start qsee-supplicant.service || true
	        fi
	        systemctl start vibeos-qsee-ta-import.service || true
	        systemctl try-restart fprintd.service || true
	    fi
	fi
	exit 0
	EOF
cat > "$R/DEBIAN/postrm" <<-'EOF'
	#!/bin/sh
	set -e
	if [ "$1" = remove ] || [ "$1" = purge ]; then
	    if command -v deb-systemd-helper > /dev/null; then
	        deb-systemd-helper "$1" vibeos-qsee-ta-import.service > /dev/null || true
	    else
	        rm -f /etc/systemd/system/multi-user.target.wants/vibeos-qsee-ta-import.service
	    fi
	    if [ -d /run/systemd/system ]; then
	        systemctl daemon-reload || true
	        udevadm control --reload-rules 2>/dev/null || true
	        systemctl try-restart fprintd.service || true
	    fi
	fi
	if [ "$1" = purge ]; then
	    S=/var/lib/vibeos-fingerprint-qsee/ta.sha256
	    if [ -f "$S" ]; then
	        sed -n 's/^[0-9a-f]\{64\}  \([a-z0-9_]*\.\(mdt\|b[0-9][0-9]\)\)$/\1/p' "$S" | while read -r f; do
	            rm -f "/usr/lib/firmware/updates/$f"
	        done
	    fi
	    rm -rf /var/lib/vibeos-fingerprint-qsee
	    rmdir /usr/lib/firmware/updates 2>/dev/null || true
	fi
	exit 0
	EOF
echo /etc/apt/preferences.d/vibeos-fingerprint-qsee.pref > "$R/DEBIAN/conffiles"
chmod 0755 "$R/DEBIAN/postinst" "$R/DEBIAN/postrm"
sh -n "$R/DEBIAN/postinst"; sh -n "$R/DEBIAN/postrm"
(cd "$R" && find . -path ./DEBIAN -prune -o -path ./etc -prune -o -type f -print | sed 's|^\./||' | LC_ALL=C sort | xargs -r -d '\n' md5sum) > "$R/DEBIAN/md5sums"
VF=${VERSION#*:}
dpkg-deb --root-owner-group -Zxz -b "$R" "$OUT/vibeos-fingerprint-qsee_${VF}_all.deb" > /dev/null
echo "$OUT/vibeos-fingerprint-qsee_${VF}_all.deb"
