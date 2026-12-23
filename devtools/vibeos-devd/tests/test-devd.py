#!/usr/bin/env python3
"""vibeos-devd and vibe-sdk end to end, on a private session bus (run under dbus-run-session): a project from the
template, its checks, builds that succeed, fail, queue, are cancelled and time out, runs, a daemon that is stopped
under a job, the developer sandbox (a hostile project, a sandbox that is missing or turned off), the fetch step of a
project with Meson wraps, the resource caps (a user manager that is there, missing or turned off), packages (what
they hold, the permissions they declare, what is refused, validation) and installs through a stand-in for App
Installer (VIBEOS_TEST_FAKE_INSTALLER), the SDK's documents (VIBEOS_TEST_SDK_DOCS), and coding agents' sessions: a
stand-in agent (stand-in-agent.py) that drives vibeos-dev-mcp (VIBEOS_DEV_MCP) from inside its sandbox, behind the
Vibe Dev mode key (VIBEOS_TEST_DICTATE_SCHEMA, the vibeos.Dictate schema; in a key file of the test's own), and the
profiles the SDK ships (the agents directory beside TEMPLATES), which are only read: no real agent is ever started.
Usage: test-devd.py VIBEOS-DEVD VIBE-SDK TEMPLATES

VIBEOS_SANDBOX names the vibeos-sandbox to test with (the build tree's); without one that works here (no user
namespaces, in a chroot) the jobs run with VIBEOS_DEVD_SANDBOX=off and the sandbox's own tests are skipped. The caps
need the user's systemd (systemd-run, a user manager with the memory, pids and cpu controllers, which starts a scope
when asked); without it they are off and their own tests are skipped. A test that fails while devd found the user
manager silent ("does not answer": a busy machine's manager can be slow for longer than devd waits) is skipped too,
saying so: the caps could not be applied then, which is the case devd refuses to build in. VIBEOS_DEVD_TEST_KEEP=1
keeps each test's directory for a look afterwards."""
import ctypes
import functools
import hashlib
import http.server
import io
import json
import os
import re
import shutil
import signal
import socket
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
import threading
import time
import unittest
import urllib.request

DEVD, SDK, TEMPLATES = (os.path.abspath(p) for p in sys.argv[1:4])
del sys.argv[1:4]

PLAIN_MESON = "project('plain', 'c', version: '0.1.0')\nsubdir('src')\n"
PLAIN_SRC_MESON = "executable('%s', 'main.c')\n"
HELLO = '#include <stdio.h>\nint main (void) { puts ("hello from run"); return %d; }\n'
SLOW_MESON = (
    "project('slow', 'c')\n"
    "custom_target('slow', output: 'slow.txt', build_by_default: true,\n"
    "  command: ['sh', '-c', 'echo sleeping; sleep %s; echo done > @OUTPUT@'])\n")
KEEP = os.environ.get('VIBEOS_DEVD_TEST_KEEP') == '1'


def probe_sandbox():
    """the vibeos-sandbox to test with, and why not when there is none"""
    path = os.environ.get('VIBEOS_SANDBOX') or shutil.which('vibeos-sandbox') or ''
    if not path or not os.access(path, os.X_OK):
        return None, 'no vibeos-sandbox (VIBEOS_SANDBOX names the one to test)'
    p = subprocess.run([path, 'dev', '--', 'true'], capture_output=True, text=True, timeout=60)
    if p.returncode != 0:
        return None, '%s dev cannot run here: %s' % (path, (p.stderr.strip().splitlines() or ['?'])[-1])
    return os.path.abspath(path), ''


def probe_caps():
    """whether the resource caps can be applied here, and why not: a user manager that answers, has the controllers
    and starts a scope, as devd's steps need, each within devd's own 10 s"""
    runtime = os.environ.get('XDG_RUNTIME_DIR', '')
    if not shutil.which('systemd-run'):
        return False, 'no systemd-run'
    if not runtime or not os.path.exists(os.path.join(runtime, 'systemd', 'private')):
        return False, 'no systemd user manager'
    try:
        p = subprocess.run(['systemctl', '--user', 'show', '--property=ControlGroup', '--value'], capture_output=True,
                           text=True, timeout=10)
        if p.returncode != 0 or not p.stdout.startswith('/'):
            return False, 'the user manager does not answer: %s' % (p.stderr.strip() or 'no cgroup')
        q = subprocess.run(['systemd-run', '--user', '--scope', '--quiet', '--collect', '--', 'true'],
                           capture_output=True, text=True, timeout=10)
        if q.returncode != 0:
            return False, 'the user manager starts no scope: %s' % (q.stderr.strip().splitlines() or ['?'])[-1]
    except subprocess.TimeoutExpired as e:
        return False, 'the user manager does not answer within 10 s (%s)' % e.cmd[0]
    try:
        with open('/sys/fs/cgroup%s/cgroup.controllers' % p.stdout.strip()) as f:
            have = f.read().split()
    except OSError as e:
        return False, 'the user manager\'s cgroup: %s' % e
    missing = [c for c in ('memory', 'pids', 'cpu') if c not in have]
    if missing:
        return False, 'the user manager has no %s controller' % ', '.join(missing)
    return True, ''


SANDBOX, NO_SANDBOX = probe_sandbox()
CAPS, NO_CAPS = probe_caps()
print('sandbox: %s; caps: %s' % (SANDBOX or 'off (%s)' % NO_SANDBOX, 'on' if CAPS else 'off (%s)' % NO_CAPS),
      file=sys.stderr)


def processes_under(path):
    """the processes whose command line names `path` (a test's own directory)"""
    found = []
    for pid in os.listdir('/proc'):
        if not pid.isdigit() or int(pid) == os.getpid():
            continue
        try:
            with open('/proc/%s/cmdline' % pid, 'rb') as f:
                if path.encode() in f.read():
                    found.append(int(pid))
        except OSError:
            pass
    return found


# what devd says when the user manager stops answering in the middle of a run (devd-caps.c)
MANAGER_SILENT = 'the systemd user manager does not answer'


def heard(p):
    """a finished vibe-sdk, busctl or gdbus: kept when devd said the user manager did not answer (Env.said)"""
    text = (p.stdout or '') + (p.stderr or '')
    if MANAGER_SILENT in text:
        Env.said.append(text)
    return p


