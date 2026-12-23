#!/bin/sh
# verify-spawn.sh FLATPAK-SPAWN: the sandbox's flatpak-spawn (src/vs-spawn.c) runs a command the way glycin asks Flatpak's
# to (its environment cleared, a file descriptor forwarded, a directory), keeps what it is told to (--env, --unset-env,
# --clear-env), takes flatpak-spawn's other options, and refuses --host, --app-path and --usr-path.
set -u
spawn=$1
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
fails=0
check() {   # check NAME EXPECTED ACTUAL
	if [ "$2" = "$3" ]; then echo "ok - $1"; else echo "not ok - $1: wanted [$2], got [$3]"; fails=$((fails + 1)); fi
}

# glycin's call, word for word: env -i, then flatpak-spawn --sandbox --watch-bus --directory=/ --forward-fd=N CMD
exec 7> "$t/fd7"
out=$(env -i XDG_RUNTIME_DIR=/run/user/1000 "$spawn" --sandbox --watch-bus --directory=/ --forward-fd=7 \
	/bin/sh -c 'echo through-7 >&7 && pwd && echo "$XDG_RUNTIME_DIR"' 2>&1)
exec 7>&-
check "glycin's call: runs in /, with its environment" "/
/run/user/1000" "$out"
check "the forwarded descriptor is the command's" "through-7" "$(cat "$t/fd7")"

# the directory, both forms
check "--directory DIR" "$t" "$("$spawn" --directory "$t" pwd)"
check "--directory=DIR" "$t" "$("$spawn" --directory="$t" pwd)"

# the environment
check "--env" "b c" "$(env -i A=x "$spawn" --env=A=b --env B=c sh -c 'echo "$A $B"')"
check "--unset-env" "unset" "$(env -i A=x "$spawn" --unset-env=A sh -c 'echo "${A-unset}"')"
check "--clear-env, then --env" "|y" "$(env -i A=x "$spawn" --env=C=z --clear-env --env=B=y /bin/sh -c 'echo "${A-}|$B${C-}"')"

# flatpak-spawn's other options are taken; the options end at "--" or at the command
check "the sandbox options" "ok" "$("$spawn" --sandbox --no-network --sandbox-expose=foo --sandbox-expose-path-ro /usr \
	--sandbox-flag=share-gpu --expose-pids --latest-version -v echo ok)"
check "options end at the command" "--env=X=1" "$("$spawn" echo --env=X=1)"
check "options end at --" "--host" "$("$spawn" -- echo --host)"

# the exit status is the command's
"$spawn" sh -c 'exit 3'
check "the command's exit status" "3" "$?"
"$spawn" /nonexistent/program 2> /dev/null
check "a command that cannot start" "127" "$?"

# refused: the host, another /app or /usr, an unknown option, a closed descriptor, no command
for refused in --host --app-path=/x "--usr-path /x" --frobnicate --forward-fd=99; do
	# shellcheck disable=SC2086
	"$spawn" $refused touch "$t/ran" 2> "$t/err"
	status=$?
	check "refused: $refused" "1 no" "$status $([ -e "$t/ran" ] && echo yes || echo no)"
done
"$spawn" 2> /dev/null
check "refused: nothing at all" "1" "$?"

[ "$fails" -eq 0 ] || { echo "$fails failed"; exit 1; }
echo "all passed"
