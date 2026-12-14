#!/usr/bin/env python3
"""vibeos-dev-mcp as an agent's client talks to it, against vibeos-devd on a private session bus (run under
dbus-run-session): both handshakes (MCP 2026-07-28's per-request _meta and server/discover, the older initialize),
the tools' list, a project from creation through build, preview, cancel, logs, package and install (App Installer's
stand-in), and what a client must not get through: hostile app ids, paths out of the SDK, arguments of the wrong
type or size, lines too long or nested too deep, batches, broken JSON. It also checks the server's stderr for the
sanitizers' reports and that it leaves when stdin closes.
Usage: test-mcp.py VIBEOS-DEV-MCP VIBEOS-DEVD FAKE-INSTALLER TEMPLATES DOCS

VIBEOS_SANDBOX names the vibeos-sandbox to test with, as for test-devd.py; without one that runs here the jobs run
with the sandbox off, and without the user's systemd with the resource caps off."""
import json
import os
import selectors
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

MCP, DEVD, FAKE_INSTALLER, TEMPLATES, DOCS = (os.path.abspath(p) for p in sys.argv[1:6])
del sys.argv[1:6]

LATEST = '2026-07-28'
META = {'io.modelcontextprotocol/protocolVersion': LATEST, 'io.modelcontextprotocol/clientCapabilities': {},
        'io.modelcontextprotocol/clientInfo': {'name': 'test-mcp', 'version': '1'}}
TOOLS = {'vibe_project_list', 'vibe_project_create', 'vibe_project_info', 'vibe_project_check', 'vibe_project_icon', 'vibe_build_start',
         'vibe_app_launch', 'vibe_app_screenshot', 'vibe_job_status', 'vibe_job_logs', 'vibe_job_cancel', 'vibe_job_list', 'vibe_sdk_search',
         'vibe_sdk_read', 'vibe_package_create', 'vibe_package_validate', 'vibe_package_info',
         'vibe_package_install', 'vibe_android_list', 'vibe_android_open', 'vibe_android_screen', 'vibe_android_tap',
         'vibe_android_type', 'vibe_android_scroll', 'vibe_android_back'}
SANITIZERS = ('AddressSanitizer', 'LeakSanitizer', 'runtime error:', 'UndefinedBehaviorSanitizer')
KEEP = os.environ.get('VIBEOS_DEVD_TEST_KEEP') == '1'

APP_MESON = """project('%(id)s', 'c', version: '0.1.0')
datadir = get_option('prefix') / get_option('datadir')
subdir('src')
install_data('data/%(id)s.desktop', install_dir: datadir / 'applications')
install_data('data/%(id)s.metainfo.xml', install_dir: datadir / 'metainfo')
install_data('data/%(id)s.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
"""
SRC_MESON = "executable('%s', 'main.c', install: true)\n"
# up, then waits to be stopped
SLEEPER = ('#include <stdio.h>\n#include <unistd.h>\n'
           'int main (void) { puts ("up and running"); fflush (stdout); sleep (60); return 0; }\n')
SLOW_MESON = ("project('slow', 'c')\n"
              "custom_target('slow', output: 'slow.txt', build_by_default: true,\n"
              "  command: ['sh', '-c', 'echo sleeping; sleep 20; echo done > @OUTPUT@'])\n")


def probe_sandbox():
    path = os.environ.get('VIBEOS_SANDBOX') or shutil.which('vibeos-sandbox') or ''
    if not path or not os.access(path, os.X_OK):
        return None
    p = subprocess.run([path, 'dev', '--', 'true'], capture_output=True, text=True, timeout=60)
    return os.path.abspath(path) if p.returncode == 0 else None


def probe_caps():
    runtime = os.environ.get('XDG_RUNTIME_DIR', '')
    if not shutil.which('systemd-run') or not runtime or \
            not os.path.exists(os.path.join(runtime, 'systemd', 'private')):
        return False
    p = subprocess.run(['systemctl', '--user', 'show', '--property=ControlGroup', '--value'], capture_output=True,
                       text=True)
    try:
        with open('/sys/fs/cgroup%s/cgroup.controllers' % p.stdout.strip()) as f:
            have = f.read().split()
    except OSError:
        return False
    return all(c in have for c in ('memory', 'pids', 'cpu'))


SANDBOX, CAPS = probe_sandbox(), probe_caps()
print('sandbox: %s; caps: %s' % (SANDBOX or 'off', 'on' if CAPS else 'off'), file=sys.stderr)


