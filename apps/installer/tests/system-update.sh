#!/bin/sh
# system-update.sh HELPER UNHOLD: vibeos-system-update's plan against apt's own resolver, in a made-up world: a phone
# of 0.1.6 (a dpkg status of its own: VibeOS's libraries pinned exactly by its apps and Navi, its WebKit held at
# +neo1, a Debian package held, an old icon pack), a "Debian" archive, and a VibeOS archive whose main component has
# 0.1.6 and the keyring 1:0.1.7 (its sources add the system component, its pin and vibeos-unhold-builds = UNHOLD) and
# whose system component has 0.1.7. apt-get -s only: nothing is installed. No root, no network.
#   - the phone's own sources see only the keyring; the plan under the NEW keyring's configuration (preplan) sees
#     the whole update: the set at its exact versions, WebKit unheld (the keyring's own rule), the Debian hold kept,
#     the icon pack removed because its successor replaces it (named second in its Replaces and Conflicts: every name
#     of a field counts), Debian moving only where a dependency needs it;
#   - refused: Navi without a 0.1.7 build (it would be removed), a removal nobody replaces, a held Debian package
#     a dependency needs;
#   - the steps after the keyring: system without the device package and the keyring, device alone;
#   - an app from Software (Navi, from 0.3.0) in the system component: moved where installed, never installed where
#     it is not;
#   - a library's new soname (6d): the old library removed as its source's newer build comes in; refused when the one
#     removed is not of Section libs or the new one is of another source;
#   - an install cut short: the named plan refuses; a half-installed package's removal is refused; the repair
#     (--fix-broken alone, the half-installed package unpacked first) removes nothing; the plan after it moves the rest;
#     a repair only a removal makes is refused;
#   - index (App Installer's guard): nothing under 0.1.6's sources, the system component's packages once it is named;
#   - ModemManager (2d): the S10e's held +surya builds unheld by the real pin file's stanza and moved together, Debian's
#     unheld moved too, Debian's held kept;
#   - the battery rule;
#   - the progress: an install step follows dpkg alone, never the "downloaded" lines of debs it already has;
#   - App Installer first (selfplan): main's hotfix of it is taken, a newer one that needs the next release's libraries
#     is left to the plan, a held one stays;
#   - the restart rule (restart-check): App Installer or an app alone, no restart; the device package, a kernel, the
#     shell extension's removal, a restart; WebKit only while a process has the replaced library loaded;
#   - GNOME Software retired (retire-check): the installed part of the list removed when apt removes exactly that;
#     kept when gnome-core needs it, when it is held, once stamped; stamped when not installed;
#   - Debian's mpv retired (retire-check FILE mpv): on a phone, mpv alone removed (libmpv2 and the Video Player stay);
#     kept when another app needs it, when it is held, once stamped, and on a desktop (no device package, unstamped);
#   - GNOME's Image Viewer retired (retire-check FILE loupe): on a phone with the Gallery, loupe alone removed (glycin's
#     loaders stay); kept when gnome-core needs it, when it is held, once stamped, without the Gallery and on a desktop
#     (both unstamped);
#   - GNOME's Papers retired (retire-check FILE papers): on a phone with Documents, it and its libraries removed;
#     kept when gnome-core needs it, without Documents (unstamped), on a desktop, once stamped;
#   - GNOME's file previewer retired (retire-check FILE sushi): on a phone, it and the automatic packages only it keeps
#     (sushi 51's LibreOfficeKit chain) removed, nautilus, a package installed by hand and what autoremove takes already
#     staying; with the owner's own Writer LibreOffice's core stays; kept when gnome-core needs it, when it is held,
#     once stamped, on a desktop (unstamped);
#   - what the images leave out since image/kit/slim-remove, group by group (retire-check FILE GROUP): on a phone vim
#     with the xxd only it keeps (xxd installed by hand stays), printing with Ghostscript's library only it keeps but
#     ssl-cert and a typelib, GNOME's wallpapers; vim kept beside a full vim (unstamped), printing kept when a driver
#     needs CUPS while the other groups still go, held, stamped, on a desktop (unstamped), an unknown group refused;
#   - run() itself, as root of a user namespace, installing for real into a root of its own (skipped where there is no
#     user namespace): App Installer alone newer is installed first and its helper ends the update, no restart, and
#     GNOME Software goes (a plain remove: its conffile stays; what it pulled in stays), and so do Debian's mpv, GNOME's
#     Image Viewer and Papers (the Gallery, Documents and glycin's loaders stay), the file previewer with the
#     LibreOfficeKit chain it alone kept, and vim with xxd and the build's hidden vim.desktop (another desktop file
#     stays); App Installer and the device
#     package: App Installer first, then its helper installs the device package, a restart, and GNOME Software
#     reinstalled by hand stays; with gnome-core it stays and the update is done; a removal that fails leaves the
#     update done.
set -eu
HELPER=$(realpath "$1"); UNHOLD=$(realpath "$2")
for p in apt-get apt-ftparchive dpkg-deb dpkg-query; do
	command -v "$p" > /dev/null || { echo "SKIP: no $p"; exit 77; }
done
t=$(mktemp -d "${TMPDIR:-/tmp}/system-update-test.XXXXXX") || exit 1
[ -n "${KEEP:-}" ] || trap 'rm -rf "${t:?}"' EXIT
fail=0
ok() { echo "ok: $*"; }
no() { echo "FAIL: $*"; fail=1; }

# deb NAME VERSION REPO-DIR [control lines...]: an empty arch-all package
deb() {
	n=$1 v=$2 dir=$3; shift 3
	d=$t/build/$n-$v; mkdir -p "$d/DEBIAN" "$dir"
	{ printf 'Package: %s\nVersion: %s\nArchitecture: all\nMaintainer: t <t@example.org>\nDescription: %s\n' "$n" "$v" "$n"
	  for l in "$@"; do printf '%s\n' "$l"; done; } > "$d/DEBIAN/control"
	dpkg-deb --root-owner-group -b -Zgzip "$d" "$dir/${n}_$(echo "$v" | tr : _)_all.deb" > /dev/null
}
# repo DIR SUITE COMPONENT ORIGIN: dists/SUITE/COMPONENT/binary-arm64/Packages and a Release saying ORIGIN
index() {
	r=$1 suite=$2 comp=$3 origin=$4
	mkdir -p "$r/dists/$suite/$comp/binary-arm64"
	(cd "$r" && apt-ftparchive packages "pool/$comp" > "dists/$suite/$comp/binary-arm64/Packages" 2> /dev/null)
}
release() {
	r=$1 suite=$2 origin=$3 comps=$4
	(cd "$r/dists/$suite" && apt-ftparchive -o APT::FTPArchive::Release::Origin="$origin" \
		-o APT::FTPArchive::Release::Label="$origin" -o APT::FTPArchive::Release::Suite="$suite" \
		-o APT::FTPArchive::Release::Codename="$suite" -o APT::FTPArchive::Release::Components="$comps" \
		-o APT::FTPArchive::Release::Architectures=arm64 release . > Release.tmp && mv Release.tmp Release)
}

D=$t/debian V=$t/vibeos
# Debian: a library the 0.1.7 app needs newer, a package with a newer version nobody needs, a held package
deb libdeb 1.0 "$D/pool/main"; deb libdeb 1.1 "$D/pool/main"
deb other 1.0 "$D/pool/main"; deb other 2.0 "$D/pool/main"
deb heldlib 1.0 "$D/pool/main"; deb heldlib 2.0 "$D/pool/main"
deb webkit 2.0 "$D/pool/main"; deb webkit 2.1 "$D/pool/main"
index "$D" sid main Debian; release "$D" sid Debian main

# the keyring 1:0.1.7: the sources with the system component (Signed-By its key, as the real one's: Trusted here), the
# key, the pin, the unhold script
k=$t/build/keyring-root
mkdir -p "$k/etc/apt/sources.list.d" "$k/etc/apt/preferences.d" "$k/usr/libexec/vibeos-archive-keyring" "$k/usr/share/keyrings"
printf 'Types: deb\nURIs: file:%s\nSuites: forky\nComponents: main system\nTrusted: yes\nSigned-By: /usr/share/keyrings/vibeos-archive-keyring.gpg\n' "$V" \
	> "$k/etc/apt/sources.list.d/vibeos.sources"
: > "$k/usr/share/keyrings/vibeos-archive-keyring.gpg"
printf 'Package: webkit\nPin: version /\\+neo[0-9]+$/\nPin-Priority: 500\n' > "$k/etc/apt/preferences.d/vibeos-builds.pref"
# ... and the real file's ModemManager stanza (archive/vibeos-builds.pref, beside UNHOLD), for 2d
{ echo; awk 'BEGIN { RS = ""; ORS = "\n" } /\nPackage: modemmanager / || /^Package: modemmanager /' \
	"$(dirname "$UNHOLD")/vibeos-builds.pref"; } >> "$k/etc/apt/preferences.d/vibeos-builds.pref"
grep -q '^Package: modemmanager ' "$k/etc/apt/preferences.d/vibeos-builds.pref" || { echo "no ModemManager stanza in $(dirname "$UNHOLD")/vibeos-builds.pref" >&2; exit 1; }
cp "$UNHOLD" "$k/usr/libexec/vibeos-archive-keyring/vibeos-unhold-builds"
mkdir -p "$k/DEBIAN"
printf 'Package: vibeos-archive-keyring\nVersion: 1:0.1.7\nArchitecture: all\nMaintainer: t <t@example.org>\nDescription: k\n' \
	> "$k/DEBIAN/control"
mkdir -p "$V/pool/main"; dpkg-deb --root-owner-group -b -Zgzip "$k" "$V/pool/main/vibeos-archive-keyring_0.1.7_all.deb" > /dev/null

