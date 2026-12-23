#!/bin/sh
# test-builds-pin.sh: the WebKitGTK pin (vibeos-builds.pref) and vibeos-unhold-builds, against apt's own resolver
# (apt-get -s in a made-up root: nothing installed) and dpkg-query over a made-up status. Two repositories: "Debian"
# with WebKitGTK 2.54.2-2, 2.54.3-1 and NEOV's Debian version, and the VibeOS archive with 2.54.3-1+neo6 and NEOV
# (default 2.54.5-1+neo6). The pin is at Debian's own priority (500), so the higher version wins, in three steps:
# the archive on Debian's newest (1: ours is newer, so ours, from Debian's version or an older +neo); then Debian
# uploads NEWER (2: Debian's newer, so Debian's, from NEOV or an older +neo; 3: never a downgrade, Debian's NEWER
# installed stays); then the archive rebases on NEWER (ours again). The same step 2 with the pin at 1001 (up to
# 0.2.4: held below Debian, and back down from Debian's) and at 990 (still held below) shows why 500. A phone of
# 0.1.6 holds +neo1, a hand-installed one +neo3 or +neo4: held, the upgrade keeps them; with the hold lifted the
# archive's build comes. And the two updates of a 0.1.6 phone (G4's case): the first, with no pin yet, keeps its held
# build; vibeos-archive-keyring 1:0.1.7 then brings the pin and its postinst lifts the hold; the second brings NEOV.
# vibeos-unhold-builds lifts a hold only on a +neo version and only on the packages the file names, waits for dpkg's
# lock, and does nothing without the file. apt-mark is a stand-in here (the real one writes the machine's own dpkg
# selections); dpkg-query is the real one, on the made-up status. Then ModemManager's pin (1001), the same way:
# "Debian" with 1.24.2-2 and a newer 1.24.2-3, the archive with 1.24.2-2+surya11; the S10e's three held at different
# builds (modemmanager's trial +surya11~t1, libmm-glib0 and the typelib at +surya3) and an image's held at +surya3
# move together once unheld; Debian's version, not held, and Debian's newer one move to the archive's build (one
# ModemManager everywhere); a hold on Debian's own version stays. Needs apt-get, apt-ftparchive and dpkg-query; no
# root, no network.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
PREF=$here/vibeos-builds.pref
UNHOLD=$here/vibeos-unhold-builds
t=$(mktemp -d "${TMPDIR:-/tmp}/builds-pin.XXXXXX")
trap 'rm -rf "$t"' EXIT
fail=0
ok() { echo "ok: $*"; }
bad() { echo "FAIL: $*"; fail=$((fail + 1)); }

LIBS="libwebkitgtk-6.0-4 libjavascriptcoregtk-6.0-1"
NEOV=${NEOV:-2.54.5-1+neo6}
BASE=${NEOV%+neo*}
# NEWER: Debian's next upload after BASE (2.54.5-1: 2.54.6-1)
NEWER=$(echo "$BASE" | awk -F- '{ n = split($1, v, "."); v[n]++; s = v[1]; for (i = 2; i <= n; i++) s = s "." v[i]; print s "-1" }')
OLDNEO=2.54.3-1+neo6
dpkg --compare-versions "$OLDNEO" lt "$NEOV" || { echo "NEOV $NEOV: not newer than $OLDNEO" >&2; exit 1; }
echo "archive: $OLDNEO $NEOV, then $NEWER+neo6; Debian: $(echo 2.54.2-2 2.54.3-1 $BASE | tr ' ' '\n' | sort -u | tr '\n' ' ')then $NEWER"
# repo NAME VERSION...: a flat repository with both libraries at each version (no files: apt-get -s needs none);
# called again, it adds the versions
repo() {
	r=$t/repo-$1; shift; mkdir -p "$r"
	for v; do for p in $LIBS; do
		printf 'Package: %s\nVersion: %s\nArchitecture: arm64\nMaintainer: t <t@example.org>\nFilename: ./%s_%s_arm64.deb\nSize: 1\nSHA256: %s\nDescription: t\n\n' \
			"$p" "$v" "$p" "$v" 0000000000000000000000000000000000000000000000000000000000000000 >> "$r/Packages"
	done; done
	(cd "$r" && apt-ftparchive release . > Release)
}
repo debian $(echo 2.54.2-2 2.54.3-1 $BASE | tr ' ' '\n' | sort -u)
repo vibeos "$OLDNEO" "$NEOV"
mkdir -p "$t/lists/partial"
printf 'deb [trusted=yes] file:%s ./\ndeb [trusted=yes] file:%s ./\n' "$t/repo-debian" "$t/repo-vibeos" > "$t/sources.list"

