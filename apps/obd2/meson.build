project('vibeos-obd2', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-obd2"', '-DG_LOG_DOMAIN="vibeos-obd2"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DOBD_VERSION="@0@"'.format(meson.project_version()), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-unix-2.0', version: '>= 2.76')
json = dependency('json-glib-1.0')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# what talks to the adapter and reads the car, and the adapter in software (the Demo, the tests): no GTK, so the tests
# and the simulator link them alone
core_deps = [gio, json, m]
# the generic trouble codes' titles and descriptions, OBDex's (data/codes/README; tools/import-obdex.py makes them):
# a file for each code's first three characters, compressed, read when the app first needs one of its codes
dtc_data = gnome.compile_resources('obd-dtc-data', 'data/codes/codes.gresource.xml', source_dir: 'data/codes',
                                   c_name: 'obd_dtc_data')
core = static_library('obd2-core', 'src/obd-units.c', 'src/obd-pid.c', 'src/obd-dtc.c', 'src/obd-frames.c',
                      'src/obd-tests.c', 'src/obd-sim.c', 'src/obd-elm.c', 'src/obd-link.c', 'src/obd-session.c',
                      'src/obd-trip.c', 'src/obd-store.c', dtc_data,
                      dependencies: core_deps)

# the adapter in software, over TCP (as a Wi-Fi adapter is) or a pseudo-terminal (as a USB one): for trying the app
# without a car, and for its tests
executable('obd2-simd', 'tests/obd-simd.c', link_with: core, include_directories: src, dependencies: core_deps)

gtk = dependency('gtk4', version: '>= 4.14')
resources = gnome.compile_resources('obd2-resources', 'src/obd2.gresource.xml', source_dir: ['src', 'data'])
executable('vibeos-obd2', 'src/obd-main.c', 'src/obd-window.c', 'src/obd-home.c', 'src/obd-gauge.c',
           'src/obd-dash.c', 'src/obd-live.c', 'src/obd-codes.c', 'src/obd-info.c', 'src/obd-perf.c',
           'src/obd-record.c', 'src/obd-cars.c', 'src/obd-settings.c', 'src/obd-connect.c', 'src/obd-ui.c',
           resources,
           link_with: core, install: true, include_directories: src,
           dependencies: [core_deps, gtk, dependency('vibeos-1'), dependency('spongy-gtk-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.Obd2.service.in', output: 'vibeos.Obd2.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Obd2.desktop.in', output: 'vibeos.Obd2.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Obd2.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
gnome.post_install(gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_MESSAGES=', 'TZ=Europe/Berlin', 'GSETTINGS_BACKEND=memory']
foreach name : ['pid', 'dtc', 'frames', 'sim', 'elm', 'session', 'trip', 'store']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src, link_with: core,
                        dependencies: core_deps),
       env: test_env, timeout: 120)
endforeach