# VibeOS main: 0.1.6 (the libraries pinned exactly), the keyring
deb vibeos-archive-keyring 1:0.1.6 "$V/pool/main"
deb libv 1:0.1.6 "$V/pool/main"
deb vibeos-app 1:0.1.6 "$V/pool/main" "Depends: libv (= 1:0.1.6)"
deb vibeos-navi 1:0.1.6 "$V/pool/main" "Depends: libv (= 1:0.1.6)"
deb vibeos 1:0.1.6 "$V/pool/main" "Depends: vibeos-app"
deb vibeos-device-x 0.1.6 "$V/pool/main"
deb webkit 2.0+neo1 "$V/pool/main"
# App Installer: 0.1.6's bootstrap and its hotfix in main, each on 0.1.6's libraries as the real one is
deb vibeos-installer 1:0.1.6+3 "$V/pool/main" "Depends: libv (= 1:0.1.6)"
deb vibeos-installer 1:0.1.6+4 "$V/pool/main" "Depends: libv (= 1:0.1.6)"
# VibeOS system: 0.1.7
mksystem() {	# NAVI (yes/no) EXTRA-APP-CONTROL HELDLIB-DEP
	rm -rf "${V:?}/pool/system"
	deb libv 1:0.1.7 "$V/pool/system"
	deb vibeos-app 1:0.1.7 "$V/pool/system" "Depends: libv (= 1:0.1.7), libdeb (>= 1.1)${3:+, $3}" ${2:+"$2"}
	[ "$1" = no ] || deb vibeos-navi 1:0.1.7 "$V/pool/system" "Depends: libv (= 1:0.1.7)"
	deb vibeos 1:0.1.7 "$V/pool/system" "Depends: vibeos-app, vibeos-iconpack-new"
	# the replaced package is not its fields' first name (the plan of 0.1.7+1 and before read only the first)
	deb vibeos-iconpack-new 1:0.1.7 "$V/pool/system" "Replaces: neo-iconpack-gone, neo-iconpack-old (<< 1:0.1.7)" \
		"Conflicts: neo-iconpack-gone, neo-iconpack-old"
	deb vibeos-device-x 1:0.1.7 "$V/pool/system"
	deb webkit 2.0+neo6 "$V/pool/system"
	deb vibeos-installer 1:0.1.7 "$V/pool/system" "Depends: libv (= 1:0.1.7)"
	index "$V" forky main VibeOS; index "$V" forky system VibeOS; release "$V" forky VibeOS "main system"
}
mksystem yes "" ""

# the phone: dpkg's status, the sources of 0.1.6 (main only)
mkdir -p "$t/dpkg/updates" "$t/dpkg/info" "$t/etc/sources.list.d" "$t/etc/preferences.d" "$t/lists/partial" \
	"$t/cache/archives/partial" "$t/etc/apt.conf.d"
st() {	# NAME VERSION [STATUS] [DEPENDS]
	printf 'Package: %s\nStatus: %s ok installed\nPriority: optional\nArchitecture: all\nVersion: %s\n' "$1" "${3:-install}" "$2"
	[ -z "${4:-}" ] || printf 'Depends: %s\n' "$4"
	printf 'Maintainer: t <t@example.org>\nDescription: %s\n\n' "$1"
}
{ st vibeos-archive-keyring 1:0.1.6; st libv 1:0.1.6
  st vibeos-app 1:0.1.6 install "libv (= 1:0.1.6)"; st vibeos-navi 1:0.1.6 install "libv (= 1:0.1.6)"
  st vibeos 1:0.1.6 install vibeos-app; st vibeos-device-x 0.1.6; st webkit 2.0+neo1 hold
  st heldlib 1.0 hold; st libdeb 1.0; st other 1.0; st neo-iconpack-old 0.1.4
  st vibeos-installer 1:0.1.6+3 install "libv (= 1:0.1.6)"; } > "$t/dpkg/status"
printf 'Types: deb\nURIs: file:%s\nSuites: sid\nComponents: main\nTrusted: yes\n' "$D" > "$t/etc/sources.list.d/debian.sources"
printf 'Types: deb\nURIs: file:%s\nSuites: forky\nComponents: main\nTrusted: yes\n' "$V" > "$t/etc/sources.list.d/vibeos.sources"
cat > "$t/apt.conf" <<CONF
Dir "$t/"; Dir::State "$t/"; Dir::State::lists "$t/lists/"; Dir::State::status "$t/dpkg/status";
Dir::Cache "$t/cache/"; Dir::Cache::archives "$t/cache/archives/"; Dir::Etc "$t/etc/";
Dir::Etc::sourcelist "/dev/null"; Dir::Etc::sourceparts "$t/etc/sources.list.d/";
Dir::Etc::preferencesparts "$t/etc/preferences.d/"; Dir::Etc::parts "$t/etc/apt.conf.d/"; Dir::Log "$t/";
APT::Architecture "arm64"; APT::Architectures { "arm64"; }; Acquire::Languages "none";
Debug::NoLocking "true"; APT::Sandbox::User "$(id -un)";
Dir::Cache::pkgcache ""; Dir::Cache::srcpkgcache "";
CONF
# (no binary cache: apt takes it for current while the status file keeps its size and second, which an edit below
# can do: the repair's "unpacked" -> "installed" twice and App Installer's "1:0.1.6+3" -> "1:0.1.7")
export APT_CONFIG="$t/apt.conf" VIBEOS_SU_ADMINDIR="$t/dpkg" TMPDIR="$t"
apt-get -q update > "$t/update.log" 2>&1 || { cat "$t/update.log"; exit 1; }

has() { grep -qx "$1" "$2"; }
lacks() { ! grep -q "$1" "$2"; }

# 1. the phone's own sources: only the keyring is new, and no system component for the guard
[ -z "$(sh "$HELPER" index)" ] && ok "0.1.6's sources: index empty" || no "index under 0.1.6's sources: $(sh "$HELPER" index)"
sh "$HELPER" plan "$t/p1"
if has 'set vibeos-archive-keyring 1:0.1.6 1:0.1.7' "$t/p1" && [ "$(grep -c '^set ' "$t/p1")" = 1 ]; then
	ok "0.1.6's sources: the keyring alone"; else no "0.1.6's sources"; cat "$t/p1"; fi

# 1b. App Installer first: main's hotfix of it installs alone, and is the one taken
sp=$(sh "$HELPER" selfplan 2>&1)
[ "$sp" = 1:0.1.6+4 ] && ok "App Installer first, 0.1.6's sources: main's hotfix 1:0.1.6+4" || no "selfplan under 0.1.6's sources: '$sp'"

# 2. under the new keyring's configuration: the whole update, before anything changed
sh "$HELPER" preplan "$t/p2" 1:0.1.7 > "$t/p2.log" 2>&1 || { no "preplan failed"; cat "$t/p2.log"; }
for l in 'set vibeos-archive-keyring 1:0.1.6 1:0.1.7' 'set libv 1:0.1.6 1:0.1.7' 'set vibeos-app 1:0.1.6 1:0.1.7' \
	'set vibeos-navi 1:0.1.6 1:0.1.7' 'set vibeos 1:0.1.6 1:0.1.7' 'set vibeos-device-x 0.1.6 1:0.1.7' \
	'set webkit 2.0+neo1 2.0+neo6' 'inst libdeb 1.0 1.1' 'inst vibeos-iconpack-new - 1:0.1.7' \
	'remv neo-iconpack-old 0.1.4 vibeos-iconpack-new' 'rc 0'; do
	has "$l" "$t/p2" || no "preplan lacks: $l"
done
lacks '^inst other ' "$t/p2" || no "preplan moves Debian's 'other', which nothing needs"
lacks '^inst heldlib ' "$t/p2" || no "preplan moves the held Debian package"
lacks '^refuse' "$t/p2" || no "preplan refused: $(grep '^refuse' "$t/p2")"
[ "$fail" = 0 ] && ok "the new keyring's plan: the set at exact versions, WebKit unheld, the icon pack replaced, Debian as needed"
[ "$fail" = 0 ] || cat "$t/p2"
# nothing changed: the phone's status and sources are as they were
grep -q '^Status: hold ok installed' "$t/dpkg/status" && grep -q 'Components: main$' "$t/etc/sources.list.d/vibeos.sources" &&
	ok "preplan changed nothing" || no "preplan changed the phone's files"

# 2b. no build hold to lift (the S5e 12-04: Debian's WebKit, unheld): the unhold list is empty, and the plan is still the
#     whole update. An empty list once emptied the plan's copy of the status: an empty plan, "nothing to update"
sed -i '/^Package: webkit$/,/^$/ s/^Status: hold/Status: install/' "$t/dpkg/status"
sh "$HELPER" preplan "$t/p2b" 1:0.1.7 > "$t/p2b.log" 2>&1 || { no "preplan with no build hold failed"; cat "$t/p2b.log"; }
has 'set vibeos-archive-keyring 1:0.1.6 1:0.1.7' "$t/p2b" && has 'set vibeos 1:0.1.6 1:0.1.7' "$t/p2b" &&
	has 'set webkit 2.0+neo1 2.0+neo6' "$t/p2b" && has 'rc 0' "$t/p2b" && lacks '^refuse' "$t/p2b" &&
	ok "no build hold to lift: the whole update all the same" || { no "no build hold to lift"; cat "$t/p2b"; }
sed -i '/^Package: webkit$/,/^$/ s/^Status: install/Status: hold/' "$t/dpkg/status"

# 2c. another entry for the archive on the phone (an opt-in such as vibeos-mutter.sources: the S20 12-04): the same URI
#     and suite, Signed-By the keyring's key. The plan under the new keyring reads it with the unpacked key too (apt
#     refuses one source with two Signed-By values, which preplan reported as the network), and Debian's as it is
M=$t/etc/sources.list.d/vibeos-mutter.sources
printf 'Types: deb\nURIs: file:%s\nSuites: forky\nComponents: main\nTrusted: yes\nSigned-By: /usr/share/keyrings/vibeos-archive-keyring.gpg\n' \
	"$V" > "$M"
sh "$HELPER" preplan "$t/p2c" 1:0.1.7 > "$t/p2c.log" 2>&1 || { no "preplan with another entry for the archive failed"; cat "$t/p2c.log"; }
has 'set vibeos-archive-keyring 1:0.1.6 1:0.1.7' "$t/p2c" && has 'set vibeos 1:0.1.6 1:0.1.7' "$t/p2c" &&
	has 'inst libdeb 1.0 1.1' "$t/p2c" && has 'rc 0' "$t/p2c" && lacks '^refuse' "$t/p2c" &&
	grep -qx 'Signed-By: /usr/share/keyrings/vibeos-archive-keyring.gpg' "$M" &&
	ok "another entry for the archive: the whole update, Debian read, the phone's entry unchanged" ||
	{ no "another entry for the archive"; cat "$t/p2c"; }
rm -f "${M:?}"

# 2d. ModemManager (0.1.8): VibeOS's +suryaN builds, held by the images, here the S10e's of 12-05 (modemmanager's trial
#     +surya11~t1 beside libmm-glib0 and the typelib at +surya3, all held). The new keyring's pin (the real file's
#     stanza) lifts the holds, and the three move to the system component's +surya11 in the plan's set, together;
#     Debian's own version, not held, moves to it too (one ModemManager everywhere); a hold on Debian's version stays
MM="modemmanager libmm-glib0 gir1.2-modemmanager-1.0"
for p in $MM; do deb "$p" 1.24.2-2 "$D/pool/main"; deb "$p" 1.24.2-2+surya11 "$V/pool/system"; done
index "$D" sid main Debian; release "$D" sid Debian main
index "$V" forky system VibeOS; release "$V" forky VibeOS "main system"
cp "$t/dpkg/status" "$t/status-before-mm"
{ st modemmanager 1.24.2-2+surya11~t1 hold; st libmm-glib0 1.24.2-2+surya3 hold
  st gir1.2-modemmanager-1.0 1.24.2-2+surya3 hold; } >> "$t/dpkg/status"
