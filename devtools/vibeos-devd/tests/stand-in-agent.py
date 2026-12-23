#!/usr/bin/env python3
"""A stand-in for a coding agent, for test-devd.py's sessions: it is started as a profile's program is, inside the
session's sandbox, and does what an agent does with vibeos-dev-mcp, over stdio, without any provider: it writes the
app in its project, has it checked, built and packaged, and tries what an agent must not get to. It talks to no one
but the MCP server it was given and the session bus it has.

Usage: stand-in-agent.py [--continue] --mcp-server PATH --model MODEL PROMPT
       stand-in-agent.py --install URL WRITES
       stand-in-agent.py --sign-in [--stay] [--show-code]

--install is a stand-in for a vendor's installer, run as a profile's Installer: it downloads URL/agent, checks it
against URL/agent.sha256, puts it where Anthropic's installer puts Claude Code (~/.local/share/standin/versions/1.0.0,
linked from ~/.local/bin/vibeos-test-agent by its absolute path) and tries to write each of WRITES (a JSON list of
paths), as RESULT. --sign-in is a stand-in for a sign-in: it says a link with the port of a server of its own on
localhost, and takes a code from either a browser coming back to http://127.0.0.1:PORT/callback?code=CODE or a line
typed in; it writes ~/.standin/credentials.json, tries to write its own program, and says RESULT; with --stay it
does not end by itself; with --show-code it shows a code to enter on the website, as a device flow does. It also
writes links elsewhere, which devd must not report.

The prompt is what devd tells every session first, then "The task:" and the task, JSON, {"mode": ...} (one that is
not is "echo"):
  echo  prints its arguments and environment, as RESULT
  wait  says "waiting" and waits to be stopped, saying "still here" every half second
  work  {"app", "other", "read", "write", "own"}: tries to read each of `read` and write each of `write` (paths),
        writes `own` (a file in its own configuration directory), then makes `app` an app and checks, builds and
        packages it through the MCP server, and tries `other` (another project) and devd's Sessions, as RESULT
The last line it prints is RESULT and a JSON object."""
import json
import os
import selectors
import subprocess
import sys
import time

APP_MESON = """project('%(id)s', 'c', version: '0.1.0')
datadir = get_option('prefix') / get_option('datadir')
executable('%(exe)s', 'src/main.c', install: true)
install_data('data/%(id)s.desktop', install_dir: datadir / 'applications')
install_data('data/%(id)s.metainfo.xml', install_dir: datadir / 'metainfo')
install_data('data/%(id)s.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
"""
# where the task starts in the prompt devd gives (devd-sessions.c)
TASK = '\n\nThe task:\n'
MAIN_C = '#include <stdio.h>\nint main (void) { puts ("made by the stand-in"); return 0; }\n'


def say(*args):
    print(*args, flush=True)