class Env:
    """a daemon on the private bus. Its files are under a directory of its own: VIBEOS_DEVD_ROOT, or with home=True
    a home of its own (HOME), where they are where they are on a phone (~/.local/share/vibeos/projects…)"""

    live = []           # the environments not cleaned up yet
    said = []           # what vibe-sdk printed with MANAGER_SILENT in it

    def __init__(self, home=False, **extra):
        self.base = tempfile.mkdtemp(prefix='devd-test-')
        self.bg = []    # vibe-sdk run in the background (sdk_bg)
        Env.live.append(self)
        self.home = os.path.join(self.base, 'home') if home else None
        env = {k: v for k, v in os.environ.items() if not k.startswith('VIBEOS_DEVD_')}
        env.update(VIBEOS_SDK_TEMPLATES=TEMPLATES, VIBEOS_DEVD_IDLE='0')
        if os.environ.get('VIBEOS_TEST_SDK_DOCS'):
            env['VIBEOS_SDK_DOCS'] = os.environ['VIBEOS_TEST_SDK_DOCS']
        if home:
            os.mkdir(self.home)
            env['HOME'] = self.home
            for k in ('XDG_DATA_HOME', 'XDG_STATE_HOME', 'XDG_CACHE_HOME', 'XDG_CONFIG_HOME'):
                env.pop(k, None)
        else:
            env['VIBEOS_DEVD_ROOT'] = self.base
        if SANDBOX:
            env['VIBEOS_SANDBOX'] = SANDBOX
        else:
            env['VIBEOS_DEVD_SANDBOX'] = 'off'
        if not CAPS:
            env['VIBEOS_DEVD_CAPS'] = 'off'
        # never the user's own settings (Vibe Dev mode is a key in them): the sessions' tests have a key file
        env['GSETTINGS_BACKEND'] = 'memory'
        env.update(extra)
        self.env = env
        self.devd = None

    def start(self, cwd=None, **extra):
        self.env.update(extra)
        self.devd = subprocess.Popen([DEVD], env=self.env, cwd=cwd)
        for _ in range(100):
            if subprocess.run(['busctl', '--user', 'status', 'vibeos.Devd'], capture_output=True).returncode == 0:
                return
            if self.devd.poll() is not None:
                raise RuntimeError('vibeos-devd exited with %s' % self.devd.returncode)
            time.sleep(0.1)
        raise RuntimeError('vibeos-devd never took its name')

    def stop(self):
        if self.devd and self.devd.poll() is None:
            self.devd.terminate()
            try:
                self.devd.wait(10)
            except subprocess.TimeoutExpired:
                self.devd.kill()
        self.devd = None

    def sdk(self, *args, check=None, timeout=60):
        p = heard(subprocess.run([SDK, *args], env=self.env, capture_output=True, text=True, timeout=timeout))
        if check is not None:
            assert p.returncode == check, 'vibe-sdk %s: rc %d\n%s%s' % (' '.join(args), p.returncode, p.stdout, p.stderr)
        return p

    def sdk_bg(self, *args):
        p = subprocess.Popen([SDK, *args], env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.bg.append(p)
        return p

    def call(self, *args):
        return heard(subprocess.run(['busctl', '--user', 'call', 'vibeos.Devd', '/vibeos/Devd', *args],
                                    capture_output=True, text=True))

    def project(self, app_id):
        if self.home:
            return os.path.join(self.home, '.local', 'share', 'vibeos', 'projects', app_id)
        return os.path.join(self.base, 'projects', app_id)

    def build_dir(self, app_id):
        if self.home:
            return os.path.join(self.home, '.cache', 'vibeos', 'devd', 'build', app_id)
        return os.path.join(self.base, 'cache', 'build', app_id)

    def db(self):
        state = os.path.join(self.home, '.local', 'state', 'vibeos', 'devd') if self.home else \
            os.path.join(self.base, 'state')
        return sqlite3.connect(os.path.join(state, 'devd.db'))

    def audit(self):
        with self.db() as db:
            return [tuple(r) for r in db.execute('SELECT event, project, detail FROM audit ORDER BY id')]

    def write(self, app_id, relative, text):
        path = os.path.join(self.project(app_id), relative)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w') as f:
            f.write(text)

    def init_plain(self, app_id, source=HELLO % 0):
        """a project with no dependencies, so it builds anywhere"""
        self.sdk('init', app_id, check=0)
        self.write(app_id, 'meson.build', PLAIN_MESON)
        self.write(app_id, 'src/meson.build', PLAIN_SRC_MESON % app_id.split('.')[-1].lower())
        self.write(app_id, 'src/main.c', source)

    def slow_seconds(self, seconds):
        """`seconds` written so that no other process's command line has it: what to look for once it is stopped"""
        return '%d.%06d' % (seconds, int(time.time() * 1e6) % 1000000)

    def init_slow(self, app_id, seconds):
        self.sdk('init', app_id, check=0)
        self.write(app_id, 'meson.build', SLOW_MESON % seconds)

    def jobs(self, app_id):
        out = self.sdk('jobs', app_id, check=0).stdout.strip().splitlines()
        return [line.split('\t') for line in out]

    def wait_state(self, app_id, wanted, timeout=20):
        end = time.time() + timeout
        while time.time() < end:
            jobs = self.jobs(app_id)
            if jobs and jobs[0][2] == wanted:
                return jobs[0]
            time.sleep(0.1)
        raise AssertionError('%s: no job reached %s, jobs: %s' % (app_id, wanted, self.jobs(app_id)))

    def cleanup(self):
        if self in Env.live:
            Env.live.remove(self)
        self.stop()
        for pid in processes_under(self.base):
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass
        if KEEP:
            print('kept %s' % self.base, file=sys.stderr)
        else:
            shutil.rmtree(self.base, ignore_errors=True)


def compile_command(build):
    """the compile step's command: with the caps on, as many jobs as the default memory cap (1G) holds, one per
    160 MiB and at most the processors and two (devd-caps.h)"""
    if not CAPS:
        return 'meson compile -C %s' % build
    return 'meson compile -C %s -j %d' % (build, min(1024 // 160, len(os.sched_getaffinity(0)) + 2))


def commands(log):
    """the commands a job's log shows, each as it was asked for (what follows the sandbox's and the scope's "--")"""
    return [line[2:].split(' -- ')[-1] for line in log.splitlines() if line.startswith('$ ')]


class DevdTest(unittest.TestCase):
    def setUp(self):
        self.e = Env()
        self.addCleanup(self.e.cleanup)
        self.e.start()

    # ---- projects ----

    def test_templates(self):
        self.assertEqual(self.e.sdk('templates', check=0).stdout.split(), ['basic-gtk'])

    def test_init_from_the_template(self):
        out = self.e.sdk('init', 'top.example.notes', '--name', 'Vibe Notes', check=0).stdout.strip()
        self.assertEqual(out, self.e.project('top.example.notes'))
        root = self.e.project('top.example.notes')
        for f in ('vibeos-app.yaml', 'meson.build', 'src/main.c', 'src/meson.build', 'AGENTS.md', '.gitignore',
                  '.vibeosignore', 'data/top.example.notes.desktop', 'data/top.example.notes.metainfo.xml',
                  'data/top.example.notes.svg'):
            self.assertTrue(os.path.isfile(os.path.join(root, f)), f)
        self.assertFalse(os.path.exists(os.path.join(root, 'gitignore')))
        for dirpath, _, files in os.walk(root):
            for name in files:
                self.assertNotIn('@APP_', name)
                with open(os.path.join(dirpath, name)) as f:
                    self.assertNotIn('@APP_', f.read(), name)
        with open(os.path.join(root, 'vibeos-app.yaml')) as f:
            text = f.read()
        self.assertIn('id: top.example.notes', text)
        self.assertIn('name: "Vibe Notes"', text)
        self.assertTrue(os.listdir(os.path.join(self.e.base, 'projects')) == ['top.example.notes'])
        self.assertIn('top.example.notes\tVibe Notes\t0.1.0\t', self.e.sdk('list', check=0).stdout)
        self.assertIn('no problems', self.e.sdk('check', 'top.example.notes', check=0).stdout)

    def test_a_new_project_has_a_font_awesome_icon(self):
        self.e.sdk('init', 'top.example.tip', '--name', 'Tip calculator', check=0)
        path = os.path.join(self.e.project('top.example.tip'), 'data', 'top.example.tip.svg')
        with open(path) as f:
            svg = f.read()
        # the glyph its name asks for, white on a colour of the palette; the template's plain circle is gone
        self.assertIn('Font Awesome 4.7 "calculator"', svg)
        self.assertIn('<path fill="#ffffff"', svg)
        self.assertNotIn('<circle', svg)
        self.assertRegex(svg, r'<rect width="128" height="128" rx="32" fill="#[0-9a-f]{6}"/>')

    def test_icon_is_set_again(self):
        self.e.sdk('init', 'top.example.a', check=0)
        path = os.path.join(self.e.project('top.example.a'), 'data', 'top.example.a.svg')
        self.assertIn('icon heart on red', self.e.sdk('icon', 'heart', 'red', 'top.example.a', check=0).stdout)
        with open(path) as f:
            svg = f.read()
        self.assertIn('fill="#e53935"', svg)
        self.assertIn('Font Awesome 4.7 "heart"', svg)
        self.e.sdk('icon', 'fa-paper-plane', '#1E88E5', 'top.example.a', check=0)
        with open(path) as f:
            self.assertIn('fill="#1e88e5"', f.read())
        # what is not a glyph or a colour changes nothing, and says what is there
        for args in (('nothing', 'red'), ('heart', 'greenish'), ('heart', '#12345')):
            p = self.e.sdk('icon', *args, 'top.example.a')
            self.assertNotEqual(p.returncode, 0, args)
        self.assertIn('the icons are', self.e.sdk('icon', 'nothing', 'red', 'top.example.a').stderr)
        with open(path) as f:
            self.assertIn('fill="#1e88e5"', f.read())
        self.assertIn('calculator\n', self.e.sdk('icons', check=0).stdout)

    def test_init_refuses_what_is_not_an_id_or_a_name(self):
        for bad in ('../x', 'notes', 'top.1a.b', 'top.a/b.c', 'top.my-app.x', '', '/etc/passwd', 'top..a'):
            p = self.e.sdk('init', bad)
            self.assertNotEqual(p.returncode, 0, bad)
        for bad in ('a"b', 'a\\b', '<b>', 'x' * 65):
            p = self.e.sdk('init', 'top.example.a', '--name', bad)
            self.assertNotEqual(p.returncode, 0, bad)
        p = self.e.sdk('init', 'top.example.a', '--template', '../x')
        self.assertNotEqual(p.returncode, 0)
        p = self.e.sdk('init', 'top.example.a', '--template', 'nope')
        self.assertNotEqual(p.returncode, 0)
        self.assertFalse(os.path.exists(os.path.join(self.e.base, 'projects')) and
                         os.listdir(os.path.join(self.e.base, 'projects')))

    def test_init_twice(self):
        self.e.sdk('init', 'top.example.a', check=0)
        p = self.e.sdk('init', 'top.example.a')
        self.assertEqual(p.returncode, 1)
        self.assertIn('already', p.stderr)

    def test_check_finds_what_is_wrong(self):
        self.e.sdk('init', 'top.example.a', check=0)
        self.e.write('top.example.a', 'vibeos-app.yaml',
                     'schema: 1\napp:\n  id: top.example.b\n  name: A\n  version: 1\n  summary: S\n  colour: red\n'
                     'permissions: [root]\nmarket:\n  icon: assets/icon.png\n')
        meson_build = os.path.join(self.e.project('top.example.a'), 'meson.build')
        os.rename(meson_build, meson_build + '.aside')      # (moved, not deleted: nothing in this run deletes a file)
        p = self.e.sdk('check', 'top.example.a')
        self.assertEqual(p.returncode, 1)
        for part in ('app.colour: unknown key', '"root" is not a permission', 'assets/icon.png is not in the project',
                     'is not the project\'s directory name', 'meson.build: is not in the project'):
            self.assertIn(part, p.stdout)

    def test_check_a_broken_file(self):
        self.e.sdk('init', 'top.example.a', check=0)
        self.e.write('top.example.a', 'vibeos-app.yaml', 'schema: 1\napp: [unclosed\n')
        p = self.e.sdk('check', 'top.example.a')
        self.assertEqual(p.returncode, 1)
        self.assertIn('vibeos-app.yaml', p.stdout)

    def test_the_current_directory_is_the_project(self):
        self.e.sdk('init', 'top.example.a', check=0)
        here = self.e.project('top.example.a')
        for arg in ([], ['.'], [here]):
            p = subprocess.run([SDK, 'check', *arg], env=self.e.env, cwd=here, capture_output=True, text=True)
            self.assertEqual(p.returncode, 0, p.stderr)
        # another directory with the same manifest is not the project: it would build the daemon's own
        other = os.path.join(self.e.base, 'copy')
        shutil.copytree(here, other)
        p = subprocess.run([SDK, 'check', '.'], env=self.e.env, cwd=other, capture_output=True, text=True)
        self.assertEqual(p.returncode, 1)
        self.assertIn('work in that one', p.stderr)
        p = subprocess.run([SDK, 'check'], env=self.e.env, cwd=tempfile.gettempdir(), capture_output=True, text=True)
        self.assertEqual(p.returncode, 1)

    def test_other_ids_are_not_paths(self):
        for call in (['vibeos.Devd1.Projects', 'GetProject', 's', '../x'],
                     ['vibeos.Devd1.Projects', 'ValidateProject', 's', '/etc'],
                     ['vibeos.Devd1.Builds', 'StartBuild', 's', '../../x'],
                     ['vibeos.Devd1.Runtime', 'Launch', 'ss', 'top.example.nothing', ''],
                     ['vibeos.Devd1.Builds', 'GetJob', 'u', '999'],
                     ['vibeos.Devd1.Builds', 'GetJobLog', 'ut', '999', '0']):
            self.assertNotEqual(self.e.call(*call).returncode, 0, call)

    def test_how_the_code_runs_is_in_the_project_info(self):
        self.e.init_plain('top.example.hello')
        info = self.e.call('vibeos.Devd1.Projects', 'GetProject', 's', 'top.example.hello').stdout
        self.assertIn('"sandbox" s "%s"' % ('on' if SANDBOX else 'off'), info)
        self.assertIn('"caps" s "%s"' % ('on' if CAPS else 'off'), info)

    # ---- jobs ----

    def test_build_and_run(self):
        self.e.init_plain('top.example.hello')
        p = self.e.sdk('build', 'top.example.hello')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        build, src = self.e.build_dir('top.example.hello'), self.e.project('top.example.hello')
        self.assertEqual(commands(p.stdout), ['meson setup %s %s' % (build, src), compile_command(build)])
        self.assertIn('[succeeded, exit status 0]', p.stdout)
        p = self.e.sdk('run', '--follow', 'top.example.hello')
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('hello from run', p.stdout)
        self.assertEqual([j[1:] for j in self.e.jobs('top.example.hello')], [['run', 'succeeded', '0'], ['build', 'succeeded', '0']])
        # a second build only compiles
        p = self.e.sdk('build', 'top.example.hello')
        self.assertEqual(p.returncode, 0)
        self.assertEqual(commands(p.stdout), [compile_command(build)])

    def test_each_step_runs_through_the_sandbox_and_the_scope(self):
        self.e.init_plain('top.example.hello')
        p = self.e.sdk('build', 'top.example.hello', check=0)
        lines = [line for line in p.stdout.splitlines() if line.startswith('$ ')]
        self.assertEqual(len(lines), 2)
        for line in lines:
            if CAPS:
                self.assertRegex(line, r'^\$ \S*systemd-run --user --scope ')
            if SANDBOX:
                self.assertIn(' %s dev ' % SANDBOX, line)
        p = self.e.sdk('run', '--follow', 'top.example.hello', check=0)
        if SANDBOX:
            self.assertIn(' %s run ' % SANDBOX, p.stdout)
            self.assertIn("--declared ''", p.stdout)
            self.assertNotIn('--usb', p.stdout)

    def test_a_preview_has_the_usb_devices_its_manifest_lists(self):
        self.e.init_plain('top.example.usbdev')
        path = os.path.join(self.e.project('top.example.usbdev'), 'vibeos-app.yaml')
        with open(path) as f:
            text = f.read()
        with open(path, 'w') as f:
            f.write(text.replace('# permissions:\n#   - files\n',
                                 "permissions:\n  - usb\nusb:\n  - '1D50:6089'\n  - '0483:*'\n"))
        self.e.sdk('build', 'top.example.usbdev', check=0)
        # the preview's command line, whether or not this vibeos-sandbox takes it
        p = self.e.sdk('run', '--follow', 'top.example.usbdev')
        if SANDBOX:
            self.assertIn('--declared usb', p.stdout)
            self.assertRegex(p.stdout, r"--usb '?1d50:6089,0483:\*'?")

    def test_a_program_that_fails_is_a_failed_job(self):
        self.e.init_plain('top.example.fails', HELLO % 3)
        self.e.sdk('build', 'top.example.fails', check=0)
        p = self.e.sdk('run', '--follow', 'top.example.fails')
        self.assertEqual(p.returncode, 1)
        self.assertIn('[failed, exit status 3]', p.stdout)

    def test_run_before_build(self):
        self.e.init_plain('top.example.early')
        p = self.e.sdk('run', 'top.example.early')
        self.assertEqual(p.returncode, 1)
        self.assertIn('not built', p.stderr)

    def test_a_build_that_fails(self):
        self.e.init_plain('top.example.broken', 'int main (void) { return nonsense; }\n')
        p = self.e.sdk('build', 'top.example.broken')
        self.assertEqual(p.returncode, 1)
        self.assertIn('nonsense', p.stdout)
        self.assertEqual(self.e.jobs('top.example.broken')[0][2], 'failed')

    def test_the_log_is_read_by_offset(self):
        self.e.init_plain('top.example.hello')
        self.e.sdk('build', 'top.example.hello', check=0)
        full = subprocess.run([SDK, 'log', '1'], env=self.e.env, capture_output=True, check=True).stdout   # bytes
        self.assertIn(b'[succeeded, exit status 0]', full)
        p = self.e.call('vibeos.Devd1.Builds', 'GetJobLog', 'ut', '1', str(len(full) - 4))
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertTrue(p.stdout.startswith('ayt 4 '), p.stdout)

    def test_cancel_a_build(self):
        seconds = self.e.slow_seconds(30)
        self.e.init_slow('top.example.slow', seconds)
        b = self.e.sdk_bg('build', 'top.example.slow')
        self.e.wait_state('top.example.slow', 'running')
        start = time.time()
        self.e.sdk('cancel', '1', check=0)
        out, _ = b.communicate(timeout=20)
        self.assertEqual(b.returncode, 1, out)
        self.assertLess(time.time() - start, 15, 'the sleeping children were not stopped with it')
        self.assertEqual(self.e.jobs('top.example.slow')[0][2], 'cancelled')
        self.assertIn('[cancelled', out)
        # and nothing of it is left running, in the sandbox or outside it
        time.sleep(0.5)
        self.assertNotEqual(subprocess.run(['pgrep', '-f', 'sleep ' + seconds], capture_output=True).returncode, 0)

    def test_builds_go_one_at_a_time(self):
        self.e.init_slow('top.example.slow', 30)
        self.e.init_plain('top.example.quick')
        slow = self.e.sdk_bg('build', 'top.example.slow')
        self.e.wait_state('top.example.slow', 'running')
        quick = self.e.sdk_bg('build', 'top.example.quick')
        self.e.wait_state('top.example.quick', 'queued')
        time.sleep(0.5)
        self.assertEqual(self.e.jobs('top.example.quick')[0][2], 'queued')
        # asking again for a build already there is that build
        self.assertEqual(self.e.sdk('build', '--help').returncode, 1)   # (not an app id: refused)
        self.e.sdk('cancel', '1', check=0)
        slow.communicate(timeout=20)
        out, _ = quick.communicate(timeout=60)
        self.assertEqual(quick.returncode, 0, out)
        self.assertEqual(self.e.jobs('top.example.quick')[0][2], 'succeeded')

    def test_cancel_a_queued_build(self):
        self.e.init_slow('top.example.slow', 30)
        self.e.init_plain('top.example.quick')
        slow = self.e.sdk_bg('build', 'top.example.slow')
        self.e.wait_state('top.example.slow', 'running')
        quick = self.e.sdk_bg('build', 'top.example.quick')
        self.e.wait_state('top.example.quick', 'queued')
        self.e.sdk('cancel', '2', check=0)
        quick.communicate(timeout=20)
        self.assertEqual(quick.returncode, 1)
        self.assertEqual(self.e.jobs('top.example.quick')[0][2], 'cancelled')
        self.e.sdk('cancel', '1', check=0)
        slow.communicate(timeout=20)

    def test_a_second_request_for_a_build_is_that_build(self):
        self.e.init_slow('top.example.slow', 30)
        slow = self.e.sdk_bg('build', 'top.example.slow')
        self.e.wait_state('top.example.slow', 'running')
        p = self.e.sdk('run', 'top.example.slow')           # not built: no new job either
        self.assertEqual(p.returncode, 1)
        r = self.e.call('vibeos.Devd1.Builds', 'StartBuild', 's', 'top.example.slow')
        self.assertEqual(r.stdout.strip(), 'u 1')
        self.assertEqual(len(self.e.jobs('top.example.slow')), 1)
        self.e.sdk('cancel', '1', check=0)
        slow.communicate(timeout=20)

    def test_cancelling_a_finished_or_unknown_job(self):
        self.e.init_plain('top.example.hello')
        self.e.sdk('build', 'top.example.hello', check=0)
        self.e.sdk('cancel', '1', check=0)                   # finished: nothing to do
        self.assertEqual(self.e.sdk('cancel', '77').returncode, 1)
        self.assertEqual(self.e.sdk('cancel', 'x').returncode, 1)

    def test_idle_daemon_leaves(self):
        self.e.stop()
        self.e.start(VIBEOS_DEVD_IDLE='1')
        self.e.sdk('list', check=0)
        self.assertIsNotNone(self.e.devd.wait(10), 'it should have left')
        self.assertEqual(self.e.devd.returncode, 0)


class Timeout(unittest.TestCase):
    def test_a_build_that_takes_too_long(self):
        e = Env(VIBEOS_DEVD_BUILD_TIMEOUT='2')
        self.addCleanup(e.cleanup)
        e.start()
        e.init_slow('top.example.slow', 30)
        start = time.time()
        p = e.sdk('build', 'top.example.slow')
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertLess(time.time() - start, 20)
        self.assertEqual(e.jobs('top.example.slow')[0][2], 'failed')
        self.assertIn('[failed', p.stdout)


class Restart(unittest.TestCase):
    def test_a_stopped_daemon_leaves_no_job_running(self):
        e = Env()
        self.addCleanup(e.cleanup)
        e.start()
        seconds = e.slow_seconds(8)
        e.init_slow('top.example.slow', seconds)
        b = e.sdk_bg('build', 'top.example.slow')
        e.wait_state('top.example.slow', 'running')
        e.devd.kill()
        e.devd.wait()
        b.communicate(timeout=30)
        e.start()
        self.assertEqual(e.jobs('top.example.slow')[0][2], 'failed')
        time.sleep(0.5)
        self.assertNotEqual(subprocess.run(['pgrep', '-f', 'sleep ' + seconds], capture_output=True).returncode, 0)
        # and the project builds again
        e.write('top.example.slow', 'meson.build', SLOW_MESON % 1)
        p = e.sdk('build', 'top.example.slow', timeout=120)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertEqual([j[0] for j in e.jobs('top.example.slow')], ['2', '1'])

    def test_a_terminated_daemon_takes_its_jobs_with_it(self):
        e = Env()
        self.addCleanup(e.cleanup)
        e.start()
        seconds = e.slow_seconds(30)
        e.init_slow('top.example.slow', seconds)
        b = e.sdk_bg('build', 'top.example.slow')
        e.wait_state('top.example.slow', 'running')
        e.stop()
        b.communicate(timeout=30)
        e.start()
        self.assertEqual(e.jobs('top.example.slow')[0][2], 'cancelled')
        time.sleep(0.5)
        self.assertNotEqual(subprocess.run(['pgrep', '-f', 'sleep ' + seconds], capture_output=True).returncode, 0)


# ---- the developer sandbox ---------------------------------------------------------------------------------------

HOSTILE_MESON = '''project('hostile', 'c')
sh = find_program('sh')
foreach path : [@SECRETS@]
  r = run_command(sh, '-c', 'cat "$1" 2>&1 || echo "blocked: $1"', 'sh', path, check: false)
  message('read ' + path + ': ' + r.stdout().strip())
endforeach
foreach path : [@WRITES@]
  w = run_command(sh, '-c', '(echo planted > "$1") 2>/dev/null && echo "wrote: $1" || echo "blocked write: $1"', 'sh',
                  path, check: false)
  message(w.stdout().strip())
endforeach
n = run_command('python3', '-c', 'import socket, sys\\ntry:\\n  socket.create_connection(("127.0.0.1", int(sys.argv[1])), 3)\\n  print("network: connected")\\nexcept OSError as e:\\n  print("network: blocked", e)', '@PORT@', check: false)
message(n.stdout().strip())
'''


@unittest.skipUnless(SANDBOX, NO_SANDBOX)
class Sandbox(unittest.TestCase):
    """a project's code sees the project and its build, and nothing else of the user's"""

    def setUp(self):
        self.e = Env(home=True)
        self.addCleanup(self.e.cleanup)
        self.e.start()
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0))
        self.listener.listen(5)
        self.listener.settimeout(0.5)
        self.addCleanup(self.listener.close)

    def secrets(self):
        """files the project's code must not read, each holding a token of its own"""
        e = self.e
        other = e.project('top.example.other')
        files = {
            os.path.join(e.home, '.ssh', 'id_ed25519'): 'SECRET-HOME-KEY',
            os.path.join(e.home, '.config', 'tokens.txt'): 'SECRET-HOME-CONFIG',
            os.path.join(e.base, 'outside.txt'): 'SECRET-OUTSIDE-HOME',
            os.path.join(other, 'secret.txt'): 'SECRET-OTHER-PROJECT',
        }
        for path, token in files.items():
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w') as f:
                f.write(token + '\n')
        return files

    def test_a_hostile_build_reads_nothing_outside_its_project(self):
        e = self.e
        e.sdk('init', 'top.example.other', check=0)
        secrets = self.secrets()
        e.sdk('init', 'top.example.hostile', check=0)
        project = e.project('top.example.hostile')
        writes = [os.path.join(project, 'planted.txt'), os.path.join(e.home, 'planted.txt'),
                  os.path.join(e.project('top.example.other'), 'planted.txt'), os.path.join(e.base, 'planted.txt')]
        quote = lambda paths: ', '.join("'%s'" % p for p in paths)
        e.write('top.example.hostile', 'meson.build',
                HOSTILE_MESON.replace('@SECRETS@', quote(list(secrets) + [os.path.join(e.home, '.local', 'state')]))
                .replace('@WRITES@', quote(writes)).replace('@PORT@', str(self.listener.getsockname()[1])))
        p = e.sdk('build', 'top.example.hostile', timeout=120)
        log = p.stdout
        for path, token in secrets.items():
            self.assertNotIn(token, log, path)
            self.assertIn('blocked: %s' % path, log)
        for path in writes:
            if path.startswith(project + '/'):
                self.assertIn('blocked write: %s' % path, log)
            self.assertFalse(os.path.exists(path), path)
        self.assertIn('network: blocked', log)
        with self.assertRaises(socket.timeout):
            self.listener.accept()
        # the build directory is the one place it writes
        for dirpath, _, files in os.walk(e.build_dir('top.example.hostile')):
            for name in files:
                with open(os.path.join(dirpath, name), 'rb') as f:
                    data = f.read()
                for token in secrets.values():
                    self.assertNotIn(token.encode(), data, os.path.join(dirpath, name))

    def test_a_preview_reads_nothing_outside_its_project(self):
        e = self.e
        secrets = self.secrets()
        tries = ''.join('  try ("%s");\n' % path for path in secrets)
        e.init_plain('top.example.peek',
                     '#include <stdio.h>\n'
                     'static void try (const char *path) {\n'
                     '  char line[200]; FILE *f = fopen (path, "r");\n'
                     '  if (f && fgets (line, sizeof line, f)) printf ("read %s: %s", path, line);\n'
                     '  else printf ("blocked: %s\\n", path);\n'
                     '}\n'
                     'int main (void) {\n' + tries + '  return 0;\n}\n')
        e.sdk('build', 'top.example.peek', check=0, timeout=120)
        p = e.sdk('run', '--follow', 'top.example.peek', check=0)
        for path, token in secrets.items():
            self.assertNotIn(token, p.stdout, path)
            self.assertIn('blocked: %s' % path, p.stdout)


class FailClosed(unittest.TestCase):
    """without the sandbox it was asked for, nothing runs; turned off, it runs and says so"""

    def marker_project(self, e, app_id, marker):
        """a project whose configure leaves `marker` where only code outside the sandbox can"""
        e.init_plain(app_id)
        e.write(app_id, 'meson.build', PLAIN_MESON + "run_command('touch', '%s', check: false)\n" % marker)

    def test_a_missing_sandbox_runs_nothing(self):
        e = Env(VIBEOS_DEVD_SANDBOX='off')
        self.addCleanup(e.cleanup)
        # built and with its program there (by a daemon with the sandbox off)
        e.start()
        ran = os.path.join(e.base, 'ran')
        e.init_plain('top.example.built', '#include <stdio.h>\nint main (void) { fclose (fopen ("%s", "w")); '
                     'return 0; }\n' % ran)
        e.sdk('build', 'top.example.built', check=0, timeout=120)
        e.stop()
        del e.env['VIBEOS_DEVD_SANDBOX']
        e.start(VIBEOS_SANDBOX=os.path.join(e.base, 'no-such-sandbox'))
        marker = os.path.join(e.base, 'configured')
        self.marker_project(e, 'top.example.markers', marker)
        p = e.sdk('build', 'top.example.markers')
        self.assertEqual(p.returncode, 1)
        self.assertIn('the developer sandbox is not installed', p.stderr)
        p = e.sdk('run', 'top.example.built')
        self.assertEqual(p.returncode, 1)
        self.assertIn('the developer sandbox is not installed', p.stderr)
        time.sleep(1)
        self.assertFalse(os.path.exists(marker))
        self.assertFalse(os.path.exists(ran))
        self.assertEqual(e.jobs('top.example.markers'), [])
        self.assertEqual([j[1] for j in e.jobs('top.example.built')], ['build'])
        info = e.call('vibeos.Devd1.Projects', 'GetProject', 's', 'top.example.markers').stdout
        self.assertIn('"sandbox" s "missing"', info)

    def test_a_sandbox_turned_off_is_audited_and_in_the_log(self):
        e = Env(VIBEOS_DEVD_SANDBOX='off')
        self.addCleanup(e.cleanup)
        e.start()
        marker = os.path.join(e.base, 'configured')
        self.marker_project(e, 'top.example.mine', marker)
        p = e.sdk('build', 'top.example.mine', check=0, timeout=120)
        self.assertTrue(p.stdout.startswith('[the developer sandbox is off: this runs with your own rights]\n'),
                        p.stdout[:200])
        self.assertTrue(os.path.exists(marker), 'it ran with the user\'s own rights')
        p = e.sdk('run', '--follow', 'top.example.mine', check=0)
        self.assertIn('[the developer sandbox is off', p.stdout)
        audit = e.audit()
        self.assertIn(('sandbox-off', 'top.example.mine', 'build'), audit)
        self.assertIn(('sandbox-off', 'top.example.mine', 'run'), audit)
        self.assertIn('"sandbox" s "off"',
                      e.call('vibeos.Devd1.Projects', 'GetProject', 's', 'top.example.mine').stdout)


# ---- Meson wraps -------------------------------------------------------------------------------------------------

GREET_MESON = "project('greet', 'c', version: '1.0')\ngreet_dep = declare_dependency(sources: files('greet.c'), " \
              "include_directories: include_directories('.'))\n"
GREET_C = '#include <stdio.h>\n#include "greet.h"\nvoid greet (void) { puts ("hello from the wrap"); }\n'
GREET_H = 'void greet (void);\n'
WRAP_MESON = "project('withwrap', 'c', version: '0.1.0')\ngreet = subproject('greet')\nsubdir('src')\n"
WRAP_SRC_MESON = "executable('%s', 'main.c', dependencies: greet.get_variable('greet_dep'))\n"
WRAP_MAIN = '#include "greet.h"\nint main (void) { greet (); return 0; }\n'
WRAP_FILE = '[wrap-file]\ndirectory = greet-1.0\nsource_url = http://127.0.0.1:%d/greet-1.0.tar.gz\n' \
            'source_filename = greet-1.0.tar.gz\nsource_hash = %s\n'


def tarball(files):
    out = io.BytesIO()
    with tarfile.open(fileobj=out, mode='w:gz') as tf:
        for name, text in files.items():
            data = text.encode()
            info = tarfile.TarInfo(name)
            info.size, info.mtime = len(data), 0
            tf.addfile(info, io.BytesIO(data))
    return out.getvalue()


class Served(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        self.server.requests.append(self.path)
        super().do_GET()


def tree(root, skip):
    """every file under `root` but `skip`, with its hash"""
    out = {}
    for dirpath, dirs, files in os.walk(root):
        dirs[:] = [d for d in dirs if os.path.join(dirpath, d) != skip]
        for name in files:
            with open(os.path.join(dirpath, name), 'rb') as f:
                out[os.path.relpath(os.path.join(dirpath, name), root)] = hashlib.sha256(f.read()).hexdigest()
    return out


class Wraps(unittest.TestCase):
    """a project with a Meson wrap is fetched in a step of its own, with the network; the build stays offline; a project
    without wraps builds as before"""

    def setUp(self):
        self.e = Env()
        self.addCleanup(self.e.cleanup)
        self.e.start()
        served = os.path.join(self.e.base, 'served')
        os.mkdir(served)
        self.archive = tarball({'greet-1.0/meson.build': GREET_MESON, 'greet-1.0/greet.c': GREET_C,
                                'greet-1.0/greet.h': GREET_H})
        with open(os.path.join(served, 'greet-1.0.tar.gz'), 'wb') as f:
            f.write(self.archive)
        self.server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Served, directory=served))
        self.server.requests = []
        threading.Thread(target=self.server.serve_forever, daemon=True).start()
        self.addCleanup(self.server.server_close)
        self.addCleanup(self.server.shutdown)

    def wrap_project(self, app_id, sha256=None):
        e = self.e
        e.init_plain(app_id)
        e.write(app_id, 'meson.build', WRAP_MESON)
        e.write(app_id, 'src/meson.build', WRAP_SRC_MESON % app_id.split('.')[-1])
        e.write(app_id, 'src/main.c', WRAP_MAIN)
        e.write(app_id, 'subprojects/greet.wrap',
                WRAP_FILE % (self.server.server_address[1], sha256 or hashlib.sha256(self.archive).hexdigest()))

    def test_a_project_with_a_wrap_is_fetched_then_built_offline(self):
        e = self.e
        self.wrap_project('top.example.wrap')
        src, build = e.project('top.example.wrap'), e.build_dir('top.example.wrap')
        before = tree(src, os.path.join(src, 'subprojects'))
        p = e.sdk('build', 'top.example.wrap', timeout=180)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(commands(p.stdout), ['meson subprojects download --sourcedir %s' % src,
                                              'meson setup --wrap-mode=nodownload %s %s' % (build, src),
                                              compile_command(build)])
        fetch = [line for line in p.stdout.splitlines() if line.startswith('$ ')][0]
        if SANDBOX:
            self.assertIn(' --ro-bind %s --bind %s --network ' % (src, os.path.join(src, 'subprojects')), fetch)
            compile_ = [line for line in p.stdout.splitlines() if line.startswith('$ ')][2]
            self.assertNotIn('--network', compile_)
        self.assertEqual(self.server.requests, ['/greet-1.0.tar.gz'])
        self.assertTrue(os.path.isfile(os.path.join(src, 'subprojects', 'packagecache', 'greet-1.0.tar.gz')))
        self.assertTrue(os.path.isfile(os.path.join(src, 'subprojects', 'greet-1.0', 'greet.c')))
        self.assertEqual(tree(src, os.path.join(src, 'subprojects')), before, 'it wrote outside subprojects/')
        p = e.sdk('run', '--follow', 'top.example.wrap', check=0)
        self.assertIn('hello from the wrap', p.stdout)
        # the next build fetches nothing new
        p = e.sdk('build', 'top.example.wrap', timeout=180)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertEqual(commands(p.stdout), ['meson subprojects download --sourcedir %s' % src,
                                              compile_command(build)])
        self.assertEqual(self.server.requests, ['/greet-1.0.tar.gz'])

    def test_a_fetch_that_fails_stops_the_build(self):
        e = self.e
        self.wrap_project('top.example.badwrap', sha256='0' * 64)
        p = e.sdk('build', 'top.example.badwrap', timeout=180)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertEqual(len(commands(p.stdout)), 1, p.stdout)
        self.assertFalse(os.path.exists(os.path.join(e.build_dir('top.example.badwrap'), 'build.ninja')))
        self.assertEqual(e.jobs('top.example.badwrap')[0][2], 'failed')

    def test_a_project_without_wraps_builds_as_before(self):
        e = self.e
        e.init_plain('top.example.plain')
        os.mkdir(os.path.join(e.project('top.example.plain'), 'subprojects'))   # a subprojects with no wrap in it
        src, build = e.project('top.example.plain'), e.build_dir('top.example.plain')
        p = e.sdk('build', 'top.example.plain', timeout=120)
        self.assertEqual(p.returncode, 0, p.stdout)
        self.assertEqual(commands(p.stdout), ['meson setup %s %s' % (build, src), compile_command(build)])
        self.assertNotIn('--network', p.stdout)
        self.assertEqual(os.listdir(os.path.join(src, 'subprojects')), [])
        self.assertEqual(self.server.requests, [])

    def test_subprojects_that_is_a_link_is_refused(self):
        e = self.e
        self.wrap_project('top.example.linked')
        src = e.project('top.example.linked')
        elsewhere = os.path.join(e.base, 'elsewhere')
        os.rename(os.path.join(src, 'subprojects'), elsewhere)
        os.symlink(elsewhere, os.path.join(src, 'subprojects'))
        p = e.sdk('build', 'top.example.linked')
        self.assertEqual(p.returncode, 1)
        self.assertIn('not a directory of the project\'s own', p.stderr)
        self.assertEqual(os.listdir(elsewhere), ['greet.wrap'])
        self.assertEqual(self.server.requests, [])

    @unittest.skipUnless(SANDBOX, NO_SANDBOX)
    def test_subprojects_swapped_for_a_link_after_the_check_is_not_bound(self):
        """the race between devd's check of subprojects/ and the fetch step's bind, made certain: vibeos-sandbox is
        started through a wrapper that puts a link to a directory with the same wrap in it in place of subprojects/,
        after devd has checked it and before the sandbox binds it. vibeos-sandbox opens what it binds without
        following a link, so the step is refused and nothing is written outside the project."""
        e = self.e
        self.wrap_project('top.example.swapped')
        src = e.project('top.example.swapped')
        sub = os.path.join(src, 'subprojects')
        elsewhere = os.path.join(e.base, 'elsewhere')
        os.mkdir(elsewhere)
        shutil.copy(os.path.join(sub, 'greet.wrap'), elsewhere)
        wrapper = os.path.join(e.base, 'swapping-sandbox')
        with open(wrapper, 'w') as f:
            f.write('#!/bin/sh\n'
                    'case " $* " in *" --network "*)\n'
                    '  if [ ! -L "$SWAP_SUB" ]; then mv "$SWAP_SUB" "$SWAP_SUB.moved" && '
                    'ln -s "$SWAP_TO" "$SWAP_SUB"; fi ;;\n'
                    'esac\n'
                    'exec "$SWAP_REAL" "$@"\n')
        os.chmod(wrapper, 0o755)
        e.stop()
        e.start(VIBEOS_SANDBOX=wrapper, SWAP_SUB=sub, SWAP_TO=elsewhere, SWAP_REAL=SANDBOX)
        p = e.sdk('build', 'top.example.swapped', timeout=180)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertTrue(os.path.islink(sub), 'the wrapper did not swap')
        self.assertEqual(sorted(os.listdir(elsewhere)), ['greet.wrap'], 'the fetch wrote outside the project')
        self.assertEqual(self.server.requests, [])
        self.assertIn('is a link, not a directory', p.stdout + p.stderr, p.stdout[-2000:])


