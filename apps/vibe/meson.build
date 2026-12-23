project('vibeos-vibe', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')

gnome = import('gnome')
i18n = import('i18n')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
library_dir = get_option('prefix') / 'lib' / 'vibeos-dictate'
cc = meson.get_compiler('c')

# Hearing, speaking and the language downloads are libvibeos-speech's (../../speech): the engine and its recognisers
# (Moonshine's and Vosk's libraries, loaded at run time from the language packages), the voice activity detector, the
# models and their downloads with the language list, and the voices. What stays Dictate's (apps/dictate/src) is built in
# here as Contacts and Messaging build the Dialer's: the casing of what was heard and the environment's notices.
speech = dependency('vibeos-speech-1')
dictate = '../dictate'
inc = include_directories('src', dictate / 'src')
args = ['-DGETTEXT_PACKAGE="vibeos-vibe"', '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
        '-DLIBRARY_DIR="@0@"'.format(library_dir)]

# the model (llama.cpp) is linked, not loaded: it is the app's own, not a language package's; so is onnxruntime,
# which Voice Match runs its model on (the voices and the detector of the end of a turn are the library's)
onnxruntime = dependency('libonnxruntime', required: false)
if not onnxruntime.found()
  onnxruntime = cc.find_library('onnxruntime')
endif
agent_deps = [dependency('llama'), onnxruntime, speech]
# a model on a server instead (dictate-remote.c): the Agent's gateway, an OpenAI-style API
remote_deps = [dependency('libsoup-3.0'), dependency('json-glib-1.0')]

# the casing of what was heard
text = static_library('text', dictate / 'src/dictate-text.c', dependencies: dependency('glib-2.0'))
brain_sources = ['src/dictate-brain.c', 'src/dictate-remote.c', 'src/dictate-device.c', 'src/dictate-debuglog.c',
                 'src/dictate-claude.c', 'src/dictate-provider.c', 'src/dictate-memory.c']
# what the model can use on the phone (dictate-tools.h): Contacts and Calendar through EDS, the call log and the
# messages from their apps' SQLite stores, the calls from the Phone's call service, the app projects through
# vibeos-devd (Vibe Dev mode); and the fixed grammar that runs them when the model cannot be reached
tools_sources = ['src/dictate-tools.c', 'src/dictate-tools-phone.c', 'src/dictate-tools-device.c',
                 'src/dictate-tools-dev.c', 'src/dictate-tools-android.c', 'src/dictate-android-screen.c',
                 'src/dictate-actions.c', 'src/dictate-offline.c', 'src/dictate-calls.c',
                 'src/dictate-output.c', 'src/dictate-vision.c', 'src/dictate-phantom.c',
                 'src/dictate-lock.c', 'src/dictate-codes.c', 'src/dictate-phone-info.c']
# vibeos-devd's D-Bus interface, which the tests' stand-in for it serves (tests/dev-mock.c)
devd_xml = meson.current_source_dir() / '../../devtools/vibeos-devd/dbus/vibeos.Devd1.xml'
devd_args = ['-DDEVD_XML="@0@"'.format(devd_xml)]
# the manifest's own checks of an app id and an app's name (devtools/manifest), built in from there: the ones devd
# makes, so a card offers to create only what devd will create; and its icons (vd-icon.h), so the card says which
# one the new app gets
manifest = '../../devtools/manifest'
manifest_dep = declare_dependency(
  link_with: static_library('vd-manifest', manifest / 'vd-manifest.c', manifest / 'vd-icon.c',
                            manifest / 'vd-icon-glyphs.c',
                            dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), dependency('yaml-0.1')]),
  include_directories: include_directories(manifest))
# (and the sound server, asked where a reply would play for private mode)
tools_deps = [dependency('libebook-1.2'), dependency('libecal-2.0'), dependency('sqlite3'), dependency('libpulse'),
              dependency('gdk-pixbuf-2.0'),
              dependency('libsoup-3.0'), dependency('json-glib-1.0'), cc.find_library('m'), manifest_dep]
resources = gnome.compile_resources('vibe-resources', 'src/vibe.gresource.xml',
                                    source_dir: ['src', 'data', dictate / 'src', dictate / 'data'])