apt-get -q update > "$t/update-mm.log" 2>&1 || { cat "$t/update-mm.log"; exit 1; }
sh "$HELPER" preplan "$t/p2d" 1:0.1.7 > "$t/p2d.log" 2>&1 || { no "preplan with ModemManager held failed"; cat "$t/p2d.log"; }
has 'set modemmanager 1.24.2-2+surya11~t1 1.24.2-2+surya11' "$t/p2d" && has 'set libmm-glib0 1.24.2-2+surya3 1.24.2-2+surya11' "$t/p2d" &&
	has 'set gir1.2-modemmanager-1.0 1.24.2-2+surya3 1.24.2-2+surya11' "$t/p2d" && has 'set webkit 2.0+neo1 2.0+neo6' "$t/p2d" &&
	has 'rc 0' "$t/p2d" && lacks '^refuse' "$t/p2d" &&
	ok "ModemManager held at the S10e's builds: unheld by the pin, all three to +surya11 in the set" ||
	{ no "ModemManager held at +surya builds"; cat "$t/p2d"; }
grep -q '^Status: hold ok installed' "$t/dpkg/status" && [ "$(grep -c '^Status: hold ok installed' "$t/dpkg/status")" = 5 ] &&
	ok "ModemManager's preplan changed nothing: still held" || no "preplan changed ModemManager's holds"
cp "$t/status-before-mm" "$t/dpkg/status"
{ for p in $MM; do st "$p" 1.24.2-2; done; } >> "$t/dpkg/status"
sh "$HELPER" preplan "$t/p2d2" 1:0.1.7 > "$t/p2d2.log" 2>&1 || { no "preplan with Debian's ModemManager failed"; cat "$t/p2d2.log"; }
has 'set modemmanager 1.24.2-2 1.24.2-2+surya11' "$t/p2d2" && has 'set libmm-glib0 1.24.2-2 1.24.2-2+surya11' "$t/p2d2" &&
	has 'set gir1.2-modemmanager-1.0 1.24.2-2 1.24.2-2+surya11' "$t/p2d2" && has 'rc 0' "$t/p2d2" && lacks '^refuse' "$t/p2d2" &&
	ok "Debian's ModemManager, not held: all three to +surya11" || { no "Debian's ModemManager"; cat "$t/p2d2"; }
cp "$t/status-before-mm" "$t/dpkg/status"
{ for p in $MM; do st "$p" 1.24.2-2 hold; done; } >> "$t/dpkg/status"
sh "$HELPER" preplan "$t/p2d3" 1:0.1.7 > "$t/p2d3.log" 2>&1 || { no "preplan with Debian's ModemManager held failed"; cat "$t/p2d3.log"; }
lacks '^set modemmanager ' "$t/p2d3" && lacks '^set libmm-glib0 ' "$t/p2d3" && lacks '^set gir1.2-modemmanager' "$t/p2d3" &&
	has 'set vibeos 1:0.1.6 1:0.1.7' "$t/p2d3" && has 'rc 0' "$t/p2d3" && lacks '^refuse' "$t/p2d3" &&
	ok "a hold on Debian's ModemManager: kept, the rest of the update goes on" || { no "Debian's ModemManager held"; cat "$t/p2d3"; }
# the world as it was: no ModemManager
cp "$t/status-before-mm" "$t/dpkg/status"
for p in $MM; do rm -f "$D/pool/main/${p}_1.24.2-2_all.deb" "$V/pool/system/${p}_1.24.2-2+surya11_all.deb"; done
index "$D" sid main Debian; release "$D" sid Debian main
index "$V" forky system VibeOS; release "$V" forky VibeOS "main system"
apt-get -q update > "$t/update-mm.log" 2>&1 || { cat "$t/update-mm.log"; exit 1; }

# 3. no 0.1.7 Navi: refused, nothing removed
mksystem no "" ""
sh "$HELPER" preplan "$t/p3" 1:0.1.7 > /dev/null 2>&1 || true
has 'refuse removal vibeos-navi' "$t/p3" && ok "no Navi 0.1.7: refused, Navi named" || { no "Navi's removal"; cat "$t/p3"; }

# 4. a removal nobody replaces (Conflicts without Replaces): refused
mksystem yes "Conflicts: other" ""
sh "$HELPER" preplan "$t/p4" 1:0.1.7 > /dev/null 2>&1 || true
has 'refuse removal other' "$t/p4" && ok "a removal without a replacement: refused" || { no "unreplaced removal"; cat "$t/p4"; }

# 5. a dependency on a held Debian package's newer version: refused, the hold kept
mksystem yes "" "heldlib (>= 2.0)"
sh "$HELPER" preplan "$t/p5" 1:0.1.7 > /dev/null 2>&1 || true
grep -Eq '^refuse (held|resolve|missing)' "$t/p5" && lacks '^inst heldlib ' "$t/p5" &&
	ok "a held Debian package in the way: refused ($(grep '^refuse' "$t/p5" | head -1 | cut -c1-60))" ||
	{ no "held Debian package"; cat "$t/p5"; }

# 6. the steps once the keyring is in (its sources, WebKit unheld): system without keyring and device; device alone
mksystem yes "" ""
cp "$k/etc/apt/sources.list.d/vibeos.sources" "$t/etc/sources.list.d/vibeos.sources"
cp "$k/etc/apt/preferences.d/vibeos-builds.pref" "$t/etc/preferences.d/"
sed -i -e '/^Package: vibeos-archive-keyring$/,/^$/ s/^Version: .*/Version: 1:0.1.7/' \
	-e '/^Package: webkit$/,/^$/ s/^Status: hold/Status: install/' "$t/dpkg/status"
apt-get -q update > "$t/update.log" 2>&1 || { cat "$t/update.log"; exit 1; }
sh "$HELPER" plan "$t/p6" system
grep -q '^inst vibeos-app ' "$t/p6" && lacks '^inst vibeos-device-x ' "$t/p6" && lacks '^inst vibeos-archive-keyring ' "$t/p6" &&
	has 'rc 0' "$t/p6" && lacks '^refuse' "$t/p6" && ok "step system: without the device package" ||
	{ no "step system"; cat "$t/p6"; }
sh "$HELPER" plan "$t/p7" device
has 'inst vibeos-device-x 0.1.6 1:0.1.7' "$t/p7" && [ "$(grep -c '^inst ' "$t/p7")" = 1 ] && lacks '^refuse' "$t/p7" &&
	ok "step device: the device package alone" || { no "step device"; cat "$t/p7"; }
sh "$HELPER" index > "$t/index"
has 'libv 1:0.1.7' "$t/index" && has 'webkit 2.0+neo6' "$t/index" && has 'vibeos-device-x 1:0.1.7' "$t/index" &&
	lacks 'webkit 2.1' "$t/index" && lacks '1:0.1.6' "$t/index" && [ "$(wc -l < "$t/index")" = 8 ] &&
	ok "index: the system component's 8 packages, nothing of main or Debian" || { no "index"; cat "$t/index"; }
# the pin alone would not choose for the plan: Debian's newer webkit 2.1 is never taken
lacks '^inst webkit [^ ]* 2.1$' "$t/p6" && ok "Debian's newer WebKit not taken" || no "Debian's WebKit taken"

# 6b. App Installer first under the keyring's sources: the system component's 1:0.1.7 is newer but needs 0.1.7's libv,
#     which the apps pin: not alone, left to the plan; main's hotfix still installs alone. Held: nothing.
sp=$(sh "$HELPER" selfplan 2>&1)
[ "$sp" = 1:0.1.6+4 ] && has 'set vibeos-installer 1:0.1.6+3 1:0.1.7' "$t/p6" &&
	ok "App Installer first: 1:0.1.7 needs the release's libraries (the plan moves it), main's 1:0.1.6+4 alone" ||
	{ no "selfplan under the keyring's sources: '$sp'"; grep installer "$t/p6"; }
cp "$t/dpkg/status" "$t/status-6b"
sed -i '/^Package: vibeos-installer$/,/^$/ s/^Status: install/Status: hold/' "$t/dpkg/status"
sp=$(sh "$HELPER" selfplan 2>&1)
[ -z "$sp" ] && ok "App Installer first: held, it stays" || no "selfplan with App Installer held: '$sp'"
sed -i '/^Package: vibeos-installer$/,/^$/ s/^Version: .*/Version: 1:0.1.6+4/' "$t/status-6b"
cp "$t/status-6b" "$t/dpkg/status"
sp=$(sh "$HELPER" selfplan 2>&1)
[ -z "$sp" ] && ok "App Installer first: at main's newest, nothing" || no "selfplan at 1:0.1.6+4: '$sp'"
sed -i '/^Package: vibeos-installer$/,/^$/ s/^Version: .*/Version: 1:0.1.6+3/' "$t/dpkg/status"

# 6c. an app from Software (Navi from 0.3.0, as OBD2, Car, Podcasts, Getit and Racer): in the system component with the rest
#     of the release (its VibeOS libraries pinned exactly, as the apps'), never in the metapackage or an image. On a
#     phone that has it, it moves with the release (6 above); on one without it, the update never installs it, and
#     the rest of the plan is the same
cp "$t/dpkg/status" "$t/status-6c"
awk 'BEGIN { RS = ""; ORS = "\n\n" } !/^Package: vibeos-navi\n/' "$t/status-6c" > "$t/dpkg/status"
sh "$HELPER" plan "$t/p6c" system
has 'set vibeos-navi 1:0.1.6 1:0.1.7' "$t/p6" && grep -q '^inst vibeos-navi 1:0.1.6 1:0.1.7$' "$t/p6" &&
	lacks 'vibeos-navi' "$t/p6c" && grep -q '^inst vibeos-app ' "$t/p6c" && has 'set libv 1:0.1.6 1:0.1.7' "$t/p6c" &&
	has 'rc 0' "$t/p6c" && lacks '^refuse' "$t/p6c" &&
	ok "an app from Software (Navi): moved with the release where installed, never installed where it is not" ||
	{ no "an app from Software"; cat "$t/p6" "$t/p6c"; }
cp "$t/status-6c" "$t/dpkg/status"