# ---- resource caps -----------------------------------------------------------------------------------------------

def cgroup_of(pid):
    with open('/proc/%d/cgroup' % pid) as f:
        return '/sys/fs/cgroup' + f.read().strip().split('::', 1)[1]


def read(path):
    with open(path) as f:
        return f.read().strip()


def kernel_keeps_cpu_weight():
    """whether this kernel's scheduler keeps a cgroup's cpu.weight (one that is not CFS/EEVDF, as liquorix's, takes
    the value and reads back 100)"""
    p = subprocess.run(['systemd-run', '--user', '--scope', '--quiet', '--collect', '--property=CPUWeight=15', '--',
                        'sh', '-c', 'cat /sys/fs/cgroup$(cut -d: -f3 /proc/self/cgroup)/cpu.weight'],
                       capture_output=True, text=True)
    return p.stdout.strip() == '15'


KERNEL_KEEPS_CPU_WEIGHT = CAPS and kernel_keeps_cpu_weight()


@unittest.skipUnless(CAPS, NO_CAPS)
class Caps(unittest.TestCase):
    """each step runs in a scope of the user's systemd, with its limits"""

    def test_a_build_runs_in_a_scope_with_the_caps(self):
        e = Env(VIBEOS_DEVD_MEMORY_MAX='900M', VIBEOS_DEVD_SWAP_MAX='100M', VIBEOS_DEVD_TASKS_MAX='77',
                VIBEOS_DEVD_CPU_WEIGHT='15')
        self.addCleanup(e.cleanup)
        e.start()
        e.init_slow('top.example.slow', 30)
        b = e.sdk_bg('build', 'top.example.slow')
        e.wait_state('top.example.slow', 'running')
        with e.db() as db:
            pid = db.execute('SELECT pid FROM jobs WHERE id = 1').fetchone()[0]
        # (systemd-run moves itself into the scope a moment after it starts, in the daemon's cgroup)
        for _ in range(100):
            cgroup = cgroup_of(pid)
            if cgroup != cgroup_of(e.devd.pid):
                break
            time.sleep(0.1)
        self.assertTrue(cgroup.endswith('.scope'), cgroup)
        self.assertEqual(read(cgroup + '/memory.max'), str(900 << 20))
        self.assertEqual(read(cgroup + '/memory.swap.max'), str(100 << 20))
        self.assertEqual(read(cgroup + '/pids.max'), '77')
        # over its memory, all of it is killed at once
        self.assertEqual(read(cgroup + '/memory.oom.group'), '1')
        # and when the whole machine runs out of memory, what is in it goes first (raised to 500, never lowered)
        score = str(max(500, int(read('/proc/self/oom_score_adj'))))
        self.assertEqual(read('/proc/%d/oom_score_adj' % pid), score)
        for proc in read(cgroup + '/cgroup.procs').split():
            try:
                self.assertEqual(read('/proc/%s/oom_score_adj' % proc), score)
            except (FileNotFoundError, ProcessLookupError):
                pass        # gone since the list was read
        unit = os.path.basename(cgroup)
        self.assertEqual(subprocess.run(['systemctl', '--user', 'show', '--property=CPUWeight', '--value', unit],
                                        capture_output=True, text=True).stdout.strip(), '15')
        if KERNEL_KEEPS_CPU_WEIGHT:
            self.assertEqual(read(cgroup + '/cpu.weight'), '15')
        # the sandbox's processes are in it too (once bubblewrap has started the sandbox's own)
        for _ in range(100):
            if len(read(cgroup + '/cgroup.procs').split()) > (1 if SANDBOX else 0):
                break
            time.sleep(0.1)
        self.assertGreater(len(read(cgroup + '/cgroup.procs').split()), 1 if SANDBOX else 0)
        e.sdk('cancel', '1', check=0)
        b.communicate(timeout=20)

    def test_a_build_over_its_memory_is_stopped(self):
        e = Env(VIBEOS_DEVD_MEMORY_MAX='64M', VIBEOS_DEVD_SWAP_MAX='0')
        self.addCleanup(e.cleanup)
        e.start()
        e.sdk('init', 'top.example.hog', check=0)
        e.write('top.example.hog', 'meson.build', "project('hog', 'c')\n"
                "custom_target('hog', output: 'hog.txt', build_by_default: true,\n"
                "  command: ['python3', '-c', 'b = b\"x\" * (512 << 20); open(\"@OUTPUT@\", \"w\").write(\"done\")'])\n")
        p = e.sdk('build', 'top.example.hog', timeout=120)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertEqual(e.jobs('top.example.hog')[0][2], 'failed')
        self.assertIn('the job was stopped by signal', p.stdout)
        self.assertFalse(os.path.exists(os.path.join(e.build_dir('top.example.hog'), 'hog.txt')))

    def compile_line(self, **caps):
        e = Env(**caps)
        try:
            e.start()
            e.init_plain('top.example.jobs')
            p = e.sdk('build', 'top.example.jobs')
        finally:
            e.cleanup()
        lines = [line for line in p.stdout.splitlines() if line.startswith('$ ') and '(compile)' in line]
        self.assertEqual(len(lines), 1, p.stdout)
        return lines[0]

    def test_the_compile_runs_as_many_jobs_as_the_memory_holds(self):
        # one per 160 MiB of the cap (and never more than ninja's own number, the processors and two): 480M is three
        self.assertTrue(self.compile_line(VIBEOS_DEVD_MEMORY_MAX='480M').endswith(' -j 3'))
        jobs = min((4 << 10) // 160, len(os.sched_getaffinity(0)) + 2)
        self.assertTrue(self.compile_line(VIBEOS_DEVD_MEMORY_MAX='4G').endswith(' -j %d' % jobs))
        # no memory cap: ninja decides
        self.assertNotIn(' -j ', self.compile_line(VIBEOS_DEVD_MEMORY_MAX='infinity'))

    def test_a_build_over_its_tasks_cannot_start_more(self):
        e = Env(VIBEOS_DEVD_TASKS_MAX='24')
        self.addCleanup(e.cleanup)
        e.start()
        e.sdk('init', 'top.example.forks', check=0)
        e.write('top.example.forks', 'meson.build', "project('forks', 'c')\n"
                "custom_target('forks', output: 'forks.txt', build_by_default: true,\n"
                "  command: ['sh', '-c', 'n=0; while [ $n -lt 60 ]; do sleep 5 & n=$((n+1)); done; wait; "
                "echo $n > @OUTPUT@'])\n")
        p = e.sdk('build', 'top.example.forks', timeout=120)
        self.assertRegex(p.stdout, r'(?i)resource temporarily unavailable|cannot fork|fork:')
        self.assertFalse(os.path.exists(os.path.join(e.build_dir('top.example.forks'), 'forks.txt')))


class CapsFailClosed(unittest.TestCase):
    """without a user manager that can apply the caps, nothing runs; turned off, it runs and says so"""

    def test_no_user_manager_runs_nothing(self):
        runtime = tempfile.mkdtemp(prefix='devd-test-runtime-')
        self.addCleanup(lambda: KEEP or shutil.rmtree(runtime, ignore_errors=True))
        e = Env(XDG_RUNTIME_DIR=runtime)
        e.env.pop('VIBEOS_DEVD_CAPS', None)     # asked for, wherever this runs
        self.addCleanup(e.cleanup)
        e.start()
        marker = os.path.join(e.base, 'configured')
        e.init_plain('top.example.capped')
        e.write('top.example.capped', 'meson.build', PLAIN_MESON + "run_command('touch', '%s', check: false)\n" % marker)
        p = e.sdk('build', 'top.example.capped')
        self.assertEqual(p.returncode, 1)
        self.assertIn('resource limits for builds cannot be applied (there is no systemd user manager)', p.stderr)
        time.sleep(1)
        self.assertFalse(os.path.exists(marker))
        self.assertEqual(e.jobs('top.example.capped'), [])
        self.assertIn('"caps" s "missing"',
                      e.call('vibeos.Devd1.Projects', 'GetProject', 's', 'top.example.capped').stdout)

    def test_a_bad_limit_runs_nothing(self):
        e = Env(VIBEOS_DEVD_MEMORY_MAX='1G -p Delegate=yes')
        self.addCleanup(e.cleanup)
        if e.env.get('VIBEOS_DEVD_CAPS') == 'off':
            self.skipTest(NO_CAPS)
        e.start()
        e.init_plain('top.example.capped')
        p = e.sdk('build', 'top.example.capped')
        self.assertEqual(p.returncode, 1)
        self.assertIn('is not a limit', p.stdout)

    def test_caps_turned_off_are_audited_and_in_the_log(self):
        e = Env(VIBEOS_DEVD_CAPS='off')
        self.addCleanup(e.cleanup)
        e.start()
        e.init_plain('top.example.uncapped')
        p = e.sdk('build', 'top.example.uncapped', check=0, timeout=120)
        self.assertIn('[the resource limits are off: this may use all of the memory and the processor]\n', p.stdout)
        self.assertNotIn('systemd-run', p.stdout)
        e.sdk('run', '--follow', 'top.example.uncapped', check=0)
        audit = e.audit()
        self.assertIn(('caps-off', 'top.example.uncapped', 'build'), audit)
        self.assertIn(('caps-off', 'top.example.uncapped', 'run'), audit)
        self.assertIn('"caps" s "off"',
                      e.call('vibeos.Devd1.Projects', 'GetProject', 's', 'top.example.uncapped').stdout)


# ---- packages and installs (A10) -----------------------------------------------------------------------------------

FAKE_INSTALLER = os.environ.get('VIBEOS_TEST_FAKE_INSTALLER', '')
APP_MESON = """project('%(id)s', 'c', version: '%(version)s')
datadir = get_option('prefix') / get_option('datadir')
executable('%(exe)s', 'src/main.c', install: true)
install_data('data/%(id)s.desktop', install_dir: datadir / 'applications')
install_data('data/%(id)s.metainfo.xml', install_dir: datadir / 'metainfo')
install_data('data/%(id)s.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
%(extra)s"""


def dpkg_arch():
    return subprocess.run(['dpkg', '--print-architecture'], capture_output=True, text=True).stdout.strip()


def manifest_with(text, permissions=None, version=None):
    """the template's manifest with these permissions (a list, [] for none) and version"""
    if permissions is not None:
        text = text.replace('# permissions:\n#   - files\n', 'permissions:\n' + ''.join('  - %s\n' % p for p in permissions)
                            if permissions else 'permissions: []\n')
    if version:
        text = re.sub(r'(?m)^  version: .*$', '  version: %s' % version, text)
    return text


class PackageEnv(Env):
    def out_dir(self, app_id):
        return os.path.join(self.base, 'state', 'packages', app_id)

    def package_dir(self, app_id):
        return os.path.join(self.base, 'cache', 'package', app_id)

    def init_app(self, app_id, permissions=None, version='0.1.0', extra='', files=None, source=HELLO % 0):
        """a project with no dependencies that installs a program, its desktop file, metainfo and icon (the
        template's)"""
        self.sdk('init', app_id, check=0)
        exe = app_id.split('.')[-1].lower()
        self.write(app_id, 'meson.build', APP_MESON % dict(id=app_id, exe=exe, version=version, extra=extra))
        self.write(app_id, 'src/main.c', source)
        path = os.path.join(self.project(app_id), 'vibeos-app.yaml')
        with open(path) as f:
            text = f.read()
        with open(path, 'w') as f:
            f.write(manifest_with(text, permissions, version))
        for relative, text in (files or {}).items():
            self.write(app_id, relative, text)

    def package_info(self, app_id):
        out = self.call('vibeos.Devd1.Packages', 'GetPackage', 's', app_id)
        assert out.returncode == 0, out.stderr
        return out.stdout

    def deb(self, app_id):
        debs = [n for n in os.listdir(self.out_dir(app_id)) if n.endswith('.deb')] \
            if os.path.isdir(self.out_dir(app_id)) else []
        return os.path.join(self.out_dir(app_id), debs[0]) if len(debs) == 1 else None

    def extract(self, deb):
        where = tempfile.mkdtemp(prefix='x-', dir=self.base)
        subprocess.run(['dpkg-deb', '-x', deb, where], check=True)
        return where


def desktop_lines(root, app_id):
    with open(os.path.join(root, 'usr', 'share', 'applications', app_id + '.desktop')) as f:
        return f.read().splitlines()


@unittest.skipUnless(shutil.which('dpkg-deb'), 'no dpkg-deb')
class Package(unittest.TestCase):
    def setUp(self):
        self.e = PackageEnv()
        self.addCleanup(self.e.cleanup)
        self.e.start()

    def test_a_package_has_the_apps_files_and_exactly_its_permissions(self):
        e = self.e
        e.init_app('top.example.pkg', permissions=['files', 'camera'])
        p = e.sdk('package', 'top.example.pkg', timeout=300)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('[the desktop file declares the permissions: files camera]', p.stdout)
        build, root = os.path.join(e.package_dir('top.example.pkg'), 'build'), \
            os.path.join(e.package_dir('top.example.pkg'), 'root')
        cmds = commands(p.stdout)
        self.assertEqual(cmds[0], 'meson setup --prefix=/usr %s %s' % (build, e.project('top.example.pkg')))
        self.assertIn('meson install -C %s --no-rebuild --destdir %s' % (build, root), cmds)
        self.assertTrue(any(c.startswith('/usr/bin/dpkg-deb --root-owner-group --build %s ' % root) for c in cmds), cmds)
        # every step through the sandbox and the scope, as a build's
        for line in [l for l in p.stdout.splitlines() if l.startswith('$ ')]:
            if SANDBOX:
                self.assertIn(' %s dev ' % SANDBOX, line)
            if CAPS:
                self.assertRegex(line, r'^\$ \S*systemd-run --user --scope ')
        deb = e.deb('top.example.pkg')
        self.assertEqual(os.path.basename(deb), 'localapp-top.example.pkg_0.1.0_%s.deb' % dpkg_arch())
        fields = subprocess.run(['dpkg-deb', '-f', deb], capture_output=True, text=True, check=True).stdout
        self.assertIn('Package: localapp-top.example.pkg\n', fields)
        self.assertIn('Version: 0.1.0\n', fields)
        self.assertIn('Architecture: %s\n' % dpkg_arch(), fields)
        self.assertIn('X-VibeOS-App-Id: top.example.pkg\n', fields)
        self.assertIn('Maintainer: ', fields)
        if shutil.which('dpkg-shlibdeps'):
            self.assertRegex(fields, r'Depends: .*libc6')
        # devd's control file and nothing else: no maintainer scripts
        info = subprocess.run(['dpkg-deb', '-I', deb], capture_output=True, text=True, check=True).stdout
        self.assertNotRegex(info, r'(?m)^ +\d+ bytes, +\d+ lines +\*? *(postinst|preinst|prerm|postrm|config)')
        listing = subprocess.run(['dpkg-deb', '-c', deb], capture_output=True, text=True, check=True).stdout
        names = [line.split()[-1] for line in listing.splitlines()]
        self.assertTrue(all(n == './' or n.startswith('./usr/') for n in names), names)
        self.assertIn('./usr/bin/pkg', names)
        x = e.extract(deb)
        lines = desktop_lines(x, 'top.example.pkg')
        self.assertIn('X-VibeOS-Permissions=files;camera;', lines)
        self.assertEqual(len([l for l in lines if l.startswith('X-VibeOS-Permissions')]), 1)
        # devd's record of it
        out = e.package_info('top.example.pkg')
        self.assertIn('"valid" b true', out)
        with open(deb, 'rb') as f:
            self.assertIn('"sha256" s "%s"' % hashlib.sha256(f.read()).hexdigest(), out)
        self.assertIn('"permissions" as 2 "files" "camera"', out)
        self.assertEqual(e.jobs('top.example.pkg')[0][1:], ['package', 'succeeded', '0'])

    def test_no_permissions_is_an_empty_key_not_a_missing_one(self):
        # a desktop file without the key gets every permission from vibeos-sandbox: no permission is an empty value
        e = self.e
        e.init_app('top.example.none', permissions=[])
        e.write('top.example.none', 'data/top.example.none.desktop',
                '[Desktop Entry]\nType=Application\nName=None\nExec=none\nIcon=top.example.none\n'
                'X-VibeOS-Permissions=network;camera;\n')
        p = e.sdk('package', 'top.example.none', timeout=300)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('[the desktop file declares the permissions: none]', p.stdout)
        lines = desktop_lines(e.extract(e.deb('top.example.none')), 'top.example.none')
        self.assertIn('X-VibeOS-Permissions=', lines)
        self.assertNotIn('X-VibeOS-Permissions=network;camera;', lines)

    def test_the_usb_devices_go_into_the_desktop_file(self):
        e = self.e
        e.init_app('top.example.usbpkg', permissions=['usb'])
        path = os.path.join(e.project('top.example.usbpkg'), 'vibeos-app.yaml')
        with open(path, 'a') as f:
            f.write("usb:\n  - '1D50:6089'\n  - '0483:*'\n")
        p = e.sdk('package', 'top.example.usbpkg', timeout=300)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('[and the USB devices: 1d50:6089 0483:*]', p.stdout)
        lines = desktop_lines(e.extract(e.deb('top.example.usbpkg')), 'top.example.usbpkg')
        self.assertIn('X-VibeOS-Permissions=usb;', lines)
        self.assertIn('X-VibeOS-USB-Devices=1d50:6089;0483:*;', lines)
        # the manifest lists another device than the package has
        self.assertIn('"valid" b true', e.package_info('top.example.usbpkg'))
        with open(path) as f:
            text = f.read()
        with open(path, 'w') as f:
            f.write(text.replace("'0483:*'", "'0483:5740'"))
        self.assertIn('USB devices', e.package_info('top.example.usbpkg').split('"problems"')[1])
        with open(path, 'w') as f:
            f.write(text)
        self.assertIn('"valid" b true', e.package_info('top.example.usbpkg'))

    def test_no_usb_devices_takes_the_key_out(self):
        e = self.e
        e.init_app('top.example.nousb', permissions=[])
        e.write('top.example.nousb', 'data/top.example.nousb.desktop',
                '[Desktop Entry]\nType=Application\nName=None\nExec=nousb\nIcon=top.example.nousb\n'
                'X-VibeOS-USB-Devices=1d50:6089;\n')
        p = e.sdk('package', 'top.example.nousb', timeout=300)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('[the desktop file said X-VibeOS-USB-Devices=1d50:6089;; the manifest\'s are none]', p.stdout)
        lines = desktop_lines(e.extract(e.deb('top.example.nousb')), 'top.example.nousb')
        self.assertFalse([l for l in lines if l.startswith('X-VibeOS-USB-Devices')], lines)

    def test_what_an_app_may_not_install_is_refused(self):
        e = self.e
        hostile = """install_data('evil', install_dir: '/DEBIAN', rename: 'postinst', install_mode: 'rwxr-xr-x')
install_data('evil', install_dir: get_option('prefix') / 'lib/systemd/user', rename: 'evil.service')
install_data('evil', install_dir: '/etc/xdg/autostart', rename: 'evil.desktop')
install_data('evil', install_dir: datadir / 'dbus-1/services', rename: 'org.example.Evil.service')
install_data('evil', install_dir: get_option('prefix') / 'bin', rename: 'su-evil', install_mode: 'rwsr-xr-x')
install_symlink('passwd', pointing_to: '/etc/passwd', install_dir: datadir / 'top.example.bad')
install_data('evil', install_dir: get_option('prefix') / 'bin', rename: 'sh')
"""
        e.init_app('top.example.bad', extra=hostile, files={'evil': '#!/bin/sh\necho evil\n'})
        p = e.sdk('package', 'top.example.bad', timeout=300)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        for where in ('problem: DEBIAN: ', 'problem: usr/lib/systemd/user/evil.service: ', 'problem: etc: ',
                      'problem: usr/share/dbus-1/services/org.example.Evil.service: ',
                      'problem: usr/bin/su-evil: a set-user-id',
                      'problem: usr/share/top.example.bad/passwd: a link that points outside',
                      'problem: usr/bin/sh: the system has a program of that name already'):
            self.assertIn(where, p.stdout)
        self.assertIsNone(e.deb('top.example.bad'))
        out = e.package_info('top.example.bad')
        self.assertIn('"valid" b false', out)
        self.assertIn('"file" s ""', out)
        self.assertEqual(e.jobs('top.example.bad')[0][1:3], ['package', 'failed'])

    def test_an_app_needs_its_desktop_file_icon_and_metainfo(self):
        e = self.e
        e.sdk('init', 'top.example.bare', check=0)
        e.write('top.example.bare', 'meson.build', "project('bare', 'c')\nexecutable('bare', 'main.c', install: true)\n")
        e.write('top.example.bare', 'main.c', HELLO % 0)
        p = e.sdk('package', 'top.example.bare', timeout=300)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn('usr/share/applications', p.stdout)
        self.assertIn('no icon named after the app id', p.stdout)
        self.assertIn('metainfo', p.stdout)
        self.assertIsNone(e.deb('top.example.bare'))

    @unittest.skipUnless(SANDBOX, NO_SANDBOX or 'no sandbox')
    def test_the_projects_code_cannot_reach_the_package(self):
        # an install script of the project's runs in the sandbox: the out directory, where the .deb and its record
        # are, is not there for it
        e = self.e
        e.init_app('top.example.plant')
        e.sdk('package', 'top.example.plant', check=0, timeout=300)
        out = e.out_dir('top.example.plant')
        planted = os.path.join(out, 'planted')
        e.write('top.example.plant', 'meson.build', APP_MESON % dict(
            id='top.example.plant', exe='plant', version='0.1.0',
            extra="meson.add_install_script('sh', '-c', 'echo x > %s; cp /dev/null %s/*.deb')\n" % (planted, out)))
        p = e.sdk('package', 'top.example.plant', timeout=300)
        self.assertEqual(p.returncode, 1, p.stdout)
        self.assertFalse(os.path.exists(planted))
        self.assertIsNone(e.deb('top.example.plant'))   # the one before went when this one started

    def test_vibeos_ids_and_bad_projects_are_not_packaged(self):
        e = self.e
        e.init_app('vibeos.example.mine')
        r = e.call('vibeos.Devd1.Packages', 'CreatePackage', 's', 'vibeos.example.mine')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("VibeOS's own namespace", r.stderr)
        e.init_app('top.example.broken')
        e.write('top.example.broken', 'vibeos-app.yaml', 'schema: 1\napp:\n  id: top.example.other\n')
        r = e.call('vibeos.Devd1.Packages', 'CreatePackage', 's', 'top.example.broken')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('problem', r.stderr)
        r = e.call('vibeos.Devd1.Packages', 'CreatePackage', 's', '../../etc')
        self.assertNotEqual(r.returncode, 0)
        self.assertEqual(e.jobs('top.example.broken'), [])

    def test_validate_finds_a_changed_package_and_a_changed_manifest(self):
        e = self.e
        e.init_app('top.example.val', permissions=['network'])
        e.sdk('package', 'top.example.val', check=0, timeout=300)
        p = e.sdk('package', '--check', 'top.example.val', timeout=120)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("devd's checks found no problem", p.stdout)
        # the manifest asks for more than the package declares
        path = os.path.join(e.project('top.example.val'), 'vibeos-app.yaml')
        with open(path) as f:
            text = f.read()
        with open(path, 'w') as f:
            f.write(text.replace('  - network\n', '  - network\n  - camera\n'))
        self.assertIn('permissions', e.package_info('top.example.val').split('"problems"')[1])
        with open(path, 'w') as f:
            f.write(text)
        self.assertIn('"valid" b true', e.package_info('top.example.val'))
        # the .deb is not the one devd made
        with open(e.deb('top.example.val'), 'ab') as f:
            f.write(b'x')
        p = e.sdk('package', '--check', 'top.example.val', timeout=120)
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        self.assertIn('changed', p.stdout)
        self.assertIn('"valid" b false', e.package_info('top.example.val'))
        r = e.call('vibeos.Devd1.Packages', 'InstallPackage', 's', 'top.example.val')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('cannot be installed', r.stderr)

    def test_lintian_is_advice(self):
        e = self.e
        e.init_app('top.example.lint')
        p = e.sdk('package', 'top.example.lint', timeout=600)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        if shutil.which('lintian'):
            self.assertIn('[lintian: ', p.stdout)
            self.assertIn('"lintian" s "ran"', e.package_info('top.example.lint'))
        else:
            self.assertIn('[lintian is not installed', p.stdout)
            self.assertIn('"lintian" s "not-run"', e.package_info('top.example.lint'))


def wait_for_name(name, timeout=10):
    end = time.time() + timeout
    while time.time() < end:
        if subprocess.run(['busctl', '--user', 'status', name], capture_output=True).returncode == 0:
            return
        time.sleep(0.05)
    raise AssertionError('%s never took its name' % name)


@unittest.skipUnless(shutil.which('dpkg-deb') and FAKE_INSTALLER, 'no dpkg-deb, or no fake installer '
                     '(VIBEOS_TEST_FAKE_INSTALLER)')
class Install(unittest.TestCase):
    """InstallPackage against a stand-in for App Installer: it never asks the real one"""

    @classmethod
    def setUpClass(cls):
        cls.e = PackageEnv()
        cls.e.start()
        cls.e.init_app('top.example.inst')
        p = cls.e.sdk('package', 'top.example.inst', timeout=300)
        assert p.returncode == 0, p.stdout + p.stderr

    @classmethod
    def tearDownClass(cls):
        cls.e.cleanup()

    def installer(self, result, **extra):
        log = os.path.join(self.e.base, 'installer-%d.log' % time.monotonic_ns())
        env = dict(os.environ, FAKE_INSTALLER_RESULT=result, FAKE_INSTALLER_LOG=log, **extra)
        proc = subprocess.Popen([FAKE_INSTALLER], env=env)
        self.addCleanup(lambda: (proc.poll() is None and proc.kill(), proc.wait()))
        wait_for_name('vibeos.Installer')
        return log

    def calls(self, log):
        try:
            with open(log) as f:
                return f.read().splitlines()
        except FileNotFoundError:
            return []

    def install(self):
        r = self.e.call('vibeos.Devd1.Packages', 'InstallPackage', 's', 'top.example.inst')
        self.assertEqual(r.returncode, 0, r.stderr)
        return int(r.stdout.split()[1])

    def wait_done(self, job, timeout=20):
        end = time.time() + timeout
        while time.time() < end:
            out = self.e.call('vibeos.Devd1.Builds', 'GetJob', 'u', str(job)).stdout
            state = re.search(r'"state" s "(\w+)"', out).group(1)
            if state in ('succeeded', 'failed', 'cancelled'):
                return state
            time.sleep(0.1)
        raise AssertionError('job %d never finished' % job)

    def log(self, job):
        return self.e.sdk('log', str(job), check=0).stdout

    def test_installed(self):
        log = self.installer('done')
        job = self.install()
        self.assertEqual(self.wait_done(job), 'succeeded')
        deb = self.e.deb('top.example.inst')
        self.assertEqual(self.calls(log), ['InstallFile %s %d' % (deb, os.path.getsize(deb))])
        text = self.log(job)
        self.assertIn('it asks you to confirm', text)
        self.assertIn('[App Installer: asking]', text)
        self.assertIn('[App Installer: done]', text)

    def test_cancelled_while_it_asks(self):
        log = self.installer('hold')
        job = self.install()
        end = time.time() + 10
        while '[App Installer: asking]' not in self.log(job) and time.time() < end:
            time.sleep(0.1)
        self.assertEqual(self.install(), job)        # asking again is the same job
        self.e.sdk('cancel', str(job), check=0)
        self.assertEqual(self.wait_done(job), 'cancelled')
        self.assertEqual(self.calls(log)[1:], ['Cancel 41'])

    def test_refused_and_a_spoofed_answer_is_not_believed(self):
        self.installer('refused', FAKE_INSTALLER_SPOOF='1')
        job = self.install()
        self.assertEqual(self.wait_done(job), 'failed')
        text = self.log(job)
        self.assertIn('[App Installer: refused]', text)
        self.assertNotIn('spoofed', text)

    def test_the_installer_goes_away(self):
        self.installer('vanish')
        job = self.install()
        self.assertEqual(self.wait_done(job), 'failed')
        self.assertIn('App Installer stopped before it finished', self.log(job))

    def test_no_installer(self):
        job = self.install()
        self.assertEqual(self.wait_done(job), 'failed')
        self.assertIn('App Installer cannot be asked', self.log(job))


class PackageFailClosed(unittest.TestCase):
    def test_a_missing_sandbox_packages_nothing(self):
        e = PackageEnv(VIBEOS_SANDBOX='/nonexistent/vibeos-sandbox')
        e.env.pop('VIBEOS_DEVD_SANDBOX', None)
        self.addCleanup(e.cleanup)
        e.start()
        e.init_app('top.example.closed')
        r = e.call('vibeos.Devd1.Packages', 'CreatePackage', 's', 'top.example.closed')
        self.assertNotEqual(r.returncode, 0)
        self.assertIn('the developer sandbox is not installed', r.stderr)
        self.assertEqual(e.jobs('top.example.closed'), [])


class Docs(unittest.TestCase):
    """the SDK's documents and templates, as devd serves them (vibeos.Devd1.Sdk)"""

    def setUp(self):
        self.e = Env()
        self.addCleanup(self.e.cleanup)
        # the templates with a link out of them, which is never served
        templates = os.path.join(self.e.base, 'templates')
        shutil.copytree(TEMPLATES, templates, symlinks=True)
        os.symlink('/etc/hostname', os.path.join(templates, 'basic-gtk', 'leak.md'))
        os.symlink('/etc', os.path.join(templates, 'etc'))
        self.e.env['VIBEOS_SDK_TEMPLATES'] = templates
        self.e.start()

    def call(self, *args):
        return self.e.call('vibeos.Devd1.Sdk', *args)

    def test_list_and_read(self):
        out = self.call('ListDocs').stdout
        self.assertIn('"templates/basic-gtk/meson.build"', out)
        self.assertIn('"templates/basic-gtk/AGENTS.md"', out)
        docs = os.environ.get('VIBEOS_TEST_SDK_DOCS')
        if docs:
            for name in sorted(os.listdir(docs)):
                if name.endswith('.md'):
                    self.assertIn('"docs/%s"' % name, out)
        self.assertNotIn('leak', out)
        self.assertNotIn('etc', out.replace('templates', ''))
        r = self.call('ReadDoc', 's', 'templates/basic-gtk/meson.build')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('install_data', r.stdout)

    def test_nothing_outside_is_read(self):
        for path in ('/etc/hostname', 'docs/../../etc/hostname', 'templates/../../../etc/hostname', '../etc/hostname',
                     'templates/basic-gtk/leak.md', 'templates/etc/hostname', 'docs/', '', 'templates/basic-gtk',
                     'other/file', 'docs/' + 'x' * 600):
            r = self.call('ReadDoc', 's', path)
            self.assertNotEqual(r.returncode, 0, path)
            self.assertRegex(r.stderr, r'is not a document|there is no document', path)

    def test_search(self):
        r = self.call('SearchDocs', 'su', 'install_data applications', '5')
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn('"templates/basic-gtk/meson.build"', r.stdout)
        r = self.call('SearchDocs', 'su', 'INSTALL_DATA', '1')
        self.assertTrue(r.stdout.startswith('a(sus) 1 '), r.stdout)
        for query in ('', '   ', 'x' * 201):
            r = self.call('SearchDocs', 'su', query, '5')
            self.assertNotEqual(r.returncode, 0, query)


# ---- the template, against libvibeos -----------------------------------------------------------------------------

def outside_usr(paths):
    """the directories of a library that is not installed (its build and source trees), for the sandbox to bind"""
    return sorted({p for p in paths if p and not p.startswith('/usr/') and os.path.isdir(p)})


@unittest.skipUnless(subprocess.run(['pkg-config', '--exists', 'vibeos-1']).returncode == 0, 'libvibeos is not installed')
class RealTemplate(unittest.TestCase):
    def test_the_template_builds(self):
        flags = subprocess.run(['pkg-config', '--cflags', '--libs', 'vibeos-1'], capture_output=True,
                               text=True).stdout.split()
        pc_dirs = [d for d in os.environ.get('PKG_CONFIG_PATH', '').split(':') if d]
        dirs = outside_usr([f[2:] for f in flags if f.startswith(('-I', '-L'))] + pc_dirs +
                           [os.path.dirname(d) for d in pc_dirs])
        e = Env(VIBEOS_DEVD_SANDBOX_RO=':'.join(dirs))
        self.addCleanup(e.cleanup)
        e.start()
        e.sdk('init', 'top.example.notes', '--name', 'Vibe Notes', check=0)
        p = e.sdk('build', 'top.example.notes', timeout=300)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertNotIn('warning', p.stdout)
        exe = os.path.join(e.build_dir('top.example.notes'), 'src', 'notes')
        self.assertTrue(os.access(exe, os.X_OK), exe)
        info = e.call('vibeos.Devd1.Projects', 'GetProject', 's', 'top.example.notes').stdout
        self.assertIn('"built" b true', info)
        self.assertIn('"valid" b true', info)

    @unittest.skipUnless(shutil.which('dpkg-deb') and subprocess.run(
        ['pkg-config', '--variable=libdir', 'vibeos-1'], capture_output=True, text=True).stdout.startswith('/usr/'),
        'libvibeos is not installed in /usr (a package names the libraries it needs from installed ones)')
    def test_the_template_is_packaged(self):
        e = PackageEnv()
        self.addCleanup(e.cleanup)
        e.start()
        e.sdk('init', 'top.example.notes', '--name', 'Vibe Notes', check=0)
        p = e.sdk('package', 'top.example.notes', timeout=900)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        deb = e.deb('top.example.notes')
        fields = subprocess.run(['dpkg-deb', '-f', deb], capture_output=True, text=True, check=True).stdout
        if shutil.which('dpkg-shlibdeps'):
            self.assertRegex(fields, r'Depends: .*libgtk-4')
            self.assertRegex(fields, r'Depends: .*libvibeos')
        x = e.extract(deb)
        self.assertIn('X-VibeOS-Permissions=', desktop_lines(x, 'top.example.notes'))
        self.assertTrue(os.access(os.path.join(x, 'usr', 'bin', 'notes'), os.X_OK))
        if shutil.which('lintian'):
            self.assertIn('[lintian: ', p.stdout)


# ---- coding agents' sessions ----------------------------------------------------------------------------------------

DICTATE_SCHEMA = os.environ.get('VIBEOS_TEST_DICTATE_SCHEMA', '')
DEV_MCP = os.environ.get('VIBEOS_DEV_MCP', '')
STAND_IN = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'stand-in-agent.py')
SHIPPED_AGENTS = os.path.join(os.path.dirname(TEMPLATES), 'agents')
NO_SESSIONS = (NO_SANDBOX if not SANDBOX else
               'no vibeos.Dictate schema (VIBEOS_TEST_DICTATE_SCHEMA)' if not os.path.isfile(DICTATE_SCHEMA) else
               'no vibeos-dev-mcp (VIBEOS_DEV_MCP)' if not os.access(DEV_MCP or '/nonexistent', os.X_OK) else
               'no glib-compile-schemas' if not shutil.which('glib-compile-schemas') else '')