# root NAME STATE VERSION [pin|PREF]: a made-up root whose status has both libraries at VERSION, STATE "hold" or
# "install"; "pin" puts vibeos-builds.pref in it, a path that file instead
root() {
	d=$t/root-$1; mkdir -p "$d/prefs" "$d/empty" "$d/cache/archives/partial" "$d/admin/updates" "$d/admin/info"
	: > "$d/admin/status"
	for p in $LIBS; do
		printf 'Package: %s\nStatus: %s ok installed\nPriority: optional\nSection: libs\nArchitecture: arm64\nMaintainer: t <t@example.org>\nVersion: %s\nDescription: t\n\n' \
			"$p" "$2" "$3" >> "$d/admin/status"
	done
	case ${4:-} in "") ;; pin) cp "$PREF" "$d/prefs/vibeos-builds.pref" ;; *) cp "$4" "$d/prefs/vibeos-builds.pref" ;; esac
	cat > "$d/apt.conf" <<-A
	Dir "$d/"; Dir::State "$d/"; Dir::State::lists "$t/lists/"; Dir::State::status "$d/admin/status";
	Dir::State::extended_states "$d/extended_states"; Dir::Cache "$d/cache/"; Dir::Etc "$d/";
	Dir::Etc::sourcelist "$t/sources.list"; Dir::Etc::sourceparts "$d/empty"; Dir::Etc::preferences "$d/empty/none";
	Dir::Etc::preferencesparts "$d/prefs"; Dir::Etc::parts "$d/empty"; Dir::Log "$d/";
	APT::Architecture "arm64"; APT::Architectures { "arm64"; }; Acquire::Languages "none"; Debug::NoLocking "true";
	A
}
# lists NAME: apt-get update through root NAME (the lists are shared: every root sees the repositories as they are now)
lists() { APT_CONFIG=$t/root-$1/apt.conf apt-get -q update > "$t/update.log" 2>&1 || { cat "$t/update.log"; exit 1; }; }
# upgrade NAME: what apt-get -s full-upgrade installs, "PACKAGE VERSION" per line, sorted
upgrade() {
	APT_CONFIG=$t/root-$1/apt.conf apt-get -s -q full-upgrade 2> "$t/root-$1/err" > "$t/root-$1/out" || { bad "$1: apt-get exit $?"; cat "$t/root-$1/err"; }
	sed -n 's/^Inst \([^ ]*\) \[[^]]*\] (\([^ ]*\) .*/\1 \2/p' "$t/root-$1/out" | sort | tr '\n' ';'
}
want() { [ "$2" = "$3" ] && ok "$1: $3" || bad "$1: got '$2', want '$3'"; }
# set VERSION: both libraries at VERSION, as upgrade () prints them
set_() { echo "libjavascriptcoregtk-6.0-1 $1;libwebkitgtk-6.0-4 $1;"; }
NEO6=$(set_ "$NEOV")
# pinned PRIORITY: vibeos-builds.pref with the WebKitGTK stanza at PRIORITY (the counter-examples)
pinned() {
	awk -v p="$1" '/^Package: libwebkitgtk-6.0-4 / { w = 1 } w && /^Pin-Priority:/ { $0 = "Pin-Priority: " p; w = 0 } { print }' \
		"$PREF" > "$t/pref-$1"; echo "$t/pref-$1"; }

root lists install 2.54.2-2+neo4 pin
lists lists

# the pin itself: apt reads the file without a complaint, and gives the archive's builds Debian's own 500
APT_CONFIG=$t/root-lists/apt.conf apt-cache policy libwebkitgtk-6.0-4 > "$t/policy" 2> "$t/policy.err"
[ ! -s "$t/policy.err" ] && ok "apt reads vibeos-builds.pref without a warning" || { bad "apt warns about the pin:"; cat "$t/policy.err"; }
grep -A1 -F " $NEOV 500" "$t/policy" > /dev/null && ok "$NEOV at 500" || { bad "$NEOV is not at 500:"; cat "$t/policy"; }
grep -A1 -F " $BASE 500" "$t/policy" > /dev/null && ok "Debian's $BASE at 500" || { bad "Debian's $BASE is not at 500"; cat "$t/policy"; }

