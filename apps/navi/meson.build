project('vibeos-navi', 'c', 'cpp', version: '0.1', meson_version: '>= 1.1',
        default_options: ['warning_level=2', 'c_std=gnu11', 'cpp_std=c++20', 'buildtype=release',
                          'cpp_rtti=false', 'b_ndebug=if-release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: ['c', 'cpp'])

fs = import('fs')
i18n = import('i18n')
gnome = import('gnome')

# MapLibre Native, built and staged by maplibre/build-maplibre.sh: static archives, headers, and the
# definitions and link line its core was built with
stage = get_option('maplibre_stage')
if stage == ''
  error('-Dmaplibre_stage=DIR is required: the stage-* directory maplibre/build-maplibre.sh made')
endif
maplibre_args = []
foreach d : fs.read(stage / 'maplibre.defines').strip().split('\n')
  maplibre_args += '-D' + d
endforeach
maplibre_link = []
foreach l : fs.read(stage / 'maplibre.libs').strip().split('\n')
  maplibre_link += l.startswith('-') ? l : stage / l
endforeach
maplibre = declare_dependency(
  # -isystem: MapLibre's headers are not ours to warn about
  compile_args: ['-isystem', stage / 'include'] + maplibre_args,
  link_args: maplibre_link,
  dependencies: [dependency('threads')])

gtk = dependency('gtk4', version: '>= 4.14')
# MapLibre first: its archives bundle harfbuzz and freetype, and they must win over the system's
# libharfbuzz that GTK brings in. With GTK first, the linker bound MapLibre's hb_* calls to the shared
# harfbuzz while FT_* stayed bundled: a system hb_ft_font_create() handed a bundled FT_Face.
deps = [maplibre, gtk, dependency('egl'), dependency('glesv2'), dependency('libuv'),
        meson.get_compiler('c').find_library('m')]

# The widget and all of MapLibre in one shared library in a private directory (nothing goes to the
# system libdir); a version script exports only the navi_map_* C API.
privlibdir = get_option('prefix') / 'lib' / 'vibeos-navi'
symbols = meson.current_source_dir() / 'src' / 'navi-map.sym'
navi_map = shared_library('vibeos-navi-map',
  'src/navi-map.cpp', 'src/navi-backend.cpp', 'src/navi-runloop.cpp', 'src/navi-style-paint.cpp',
  dependencies: deps,
  cpp_args: get_option('debug_privacy') ? ['-DNAVI_DEBUG'] : [],
  link_args: ['-Wl,--version-script=' + symbols, '-Wl,--exclude-libs,ALL', '-Wl,--gc-sections'],
  link_depends: symbols,
  soversion: '0',
  install: true, install_dir: privlibdir)
navi_map_dep = declare_dependency(link_with: navi_map, include_directories: include_directories('src'),
                                  dependencies: gtk)
install_headers('src/navi-map.h', subdir: 'vibeos-navi')

executable('navi-map-demo', 'demo/navi-map-demo.c',
  dependencies: [navi_map_dep, dependency('json-glib-1.0'), meson.get_compiler('c').find_library('m')],
  install_rpath: '$ORIGIN/../lib/vibeos-navi',
  install: true)
install_data('demo/berlin-tiergarten.geojson', install_dir: get_option('datadir') / 'vibeos-navi')

# ---- the app ----

# what Navi knows without GTK: paths, Valhalla's routes, the guidance along them, search, the position, the sun, and
# what Back does.
# A static library the app and the tests share.
core_deps = [dependency('gio-2.0', version: '>= 2.76'), dependency('gio-unix-2.0'), dependency('json-glib-1.0'),
             dependency('libsoup-3.0'),
             meson.get_compiler('c').find_library('m'), dependency('icu-i18n'), dependency('icu-uc')]
# times in the user's language: libvibeos's vibeos-locale (GLib and ICU only), which the app has from libvibeos and
# the tests, without GTK, build in
locale_inc = include_directories('../../libvibeos')
core = static_library('navi-core',
  'src/navi-geo.c', 'src/navi-route.c', 'src/navi-guidance.c', 'src/navi-mvt.c', 'src/navi-search.c',
  'src/navi-search-photon.c', 'src/navi-poi.c', 'src/navi-roadinfo.c', 'src/navi-cameras.c', 'src/navi-position.c', 'src/navi-sun.c',
  'src/navi-compass.c', 'src/navi-back.c', 'src/navi-awake.c', 'src/navi-inhibit.c',
  c_args: get_option('debug_privacy') ? ['-DNAVI_DEBUG'] : [],
  include_directories: locale_inc,
  dependencies: core_deps)
core_dep = declare_dependency(link_with: core, include_directories: include_directories('src'),
                              dependencies: core_deps)

# Location's switch (vibeos-location.h), which the position reads, as libvibeos has it: the app from libvibeos, the
# tests built in
location_c = '../../libvibeos/vibeos-location.c'
test('navi', executable('test-navi', 'tests/test-navi.c', '../../libvibeos/vibeos-locale.c', location_c,
                        dependencies: core_dep),
     env: ['G_TEST_SRCDIR=' + meson.current_source_dir() / 'tests', 'G_TEST_BUILDDIR=' + meson.current_build_dir(),
           'LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_TIME=', 'LC_MESSAGES='])

# what runs with a route and without, the window seen, hidden or closed: the real position against a GeoClue and a
# logind of the test's own, on a D-Bus of its own (GTestDBus: dbus-daemon); then Location off and going on, its switch
# in memory (tests/meson.build: the schema)
subdir('tests')
test('awake', executable('test-awake', 'tests/test-awake.c', '../../libvibeos/vibeos-locale.c', location_c,
                         include_directories: locale_inc, dependencies: core_dep),
     depends: location_schemas, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir() / 'tests'],
     timeout: 120)

# the compass as Navi reads it, without Navi's window: claims iio-sensor-proxy's compass, prints the heading for a few
# seconds and releases it (tests/navi-compass-probe.c)
executable('navi-compass-probe', 'tests/navi-compass-probe.c', dependencies: core_dep)

# the map's styles, day and night, made from the generator with the server's tile and glyph URLs
python = find_program('python3')
datadir = get_option('prefix') / get_option('datadir') / 'vibeos-navi'
styles = {}
foreach mode : ['day', 'night']
  styles += {mode: custom_target('style-' + mode, output: 'style-' + mode + '.json',
                                 input: 'style/navi-style.py',
                                 command: [python, '@INPUT@', mode, '@OUTPUT@', get_option('server')],
                                 install: true, install_dir: datadir)}
endforeach
# The two differ only in their layers' paint, so the map switches between them over the tiles it has
# (navi-style-paint.cpp): driving is on the night's map, by day too, and it stays readable there.
test('style-paint', executable('test-style-paint', 'tests/test-style-paint.cpp', 'src/navi-style-paint.cpp',
                               include_directories: include_directories('src'),
                               cpp_args: ['-isystem', stage / 'include'], dependencies: dependency('glib-2.0')),
     depends: [styles['day'], styles['night']], env: ['G_TEST_BUILDDIR=' + meson.current_build_dir()])
test('night-contrast', python,
     args: [files('tests/check-night-contrast.py'), styles['night'], meson.current_source_dir()])

# the app: the window and its panels over the map widget and the core
app_args = ['-DGETTEXT_PACKAGE="vibeos-navi"', '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
            '-DPKGDATADIR="@0@"'.format(datadir)]
if get_option('debug_privacy')
  app_args += '-DNAVI_DEBUG'
endif
# Navi speaks and listens through libvibeos-speech (../../speech), which Dictate, Vibe and the Dialer link too: Vibe's
# voices (Piper models run by ONNX Runtime, with espeak-ng's phonemes, and Russian's tiny-voca), the choice of a
# language's voice (dictate_voice_choose: Vibe's settings, then its voices), the search's microphone (Moonshine,
# Vosk and the voice activity detector, with the models and recognisers the language packages install) and the
# downloads of a language's voice or model with their dialogs. Navi hands in no conversation
# (dictate_download_set_talk), and asks only for a voice.
speech = dependency('vibeos-speech-1')
voice_sources = []
# Navi's own sources include GStreamer's headers (the voice and the panels' sounds), which the library's package does not name
voice_deps = [speech, dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0')]
app_args += ['-DHAVE_PIPER', '-DHAVE_DICTATION']
speech_data = meson.current_source_dir() / '..' / 'dictate' / 'data'
# a test's: TEXT spoken into a WAV file, for the microphone's test input (DICTATE_TEST_INPUT)
executable('navi-say', 'tests/navi-say.c',
           dependencies: [dependency('gio-2.0'), dependency('json-glib-1.0'), meson.get_compiler('c').find_library('m')] +
                         voice_deps,
           install: false)
# Navi's voice for a language is Vibe's (dictate_voice_choose): stand-in voices, the settings schema Vibe and
# Dictate share compiled here, on a memory backend
dictate_schemas = custom_target('dictate-schemas', input: speech_data / 'vibeos.Dictate.gschema.xml',
                                output: 'gschemas.compiled',
                                command: [find_program('glib-compile-schemas'), '--strict', '--targetdir=@OUTDIR@',
                                          speech_data])
test('voice-choice', executable('test-voice-choice', 'tests/test-voice-choice.c',
                                dependencies: [dependency('gio-2.0'), dependency('json-glib-1.0'),
                                               meson.get_compiler('c').find_library('m')] + voice_deps),
     depends: dictate_schemas,
     env: ['G_TEST_SRCDIR=' + meson.current_source_dir() / 'tests', 'G_TEST_BUILDDIR=' + meson.current_build_dir(),
           'GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()])
navi = executable('vibeos-navi', 'src/navi-main.c', 'src/navi-window.c', 'src/navi-alerts.c', 'src/navi-panels.c',
                  'src/navi-draw.c', 'src/navi-settings.c', 'src/navi-voice.c', 'src/navi-plan.c', voice_sources,
                  c_args: app_args,
                  dependencies: [core_dep, navi_map_dep, dependency('vibeos-1'), dependency('spongy-gtk-1'),
                                 dependency('librsvg-2.0')] +
                                voice_deps,
                  install_rpath: '$ORIGIN/../lib/vibeos-navi',
                  install: true)
# the launcher's entry, its name and comment translated from po/
i18n.merge_file(input: 'data/vibeos.Navi.desktop.in', output: 'vibeos.Navi.desktop', type: 'desktop', po_dir: 'po',
                install: true, install_dir: get_option('datadir') / 'applications')
subdir('po')
# D-Bus activation (DBusActivatable): the launcher opens Navi through it, and so does a tap on the planned drive's
# reminder when Navi is not running (its "app.planned-drive" action)
configure_file(input: 'data/vibeos.Navi.service.in', output: 'vibeos.Navi.service',
               configuration: configuration_data({'bindir': get_option('prefix') / get_option('bindir')}),
               install_dir: get_option('datadir') / 'dbus-1' / 'services')
install_data('data/vibeos.Navi.svg', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps')
# the points of interest's icons: Maki's (CC0), drawn on the markers by the app
install_subdir('data/poi', install_dir: datadir)
# the window closed as Recents closes it, in a drive, on the arrived screen and in the routes: Navi ends without a
# crash and with its settings saved. On a headless display of the test's own (weston or mutter), skipped without one;
# NAVI_TEST_WRAPPER runs a cross build (qemu-aarch64 -L ROOT)
test('close', find_program('tests/test-close.sh'), args: [navi, meson.current_source_dir() / 'data' / 'poi'],
     timeout: 900)