# Vibe's screens: the conversation and its orb, the conversation kept, the lock screen's PIN asked for, the voice
# sample's recording, Settings and its pages (Voice and sounds, Language, Making apps, Voice match, Debug log), and
# the spoken lines in the language Vibe speaks
vibe_sources = ['src/dictate-stage.c', 'src/vibe-band.c', 'src/vibe-face.c', 'src/vibe-face-status.c',
                'src/vibe-lesson.c', 'src/dictate-orb.c',
                'src/dictate-history.c',
                'src/dictate-owner.c',
                'src/dictate-l10n.c', 'src/dictate-enroll.c', 'src/dictate-voicematch-page.c',
                'src/dictate-debuglog-page.c', 'src/dictate-onboarding.c', 'src/dictate-settings.c',
                'src/dictate-settings-rows.c', 'src/dictate-speech-page.c', 'src/dictate-language-page.c',
                'src/dictate-models-page.c',
                'src/dictate-dev-page.c', 'src/dictate-agent-page.c', 'src/dictate-projects-page.c']

vibeos_vibe = executable('vibeos-vibe', 'src/vibe-main.c', 'src/vibe-window.c', 'src/vibe-watchdog.c',
                         dictate / 'src/dictate-env.c',
                         'src/dictate-talk.c', 'src/dictate-voicematch.c', 'src/dictate-fbank.c',
                         brain_sources,
                         'src/dictate-access.c', 'src/dictate-cues.c', 'src/dictate-handsfree.c', vibe_sources,
                         tools_sources, resources,
                         link_with: text, install: true,
                         include_directories: inc, c_args: args,
                         dependencies: [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'),
                                        dependency('spongy-gtk-1'), dependency('gstreamer-1.0'),
                                        dependency('gstreamer-app-1.0'), dependency('json-glib-1.0'),
                                        dependency('libpulse-mainloop-glib'), cc.find_library('m'),
                                        cc.find_library('dl')]
                                       + agent_deps + remote_deps + tools_deps)

configure_file(input: 'data/vibeos.Agent.service.in', output: 'vibeos.Agent.service',
               configuration: configuration_data({'bindir': bindir}), install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Agent.desktop.in', output: 'vibeos.Agent.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Agent.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
# Vibe's settings are in Dictate's schema, beside the language the two share: either app installs it (the packages
# put it in vibeos-speech-common), and its id and keys are the ones Vibe had in vibeos-dictate
install_data(dictate / 'data/vibeos.Dictate.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
# Vibe at the session's start, one entry (vibeos-vibe --login, vibe-main.c), for Announce calls only: with no window
# while it is on, ended at once while it is off. No window at login, the introduction's neither: it waits for Vibe to
# be opened from the apps. It has no condition: the session applies none (tests/test-login.sh says why), so --login
# reads the setting itself.
autostart = files('data/vibeos.Agent-login.desktop')
install_data(autostart, install_dir: get_option('sysconfdir') / 'xdg/autostart')
# the session's start, as systemd's xdg-autostart generator does it: no window, the introduction's neither, nothing of
# Vibe left running with Announce calls off, one with it on, and no entry with a condition (tests/test-login.sh; it is
# skipped without weston)
test('login', find_program('tests/test-login.sh'),
     args: [vibeos_vibe, files(dictate / 'data/vibeos.Dictate.gschema.xml'), autostart], timeout: 1500)
# Vibe's state cues (dictate-cues.c; data/sounds/make-sounds.sh makes them), where they were in vibeos-dictate
install_data('data/sounds/agent-listening.wav', 'data/sounds/agent-working.wav', 'data/sounds/agent-done.wav',
             'data/sounds/agent-failed.wav', 'data/sounds/agent-your-turn.wav', 'data/sounds/agent-message.wav',
             'data/sounds/agent-offline.wav', 'data/sounds/agent-tick.wav',
             install_dir: datadir / 'vibeos-dictate/sounds')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the voices and the model, timed on the phone (not run by meson test: they need models)
executable('voice-bench', 'tests/voice-bench.c', include_directories: inc,
           dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), dependency('json-glib-1.0'),
                          cc.find_library('m'), speech])
executable('brain-bench', 'tests/brain-bench.c', brain_sources, include_directories: inc, c_args: args,
           dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), dependency('llama')] + remote_deps)

# Vibe's whole loop on recorded questions, timed (tests/talk-bench.c)
executable('talk-bench', 'tests/talk-bench.c', 'src/dictate-talk.c', 'src/dictate-voicematch.c',
           'src/dictate-fbank.c', 'src/dictate-access.c', brain_sources, tools_sources,
           include_directories: inc, c_args: args,
           dependencies: [dependency('gio-2.0'), dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'),
                          dependency('json-glib-1.0'), cc.find_library('m'), cc.find_library('dl')] + agent_deps
                          + remote_deps + tools_deps)