# 1. the archive on Debian's newest version: ours is newer, so ours
root debian-same install "$BASE" pin
want "1. Debian's $BASE installed: ours, the newer" "$(upgrade debian-same)" "$NEO6"
root debian-old install 2.54.2-2 pin
want "1. Debian's 2.54.2-2 installed: ours" "$(upgrade debian-old)" "$NEO6"
root old-neo install "$OLDNEO" pin
want "1. $OLDNEO installed: ours" "$(upgrade old-neo)" "$NEO6"
root free-neo4 install 2.54.2-2+neo4 pin
want "1. +neo4 not held: ours" "$(upgrade free-neo4)" "$NEO6"
root neo6 install "$NEOV" pin
want "1. $NEOV installed: nothing (no loop)" "$(upgrade neo6)" ""
root held-neo1 hold 2.54.2-2+neo1 pin
want "0.1.6 image, +neo1 held, with the pin" "$(upgrade held-neo1)" ""
root held-neo3 hold 2.54.2-2+neo3 pin
want "hand install, +neo3 held, with the pin" "$(upgrade held-neo3)" ""
root held-neo4 hold 2.54.2-2+neo4 pin
want "hand install, +neo4 held, with the pin" "$(upgrade held-neo4)" ""

# 2. and 3. Debian uploads NEWER, the archive has not rebased yet
repo debian "$NEWER"
root lists-newer install "$NEOV" pin
lists lists-newer
APT_CONFIG=$t/root-lists-newer/apt.conf apt-cache policy libwebkitgtk-6.0-4 > "$t/policy-newer"
grep -q "^  Candidate: $NEWER\$" "$t/policy-newer" && ok "apt policy, $NEOV installed: Candidate $NEWER" ||
	{ bad "apt policy, $NEOV installed: the candidate is not $NEWER:"; cat "$t/policy-newer"; }
root b-neo6 install "$NEOV" pin
want "2. $NEOV installed, Debian's $NEWER: Debian's" "$(upgrade b-neo6)" "$(set_ "$NEWER")"
root b-old-neo install "$OLDNEO" pin
want "2. $OLDNEO installed, Debian's $NEWER: Debian's" "$(upgrade b-old-neo)" "$(set_ "$NEWER")"
root b-debian install "$BASE" pin
want "2. Debian's $BASE installed: Debian's $NEWER" "$(upgrade b-debian)" "$(set_ "$NEWER")"
root b-newer install "$NEWER" pin
want "3. Debian's $NEWER installed: nothing (never down to $NEOV)" "$(upgrade b-newer)" ""
# the same with the pin at 1001 (up to 0.2.4) and at 990: why 500
root b1001-neo6 install "$NEOV" "$(pinned 1001)"
want "at 1001, $NEOV installed: held below Debian's $NEWER (why not 1001)" "$(upgrade b1001-neo6)" ""
root b1001-newer install "$NEWER" "$(pinned 1001)"
want "at 1001, Debian's $NEWER installed: back down to $NEOV (why not 1001)" "$(upgrade b1001-newer)" "$NEO6"
root b990-neo6 install "$NEOV" "$(pinned 990)"
want "at 990, $NEOV installed: still held below Debian's $NEWER (why not 990)" "$(upgrade b990-neo6)" ""
root b990-debian install "$BASE" "$(pinned 990)"
want "at 990, Debian's $BASE installed: $NEOV, not Debian's $NEWER (why not 990)" "$(upgrade b990-debian)" "$NEO6"

# then the archive rebases on NEWER: ours again, from Debian's NEWER too
repo vibeos "$NEWER+neo6"
root lists-rebased install "$NEWER" pin
lists lists-rebased
root c-newer install "$NEWER" pin
want "1. after the rebase, Debian's $NEWER installed: $NEWER+neo6" "$(upgrade c-newer)" "$(set_ "$NEWER+neo6")"
root c-neo6 install "$NEOV" pin
want "1. after the rebase, $NEOV installed: $NEWER+neo6" "$(upgrade c-neo6)" "$(set_ "$NEWER+neo6")"

# back to the archive on Debian's newest for the holds below
printf '' > "$t/repo-vibeos/Packages"; printf '' > "$t/repo-debian/Packages"
repo debian $(echo 2.54.2-2 2.54.3-1 $BASE | tr ' ' '\n' | sort -u)
repo vibeos "$OLDNEO" "$NEOV"
lists lists

