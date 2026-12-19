project('vibeos-info', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-info"', '-DG_LOG_DOMAIN="vibeos-info"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DINFO_VERSION="@0@"'.format(meson.project_version()), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-2.0', version: '>= 2.76')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# what the tabs show, read from /proc and /sys under a root the tests point at their fixtures: no GTK, so the tests
# link it alone
core = static_library('info-core', 'src/info-sysfs.c', 'src/info-table.c', 'src/info-format.c', 'src/info-socdb.c',
                      'src/info-cpu.c', 'src/info-gpu.c', 'src/info-tabs.c', 'src/info-tab-device.c',
                      'src/info-tab-power.c', 'src/info-tab-sensors.c', 'src/info-prefs.c',
                      dependencies: [gio, m])

gtk = dependency('gtk4', version: '>= 4.14')
# OpenGL's names for the GPU (GTK's own GL loader)
epoxy = dependency('epoxy')
resources = gnome.compile_resources('info-resources', 'src/info.gresource.xml', source_dir: ['src', 'data'])
executable('vibeos-info', 'src/info-main.c', 'src/info-window.c', 'src/info-tab-strip.c', 'src/info-pager.c',
           'src/info-env.c', 'src/info-bus.c', resources,
           link_with: core, install: true,
           dependencies: [gio, m, gtk, epoxy, dependency('vibeos-1'), dependency('spongy-gtk-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.Info.service.in', output: 'vibeos.Info.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Info.desktop.in', output: 'vibeos.Info.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Info.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
gnome.post_install(gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_NUMERIC=', 'LC_MESSAGES=',
            'INFO_FIXTURES=' + meson.current_source_dir() / 'tests/fixtures']
foreach name : ['info-sysfs', 'info-format', 'info-cpu', 'info-tabs', 'info-prefs']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src, link_with: core,
                        dependencies: [gio, m]),
       env: test_env)
endforeach
# the sensors' claims against a stand-in iio-sensor-proxy on a bus of the test's own (dbus-daemon; skipped without),
# with the release delay and the close wait shortened
test('info-bus', executable('test-info-bus', 'tests/test-info-bus.c', 'src/info-bus.c', include_directories: src,
                            link_with: core, dependencies: [gio, m],
                            c_args: ['-DINFO_RELEASE_DELAY_MS=400', '-DINFO_CLOSE_WAIT_S=2']),
     env: test_env, timeout: 60)