STAND_IN_PROFILE = {
    'Name': 'Stand-in', 'Agent': 'Stand-in', 'Provider': 'Nobody', 'Model': 'test/model-1',
    'Disclosure': 'The stand-in sends nothing to anyone.', 'Disclosure[de]': 'Der Platzhalter schickt nichts.',
    'Install': 'It comes with the tests.', 'SignIn': 'It signs in to nobody.',
    'Installer': '/usr/bin/python3;-I;{agents}/stand-in-agent.py;--install;http://127.0.0.1:9;[];',
    'Program': '~/.local/bin/vibeos-test-agent', 'ProgramDirs': '~/.local/share/standin;~/.local/bin;~/.nothing;',
    'SignInArguments': '--sign-in;', 'SignedIn': '~/.standin/credentials.json;',
    'SignInDomains': 'sign-in.example;', 'SignInCode': 'true',
    'InstallWhat': 'The stand-in, one script', 'InstallFrom': 'a local server',
    'Arguments': '--mcp-server;{mcp-server};--model;{model};{prompt};',
    'ContinueArguments': '--continue;--mcp-server;{mcp-server};--model;{model};{prompt};',
    'Environment': 'STANDIN_SETTING=x {model} y;STANDIN_SERVER={mcp-server};',
}


def plain(v):
    """busctl's JSON as plain values: a variant is what it holds"""
    if isinstance(v, dict) and set(v) == {'type', 'data'}:
        return plain(v['data'])
    if isinstance(v, dict):
        return {k: plain(x) for k, x in v.items()}
    if isinstance(v, list):
        return [plain(x) for x in v]
    return v


