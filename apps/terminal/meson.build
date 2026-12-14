project('vibeos-terminal', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', '-Wno-sign-compare',
                      '-DGETTEXT_PACKAGE="vibeos-terminal"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

glib = dependency('glib-2.0', version: '>= 2.76')
m = meson.get_compiler('c').find_library('m')

# the private modes read from the program's output: no GTK, shared by the app and the tests
core = static_library('core', 'src/term-modes.c', 'src/term-appearance.c', dependencies: glib)

# the app
gnome = import('gnome')
i18n = import('i18n')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
resources = gnome.compile_resources('terminal-resources', 'src/terminal.gresource.xml',
                                    source_dir: ['src', 'data'])
executable('vibeos-terminal', 'src/term-main.c', 'src/term-window.c', 'src/term-view.c',
           'src/term-session.c', 'src/term-toolbar.c', 'src/term-settings.c', resources,
           link_with: core, install: true,
           dependencies: [glib, m, dependency('gtk4', version: '>= 4.14'), dependency('vte-2.91-gtk4', version: '>= 0.78'),
                          dependency('vibeos-1'), dependency('spongy-1')])

configure_file(input: 'data/vibeos.Terminal.service.in', output: 'vibeos.Terminal.service',
               configuration: configuration_data({'bindir': bindir}), install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Terminal.desktop.in', output: 'vibeos.Terminal.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Terminal.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('data/vibeos.Terminal.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

test('modes', executable('test-modes', 'tests/test-modes.c', include_directories: 'src', link_with: core,
                         dependencies: glib))
test('appearance', executable('test-appearance', 'tests/test-appearance.c', include_directories: 'src',
                              link_with: core, dependencies: glib))

# the Settings page clicked through on a display (skipped without one), against the schema compiled into the build folder
schemas = custom_target('terminal-schemas', input: 'data/vibeos.Terminal.gschema.xml', output: 'gschemas.compiled',
                        command: [find_program('glib-compile-schemas'), '--targetdir', '@OUTDIR@',
                                  meson.current_source_dir() / 'data'])
test('settings', executable('test-settings', 'tests/test-settings.c', include_directories: 'src',
                            sources: ['src/term-settings.c'], link_with: core,
                            dependencies: [glib, dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1')]),
     depends: schemas, env: {'GSETTINGS_BACKEND': 'memory', 'GSETTINGS_SCHEMA_DIR': meson.current_build_dir()})