# 6d. a library's new soname (onnxruntime 1.23.2's libonnxruntime1.23 for 1.32.0's libonnxruntime1.32, 0.3.1): the
#     release's app needs the new library, whose unversioned companion moves on, and the old library (it needs that
#     companion at its own version) goes: allowed, as its source's newer build comes in. Refused still when the one
#     removed is not a library (Section libs) or the new one is of another source
foo() {	# SECTION-OF-THE-OLD SOURCE-OF-THE-NEW: Debian's foo 1.0 and 2.0, the phone with 1.0, the app 1:0.1.7 needing libfoo2
	rm -f "$D"/pool/main/libfoo* "$D"/pool/main/foo-data*
	deb foo-data 1.0 "$D/pool/main" "Source: foo"; deb foo-data 2.0 "$D/pool/main" "Source: foo"
	deb libfoo1 1.0 "$D/pool/main" "Source: foo" "Section: $1" "Depends: foo-data (= 1.0)"
	deb libfoo2 2.0 "$D/pool/main" "Source: $2" "Section: libs" "Depends: foo-data (= 2.0)"
	index "$D" sid main Debian; release "$D" sid Debian main
	mksystem yes "" "libfoo2"
	cp "$t/status-6d" "$t/dpkg/status"
	printf 'Package: foo-data\nStatus: install ok installed\nPriority: optional\nSection: misc\nArchitecture: all\nSource: foo\nVersion: 1.0\nMaintainer: t <t@example.org>\nDescription: foo-data\n\n' >> "$t/dpkg/status"
	printf 'Package: libfoo1\nStatus: install ok installed\nPriority: optional\nSection: %s\nArchitecture: all\nSource: foo\nVersion: 1.0\nDepends: foo-data (= 1.0)\nMaintainer: t <t@example.org>\nDescription: libfoo1\n\n' "$1" >> "$t/dpkg/status"
	apt-get -q update > "$t/update.log" 2>&1 || { cat "$t/update.log"; exit 1; }
}
cp "$t/dpkg/status" "$t/status-6d"
foo libs foo
sh "$HELPER" plan "$t/p6d" system
has 'remv libfoo1 1.0 libfoo2' "$t/p6d" && grep -q '^inst libfoo2 - 2.0$' "$t/p6d" && grep -q '^inst foo-data 1.0 2.0$' "$t/p6d" &&
	lacks '^refuse' "$t/p6d" && has 'rc 0' "$t/p6d" &&
	ok "a library's new soname: the old one goes as its source's newer build comes in" || { no "a library's new soname"; cat "$t/p6d"; }
foo misc foo
sh "$HELPER" plan "$t/p6d2" system
has 'refuse removal libfoo1' "$t/p6d2" && ok "the same, the one removed not a library: refused" || { no "a non-library removal"; cat "$t/p6d2"; }
foo libs bar
sh "$HELPER" plan "$t/p6d3" system
has 'refuse removal libfoo1' "$t/p6d3" && ok "the same, the new library of another source: refused" || { no "another source's library"; cat "$t/p6d3"; }
# back as before: Debian without foo, 6's system component, the phone's status
rm -f "$D"/pool/main/libfoo* "$D"/pool/main/foo-data*
index "$D" sid main Debian; release "$D" sid Debian main
mksystem yes "" ""
cp "$t/status-6d" "$t/dpkg/status"
apt-get -q update > "$t/update.log" 2>&1 || { cat "$t/update.log"; exit 1; }

# 8. an install cut short (T3's kill): vibeos-app unpacked at 1:0.1.7 before its exact libv and Debian's libdeb 1.1,
# vibeos-navi half installed (dpkg keeps the old version until an unpack ends). With packages named, apt's solver gives
# up on that state: the plan refuses, nothing runs. --fix-broken alone would remove the half-installed Navi: refused,
# which is why the repair first unpacks Navi's candidate from apt's cache (dpkg, not testable here: below, the state it
# leaves). Then --fix-broken alone installs what vibeos-app and Navi need and configures them, removing nothing, and
# the plan moves the rest. A repair apt can only make by removing (a version no archive has) is refused.
cp "$t/dpkg/status" "$t/status-6"
sed -i -e '/^Package: vibeos-app$/,/^$/ { s/^Status: .*/Status: install ok unpacked/; s/^Version: .*/Version: 1:0.1.7/; s/^Depends: .*/Depends: libv (= 1:0.1.7), libdeb (>= 1.1)/ }' \
	-e '/^Package: vibeos-navi$/,/^$/ s/^Status: .*/Status: install ok half-installed/' "$t/dpkg/status"
sh "$HELPER" plan "$t/p8" > /dev/null 2>&1 || true
grep -q '^refuse' "$t/p8" && ok "cut inside the install: the named plan refuses (nothing would run)" ||
	{ no "the named plan on a cut install did not refuse"; cat "$t/p8"; }
sh "$HELPER" fixplan "$t/f8" > /dev/null 2>&1 || true
has 'refuse removal vibeos-navi' "$t/f8" && ok "--fix-broken alone with Navi half installed: its removal refused" ||
	{ no "a half-installed package's removal"; cat "$t/f8"; }
# what unpack_half leaves: Navi's candidate unpacked
sed -i -e '/^Package: vibeos-navi$/,/^$/ { s/^Status: .*/Status: install ok unpacked/; s/^Version: .*/Version: 1:0.1.7/; s/(= 1:0.1.6)/(= 1:0.1.7)/ }' "$t/dpkg/status"
sh "$HELPER" fixplan "$t/f9" > /dev/null 2>&1 || true
has 'inst libv 1:0.1.6 1:0.1.7' "$t/f9" && has 'inst libdeb 1.0 1.1' "$t/f9" && has 'rc 0' "$t/f9" &&
	has 'inst vibeos-installer 1:0.1.6+3 1:0.1.7' "$t/f9" &&
	lacks '^refuse' "$t/f9" && lacks '^remv' "$t/f9" && grep -q '^Conf vibeos-app ' "$t/f9.sim" && grep -q '^Conf vibeos-navi ' "$t/f9.sim" &&
	ok "the repair: libv and libdeb in (App Installer with libv), vibeos-app and Navi configured, nothing removed" ||
	{ no "the repair"; cat "$t/f9" "$t/f9.sim"; }
# the repair done
sed -i -e '/^Package: \(libv\|vibeos-navi\|vibeos-app\)$/,/^$/ { s/^Status: .*/Status: install ok installed/; s/^Version: 1:0.1.6$/Version: 1:0.1.7/ }' \
	-e '/^Package: vibeos-installer$/,/^$/ { s/^Version: .*/Version: 1:0.1.7/; s/(= 1:0.1.6)/(= 1:0.1.7)/ }' \
	-e '/^Package: libdeb$/,/^$/ s/^Version: .*/Version: 1.1/' "$t/dpkg/status"
sh "$HELPER" plan "$t/p9" > /dev/null 2>&1 || true
has 'set vibeos 1:0.1.6 1:0.1.7' "$t/p9" && has 'set vibeos-device-x 0.1.6 1:0.1.7' "$t/p9" && lacks '^set libv ' "$t/p9" &&
	lacks '^set vibeos-app ' "$t/p9" && has 'rc 0' "$t/p9" && lacks '^refuse' "$t/p9" &&
	ok "after the repair: the plan moves the rest" || { no "the plan after the repair"; cat "$t/p9"; }
cp "$t/status-6" "$t/dpkg/status"
sed -i -e '/^Package: vibeos-app$/,/^$/ { s/^Status: .*/Status: install ok unpacked/; s/^Version: .*/Version: 1:0.1.8/; s/^Depends: .*/Depends: libv (= 1:0.1.7), nowhere-lib/ }' "$t/dpkg/status"
sh "$HELPER" fixplan "$t/f10" > /dev/null 2>&1 || true
grep -q '^refuse removal' "$t/f10" && ok "a repair only a removal makes: refused ($(grep '^refuse' "$t/f10" | head -1 | cut -c1-50))" ||
	{ no "the repair's refusal"; cat "$t/f10" "$t/f10.sim"; }
cp "$t/status-6" "$t/dpkg/status"

# 7. the battery: 20 % on battery refused, 20 % on a charger, 50 %, no battery at all
pw=$t/power
mkdir -p "$pw/battery" "$pw/usb"
echo Battery > "$pw/battery/type"; echo 20 > "$pw/battery/capacity"; echo Discharging > "$pw/battery/status"
echo USB > "$pw/usb/type"; echo 0 > "$pw/usb/online"
VIBEOS_SU_POWER=$pw sh "$HELPER" check-power && no "20 % on battery allowed" || ok "20 % on battery: refused"
echo 1 > "$pw/usb/online"
VIBEOS_SU_POWER=$pw sh "$HELPER" check-power && ok "20 % on a charger: allowed" || no "20 % on a charger refused"
echo 0 > "$pw/usb/online"; echo 50 > "$pw/battery/capacity"
VIBEOS_SU_POWER=$pw sh "$HELPER" check-power && ok "50 %: allowed" || no "50 % refused"
VIBEOS_SU_POWER=$t/nothing sh "$HELPER" check-power && ok "no battery: allowed" || no "no battery refused"

# the progress: apt_run itself (cut out of the helper) over a made-up apt-get that reports its debs downloaded at
# 100 %, as apt does for debs it has, and then dpkg's progress. Every percent it writes, in order.
printf '%s\n' 'printf "dlstatus:1:0.0:Retrieving file 1\ndlstatus:1:100.0:Downloaded\npmstatus:a:0.0:Preparing\npmstatus:a:50.0:Unpacking a\npmstatus:a:100.0:Installed a\n" >&3' > "$t/fake-apt"
{
	echo 'RUN=$1; S_PERCENT=0 S_DETAIL=; status_write() { printf "%s " "$S_PERCENT"; }'
	sed -n '/^apt_run() {/,/^}/p' "$HELPER"
	echo 'APTGET="sh $2"; apt_run 45 90 system install a; echo; S_PERCENT=0; apt_run 10 45 download install a; echo'
} > "$t/apt-run.sh"
grep -q '^apt_run() {' "$t/apt-run.sh" || no "apt_run not found in the helper"
prog=$(sh "$t/apt-run.sh" "$t" "$t/fake-apt" 2>&1 | tr '\n' '/')
[ "$prog" = "45 67 90 /10 45 /" ] && ok "progress: install 45 67 90, download 10 45" || no "progress: $prog"

