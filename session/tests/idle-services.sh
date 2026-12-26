#!/bin/sh
# The services a phone has no use for: each condition drop-in is a [Unit] condition alone, so the unit is skipped, not
# failed, on a VibeOS system image and runs elsewhere (read by systemd-analyze where this machine has it); IBus's keeps
# the start of ibus's own unit but for --emoji-extension disable; and the build and the package install each one.
# $1: the session project's source directory, $2: its build directory.
set -u
src=$1 build=$2
fail=0
ok() { echo "ok: $*"; }
bad() { echo "FAIL: $*"; fail=1; }
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
for d in $(cd "$src" && ls -d systemd-user/*.service.d | grep -E 'SettingsDaemon\.(Smartcard|UsbProtection|Sharing)|localsearch-3|IBus'); do
	f=$(ls "$src/$d"/*.conf)
	unit=${d#systemd-user/}; unit=${unit%.d}
	dest=/usr/lib/systemd/user/$d; dest=${dest#/usr/lib/systemd/user/systemd-user/}; dest=/usr/lib/systemd/user/$dest
	meson introspect --installed "$build" 2> /dev/null | grep -q "\"[^\"]*$dest/${f##*/}\"" && ok "the build installs $dest" ||
		bad "the build does not install $dest/${f##*/}"
	if [ -e "$src/../debian/vibeos-session.install" ]; then
		grep -qx "${dest#/}" "$src/../debian/vibeos-session.install" && ok "vibeos-session ships it" ||
			bad "debian/vibeos-session.install does not list ${dest#/}"
	fi
	case $unit in *IBus*)
		starts=$(grep '^ExecStart=' "$f" | tr '\n' '|')
		case $starts in
		'ExecStart=|ExecStart=sh -c '*'/usr/bin/ibus-daemon --panel disable --emoji-extension disable '*) ok "$unit: no emoji extension" ;;
		*) bad "$unit: $starts" ;;
		esac
		# the unit ibus ships, where there is one: the drop-in keeps its start but for the one option
		u=/usr/lib/systemd/user/$unit
		if [ -e "$u" ]; then
			theirs=$(grep '^ExecStart=' "$u" | sed 's/--panel disable/--panel disable --emoji-extension disable/')
			[ "$theirs" = "$(grep '^ExecStart=.' "$f")" ] && ok "$unit: ibus's own start but for the option" ||
				bad "$unit: ibus's start is now: $(grep '^ExecStart=' "$u")"
		fi
		continue ;;
	esac
	body=$(grep -vE '^(#|$)' "$f" | tr '\n' '|')
	[ "$body" = '[Unit]|ConditionPathExists=!/etc/vibeos/system-image|' ] && ok "$unit: skipped on a VibeOS image only" ||
		bad "$unit: $body"
	if command -v systemd-analyze > /dev/null; then
		mkdir -p "$t/$unit.d"
		printf '[Unit]\nDescription=stand-in\n[Service]\nExecStart=/bin/true\n' > "$t/$unit"
		cp "$f" "$t/$unit.d/"
		# --user needs a runtime directory: the session tests' own one (a build machine's test run may have none)
		mkdir -p -m 700 "$t/run"
		XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-$t/run} SYSTEMD_UNIT_PATH="$t:" systemd-analyze --user verify "$t/$unit" > "$t/out" 2>&1 &&
			ok "$unit: systemd-analyze reads it" || { bad "$unit: systemd-analyze:"; sed 's/^/    /' "$t/out"; }
	fi
done
exit $fail
