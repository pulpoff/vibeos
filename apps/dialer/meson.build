project('vibeos-dialer', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-dialer"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
gio = dependency('gio-unix-2.0', version: '>= 2.76')
ebook = dependency('libebook-1.2')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')

# numbers, the call log and the contacts: shared by the service, the app and the tests
common = static_library('common', 'src/phone-number.c', 'src/call-log.c', 'src/contacts.c', 'src/blocked-numbers.c',
                        'src/call-recording.c', 'src/mmi.c', dependencies: [gio, ebook, dependency('sqlite3')])

# what the sound card's UCM says about recording a call: the app's Settings and the service
alsa = dependency('alsa')
call_audio_ucm = static_library('call-audio-ucm', 'src/call-audio-ucm.c', dependencies: [gio, alsa])
# the speaker where the sound card has it in a Voice Call profile of its own
pulse = dependency('libpulse-mainloop-glib')
call_speaker = static_library('call-speaker', 'src/call-speaker.c', dependencies: [gio, pulse])
# where the call's sound goes: a Bluetooth or wired headset, or the earpiece (the shell's screen-off at the ear)
call_route = static_library('call-route', 'src/call-route.c', dependencies: [gio, pulse])

# the phone's ringtones (vibeos-sounds, sounds/lib in the source): the ringer and the ringtone picker
sounds_inc = include_directories('../../sounds/lib')
sounds = static_library('sounds', '../../sounds/lib/vibeos-sounds.c', include_directories: sounds_inc,
                        dependencies: gio)

# the service: the calls with the app closed, ringing, the call log, the notifications
executable('vibeos-dialer-calls', 'src/calls-service.c', 'src/calls.c', 'src/modem.c', 'src/ringer.c',
           'src/call-notifications.c', 'src/notifier.c', 'src/phone.c', 'src/call-recorder.c', 'src/gst-start.c',
           'src/call-tones.c', 'src/ussd.c', link_with: [common, call_audio_ucm, call_speaker, call_route, sounds],
           include_directories: sounds_inc, install: true,
           dependencies: [gio, ebook, m, dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'), pulse])

# the app: its tabs and dialpad, and the in-call screen (vibeos-dialer --incall)
gtk = dependency('gtk4', version: '>= 4.14')
resources = gnome.compile_resources('dialer-resources', 'src/dialer.gresource.xml', source_dir: ['src', 'data'])
executable('vibeos-dialer', 'src/dialer-main.c', 'src/dialer-window.c', 'src/dialpad-sheet.c', 'src/dialpad.c',
           'src/search-bar.c', 'src/search-page.c', 'src/nav-bar.c', 'src/favorites-page.c', 'src/recents-page.c',
           'src/contacts-page.c', 'src/contacts-app.c', 'src/app-action.c', 'src/call-history.c',
           'src/call-details.c', 'src/call-stats.c', 'src/dialer-settings.c', 'src/popup-menu.c', 'src/empty-view.c',
           'src/call-dates.c', 'src/text.c', 'src/incall-window.c', 'src/incall-view.c', 'src/incall-button.c',
           'src/incall-buttons.c',
           'src/answer-view.c', 'src/answer-taps.c', 'src/avatar.c', 'src/caller.c', 'src/calls-client.c', 'src/phone.c',
           'src/recording-player.c', 'src/ussd-dialog.c', resources,
           link_with: [common, call_audio_ucm, sounds], include_directories: sounds_inc, install: true,
           dependencies: [gio, ebook, m, gtk, dependency('vibeos-1'), dependency('spongy-gtk-1'),
                          dependency('gstreamer-1.0'),
                          # the search's microphone: speech to text as Dictate, Vibe and Navi do it
                          dependency('vibeos-speech-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos-dialer-calls.service.in', output: 'vibeos-dialer-calls.service',
               configuration: unit, install_dir: get_option('prefix') / 'lib/systemd/user')
configure_file(input: 'data/vibeos.Dialer.Calls.service.in', output: 'vibeos.Dialer.Calls.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
configure_file(input: 'data/vibeos.Dialer.service.in', output: 'vibeos.Dialer.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
foreach desktop : ['vibeos.Dialer.desktop', 'vibeos.Dialer.InCall.desktop']
  i18n.merge_file(input: 'data' / desktop + '.in', output: desktop, type: 'desktop', po_dir: 'po', install: true,
                  install_dir: datadir / 'applications')
endforeach
install_data('data/vibeos.Dialer.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('data/vibeos.Dialer.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
# "This call is now being recorded" in each of VibeOS's languages (data/sounds/make-sounds.sh: how they were made)
announcements = []
foreach lang : ['de', 'en', 'es', 'fr', 'it', 'nl', 'ru']
  announcements += 'data/sounds/call-recording-' + lang + '.opus'
endforeach
install_data(announcements, install_dir: datadir / 'vibeos-dialer/sounds')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

# in English: the tests compare the English texts
test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_TIME=', 'LC_MESSAGES=']

foreach name : ['call-log', 'phone-number', 'blocked-numbers', 'mmi']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', link_with: common,
                        dependencies: [gio, ebook, dependency('sqlite3')]),
       env: test_env)
endforeach

# the in-call screen's start: by the client's "ready", the calls the service has are known (a bus of the test's own)
test('calls-client', executable('test-calls-client', 'tests/test-calls-client.c', 'src/calls-client.c',
                                link_with: common, dependencies: [gio, ebook, dependency('sqlite3')]),
     env: test_env)

# the settings' defaults, from the schema compiled into the build directory
test_schemas = custom_target('test-schemas', input: 'data/vibeos.Dialer.gschema.xml', output: 'gschemas.compiled',
                             build_by_default: true,
                             command: [find_program('glib-compile-schemas'), '--strict', '--targetdir', '@OUTDIR@',
                                       meson.current_source_dir() / 'data'])
test('call-recording', executable('test-call-recording', 'tests/test-call-recording.c', link_with: common,
                                  dependencies: [gio, ebook, dependency('sqlite3')]),
     depends: test_schemas,
     env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory', 'LC_ALL=C.UTF-8'])
# against the UCM configurations for no card in tests/ucm2
test('call-audio-ucm', executable('test-call-audio-ucm', 'tests/test-call-audio-ucm.c', link_with: call_audio_ucm,
                                  dependencies: [gio, alsa]),
     env: test_env + ['ALSA_CONFIG_UCM2=' + meson.current_source_dir() / 'tests/ucm2'])
# which profile the speaker switches to, on cards as PipeWire describes them
test('call-speaker', executable('test-call-speaker', 'tests/test-call-speaker.c', link_with: call_speaker,
                                dependencies: [gio, pulse]),
     env: test_env)
# where a call's sound goes, from cards as PipeWire describes them: a Bluetooth device that can take a call, a headset
# plugged in, the earpiece
test('call-route', executable('test-call-route', 'tests/test-call-route.c', link_with: call_route,
                              dependencies: [gio, pulse]),
     env: test_env)
# the recorder, GStreamer's test elements for the sound server's source and sinks: an announcement played, and one a
# sink never takes and one a sink fails on, the call recorded all the same; a source gone before anything was recorded
# and back 2 s later (one recording), one never back (a failure after CALL_RECORDER_WAIT_MS), one gone after it recorded
# (its file kept)
test('call-recorder', executable('test-call-recorder', 'tests/test-call-recorder.c', 'src/call-recorder.c',
                                 'src/call-recording.c', 'src/gst-start.c',
                                 dependencies: [gio, dependency('gstreamer-1.0'), pulse]),
     timeout: 240, env: test_env + ['G_TEST_SRCDIR=' + meson.current_source_dir(),
                                   'GST_REGISTRY_1_0=' + meson.current_build_dir() / 'test-call-recorder-registry.bin'])

# the answer screen's two halves: which touches answer or decline, with Vision help's timing and Two big buttons'
test('answer-taps', executable('test-answer-taps', 'tests/test-answer-taps.c', 'src/answer-taps.c',
                               dependencies: gio),
     env: test_env)
test('incall-buttons', executable('test-incall-buttons', 'tests/test-incall-buttons.c', 'src/incall-buttons.c',
                                   dependencies: gio),
     env: test_env)
test('call-tones', executable('test-call-tones', 'tests/test-call-tones.c', 'src/call-tones.c', 'src/gst-start.c',
                              dependencies: [gio, m, dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'),
                                             pulse]),
     timeout: 120, env: test_env + ['GST_REGISTRY_1_0=' + meson.current_build_dir() / 'test-call-tones-registry.bin'])

# the call flows end to end, against a mock modem, shell and notification server on buses of their own; GStreamer's
# registry made first takes up to a minute under arm64 emulation
test('calls-flow', find_program('python3'), timeout: 180, env: test_env,
     args: [files('tests/test-calls.py'), meson.current_build_dir(), meson.current_source_dir()])
# USSD codes and the network's texts, against the mock's ModemManager as an AT modem and a QMI one
test('ussd-flow', find_program('python3'), timeout: 120, env: test_env,
     args: [files('tests/test-ussd.py'), meson.current_build_dir(), meson.current_source_dir()])
# the ringtone: the key read at each call, and each fallback when the sound chosen cannot ring (a file not there, a file
# that does not play, nothing installed), down to the ringer's own tone; None rings without a sound
test('ringtone', find_program('python3'), timeout: 240, env: test_env,
     args: [files('tests/test-ringtone.py'), meson.current_build_dir(), meson.current_source_dir()])
# the same with a GStreamer whose start never finishes (a plugin scanner that sleeps for good)
test('calls-gst-hang', find_program('python3'), timeout: 180, env: test_env,
     args: [files('tests/test-calls-gst-hang.py'), meson.current_build_dir(), meson.current_source_dir()])
# a ring step that hangs (the test seams'): one that does not open within 2 s, and one open that does not start
# within 8 s more, given up on, the next one ringing, nothing from them afterwards; one that starts 4 s late, kept
test('ring-stall', find_program('python3'), timeout: 240, env: test_env,
     args: [files('tests/test-ring-stall.py'), meson.current_build_dir(), meson.current_source_dir()])
