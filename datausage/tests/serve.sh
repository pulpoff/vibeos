#!/bin/sh
# serve.sh DAEMON: vibeos.DataUsage's methods on a bus of the test's own, the daemon serving a made-up store (--serve:
# nothing counted): the cycles back to the first day with data, a cycle's total and apps with the system's share made
# up, an app's days, the policy set and read back, a bad network or span refused. Skipped without dbus-run-session.
set -eu
daemon=$1
command -v dbus-run-session > /dev/null && command -v gdbus > /dev/null || { echo "no dbus-run-session or gdbus"; exit 77; }
t=$(mktemp -d)
trap 'rm -rf "${t:?}"' EXIT
mkdir "$t/state"
printf '# vibeos-datausage 1\n30\tmobile\tvibeos.Browser\t100\t10\t0\t0\n' > "$t/state/2026-11.tsv"
printf '# vibeos-datausage 1\n01\tmobile\t@total\t0\t0\t5000\t500\n01\tmobile\tvibeos.Browser\t1000\t100\t2000\t200\n05\tmobile\tvibeos.Podcasts\t0\t0\t700\t70\n' > "$t/state/2026-12.tsv"
printf '[mobile]\ncycle-day=1\n' > "$t/state/policy.ini"
cat > "$t/run.sh" <<EOS
#!/bin/sh
set -eu
"$daemon" --serve --session --state-dir "$t/state" &
pid=\$!
i=0
while ! gdbus introspect --session --dest vibeos.DataUsage --object-path /vibeos/DataUsage > /dev/null 2>&1; do
  i=\$((i + 1)); [ \$i -lt 100 ] || { echo "the daemon did not come up"; exit 1; }; sleep 0.05
done
c() { m=\$1; shift; gdbus call --session --dest vibeos.DataUsage --object-path /vibeos/DataUsage --method "vibeos.DataUsage.\$m" "\$@"; }
fail=0
check() { if [ "\$2" = "\$3" ]; then echo "PASS \$1"; else echo "FAIL \$1: \$2"; echo "  want \$3"; fail=1; fi; }
check usage "\$(c GetUsage mobile 2026-12-01 2026-12-31 | cut -c1-140)" "(uint64 5700, uint64 570, [('vibeos.Browser', uint64 1000, uint64 100, uint64 2000, uint64 200), ('@system', 0, 0, 2000, 200), ('vibeos.Podc"
check app "\$(c GetAppUsage mobile vibeos.Podcasts 2026-12-04 2026-12-05)" "([('2026-12-04', uint64 0, uint64 0, uint64 0, uint64 0), ('2026-12-05', 0, 0, 700, 70)],)"
check system "\$(c GetAppUsage mobile @system 2026-12-01 2026-12-01)" "([('2026-12-01', uint64 0, uint64 0, uint64 2000, uint64 200)],)"
c SetPolicy mobile "{'cycle-day': <uint32 15>, 'warning': <uint64 2000000000>}" > /dev/null
check policy "\$(c GetPolicy mobile)" "({'cycle-day': <uint32 15>, 'warning': <uint64 2000000000>, 'limit': <uint64 0>},)"
check wifi-policy "\$(c GetPolicy wifi)" "({'cycle-day': <uint32 1>, 'warning': <uint64 0>, 'limit': <uint64 0>},)"
cycles=\$(c GetCycles mobile 40)
first=\$(echo "\$cycles" | grep -o "('[0-9-]*', '[0-9-]*')]" | head -1)
check cycles-back-to-november "\$first" "('2026-11-15', '2026-12-14')]"
check bad-net "\$(c GetPolicy sky 2>&1 | grep -c 'no network')" 1
check bad-span "\$(c GetUsage mobile 2026-12-31 2026-12-01 2>&1 | grep -c 'not a span')" 1
check bad-day "\$(c SetPolicy mobile "{'cycle-day': <uint32 32>}" 2>&1 | grep -c 'no day')" 1
kill \$pid
wait \$pid || true
check written "\$(cat "$t/state/policy.ini" | grep -c 'cycle-day=15')" 1
exit \$fail
EOS
chmod +x "$t/run.sh"
dbus-run-session -- "$t/run.sh"