def wait_for_name(name, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        if subprocess.run(['busctl', '--user', 'status', name], capture_output=True).returncode == 0:
            return
        time.sleep(0.05)
    raise AssertionError('%s never took its name' % name)


class Server:
    """vibeos-dev-mcp, as a client runs it: its stdin and stdout are the protocol, its stderr is kept"""

    def __init__(self, env):
        self.stderr = tempfile.TemporaryFile()
        self.proc = subprocess.Popen([MCP], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=self.stderr)
        self.sel = selectors.DefaultSelector()
        self.sel.register(self.proc.stdout, selectors.EVENT_READ)
        self.pending = b''
        self.next_id = 1

    def send_raw(self, data):
        self.proc.stdin.write(data)
        self.proc.stdin.flush()

    def send(self, message):
        self.send_raw(json.dumps(message).encode() + b'\n')

    def recv(self, timeout=60):
        """the next message, or None when there is none in `timeout` seconds"""
        end = time.time() + timeout
        while b'\n' not in self.pending:
            left = end - time.time()
            if left <= 0 or not self.sel.select(left):
                return None
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                return None
            self.pending += chunk
        line, self.pending = self.pending.split(b'\n', 1)
        assert b'\r' not in line
        return json.loads(line)

    def request(self, method, params=None, modern=True, timeout=60, id=None):
        if id is None:
            id = self.next_id
            self.next_id += 1
        params = dict(params or {})
        if modern:
            params['_meta'] = META
        self.send({'jsonrpc': '2.0', 'id': id, 'method': method, 'params': params})
        reply = self.recv(timeout)
        assert reply is not None, 'no answer to %s' % method
        assert reply.get('id') == id, reply
        return reply

    def call(self, tool, arguments=None, modern=True, timeout=60):
        """the tool's result (a CallToolResult)"""
        reply = self.request('tools/call', {'name': tool, 'arguments': arguments or {}}, modern, timeout)
        assert 'result' in reply, reply
        return reply['result']

    def ok(self, tool, arguments=None, **kw):
        """the tool's structuredContent, which must not be an error"""
        result = self.call(tool, arguments, **kw)
        assert not result.get('isError'), result['content'][0]['text']
        return result['structuredContent']

    def error_text(self, tool, arguments=None):
        result = self.call(tool, arguments)
        assert result.get('isError') is True, result
        assert 'structuredContent' not in result
        return result['content'][0]['text']

    def close(self, timeout=10):
        """stdin closed: it must leave, with nothing from the sanitizers"""
        if self.proc.poll() is None:
            self.proc.stdin.close()
            try:
                self.proc.wait(timeout)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait()
                raise AssertionError('vibeos-dev-mcp did not leave when stdin closed')
        self.stderr.seek(0)
        err = self.stderr.read().decode(errors='replace')
        self.stderr.close()
        return self.proc.returncode, err


class Env:
    def __init__(self, **extra):
        self.base = tempfile.mkdtemp(prefix='mcp-test-')
        env = {k: v for k, v in os.environ.items() if not k.startswith('VIBEOS_DEVD_')}
        env.update(VIBEOS_DEVD_ROOT=self.base, VIBEOS_SDK_TEMPLATES=TEMPLATES, VIBEOS_SDK_DOCS=DOCS,
                   VIBEOS_DEVD_IDLE='0')
        if SANDBOX:
            env['VIBEOS_SANDBOX'] = SANDBOX
        else:
            env['VIBEOS_DEVD_SANDBOX'] = 'off'
        if not CAPS:
            env['VIBEOS_DEVD_CAPS'] = 'off'
        env.update(extra)
        self.env = env
        self.devd = None
        self.installer = None

    def start(self):
        self.devd = subprocess.Popen([DEVD], env=self.env)
        wait_for_name('vibeos.Devd')

    def start_installer(self, result='done'):
        self.installer_log = os.path.join(self.base, 'installer.log')
        self.installer = subprocess.Popen([FAKE_INSTALLER], env=dict(self.env, FAKE_INSTALLER_RESULT=result,
                                                                     FAKE_INSTALLER_LOG=self.installer_log))
        wait_for_name('vibeos.Installer')

    def project(self, app_id):
        return os.path.join(self.base, 'projects', app_id)

    def write(self, app_id, relative, text):
        path = os.path.join(self.project(app_id), relative)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)

    def cleanup(self):
        for p in (self.devd, self.installer):
            if p and p.poll() is None:
                p.terminate()
                try:
                    p.wait(10)
                except subprocess.TimeoutExpired:
                    p.kill()
                    p.wait()
        if KEEP:
            print('kept %s' % self.base, file=sys.stderr)
        else:
            shutil.rmtree(self.base, ignore_errors=True)