# vibeos-unhold-builds, with the real dpkg-query on a made-up status and an apt-mark that records what it is asked and
# turns "hold" into "install" in that status (after LOCKED failures: dpkg's lock)
mkdir -p "$t/bin"
cat > "$t/bin/dpkg-query" <<-'S'
#!/bin/sh
exec /usr/bin/dpkg-query --admindir="$ADMIN" "$@"
S
cat > "$t/bin/apt-mark" <<-'S'
#!/bin/sh
n=$(cat "$ADMIN/locked" 2>/dev/null || echo 0)
[ "$n" -le 0 ] || { echo $((n - 1)) > "$ADMIN/locked"; echo "E: Could not get lock" >&2; exit 100; }
echo "$*" >> "$ADMIN/apt-mark.log"
[ "$1" = unhold ] || exit 1; shift
for p; do
	awk -v p="$p" '/^Package: /{c = ($2 == p)} c && /^Status: hold /{sub(/^Status: hold /, "Status: install ")} {print}' \
		"$ADMIN/status" > "$ADMIN/status.new" && mv "$ADMIN/status.new" "$ADMIN/status"
done
S
chmod 755 "$t/bin/dpkg-query" "$t/bin/apt-mark"
# unhold NAME [env...]: runs vibeos-unhold-builds on root NAME's status; its output in root-NAME/unhold.out
unhold() {
	n=$1; shift
	env PATH="$t/bin:$PATH" ADMIN="$t/root-$n/admin" VIBEOS_BUILDS_PREF="$t/root-$n/prefs/vibeos-builds.pref" \
		VIBEOS_UNHOLD_WAIT=0 "$@" sh "$UNHOLD" > "$t/root-$n/unhold.out" 2>&1 && echo 0 > "$t/root-$n/unhold.rc" ||
		echo $? > "$t/root-$n/unhold.rc"
}
marks() { cat "$t/root-$1/admin/apt-mark.log" 2>/dev/null | tr '\n' ';'; }

unhold held-neo4
want "unhold +neo4: exit" "$(cat "$t/root-held-neo4/unhold.rc")" 0
want "unhold +neo4: apt-mark" "$(marks held-neo4)" "unhold libwebkitgtk-6.0-4 libjavascriptcoregtk-6.0-1;"
want "held +neo4, unheld by it, with the pin: the upgrade" "$(upgrade held-neo4)" "$NEO6"
unhold held-neo3
want "unhold +neo3: apt-mark" "$(marks held-neo3)" "unhold libwebkitgtk-6.0-4 libjavascriptcoregtk-6.0-1;"
want "held +neo3, unheld by it, with the pin: the upgrade" "$(upgrade held-neo3)" "$NEO6"
# a 0.1.6 phone's two updates: no pin yet, +neo3 (or +neo1, +neo4) held; the first update keeps it; then what
# vibeos-archive-keyring 1:0.1.7 does (its conffile, the pin; its postinst, vibeos-unhold-builds); the second update
for v in 1 3 4; do
	root two-neo$v hold 2.54.2-2+neo$v
	want "+neo$v held, update 1 (no pin yet)" "$(upgrade two-neo$v)" ""
	cp "$PREF" "$t/root-two-neo$v/prefs/vibeos-builds.pref"
	unhold two-neo$v
	want "+neo$v: the keyring's postinst lifts the hold" "$(marks two-neo$v)" "unhold libwebkitgtk-6.0-4 libjavascriptcoregtk-6.0-1;"
	want "+neo$v, update 2: $NEOV" "$(upgrade two-neo$v)" "$NEO6"