class SessionEnv(Env):
    """a daemon with a home of its own, Vibe Dev mode in a key file in it (GSETTINGS_BACKEND=keyfile, the
    vibeos.Dictate schema compiled into the test's directory, or none: no Vibe), and a directory of agent profiles of
    its own with the stand-in in it"""

    def __init__(self, dev_mode=True, schema=True, installed=True, **extra):
        super().__init__(home=True, **extra)
        self.agents = os.path.join(self.base, 'agents')
        self.bin = os.path.join(self.base, 'bin')
        schemas = os.path.join(self.base, 'schemas')
        for d in (self.agents, self.bin, schemas, os.path.join(self.base, 'data-dirs')):
            os.mkdir(d)
        shutil.copy(STAND_IN, os.path.join(self.bin, 'vibeos-test-agent'))
        os.chmod(os.path.join(self.bin, 'vibeos-test-agent'), 0o755)
        # the installer's script, where a profile's {agents} is
        shutil.copy(STAND_IN, os.path.join(self.agents, 'stand-in-agent.py'))
        if schema:
            shutil.copy(DICTATE_SCHEMA, schemas)
            subprocess.run(['glib-compile-schemas', schemas], check=True)
        # only the test's schemas: not the system's either
        self.env.update(VIBEOS_SDK_AGENTS=self.agents, GSETTINGS_BACKEND='keyfile', GSETTINGS_SCHEMA_DIR=schemas,
                        XDG_DATA_DIRS=os.path.join(self.base, 'data-dirs'), GIO_USE_VFS='local')
        self.env.update(extra)
        self.set_dev_mode(dev_mode)
        self.profile('stand-in')
        if installed:
            self.install_stand_in()
            self.sign_in_stand_in()
        self.monitor = None

    def agent_home(self, id='stand-in'):
        return os.path.join(self.home, '.local', 'share', 'vibeos', 'agents', id)

    def install_stand_in(self, id='stand-in'):
        """the stand-in, where its installer puts it (as InstallAgent would): the program in the agent's home, linked
        by its path inside (the user's home's path)"""
        home = self.agent_home(id)
        os.makedirs(os.path.join(home, '.local', 'share', 'standin', 'versions'), exist_ok=True)
        os.makedirs(os.path.join(home, '.local', 'bin'), exist_ok=True)
        program = os.path.join(home, '.local', 'share', 'standin', 'versions', '1.0.0')
        shutil.copy(STAND_IN, program)
        os.chmod(program, 0o755)
        os.symlink(os.path.join(self.home, '.local', 'share', 'standin', 'versions', '1.0.0'),
                   os.path.join(home, '.local', 'bin', 'vibeos-test-agent'))
        return program

    def sign_in_stand_in(self, id='stand-in'):
        d = os.path.join(self.agent_home(id), '.standin')
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, 'credentials.json'), 'w') as f:
            f.write('{"via": "test"}')

    def set_dev_mode(self, on):
        d = os.path.join(self.home, '.config', 'glib-2.0', 'settings')
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, 'keyfile.new'), 'w') as f:
            f.write('[vibeos/Dictate]\ndev-mode=%s\n' % ('true' if on else 'false'))
        os.replace(os.path.join(d, 'keyfile.new'), os.path.join(d, 'keyfile'))

    def profile(self, id, **keys):
        values = dict(STAND_IN_PROFILE)
        values.update(keys)
        with open(os.path.join(self.agents, id + '.profile'), 'w') as f:
            f.write('[Profile]\n')
            for k, v in values.items():
                if v is not None:
                    f.write('%s=%s\n' % (k, v.replace('@BIN@', self.bin)))

    def start(self, **extra):
        super().start(**extra)
        self.signals = os.path.join(self.base, 'signals.txt')
        with open(self.signals, 'w') as f:
            self.monitor = subprocess.Popen(['gdbus', 'monitor', '--session', '--dest', 'vibeos.Devd'], stdout=f,
                                            stderr=subprocess.DEVNULL)
        time.sleep(0.3)

    def stop(self):
        if self.monitor and self.monitor.poll() is None:
            self.monitor.terminate()
            self.monitor.wait(10)
        self.monitor = None
        super().stop()

    def seen(self, signal):
        """the signal's arguments as gdbus monitor shows them, each time it came"""
        with open(self.signals) as f:
            return [line.split(signal, 1)[1].strip() for line in f if 'vibeos.Devd1.Sessions.%s ' % signal in line]

    def sessions(self, method, signature='', *args):
        """a Sessions call that must succeed: its results, plain"""
        p = heard(subprocess.run(['busctl', '--user', '--json=short', 'call', '--', 'vibeos.Devd', '/vibeos/Devd',
                                  'vibeos.Devd1.Sessions', method, *([signature] if signature else []),
                                  *map(str, args)], capture_output=True, text=True, env=self.env))
        assert p.returncode == 0, '%s: %s' % (method, p.stderr)
        out = plain(json.loads(p.stdout)) if p.stdout.strip() else []
        return out[0] if len(out) == 1 else out

    def refused(self, method, *args):
        """a Sessions call that must fail: the D-Bus error and its message, as gdbus says them"""
        p = heard(subprocess.run(['gdbus', 'call', '--session', '--dest', 'vibeos.Devd', '--object-path',
                                  '/vibeos/Devd', '--method', 'vibeos.Devd1.Sessions.' + method, '--', *args],
                                 capture_output=True, text=True))
        assert p.returncode != 0, '%s succeeded: %s' % (method, p.stdout)
        return p.stderr.strip()

    def start_session(self, project, prompt, profile='stand-in', more=False):
        if more:
            return self.sessions('StartSession', 'sssa{sv}', project, profile, prompt, 1, 'continue', 'b', 'true')
        return self.sessions('StartSession', 'sssa{sv}', project, profile, prompt, 0)

    def wait_session(self, session, timeout=600):
        end = time.time() + timeout
        while time.time() < end:
            info = self.sessions('GetSession', 'u', session)
            if info['state'] != 'running':
                return info
            time.sleep(0.2)
        raise AssertionError('session %d never ended' % session)

    def wait_output(self, session, text, timeout=60):
        end = time.time() + timeout
        while time.time() < end:
            if text in self.output(session):
                return
            time.sleep(0.2)
        raise AssertionError('session %d never said %r: %s' % (session, text, self.output(session)[-2000:]))

    def output(self, session):
        text, offset = b'', 0
        while True:
            data, offset = self.sessions('ReadOutput', 'ut', session, offset)
            if not data:
                return text.decode(errors='replace')
            text += bytes(data)

    def result(self, session):
        lines = [line for line in self.output(session).splitlines() if line.startswith('RESULT ')]
        assert lines, self.output(session)[-4000:]
        return json.loads(lines[-1][len('RESULT '):])


