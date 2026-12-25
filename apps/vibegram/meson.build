project('vibeos-vibegram', 'c', version: '0.2.5+7', meson_version: '>= 1.0', license: 'GPL-3.0-or-later',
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
# phone numbers as Telegram shows them (PhoneFormat's "+44 20 7946 0000"): libphonenumber through Evolution Data
# Server's EPhoneNumber, as the Phone app formats them; without it, the digits after a +
ebook = dependency('libebook-contacts-1.2', required: false)
config.set10('VG_HAVE_EPHONE', ebook.found())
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
# voice notes and videos: GStreamer's playbin; a video streamed as it downloads through an appsrc (vg-stream.c)
gst = dependency('gstreamer-1.0', version: '>= 1.22')
gst_app = dependency('gstreamer-app-1.0', version: '>= 1.22')
# what is read from a file before it is sent (vg-probe.c): a sound's length and tags (the discoverer)
gst_pbutils = dependency('gstreamer-pbutils-1.0', version: '>= 1.22')
gtk = dependency('gtk4', version: '>= 4.14')
m = cc.find_library('m')
dl = cc.find_library('dl', required: false)

# TDLib's JSON client on its thread, the model, the store of chats and users, a chat's messages, the local history,
# the lock and the pictures: what the tests link
core_deps = [glib, gio, json, sqlite, jpeg, webp, cairo, gtk, gst, gst_app, gst_pbutils, m, dl]
core = static_library('vibegram-core', 'src/vg-json.c', 'src/vg-model.c', 'src/vg-td.c', 'src/vg-store.c',
                      'src/vg-message-list.c', 'src/vg-history.c', 'src/vg-lock.c', 'src/vg-media.c',
                      'src/vg-text-size.c', 'src/vg-stream.c', 'src/vg-storage.c', 'src/vg-probe.c', 'src/vg-swipe.c',
                      config_h, include_directories: src, dependencies: core_deps)

# calls (src/call): Telegram's protocol 11.0.0, as its own clients speak it, on GStreamer's webrtcbin (YesMan's
# media, the owner's app): the signaling's SCTP and encryption (OpenSSL), the media, the session
gst_webrtc = dependency('gstreamer-webrtc-1.0', version: '>= 1.22')
gst_sdp = dependency('gstreamer-sdp-1.0', version: '>= 1.22')
# an ICE restart, which webrtcbin cannot make: libnice's own, under it
nice = dependency('nice', version: '>= 0.1.18')
libcrypto = dependency('libcrypto', version: '>= 3.0')
call_deps = [glib, gio, json, gtk, gst, gst_webrtc, gst_sdp, nice, libcrypto, m]
# the call manager on TDLib's call updates (one call at a time; busy, and on hold, during a phone call: the Phone's
# service or ModemManager)
call = static_library('vibegram-call', 'src/call/vg-call-crypt.c', 'src/call/vg-sctp.c',
                      'src/call/vg-call-signaling.c', 'src/call/vg-call-media.c', 'src/call/vg-call-session.c',
                      'src/call/vg-call-phone.c', 'src/call/vg-call-manager.c',
                      include_directories: src, dependencies: call_deps, c_args: ['-Wno-sign-compare'])

# the fake backend: TDLib's JSON interface over a world made up here (no account, no network), for the tests and
# the speed measurements: VIBEGRAM_FAKE=1. Installed beside TDLib, used only when asked for
fake = shared_library('vibegram-fake-tdjson', 'fake/vg-fake-td.c', dependencies: [glib, gio, json, cairo, webp, m],
                      name_prefix: 'lib', install: true, install_dir: privlibdir)

vibeos = dependency('vibeos-1')
spongy = dependency('spongy-gtk-1')
ui_deps = [core_deps, gst, vibeos, spongy, call_deps, ebook]
resources = [gnome.compile_resources('vibegram-resources', 'src/vibegram.gresource.xml', source_dir: ['src', 'data']),
             # the calls' own, apart from the app's: their stylesheet and glyphs
             gnome.compile_resources('vibegram-call-resources', 'src/call/vg-call.gresource.xml',
                                     source_dir: ['src', 'data'])]
ui_sources = ['src/vg-app.c', 'src/vg-window.c', 'src/vg-ui.c', 'src/vg-format.c', 'src/vg-draw.c',
              'src/vg-avatar.c', 'src/vg-chat-row.c', 'src/vg-chat-list-page.c', 'src/vg-bubble.c',
              'src/vg-message-view.c', 'src/vg-warm.c',
              'src/vg-chat-page.c', 'src/vg-voice.c', 'src/vg-login.c', 'src/vg-settings.c', 'src/vg-lock-page.c',
              'src/vg-player.c', 'src/vg-viewer.c', 'src/vg-about.c', 'src/vg-storage-page.c',
              'src/vg-notify.c', 'src/vg-frames.c', 'src/vg-attach.c', 'src/vg-files.c', 'src/vg-forward.c',
              'src/vg-chat-info.c', 'src/vg-main-tabs.c', 'src/qrcodegen/qrcodegen.c', config_h,
              # voice and round video messages recorded, as Telegram Android records them (D9)
              'src/vg-recorder.c', 'src/vg-record-ui.c',
              # a channel's sponsored message (D2)
              'src/vg-sponsored.c',
              # the archive's own screens (A1 §9)
              'src/vg-archive.c',
              # Contacts, New Message, New Group, New Channel and New Contact (D6)
              'src/vg-contact-row.c', 'src/vg-contacts.c',
              # the emoji keyboard under the input island
              'src/vg-emoji-panel.c',
              # Settings' Devices (SessionsActivity)
              'src/vg-sessions.c', 'src/vg-profile.c',
              # Settings' Chat Folders (FiltersSetupActivity, FilterCreateActivity, UsersSelectActivity)
              'src/vg-folders.c',
              # the calls on screen, as Telegram Android's: the window, its moving gradient and its buttons; the
              # ringing (the phone's ringtones, vibeos-sounds as the Phone has it), the notifications and the chat
              # header's Call
              'src/call/vg-calls.c', 'src/call/vg-call-ui.c', 'src/call/vg-call-window.c', 'src/call/vg-call-button.c',
              'src/call/vg-call-background.c', 'src/call/vg-call-ringer.c', '../../sounds/lib/vibeos-sounds.c']
subdir('tg')  # Telegram Android's design: its colours, icons, Lotties and widgets (tg/README)
sounds_inc = include_directories('../../sounds/lib')
ui = static_library('vibegram-ui', ui_sources, include_directories: [src, sounds_inc], link_with: [core, call],
                    dependencies: ui_deps, c_args: ['-Wno-sign-compare'])
# the resources in each program, not the library: a static library's resource object would be left out of the link
app = executable('vibeos-vibegram', 'src/vg-main.c', resources, config_h, link_with: [ui, core, call],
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
# the call screen's: not in the app list, over the lock screen (vg-call-window.h)
i18n.merge_file(input: 'data/vibeos.VibeGram.Call.desktop.in', output: 'vibeos.VibeGram.Call.desktop',
                type: 'desktop', po_dir: 'po', install: true, install_dir: datadir / 'applications')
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
# the chat list's sideways swipe between folders: the shell's edge zones, the direction taken past the slop and kept,
# the pages following the finger, the snap past a third or on a fling
test('swipe', executable('test-swipe', 'tests/test-swipe.c', include_directories: src, link_with: core,
                         dependencies: core_deps), env: test_env)
# the pictures: JPEG, WebP and PNG decoded at a size, off the main thread
test('media', executable('test-media', 'tests/test-media.c', include_directories: src, link_with: core,
                         dependencies: core_deps), env: test_env)
# Settings > Text size: its key, its steps and the sizes they make
test('text-size', executable('test-text-size', 'tests/test-text-size.c', include_directories: src, link_with: core,
                             dependencies: core_deps), env: test_env, depends: schemas)

# calls: the SCTP of the signaling against itself over a lossy pipe and against usrsctp (GStreamer's sctpenc and
# sctpdec, as libwebrtc's dcsctp would answer it), CRC32c's vectors
test('call-sctp', executable('test-call-sctp', 'tests/test-call-sctp.c', include_directories: src, link_with: call,
                             dependencies: [call_deps, gst_app]), env: test_env, timeout: 120)
# the signaling: tgcalls' encryption byte for byte, the counters' window, gzip, the fast path's envelopes, the
# server's options, two channels over a lossy pipe
test('call-signaling', executable('test-call-signaling', 'tests/test-call-signaling.c', include_directories: src,
                                  link_with: call, dependencies: call_deps), env: test_env, timeout: 120)
# two calls in one process, a caller and a callee, on test media and a headless weston: the voice both ways, mute,
# cameras mid-call and from the start, crossing offers, an ICE restart, a slow pipe; the answer to a libwebrtc offer
test_call_media = executable('test-call-media', 'tests/test-call-media.c', include_directories: src,
                             link_with: call, dependencies: call_deps)
test('call-media', find_program('tests/run-ui.sh'), args: [test_call_media, 'call', '720', '1520'], env: test_env,
     timeout: 600, is_parallel: false)
# the phone's own calls as the Phone's service tells them, on a bus of the test's own: ringing, up, ended, the
# service gone and back
test('call-phone', executable('test-call-phone', 'tests/test-call-phone.c', include_directories: src,
                              link_with: call, dependencies: call_deps), env: test_env, timeout: 60)
# the call manager against a made-up TDLib and its servers, three accounts, the calls connected on test media:
# placed, answered, declined, missed, timed out; a second caller and phone calls turned away, a phone call's hold;
# signaling before the callee is ready; TDLib's errors, a call from before a restart, a far end with no 11.0.0
test_call_manager = executable('test-call-manager', 'tests/test-call-manager.c', include_directories: src,
                               link_with: call, dependencies: call_deps)
test('call-manager', find_program('tests/run-ui.sh'), args: [test_call_manager, 'call', '720', '1520'],
     env: test_env, timeout: 300, is_parallel: false)
# without GStreamer's WebRTC parts (gstreamer1.0-plugins-bad, a Recommends, not installed): calls off with a note,
# a call placed refused with it, a call that comes declined as a missed call, nothing failing (no display needed)
test_call_nowebrtc = executable('test-call-nowebrtc', 'tests/test-call-nowebrtc.c', include_directories: src,
                                link_with: call, dependencies: call_deps)
test('call-no-webrtc', test_call_nowebrtc, env: test_env, timeout: 60)
# the call screen over the same made-up TDLib, a call between two of its accounts: ringing both ways, answered, the
# buttons, the far end's notes, a phone call's hold, the key's emojis, a video call's pictures, declined, ended;
# VIBEGRAM_TEST_SHOTS=DIR keeps a picture of each
test_call_window = executable('test-call-window', 'tests/test-call-window.c', resources, include_directories: src,
                              link_with: [ui, core, call], dependencies: ui_deps)
test('call-window', find_program('tests/run-ui.sh'), args: [test_call_window, 'call', '720', '1520'],
     env: test_env, timeout: 300, is_parallel: false)

# the app on a headless weston (a phone and a tablet, upright and on their sides) on the fake backend: signing in,
# the chat list, a chat, the settings, the lock; VIBEGRAM_TEST_SHOTS=DIR keeps a picture of each screen
test_ui = executable('test-ui', 'tests/test-ui.c', resources, include_directories: src, link_with: [ui, core, call],
                     dependencies: ui_deps)
foreach size : [['phone', '720', '1520'], ['phone-sideways', '1520', '720'], ['tablet', '1600', '2560'],
                ['tablet-sideways', '2560', '1600']]
  test('ui-' + size[0], find_program('tests/run-ui.sh'), args: [test_ui, size[0], size[1], size[2]],
       env: test_env + ['VIBEGRAM_TEST_SAMPLES=' + meson.current_build_dir() / 'test-samples'],
       depends: [schemas, fake], timeout: 600, is_parallel: false)
endforeach
# Settings > Storage and Automatic download on the fake backend (the same headless weston): the keys as
# optimizeStorage's parameters, the defaults, the fake's runs and Clear cache, and what scrolling a busy channel
# downloads (previews only); on Wi-Fi (VIBEGRAM_METERED=0)
test_storage = executable('test-storage', 'tests/test-storage.c', resources, include_directories: src,
                          link_with: [ui, core, call], dependencies: ui_deps)
test('storage', find_program('tests/run-ui.sh'), args: [test_storage, 'storage', '720', '1520'],
     env: test_env + ['VIBEGRAM_METERED=0'], depends: [schemas, fake], timeout: 300, is_parallel: false)
# the paperclip on the fake backend (the same headless weston, the samples uploaded at 150 kB/s): the gallery of the
# device's photos and videos, an album with a caption, a video, a sound and a file sent, an upload's progress, one
# cancelled, one failed and sent again, and one over Telegram's limit refused
test_attach = executable('test-attach', 'tests/test-attach.c', resources, include_directories: src,
                         link_with: [ui, core, call], dependencies: ui_deps)
test('attach', find_program('tests/run-ui.sh'), args: [test_attach, 'attach', '720', '1520'],
     env: test_env + ['VIBEGRAM_TEST_SAMPLES=' + meson.current_build_dir() / 'test-samples'],
     depends: [schemas, fake], timeout: 300, is_parallel: false)
# files received on the fake backend (its media chat's four, downloaded at 150 kB/s): their type icons, a download
# paused, resumed and cancelled, saved to Downloads and as a path, one saved before it had come, one forwarded, two
# sent at once; then the app again, with a download that goes on by itself and a paused one that stays so
test_files = executable('test-files', 'tests/test-files.c', resources, include_directories: src,
                        link_with: [ui, core, call], dependencies: ui_deps)
test('files', find_program('tests/run-ui.sh'), args: [test_files, 'files', '720', '1520'],
     env: test_env + ['VIBEGRAM_TEST_SAMPLES=' + meson.current_build_dir() / 'test-samples'],
     depends: [schemas, fake], timeout: 300, is_parallel: false)
# the folders swiped on the fake backend (All chats, People, Channels): along the list, from the edges, short, held
# halfway (the line under the tabs halfway), past a third, flung, past the last, flung back, a tab tapped, and with
# Reduce animations on
test_folders = executable('test-folders', 'tests/test-folders.c', resources, include_directories: src,
                          link_with: [ui, core, call], dependencies: ui_deps)
test('folders', find_program('tests/run-ui.sh'), args: [test_folders, 'folders', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# Chat Folders on the fake backend: Settings' row, the list with its recommended folders, one added, a new folder
# made from the picker's chat types and chats (its name filled in), the tabs over the chat list following, one
# edited (renamed, a chat taken off after its alert, the discard alert), one deleted from its menu
test_chat_folders = executable('test-chat-folders', 'tests/test-chat-folders.c', resources, include_directories: src,
                               link_with: [ui, core, call], dependencies: ui_deps)
test('chat-folders', find_program('tests/run-ui.sh'), args: [test_chat_folders, 'chat-folders', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# a chat's info from its header, on the fake backend: a channel's (muted and not, its shared photos, files and links
# page by page, one full screen, its link copied, left and joined), two groups' and a private chat's
test_info = executable('test-info', 'tests/test-info.c', resources, include_directories: src,
                       link_with: [ui, core, call], dependencies: ui_deps)
test('info', find_program('tests/run-ui.sh'), args: [test_info, 'info', '720', '1520'],
     env: test_env + ['VIBEGRAM_TEST_SAMPLES=' + meson.current_build_dir() / 'test-samples'],
     depends: [schemas, fake], timeout: 300, is_parallel: false)
# voice and round video messages recorded on the fake backend, the microphone and the camera GStreamer's test
# sources: the waveform packed as TDLib's, a voice message held and sent, one too short, one cancelled, one locked
# and sent from the circle, and a round video when GStreamer here has the encoders
test_record = executable('test-record', 'tests/test-record.c', resources, include_directories: src,
                         link_with: [ui, core, call], dependencies: ui_deps)
test('record', find_program('tests/run-ui.sh'), args: [test_record, 'record', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# a channel's sponsored message on the fake backend: shown under the newest post and seen, its menu, About These Ads,
# reported with the reason TDLib asks for, and pressed (the click reported, its t.me link opened as a chat)
test_sponsored = executable('test-sponsored', 'tests/test-sponsored.c', resources, include_directories: src,
                            link_with: [ui, core, call], dependencies: ui_deps)
test('sponsored', find_program('tests/run-ui.sh'), args: [test_sponsored, 'sponsored', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# the chat's date pills on the fake backend: formatDateChat's text (no "Today"), the floating date while scrolling and
# gone once still
test_dates = executable('test-dates', 'tests/test-dates.c', resources, include_directories: src,
                        link_with: [ui, core, call], dependencies: ui_deps)
test('dates', find_program('tests/run-ui.sh'), args: [test_dates, 'dates', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# the emoji panel on the fake backend: the island's emoji button opens it in the keyboard's place, a tap puts an
# emoji in the field and in the recents, the tabs scroll to their categories, the backspace deletes, back closes it
test_emoji = executable('test-emoji', 'tests/test-emoji.c', resources, include_directories: src,
                        link_with: [ui, core, call], dependencies: ui_deps)
test('emoji', find_program('tests/run-ui.sh'), args: [test_emoji, 'emoji', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# emoji in a chat as Telegram's on the fake backend's emoji chat: emoji alone big without a bubble (one, three),
# with words in one; an animated emoji's sticker downloaded and played, again on a tap, its stand-in while it does not
# come; a dice and a game as text
test_big_emoji = executable('test-big-emoji', 'tests/test-big-emoji.c', resources, include_directories: src,
                            link_with: [ui, core, call], dependencies: ui_deps)
test('big-emoji', find_program('tests/run-ui.sh'), args: [test_big_emoji, 'big-emoji', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# the archive's own screens on the fake backend: How does it work? on the first opening, the archive's ⋮, Archive
# Settings as TDLib keeps them
test_archive = executable('test-archive', 'tests/test-archive.c', resources, include_directories: src,
                          link_with: [ui, core, call], dependencies: ui_deps)
test('archive', find_program('tests/run-ui.sh'), args: [test_archive, 'archive', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# a chat's own swipe to the left (the setting's action) on the fake backend: Change Folder's rows stay, Archive with
# Undo, Pin and Mute back in place, too short nothing, Unarchive in the archive
test_row_swipe = executable('test-row-swipe', 'tests/test-row-swipe.c', resources, include_directories: src,
                            link_with: [ui, core, call], dependencies: ui_deps)
test('row-swipe', find_program('tests/run-ui.sh'), args: [test_row_swipe, 'row-swipe', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# the people screens (D6): New Message from the chat list's button (by last seen, by name), a contact's chat; New
# Group (chosen, searched, named, made); New Channel; the ⋮ menu's Contacts; the Contacts tab's search and New Contact
test_contacts = executable('test-contacts', 'tests/test-contacts.c', resources, include_directories: src,
                           link_with: [ui, core, call], dependencies: ui_deps)
test('contacts', find_program('tests/run-ui.sh'), args: [test_contacts, 'contacts', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# Settings as Telegram Android's on the fake backend: the tab's account block and rows, its bar's title once
# scrolled, Account's name sent, Chat Settings' choices, the other pages, and Devices (one session terminated, then
# all the others, the inactive time changed)
test_settings = executable('test-settings', 'tests/test-settings.c', resources, include_directories: src,
                           link_with: [ui, core, call], dependencies: ui_deps)
test('settings', find_program('tests/run-ui.sh'), args: [test_settings, 'settings', '720', '1520'],
     env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
# the Profile tab as Telegram's own profile on the fake backend, upright and sideways: the header, the rows and their
# menus, a bio from Edit Info, the header folding and settling where the list can scroll, Settings from the action row
test_profile = executable('test-profile', 'tests/test-profile.c', resources, include_directories: src,
                          link_with: [ui, core, call], dependencies: ui_deps)
foreach size : [['profile', '720', '1520'], ['profile-sideways', '1520', '720']]
  test(size[0], find_program('tests/run-ui.sh'), args: [test_profile, size[0], size[1], size[2]],
       env: test_env, depends: [schemas, fake], timeout: 300, is_parallel: false)
endforeach
# Telegram Android's design (tg/README): its colours, motion curves, icons and Lotties, and its tab bar drawn on a
# headless weston, beside the reference pictures tg/tools/ref-render.py makes
subdir('tg/tests')