class Base(unittest.TestCase):
    def setUp(self):
        self.e = Env()
        self.addCleanup(self.e.cleanup)
        self.e.start()
        self.s = Server(self.e.env)
        self.addCleanup(self.close_server)

    def close_server(self):
        if not self.s:
            return
        rc, err = self.s.close()
        self.assertEqual(rc, 0, err)
        for word in SANITIZERS:
            self.assertNotIn(word, err)

    def wait(self, job, timeout=300):
        end = time.time() + timeout
        while time.time() < end:
            status = self.s.ok('vibe_job_status', {'job': job, 'wait_seconds': 30}, timeout=60)
            if status['done']:
                return status
        raise AssertionError('job %d never finished' % job)

    def whole_log(self, job, max_bytes=100):
        """the job's log so far, read by offsets in small reads"""
        text, offset = '', 0
        for _ in range(10000):
            logs = self.s.ok('vibe_job_logs', {'job': job, 'offset': offset, 'max_bytes': max_bytes})
            self.assertEqual(logs['offset'], offset)
            text += logs['text']
            offset = logs['next_offset']
            if not logs['more'] or not logs['text']:
                return text
        raise AssertionError('the log never ended')


class Handshake(Base):
    def test_legacy_initialize(self):
        r = self.s.request('initialize', {'protocolVersion': '2025-06-18', 'capabilities': {},
                                          'clientInfo': {'name': 'old', 'version': '1'}}, modern=False)['result']
        self.assertEqual(r['protocolVersion'], '2025-06-18')
        self.assertEqual(r['capabilities'], {'tools': {'listChanged': False}})
        self.assertEqual(r['serverInfo']['name'], 'vibeos-dev-mcp')
        self.assertIn('vibe_project_create', r['instructions'])
        self.assertNotIn('resultType', r)
        self.s.send({'jsonrpc': '2.0', 'method': 'notifications/initialized'})
        r = self.s.request('tools/list', modern=False)['result']
        self.assertEqual({t['name'] for t in r['tools']}, TOOLS)
        self.assertNotIn('resultType', r)
        self.assertEqual(self.s.request('ping', modern=False)['result'], {})
        # a version it does not know: the newest of the older ones, and the client decides
        r = self.s.request('initialize', {'protocolVersion': '1999-01-01', 'capabilities': {}}, modern=False)
        self.assertEqual(r['result']['protocolVersion'], '2025-11-25')

    def test_modern_requests(self):
        r = self.s.request('server/discover')['result']
        self.assertEqual(r['supportedVersions'][0], LATEST)
        self.assertIn('2025-11-25', r['supportedVersions'])
        self.assertEqual(r['resultType'], 'complete')
        self.assertEqual(r['_meta']['io.modelcontextprotocol/serverInfo']['name'], 'vibeos-dev-mcp')
        self.assertIn('tools', r['capabilities'])
        self.assertIsInstance(r['ttlMs'], int)
        self.assertEqual(r['cacheScope'], 'public')
        r = self.s.request('tools/list')['result']
        self.assertEqual(r['resultType'], 'complete')
        self.assertIn('ttlMs', r)
        r = self.s.call('vibe_project_list')
        self.assertEqual(r['resultType'], 'complete')
        self.assertEqual(r['structuredContent']['templates'], ['basic-gtk'])

    def test_what_a_request_must_carry(self):
        # no version, no initialize
        r = self.s.request('tools/list', modern=False)
        self.assertEqual(r['error']['code'], -32602)
        # a version it does not support
        meta = dict(META, **{'io.modelcontextprotocol/protocolVersion': '2030-01-01'})
        self.s.send({'jsonrpc': '2.0', 'id': 'v', 'method': 'tools/list', 'params': {'_meta': meta}})
        r = self.s.recv()
        self.assertEqual(r['id'], 'v')
        self.assertEqual(r['error']['code'], -32022)
        self.assertEqual(r['error']['data']['requested'], '2030-01-01')
        self.assertIn(LATEST, r['error']['data']['supported'])
        # no client capabilities
        meta = {'io.modelcontextprotocol/protocolVersion': LATEST}
        self.s.send({'jsonrpc': '2.0', 'id': 'c', 'method': 'tools/list', 'params': {'_meta': meta}})
        self.assertEqual(self.s.recv()['error']['code'], -32602)
        # only tools here
        for method in ('resources/list', 'prompts/list', 'sampling/createMessage', 'x' * 500):
            self.assertEqual(self.s.request(method)['error']['code'], -32601, method)

    def test_the_tools(self):
        tools = self.s.request('tools/list')['result']['tools']
        self.assertEqual({t['name'] for t in tools}, TOOLS)
        for t in tools:
            schema = t['inputSchema']
            self.assertEqual(schema['type'], 'object', t['name'])
            self.assertIs(schema['additionalProperties'], False, t['name'])
            self.assertTrue(t['description'], t['name'])
            self.assertIs(t['annotations']['openWorldHint'], False)
        read_only = {t['name'] for t in tools if t['annotations']['readOnlyHint']}
        self.assertNotIn('vibe_package_install', read_only)
        self.assertIn('vibe_job_logs', read_only)
        # no publishing, and a client that asks is told so
        r = self.s.request('tools/call', {'name': 'vibe_market_submit', 'arguments': {}})
        self.assertEqual(r['error']['code'], -32602)
        self.assertIn('nothing was sent', r['error']['message'])
        r = self.s.request('tools/call', {'name': 'rm -rf /', 'arguments': {}})
        self.assertEqual(r['error']['code'], -32602)

    def test_closing_stdin_ends_it(self):
        start = time.time()
        rc, err = self.s.close()
        self.s = None
        self.assertEqual(rc, 0, err)
        self.assertLess(time.time() - start, 5)