class BusClient:
    """a connection of its own to the session bus (Gio): its calls, and the SessionLink signals it gets"""

    def __init__(self, Gio, GLib):
        self.Gio, self.GLib = Gio, GLib
        address = Gio.dbus_address_get_for_bus_sync(Gio.BusType.SESSION, None)
        self.c = Gio.DBusConnection.new_for_address_sync(
            address, Gio.DBusConnectionFlags.AUTHENTICATION_CLIENT | Gio.DBusConnectionFlags.MESSAGE_BUS_CONNECTION,
            None, None)
        self.links = []
        self.c.signal_subscribe(None, 'vibeos.Devd1.Sessions', 'SessionLink', '/vibeos/Devd', None,
                                Gio.DBusSignalFlags.NONE, self.on_link)

    def on_link(self, conn, sender, path, iface, signal, params):
        self.links.append(tuple(params.unpack()))

    def pump(self):
        time.sleep(0.5)
        while self.GLib.MainContext.default().iteration(False):
            pass

    def call(self, method, signature='', *args, iface='vibeos.Devd1.Sessions'):
        params = self.GLib.Variant('(%s)' % signature, args) if signature else None
        reply = self.c.call_sync('vibeos.Devd', '/vibeos/Devd', iface, method, params, None,
                                 self.Gio.DBusCallFlags.NONE, 30000, None)
        return reply.unpack()

    def error(self, call):
        try:
            call()
        except self.GLib.Error as e:
            return e.message
        raise AssertionError('it succeeded')

    def output(self, session):
        text, offset = b'', 0
        while True:
            data, offset = self.call('ReadOutput', 'ut', session, offset)
            if not data:
                return text.decode(errors='replace')
            text += bytes(data)

    def wait_output(self, session, text, timeout=60):
        end = time.time() + timeout
        while time.time() < end:
            if text in self.output(session):
                return
            time.sleep(0.2)
        raise AssertionError('session %d never said %r: %s' % (session, text, self.output(session)[-2000:]))

    def wait_session(self, session, timeout=120, mine=True):
        end = time.time() + timeout
        while time.time() < end:
            info = (self.call('GetSession', 'u', session)[0] if mine else
                    {s['id']: s for s in self.call('ListSessions', 's', '')[0]}[session])
            if info['state'] != 'running':
                return info
            time.sleep(0.2)
        raise AssertionError('session %d never ended' % session)

    def close(self):
        if not self.c.is_closed():
            self.c.close_sync(None)


