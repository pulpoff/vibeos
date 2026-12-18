project('vibeos-notes', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-notes"', '-DG_LOG_DOMAIN="vibeos-notes"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DNT_VERSION="@0@"'.format(meson.project_version()), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-unix-2.0', version: '>= 2.80')
json = dependency('json-glib-1.0')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')
build_app = get_option('app')

# the notes, their files, the screens' queries, reminders' times and the editor's undo: no GTK, so the tests and the
# reminder service link them alone
core_deps = [gio, json, m]
core = static_library('notes-core', 'src/nt-note.c', 'src/nt-store.c', 'src/nt-query.c', 'src/nt-remind.c',
                      'src/nt-undo.c', 'src/nt-gallery.c', dependencies: core_deps)

# dates in the user's language: libvibeos's vibeos-locale (GLib and ICU only), which the service and the app have
icu = [dependency('icu-i18n'), dependency('icu-uc')]
locale_inc = include_directories('../../libvibeos')
locale_src = files('../../libvibeos/vibeos-locale.c')

if build_app
  subdir('src')
  # the translations, and their checks
  subdir('po')
endif

# their folders in the build directory, not /tmp
test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_TIME=', 'LC_MESSAGES=', 'TZ=Europe/Berlin',
            'TMPDIR=' + meson.current_build_dir()]
foreach name : ['nt-note', 'nt-store', 'nt-query', 'nt-remind', 'nt-undo']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src, link_with: core,
                        dependencies: core_deps),
       env: test_env, timeout: 120)
endforeach
# pictures from the Gallery's pick mode, against a stand-in with the Gallery's own interface, on a bus of the test's
test('nt-gallery', executable('test-nt-gallery', 'tests/test-nt-gallery.c', include_directories: src,
                              link_with: core, dependencies: core_deps),
     env: test_env + ['NT_PICKER_XML=' + meson.current_source_dir() / '../gallery/data/vibeos.Gallery.Picker1.xml'],
     timeout: 120)
