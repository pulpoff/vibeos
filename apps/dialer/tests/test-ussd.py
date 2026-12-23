#!/usr/bin/python3
# vibeos-dialer-calls' USSD (ussd.c) against the mock phone's ModemManager (mock-phone.py), as an AT modem (the Galaxy
# S10 family) and a QMI one (the POCO X3 NFC) answer: a code and its answer, a menu answered twice, a menu cancelled,
# the network ending it, no answer in time, one session at a time, refusals in words, the network's own texts (the
# Phone app opened with them), the app closing on a question, no Ussd interface; the codes that are not USSD refused
# and Dial refusing codes but not emergency numbers; nothing in the call log, the vouchers and texts not in the log.
# Buses, mock phone and data dirs as test-calls.py has them.
#
# usage: test-ussd.py BUILD_DIR SOURCE_DIR
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile

from gi.repository import Gio, GLib

here = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location('calls_test', os.path.join(here, 'test-calls.py'))
base = importlib.util.module_from_spec(spec)
spec.loader.exec_module(base)
check, Test, NAME, PATH, IFACE = base.check, base.Test, base.NAME, base.PATH, base.IFACE

TIMEOUT_MS = 1500                       # VIBEOS_DIALER_USSD_TIMEOUT_MS for the test
VOUCHER = '1234567890123456'
ENDED = 'The network ended the session.'
NO_ANSWER = 'No answer from the network. Try again later.'
BUSY = 'Another code is still running. Try again in a moment.'
INVALID = 'Connection problem or invalid code.'


class Ussd(Test):
    def __init__(self, *a):
        super().__init__(*a)
        self.got = []                   # ('message', text, needs_reply) and ('failed', message), as they came
        for signal in ('UssdMessage', 'UssdFailed'):
            self.bus.signal_subscribe(NAME, IFACE, signal, PATH, None, Gio.DBusSignalFlags.NONE, self.on_signal)

    def on_signal(self, conn, sender, path, iface, signal, params):
        self.got.append(('message',) + params.unpack() if signal == 'UssdMessage' else ('failed',) + params.unpack())

    def error(self, method, args=None, signature=None):
        try:
            self.service(method, args, signature)
        except GLib.Error as e:
            # "GDBus.Error:<name>: <message>"
            return e.message.split(': ', 1)[-1] if e.message.startswith('GDBus.Error:') else e.message
        return None

    def shown(self):
        # the Phone app's show-ussd activations: (kind, text)
        return [tuple(entry[2]) for entry in self.logged('ActivateAction') if entry[1] == 'show-ussd']

    def mm(self, method):
        return [entry[1:] for entry in self.logged(method)]

    def start(self, mode):
        self.phone('SetUssd', (mode,), '(s)')
        self.phone('Clear')
        self.got = []


