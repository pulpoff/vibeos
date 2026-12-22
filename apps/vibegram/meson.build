project('vibeos-vibegram', 'c', version: '0.1', meson_version: '>= 1.0', license: 'GPL-3.0-or-later',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-vibegram"', '-DG_LOG_DOMAIN="vibeos-vibegram"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

fs = import('fs')
gnome = import('gnome')
i18n = import('i18n')
cc = meson.get_compiler('c')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
# private: TDLib and the fake backend, in /usr/lib/vibeos-vibegram whatever the libdir (one architecture's)
privlibdir = get_option('prefix') / 'lib' / 'vibeos-vibegram'
src = include_directories('src')

# ---- the build's settings: TDLib's version, where the app loads it from, and the API key ----

tdlib_version = ''
foreach line : fs.read('tdlib/VERSION').split('\n')
  if line.startswith('TD_VERSION=')
    tdlib_version = line.split('=')[1].strip()
  endif
endforeach
tdjson = get_option('tdjson')
if tdjson == ''
  tdjson = privlibdir / 'libtdjson.so.' + tdlib_version
endif

# the owner's api_id and api_hash: read here, from a file git ignores (meson_options.txt), into vg-config.h. None:
# the app builds, its sign-in page says it has no key, and only the fake backend works
credentials = get_option('credentials')
if credentials == ''
  credentials = meson.current_source_dir() / 'api-credentials.ini'
endif
api_id = '0'
api_hash = ''
if fs.is_file(credentials)
  foreach line : fs.read(credentials).split('\n')
    line = line.strip()
    if line.startswith('id=')
      api_id = line.substring(3).strip()
    elif line.startswith('hash=')
      api_hash = line.substring(5).strip()
    endif
  endforeach
  if api_id == '0' or api_id == '' or api_hash.to_lower() != api_hash or api_hash.split(' ').length() != 1 or api_hash.strip() == '' or api_hash.contains('"')
    error(credentials + ': it needs id= (the api_id, a number) and hash= (the api_hash, 32 hexadecimal digits) in its [api] section')
  endif
  api_id.to_int()  # a number, or meson stops here
  message('VibeGram: the API key from ' + credentials)
else
  warning('VibeGram: no API key (' + credentials + ' is missing): the app is built, but it cannot sign in. ' +
          'Put the api_id and api_hash from my.telegram.org in it (meson_options.txt shows how), or give ' +
          '-Dcredentials=FILE. Only the fake backend (VIBEGRAM_FAKE=1) works without it.')
endif
config = configuration_data()
config.set('VG_API_ID', api_id)
config.set_quoted('VG_API_HASH', api_hash)
config.set_quoted('VG_TDJSON_PATH', tdjson)
config.set_quoted('VG_FAKE_TDJSON_PATH', privlibdir / 'libvibegram-fake-tdjson.so')
config.set_quoted('VG_TDLIB_VERSION', tdlib_version)
config.set_quoted('VG_VERSION', meson.project_version())
# vg-warm asks the Vulkan loader GTK has loaded (dlopen, no link) whether its devices are all the CPU's
config.set10('VG_HAVE_VULKAN', cc.has_header('vulkan/vulkan_core.h'))
config_h = configure_file(output: 'vg-config.h', configuration: config)

# ---- the libraries ----

glib = dependency('glib-2.0', version: '>= 2.76')
gio = dependency('gio-2.0')
json = dependency('json-glib-1.0')
# the local history of deleted and edited messages: SQLite
sqlite = dependency('sqlite3')
# pictures, decoded on worker threads at the size shown: libjpeg (scaled in its DCT), libwebp (scaled as it
# decodes), cairo's PNG; no gdk-pixbuf or glycin loaders
jpeg = dependency('libjpeg')
webp = dependency('libwebp')
cairo = dependency('cairo')
# voice notes: GStreamer's playbin
gst = dependency('gstreamer-1.0', version: '>= 1.22')
gtk = dependency('gtk4', version: '>= 4.14')
m = cc.find_library('m')
dl = cc.find_library('dl', required: false)

# TDLib's JSON client on its thread, the model, the store of chats and users, a chat's messages, the local history,
# the lock and the pictures: what the tests link
core_deps = [glib, gio, json, sqlite, jpeg, webp, cairo, gtk, m, dl]
core = static_library('vibegram-core', 'src/vg-json.c', 'src/vg-model.c', 'src/vg-td.c', 'src/vg-store.c',
                      'src/vg-message-list.c', 'src/vg-history.c', 'src/vg-lock.c', 'src/vg-media.c',
                      'src/vg-text-size.c',
                      config_h, include_directories: src, dependencies: core_deps)

# the fake backend: TDLib's JSON interface over a world made up here (no account, no network), for the tests and
# the speed measurements: VIBEGRAM_FAKE=1. Installed beside TDLib, used only when asked for
fake = shared_library('vibegram-fake-tdjson', 'fake/vg-fake-td.c', dependencies: [glib, gio, json, cairo, webp, m],
                      name_prefix: 'lib', install: true, install_dir: privlibdir)

vibeos = dependency('vibeos-1')
spongy = dependency('spongy-gtk-1')
ui_deps = [core_deps, gst, vibeos, spongy]
resources = gnome.compile_resources('vibegram-resources', 'src/vibegram.gresource.xml', source_dir: ['src', 'data'])
ui_sources = ['src/vg-app.c', 'src/vg-window.c', 'src/vg-ui.c', 'src/vg-format.c', 'src/vg-draw.c',
              'src/vg-avatar.c', 'src/vg-chat-row.c', 'src/vg-chat-list-page.c', 'src/vg-bubble.c',
              'src/vg-message-view.c', 'src/vg-warm.c',
              'src/vg-chat-page.c', 'src/vg-voice.c', 'src/vg-login.c', 'src/vg-settings.c', 'src/vg-lock-page.c',
              'src/vg-notify.c', 'src/vg-frames.c', 'src/qrcodegen/qrcodegen.c', config_h]
ui = static_library('vibegram-ui', ui_sources, include_directories: src, link_with: core, dependencies: ui_deps,
                    c_args: ['-Wno-sign-compare'])
# the resources in each program, not the library: a static library's resource object would be left out of the link
app = executable('vibeos-vibegram', 'src/vg-main.c', resources, config_h, link_with: [ui, core],
                 include_directories: src, dependencies: ui_deps, install: true)

# ---- TDLib itself, from tdlib/build.sh's out/ARCH: -Dtdlib_dir=DIR installs it and its licence ----

if get_option('tdlib_dir') != ''
  install_data(get_option('tdlib_dir') / 'libtdjson.so.' + tdlib_version,
               get_option('tdlib_dir') / 'LICENSE_1_0.txt', install_dir: privlibdir)
endif

# ---- the data ----

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.VibeGram.service.in', output: 'vibeos.VibeGram.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.VibeGram.desktop.in', output: 'vibeos.VibeGram.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.VibeGram.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('data/vibeos.VibeGram.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)
# the schema for the tests and for running from the build directory (GSETTINGS_SCHEMA_DIR=<build>)
schemas = custom_target('gschemas.compiled', output: 'gschemas.compiled', input: 'data/vibeos.VibeGram.gschema.xml',
                        command: [find_program('glib-compile-schemas'), '--strict', '--targetdir',
                                  meson.current_build_dir(), meson.current_source_dir() / 'data'],
                        build_by_default: true)

subdir('po')

# ---- the tests ----

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_MESSAGES=', 'TZ=Europe/Berlin',
            'GSETTINGS_BACKEND=memory', 'GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(),
            'VIBEGRAM_TDJSON=' + fake.full_path()]
# TDLib's JSON as VibeGram reads it: entities in UTF-16 to UTF-8, int64 strings, messages, chats, events
test('json', executable('test-json', 'tests/test-json.c', include_directories: src, link_with: core,
                        dependencies: core_deps), env: test_env)
# the stores on the fake backend: the chat lists in order, a chat's messages in runs, their days and series
test('stores', executable('test-stores', 'tests/test-stores.c', include_directories: src, link_with: core,
                          dependencies: core_deps), env: test_env, depends: fake)
# the local history: what TDLib deletes and edits, kept, read back and cleared
test('history', executable('test-history', 'tests/test-history.c', include_directories: src, link_with: core,
                           dependencies: core_deps), env: test_env)
# the lock: the PIN's hash, wrong tries and the wait after five, locked chats
test('lock', executable('test-lock', 'tests/test-lock.c', include_directories: src, link_with: core,
                        dependencies: core_deps), env: test_env)
# the pictures: JPEG, WebP and PNG decoded at a size, off the main thread
test('media', executable('test-media', 'tests/test-media.c', include_directories: src, link_with: core,
                         dependencies: core_deps), env: test_env)
# Settings > Text size: its key, its steps and the sizes they make
test('text-size', executable('test-text-size', 'tests/test-text-size.c', include_directories: src, link_with: core,
                             dependencies: core_deps), env: test_env, depends: schemas)

# the app on a headless weston (a phone and a tablet, upright and on their sides) on the fake backend: signing in,
# the chat list, a chat, the settings, the lock; VIBEGRAM_TEST_SHOTS=DIR keeps a picture of each screen
test_ui = executable('test-ui', 'tests/test-ui.c', resources, include_directories: src, link_with: [ui, core],
                     dependencies: ui_deps)
foreach size : [['phone', '720', '1520'], ['phone-sideways', '1520', '720'], ['tablet', '1600', '2560'],
                ['tablet-sideways', '2560', '1600']]
  test('ui-' + size[0], find_program('tests/run-ui.sh'), args: [test_ui, size[0], size[1], size[2]],
       env: test_env, depends: [schemas, fake], timeout: 600, is_parallel: false)
endforeach