class Flow(Base):
    def test_create_check_build_run_cancel_logs(self):
        s, e = self.s, self.e
        created = s.ok('vibe_project_create', {'app_id': 'top.example.flow', 'name': 'Flow'})
        self.assertEqual(created['path'], e.project('top.example.flow'))
        self.assertEqual([p['project'] for p in s.ok('vibe_project_list')['projects']], ['top.example.flow'])
        info = s.ok('vibe_project_info', {'project': 'top.example.flow'})
        self.assertEqual(info['name'], 'Flow')
        self.assertIs(info['built'], False)
        self.assertEqual(info['sandbox'], 'on' if SANDBOX else 'off')
        self.assertEqual(s.ok('vibe_project_check', {'project': 'top.example.flow'}),
                         {'project': 'top.example.flow', 'valid': True, 'problems': []})
        # the agent's own file tools write the project: a program with no dependencies, so it builds anywhere
        e.write('top.example.flow', 'meson.build', APP_MESON % dict(id='top.example.flow', exe='flow'))
        e.write('top.example.flow', 'src/meson.build', SRC_MESON % 'flow')
        e.write('top.example.flow', 'src/main.c', SLEEPER)

        build = s.ok('vibe_build_start', {'project': 'top.example.flow'})
        self.assertEqual(build['kind'], 'build')
        self.assertEqual(s.ok('vibe_build_start', {'project': 'top.example.flow'})['job'], build['job'])
        status = self.wait(build['job'])
        self.assertEqual(status['state'], 'succeeded', status)
        self.assertEqual(status['exit_status'], 0)
        self.assertGreater(status['finished'], 0)
        log = self.whole_log(build['job'])
        self.assertEqual(len(log.encode()), status['log_size'])
        self.assertIn('meson setup', log)
        self.assertIn('[succeeded, exit status 0]', log)
        tail = s.ok('vibe_job_logs', {'job': build['job'], 'tail': True, 'max_bytes': 40})
        self.assertTrue(log.endswith(tail['text']))
        self.assertLessEqual(len(tail['text'].encode()), 40)
        self.assertIs(s.ok('vibe_project_info', {'project': 'top.example.flow'})['built'], True)

        run = s.ok('vibe_app_launch', {'project': 'top.example.flow'})
        end = time.time() + 30
        while 'up and running' not in self.whole_log(run['job'], 4096) and time.time() < end:
            time.sleep(0.2)
        self.assertIn('up and running', self.whole_log(run['job'], 4096))
        running = s.ok('vibe_job_status', {'job': run['job']})
        self.assertEqual(running['state'], 'running')
        self.assertIs(running['done'], False)
        cancelled = s.ok('vibe_job_cancel', {'job': run['job']})
        self.assertEqual(cancelled['job'], run['job'])
        self.assertEqual(self.wait(run['job'])['state'], 'cancelled')
        self.assertIn('[cancelled', self.whole_log(run['job'], 65536))
        jobs = s.ok('vibe_job_list', {'project': 'top.example.flow'})['jobs']
        self.assertEqual([(j['kind'], j['state']) for j in jobs], [('run', 'cancelled'), ('build', 'succeeded')])
        # a finished job is left as it is
        self.assertEqual(s.ok('vibe_job_cancel', {'job': build['job']})['state'], 'succeeded')

    def test_a_failed_build_says_why(self):
        s, e = self.s, self.e
        s.ok('vibe_project_create', {'app_id': 'top.example.broken'})
        e.write('top.example.broken', 'meson.build', "project('b', 'c')\nexecutable('b', 'main.c')\n")
        e.write('top.example.broken', 'main.c', 'int main (void) { return undeclared_thing; }\n')
        status = self.wait(s.ok('vibe_build_start', {'project': 'top.example.broken'})['job'])
        self.assertEqual(status['state'], 'failed')
        self.assertIn('undeclared_thing', status['log_tail'])

    @unittest.skipUnless(shutil.which('dpkg-deb'), 'no dpkg-deb')
    def test_package_and_install(self):
        s, e = self.s, self.e
        s.ok('vibe_project_create', {'app_id': 'top.example.pack'})
        e.write('top.example.pack', 'meson.build', APP_MESON % dict(id='top.example.pack', exe='pack'))
        e.write('top.example.pack', 'src/meson.build', SRC_MESON % 'pack')
        e.write('top.example.pack', 'src/main.c', SLEEPER)
        package = s.ok('vibe_package_create', {'project': 'top.example.pack'})
        status = self.wait(package['job'])
        self.assertEqual(status['state'], 'succeeded', status.get('log_tail'))
        info = s.ok('vibe_package_info', {'project': 'top.example.pack'})
        self.assertIs(info['valid'], True, info)
        self.assertEqual(info['package'], 'localapp-top.example.pack')
        self.assertEqual(info['permissions'], [])
        self.assertTrue(os.path.isfile(info['file']))
        self.assertEqual(self.wait(s.ok('vibe_package_validate', {'project': 'top.example.pack'})['job'])['state'],
                         'succeeded')
        e.start_installer('done')
        install = s.ok('vibe_package_install', {'project': 'top.example.pack'})
        self.assertEqual(self.wait(install['job'])['state'], 'succeeded')
        with open(e.installer_log) as f:
            self.assertEqual(f.read().split()[:2], ['InstallFile', info['file']])

    def test_sdk_documents(self):
        s = self.s
        docs = s.ok('vibe_sdk_read')['documents']
        self.assertIn('docs/agents.md', docs)
        self.assertIn('docs/manifest.md', docs)
        self.assertIn('templates/basic-gtk/src/main.c', docs)
        result = s.call('vibe_sdk_read', {'path': 'docs/agents.md'})
        self.assertTrue(result['content'][0]['text'].startswith('[docs/agents.md]\n# Coding agents'))
        self.assertIn('claude mcp add', result['structuredContent']['text'])
        hits = s.ok('vibe_sdk_search', {'query': 'X-VibeOS-Permissions', 'max_results': 3})['hits']
        self.assertTrue(hits)
        self.assertLessEqual(len(hits), 3)
        self.assertTrue(all(h['path'].startswith(('docs/', 'templates/')) for h in hits))