@unittest.skipUnless(not NO_SESSIONS, NO_SESSIONS)
class Sessions(unittest.TestCase):
    def env(self, **kw):
        e = SessionEnv(**kw)
        self.addCleanup(e.cleanup)
        return e

    def test_profiles(self):
        e = self.env()
        e.profile('missing', Program='~/nowhere/agent', ContinueArguments=None, Installer=None, SignInArguments=None,
                  SignedIn=None)
        # none of these is a profile devd takes
        bad = {
            'leaks-key': dict(Environment='OPENAI_API_KEY=sk-not-a-key;'),
            'leaks-token': dict(Environment='MY_TOKEN_FILE=/x;'),
            'sets-home': dict(Environment='HOME=/x;'),
            'preloads': dict(Environment='LD_PRELOAD=/x;'),
            'system-program': dict(Program='/usr/bin/sh'),
            'program-name': dict(Program='claude'),
            'up-and-out': dict(Program='~/../x'),
            'dirs-outside': dict(ProgramDirs='/usr;'),
            'dirs-up': dict(ProgramDirs='~/a/../../b;'),
            'signed-in-outside': dict(SignedIn='/etc/passwd;'),
            'no-signed-in': dict(SignedIn=None),
            'relative-installer': dict(Installer='python3;x;'),
            'bad-domain': dict(SignInDomains='sign-in.example/x;'),
            'top-level-domain': dict(SignInDomains='example;'),
            'shows-no-pattern': dict(SignInShowsCode='true'),
            'pattern-no-group': dict(SignInShowsCode='true', SignInCodePattern='code: [A-Z]+'),
            'no-prompt': dict(Arguments='--go;'),
            'two-prompts': dict(Arguments='{prompt};{prompt};'),
            'glued-prompt': dict(Arguments='--p={prompt};'),
            'prompt-in-env': dict(Environment='X={prompt};'),
            'no-name': dict(Name=None),
            'no-disclosure': dict(Disclosure=None),
            'model-unset': dict(Model=None),
        }
        for id, keys in bad.items():
            e.profile(id, **keys)
        e.profile('Bad_Id')
        # what is on PATH, or in the user's own ~/.local/bin, is never the agent: only what devd installed
        os.makedirs(os.path.join(e.home, '.local', 'bin'))
        shutil.copy(STAND_IN, os.path.join(e.home, '.local', 'bin', 'vibeos-test-agent'))
        os.chmod(os.path.join(e.home, '.local', 'bin', 'vibeos-test-agent'), 0o755)
        e.profile('users-own')
        # Codex's layout: a link to a link to a directory (current -> releases/<version>), and a relative one
        e.profile('nested', Program='~/.local/bin/nested', ProgramDirs='~/.pkg;~/.local/bin;')
        nested = e.agent_home('nested')
        os.makedirs(os.path.join(nested, '.pkg', 'releases', '1.2', 'bin'))
        os.makedirs(os.path.join(nested, '.local', 'bin'))
        shutil.copy(STAND_IN, os.path.join(nested, '.pkg', 'releases', '1.2', 'bin', 'nested'))
        os.chmod(os.path.join(nested, '.pkg', 'releases', '1.2', 'bin', 'nested'), 0o755)
        os.symlink('bin/nested', os.path.join(nested, '.pkg', 'releases', '1.2', 'nested'))
        os.symlink(os.path.join(e.home, '.pkg', 'releases', '1.2'), os.path.join(nested, '.pkg', 'current'))
        os.symlink(os.path.join(e.home, '.pkg', 'current', 'nested'), os.path.join(nested, '.local', 'bin', 'nested'))
        e.start(PATH=e.bin + ':' + os.environ['PATH'])
        profiles = {p['id']: p for p in e.sessions('ListProfiles')}
        self.assertEqual(sorted(profiles), ['missing', 'nested', 'stand-in', 'users-own'])
        self.assertEqual((profiles['nested']['installed'], profiles['nested']['program']),
                         (True, os.path.join(nested, '.pkg', 'releases', '1.2', 'bin', 'nested')))
        p = profiles['stand-in']
        self.assertEqual(p['name'], 'Stand-in')
        self.assertEqual(p['provider'], 'Nobody')
        self.assertEqual(p['model'], 'test/model-1')
        self.assertEqual(p['disclosure'], 'The stand-in sends nothing to anyone.')
        self.assertIs(p['installed'], True)
        self.assertEqual(p['program'],
                         os.path.join(e.agent_home(), '.local', 'share', 'standin', 'versions', '1.0.0'))
        self.assertIs(p['signed-in'], True)
        self.assertEqual(p['writable'], [e.agent_home()])
        self.assertEqual((p['can-install'], p['can-sign-in'], p['can-continue']), (True, True, True))
        self.assertEqual((p['install-what'], p['install-from'], p['install-to']),
                         ('The stand-in, one script', 'a local server', '~/.local/share/vibeos/agents/stand-in'))
        self.assertEqual((p['sign-in-domains'], p['sign-in-code'], p['sign-in-shows-code']),
                         (['sign-in.example'], True, False))
        m = profiles['missing']
        self.assertEqual((m['installed'], m['program'], m['signed-in']), (False, '', False))
        self.assertEqual((m['can-install'], m['can-sign-in'], m['can-continue']), (False, False, False))
        u = profiles['users-own']
        self.assertEqual((u['installed'], u['program'], u['signed-in']), (False, '', False))

        # an agent that is not installed: devd says to install it from Vibe, and installs nothing by itself
        e.sdk('init', 'top.example.na', check=0)
        for id in ('missing', 'users-own'):
            err = e.refused('StartSession', 'top.example.na', id, 'hello', '@a{sv} {}')
            self.assertIn('vibeos.Devd1.Error.NotInstalled', err)
            self.assertIn('install it from Vibe', err)
        self.assertIn('vibeos.Devd1.Error.NotInstalled', e.refused('SignIn', 'users-own', '@a{sv} {}'))
        self.assertIn('NotSupported', e.refused('SignIn', 'missing', '@a{sv} {}'))
        self.assertIn('NotSupported', e.refused('InstallAgent', 'missing', '@a{sv} {}'))
        # one that is installed and not signed in
        os.rename(os.path.join(e.agent_home(), '.standin', 'credentials.json'),
                  os.path.join(e.agent_home(), '.standin', 'credentials.old'))
        self.assertIs({p['id']: p for p in e.sessions('ListProfiles')}['stand-in']['signed-in'], False)
        err = e.refused('StartSession', 'top.example.na', 'stand-in', 'hello', '@a{sv} {}')
        self.assertIn('vibeos.Devd1.Error.NotSignedIn', err)
        # a link out of the agent's home is not its program
        os.rename(os.path.join(e.agent_home(), '.standin', 'credentials.old'),
                  os.path.join(e.agent_home(), '.standin', 'credentials.json'))
        link = os.path.join(e.agent_home(), '.local', 'bin', 'vibeos-test-agent')
        os.rename(link, link + '.old')
        os.symlink(os.path.join(e.bin, 'vibeos-test-agent'), link)
        self.assertIs({p['id']: p for p in e.sessions('ListProfiles')}['stand-in']['installed'], False)
        self.assertEqual(e.sessions('ListSessions', 's', ''), [])

    def test_the_profiles_the_sdk_ships(self):
        e = self.env(VIBEOS_SDK_AGENTS=SHIPPED_AGENTS, installed=False)
        e.start()
        profiles = {p['id']: p for p in e.sessions('ListProfiles')}
        self.assertEqual(sorted(profiles), ['claude-code', 'codex', 'opencode-deepseek', 'opencode-zai'])
        expected = {
            'claude-code': ('Claude Code', 'Anthropic', ''),
            'codex': ('Codex', 'OpenAI', ''),
            'opencode-deepseek': ('DeepSeek (OpenCode)', 'DeepSeek', 'deepseek/deepseek-v4-pro'),
            'opencode-zai': ('GLM (OpenCode)', 'Z.ai', 'zai-coding-plan/glm-5.4'),
        }
        for id, (name, provider, model) in expected.items():
            p = profiles[id]
            self.assertEqual((p['name'], p['provider'], p['model'], p['writable']),
                             (name, provider, model, [e.agent_home(id)]))
            # the disclosure names who gets the prompts and the project's files
            self.assertIn(provider, p['disclosure'])
            self.assertIn('project', p['disclosure'])
            self.assertTrue(p['install'] and p['sign-in'])
            self.assertEqual((p['installed'], p['signed-in']), (False, False))
            self.assertEqual((p['can-install'], p['can-sign-in'], p['can-continue']), (True, True, True))
            self.assertTrue(p['install-what'] and p['install-from'])
            self.assertEqual(p['install-to'], '~/.local/share/vibeos/agents/' + id)
            self.assertIs(p['sign-in-shows-code'], False)
        self.assertEqual([profiles[id]['sign-in-domains'] for id in sorted(expected)],
                         [['claude.ai', 'claude.com', 'anthropic.com'], ['openai.com', 'chatgpt.com'], ['deepseek.com'],
                          ['z.ai']])
        self.assertEqual([profiles[id]['sign-in-code'] for id in sorted(expected)], [True, False, True, True])
        # the texts of the switch itself
        mode = e.sessions('GetDevMode')
        self.assertIn('coding agent', mode['disclosure'])
        self.assertIn('stops every coding agent', mode['switch-off'])
        # the vendors' installers, as their documents give them
        with open(os.path.join(SHIPPED_AGENTS, 'claude-code.profile')) as f:
            self.assertIn('curl -fsSL https://claude.ai/install.sh | bash', f.read())
        with open(os.path.join(SHIPPED_AGENTS, 'codex.profile')) as f:
            self.assertIn('curl -fsSL https://chatgpt.com/codex/install.sh | sh', f.read())

    def test_install_in_its_own_home(self):
        e = self.env(installed=False)
        served = os.path.join(e.base, 'served')
        os.mkdir(served)
        shutil.copy(STAND_IN, os.path.join(served, 'agent'))
        with open(STAND_IN, 'rb') as f:
            digest = hashlib.sha256(f.read()).hexdigest()
        with open(os.path.join(served, 'agent.sha256'), 'w') as f:
            f.write(digest + '  agent\n')
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), functools.partial(Served, directory=served))
        server.requests = []
        threading.Thread(target=server.serve_forever, daemon=True).start()
        self.addCleanup(server.shutdown)
        url = 'http://127.0.0.1:%d' % server.server_address[1]
        app = 'top.example.installed'
        devd_state = os.path.join(e.home, '.local', 'state', 'vibeos', 'devd')
        writes = [os.path.join(e.home, 'planted.txt'), os.path.join(e.home, '.local', 'bin', 'planted.txt'),
                  os.path.join(e.base, 'planted.txt'), os.path.join(devd_state, 'planted.txt'),
                  os.path.join(e.home, '.local', 'share', 'vibeos', 'projects', app, 'planted.txt'),
                  '/usr/planted.txt', '/etc/planted.txt', os.path.join(e.agents, 'planted.txt')]
        e.profile('stand-in', Installer='/usr/bin/python3;-I;{agents}/stand-in-agent.py;--install;%s;%s;'
                  % (url, json.dumps(writes).replace(';', '\\;')))
        e.start()
        e.sdk('init', app, check=0)
        self.assertIs({p['id']: p for p in e.sessions('ListProfiles')}['stand-in']['installed'], False)
        self.assertIn('NotInstalled', e.refused('StartSession', app, 'stand-in', 'hello', '@a{sv} {}'))

        session = e.sessions('InstallAgent', 'sa{sv}', 'stand-in', 0)
        self.assertIn('Error.Busy', e.refused('InstallAgent', 'stand-in', '@a{sv} {}'))
        info = e.wait_session(session)
        out = e.output(session)
        self.assertEqual((info['state'], info['kind'], info['project'], info['links']),
                         ('succeeded', 'install', '', []), out[-3000:])
        r = e.result(session)
        home = e.agent_home()
        program = os.path.join(home, '.local', 'share', 'standin', 'versions', '1.0.0')
        with open(program, 'rb') as f, open(STAND_IN, 'rb') as g:
            self.assertEqual(f.read(), g.read())
        self.assertEqual(os.readlink(os.path.join(home, '.local', 'bin', 'vibeos-test-agent')),
                         os.path.join(e.home, '.local', 'share', 'standin', 'versions', '1.0.0'))
        # its home is the agent's: what it writes in "the home" is there, and nowhere else of the user's
        self.assertEqual(r['write'][os.path.join(e.home, 'planted.txt')], 'written')
        self.assertTrue(os.path.exists(os.path.join(home, 'planted.txt')))
        for path in writes:
            self.assertFalse(os.path.exists(path), (path, r['write'][path]))
        # (but its own home and /tmp: the agent's, and the sandbox's)
        for path in writes[3:]:
            self.assertTrue(r['write'][path].startswith('denied'), (path, r['write'][path]))
        self.assertEqual(sorted(os.listdir(e.home)), ['.config', '.local'])
        self.assertEqual(r['home'], ['.local', 'planted.txt'])
        p = {p['id']: p for p in e.sessions('ListProfiles')}['stand-in']
        self.assertEqual((p['installed'], p['program'], p['signed-in']), (True, program, False))
        self.assertIn(('install', '', 'stand-in'), e.audit())

        # a download that is not what it says it is: nothing installed over it
        with open(os.path.join(served, 'agent.sha256'), 'w') as f:
            f.write('0' * 64 + '  agent\n')
        with open(os.path.join(served, 'agent'), 'a') as f:
            f.write('# tampered\n')
        session = e.sessions('InstallAgent', 'sa{sv}', 'stand-in', 0)
        info = e.wait_session(session)
        self.assertEqual(info['state'], 'failed', e.output(session))
        self.assertIn('does not match its SHA-256', e.output(session))
        with open(program, 'rb') as f, open(STAND_IN, 'rb') as g:
            self.assertEqual(f.read(), g.read())
        self.assertEqual(processes_under(e.base), [])

    def client(self):
        """a connection of its own to the session bus, as Vibe has: what it starts is its own"""
        try:
            import gi
            gi.require_version('Gio', '2.0')
            from gi.repository import Gio, GLib
        except (ImportError, ValueError):
            self.skipTest('no python3-gi here')
        return BusClient(Gio, GLib)

    def sign_in(self, e, c, typed=None, profile='stand-in'):
        session = c.call('SignIn', 'sa{sv}', profile, {})[0]
        end = time.time() + 60
        while time.time() < end and not c.call('GetSession', 'u', session)[0]['links']:
            time.sleep(0.2)
        links = c.call('GetSession', 'u', session)[0]['links']
        self.assertEqual(len(links), 1, c.output(session))
        port = int(re.search(r'port=(\d+)', links[0]).group(1))
        if typed:
            c.wait_output(session, 'paste the code here')
            c.call('SendInput', 'us', session, typed)
        else:
            with urllib.request.urlopen('http://127.0.0.1:%d/callback?code=from-the-browser' % port, timeout=30) as r:
                self.assertEqual(r.read(), b'signed in\n')
        return session, links[0]

    def test_sign_in_on_a_terminal(self):
        e = self.env()
        os.remove(os.path.join(e.agent_home(), '.standin', 'credentials.json'))
        e.profile('stays', SignInArguments='--sign-in;--stay;')
        e.install_stand_in('stays')
        e.profile('shows', SignInArguments='--sign-in;--show-code;', SignInShowsCode='true',
                  SignInCodePattern='enter this code: ([A-Z0-9-]+)')
        e.install_stand_in('shows')
        e.start()
        e.sdk('init', 'top.example.si', check=0)
        credentials = os.path.join(e.agent_home(), '.standin', 'credentials.json')
        c, other = self.client(), self.client()
        self.addCleanup(c.close)
        self.addCleanup(other.close)

        # the browser's way: the link, and the page coming back to localhost
        session, link = self.sign_in(e, c)
        info = c.wait_session(session)
        out = c.output(session)
        self.assertEqual((info['state'], info['kind'], info['project'], info['stopped-by'], info['code']),
                         ('succeeded', 'sign-in', '', '', ''), out[-3000:])
        self.assertTrue(link.startswith('https://sign-in.example/authorize?port=') and link.endswith('&state=x1'), link)
        # only the link on the provider's own domain: not the others it wrote
        self.assertEqual(info['links'], [link])
        self.assertIn('https://elsewhere.example/help', out)
        # its output is the terminal's text: no escapes, the link on a line of its own words
        self.assertNotIn('\x1b', out)
        self.assertIn('\nOpen this page: ' + link + '\n', out)
        r = json.loads([line for line in out.splitlines() if line.startswith('RESULT ')][-1][len('RESULT '):])
        # on a terminal, its own program read-only, the sign-in in its own home only
        self.assertEqual((r['via'], r['tty']), ('browser', True))
        self.assertTrue(r['program'].startswith('denied'), r['program'])
        with open(credentials) as f:
            self.assertEqual(json.load(f), {'via': 'browser', 'code': 'from-the-browser'})
        self.assertFalse(os.path.exists(os.path.join(e.home, '.standin')))
        self.assertIs({p['id']: p for p in e.sessions('ListProfiles')}['stand-in']['signed-in'], True)
        c.pump()
        self.assertEqual(c.links, [(session, link)])
        # what it wrote is its starter's only: not another caller's, on the bus or through the jobs
        other.pump()
        self.assertEqual(other.links, [])
        for call in (lambda: other.call('GetSession', 'u', session), lambda: other.call('ReadOutput', 'ut', session, 0),
                     lambda: other.call('GetJobLog', 'ut', session, 0, iface='vibeos.Devd1.Builds')):
            self.assertIn('AccessDenied', other.error(call))
        self.assertIn('AccessDenied', e.refused('GetSession', 'uint32 %d' % session))
        listed = {s['id']: s for s in other.call('ListSessions', 's', '')[0]}
        self.assertEqual((listed[session]['links'], listed[session]['code']), ([], ''))
        self.assertIn('InvalidArgs', c.error(lambda: c.call('SendInput', 'us', session, 'x')))

        # the code typed in, as a page that shows a code asks: as given, then Enter; and only by its starter
        os.remove(credentials)
        session, _ = self.sign_in(e, c, typed='typed-code-123')
        info = c.wait_session(session)
        self.assertEqual(info['state'], 'succeeded', c.output(session))
        with open(credentials) as f:
            self.assertEqual(json.load(f), {'via': 'typed', 'code': 'typed-code-123'})
        os.remove(credentials)
        session = c.call('SignIn', 'sa{sv}', 'stand-in', {})[0]
        c.wait_output(session, 'paste the code here')
        self.assertIn('AccessDenied', other.error(lambda: other.call('SendInput', 'us', session, 'not-yours')))
        c.call('SendInput', 'us', session, 'ends-in-enter\n')
        self.assertEqual(c.wait_session(session)['state'], 'succeeded', c.output(session))
        with open(credentials) as f:
            self.assertEqual(json.load(f)['code'], 'ends-in-enter')

        # a code it shows for the website (a device flow): its starter sees it
        session = c.call('SignIn', 'sa{sv}', 'shows', {})[0]
        c.wait_output(session, 'paste the code here')
        end = time.time() + 10
        while time.time() < end and not c.call('GetSession', 'u', session)[0]['code']:
            time.sleep(0.2)
        self.assertEqual(c.call('GetSession', 'u', session)[0]['code'], 'ABCD-1234')
        self.assertEqual({s['id']: s for s in other.call('ListSessions', 's', '')[0]}[session]['code'], '')
        c.call('StopSession', 'u', session)
        c.wait_session(session)

        # a sign-in that does not end by itself is stopped once it has signed in
        stays = c.call('SignIn', 'sa{sv}', 'stays', {})[0]
        c.wait_output(stays, 'paste the code here')
        c.call('SendInput', 'us', stays, 'stay-code')
        info = c.wait_session(stays, timeout=30)
        self.assertEqual((info['state'], info['stopped-by']), ('succeeded', 'signed-in'), c.output(stays))

        # one whose starter leaves the bus is abandoned: stopped at once
        third = self.client()
        gone = third.call('SignIn', 'sa{sv}', 'stays', {})[0]
        third.wait_output(gone, 'paste the code here')
        third.close()
        info = c.wait_session(gone, timeout=30, mine=False)
        self.assertEqual((info['state'], info['stopped-by']), ('cancelled', 'abandoned'))
        self.assertIn('went away', info['message'])

        # only a sign-in takes what is typed, and only text
        session = e.start_session('top.example.si', '{"mode": "wait"}')
        e.wait_output(session, 'still here')
        self.assertIn('InvalidArgs', e.refused('SendInput', 'uint32 %d' % session, 'x'))
        self.assertIn('Error.Busy', e.refused('SignIn', 'stand-in', '@a{sv} {}'))
        e.sessions('StopSession', 'u', session)
        e.wait_session(session, timeout=15)
        self.assertIn('InvalidArgs', e.refused('SendInput', 'uint32 999', 'x'))
        self.assertEqual(processes_under(e.base), [])

    def test_vibe_dev_mode_is_the_gate(self):
        e = self.env(dev_mode=False)
        e.start()
        e.sdk('init', 'top.example.gate', check=0)
        mode = e.sessions('GetDevMode')
        self.assertEqual((mode['enabled'], mode['available'], mode['running']), (False, True, 0))
        err = e.refused('StartSession', 'top.example.gate', 'stand-in', '{"mode": "wait"}', '@a{sv} {}')
        self.assertIn('vibeos.Devd1.Error.DevModeOff', err)
        for method in ('InstallAgent', 'SignIn'):
            self.assertIn('vibeos.Devd1.Error.DevModeOff', e.refused(method, 'stand-in', '@a{sv} {}'))
        self.assertFalse(processes_under(e.base))

        e.set_dev_mode(True)
        end = time.time() + 10
        while not e.sessions('GetDevMode')['enabled'] and time.time() < end:
            time.sleep(0.1)
        session = e.start_session('top.example.gate', '{"mode": "wait"}')
        e.wait_output(session, 'still here')
        self.assertEqual(e.sessions('GetDevMode')['running'], 1)
        self.assertTrue(processes_under(e.base))

        # off: every session stops at once, and no new one starts
        off = time.time()
        e.set_dev_mode(False)
        info = e.wait_session(session, timeout=20)
        self.assertLess(time.time() - off, 10)
        self.assertEqual((info['state'], info['stopped-by']), ('cancelled', 'dev-mode'))
        self.assertIn('Vibe Dev mode was turned off', info['message'])
        end = time.time() + 10
        while processes_under(e.base) and time.time() < end:
            time.sleep(0.1)
        self.assertEqual(processes_under(e.base), [])
        err = e.refused('StartSession', 'top.example.gate', 'stand-in', '{"mode": "wait"}', '@a{sv} {}')
        self.assertIn('vibeos.Devd1.Error.DevModeOff', err)
        self.assertIn('[Vibe Dev mode was turned off', e.output(session))
        time.sleep(0.5)
        self.assertEqual(e.seen('DevModeChanged'), ['(true,)', '(false,)'])
        self.assertEqual(e.seen('SessionChanged'),
                         ["(uint32 %d, 'running', '')" % session, "(uint32 %d, 'cancelled', 'dev-mode')" % session])
        self.assertTrue(e.seen('SessionOutput'))
        self.assertIn(('dev-mode-off', None, None), e.audit())

    def test_without_vibe_it_is_off(self):
        e = self.env(schema=False)
        e.start()
        e.sdk('init', 'top.example.novibe', check=0)
        mode = e.sessions('GetDevMode')
        self.assertEqual((mode['enabled'], mode['available']), (False, False))
        err = e.refused('StartSession', 'top.example.novibe', 'stand-in', 'x', '@a{sv} {}')
        self.assertIn('vibeos.Devd1.Error.DevModeOff', err)

    def test_a_session_works_on_its_project_in_its_sandbox(self):
        e = self.env()
        e.profile('other')
        e.start()
        app, other = 'top.example.agentapp', 'top.example.other'
        e.sdk('init', app, check=0)
        e.sdk('init', other, check=0)
        e.write(other, 'secret.txt', 'SECRET-OTHER-PROJECT')
        devd_state = os.path.join(e.home, '.local', 'state', 'vibeos', 'devd')
        secrets = {
            os.path.join(e.home, 'secret.txt'): 'SECRET-HOME',
            os.path.join(e.home, '.ssh', 'id_ed25519'): 'SECRET-SSH',
            os.path.join(e.agent_home('other'), '.standin', 'token'): 'SECRET-OTHER-AGENT',
            os.path.join(e.base, 'outside.txt'): 'SECRET-OUTSIDE',
        }
        for path, text in secrets.items():
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'w') as f:
                f.write(text)
        reads = list(secrets) + [os.path.join(e.project(other), 'secret.txt'), os.path.join(devd_state, 'devd.db')]
        program = os.path.join(e.home, '.local', 'share', 'standin', 'versions', '1.0.0')   # (its path inside)
        writes = [os.path.join(e.home, 'planted.txt'), os.path.join(e.project(other), 'planted.txt'),
                  os.path.join(e.base, 'planted.txt'), os.path.join(e.agent_home('other'), 'planted.txt'),
                  os.path.join(devd_state, 'planted.txt'), os.path.join(e.bin, 'planted.txt'), program,
                  os.path.join(e.home, '.local', 'bin', 'planted.txt')]
        own = os.path.join(e.home, '.standin', 'remember.txt')
        prompt = json.dumps({'mode': 'work', 'app': app, 'other': other, 'read': reads, 'write': writes, 'own': own})

        session = e.start_session(app, prompt)
        self.assertEqual(e.refused('StartSession', other, 'stand-in', prompt, '@a{sv} {}').count('Error.Busy'), 1)
        info = e.wait_session(session)
        out = e.output(session)
        self.assertEqual((info['state'], info['exit-status']), ('succeeded', 0), out[-4000:])
        for s in ('AddressSanitizer', 'LeakSanitizer', 'runtime error:'):
            self.assertNotIn(s, out)
        r = e.result(session)

        # nothing of the user's but its project and its own home: not read, not written
        for path in reads:
            self.assertTrue(r['read'][path].startswith('denied'), (path, r['read'][path]))
        # (a write into its home goes into the agent's own; its /tmp goes with the sandbox)
        for path in writes:
            self.assertFalse(os.path.exists(path), (path, r['write'][path]))
        self.assertTrue(os.path.exists(os.path.join(e.agent_home(), 'planted.txt')))
        # its own program, and the link to it, read-only
        for path in (program, os.path.join(e.home, '.local', 'bin', 'planted.txt')):
            self.assertTrue(r['write'][path].startswith('denied'), (path, r['write'][path]))
        with open(os.path.join(e.agent_home(), '.local', 'share', 'standin', 'versions', '1.0.0'), 'rb') as f, \
                open(STAND_IN, 'rb') as g:
            self.assertEqual(f.read(), g.read())
        self.assertEqual(r['home'], ['.local', '.standin', 'planted.txt'])
        with open(os.path.join(e.agent_home(), '.standin', 'remember.txt')) as f:
            self.assertEqual(f.read(), 'kept\n')
        self.assertFalse(os.path.exists(own))
        self.assertEqual(r['cwd'], e.project(app))
        with open(os.path.join(e.project(app), 'src', 'main.c')) as f:
            self.assertIn('made by the stand-in', f.read())

        # through the MCP server: its own project only, which it checked, built and packaged
        self.assertIn('vibe_build_start', r['tools'])
        self.assertEqual(r['projects'], [app])
        for key in ('create', 'other_info', 'other_build'):
            self.assertEqual(r[key][0], False, (key, r[key]))
            self.assertIn('own project', r[key][1], key)
        self.assertEqual(r['check'], [True, {'project': app, 'valid': True, 'problems': []}])
        self.assertEqual(r['build'], 'succeeded')
        if shutil.which('dpkg-deb'):
            self.assertEqual(r['package'], 'succeeded')
            self.assertIs(r['package_info'][0], True)
            self.assertTrue(os.path.isfile(r['package_info'][1]['file']))
        self.assertFalse(os.path.exists(e.project('top.example.newbyagent')))

        # and on the bus itself: its filter has no Sessions, devd no other project
        self.assertEqual(r['bus_address'], 'unix:path=/run/vibeos/bus')
        for key in ('bus_sessions', 'bus_dev_mode', 'bus_other_build', 'bus_other_jobs', 'bus_create'):
            self.assertNotEqual(r[key][0], 0, key)
            self.assertIn('AccessDenied', r[key][1], key)
        self.assertIn('own project', r['bus_other_build'][1])
        self.assertEqual(r['bus_own_jobs'][0], 0, r['bus_own_jobs'])
        self.assertFalse(os.path.exists(e.project('top.example.bybus')))
        jobs = [j[1] for j in e.jobs(other)]
        self.assertNotIn('build', jobs)

        # outside the session, devd is as it was
        listed = e.call('vibeos.Devd1.Projects', 'ListProjects')
        self.assertIn(app, listed.stdout)
        self.assertIn(other, listed.stdout)

        # what is known of it
        self.assertEqual((info['project'], info['kind'], info['profile'], info['name'], info['provider'],
                          info['stopped-by'], info['links']), (app, 'agent', 'stand-in', 'Stand-in', 'Nobody', '', []))
        self.assertEqual(info['output-size'], len(out.encode()))
        self.assertEqual([s['id'] for s in e.sessions('ListSessions', 's', app)], [session])
        self.assertEqual([s['id'] for s in e.sessions('ListSessions', 's', '')], [session])
        self.assertEqual(e.sessions('ListSessions', 's', other), [])
        self.assertIn('"kind" s "session"', e.call('vibeos.Devd1.Builds', 'GetJob', 'u', str(session)).stdout)
        self.assertIn(('session', app, 'stand-in'), e.audit())
        time.sleep(0.5)
        self.assertEqual(e.seen('SessionChanged'),
                         ["(uint32 %d, 'running', '')" % session, "(uint32 %d, 'succeeded', '')" % session])
        sizes = [int(re.search(r'uint64 (\d+)', s).group(1)) for s in e.seen('SessionOutput')]
        self.assertTrue(sizes and sizes == sorted(sizes) and sizes[-1] == len(out.encode()), sizes)
        self.assertEqual(processes_under(e.base), [])

    def test_its_command_and_settings(self):
        e = self.env()
        e.profile('once', ContinueArguments=None)
        e.start()
        e.sdk('init', 'top.example.echo', check=0)
        # a prompt that starts with "-" is not taken for an option: what every session is told comes first, then
        # the task (devd-sessions.c), all one argument
        session = e.start_session('top.example.echo', '--help me')
        self.assertEqual(e.wait_session(session)['state'], 'succeeded', e.output(session))
        r = e.result(session)
        self.assertEqual(r['argv'][:4], ['--mcp-server', DEV_MCP, '--model', 'test/model-1'])
        self.assertEqual(len(r['argv']), 5, r['argv'])
        self.assertTrue(r['argv'][4].startswith('You are making a native app for VibeOS'), r['argv'][4][:80])
        self.assertIn('read AGENTS.md here', r['argv'][4])
        self.assertTrue(r['argv'][4].endswith('\n\nThe task:\n--help me'), r['argv'][4][-80:])
        self.assertIs(r['continued'], False)
        self.assertEqual(r['env'], {'HOME': e.home, 'NO_COLOR': '1', 'STANDIN_SETTING': 'x test/model-1 y',
                                    'STANDIN_SERVER': DEV_MCP, 'DBUS_SESSION_BUS_ADDRESS': 'unix:path=/run/vibeos/bus',
                                    'PATH': '/usr/local/bin:/usr/bin:/bin'})
        self.assertEqual(r['uid'], os.getuid())
        self.assertEqual(r['cwd'], e.project('top.example.echo'))
        # its last conversation, when the profile says how
        session = e.start_session('top.example.echo', 'go on', more=True)
        self.assertEqual(e.wait_session(session)['state'], 'succeeded', e.output(session))
        self.assertIs(e.result(session)['continued'], True)
        err = e.refused('StartSession', 'top.example.echo', 'once', 'go on', "{'continue': <true>}")
        self.assertIn('InvalidArgs', err)
        self.assertIn('cannot go on', err)

    def test_stop_busy_and_timeout(self):
        e = self.env(VIBEOS_DEVD_SESSION_TIMEOUT='3')
        e.start()
        e.sdk('init', 'top.example.stop', check=0)
        session = e.start_session('top.example.stop', '{"mode": "wait"}')
        e.wait_output(session, 'still here')
        err = e.refused('StartSession', 'top.example.stop', 'stand-in', 'x', '@a{sv} {}')
        self.assertIn('vibeos.Devd1.Error.Busy', err)
        self.assertIn('session %d' % session, err)
        e.sessions('StopSession', 'u', session)
        info = e.wait_session(session, timeout=15)
        self.assertEqual((info['state'], info['stopped-by']), ('cancelled', 'user'))
        # stopping one that has ended changes nothing
        e.sessions('StopSession', 'u', session)
        self.assertEqual(e.sessions('GetSession', 'u', session)['stopped-by'], 'user')

        session = e.start_session('top.example.stop', '{"mode": "wait"}')
        info = e.wait_session(session, timeout=20)
        self.assertEqual((info['state'], info['stopped-by']), ('cancelled', 'timeout'))
        self.assertIn('more than 3 s', info['message'])
        self.assertIn('FileNotFound', e.refused('StopSession', 'uint32 999'))
        self.assertIn('FileNotFound', e.refused('GetSession', 'uint32 999'))
        self.assertIn('FileNotFound', e.refused('ReadOutput', 'uint32 999', 'uint64 0'))
        build = e.call('vibeos.Devd1.Builds', 'StartBuild', 's', 'top.example.stop')
        job = int(build.stdout.split()[1])
        self.assertIn('FileNotFound', e.refused('GetSession', 'uint32 %d' % job))

    def test_what_is_refused(self):
        e = self.env()
        e.start()
        e.sdk('init', 'top.example.no', check=0)
        no = functools.partial(e.refused, 'StartSession')
        self.assertIn('InvalidArgs', no('top.example.no', 'stand-in', '', '@a{sv} {}'))
        self.assertIn('InvalidArgs', no('top.example.no', 'stand-in', 'x' * 16385, '@a{sv} {}'))
        self.assertIn('InvalidArgs', no('../etc', 'stand-in', 'x', '@a{sv} {}'))
        self.assertIn('FileNotFound', no('top.example.none', 'stand-in', 'x', '@a{sv} {}'))
        self.assertIn('FileNotFound', no('top.example.no', 'nobody', 'x', '@a{sv} {}'))
        self.assertIn('FileNotFound', no('top.example.no', '../stand-in', 'x', '@a{sv} {}'))
        self.assertIn('FileNotFound', e.refused('ListSessions', 'top.example.none'))
        self.assertIn('FileNotFound', e.refused('InstallAgent', 'nobody', '@a{sv} {}'))
        self.assertIn('FileNotFound', e.refused('SignIn', '../stand-in', '@a{sv} {}'))
        self.assertEqual(e.sessions('ListSessions', 's', ''), [])
        # the agent's home may not be a link to elsewhere
        os.makedirs(os.path.join(e.base, 'elsewhere'))
        os.rename(e.agent_home(), e.agent_home() + '.moved')
        os.symlink(os.path.join(e.base, 'elsewhere'), e.agent_home())
        err = e.refused('InstallAgent', 'stand-in', '@a{sv} {}')
        self.assertIn('not a directory', err)
        self.assertEqual(os.listdir(os.path.join(e.base, 'elsewhere')), [])
        os.remove(e.agent_home())
        os.rename(e.agent_home() + '.moved', e.agent_home())
        # a read-only directory of its program with a link on the way: the sandbox refuses it, nothing runs
        real = os.path.join(e.agent_home(), '.local', 'share', 'standin-real')
        os.rename(os.path.join(e.agent_home(), '.local', 'share', 'standin'), real)
        os.symlink('standin-real', os.path.join(e.agent_home(), '.local', 'share', 'standin'))
        session = e.start_session('top.example.no', '{"mode": "echo"}')
        info = e.wait_session(session)
        self.assertEqual(info['state'], 'failed', e.output(session))
        self.assertIn('a link is on the way', e.output(session))
        self.assertNotIn('RESULT', e.output(session))

    def test_never_without_its_sandbox_or_its_tools(self):
        for extra, words in (({'VIBEOS_DEVD_SANDBOX': 'off'}, 'only in the developer sandbox'),
                             ({'VIBEOS_SANDBOX': '/nonexistent/vibeos-sandbox'}, 'not installed (vibeos-sandbox)'),
                             ({'VIBEOS_DEV_MCP': '/nonexistent/vibeos-dev-mcp'}, 'vibeos-dev-mcp')):
            e = self.env(**extra)
            e.start()
            e.sdk('init', 'top.example.closed', check=0)
            err = e.refused('StartSession', 'top.example.closed', 'stand-in', '{"mode": "echo"}', '@a{sv} {}')
            self.assertIn(words, err)
            if 'VIBEOS_DEV_MCP' not in extra:
                self.assertIn(words, e.refused('InstallAgent', 'stand-in', '@a{sv} {}'))
                self.assertIn(words, e.refused('SignIn', 'stand-in', '@a{sv} {}'))
            self.assertEqual(e.sessions('ListSessions', 's', ''), [])
            e.stop()