done
echo 2 > "$t/root-held-neo1/admin/locked"
unhold held-neo1
want "unhold +neo1 after 2 locked tries: exit" "$(cat "$t/root-held-neo1/unhold.rc")" 0
want "held +neo1, unheld after the lock, with the pin: the upgrade" "$(upgrade held-neo1)" "$NEO6"
grep -q 'no longer held' "$t/root-held-neo1/unhold.out" && ok "it says what it unheld" || bad "no message: $(cat "$t/root-held-neo1/unhold.out")"
root locked hold 2.54.2-2+neo4 pin; echo 9 > "$t/root-locked/admin/locked"
unhold locked VIBEOS_UNHOLD_TRIES=3
want "dpkg locked throughout: exit" "$(cat "$t/root-locked/unhold.rc")" 1
want "dpkg locked throughout: still held" "$(upgrade locked)" ""
root held-debian hold 2.54.2-2 pin
unhold held-debian
want "a hold on Debian's 2.54.2-2: exit" "$(cat "$t/root-held-debian/unhold.rc")" 0
want "a hold on Debian's 2.54.2-2: apt-mark not called" "$(marks held-debian)" ""
[ ! -s "$t/root-held-debian/unhold.out" ] && ok "nothing to do: silent" || bad "said: $(cat "$t/root-held-debian/unhold.out")"
root nopin hold 2.54.2-2+neo4
unhold nopin
want "no pin file: exit" "$(cat "$t/root-nopin/unhold.rc")" 0
want "no pin file: apt-mark not called" "$(marks nopin)" ""
# a package the file does not name keeps its hold, +neo or not
root other hold 2.54.2-2+neo4 pin
sed -i 's/^Package: libjavascriptcoregtk-6.0-1$/Package: libjavascriptcoregtk-4.1-0/' "$t/root-other/admin/status"
unhold other
want "a package the file does not name: apt-mark" "$(marks other)" "unhold libwebkitgtk-6.0-4;"

# ---- ModemManager (+suryaN): the same, with three packages at their own versions ----------------------------------
LIBS="modemmanager libmm-glib0 gir1.2-modemmanager-1.0"
SURYA=1.24.2-2+surya11
repo mm-debian 1.24.2-2 1.24.2-3
repo mm-vibeos "$SURYA"
printf 'deb [trusted=yes] file:%s ./\ndeb [trusted=yes] file:%s ./\n' "$t/repo-mm-debian" "$t/repo-mm-vibeos" > "$t/sources.list"
root mm-lists install "$SURYA" pin
APT_CONFIG=$t/root-mm-lists/apt.conf apt-get -q update > "$t/update-mm.log" 2>&1 || { cat "$t/update-mm.log"; exit 1; }
APT_CONFIG=$t/root-mm-lists/apt.conf apt-cache policy modemmanager > "$t/policy-mm" 2> "$t/policy-mm.err"
[ ! -s "$t/policy-mm.err" ] && ok "apt reads ModemManager's stanza without a warning" || { bad "apt warns:"; cat "$t/policy-mm.err"; }
grep -F " $SURYA 1001" "$t/policy-mm" > /dev/null && ok "ModemManager $SURYA at 1001" || { bad "$SURYA not at 1001:"; cat "$t/policy-mm"; }
grep -F " 1.24.2-3 500" "$t/policy-mm" > /dev/null && ok "Debian's 1.24.2-3 at 500" || { bad "Debian's 1.24.2-3 not at 500"; cat "$t/policy-mm"; }
# setv NAME PACKAGE VERSION: one package of root NAME at its own version
setv() {
	awk -v p="$2" -v v="$3" '/^Package: /{c = ($2 == p)} c && /^Version: /{$0 = "Version: " v} {print}' \
		"$t/root-$1/admin/status" > "$t/root-$1/admin/status.new" && mv "$t/root-$1/admin/status.new" "$t/root-$1/admin/status"
}
MMSET="gir1.2-modemmanager-1.0 $SURYA;libmm-glib0 $SURYA;modemmanager $SURYA;"
MMMARK="unhold modemmanager libmm-glib0 gir1.2-modemmanager-1.0;"
# the S10e (12-05): modemmanager's trial build beside libmm-glib0 and the typelib of its image, all held
root s10e hold 1.24.2-2+surya3 pin; setv s10e modemmanager 1.24.2-2+surya11~t1
want "S10e, held at +surya11~t1/+surya3, with the pin: the hold keeps them" "$(upgrade s10e)" ""
unhold s10e
want "S10e: the holds lifted, all three (a trial ~t1 among them)" "$(marks s10e)" "$MMMARK"
want "S10e, unheld: all three to $SURYA together" "$(upgrade s10e)" "$MMSET"
root image-surya3 hold 1.24.2-2+surya3 pin
unhold image-surya3
want "an image's +surya3, held: unheld, then $SURYA" "$(marks image-surya3);$(upgrade image-surya3)" "$MMMARK;$MMSET"
root mm-debian install 1.24.2-2 pin
want "Debian's 1.24.2-2, not held (a tablet): $SURYA" "$(upgrade mm-debian)" "$MMSET"
root mm-debian-newer install 1.24.2-3 pin
want "Debian's newer 1.24.2-3 installed: back to $SURYA" "$(upgrade mm-debian-newer)" "$MMSET"
root mm-surya11 install "$SURYA" pin
want "$SURYA installed: nothing" "$(upgrade mm-surya11)" ""
root mm-held-debian hold 1.24.2-2 pin
unhold mm-held-debian
want "a hold on Debian's 1.24.2-2: apt-mark not called" "$(marks mm-held-debian)" ""
want "a hold on Debian's 1.24.2-2: kept" "$(upgrade mm-held-debian)" ""
root mm-nopin install 1.24.2-2+surya3
want "+surya3 not held, without the pin: Debian's newer 1.24.2-3 (why the pin)" "$(upgrade mm-nopin)" \
	"gir1.2-modemmanager-1.0 1.24.2-3;libmm-glib0 1.24.2-3;modemmanager 1.24.2-3;"