# 10. the restart rule: dpkg's list against a snapshot (restart-check), on a copy of the phone's status
rs=$t/rs
mkdir -p "$rs/dpkg/updates" "$rs/proc/41"
cp "$t/dpkg/status" "$rs/dpkg/status"
{ st libwebkitgtk-6.0-4 2.50.0-1+neo1; st gnome-shell-extension-vibeos 1:0.1.6; } >> "$rs/dpkg/status"
rcheck() { VIBEOS_SU_ADMINDIR=$rs/dpkg VIBEOS_SU_PROC=$rs/proc sh "$HELPER" restart-check "$rs/before"; }
setver() { sed -i "/^Package: $1\$/,/^\$/ s/^Version: .*/Version: $2/" "$rs/dpkg/status"; }
VIBEOS_SU_ADMINDIR=$rs/dpkg sh "$HELPER" snapshot > "$rs/before"
[ "$(rcheck)" = no ] && ok "restart: nothing changed, none" || no "restart with nothing changed: $(rcheck)"
setver vibeos-installer 1:0.1.6+4; setver vibeos-app 1:0.1.7
[ "$(rcheck)" = no ] && ok "restart: App Installer and an app, none" || no "restart for App Installer and an app: $(rcheck)"
# WebKit replaced: a restart only while a process has the old library loaded
setver libwebkitgtk-6.0-4 2.50.0-1+neo6
printf '%s
' '7f00-7f10 r-xp 00000000 fe:01 12 /usr/lib/aarch64-linux-gnu/libwebkitgtk-6.0.so.4.13.5' > "$rs/proc/41/maps"
[ "$(rcheck)" = no ] && ok "restart: WebKit replaced, loaded only as the new file, none" || no "restart for WebKit not in use: $(rcheck)"
printf '%s
' '7f00-7f10 r-xp 00000000 fe:01 11 /usr/lib/aarch64-linux-gnu/libwebkitgtk-6.0.so.4.13.4 (deleted)' > "$rs/proc/41/maps"
[ "$(rcheck)" = "yes libwebkitgtk-6.0-4" ] && ok "restart: WebKit replaced while loaded, yes" || no "restart for WebKit in use: $(rcheck)"
: > "$rs/proc/41/maps"
setver vibeos-device-x 1:0.1.7
[ "$(rcheck)" = "yes vibeos-device-x" ] && ok "restart: the device package, yes" || no "restart for the device package: $(rcheck)"
setver vibeos-device-x 0.1.6
st linux-image-7.2.15-r8s 7.2.15-1 >> "$rs/dpkg/status"
[ "$(rcheck)" = "yes linux-image-7.2.15-r8s" ] && ok "restart: a kernel installed, yes" || no "restart for a kernel: $(rcheck)"
sed -i '/^Package: linux-image-7.2.15-r8s$/,/^$/d; /^Package: gnome-shell-extension-vibeos$/,/^$/d' "$rs/dpkg/status"
[ "$(rcheck)" = "yes gnome-shell-extension-vibeos" ] && ok "restart: the shell extension removed, yes" ||
	no "restart for the extension's removal: $(rcheck)"
# the phones' shell as a package (vibeos-mobile-shell), moved alone: it loads only with the next session
st vibeos-mobile-shell 51.1.mobile.22-1+vibeos1 >> "$rs/dpkg/status"
VIBEOS_SU_ADMINDIR=$rs/dpkg sh "$HELPER" snapshot > "$rs/before"
setver vibeos-mobile-shell 51.1.mobile.22-1+vibeos2
[ "$(rcheck)" = "yes vibeos-mobile-shell" ] && ok "restart: the mobile shell alone, yes" ||
	no "restart for the mobile shell: $(rcheck)"
rm -f "$rs/before"
[ "$(rcheck)" = yes ] && ok "restart: no snapshot (an update an older helper began), yes" || no "restart without a snapshot: $(rcheck)"