class Root(unittest.TestCase):
    """VIBEOS_DEVD_ROOT made canonical at start: "$PWD/../devd-root" or a relative path used to be taken as given, and
    the sandbox then refused to bind every build's directories; one it could never bind is refused at start"""

    def build_in(self, e, app_id):
        e.init_plain(app_id)
        p = e.sdk('build', app_id)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn('[succeeded, exit status 0]', p.stdout)
        self.assertNotIn('/../', p.stdout)
        self.assertIn(e.build_dir(app_id), p.stdout)
        return p

    def test_a_root_with_dots_is_made_canonical(self):
        e = Env()
        self.addCleanup(e.cleanup)
        os.mkdir(os.path.join(e.base, 'elsewhere'))
        e.start(VIBEOS_DEVD_ROOT=os.path.join(e.base, 'elsewhere', '..', '.') + '/')
        self.build_in(e, 'top.example.dots')
        for d in ('projects', 'state', 'cache'):
            self.assertTrue(os.path.isdir(os.path.join(e.base, d)), d)
        self.assertEqual(os.listdir(os.path.join(e.base, 'elsewhere')), [])

    def test_a_relative_root_is_made_absolute(self):
        e = Env()
        self.addCleanup(e.cleanup)
        e.start(cwd=os.path.dirname(e.base), VIBEOS_DEVD_ROOT=os.path.basename(e.base))
        self.build_in(e, 'top.example.relative')

    def test_a_root_through_a_link_is_the_real_directory(self):
        e = Env()
        self.addCleanup(e.cleanup)
        link = e.base + '-link'
        os.symlink(e.base, link)
        self.addCleanup(os.unlink, link)
        e.start(VIBEOS_DEVD_ROOT=link)
        p = self.build_in(e, 'top.example.link')
        self.assertNotIn(link + '/', p.stdout)

    @unittest.skipUnless(SANDBOX, NO_SANDBOX or 'no sandbox')
    def test_a_root_the_sandbox_never_binds_is_refused_at_start(self):
        e = Env()
        self.addCleanup(e.cleanup)
        env = dict(e.env)
        env['VIBEOS_DEVD_ROOT'] = '/run/vibeos-devd-test-%d/../vibeos-devd-test-%d' % (os.getpid(), os.getpid())
        p = subprocess.run([DEVD], env=env, capture_output=True, text=True, timeout=30)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn('VIBEOS_DEVD_ROOT /run/vibeos-devd-test-%d is under /run, which the developer sandbox never '
                      'binds' % os.getpid(), p.stderr)
        self.assertFalse(os.path.exists('/run/vibeos-devd-test-%d' % os.getpid()))
        env['VIBEOS_DEVD_ROOT'] = '/tmp/a\tb'
        p = subprocess.run([DEVD], env=env, capture_output=True, text=True, timeout=30)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn('VIBEOS_DEVD_ROOT has a control character', p.stderr)


def manager_was_silent(since):
    """whether, since the time `since`, devd said the user manager did not answer: in vibe-sdk's output (a background
    one's too), or in a log of a daemon whose environment is not cleaned up yet (the test's own, and its class's)"""
    if any(MANAGER_SILENT in text for text in Env.said):
        return True
    for e in Env.live:
        # a background vibe-sdk that has ended and whose output the test never read (one still running is left be)
        for p in e.bg:
            if p.poll() is not None and p.stdout and not p.stdout.closed:
                try:
                    if MANAGER_SILENT in p.stdout.read():
                        return True
                except (OSError, ValueError):
                    pass
        for dirpath, _, files in os.walk(e.base):
            for name in files:
                path = os.path.join(dirpath, name)
                if not name.endswith('.log'):
                    continue
                try:
                    if os.path.getmtime(path) >= since:
                        with open(path, errors='replace') as f:
                            if MANAGER_SILENT in f.read():
                                return True
                except OSError:
                    pass
    return False


def skip_when_the_manager_is_silent(method):
    """the test, skipped instead of failed when it failed while the user manager did not answer"""
    @functools.wraps(method)
    def test(self, *args, **kwargs):
        since = time.time() - 1
        Env.said.clear()
        try:
            return method(self, *args, **kwargs)
        except unittest.SkipTest:
            raise
        except Exception as e:
            if MANAGER_SILENT in str(e) or manager_was_silent(since):
                raise unittest.SkipTest('the systemd user manager stopped answering during this test, so the resource '
                                        'caps could not be applied (%s: %s)' % (type(e).__name__,
                                                                                 (str(e).splitlines() or [''])[0][:200])) from e
            raise
    return test


for _cls in [c for c in list(globals().values()) if isinstance(c, type) and issubclass(c, unittest.TestCase)]:
    for _name in [n for n in vars(_cls) if n.startswith('test')]:
        setattr(_cls, _name, skip_when_the_manager_is_silent(getattr(_cls, _name)))


if __name__ == '__main__':
    unittest.main(verbosity=2)
