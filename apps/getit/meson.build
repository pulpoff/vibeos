project('vibeos-getit', 'c', 'cpp', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'cpp_std=c++17', 'buildtype=release'])
foreach lang : ['c', 'cpp']
  add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                        '-DGETTEXT_PACKAGE="vibeos-getit"', '-DG_LOG_DOMAIN="vibeos-getit"',
                        '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                        '-DGT_VERSION="@0@"'.format(meson.project_version()), language: lang)
endforeach

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-unix-2.0', version: '>= 2.80')
# the BitTorrent engine: libtorrent-rasterbar 2.0 (BSD-3-Clause), C++, behind gt-engine.h's C
libtorrent = dependency('libtorrent-rasterbar', version: '>= 2.0')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# the engine and the words for its numbers: no GTK, so the daemon and the tests link them alone
core = static_library('getit-core', 'src/gt-engine.cpp', 'src/gt-format.c', dependencies: [gio, libtorrent, m])
core_dep = declare_dependency(link_with: core, include_directories: src, dependencies: [gio, libtorrent, m])

# the downloads, with the app closed or open: the session lives here, the app is its window
executable('vibeos-getit-daemon', 'src/gt-daemon.c', dependencies: core_dep, install: true)

gtk = dependency('gtk4', version: '>= 4.14')
resources = gnome.compile_resources('getit-resources', 'src/getit.gresource.xml', source_dir: ['src', 'data'])
executable('vibeos-getit', 'src/gt-main.c', 'src/gt-window.c', 'src/gt-client.c', 'src/gt-row.c',
           'src/gt-tabs.c', 'src/gt-add.c', 'src/gt-detail.c', 'src/gt-pieces.c', 'src/gt-settings.c',
           'src/gt-status.c', 'src/gt-create.c', 'src/gt-ui.c', 'src/gt-format.c', resources,
           install: true, include_directories: src,
           dependencies: [gio, gtk, m, dependency('vibeos-1'), dependency('spongy-gtk-1'), dependency('libsoup-3.0')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos-getit-daemon.service.in', output: 'vibeos-getit-daemon.service',
               configuration: unit, install_dir: get_option('prefix') / 'lib/systemd/user')
configure_file(input: 'data/vibeos-getit-login.service.in', output: 'vibeos-getit-login.service',
               configuration: unit, install_dir: get_option('prefix') / 'lib/systemd/user')
configure_file(input: 'data/vibeos.Getit.Daemon.service.in', output: 'vibeos.Getit.Daemon.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
configure_file(input: 'data/vibeos.Getit.service.in', output: 'vibeos.Getit.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Getit.desktop.in', output: 'vibeos.Getit.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Getit.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('data/vibeos.Getit.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)
# the schema for the tests and the screenshots, uninstalled
custom_target('gschemas.compiled', output: 'gschemas.compiled', input: 'data/vibeos.Getit.gschema.xml',
              command: [find_program('glib-compile-schemas'), '--strict', '--targetdir', meson.current_build_dir(),
                        meson.current_source_dir() / 'data'],
              build_by_default: true)

# the translations, and their checks
subdir('po')

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_MESSAGES=', 'TZ=Europe/Berlin',
            'GSETTINGS_BACKEND=memory', 'GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()]
test('format', executable('test-format', 'tests/test-format.c', dependencies: core_dep), env: test_env)
# the engine on one host: a libtorrent seeder in the test and Getit's engine, peers connected directly, no tracker,
# no DHT, LSD, UPnP or NAT-PMP; data made by the test
test('engine', executable('test-engine', 'tests/test-engine.cpp', dependencies: core_dep),
     env: test_env, timeout: 600, is_parallel: false)
# the daemon over D-Bus on a private bus, with a local HTTP tracker
test('daemon', find_program('python3'), env: test_env, timeout: 300, is_parallel: false,
     args: ['-I', files('tests/test-daemon.py'), meson.current_build_dir()])
