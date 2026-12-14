project('vibeos-dictate', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')

gnome = import('gnome')
i18n = import('i18n')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
# the recognisers (Moonshine, Vosk) are not built here: the speech library loads their libraries at run time
# (dictate-recogniser.h), from this directory first
library_dir = get_option('prefix') / 'lib' / 'vibeos-dictate'

resources = gnome.compile_resources('dictate-resources', 'src/dictate.gresource.xml', source_dir: ['src', 'data'])
# the casing of what was heard: shared by the app and its test
text = static_library('text', 'src/dictate-text.c', dependencies: dependency('glib-2.0'))

cc = meson.get_compiler('c')
# the speech: the engine and its recognisers, the models and their downloads with the language list, and where a
# voice is, are libvibeos-speech's (../../speech). Dictate never takes turns, and the library's detector of the end
# of one is for the others.
speech = dependency('vibeos-speech-1')

executable('vibeos-dictate', 'src/dictate-main.c', 'src/dictate-window.c', 'src/dictate-mic.c', 'src/dictate-env.c',
           resources,
           link_with: text, install: true,
           c_args: ['-DGETTEXT_PACKAGE="vibeos-dictate"',
                    '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                    '-DLIBRARY_DIR="@0@"'.format(library_dir), '-DBINDIR="@0@"'.format(bindir)],
           dependencies: [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'), dependency('spongy-gtk-1'),
                          speech, dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'),
                          dependency('json-glib-1.0'), dependency('libpulse-mainloop-glib'), cc.find_library('m'),
                          cc.find_library('dl')])

configure_file(input: 'data/vibeos.Dictate.service.in', output: 'vibeos.Dictate.service',
               configuration: configuration_data({'bindir': bindir}), install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Dictate.desktop.in', output: 'vibeos.Dictate.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Dictate.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
# the language, and Vibe's settings beside it (Vibe installs the same file: either app has it, and the packages put it
# in vibeos-speech-common)
install_data('data/vibeos.Dictate.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

test('text', executable('test-text', 'tests/test-text.c', include_directories: 'src', link_with: text,
                        dependencies: dependency('glib-2.0')))
# the translations, and their checks
subdir('po')
