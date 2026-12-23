# vibeos-devd: the local development daemon. D-Bus activated, no systemd unit: it is there when a tool calls and gone
# a few minutes after.
gnome = import('gnome')

prefix = get_option('prefix')
datadir = prefix / get_option('datadir')

devd_resources = gnome.compile_resources('devd-resources', 'dbus/devd.gresource.xml', source_dir: 'dbus')

devd_core = static_library('devd-core',
  'src/devd-paths.c', 'src/devd-db.c', 'src/devd-project.c', 'src/devd-jobs.c', 'src/devd-dbus.c', 'src/devd-sandbox.c',
  'src/devd-caps.c', 'src/devd-package.c', 'src/devd-install.c', 'src/devd-docs.c', 'src/devd-profiles.c',
  'src/devd-sessions.c', 'src/devd-android.c', 'src/devd-android-screen.c',
  c_args: ['-DTEMPLATES_DIR="@0@"'.format(datadir / 'vibeos-sdk' / 'templates'),
           '-DDOCS_DIR="@0@"'.format(datadir / 'vibeos-sdk' / 'docs'),
           '-DAGENTS_DIR="@0@"'.format(datadir / 'vibeos-sdk' / 'agents'),
           '-DDEV_MCP="@0@"'.format(prefix / get_option('libexecdir') / 'vibeos-dev-mcp'),
           '-DSANDBOX_PROGRAM="@0@"'.format(prefix / get_option('bindir') / 'vibeos-sandbox')],
  dependencies: [glib, gio, gio_unix, sqlite, manifest_dep])

# the resource is linked into the program itself: out of a static library its start-up code would be left out
devd_exe = executable('vibeos-devd', 'src/devd-main.c', devd_resources,
  link_with: devd_core, include_directories: include_directories('src'),
  dependencies: [glib, gio, gio_unix, sqlite, manifest_dep], install: true, install_dir: get_option('libexecdir'))

# (in libexec: nobody runs it by hand, the session bus starts it)
configure_file(input: 'data/vibeos.Devd.service.in', output: 'vibeos.Devd.service',
               configuration: {'libexecdir': prefix / get_option('libexecdir')},
               install_dir: datadir / 'dbus-1/services')
install_data('dbus/vibeos.Devd1.xml', install_dir: datadir / 'dbus-1/interfaces')

# the daemon and the command line together, on a private session bus. VIBEOS_SANDBOX in the environment names the
# vibeos-sandbox to test with (debian/rules: the top-level project's build); without one that can run here, and without
# the user's systemd, the jobs run with the sandbox and the resource caps off and their own tests are skipped (and a
# test that fails while the user manager stopped answering is skipped, saying so)
dbus_run_session = find_program('dbus-run-session', required: false)
python = find_program('python3', required: false)
# App Installer's stand-in, for the installs: the tests never ask the real one
fake_installer_exe = executable('fake-installer', 'tests/fake-installer.c', dependencies: [glib, gio],
                                build_by_default: false)
if dbus_run_session.found() and python.found()
  test('devd', dbus_run_session,
       args: ['--', python, files('tests/test-devd.py'), devd_exe, sdk_exe, meson.project_source_root() / 'vibeos-sdk' / 'templates'],
       env: {'VIBEOS_TEST_FAKE_INSTALLER': fake_installer_exe.full_path(),
             'VIBEOS_TEST_SDK_DOCS': meson.project_source_root() / '..' / 'docs' / 'developer',
             # the sessions' tests: Vibe Dev mode's key (Vibe's schema) and the MCP server a session's agent starts
             # (vibeos-dev-mcp is defined after this directory; meson test builds it first)
             'VIBEOS_TEST_DICTATE_SCHEMA': meson.project_source_root() / '..' / 'apps' / 'dictate' / 'data' /
                                           'vibeos.Dictate.gschema.xml',
             'VIBEOS_DEV_MCP': meson.project_build_root() / 'vibeos-dev-mcp' / 'vibeos-dev-mcp'},
       depends: fake_installer_exe, timeout: 1200, is_parallel: false)
endif