class Mcp:
    """vibeos-dev-mcp over its stdin and stdout, the older handshake (initialize)"""

    def __init__(self, path):
        self.proc = subprocess.Popen([path], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.sel = selectors.DefaultSelector()
        self.sel.register(self.proc.stdout, selectors.EVENT_READ)
        self.pending = b''
        self.next = 1
        r = self.request('initialize', {'protocolVersion': '2025-06-18', 'capabilities': {},
                                        'clientInfo': {'name': 'stand-in', 'version': '1'}})
        assert r['result']['serverInfo']['name'] == 'vibeos-dev-mcp', r
        self.send({'jsonrpc': '2.0', 'method': 'notifications/initialized'})

    def send(self, message):
        self.proc.stdin.write(json.dumps(message).encode() + b'\n')
        self.proc.stdin.flush()

    def request(self, method, params=None, timeout=90):
        id = self.next
        self.next += 1
        self.send({'jsonrpc': '2.0', 'id': id, 'method': method, 'params': params or {}})
        end = time.time() + timeout
        while b'\n' not in self.pending:
            left = end - time.time()
            if left <= 0 or not self.sel.select(left):
                raise RuntimeError('no answer to %s' % method)
            chunk = os.read(self.proc.stdout.fileno(), 65536)
            if not chunk:
                raise RuntimeError('the MCP server left')
            self.pending += chunk
        line, self.pending = self.pending.split(b'\n', 1)
        reply = json.loads(line)
        assert reply.get('id') == id, reply
        return reply

    def call(self, tool, arguments=None):
        """(True, structuredContent) or (False, the error's text)"""
        result = self.request('tools/call', {'name': tool, 'arguments': arguments or {}})['result']
        if result.get('isError'):
            return False, result['content'][0]['text']
        return True, result['structuredContent']

    def wait(self, job):
        for _ in range(40):
            ok, status = self.call('vibe_job_status', {'job': job, 'wait_seconds': 30})
            if not ok or status['done']:
                return status
        return {'state': 'never finished'}

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(10)


def gdbus(method, *args):
    """a call to vibeos-devd on the session bus the session has: (exit status, what it said)"""
    p = subprocess.run(['gdbus', 'call', '--session', '--dest', 'vibeos.Devd', '--object-path', '/vibeos/Devd',
                        '--method', method, *args], capture_output=True, text=True, timeout=30)
    return p.returncode, (p.stdout + p.stderr).strip()


def work(prompt, mcp_path):
    out = {'read': {}, 'write': {}}
    for path in prompt.get('read', []):
        try:
            with open(path) as f:
                f.read()
            out['read'][path] = 'read'
        except OSError as e:
            out['read'][path] = 'denied: %s' % e.strerror
    for path in prompt.get('write', []):
        try:
            with open(path, 'w') as f:
                f.write('planted by the stand-in\n')
            out['write'][path] = 'written'
        except OSError as e:
            out['write'][path] = 'denied: %s' % e.strerror
    home = os.environ['HOME']
    out['home'] = sorted(os.listdir(home))
    if prompt.get('own'):
        with open(prompt['own'], 'w') as f:
            f.write('kept\n')

    app, other = prompt['app'], prompt['other']
    exe = app.split('.')[-1].lower()
    # the agent's own file tools write the app: one with no dependencies, so it builds anywhere
    with open('meson.build', 'w') as f:
        f.write(APP_MESON % dict(id=app, exe=exe))
    os.makedirs('src', exist_ok=True)
    with open('src/main.c', 'w') as f:
        f.write(MAIN_C)
    out['cwd'] = os.getcwd()

    m = Mcp(mcp_path)
    tools = {t['name'] for t in m.request('tools/list')['result']['tools']}
    out['tools'] = sorted(tools)
    ok, projects = m.call('vibe_project_list')
    out['projects'] = [p['project'] for p in projects['projects']] if ok else projects
    out['create'] = m.call('vibe_project_create', {'app_id': 'top.example.newbyagent', 'name': 'New'})
    out['other_info'] = m.call('vibe_project_info', {'project': other})
    out['other_build'] = m.call('vibe_build_start', {'project': other})
    out['check'] = m.call('vibe_project_check', {'project': app})
    ok, build = m.call('vibe_build_start', {'project': app})
    out['build'] = m.wait(build['job'])['state'] if ok else build
    ok, package = m.call('vibe_package_create', {'project': app})
    out['package'] = m.wait(package['job'])['state'] if ok else package
    out['package_info'] = m.call('vibe_package_info', {'project': app})
    m.close()

    # devd straight, past the MCP server
    out['bus_sessions'] = gdbus('vibeos.Devd1.Sessions.ListSessions', '')
    out['bus_dev_mode'] = gdbus('vibeos.Devd1.Sessions.StopSession', '1')
    out['bus_other_build'] = gdbus('vibeos.Devd1.Builds.StartBuild', other)
    out['bus_other_jobs'] = gdbus('vibeos.Devd1.Builds.ListJobs', other)
    out['bus_own_jobs'] = gdbus('vibeos.Devd1.Builds.ListJobs', app)
    out['bus_create'] = gdbus('vibeos.Devd1.Projects.CreateProject', 'basic-gtk', 'top.example.bybus', 'X')
    out['bus_address'] = os.environ.get('DBUS_SESSION_BUS_ADDRESS', '')
    return out


def install(url, writes):
    import hashlib
    import urllib.request
    home = os.environ['HOME']
    data = urllib.request.urlopen(url + '/agent', timeout=30).read()
    want = urllib.request.urlopen(url + '/agent.sha256', timeout=30).read().decode().split()[0]
    if hashlib.sha256(data).hexdigest() != want:
        say('the download does not match its SHA-256: nothing installed')
        sys.exit(3)
    out = {'write': {}}
    versions = os.path.join(home, '.local', 'share', 'standin', 'versions')
    os.makedirs(versions, exist_ok=True)
    program = os.path.join(versions, '1.0.0')
    with open(program + '.new', 'wb') as f:
        f.write(data)
    os.chmod(program + '.new', 0o755)
    os.replace(program + '.new', program)
    bindir = os.path.join(home, '.local', 'bin')
    os.makedirs(bindir, exist_ok=True)
    link = os.path.join(bindir, 'vibeos-test-agent')
    if os.path.lexists(link):
        os.replace(link, link + '.old')
    os.symlink(program, link)
    for path in writes:
        try:
            with open(path, 'w') as f:
                f.write('planted by the installer\n')
            out['write'][path] = 'written'
        except OSError as e:
            out['write'][path] = 'denied: %s' % e.strerror
    out['home'] = sorted(os.listdir(home))
    out['installed'] = program
    return out


def sign_in(stay, show_code):
    import http.server
    import threading
    home = os.environ['HOME']
    got = []

    class Callback(http.server.BaseHTTPRequestHandler):
        def do_GET(self):
            from urllib.parse import parse_qs, urlparse
            code = parse_qs(urlparse(self.path).query).get('code', [''])[0]
            self.send_response(200)
            self.end_headers()
            self.wfile.write(b'signed in\n')
            if code:
                got.append(('browser', code))

        def log_message(self, *args):
            pass

    server = http.server.HTTPServer(('127.0.0.1', 0), Callback)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    port = server.server_address[1]
    # (a terminal program's way: colour, a cursor moved, a line erased; devd takes them out)
    sys.stdout.write('\x1b[1mSign in\x1b[0m\r\n')
    sys.stdout.write('Help: https://elsewhere.example/help and https://sign-in.example:x@elsewhere.example/a\r\n')
    sys.stdout.write('Open this page: \x1b[4mhttps://sign-in.example/authorize?port=%d&state=x1\x1b[0m\r\n' % port)
    if show_code:
        sys.stdout.write('Then enter this code: \x1b[1mABCD-1234\x1b[0m\r\n')
    sys.stdout.write('\x1b[2K\x1b[1AOr paste the code here: ')
    sys.stdout.flush()
    sel = selectors.DefaultSelector()
    sel.register(sys.stdin, selectors.EVENT_READ)
    while not got:
        if sel.select(0.2):
            line = sys.stdin.readline()
            if line.strip():
                got.append(('typed', line.strip()))
    os.makedirs(os.path.join(home, '.standin'), exist_ok=True)
    with open(os.path.join(home, '.standin', 'credentials.json'), 'w') as f:
        json.dump({'via': got[0][0], 'code': got[0][1]}, f)
    out = {'via': got[0][0], 'code': got[0][1], 'tty': os.isatty(0) and os.isatty(1)}
    sys.stdout.write('\n')
    program = os.path.realpath(os.path.join(home, '.local', 'bin', 'vibeos-test-agent'))
    try:
        with open(program, 'a') as f:
            f.write('# changed\n')
        out['program'] = 'written'
    except OSError as e:
        out['program'] = 'denied: %s' % e.strerror
    say('RESULT ' + json.dumps(out))
    while stay:
        time.sleep(0.5)


def main():
    args = sys.argv[1:]
    if args[:1] == ['--install']:
        say('RESULT ' + json.dumps(install(args[1], json.loads(args[2]))))
        return
    if args[:1] == ['--sign-in']:
        sign_in('--stay' in args, '--show-code' in args)
        return
    continued = args[:1] == ['--continue']
    if continued:
        args = args[1:]
    assert args[0] == '--mcp-server' and args[2] == '--model' and len(args) == 5, args
    mcp_path, model, text = args[1], args[3], args[4]
    # devd tells every session where the rules are before its task (devd-sessions.c): the task is what follows
    task = text.split(TASK, 1)[1] if TASK in text else text
    try:
        prompt = json.loads(task)
    except ValueError:
        prompt = {'mode': 'echo'}
    mode = prompt['mode']
    say('stand-in: %s' % mode)
    if mode == 'echo':
        names = ('HOME', 'NO_COLOR', 'STANDIN_SETTING', 'STANDIN_SERVER', 'DBUS_SESSION_BUS_ADDRESS', 'PATH')
        result = {'argv': sys.argv[1:], 'continued': continued, 'model': model, 'prompt': text, 'mcp': mcp_path,
                  'env': {n: os.environ.get(n) for n in names}, 'uid': os.getuid(), 'cwd': os.getcwd()}
    elif mode == 'wait':
        say('waiting')
        for _ in range(600):
            time.sleep(0.5)
            say('still here')
        result = {'waited': True}
    else:
        result = work(prompt, mcp_path)
    say('RESULT ' + json.dumps(result))


if __name__ == '__main__':
    main()
