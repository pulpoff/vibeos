project('vibeos-installer', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-installer"',
                      '-DSYSTEM_UPDATE_HELPER="@0@"'.format(get_option('prefix') / get_option('libexecdir')
                                                            / 'vibeos-system-update'),
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DINST_VERSION="@0@"'.format(meson.project_version()), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-unix-2.0', version: '>= 2.76')
appstream = dependency('appstream', version: '>= 1.0')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# the packages, their versions, PackageKit and the rules: no GTK, so the tests link them alone
core = static_library('installer-core', 'src/inst-version.c', 'src/inst-deb.c', 'src/inst-dpkg.c',
                      'src/inst-demo.c', 'src/inst-pk.c', 'src/inst-catalog.c', 'src/inst-job.c', 'src/inst-system.c',
                      dependencies: [gio, appstream])

gtk = dependency('gtk4', version: '>= 4.14')
gtk_wayland = dependency('gtk4-wayland', required: false)
resources = gnome.compile_resources('installer-resources', 'src/installer.gresource.xml',
                                    source_dir: ['src', 'data'])
executable('vibeos-installer', 'src/inst-main.c', 'src/inst-window.c', 'src/inst-view.c', 'src/inst-sheet.c',
           'src/inst-service.c', resources, link_with: core, install: true,
           dependencies: [gio, appstream, gtk, gtk_wayland, dependency('vibeos-1'), dependency('spongy-gtk-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.Installer.service.in', output: 'vibeos.Installer.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Installer.desktop.in', output: 'vibeos.Installer.desktop', type: 'desktop', po_dir: 'po',
                install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Installer.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
# the interface other apps call, documented in it
install_data('data/vibeos.Installer1.xml', install_dir: datadir / 'dbus-1/interfaces')
# the default app for .deb files in the session: vibeos-session's gnome-mimeapps.list
gnome.post_install(gtk_update_icon_cache: true, update_desktop_database: true)

# the system update: the root helper (helper/vibeos-system-update), the polkit action pkexec checks for it, and the
# units that finish an update cut short: at the next boot, and once the network is up
libexecdir = get_option('prefix') / get_option('libexecdir')
install_data('helper/vibeos-system-update', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
helper_paths = configuration_data({'libexecdir': libexecdir})
configure_file(input: 'data/org.vibeos.system-update.policy.in', output: 'org.vibeos.system-update.policy',
               configuration: helper_paths, install_dir: datadir / 'polkit-1/actions')
configure_file(input: 'data/vibeos-system-update-recover.service.in', output: 'vibeos-system-update-recover.service',
               configuration: helper_paths, install_dir: get_option('prefix') / 'lib/systemd/system')
configure_file(input: 'data/vibeos-system-update-complete.service.in', output: 'vibeos-system-update-complete.service',
               configuration: helper_paths, install_dir: get_option('prefix') / 'lib/systemd/system')

# the translations, and their checks
subdir('po')

# the helper's plan against apt's own resolver in a made-up world (apt-get -s; skipped without apt-ftparchive), with
# the keyring's vibeos-unhold-builds
test('system-update', find_program('sh'),
     args: [files('tests/system-update.sh'), files('helper/vibeos-system-update'),
            meson.current_source_dir() / '../../archive/vibeos-unhold-builds'], timeout: 300)
test('inst', executable('test-inst', 'tests/test-inst.c', include_directories: src, link_with: core,
                        dependencies: [gio, appstream]), timeout: 120)
# lists behind the store: an update to the version Software offers refreshes them, or says it is not there yet
test('catch-up', executable('test-catch-up', 'tests/test-catch-up.c', include_directories: src, link_with: core,
                            dependencies: [gio, appstream]), timeout: 120)
# what an app needs on VibeOS, as Software installs it: LibreOffice's and Qt's Wayland parts in the same transaction, a
# GTK 2 app refused (with VIBEOS_SANDBOX, the vibeos-sandbox being built, and the rules from the source tree)
test('companions', executable('test-companions', 'tests/test-companions.c', include_directories: src, link_with: core,
                              dependencies: [gio, appstream]), timeout: 120,
     env: {'VIBEOS_SANDBOX_COMPANIONS': meson.project_source_root() / '../../sandbox/data/companions.conf'})
# the System update's job against a stand-in helper, its words, and the guard's match
test('system', executable('test-system', 'tests/test-system.c', include_directories: src, link_with: core,
                          dependencies: [gio, appstream]), timeout: 120)