def run(t):
    t.wait('the modem is there, its USSD idle', lambda: t.prop('UssdState') == 'idle')
    check('GetDeviceIds: the IMEI', t.service('GetDeviceIds') == (['490154203237518'],), t.service('GetDeviceIds'))

    # --- an AT modem
    t.start('at')
    t.service('UssdInitiate', ('*131#',), '(s)')
    t.wait('*131#: the balance, no answer awaited', lambda: t.got == [('message', 'Ihr Guthaben: 5,00 EUR', False)])
    check('sent to ModemManager as it is', t.mm('Initiate') == [['*131#']], t.mm('Initiate'))
    t.wait('the session idle again', lambda: t.prop('UssdState') == 'idle')

    t.start('at')
    t.service('UssdInitiate', ('*1 3 2#',), '(s)')
    t.wait('*1 3 2#: sent as *132#', lambda: t.mm('Initiate') == [['*132#']])
    t.wait('its answer', lambda: t.got == [('message', 'Ihre Nummer: +491760000000', False)])

    t.start('at')
    t.service('UssdInitiate', ('*177#',), '(s)')
    t.wait('*177#: the menu, an answer awaited', lambda: t.got == [('message', '1 Aufladen ins Ausland\n2 Hilfe', True)])
    t.wait('the state: user-response', lambda: t.prop('UssdState') == 'user-response')
    t.service('UssdRespond', ('1',), '(s)')
    t.wait('1: the next menu', lambda: t.got[1:] == [('message', 'Betrag:\n1 5 EUR\n2 10 EUR', True)])
    t.service('UssdRespond', ('2',), '(s)')
    t.wait('2: the last text', lambda: t.got[2:] == [('message', 'Danke. Auftrag angenommen.', False)])
    check('the answers went as Respond', t.mm('Respond') == [['1'], ['2']], t.mm('Respond'))
    t.wait('idle after it', lambda: t.prop('UssdState') == 'idle')
    check('Respond with no question up: refused', t.error('UssdRespond', ('1',), '(s)')
          == 'The network is not waiting for an answer.')

    t.start('at')
    t.service('UssdInitiate', ('*187#',), '(s)')
    t.wait('*187#: the menu', lambda: t.got and t.got[0][2])
    t.service('UssdCancel')
    t.wait('Cancel: ModemManager cancels', lambda: t.mm('Cancel') == [[]])
    t.wait('and the session is idle', lambda: t.prop('UssdState') == 'idle')
    t.settle(0.3)
    check('a cancel is no failure', len(t.got) == 1, t.got)

    t.start('at')
    t.service('UssdInitiate', ('*177#',), '(s)')
    t.wait('*177#: the menu again', lambda: t.got)
    t.service('UssdRespond', ('0',), '(s)')
    t.wait('the network ends it after an answer: told so', lambda: t.got[1:] == [('failed', ENDED)])

    t.start('at')
    t.service('UssdInitiate', ('*177#',), '(s)')
    t.wait('a menu up', lambda: t.got)
    t.phone('UssdRelease')
    t.wait('the network ends it while the user reads: told so', lambda: t.got[1:] == [('failed', ENDED)])
    t.wait('idle', lambda: t.prop('UssdState') == 'idle')

    # --- one session at a time, and no answer in time
    t.start('silent')
    t.service('UssdInitiate', ('*131#',), '(s)')
    check('the state: active', t.prop('UssdState') == 'active', t.prop('UssdState'))
    check('a second code meanwhile: refused', t.error('UssdInitiate', ('*132#',), '(s)') == BUSY,
          t.error('UssdInitiate', ('*132#',), '(s)'))
    t.wait('no answer in time: told so', lambda: t.got == [('failed', NO_ANSWER)], timeout=TIMEOUT_MS / 1000 + 3)
    check('and the session cancelled at the modem', t.mm('Cancel') == [[]], t.mm('Cancel'))
    check('the second code never went', t.mm('Initiate') == [['*131#']], t.mm('Initiate'))
    t.wait('idle', lambda: t.prop('UssdState') == 'idle')

    t.start('error org.freedesktop.ModemManager1.Error.MobileEquipment.NotSupported')
    t.service('UssdInitiate', ('*999#',), '(s)')
    t.wait('a code the network refuses: in words', lambda: t.got == [('failed', INVALID)])
    t.start('error org.freedesktop.ModemManager1.Error.MobileEquipment.NoNetwork')
    t.service('UssdInitiate', ('*131#',), '(s)')
    t.wait('no network: in words', lambda: t.got == [('failed', 'No mobile network. Try again later.')])

    # --- what is not a USSD code
    t.start('at')
    for code in ('**21*0301234#', '*#21#', '*43#', '#31#', '**04*1234*5678*5678#', '*#06#', '112', '0301234',
                 '#31#0301234', '*100#123', ''):
        check('UssdInitiate(%r) refused' % code,
              t.error('UssdInitiate', (code,), '(s)') == 'This code cannot be sent to the network')
    check('nothing of them reached ModemManager', not t.mm('Initiate'), t.mm('Initiate'))
    for code in ('*131#', '*101#', '94#', '**21*0301234#', '#31#0301234', '*#06#', '5'):
        check('Dial(%r) refused: a code' % code,
              t.error('Dial', (code,), '(s)') == 'This is a code, not a number to call')
    check('no call made for them', not t.mm('CreateCall'), t.mm('CreateCall'))
    call_id = t.service('Dial', ('112',), '(s)')[0]
    t.wait('Dial(112): the emergency call goes out as before', lambda: t.mm('CreateCall') == [['112']])
    t.service('Hangup', (call_id,), '(u)')
    t.wait('hung up', lambda: not t.calls(), timeout=10)

    # --- the network's own texts: the Phone app opened with them
    t.start('at')
    t.phone('UssdNetwork', ('Ihr Guthaben ist niedrig', False), '(sb)')
    t.wait("the network's notice: the Phone app's show-ussd", lambda: t.shown() == [('message',
                                                                                    'Ihr Guthaben ist niedrig')])
    check('not as a signal', not t.got, t.got)
    t.phone('UssdNetwork', ('Antworten? 1 Ja', True), '(sb)')
    t.wait("the network's question: show-ussd as a request", lambda: t.shown()[1:] == [('request',
                                                                                        'Antworten? 1 Ja')])
    t.wait('the state: user-response', lambda: t.prop('UssdState') == 'user-response')
    t.service('UssdRespond', ('1',), '(s)')
    t.wait('the answer: the next text to the app that answered', lambda: t.got == [
        ('message', 'Betrag:\n1 5 EUR\n2 10 EUR', True)])
    t.service('UssdCancel')
    t.wait('idle', lambda: t.prop('UssdState') == 'idle')

    # --- the app gone with a question up: the session ends
    other = Gio.DBusConnection.new_for_address_sync(
        t.address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
        None, None)
    t.start('at')
    other.call_sync(NAME, PATH, IFACE, 'UssdInitiate', GLib.Variant('(s)', ('*187#',)), None,
                    Gio.DBusCallFlags.NONE, 5000, None)
    t.wait("another app's menu up", lambda: t.prop('UssdState') == 'user-response')
    check('its text not sent to this app', not t.got, t.got)
    other.close_sync(None)
    t.wait('that app gone: the session cancelled', lambda: t.mm('Cancel') == [[]])
    t.wait('idle', lambda: t.prop('UssdState') == 'idle')

    # --- a QMI modem
    t.start('qmi')
    t.service('UssdInitiate', ('*131#',), '(s)')
    t.wait('qmi, *131#: the balance', lambda: t.got == [('message', 'Ihr Guthaben: 5,00 EUR', False)])
    t.settle(0.6)
    check("qmi: the originate's late reply (the same text) not shown again", t.got == [
        ('message', 'Ihr Guthaben: 5,00 EUR', False)] and not t.shown(), (t.got, t.shown()))
    t.start('qmi')
    t.service('UssdInitiate', ('*177#',), '(s)')
    t.wait('qmi, *177#: the menu', lambda: t.got == [('message', '1 Aufladen ins Ausland\n2 Hilfe', True)])
    t.service('UssdRespond', ('1',), '(s)')
    t.wait('qmi, 1: the next menu, from NetworkRequest', lambda: t.got[1:] == [
        ('message', 'Betrag:\n1 5 EUR\n2 10 EUR', True)])
    t.wait('qmi: user-response', lambda: t.prop('UssdState') == 'user-response')
    t.service('UssdRespond', ('2',), '(s)')
    t.wait('qmi, 2: the last text, from NetworkNotification', lambda: t.got[2:] == [
        ('message', 'Danke. Auftrag angenommen.', False)])
    t.wait('qmi: idle', lambda: t.prop('UssdState') == 'idle')
    check('qmi: no show-ussd for the session\'s texts', not t.shown(), t.shown())
    t.start('qmi')
    t.service('UssdInitiate', ('*177#',), '(s)')
    t.wait('qmi: a menu', lambda: t.got)
    t.service('UssdRespond', ('0',), '(s)')
    t.wait("qmi: the network's release after an answer, which ModemManager does not tell: no answer in time",
           lambda: t.got[1:] == [('failed', NO_ANSWER)], timeout=TIMEOUT_MS / 1000 + 3)

    # --- a voucher: sent whole, logged masked
    t.start('at')
    t.service('UssdInitiate', ('*131*%s#' % VOUCHER,), '(s)')
    t.wait('*131*<voucher>#: topped up', lambda: t.got == [('message', 'Aufgeladen: 15,00 EUR', False)])
    check('the voucher went whole', t.mm('Initiate') == [['*131*%s#' % VOUCHER]], t.mm('Initiate'))

    # --- no Ussd on the modem
    t.start('none')
    t.wait('no Ussd interface: UssdState ""', lambda: t.prop('UssdState') == '')
    check('a code then: refused in words', t.error('UssdInitiate', ('*131#',), '(s)')
          == "This phone's modem cannot send codes.")
    t.start('at')
    t.wait('back: idle', lambda: t.prop('UssdState') == 'idle')

    entries = t.call_log()
    check('the call log has the emergency call only, no code', [e.get('number') for e in entries] == ['112'],
          [e.get('number') for e in entries])


