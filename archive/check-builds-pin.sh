#!/bin/sh
# check-builds-pin.sh: does vibeos-builds.pref ever have apt take a VibeOS build older than Debian's version? Exit 1
# if it does. Two parts, in made-up apt roots (no root, nothing installed on this machine):
#
# 1. The rule, for every stanza of the file, with made-up versions of its first package (Debian's 1.0-1 and 1.1-1,
#    VibeOS's 1.0-1 plus a suffix its Pin: version matches):
#      1. ours newer: Debian's 1.0-1 and VibeOS's 1.0-1+x; nothing, or Debian's, installed: VibeOS's is the candidate;
#      2. Debian newer: Debian's 1.1-1 too; nothing, or VibeOS's, installed: Debian's 1.1-1 is the candidate;
#      3. never a downgrade: Debian's 1.1-1 installed: it stays the candidate.
#    A stanza under 1000 must pass all three. One at 1000 or more holds VibeOS's build on purpose (2 and 3 fail by
#    design): it is listed, and the second part says when Debian has passed it.
# 2. The real indexes (skipped with --offline): Debian (DEBIAN_URL, sid, main) and the VibeOS archive (VIBEOS_URL,
#    forky, main system), for ARCH (arm64), each checked against its own key. For every package the file names, with
#    nothing installed, with the archive's version installed and with Debian's newest installed, apt's candidate must
#    not be older than Debian's newest. Where the archive's build is behind Debian's, it says so (phones then run
#    Debian's build, without VibeOS's patches, until the build is rebased).
#
# Usage: check-builds-pin.sh [--offline] [PREF]   (PREF: default vibeos-builds.pref beside this script)
# Needs apt-get, apt-cache, apt-ftparchive and dpkg; the second part also gpgv and the network.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
OFFLINE=0
[ "${1:-}" != --offline ] || { OFFLINE=1; shift; }
PREF=${1:-$here/vibeos-builds.pref}
DEBIAN_URL=${DEBIAN_URL:-https://deb.debian.org/debian}
DEBIAN_SUITE=${DEBIAN_SUITE:-sid}
DEBIAN_KEYRING=${DEBIAN_KEYRING:-/usr/share/keyrings/debian-archive-keyring.gpg}
VIBEOS_URL=${VIBEOS_URL:-https://vibeos.top/apt}
VIBEOS_SUITE=${VIBEOS_SUITE:-forky}
VIBEOS_COMPONENTS=${VIBEOS_COMPONENTS:-main system}
VIBEOS_KEYRING=${VIBEOS_KEYRING:-$here/vibeos-archive-keyring.gpg}
ARCH=${ARCH:-arm64}
[ -r "$PREF" ] || { echo "check-builds-pin: no $PREF" >&2; exit 2; }
t=$(mktemp -d "${TMPDIR:-/tmp}/check-builds-pin.XXXXXX")
trap 'rm -rf "$t"' EXIT
fail=0
ok() { echo "ok: $*"; }
bad() { echo "FAIL: $*"; fail=$((fail + 1)); }
note() { echo "note: $*"; }

# the file's stanzas, one line each: PRIORITY|PATTERN|PACKAGE...
awk '/^Package:/ { sub(/^Package:[ \t]*/, ""); p = $0 }
	/^Pin:[ \t]*version[ \t]/ { sub(/^Pin:[ \t]*version[ \t]*/, ""); v = $0 }
	/^Pin-Priority:/ { sub(/^Pin-Priority:[ \t]*/, ""); if (p != "" && v != "") print $0 "|" v "|" p; p = v = "" }' "$PREF" > "$t/stanzas"
[ -s "$t/stanzas" ] || { echo "check-builds-pin: no version pin in $PREF" >&2; exit 2; }

# matches VERSION PATTERN: VERSION matches a Pin: version pattern as apt reads one (vibeos-unhold-builds' rule)
matches() {
	case $2 in
	/*/) printf '%s\n' "$1" | grep -Eq -e "$(printf '%s\n' "$2" | sed -e 's|^/||' -e 's|/$||')" ;;
	*\*) case $1 in "${2%\*}"*) return 0 ;; esac; return 1 ;;
	*) [ "$1" = "$2" ] ;;
	esac
}
# suffix PATTERN: a version suffix the pattern matches: its literal start ("/\+neo[0-9]+$/": "+neo") and a 1
suffix() { printf '%s\n' "$1" | sed -e 's|^/||' -e 's|/$||' -e 's|\$$||' -e 's|\\||g' -e 's|[[(*?].*||' -e 's|$|1|'; }

# root NAME PACKAGE [VERSION]: a made-up root on the lists in $t/lists-NAME, with PACKAGE installed at VERSION (or
# nothing installed) and the file as its only preferences; SOURCES is its sources.list
root() {
	d=$t/root-$1; mkdir -p "$d/prefs" "$d/empty" "$d/cache/archives/partial" "$d/admin" "$t/lists-${LISTS:-$1}/partial"
	: > "$d/admin/status"
	[ -z "${3:-}" ] || printf 'Package: %s\nStatus: install ok installed\nPriority: optional\nSection: libs\nArchitecture: %s\nMaintainer: t <t@example.org>\nVersion: %s\nDescription: t\n\n' \
		"$2" "$ARCH" "$3" > "$d/admin/status"
	cp "$PREF" "$d/prefs/vibeos-builds.pref"
	cat > "$d/apt.conf" <<-A
	Dir "$d/"; Dir::State "$d/"; Dir::State::lists "$t/lists-${LISTS:-$1}/"; Dir::State::status "$d/admin/status";
	Dir::State::extended_states "$d/extended_states"; Dir::Cache "$d/cache/"; Dir::Etc "$d/";
	Dir::Etc::sourcelist "$SOURCES"; Dir::Etc::sourceparts "$d/empty"; Dir::Etc::preferences "$d/empty/none";
	Dir::Etc::preferencesparts "$d/prefs"; Dir::Etc::parts "$d/empty"; Dir::Log "$d/"; Dir::Etc::trusted "$d/empty/none";
	Dir::Etc::trustedparts "$d/empty"; APT::Architecture "$ARCH"; APT::Architectures { "$ARCH"; };
	Acquire::Languages "none"; Debug::NoLocking "true"; Acquire::Retries "3";
	A
}
# candidate NAME PACKAGE: apt's candidate for PACKAGE in root NAME ("(none)" if there is none)
candidate() { APT_CONFIG=$t/root-$1/apt.conf apt-cache policy "$2" 2> /dev/null | sed -n 's/^  Candidate: //p'; }
# repo NAME PACKAGE VERSION...: a flat repository with PACKAGE at each VERSION (no files: apt reads only the index)
repo() {
	r=$t/repo-$1; p=$2; shift 2; mkdir -p "$r"; : > "$r/Packages"
	for v; do
		printf 'Package: %s\nVersion: %s\nArchitecture: %s\nMaintainer: t <t@example.org>\nFilename: ./%s_%s.deb\nSize: 1\nSHA256: %s\nDescription: t\n\n' \
			"$p" "$v" "$ARCH" "$p" "$v" 0000000000000000000000000000000000000000000000000000000000000000 >> "$r/Packages"
	done
	(cd "$r" && apt-ftparchive release . > Release)
}

echo "== the rule, with made-up versions ($PREF)"
i=0
while IFS='|' read -r prio pat pkgs; do
	i=$((i + 1)); p=${pkgs%% *}; s=$(suffix "$pat")
	matches "1.0-1$s" "$pat" || { bad "$p: no version suffix found for the pattern $pat"; continue; }
	O=1.0-1$s
	SOURCES=$t/sources-$i
	printf 'deb [trusted=yes] file:%s ./\ndeb [trusted=yes] file:%s ./\n' "$t/repo-debian-$i" "$t/repo-vibeos-$i" > "$SOURCES"
	repo vibeos-$i "$p" "$O"
	# case 1: Debian's 1.0-1, VibeOS's 1.0-1+x
	repo debian-$i "$p" 1.0-1
	LISTS=s$i-1; export LISTS
	root s$i-1 "$p"; APT_CONFIG=$t/root-s$i-1/apt.conf apt-get -q update > "$t/update" 2>&1 || { cat "$t/update"; exit 2; }
	root s$i-1d "$p" 1.0-1
	c1=$(candidate s$i-1 "$p"); c1d=$(candidate s$i-1d "$p")
	# cases 2 and 3: Debian's 1.1-1 too
	repo debian-$i "$p" 1.0-1 1.1-1
	LISTS=s$i-2
	root s$i-2 "$p"; APT_CONFIG=$t/root-s$i-2/apt.conf apt-get -q update > "$t/update" 2>&1 || { cat "$t/update"; exit 2; }
	root s$i-2o "$p" "$O"; root s$i-3 "$p" 1.1-1
	c2=$(candidate s$i-2 "$p"); c2o=$(candidate s$i-2o "$p"); c3=$(candidate s$i-3 "$p")
	unset LISTS
	r="1. ours newer: $c1, from Debian's: $c1d; 2. Debian newer: $c2, from ours: $c2o; 3. Debian's installed: $c3"
	if [ "$c1" = "$O" ] && [ "$c1d" = "$O" ] && [ "$c2" = 1.1-1 ] && [ "$c2o" = 1.1-1 ] && [ "$c3" = 1.1-1 ]; then
		ok "$p (Pin-Priority $prio, $pat): the higher version wins ($r)"
	elif [ "$prio" -ge 1000 ]; then
		note "$p (Pin-Priority $prio): holds VibeOS's build on purpose, even under a newer Debian version ($r)"
	else
		bad "$p (Pin-Priority $prio): want 1. $O, $O; 2. 1.1-1, 1.1-1; 3. 1.1-1; got $r"
	fi
done < "$t/stanzas"

if [ $OFFLINE = 0 ]; then
	echo "== the real indexes: Debian $DEBIAN_SUITE ($DEBIAN_URL) and VibeOS $VIBEOS_SUITE ($VIBEOS_URL), $ARCH"
	SOURCES=$t/sources-real
	printf 'deb [arch=%s signed-by=%s] %s %s main\ndeb [arch=%s signed-by=%s] %s %s %s\n' \
		"$ARCH" "$DEBIAN_KEYRING" "$DEBIAN_URL" "$DEBIAN_SUITE" "$ARCH" "$VIBEOS_KEYRING" "$VIBEOS_URL" "$VIBEOS_SUITE" \
		"$VIBEOS_COMPONENTS" > "$SOURCES"
	LISTS=real; export LISTS
	root real-none libwebkitgtk-6.0-4
	APT_CONFIG=$t/root-real-none/apt.conf apt-get -q update > "$t/update-real" 2>&1 &&
		! grep -Eq '^(W|E): ' "$t/update-real" || { cat "$t/update-real"; echo "check-builds-pin: the indexes could not be read" >&2; exit 2; }
	# newest ORIGIN POLICYFILE: the highest version in apt-cache policy's table with a line from ORIGIN
	newest() {
		awk -v o="$1" '/^ +(\*\*\* )?[^ ]+ -?[0-9]+$/ { sub(/^ +(\*\*\* )?/, ""); v = $1; next }
			v != "" && index($0, o) { print v }' "$2" > "$t/vs"
		n=
		while read -r v; do
			if [ -z "$n" ] || dpkg --compare-versions "$v" gt "$n"; then n=$v; fi
		done < "$t/vs"
		echo "$n"
	}
	while IFS='|' read -r prio pat pkgs; do
		for p in $pkgs; do
			APT_CONFIG=$t/root-real-none/apt.conf apt-cache policy "$p" > "$t/policy-$p" 2> /dev/null
			deb=$(newest "$DEBIAN_URL" "$t/policy-$p"); ours=$(newest "$VIBEOS_URL" "$t/policy-$p")
			[ -n "$deb" ] || { note "$p: not in Debian $DEBIAN_SUITE"; continue; }
			[ -n "$ours" ] || { note "$p: not in the VibeOS archive (Debian's $deb)"; continue; }
			root "real-ours-$p" "$p" "$ours"; root "real-deb-$p" "$p" "$deb"
			c0=$(candidate real-none "$p"); co=$(candidate "real-ours-$p" "$p"); cd=$(candidate "real-deb-$p" "$p")
			r="Debian's $deb, the archive's $ours (Pin-Priority $prio); candidate: $c0, from ours: $co, from Debian's: $cd"
			if dpkg --compare-versions "$c0" ge "$deb" && dpkg --compare-versions "$co" ge "$deb" &&
				dpkg --compare-versions "$cd" ge "$deb"; then
				ok "$p: never older than Debian's ($r)"
			else
				bad "$p: apt takes a version older than Debian's ($r)"
			fi
			! dpkg --compare-versions "$ours" lt "$deb" ||
				note "$p: the archive's $ours is behind Debian's $deb: phones run Debian's build, without VibeOS's patches, until it is rebased"
		done
	done < "$t/stanzas"
fi
echo "check-builds-pin: $fail failed"
[ $fail = 0 ]
