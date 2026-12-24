#!/bin/sh
# sim-apn's choice of APN (pick_apn), one case per path, against a provider database of its own and with
# stand-ins for gi (no NetworkManager or ModemManager needed): the override; the SIM's name (SPN); for a SIM without
# a name the APN of the network's LTE attach (its operator part dropped, a service APN like "ims" never), a
# measured (network code, GID1) correction, the network's own name; the majority under the network code; and
# "internet". $1: the session project's source directory. Skipped (77) without python3.
set -u
src=$1
command -v python3 > /dev/null || { echo "skipped: no python3 here"; exit 77; }
exec python3 -I - "$src/sim-apn" <<'PY'
import importlib.machinery, importlib.util, os, sys, tempfile, types

gi = types.ModuleType('gi'); gi.require_version = lambda *a: None
repo = types.ModuleType('gi.repository'); repo.Gio = repo.GLib = repo.NM = None
sys.modules['gi'] = gi; sys.modules['gi.repository'] = repo
loader = importlib.machinery.SourceFileLoader('sim_apn', sys.argv[1])
spec = importlib.util.spec_from_loader('sim_apn', loader)
m = importlib.util.module_from_spec(spec); loader.exec_module(m)

db = tempfile.NamedTemporaryFile('w', suffix='.xml', delete=False)
db.write('''<serviceproviders format="2.0"><country code="de">
<provider><name>Lycamobile</name><gsm><network-id mcc="262" mnc="03"/>
  <apn value="data.lycamobile.de"><usage type="internet"/></apn></gsm></provider>
<provider><name>E-Plus</name><gsm><network-id mcc="262" mnc="03"/>
  <apn value="internet.eplus.de"><usage type="internet"/></apn></gsm></provider>
<provider><name>simyo</name><gsm><network-id mcc="262" mnc="03"/>
  <apn value="internet.eplus.de"><usage type="internet"/></apn></gsm></provider>
<provider><name>o2</name><gsm><network-id mcc="262" mnc="07"/>
  <apn value="internet"><usage type="internet"/></apn></gsm></provider>
</country></serviceproviders>''')
db.close()
m.PROVIDERS = db.name
m.log = lambda *a: None

fails = 0
def case(what, want, *args):
    global fails
    got = m.pick_apn(*args)[1]
    ok = got == want
    fails += not ok
    print('%s %s: %s%s' % ('ok  ' if ok else 'FAIL', what, got, '' if ok else ' (want %s)' % want))

case('override', 'internet', '26223', 'PremiumSIM', 'Vodafone.de')
case('SPN', 'data.lycamobile.de', '26203', 'LycaMobile', 'o2 - de')
case('SPN wins over the attach APN', 'data.lycamobile.de', '26203', 'LycaMobile', 'o2 - de', 'internet.eplus.de')
case('no SPN: the attach APN', 'data.lycamobile.de', '26203', '', 'o2 - de', 'data.lycamobile.de')
case('no SPN: the attach APN without its operator part', 'data.lycamobile.de',
     '26203', '', 'o2 - de', 'data.lycamobile.de.mnc003.mcc262.gprs')
case('the shipped table: the S9\'s Lyca SIM, no SPN, GID1 770909', 'data.lycamobile.de',
     '26203', '', 'o2 - de', '', '770909FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF')
case('the shipped table: an all-FF GID1 is no match', 'internet', '26207', '', '', '', 'FFFFFFFF')
m.MEASURED_GID1 = {('26203', '770909'): 'data.lycamobile.de'}
case('no SPN: an ims attach APN is no profile, the measured GID1 is', 'data.lycamobile.de',
     '26203', '', 'o2 - de', 'ims', '770909FFFFFF')
case('no SPN: the measured GID1, any case', 'data.lycamobile.de', '26203', '', 'o2 - de', '', '770909ffffff')
case('no SPN: a GID1 measured under another network code is not used', 'internet', '26207', '', '', '', '770909FF')
m.MEASURED_GID1 = {}
case('no SPN: the network\'s own name', 'internet', '26207', '', 'o2 - de')
case('no SPN, no name: the majority', 'internet.eplus.de', '26203', '', '26203')
case('nothing known: internet', 'internet', '99999', '', '')
os.unlink(db.name)
sys.exit(1 if fails else 0)
PY