def main():
    build, source = sys.argv[1], sys.argv[2]
    tmp = tempfile.mkdtemp(prefix='test-ussd-')
    procs = []
    log_path = os.path.join(tmp, 'service.log')
    try:
        subprocess.run(['glib-compile-schemas', '--targetdir', tmp, os.path.join(source, 'data')], check=True)
        system, system_address = base.start_bus(tmp, 'system')
        session, session_address = base.start_bus(tmp, 'session')
        procs += [system, session]
        env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=session_address, VIBEOS_DIALER_SYSTEM_BUS=system_address,
                   XDG_DATA_HOME=os.path.join(tmp, 'data'), XDG_STATE_HOME=os.path.join(tmp, 'state'),
                   XDG_CONFIG_HOME=os.path.join(tmp, 'config'), GSETTINGS_BACKEND='keyfile',
                   GSETTINGS_SCHEMA_DIR=tmp, PULSE_SERVER='unix:' + os.path.join(tmp, 'no-sound'),
                   HOME=os.path.join(tmp, 'home'), XDG_CACHE_HOME=os.path.join(tmp, 'cache'),
                   ALSA_CONFIG_UCM2=os.path.join(source, 'tests', 'ucm2'), VIBEOS_DIALER_UCM_CARD='RecordingPhone',
                   VIBEOS_DIALER_USSD_TIMEOUT_MS=str(TIMEOUT_MS), G_MESSAGES_DEBUG='all', **base.gst_env(tmp))
        base.gst_warm(env)
        mock = subprocess.Popen([sys.executable, os.path.join(source, 'tests', 'mock-phone.py'), system_address],
                                env=env, stdout=subprocess.PIPE, text=True)
        procs.append(mock)
        if mock.stdout.readline().strip() != 'ready':
            print('FAIL the mock phone did not start')
            return 1
        with open(log_path, 'w') as log:
            procs.append(subprocess.Popen([os.path.join(build, 'vibeos-dialer-calls')], env=env, stdout=log,
                                          stderr=subprocess.STDOUT))
        t = Ussd(session_address, env['XDG_DATA_HOME'], env['HOME'], env['XDG_CONFIG_HOME'])
        t.address = session_address
        run(t)
        with open(log_path) as f:
            logged = f.read()
        secret = [VOUCHER, 'Guthaben', 'Aufgeladen', 'Aufladen', 'Betrag', 'Danke', 'Mailbox', '491760000000',
                  'Antworten', '0301234', '490154203237518']
        found = [s for s in secret if s in logged]
        check('the log has no voucher, no text, no number, no IMEI', not found, found)
        check('the log has the codes masked', '*131*…#' in logged and 'ussd: sending *177#' in logged,
              [l for l in logged.splitlines() if 'ussd' in l][:8])
    finally:
        if base.failures and os.path.exists(log_path):
            with open(log_path) as f:
                print('the service said:\n' + ''.join(f.readlines()[-30:]))
        for p in reversed(procs):
            p.terminate()
            try:
                p.wait(3)
            except subprocess.TimeoutExpired:
                p.kill()
        shutil.rmtree(tmp, ignore_errors=True)
    print('%d failed' % len(base.failures) if base.failures else 'all passed')
    return 1 if base.failures else 0


if __name__ == '__main__':
    sys.exit(main())