class Cancel(Base):
    def test_a_cancelled_wait_gets_no_answer(self):
        s, e = self.s, self.e
        s.ok('vibe_project_create', {'app_id': 'top.example.slow'})
        e.write('top.example.slow', 'meson.build', SLOW_MESON)
        job = s.ok('vibe_build_start', {'project': 'top.example.slow'})['job']
        s.send({'jsonrpc': '2.0', 'id': 77, 'method': 'tools/call',
                'params': {'_meta': META, 'name': 'vibe_job_status', 'arguments': {'job': job, 'wait_seconds': 30}}})
        time.sleep(0.5)
        start = time.time()
        s.send({'jsonrpc': '2.0', 'method': 'notifications/cancelled', 'params': {'requestId': 77}})
        r = s.request('ping', id=78, timeout=10)
        self.assertEqual(r['id'], 78)
        self.assertLess(time.time() - start, 5)
        self.assertIsNone(s.recv(1))
        s.ok('vibe_job_cancel', {'job': job})
        self.assertEqual(self.wait(job)['state'], 'cancelled')


class BadInput(Base):
    def test_hostile_app_ids(self):
        s = self.s
        for bad in ('../../etc', '/etc/passwd', 'top.example.x/../../y', 'top.example.x/y', 'a', 'top..example',
                    'top.example.x;rm -rf ~', 'top.example.é', 'top.example.x\n', '.', '', 'x' * 300,
                    'top.example.' + 'a' * 250):
            for tool, key in (('vibe_project_create', 'app_id'), ('vibe_project_info', 'project'),
                              ('vibe_build_start', 'project'), ('vibe_package_create', 'project'),
                              ('vibe_package_install', 'project'), ('vibe_job_list', 'project')):
                text = s.error_text(tool, {key: bad})
                self.assertRegex(text, r'is not an app id|characters', '%s %r' % (tool, bad))
        # nothing was made, anywhere
        projects = os.path.join(self.e.base, 'projects')
        self.assertEqual(os.listdir(projects) if os.path.isdir(projects) else [], [])
        self.assertEqual(sorted(os.listdir(self.e.base)), sorted(set(os.listdir(self.e.base)) & {'state', 'cache',
                                                                                                 'projects'}))

    def test_paths_out_of_the_sdk(self):
        for bad in ('../../../etc/passwd', '/etc/passwd', 'docs/../../../etc/passwd',
                    'templates/basic-gtk/../../../../etc/passwd', 'docs', 'docs/', 'etc/passwd', '~/.ssh/id_rsa',
                    'templates/basic-gtk/./meson.build', 'docs/' + 'a' * 600):
            text = self.s.error_text('vibe_sdk_read', {'path': bad})
            self.assertRegex(text, r'is not a document|there is no document|characters', bad)

    def test_arguments_of_the_wrong_kind(self):
        s = self.s
        cases = [
            ('vibe_job_status', {'job': '1'}, 'whole number'),
            ('vibe_job_status', {'job': 1.5}, 'whole number'),
            ('vibe_job_status', {'job': True}, 'whole number'),
            ('vibe_job_status', {'job': 0}, ' to '),
            ('vibe_job_status', {'job': -1}, ' to '),
            ('vibe_job_status', {'job': 2 ** 40}, ' to '),
            ('vibe_job_status', {'job': 1, 'wait_seconds': 31}, ' to '),
            ('vibe_job_status', {}, 'required'),
            ('vibe_job_logs', {'job': 1, 'max_bytes': 65537}, ' to '),
            ('vibe_job_logs', {'job': 1, 'max_bytes': 0}, ' to '),
            ('vibe_job_logs', {'job': 1, 'tail': 'yes'}, 'true or false'),
            ('vibe_job_logs', {'job': 1, 'offset': -5}, ' to '),
            ('vibe_project_info', {'project': ['top.example.x']}, 'is a string'),
            ('vibe_project_info', {'project': 'top.example.x', 'sudo': True}, 'there is no argument'),
            ('vibe_project_list', {'x': 1}, 'there is no argument'),
            ('vibe_sdk_search', {'query': ''}, 'characters'),
            ('vibe_sdk_search', {'query': 'x' * 201}, 'characters'),
            ('vibe_sdk_search', {'query': 'x', 'max_results': 1000}, ' to '),
            ('vibe_project_create', {'app_id': 'top.example.n', 'name': 'n' * 65}, 'characters'),
            ('vibe_project_create', {'app_id': 'top.example.n', 'template': '../../etc'}, 'template'),
        ]
        for tool, args, expect in cases:
            self.assertIn(expect, s.error_text(tool, args), (tool, args))
        # an unknown job is devd's answer, as an error
        self.assertIn('no job', s.error_text('vibe_job_status', {'job': 9999}))
        # malformed calls are the protocol's errors
        for params in ({'name': 'vibe_project_list', 'arguments': [1]}, {'arguments': {}}, {'name': 5},
                       {'name': 'vibe_project_list', 'arguments': 'x'}):
            r = s.request('tools/call', params)
            self.assertEqual(r['error']['code'], -32602, params)

    def test_messages_that_are_not_right(self):
        s = self.s
        for raw, code in ((b'not json', -32700), (b'{"jsonrpc": "2.0", "id": 1, "method": ', -32700),
                          (b'\xff\xfe{}', -32700), (b'[{"jsonrpc": "2.0", "id": 1, "method": "ping"}]', -32600),
                          (b'"just a string"', -32600), (b'{"jsonrpc": "1.0", "id": 1, "method": "ping"}', -32600),
                          (b'{"jsonrpc": "2.0", "id": null, "method": "ping"}', -32600),
                          (b'{"jsonrpc": "2.0", "id": true, "method": "ping"}', -32600),
                          (b'{"jsonrpc": "2.0", "id": 1.5, "method": "ping"}', -32600),
                          (b'{"jsonrpc": "2.0", "id": 1}', -32600),
                          (b'{"jsonrpc": "2.0", "id": 1, "method": 7}', -32600),
                          (b'{"jsonrpc": "2.0", "id": 1, "method": "tools/list", "params": [1]}', -32602)):
            s.send_raw(raw + b'\n')
            r = s.recv(10)
            self.assertIsNotNone(r, raw)
            self.assertEqual(r['error']['code'], code, raw)
        # notifications and answers get no answer; a blank line is nothing
        s.send_raw(b'{"jsonrpc": "2.0", "method": "tools/call", "params": {"name": "vibe_project_list"}}\n\n  \n')
        s.send_raw(b'{"jsonrpc": "2.0", "id": 5, "result": {}}\n')
        self.assertEqual(s.request('ping')['result']['resultType'], 'complete')

    def test_too_long_and_too_deep(self):
        s = self.s
        s.send_raw(b'{"jsonrpc": "2.0", "id": 1, "method": "ping", "params": {"pad": "' + b'x' * (2 * 1024 * 1024) +
                   b'"}}\n')
        r = s.recv(30)
        self.assertEqual(r['error']['code'], -32600)
        self.assertNotIn('id', r)
        s.send_raw(b'[' * 100000 + b'\n')
        self.assertEqual(s.recv(10)['error']['code'], -32600)
        s.send_raw(b'{"a":' * 70 + b'1' + b'}' * 70 + b'\n')
        self.assertEqual(s.recv(10)['error']['code'], -32600)
        # still there, and a long line in pieces is one line
        line = json.dumps({'jsonrpc': '2.0', 'id': 'big', 'method': 'ping',
                           'params': {'_meta': META, 'pad': 'y' * 500000}}).encode() + b'\n'
        for i in range(0, len(line), 4096):
            s.send_raw(line[i:i + 4096])
        self.assertEqual(s.recv(10)['id'], 'big')

    def test_reads_are_bounded(self):
        s, e = self.s, self.e
        s.ok('vibe_project_create', {'app_id': 'top.example.loud'})
        e.write('top.example.loud', 'meson.build',
                "project('loud', 'c')\ncustom_target('loud', output: 'loud.txt', build_by_default: true,\n"
                "  command: ['sh', files('loud.sh'), '@OUTPUT@'])\n")
        e.write('top.example.loud', 'loud.sh',
                'seq 1 60000\ni=0\nwhile [ $i -lt 400 ]; do echo %s; i=$((i + 1)); done\necho done > "$1"\n'
                % ('\u00e9' * 100))
        job = s.ok('vibe_build_start', {'project': 'top.example.loud'})['job']
        status = self.wait(job)
        self.assertGreater(status['log_size'], 200000)
        logs = s.ok('vibe_job_logs', {'job': job, 'max_bytes': 65536})
        self.assertLessEqual(len(logs['text'].encode()), 65536)
        self.assertTrue(logs['more'])
        # every read ends on a character: the whole log comes back as it is, é and all
        text = self.whole_log(job, max_bytes=999)
        self.assertEqual(len(text.encode()), status['log_size'])
        self.assertIn('é' * 100, text)
        self.assertNotIn('�', text)


class NoDaemon(unittest.TestCase):
    def test_devd_not_there(self):
        e = Env()
        self.addCleanup(e.cleanup)
        s = Server(e.env)
        text = s.call('vibe_project_list')['content'][0]['text']
        self.assertIn('vibeos-devd cannot be reached', text)
        rc, err = s.close()
        self.assertEqual(rc, 0, err)
        for word in SANITIZERS:
            self.assertNotIn(word, err)


if __name__ == '__main__':
    unittest.main(verbosity=2)