# Vibe's loop from typed text: the model's reply spoken on the speaker (tests/agent-say.c)
executable('agent-say', 'tests/agent-say.c', 'src/dictate-talk.c',
           'src/dictate-voicematch.c', 'src/dictate-fbank.c', 'src/dictate-access.c', brain_sources,
           tools_sources,
           include_directories: inc, c_args: args,
           dependencies: [dependency('gio-2.0'), dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'),
                          dependency('json-glib-1.0'), cc.find_library('m'), cc.find_library('dl')] + agent_deps
                          + remote_deps + tools_deps)

# the tools' test set: questions in a private copy of the phone's data (fixtures made by it, the phone's services
# stood in for on a private bus), each answer scored (tests/agent-eval.c, tests/agent-eval/)
executable('agent-eval', 'tests/agent-eval.c', 'tests/agent-eval-mock.c', 'tests/dev-mock.c',
           'src/dictate-talk.c', 'tests/agent-eval-voice.c', 'src/dictate-access.c',
           brain_sources, tools_sources,
           include_directories: inc, c_args: args + devd_args,
           dependencies: [dependency('gio-2.0'), dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'),
                          dependency('json-glib-1.0'), cc.find_library('m'), cc.find_library('dl')] + agent_deps
                          + remote_deps + tools_deps)

# Voice Match on recordings, timed (not run by meson test: it needs the models and recordings)
executable('voicematch-bench', 'tests/voicematch-bench.c', 'src/dictate-fbank.c', include_directories: inc,
           c_args: args, dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), cc.find_library('m'), onnxruntime])
# Voice Match and its filterbank, with a stand-in model the test writes (tests/test-voicematch.c)
test('voicematch', executable('test-voicematch', 'tests/test-voicematch.c', 'src/dictate-voicematch.c',
                              'src/dictate-fbank.c', include_directories: inc, c_args: args,
                              dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), cc.find_library('m'),
                                             onnxruntime]))
# Vibe's spoken lines from a language's catalogue: a message, one with a context, a plural (catalogues written by the
# test, in a directory of the build)
test('l10n', executable('test-l10n', 'tests/test-l10n.c', 'src/dictate-l10n.c', include_directories: inc,
                        c_args: ['-DGETTEXT_PACKAGE="vibeos-vibe"',
                                 '-DLOCALEDIR="@0@"'.format(meson.current_build_dir() / 'test-locale')],
                        dependencies: dependency('glib-2.0')))

# the Russian front end against tiny-voca-ru's own (tests/ru-golden.c): not run by meson test, as it needs the voice's
# downloaded data
executable('ru-golden', 'tests/ru-golden.c', include_directories: inc,
           dependencies: [dependency('gio-2.0'), speech, cc.find_library('m')])

# what Vibe is told it can use, from the settings' switches (the schema compiled here, a memory backend), with
# libvibeos's vibeos.Interface beside it for Vision help (dictate-vision.h), and a stand-in for GNOME's
# org.gnome.desktop.interface with its text-scaling-factor (set_text_size): the tests' own directories hide the system's
schemas = custom_target('schemas',
                        input: [dictate / 'data/vibeos.Dictate.gschema.xml',
                                '../../libvibeos/data/vibeos.Interface.gschema.xml',
                                'tests/org.gnome.desktop.interface.gschema.xml'],
                        output: 'gschemas.compiled',
                        command: ['sh', '-c', 'mkdir -p "$1" && cp "$2" "$3" "$4" "$1" && exec "$5" --strict --targetdir="$6" "$1"',
                                  'schemas', '@PRIVATE_DIR@', '@INPUT0@', '@INPUT1@', '@INPUT2@',
                                  find_program('glib-compile-schemas'), '@OUTDIR@'])