# ---- libfprint (+suryaN): Debian's 1:1.94.10-1 and a later 1:1.94.100-2 without the goodixqsee driver ---------------
# Its stanza comes with vibeos-fingerprint-qsee (only a phone with the sensor's stack has it) until
# vibeos-archive-keyring's vibeos-builds.pref takes it at its next release
PREF=$here/../tools/vibeos-fingerprint-qsee/vibeos-fingerprint-qsee.pref
LIBS="libfprint-2-2"
FPV=1:1.94.100-1+surya2
FPV1=1:1.94.100-1+surya1
repo fp-debian 1:1.94.10-1 1:1.94.100-2
repo fp-vibeos "$FPV1" "$FPV"
printf 'deb [trusted=yes] file:%s ./\ndeb [trusted=yes] file:%s ./\n' "$t/repo-fp-debian" "$t/repo-fp-vibeos" > "$t/sources.list"
root fp-lists install "$FPV" pin
APT_CONFIG=$t/root-fp-lists/apt.conf apt-get -q update > "$t/update-fp.log" 2>&1 || { cat "$t/update-fp.log"; exit 1; }
APT_CONFIG=$t/root-fp-lists/apt.conf apt-cache policy libfprint-2-2 > "$t/policy-fp" 2> "$t/policy-fp.err"
[ ! -s "$t/policy-fp.err" ] && ok "apt reads libfprint's stanza without a warning" || { bad "apt warns:"; cat "$t/policy-fp.err"; }
grep -F " $FPV 1001" "$t/policy-fp" > /dev/null && ok "libfprint $FPV at 1001" || { bad "$FPV not at 1001:"; cat "$t/policy-fp"; }
grep -F " 1:1.94.100-2 500" "$t/policy-fp" > /dev/null && ok "Debian's 1:1.94.100-2 at 500" || { bad "Debian's 1:1.94.100-2 not at 500"; cat "$t/policy-fp"; }
root fp-debian install 1:1.94.10-1 pin
want "Debian's 1:1.94.10-1 installed: $FPV" "$(upgrade fp-debian)" "libfprint-2-2 $FPV;"
root fp-debian-newer install 1:1.94.100-2 pin
want "Debian's newer 1:1.94.100-2 installed: back to $FPV" "$(upgrade fp-debian-newer)" "libfprint-2-2 $FPV;"
root fp-surya2 install "$FPV" pin
want "$FPV installed: nothing" "$(upgrade fp-surya2)" ""
root fp-surya1 install "$FPV1" pin
want "the first build, $FPV1, installed: $FPV" "$(upgrade fp-surya1)" "libfprint-2-2 $FPV;"
# until then the keyring's vibeos-unhold-builds does not know it: a hold on it stays (a device zip must not put one
# there: vibeos-device-setup's hold rule, from 0.1.9 and the POCO one-zip r6)
root fp-held hold "$FPV"
cp "$here/vibeos-builds.pref" "$t/root-fp-held/prefs/vibeos-builds.pref"
unhold fp-held
want "$FPV held, the keyring's vibeos-builds.pref: apt-mark not called" "$(marks fp-held)" ""
root fp-nopin install "$FPV"
want "$FPV, without the pin: Debian's newer 1:1.94.100-2 (why the pin)" "$(upgrade fp-nopin)" "libfprint-2-2 1:1.94.100-2;"

echo "test-builds-pin: $fail failed"
[ $fail = 0 ]
