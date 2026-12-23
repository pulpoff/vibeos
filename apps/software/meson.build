project('vibeos-software', 'c', version: '0.1.1', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DSW_VERSION="@0@"'.format(meson.project_version()), '-DGETTEXT_PACKAGE="vibeos-software"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-unix-2.0', version: '>= 2.76')
soup = dependency('libsoup-3.0', version: '>= 3.0')
json = dependency('json-glib-1.0', version: '>= 1.6')
vibeos = dependency('vibeos-1')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# the store's API, its JSON, dpkg's list and the device: no widgets, so the tests link them alone
pixbuf = dependency('gdk-pixbuf-2.0')
core = static_library('software-core', 'src/sw-api.c', 'src/sw-json.c', 'src/sw-dpkg.c', 'src/sw-device.c',
                      'src/sw-check.c', 'src/sw-license.c', 'src/sw-avatar.c',
                      dependencies: [gio, soup, json, vibeos, pixbuf])

gtk = dependency('gtk4', version: '>= 4.14')
gtk_wayland = dependency('gtk4-wayland', required: false)
secret = dependency('libsecret-1')
spongy = dependency('spongy-gtk-1')
resources = gnome.compile_resources('software-resources', 'src/software.gresource.xml',
                                    source_dir: ['src', 'data'])
# the window and its pages, apart from main () so that a test can build widgets with them
ui_deps = [gio, soup, json, vibeos, gtk, gtk_wayland, secret, spongy, meson.get_compiler('c').find_library('m')]
ui = static_library('software-ui', 'src/sw-window.c', 'src/sw-widgets.c', 'src/sw-image.c',
                    'src/sw-menu.c', 'src/sw-installer.c', 'src/sw-updates.c', 'src/sw-account.c', 'src/sw-featured.c',
                    'src/sw-list.c', 'src/sw-app-page.c', 'src/sw-reviews.c', 'src/sw-search.c', 'src/sw-mine.c',
                    'src/sw-account-pages.c', 'src/sw-viewer.c', 'src/sw-system.c', link_with: core,
                    dependencies: ui_deps)
executable('vibeos-software', 'src/sw-main.c', resources, link_with: [ui, core], install: true,
           dependencies: ui_deps)

service = configuration_data({'bindir': get_option('prefix') / get_option('bindir')})
configure_file(input: 'data/vibeos.Software.service.in', output: 'vibeos.Software.service',
               configuration: service, install_dir: datadir / 'dbus-1/services')
# the look for updates without the window (vibeos-software --check-updates), from a user timer
configure_file(input: 'data/vibeos-software-updates.service.in', output: 'vibeos-software-updates.service',
               configuration: service, install_dir: get_option('prefix') / 'lib/systemd/user')
install_data('data/vibeos-software-updates.timer', install_dir: get_option('prefix') / 'lib/systemd/user')
i18n.merge_file(input: 'data/vibeos.Software.desktop.in', output: 'vibeos.Software.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Software.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
# vibeos.Software: when to look for updates, light or dark, the recent searches
install_data('data/vibeos.Software.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)
# the schema compiled in the build directory, for running from it (GSETTINGS_SCHEMA_DIR=<build>)
schemas = custom_target('schemas', input: 'data/vibeos.Software.gschema.xml', output: 'gschemas.compiled',
                        command: [find_program(dependency('gio-2.0').get_variable('glib_compile_schemas')), '--strict',
                                  '--targetdir', meson.current_build_dir(), meson.current_source_dir() / 'data'],
                        build_by_default: true)

# the translations, and their checks
subdir('po')

# the user's picture on the store: what is sent (no metadata), when, and the upload and delete against a stand-in;
# a network that is never metered and no proxy, as the check's (the desktop's proxy settings are not there with the
# test's own directories)
test('avatar', executable('test-avatar', 'tests/test-avatar.c', include_directories: src, link_with: core,
                          dependencies: [gio, soup, json, vibeos, pixbuf]),
     env: ['GIO_USE_NETWORK_MONITOR=base', 'GIO_USE_PROXY_RESOLVER=dummy'], timeout: 60)
# the licence on an app's page
test('license', executable('test-license', 'tests/test-license.c', include_directories: src, link_with: core,
                           dependencies: [gio]), timeout: 30)
test('api', executable('test-api', 'tests/test-api.c', include_directories: src, link_with: core,
                       dependencies: [gio, soup, json, vibeos]), timeout: 60)
# the check without the window: its settings from the schema compiled here, in memory; a private session bus with a
# notification server of the test's own; a network that is never metered and no proxy (the desktop's proxy settings
# are not there with the test's own directories)
test('check', executable('test-check', 'tests/test-check.c', include_directories: src, link_with: core,
                         dependencies: [gio, soup, json, vibeos]),
     env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory',
           'GIO_USE_NETWORK_MONITOR=base', 'GIO_USE_PROXY_RESOLVER=dummy', 'GNOTIFICATION_BACKEND=gtk'],
     depends: schemas, timeout: 60)
# a strip's app tiles: each as wide as asked whatever its name (long ones in every language Software is in, left to
# right and right to left), its icon square; laid out off screen, skipped (77) without a display (GDK_BACKEND=broadway
# with gtk4-broadwayd will do). Its settings from the schema compiled here, in memory
test('tile', executable('test-tile', 'tests/test-tile.c', resources, include_directories: src, link_with: [ui, core],
                        dependencies: ui_deps),
     env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory', 'GTK_A11Y=none',
           'NO_AT_BRIDGE=1'],
     depends: schemas, timeout: 60)