test('access', executable('test-access', 'tests/test-access.c', 'src/dictate-access.c', include_directories: inc,
                          c_args: args, dependencies: dependency('gio-2.0')),
     depends: schemas, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory'])

# Android's screen read into text, and which of its buttons only the user taps
test('android', executable('test-android', 'tests/test-android.c', 'src/dictate-android-screen.c',
                           include_directories: inc, c_args: args,
                           dependencies: [dependency('gio-2.0'), dependency('json-glib-1.0')]))

# a switch that is off takes its area's tools away from the model, and a call to one anyway is refused
test('tools', executable('test-tools', 'tests/test-tools.c', 'src/dictate-access.c', 'src/dictate-device.c',
                         tools_sources, include_directories: inc, c_args: args,
                         dependencies: [dependency('gio-2.0')] + tools_deps),
     depends: schemas, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory'])

# Vibe Dev mode's tools against vibeos-devd stood in for on a private bus: off is not offered and refused, a card does
# nothing until its button is tapped, the reading tools, a hostile project as it is (the settings in memory)
test('dev', executable('test-dev', 'tests/test-dev.c', 'tests/dev-mock.c', 'src/dictate-access.c',
                       'src/dictate-device.c', tools_sources, include_directories: inc, c_args: args + devd_args,
                       dependencies: [dependency('gio-2.0')] + tools_deps),
     depends: schemas, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory'])

# what Vibe says when a call rings, and when it may (the settings in memory)
test('calls', executable('test-calls', 'tests/test-calls.c', 'src/dictate-calls.c', 'src/dictate-vision.c',
                         include_directories: inc,
                         dependencies: [dependency('gio-2.0'), dependency('json-glib-1.0')]),
     depends: schemas, env: ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'GSETTINGS_BACKEND=memory'])

# the debug log: a turn written whole and only the user's, the gateway's key never in it, the newest kept (each test
# in a private data directory)
test('debuglog', executable('test-debuglog', 'tests/test-debuglog.c', brain_sources, include_directories: inc,
                            c_args: args,
                            dependencies: [dependency('glib-2.0'), dependency('gio-2.0'), dependency('llama')]
                                          + remote_deps))

# the model on a server, stood in for: a reply with nothing in it asked for again, and the conversation's turns in order
test('remote', executable('test-remote', 'tests/test-remote.c', 'src/dictate-remote.c', 'src/dictate-device.c',
                          'src/dictate-claude.c', 'src/dictate-provider.c', 'src/dictate-memory.c',
                          'src/dictate-debuglog.c', include_directories: inc, c_args: args,
                          dependencies: [dependency('glib-2.0'), dependency('gio-2.0')] + remote_deps))

# the main loop watched: one that stands still is said once, with what its thread waits for, and again when it runs
test('watchdog', executable('test-watchdog', 'tests/test-watchdog.c', 'src/vibe-watchdog.c', include_directories: inc,
                            dependencies: dependency('glib-2.0')))

# sign-in codes hidden from the model in messages and notifications (a11y-r3 item 9)
test('codes', executable('test-codes', 'tests/test-codes.c', 'src/dictate-codes.c', include_directories: inc,
                         dependencies: dependency('glib-2.0')))

# F2: a reply that speaks of a card to tap when none is there, and not the phone's own keys or plain words
test('phantom', executable('test-phantom', 'tests/test-phantom.c', 'src/dictate-phantom.c', include_directories: inc,
                           dependencies: dependency('glib-2.0')))

# the offline grammar: each command in each language to its tool, and the replies from made-up results; Vision help's
# words (V3)
test('offline', executable('test-offline', 'tests/test-offline.c', 'src/dictate-offline.c', include_directories: inc,
                           dependencies: [dependency('glib-2.0'), dependency('json-glib-1.0')]))

# the field to type to Vibe in: what is typed goes out on Enter and Send, nothing blank, the keyboard down at the start,
# the field over the keyboard and the conversation at its end (tests/test-stage.sh: a headless weston of its own;
# skipped without weston)
test('stage', find_program('tests/test-stage.sh'),
     args: [executable('test-stage', 'tests/test-stage.c', 'src/dictate-stage.c', 'src/vibe-band.c',
                       'src/dictate-orb.c',
                       include_directories: inc, c_args: args,
                       dependencies: [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'),
                                      dependency('spongy-gtk-1'), dependency('vibeos-speech-1'),
                                      cc.find_library('m')])],
     timeout: 60)

# Vibe and the volume keys (vibe-window.c sync_volume_keys ()): never taken with Vision help off or the window behind;
# given back when the card's step starts, the card goes or a key reaches no card (tests/test-volume-keys.c, built
# with vibe-window.c and the rest of Vibe's objects, on test-stage.sh's display and bus)
test('volume-keys', find_program('tests/test-stage.sh'),
     args: [executable('test-volume-keys', 'tests/test-volume-keys.c', resources,
                       objects: vibeos_vibe.extract_objects(dictate / 'src/dictate-env.c', 'src/dictate-talk.c',
                                                            'src/vibe-watchdog.c',
                                                            'src/dictate-voicematch.c', 'src/dictate-fbank.c',
                                                            brain_sources, 'src/dictate-access.c',
                                                            'src/dictate-cues.c', 'src/dictate-handsfree.c',
                                                            vibe_sources, tools_sources),
                       link_with: text, include_directories: inc, c_args: args,
                       dependencies: [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'),
                                      dependency('spongy-gtk-1'), dependency('gstreamer-1.0'),
                                      dependency('gstreamer-app-1.0'), dependency('json-glib-1.0'),
                                      dependency('libpulse-mainloop-glib'), cc.find_library('m'),
                                      cc.find_library('dl')]
                                     + agent_deps + remote_deps + tools_deps)],
     timeout: 60)

# the translations, and their checks
subdir('po')