# 10b. GNOME Software retired (retire-check), on a copy of the phone's status with the phones' set (it, -common, the deb
#      and fwupd plugins; gstreamer's packagekit only recommends it)
g=$t/gs
mkdir -p "$g/dpkg/updates" "$g/lib"
sed "s|$t/dpkg/status|$g/dpkg/status|" "$t/apt.conf" > "$g/apt.conf"
gsphone() {	# EXTRA-STANZAS...
	cp "$t/dpkg/status" "$g/dpkg/status"
	{ st gnome-software 51.0-1 install "gnome-software-common, gnome-software-plugin-deb | gnome-software-plugin"
	  st gnome-software-common 51.0-1
	  st gnome-software-plugin-deb 51.0-1 install gnome-software; st gnome-software-plugin-fwupd 51.0-1 install gnome-software
	  printf 'Package: gstreamer1.0-packagekit\nStatus: install ok installed\nPriority: optional\nArchitecture: all\n'
	  printf 'Version: 1.4.1-1\nRecommends: gnome-software\nMaintainer: t <t@example.org>\nDescription: g\n\n'
	  for x in "$@"; do printf '%s\n\n' "$x"; done; } >> "$g/dpkg/status"
}
rcheck_gs() { APT_CONFIG=$g/apt.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out"; cat "$g/out"; }
GS4="gnome-software gnome-software-common gnome-software-plugin-deb gnome-software-plugin-fwupd"
gsphone
[ "$(rcheck_gs)" = "remove $GS4" ] && ok "retire: the phones' set, all four removed" || no "retire, the phones' set: $(rcheck_gs)"
gsphone "Package: gnome-core
Status: install ok installed
Priority: optional
Architecture: all
Version: 1:51+2
Depends: gnome-software (>= 51)
Maintainer: t <t@example.org>
Description: c"
[ "$(rcheck_gs)" = "keep needed gnome-core" ] && ok "retire: gnome-core needs it, kept (gnome-core named)" ||
	no "retire with gnome-core: $(rcheck_gs)"
gsphone; sed -i '/^Package: gnome-software$/,/^$/ s/^Status: install ok installed$/Status: hold ok installed/' "$g/dpkg/status"
[ "$(rcheck_gs)" = "keep held gnome-software" ] && ok "retire: held by the owner, kept" || no "retire, held: $(rcheck_gs)"
gsphone; : > "$g/lib/retired-gnome-software"
[ "$(rcheck_gs)" = "keep stamped" ] && ok "retire: stamped (done once), kept" || no "retire, stamped: $(rcheck_gs)"
rm -f "$g/lib/retired-gnome-software"; cp "$t/dpkg/status" "$g/dpkg/status"
[ "$(rcheck_gs)" = "keep none" ] && ok "retire: not installed, nothing to do" || no "retire, none installed: $(rcheck_gs)"

# 10c. Debian's mpv retired (retire-check FILE mpv), on a phone (the status has vibeos-device-x): the images up to 0.1.7
#      installed mpv beside the Video Player, which needs libmpv2 alone
mphone() {	# EXTRA-STANZAS...
	cp "$t/dpkg/status" "$g/dpkg/status"
	{ st libmpv2 0.42.0-3; st mpv 0.42.0-3 install "libmpv2 (>= 0.42.0)"; st vibeos-video 1:0.1.8 install libmpv2
	  for x in "$@"; do printf '%s\n\n' "$x"; done; } >> "$g/dpkg/status"
}
rcheck_mpv() { APT_CONFIG=$g/apt.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" mpv; cat "$g/out"; }
mphone
[ "$(rcheck_mpv)" = "remove mpv" ] && ok "retire mpv: a phone, mpv alone removed (libmpv2 and the Video Player stay)" ||
	no "retire mpv, a phone: $(rcheck_mpv)"
[ "$(rcheck_gs)" = "keep none" ] && ok "retire mpv: GNOME Software's check unchanged by it" || no "retire, gs beside mpv: $(rcheck_gs)"
mphone "Package: celluloid
Status: install ok installed
Priority: optional
Architecture: all
Version: 0.29-1
Depends: mpv
Maintainer: t <t@example.org>
Description: c"
[ "$(rcheck_mpv)" = "keep needed celluloid" ] && ok "retire mpv: another app needs it, kept (named)" ||
	no "retire mpv with celluloid: $(rcheck_mpv)"
mphone; sed -i '/^Package: mpv$/,/^$/ s/^Status: install ok installed$/Status: hold ok installed/' "$g/dpkg/status"
[ "$(rcheck_mpv)" = "keep held mpv" ] && ok "retire mpv: held by the owner, kept" || no "retire mpv, held: $(rcheck_mpv)"
mphone; : > "$g/lib/retired-mpv"
[ "$(rcheck_mpv)" = "keep stamped" ] && ok "retire mpv: stamped (done once), kept" || no "retire mpv, stamped: $(rcheck_mpv)"
rm -f "$g/lib/retired-mpv"
mphone; sed -i '/^Package: vibeos-device-x$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_mpv)" = "keep desktop" ] && [ ! -e "$g/lib/retired-mpv" ] && ok "retire mpv: no device package (a desktop), kept, not stamped" ||
	no "retire mpv, a desktop: $(rcheck_mpv)"
cp "$t/dpkg/status" "$g/dpkg/status"
[ "$(rcheck_mpv)" = "keep none" ] && ok "retire mpv: not installed, nothing to do" || no "retire mpv, none installed: $(rcheck_mpv)"

# 10d. GNOME's Image Viewer retired (retire-check FILE loupe), on a phone with the Gallery: the images up to 0.2.4
#      installed loupe, which gnome-core needs (gone from the images) and glycin's loaders serve (they stay)
lphone() {	# EXTRA-STANZAS...
	cp "$t/dpkg/status" "$g/dpkg/status"
	{ st glycin-loaders 2.2.3+ds-1; st loupe 51.2-1 install glycin-loaders; st vibeos-gallery 1:0.2.5
	  for x in "$@"; do printf '%s\n\n' "$x"; done; } >> "$g/dpkg/status"
}
rcheck_loupe() { APT_CONFIG=$g/apt.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" loupe; cat "$g/out"; }
lphone
[ "$(rcheck_loupe)" = "remove loupe" ] && ok "retire loupe: a phone with the Gallery, loupe alone removed (its loaders stay)" ||
	no "retire loupe, a phone: $(rcheck_loupe)"
[ "$(rcheck_mpv)" = "keep none" ] && [ "$(rcheck_gs)" = "keep none" ] && ok "retire loupe: the other checks unchanged by it" ||
	no "retire, mpv and gs beside loupe: $(rcheck_mpv), $(rcheck_gs)"
lphone "Package: gnome-core
Status: install ok installed
Priority: optional
Architecture: all
Version: 1:51+2
Depends: loupe
Maintainer: t <t@example.org>
Description: c"
[ "$(rcheck_loupe)" = "keep needed gnome-core" ] && ok "retire loupe: gnome-core needs it, kept (named)" ||
	no "retire loupe with gnome-core: $(rcheck_loupe)"
lphone; sed -i '/^Package: loupe$/,/^$/ s/^Status: install ok installed$/Status: hold ok installed/' "$g/dpkg/status"
[ "$(rcheck_loupe)" = "keep held loupe" ] && ok "retire loupe: held by the owner, kept" || no "retire loupe, held: $(rcheck_loupe)"
lphone; : > "$g/lib/retired-loupe"
[ "$(rcheck_loupe)" = "keep stamped" ] && ok "retire loupe: stamped (done once), kept" || no "retire loupe, stamped: $(rcheck_loupe)"
rm -f "$g/lib/retired-loupe"
lphone; sed -i '/^Package: vibeos-gallery$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_loupe)" = "keep nogallery" ] && [ ! -e "$g/lib/retired-loupe" ] && ok "retire loupe: no Gallery yet, kept, not stamped" ||
	no "retire loupe, no Gallery: $(rcheck_loupe)"
lphone; sed -i '/^Package: vibeos-device-x$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_loupe)" = "keep desktop" ] && [ ! -e "$g/lib/retired-loupe" ] && ok "retire loupe: no device package (a desktop), kept, not stamped" ||
	no "retire loupe, a desktop: $(rcheck_loupe)"
cp "$t/dpkg/status" "$g/dpkg/status"; { st vibeos-gallery 1:0.2.5; } >> "$g/dpkg/status"
[ "$(rcheck_loupe)" = "keep none" ] && ok "retire loupe: not installed, nothing to do" || no "retire loupe, none installed: $(rcheck_loupe)"

# 10e. GNOME's Papers retired (retire-check FILE papers), on a phone with Documents installed: Papers, -common and its
#      two libraries; the GNOME print portal only recommends it
pphone() {	# EXTRA-STANZAS...
	cp "$t/dpkg/status" "$g/dpkg/status"
	{ st libppsdocument-4.0-6 49.8-2; st libppsview-4.0-5 49.8-2 install libppsdocument-4.0-6; st papers-common 49.8-2
	  st papers 49.8-2 install "libppsdocument-4.0-6 (= 49.8-2), libppsview-4.0-5 (= 49.8-2), papers-common (>= 49.8-2)"
	  st vibeos-documents 1:0.2.5
	  printf 'Package: xdg-desktop-portal-gnome\nStatus: install ok installed\nPriority: optional\nArchitecture: all\n'
	  printf 'Version: 50.1-1\nRecommends: papers\nMaintainer: t <t@example.org>\nDescription: p\n\n'
	  for x in "$@"; do printf '%s\n\n' "$x"; done; } >> "$g/dpkg/status"
}
rcheck_pp() { APT_CONFIG=$g/apt.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" papers; cat "$g/out"; }
PP4="libppsdocument-4.0-6 libppsview-4.0-5 papers papers-common"
pphone
[ "$(rcheck_pp)" = "remove $PP4" ] && ok "retire papers: a phone with Documents, Papers and its libraries removed" ||
	no "retire papers, a phone: $(rcheck_pp)"
[ "$(rcheck_mpv)" = "keep none" ] && ok "retire papers: mpv's check unchanged by it" || no "retire, mpv beside papers: $(rcheck_mpv)"
pphone "Package: gnome-core
Status: install ok installed
Priority: optional
Architecture: all
Version: 1:51+2
Depends: papers (>= 49)
Maintainer: t <t@example.org>
Description: c"
[ "$(rcheck_pp)" = "keep needed gnome-core" ] && ok "retire papers: gnome-core needs it, kept (named)" ||
	no "retire papers with gnome-core: $(rcheck_pp)"
pphone; sed -i '/^Package: vibeos-documents$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_pp)" = "keep without vibeos-documents" ] && [ ! -e "$g/lib/retired-papers" ] &&
	ok "retire papers: Documents not installed, kept, not stamped" || no "retire papers without Documents: $(rcheck_pp)"
pphone; sed -i '/^Package: vibeos-device-x$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_pp)" = "keep desktop" ] && ok "retire papers: no device package (a desktop), kept" ||
	no "retire papers, a desktop: $(rcheck_pp)"
pphone; : > "$g/lib/retired-papers"
[ "$(rcheck_pp)" = "keep stamped" ] && ok "retire papers: stamped (done once), kept" || no "retire papers, stamped: $(rcheck_pp)"
rm -f "$g/lib/retired-papers"
cp "$t/dpkg/status" "$g/dpkg/status"
[ "$(rcheck_pp)" = "keep without vibeos-documents" ] && ok "retire papers: nothing installed, Documents neither: kept" ||
	no "retire papers, none installed: $(rcheck_pp)"

# 10f. both viewers on one phone (the images up to 0.2.4 had both), with the Gallery and Documents: each goes on its own;
#      one held keeps itself only
bphone() {
	pphone
	{ st glycin-loaders 2.2.3+ds-1; st loupe 51.2-1 install glycin-loaders; st vibeos-gallery 1:0.2.5; } >> "$g/dpkg/status"
}
bphone
[ "$(rcheck_loupe)" = "remove loupe" ] && [ "$(rcheck_pp)" = "remove $PP4" ] &&
	ok "retire both: a phone with loupe and papers, each removed (with the Gallery and Documents)" ||
	no "retire both viewers: $(rcheck_loupe), $(rcheck_pp)"
bphone; sed -i '/^Package: papers$/,/^$/ s/^Status: install ok installed$/Status: hold ok installed/' "$g/dpkg/status"
[ "$(rcheck_loupe)" = "remove loupe" ] && [ "$(rcheck_pp)" = "keep held papers" ] &&
	ok "retire both: papers held, loupe still removed" || no "retire both, papers held: $(rcheck_loupe), $(rcheck_pp)"
bphone; sed -i '/^Package: vibeos-gallery$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_loupe)" = "keep nogallery" ] && [ "$(rcheck_pp)" = "remove $PP4" ] &&
	ok "retire both: no Gallery, loupe kept, papers still removed" || no "retire both, no Gallery: $(rcheck_loupe), $(rcheck_pp)"

# 10g. GNOME's file previewer retired (retire-check FILE sushi), on a phone: sushi 51's LibreOfficeKit chain (its
#      introspection, LibreOfficeKit, LibreOffice's core, -common, ure), automatic, goes with it; nautilus only recommends
#      it; gjs, installed by hand, and an old library autoremove would take already stay
sushi_auto="gir1.2-lokdocview-0.1 liblibreofficekitgtk libreoffice-core libreoffice-common ure gir1.2-gtksource-5 oldlib gjs"
sphone() {	# EXTRA-STANZAS...
	cp "$t/dpkg/status" "$g/dpkg/status"
	{ st ure 4:26.8.3.1-3; st libreoffice-common 4:26.8.3.1-3
	  st libreoffice-core 4:26.8.3.1-3 install "libreoffice-common (= 4:26.8.3.1-3), ure"
	  st liblibreofficekitgtk 4:26.8.3.1-3 install libreoffice-core; st gir1.2-lokdocview-0.1 4:26.8.3.1-3 install liblibreofficekitgtk
	  st gir1.2-gtksource-5 5.22.1-1; st gjs 1.86.0-1; st oldlib 1.0-1
	  st gnome-sushi 51.2-1 install "gir1.2-lokdocview-0.1, gir1.2-gtksource-5, gjs"
	  printf 'Package: nautilus\nStatus: install ok installed\nPriority: optional\nArchitecture: all\n'
	  printf 'Version: 51.0.1-3\nRecommends: gnome-sushi\nMaintainer: t <t@example.org>\nDescription: n\n\n'
	  for x in "$@"; do printf '%s\n\n' "$x"; done; } >> "$g/dpkg/status"
	# what apt installed for others (gjs by hand: not here)
	for p in $sushi_auto; do [ "$p" = gjs ] || printf 'Package: %s\nArchitecture: all\nAuto-Installed: 1\n\n' "$p"; done > "$g/extended_states"
}
{ cat "$g/apt.conf"; printf 'Dir::State::extended_states "%s";\n' "$g/extended_states"; } > "$g/apt-sushi.conf"
rcheck_su() { APT_CONFIG=$g/apt-sushi.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" sushi; cat "$g/out"; }
SU6="gir1.2-gtksource-5 gir1.2-lokdocview-0.1 gnome-sushi liblibreofficekitgtk libreoffice-common libreoffice-core ure"
sphone
[ "$(rcheck_su)" = "remove $SU6" ] &&
	ok "retire sushi: a phone, it and what only it keeps removed (nautilus, gjs by hand and the old library stay)" ||
	no "retire sushi, a phone: $(rcheck_su)"
[ "$(APT_CONFIG=$g/apt-sushi.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" papers; cat "$g/out")" = "keep without vibeos-documents" ] &&
	ok "retire sushi: Papers' check unchanged by it" || no "retire, papers beside sushi: $(cat "$g/out")"
sphone "Package: libreoffice-writer
Status: install ok installed
Priority: optional
Architecture: all
Version: 4:26.8.3.1-3
Depends: libreoffice-core (= 4:26.8.3.1-3)
Maintainer: t <t@example.org>
Description: w"
[ "$(rcheck_su)" = "remove gir1.2-gtksource-5 gir1.2-lokdocview-0.1 gnome-sushi liblibreofficekitgtk" ] &&
	ok "retire sushi: the owner's own Writer keeps LibreOffice's core, -common and ure; sushi still goes" ||
	no "retire sushi with Writer: $(rcheck_su)"
sphone "Package: gnome-core
Status: install ok installed
Priority: optional
Architecture: all
Version: 1:51+2
Depends: gnome-sushi (>= 50)
Maintainer: t <t@example.org>
Description: c"
[ "$(rcheck_su)" = "keep needed gnome-core" ] && ok "retire sushi: gnome-core needs it, kept (named)" ||
	no "retire sushi with gnome-core: $(rcheck_su)"
sphone; sed -i '/^Package: gnome-sushi$/,/^$/ s/^Status: install ok installed$/Status: hold ok installed/' "$g/dpkg/status"
[ "$(rcheck_su)" = "keep held gnome-sushi" ] && ok "retire sushi: held by the owner, kept" || no "retire sushi, held: $(rcheck_su)"
sphone; : > "$g/lib/retired-sushi"
[ "$(rcheck_su)" = "keep stamped" ] && ok "retire sushi: stamped (done once), kept" || no "retire sushi, stamped: $(rcheck_su)"
rm -f "$g/lib/retired-sushi"
sphone; sed -i '/^Package: vibeos-device-x$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_su)" = "keep desktop" ] && [ ! -e "$g/lib/retired-sushi" ] && ok "retire sushi: no device package (a desktop), kept, not stamped" ||
	no "retire sushi, a desktop: $(rcheck_su)"
cp "$t/dpkg/status" "$g/dpkg/status"; : > "$g/extended_states"
[ "$(rcheck_su)" = "keep none" ] && ok "retire sushi: not installed, nothing to do" || no "retire sushi, none installed: $(rcheck_su)"

# 10h. what the images leave out since image/kit/slim-remove, group by group (retire-check FILE GROUP), on a phone: vim
#      with xxd (automatic, only vim-common needs it); printing with the automatic packages only it keeps (Ghostscript's
#      libijs) but ssl-cert and a typelib, which stay; GNOME's wallpapers; a group another package needs, kept, the
#      others still going; vim kept beside a full vim, and on a desktop
gphone() {	# EXTRA-STANZAS...
	cp "$t/dpkg/status" "$g/dpkg/status"
	{ st xxd 2:9.2.0858-1; st vim-common 2:9.2.0858-1 install xxd; st vim-tiny 2:9.2.0858-1 install "vim-common (= 2:9.2.0858-1)"
	  st ssl-cert 1.1.3; st gir1.2-secret-1 0.21.7-2; st libijs-0.35 0.35-16; st libgs10 10.06.0~dfsg-2 install libijs-0.35
	  st ghostscript 10.06.0~dfsg-2 install libgs10; st cups-daemon 2.4.16-1 install "ssl-cert, gir1.2-secret-1"
	  st cups 2.4.16-1 install "cups-daemon, ghostscript"; st gnome-backgrounds 50.0-1
	  for x in "$@"; do printf '%s\n\n' "$x"; done; } >> "$g/dpkg/status"
	for p in xxd ssl-cert gir1.2-secret-1 libijs-0.35 libgs10 ghostscript cups-daemon; do
		printf 'Package: %s\nArchitecture: all\nAuto-Installed: 1\n\n' "$p"; done > "$g/extended_states"
}
rcheck_grp() { APT_CONFIG=$g/apt-sushi.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" "$1"; cat "$g/out"; }
gphone
[ "$(rcheck_grp vim)" = "remove vim-common vim-tiny xxd" ] && ok "retire vim: a phone, vim-tiny and vim-common removed, with xxd only they keep" ||
	no "retire vim, a phone: $(rcheck_grp vim)"
[ "$(rcheck_grp printing)" = "remove cups cups-daemon ghostscript libgs10 libijs-0.35" ] &&
	ok "retire printing: CUPS and Ghostscript removed with the library only they keep; ssl-cert and the typelib stay" ||
	no "retire printing, a phone: $(rcheck_grp printing)"
[ "$(rcheck_grp wallpapers)" = "remove gnome-backgrounds" ] && ok "retire wallpapers: GNOME's wallpapers removed" ||
	no "retire wallpapers, a phone: $(rcheck_grp wallpapers)"
[ "$(rcheck_grp fwupd)" = "keep none" ] && ok "retire fwupd: not installed, nothing to do" || no "retire fwupd, none installed: $(rcheck_grp fwupd)"
[ "$(rcheck_su)" = "keep none" ] && ok "retire groups: the file previewer's check unchanged by them" || no "retire, sushi beside the groups: $(rcheck_su)"
gphone; sed -i '/^Package: xxd$/,/^$/d' "$g/extended_states"
[ "$(rcheck_grp vim)" = "remove vim-common vim-tiny" ] && ok "retire vim: xxd installed by hand stays" ||
	no "retire vim, xxd by hand: $(rcheck_grp vim)"
gphone "Package: vim-nox
Status: install ok installed
Priority: optional
Architecture: all
Version: 2:9.2.0858-1
Depends: vim-common (= 2:9.2.0858-1)
Maintainer: t <t@example.org>
Description: v"
[ "$(rcheck_grp vim)" = "keep fullvim vim-nox" ] && [ ! -e "$g/lib/retired-vim" ] &&
	ok "retire vim: a full vim installed (vim-nox), vim-tiny and vim-common kept, not stamped" || no "retire vim beside vim-nox: $(rcheck_grp vim)"
gphone "Package: printer-driver-x
Status: install ok installed
Priority: optional
Architecture: all
Version: 1.0
Depends: cups-daemon
Maintainer: t <t@example.org>
Description: p"
[ "$(rcheck_grp printing)" = "keep needed printer-driver-x" ] && [ "$(rcheck_grp wallpapers)" = "remove gnome-backgrounds" ] &&
	[ "$(rcheck_grp vim)" = "remove vim-common vim-tiny xxd" ] &&
	ok "retire printing: a driver someone installed needs CUPS, printing kept (named); vim and the wallpapers still go" ||
	no "retire printing with a driver: $(rcheck_grp printing), $(rcheck_grp wallpapers)"
gphone; sed -i '/^Package: gnome-backgrounds$/,/^$/ s/^Status: install ok installed$/Status: hold ok installed/' "$g/dpkg/status"
[ "$(rcheck_grp wallpapers)" = "keep held gnome-backgrounds" ] && ok "retire wallpapers: held by the owner, kept" ||
	no "retire wallpapers, held: $(rcheck_grp wallpapers)"
gphone; : > "$g/lib/retired-vim"
[ "$(rcheck_grp vim)" = "keep stamped" ] && ok "retire vim: stamped (done once), kept" || no "retire vim, stamped: $(rcheck_grp vim)"
rm -f "$g/lib/retired-vim"
gphone; sed -i '/^Package: vibeos-device-x$/,/^$/d' "$g/dpkg/status"
[ "$(rcheck_grp vim)" = "keep desktop" ] && [ "$(rcheck_grp printing)" = "keep desktop" ] && [ ! -e "$g/lib/retired-vim" ] &&
	ok "retire groups: no device package (a desktop), vim and printing kept, not stamped" || no "retire groups, a desktop: $(rcheck_grp vim)"
[ "$(APT_CONFIG=$g/apt-sushi.conf VIBEOS_SU_ADMINDIR=$g/dpkg VIBEOS_SU_LIB=$g/lib sh "$HELPER" retire-check "$g/out" nosuchgroup 2>&1)" = "retire-check: no such group: nosuchgroup" ] &&
	ok "retire-check: a group it does not know, refused" || no "retire-check, an unknown group"
cp "$t/dpkg/status" "$g/dpkg/status"; : > "$g/extended_states"

# 11. run() itself, end to end: root of a user namespace of its own (or root already), apt and dpkg installing into a
#     root of the test's own (--root), a phone of 0.1.7 (main and system named). The helper is App Installer's own file
#     in that root, each version's copy saying whose it is.
E=$t/e2e
ns=unshare\ -r
[ "$(id -u)" != 0 ] || ns=
if [ -n "$ns" ] && ! unshare -r true 2> /dev/null; then
	echo "skip: run() end to end (no user namespace here)"
else
	R=$E/root W=$E/vibeos
	mkdir -p "$R/var/lib/dpkg/info" "$R/var/lib/dpkg/updates" "$R/var/lib/dpkg/triggers" "$E/etc/sources.list.d" "$E/etc/preferences.d" \
		"$E/etc/apt.conf.d" "$E/lists/partial" "$E/cache/archives/partial" "$E/run" "$E/lib" "$E/tmp" "$E/proc" \
		"$W/pool/main" "$W/pool/system"
	: > "$R/var/lib/dpkg/status"
	# hdeb VERSION: App Installer with the helper, its copy saying "helper of App Installer VERSION" when it starts
	hdeb() {
		d=$t/build/installer-$1; mkdir -p "$d/DEBIAN" "$d/usr/libexec"
		sed "/^set -u\$/a echo \"vibeos-system-update: helper of App Installer $1\"" "$HELPER" > "$d/usr/libexec/vibeos-system-update"
		chmod 0755 "$d/usr/libexec/vibeos-system-update"
		printf 'Package: vibeos-installer\nVersion: %s\nArchitecture: all\nMaintainer: t <t@example.org>\nDepends: libv (= 1:0.1.7)\nDescription: i\n' \
			"$1" > "$d/DEBIAN/control"
		dpkg-deb --root-owner-group -b -Zgzip "$d" "$W/pool/system/vibeos-installer_$(echo "$1" | tr : _)_all.deb" > /dev/null
	}
	reindex() { index "$W" forky main VibeOS; index "$W" forky system VibeOS; release "$W" forky VibeOS "main system"; }
	# gdeb NAME DEPENDS [CONFFILE] [PRERM-EXIT]: GNOME Software's kind, with a conffile or a prerm that fails
	gdeb() {
		d=$t/build/g-$1; mkdir -p "$d/DEBIAN"
		printf 'Package: %s\nVersion: 51.0-1\nArchitecture: all\nMaintainer: t <t@example.org>\n%sDescription: g\n' \
			"$1" "${2:+Depends: $2
}" > "$d/DEBIAN/control"
		if [ -n "${3:-}" ]; then mkdir -p "$d${3%/*}"; echo x > "$d$3"; echo "$3" > "$d/DEBIAN/conffiles"; fi
		if [ -n "${4:-}" ]; then printf '#!/bin/sh\nexit %s\n' "$4" > "$d/DEBIAN/prerm"; chmod 0755 "$d/DEBIAN/prerm"; fi
		dpkg-deb --root-owner-group -b -Zgzip "$d" "$W/pool/main/$1_51.0-1_all.deb" > /dev/null
	}
	gdeb gnome-software "gnome-software-common, gnome-software-plugin-deb | gnome-software-plugin" \
		/etc/xdg/autostart/org.gnome.Software.desktop
	gdeb gnome-software-common ""; gdeb apt-config-icons ""
	gdeb gnome-software-plugin-deb "gnome-software, apt-config-icons"
	gdeb gnome-software-plugin-flatpak gnome-software "" 1
	gdeb gnome-core gnome-software
	gdeb libmpv2 ""; gdeb mpv libmpv2; gdeb vibeos-video libmpv2
	# GNOME's viewers of the images up to 0.2.4, and the apps in their place
	gdeb glycin-loaders ""; gdeb loupe glycin-loaders; gdeb vibeos-gallery ""
	gdeb libppsdocument-4.0-6 ""; gdeb libppsview-4.0-5 libppsdocument-4.0-6; gdeb papers-common ""
	gdeb papers "libppsdocument-4.0-6, libppsview-4.0-5, papers-common"; gdeb vibeos-documents ""
	# GNOME's file previewer of 51, with LibreOfficeKit's chain
	gdeb ure ""; gdeb libreoffice-common ""; gdeb libreoffice-core "libreoffice-common, ure"
	gdeb liblibreofficekitgtk libreoffice-core; gdeb gir1.2-lokdocview-0.1 liblibreofficekitgtk; gdeb gnome-sushi gir1.2-lokdocview-0.1
	# vim as the images up to 0.3.0 had it (xxd automatic), and the build's hidden copy of its desktop file
	gdeb xxd ""; gdeb vim-common xxd; gdeb vim-tiny vim-common
	mkdir -p "$E/apps"
	printf '[Desktop Entry]\nNoDisplay=true\nName=Vim\nTryExec=vim\nExec=vim %%F\nTerminal=true\n' > "$E/apps/vim.desktop"
	printf '[Desktop Entry]\nName=Other\nExec=other\n' > "$E/apps/other.desktop"
	deb libv 1:0.1.7 "$W/pool/system"; deb vibeos-device-x 1:0.1.7 "$W/pool/system"; hdeb 1:0.1.7; reindex
	printf 'Types: deb\nURIs: file:%s\nSuites: forky\nComponents: main system\nTrusted: yes\n' "$W" > "$E/etc/sources.list.d/vibeos.sources"
	cat > "$E/apt.conf" <<CONF
Dir "$E/"; Dir::State "$E/"; Dir::State::lists "$E/lists/"; Dir::State::status "$R/var/lib/dpkg/status";
Dir::Cache "$E/cache/"; Dir::Cache::archives "$E/cache/archives/"; Dir::Etc "$E/etc/";
Dir::Etc::sourcelist "/dev/null"; Dir::Etc::sourceparts "$E/etc/sources.list.d/";
Dir::Etc::preferencesparts "$E/etc/preferences.d/"; Dir::Etc::parts "$E/etc/apt.conf.d/"; Dir::Log "$E/";
APT::Architecture "arm64"; APT::Architectures { "arm64"; }; Acquire::Languages "none";
Debug::NoLocking "true"; APT::Sandbox::User "root"; Dir::Cache::pkgcache ""; Dir::Cache::srcpkgcache "";
DPkg::Options { "--root=$R"; "--log=$E/dpkg.log"; "--force-bad-path"; "--force-script-chrootless"; };
CONF
	# as root of the namespace, with the helper's places the test's own
	asroot() {
		$ns env APT_CONFIG="$E/apt.conf" VIBEOS_SU_ADMINDIR="$R/var/lib/dpkg" VIBEOS_SU_RUN="$E/run" \
			VIBEOS_SU_LIB="$E/lib" VIBEOS_SU_TMP="$E/tmp" VIBEOS_SU_POWER="$t/nothing" VIBEOS_SU_PROC="$E/proc" VIBEOS_SU_LOCALAPPS="$E/apps" \
			PATH="$PATH:/usr/sbin:/sbin" "$@"
	}
	ver() { dpkg-query --admindir="$R/var/lib/dpkg" -W -f '${Version}' "$1" 2> /dev/null; }
	abbrev() { dpkg-query --admindir="$R/var/lib/dpkg" -W -f '${db:Status-Abbrev}' "$1" 2> /dev/null || true; }
	stat_of() { sed -n "s/^$1=//p" "$E/run/status"; }
	# in this order in FILE, each a fixed string
	ordered() {
		f=$1; shift
		awk 'BEGIN { for (i = 2; i < ARGC; i++) w[i - 1] = ARGV[i]; n = ARGC - 2; ARGC = 2; k = 1 }
			k <= n && index($0, w[k]) { k++ } END { exit k <= n }' "$f" "$@"
	}
	if asroot apt-get -q update > "$E/setup.log" 2>&1 &&
		asroot apt-get -q install -y libv=1:0.1.7 vibeos-installer=1:0.1.7 vibeos-device-x=1:0.1.7 gnome-software \
			gnome-software-plugin-deb mpv vibeos-video loupe vibeos-gallery papers vibeos-documents gnome-sushi vim-tiny >> "$E/setup.log" 2>&1 &&
		[ "$(abbrev apt-config-icons)" = "ii " ] && [ "$(abbrev loupe)" = "ii " ] && [ "$(abbrev papers)" = "ii " ] &&
		[ "$(abbrev xxd)" = "ii " ] &&
		[ "$(abbrev libreoffice-core)" = "ii " ] &&
		[ "$(ver vibeos-installer)" = 1:0.1.7 ] && [ -x "$R/usr/libexec/vibeos-system-update" ]; then
		# a. App Installer alone newer
		hdeb 1:0.1.7+1; reindex
		asroot sh "$R/usr/libexec/vibeos-system-update" run > "$E/a.log" 2>&1 || true
		if [ "$(stat_of state)" = done ] && [ "$(stat_of restart)" = no ] && [ "$(ver vibeos-installer)" = 1:0.1.7+1 ] &&
			ordered "$E/a.log" "helper of App Installer 1:0.1.7" "App Installer 1:0.1.7+1 first" \
				"helper of App Installer 1:0.1.7+1" "no restart needed" "done: nothing more to install" &&
			! grep -q 'restart to finish' "$E/a.log" && [ ! -e "$E/lib/running" ] && [ ! -e "$E/lib/before" ] &&
			ordered "$E/a.log" "removing the old GNOME Software: gnome-software gnome-software-common gnome-software-plugin-deb" \
				"removed the old GNOME Software" &&
			[ "$(abbrev gnome-software)" = "rc " ] && [ "$(abbrev gnome-software-plugin-deb)" != "ii " ] &&
			[ "$(abbrev gnome-software-common)" != "ii " ] && [ "$(abbrev apt-config-icons)" = "ii " ] &&
			[ -e "$E/lib/retired-gnome-software" ]; then
			ok "run: App Installer alone newer, installed first, its helper ends the update: done, restart=no; GNOME Software removed (its conffile kept, what it pulled in kept), stamped"
		else
			no "run: App Installer alone newer"; cat "$E/a.log" "$E/run/status"
		fi
		if [ "$(abbrev mpv)" != "ii " ] && [ "$(abbrev libmpv2)" = "ii " ] && [ "$(abbrev vibeos-video)" = "ii " ] &&
			[ -e "$E/lib/retired-mpv" ] && ordered "$E/a.log" "removing Debian's mpv: mpv" "removed Debian's mpv"; then
			ok "run: a phone's Debian mpv removed once (libmpv2 and the Video Player stay), stamped"
		else
			no "run: Debian's mpv on a phone"; grep -i mpv "$E/a.log" || true
		fi
		if [ "$(abbrev loupe)" != "ii " ] && [ "$(abbrev glycin-loaders)" = "ii " ] && [ "$(abbrev vibeos-gallery)" = "ii " ] &&
			[ "$(abbrev papers)" != "ii " ] && [ "$(abbrev papers-common)" != "ii " ] &&
			[ "$(abbrev libppsdocument-4.0-6)" != "ii " ] && [ "$(abbrev libppsview-4.0-5)" != "ii " ] &&
			[ "$(abbrev vibeos-documents)" = "ii " ] && [ -e "$E/lib/retired-loupe" ] && [ -e "$E/lib/retired-papers" ] &&
			ordered "$E/a.log" "removing GNOME's Image Viewer: loupe" \
				"removing GNOME's Papers: libppsdocument-4.0-6 libppsview-4.0-5 papers papers-common" \
				"removed GNOME's Image Viewer; removed GNOME's Papers"; then
			ok "run: a phone's Image Viewer and Papers removed once (glycin's loaders, the Gallery and Documents stay), stamped"
		else
			no "run: GNOME's viewers on a phone"; grep -iE "loupe|papers|viewer" "$E/a.log" || true
		fi
		gone=yes; for p in gnome-sushi gir1.2-lokdocview-0.1 liblibreofficekitgtk libreoffice-core libreoffice-common ure; do
			[ "$(abbrev $p)" != "ii " ] || gone=no
		done
		if [ $gone = yes ] && [ -e "$E/lib/retired-sushi" ] &&
			ordered "$E/a.log" "removing GNOME's file previewer: gir1.2-lokdocview-0.1 gnome-sushi liblibreofficekitgtk libreoffice-common libreoffice-core ure" \
				"removed GNOME's file previewer"; then
			ok "run: a phone's file previewer removed once, with LibreOfficeKit's chain it alone kept, stamped"
		else
			no "run: GNOME's file previewer on a phone"; grep -iE "sushi|previewer" "$E/a.log" || true
		fi
		if [ "$(abbrev vim-tiny)" != "ii " ] && [ "$(abbrev vim-common)" != "ii " ] && [ "$(abbrev xxd)" != "ii " ] &&
			[ -e "$E/lib/retired-vim" ] && [ ! -e "$E/apps/vim.desktop" ] && [ -e "$E/apps/other.desktop" ] &&
			ordered "$E/a.log" "removing vim: vim-common vim-tiny xxd" "removed $E/apps/vim.desktop (vim's hidden launcher entry)" \
				"removed vim"; then
			ok "run: a phone's vim removed once with xxd, stamped; the build's hidden vim.desktop removed, another desktop file kept"
		else
			no "run: vim on a phone"; grep -iE "vim" "$E/a.log" || true; ls "$E/apps"
		fi
		# b. App Installer and the device package, GNOME Software reinstalled by hand before
		asroot apt-get -q install -y gnome-software >> "$E/setup.log" 2>&1 || true
		hdeb 1:0.1.7+2; deb vibeos-device-x 1:0.1.7+1 "$W/pool/system"; reindex
		asroot sh "$R/usr/libexec/vibeos-system-update" run > "$E/b.log" 2>&1 || true
		if [ "$(stat_of state)" = done ] && [ "$(stat_of restart)" = yes ] && [ "$(ver vibeos-installer)" = 1:0.1.7+2 ] &&
			[ "$(ver vibeos-device-x)" = 1:0.1.7+1 ] &&
			ordered "$E/b.log" "App Installer 1:0.1.7+2 first" "helper of App Installer 1:0.1.7+2" \
				"restart for: vibeos-device-x" "restart to finish" &&
			ordered "$E/dpkg.log" " upgrade vibeos-installer:all 1:0.1.7+1 1:0.1.7+2" " upgrade vibeos-device-x:all 1:0.1.7 1:0.1.7+1" &&
			[ ! -e "$E/lib/running" ] && [ "$(abbrev gnome-software)" = "ii " ] && ! grep -q 'GNOME Software' "$E/b.log"; then
			ok "run: App Installer and the device package: App Installer first, then the device package, restart=yes; GNOME Software reinstalled by hand stays"
		else
			no "run: App Installer and the device package"; cat "$E/b.log" "$E/run/status"; grep -E ' (upgrade|install) ' "$E/dpkg.log" || true
		fi
		# c. not stamped, and gnome-core needs it: kept, the update done (nothing to update)
		rm -f "$E/lib/retired-gnome-software"
		asroot apt-get -q install -y gnome-core >> "$E/setup.log" 2>&1 || true
		asroot sh "$R/usr/libexec/vibeos-system-update" run > "$E/c.log" 2>&1 || true
		if [ "$(stat_of state)" = done ] && [ "$(abbrev gnome-software)" = "ii " ] && [ "$(abbrev gnome-core)" = "ii " ] &&
			grep -q 'GNOME Software stays: removing it would also change gnome-core' "$E/c.log" &&
			grep -q 'nothing to update$' "$E/c.log" && [ ! -e "$E/lib/retired-gnome-software" ]; then
			ok "run: gnome-core needs GNOME Software: it stays, said, not stamped; the run is done"
		else
			no "run with gnome-core"; cat "$E/c.log" "$E/run/status"
		fi
		# d. a removal that fails (the Flatpak plugin's prerm): the update is still done, nothing stamped
		asroot apt-get -q remove -y gnome-core >> "$E/setup.log" 2>&1 || true
		asroot apt-get -q install -y gnome-software-plugin-flatpak >> "$E/setup.log" 2>&1 || true
		hdeb 1:0.1.7+3; reindex
		asroot sh "$R/usr/libexec/vibeos-system-update" run > "$E/d.log" 2>&1 || true
		if [ "$(stat_of state)" = done ] && [ "$(ver vibeos-installer)" = 1:0.1.7+3 ] &&
			grep -q 'GNOME Software stays: its removal failed (the update itself is done)' "$E/d.log" &&
			[ ! -e "$E/lib/retired-gnome-software" ] && ! grep -q 'removed the old GNOME Software' "$E/d.log"; then
			ok "run: the removal fails: said, not stamped, the update done (App Installer 1:0.1.7+3 in)"
		else
			no "run with a failing removal"; cat "$E/d.log" "$E/run/status"
		fi
	else
		no "run end to end: the phone's root could not be made"; tail -20 "$E/setup.log"
	fi
fi

[ "$fail" = 0 ] && echo "ALL PASSED" || echo "FAILED"
exit "$fail"
