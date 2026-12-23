# libvibeos-speech: speech to text and text to speech for the phone's apps, on GStreamer and ONNX Runtime. Dictate,
# Vibe, Navi and the Dialer link it instead of each building the same sources in:
#   hearing   the microphone through GStreamer, the recognisers (Moonshine's and Vosk's libraries, loaded at run
#             time from the language packages), the voice activity detector that ends a turn, and DictateInput,
#             a microphone button's speech to text for any app (dictate-input.h)
#   speaking  the voices (Piper and Kokoro with espeak-ng's phonemes, Russian's tiny-voca with its own front end)
#   models    where a language's model and voice are, every one known for it and the user's choice among them, and
#             their downloads with the dialogs that offer them
# The names keep the dictate_ prefix they had when the code was Dictate's. Its own project, like the apps that use it:
# build and install libvibeos first.
project('libvibeos-speech', 'c', version: '0.1.0', license: 'LGPL-2.1-or-later AND Apache-2.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')
# the library's own strings, in their gettext domain (dictate-i18n.c binds it), and where the recognisers' libraries
# are installed (vibeos-dictate-moonshine and -vosk): they are loaded from there first, as Dictate did
add_project_arguments('-DGETTEXT_PACKAGE="vibeos-speech-1"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DLIBRARY_DIR="@0@"'.format(get_option('prefix') / 'lib' / 'vibeos-dictate'), language: 'c')

cc = meson.get_compiler('c')
gnome = import('gnome')
i18n = import('i18n')

# the voices and the voice activity detector are linked, not loaded: they are the library's own, not a language
# package's
onnxruntime = dependency('libonnxruntime', required: false)
if not onnxruntime.found()
  onnxruntime = cc.find_library('onnxruntime')
endif
libm = cc.find_library('m')
libdl = cc.find_library('dl')
gtk4 = dependency('gtk4', version: '>= 4.14')
vibeos = dependency('vibeos-1')
gio = dependency('gio-2.0')
# a language's model and voice downloaded (dictate-download.c): libsoup for the files, libarchive for Vosk's zips
download_deps = [dependency('glib-2.0'), gio, dependency('libsoup-3.0'), dependency('libarchive')]

headers = files(
  'src/dictate-catalogue.h',
  'src/dictate-download-dialog.h',
  'src/dictate-download.h',
  'src/dictate-engine.h',
  'src/dictate-gst.h',
  'src/dictate-input.h',
  'src/dictate-models.h',
  'src/dictate-package.h',
  'src/dictate-phonemes.h',
  'src/dictate-pk.h',
  'src/dictate-recogniser.h',
  'src/dictate-ru.h',
  'src/dictate-vad.h',
  'src/dictate-voice-find.h',
  'src/dictate-voice.h',
)
sources = files(
  'src/dictate-catalogue.c',
  'src/dictate-download-dialog.c',
  'src/dictate-download.c',
  'src/dictate-engine.c',
  'src/dictate-gigaam.c',
  'src/dictate-gst.c',
  'src/dictate-i18n.c',
  'src/dictate-input.c',
  'src/dictate-models.c',
  'src/dictate-moonshine.c',
  'src/dictate-package.c',
  'src/dictate-phonemes.c',
  'src/dictate-pk.c',
  'src/dictate-release.c',
  'src/dictate-ru-g2p.c',
  'src/dictate-ru-normalize.c',
  'src/dictate-ru-numbers.c',
  'src/dictate-ru-stress.c',
  'src/dictate-ru-tables.c',
  'src/dictate-ru-text.c',
  'src/dictate-ru.c',
  'src/dictate-vad.c',
  'src/dictate-voice-find.c',
  'src/dictate-voice.c',
  'src/dictate-vosk.c',
)
# the dialogs' stylesheet, which the library loads by itself the first time it shows one
resources = gnome.compile_resources('speech-resources', 'data/speech.gresource.xml', source_dir: 'data',
                                    c_name: 'speech')

speech_lib = shared_library('vibeos-speech-1', sources, resources,
  include_directories: include_directories('src'),
  dependencies: [gtk4, vibeos, dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'),
                 dependency('json-glib-1.0'), dependency('espeak-ng'), onnxruntime, libm, libdl] + download_deps,
  version: '0.1.0',
  install: true)
speech_dep = declare_dependency(link_with: speech_lib, include_directories: include_directories('src'),
                                dependencies: [gtk4, vibeos, gio])
install_headers(headers, subdir: 'vibeos-speech-1')
import('pkgconfig').generate(speech_lib, name: 'vibeos-speech-1', subdirs: 'vibeos-speech-1',
  requires: ['gtk4', 'vibeos-1', 'gio-2.0'],
  description: 'Speech to text and text to speech for the phone\'s apps')

# what a download unpacks and removes (archives made by the test, nothing fetched), and the table of packs
test('download', executable('test-download', 'tests/test-download.c', 'src/dictate-download.c',
                            'src/dictate-voice-find.c', include_directories: 'src', c_args: '-DGETTEXT_PACKAGE="vibeos-speech-1"',
                            dependencies: download_deps))
# the models and voices known for a language, on the phone or not, and the user's choice among them as everything that
# hears or speaks follows it: stand-ins in the test's own data directories, and the settings schema the library reads
# (vibeos.Dictate, Dictate's and Vibe's) compiled here, on a memory backend
choice_schemas = custom_target('choice-schemas', input: '../apps/dictate/data/vibeos.Dictate.gschema.xml',
                               output: 'gschemas.compiled', build_by_default: true,
                               command: [find_program('glib-compile-schemas'), '--strict', '--targetdir=@OUTDIR@',
                                         meson.current_source_dir() / '../apps/dictate/data'])
test('catalogue', executable('test-catalogue', 'tests/test-catalogue.c', dependencies: speech_dep),
     depends: choice_schemas, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory'])
# GigaAM's recogniser without a model: its frontends (GigaAM's and NeMo's, for Parakeet) against golden values, the
# configurations it refuses, its CTC head's tokens and pieces; a whole utterance only where GIGAAM_TEST_MODEL,
# GIGAAM_TEST_WAV and GIGAAM_TEST_TEXT name one (tests/test-gigaam.c)
test('gigaam', executable('test-gigaam', 'tests/test-gigaam.c', 'src/dictate-vad.c', include_directories: 'src',
                          dependencies: [dependency('glib-2.0'), gio, dependency('json-glib-1.0'), onnxruntime,
                                         libm, libdl]))
# a language's packs fetched for real, as the app fetches them (not run by meson test: it needs the network)
executable('download-try', 'tests/download-try.c', 'src/dictate-download.c', 'src/dictate-models.c',
           'src/dictate-pk.c', 'src/dictate-package.c',
           include_directories: 'src', dependencies: download_deps)

# the translations, and their checks
subdir('po')
