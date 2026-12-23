project('vibeos-podcasts', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-podcasts"', '-DG_LOG_DOMAIN="vibeos-podcasts"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DPOD_VERSION="@0@"'.format(meson.project_version()), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
glib = dependency('glib-2.0', version: '>= 2.76')
gio = dependency('gio-unix-2.0', version: '>= 2.76')
# feeds, OPML and show notes: libxml2 (MIT), in its recovering mode; JSON chapters and the directories' answers:
# json-glib
xml = dependency('libxml-2.0')
json = dependency('json-glib-1.0')
# the podcasts, episodes, the queue and what was played: SQLite
sqlite = dependency('sqlite3')
# feeds, pictures and downloads: libsoup 3
soup = dependency('libsoup-3.0')
# playing: GStreamer's playbin, the speed kept at its pitch by scaletempo
gst = [dependency('gstreamer-1.0', version: '>= 1.22'), dependency('gstreamer-audio-1.0'),
       dependency('gstreamer-pbutils-1.0')]
pixbuf = dependency('gdk-pixbuf-2.0')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# reading feeds, chapters, OPML, show notes and the directories' answers: no GTK, no network, so the tests link it
# alone
parse = static_library('podcasts-parse', 'src/pod-feed.c', 'src/pod-parse.c', dependencies: [glib, xml, json, m])

# the podcasts' store, the network (feeds, downloads, the directories), the player, MPRIS and what pauses it: no GTK
core_deps = [glib, gio, xml, json, sqlite, soup, gst, pixbuf, m]
core = static_library('podcasts-core', 'src/pod-store.c', 'src/pod-net.c', 'src/pod-download.c',
                      'src/pod-refresh.c', 'src/pod-player.c', 'src/pod-mpris.c', 'src/pod-focus.c',
                      'src/pod-inhibit.c', 'src/pod-settings.c',
                      link_with: parse, dependencies: core_deps)

gtk = dependency('gtk4', version: '>= 4.14')
ui_deps = [core_deps, gtk, dependency('vibeos-1'), dependency('spongy-1'), dependency('spongy-gtk-1')]
resources = gnome.compile_resources('podcasts-resources', 'src/podcasts.gresource.xml', source_dir: ['src', 'data'])
ui = static_library('podcasts-ui', 'src/pod-window.c', 'src/pod-widgets.c', 'src/pod-lists.c', 'src/pod-home.c',
                    'src/pod-subscriptions.c', 'src/pod-feed-page.c', 'src/pod-episode-page.c', 'src/pod-add.c',
                    'src/pod-player-ui.c', 'src/pod-settings-ui.c', 'src/pod-stats.c', 'src/pod-actions.c',
                    link_with: core, dependencies: ui_deps)
# the resources in each program, not the library: a static library's resource object would be left out of the link
app = executable('vibeos-podcasts', 'src/pod-main.c', resources, link_with: [ui, core], dependencies: ui_deps,
           install: true)

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.Podcasts.service.in', output: 'vibeos.Podcasts.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
# the refresh without the window (vibeos-podcasts --refresh), from a user timer: it refreshes when the update
# interval chosen in Settings has passed, and downloads what the auto-download rules say
configure_file(input: 'data/vibeos-podcasts-refresh.service.in', output: 'vibeos-podcasts-refresh.service',
               configuration: unit, install_dir: get_option('prefix') / 'lib/systemd/user')
install_data('data/vibeos-podcasts-refresh.timer', install_dir: get_option('prefix') / 'lib/systemd/user')
i18n.merge_file(input: 'data/vibeos.Podcasts.desktop.in', output: 'vibeos.Podcasts.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Podcasts.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
# vibeos.Podcasts: playback, downloads, refresh and the lists' choices
install_data('data/vibeos.Podcasts.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
# the schema compiled in the build directory, for the tests and for running from it (GSETTINGS_SCHEMA_DIR=<build>)
schemas = custom_target('schemas', input: 'data/vibeos.Podcasts.gschema.xml', output: 'gschemas.compiled',
                        command: [find_program(dependency('gio-2.0').get_variable('glib_compile_schemas')), '--strict',
                                  '--targetdir', meson.current_build_dir(), meson.current_source_dir() / 'data'],
                        build_by_default: true)
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

base_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_MESSAGES=', 'TZ=Europe/Berlin']
test_env = base_env + ['POD_TEST_DATA=' + meson.current_source_dir() / 'tests/data']
ui_env = base_env + ['POD_TEST_DATA=' + meson.current_source_dir() / 'tests/data/directory',
                     'GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()]

# ---- parse tests (pod-feed.c, pod-parse.c) ----
foreach name : ['feed', 'chapters', 'opml', 'html', 'search']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src, link_with: parse,
                        dependencies: [glib, json]),
       env: test_env)
endforeach
# ---- end of parse tests ----

# the test server: the fixtures, redirects, conditional requests, ranges and a connection that breaks (pod-test-server.c)
test_server = static_library('pod-test-server', 'tests/pod-test-server.c', dependencies: [glib, gio, soup, m])
# the store, the network against the test server, downloads with their resumption, a refresh, the player (on a
# fakesink) and MPRIS on a bus of its own
foreach name : ['store', 'net', 'refresh', 'player', 'mpris']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src,
                        link_with: [core, test_server], dependencies: core_deps),
       env: test_env + ['GSETTINGS_BACKEND=memory', 'GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()],
       depends: schemas, timeout: 300)  # big feeds take minutes in an emulated (qemu) arm64 build
endforeach

# the app and its settings schema: the keys it reads are the schema's, and with no schema compiled yet (dpkg's trigger
# still to run) or an older one, --refresh leaves quietly and the window says why, neither aborting
test('settings', executable('test-settings', 'tests/test-settings.c', include_directories: src, link_with: core,
                            dependencies: core_deps),
     args: [app.full_path(), find_program(dependency('gio-2.0').get_variable('glib_compile_schemas')).full_path(),
            meson.current_source_dir() / 'data/vibeos.Podcasts.gschema.xml'],
     env: test_env + ['GSETTINGS_BACKEND=memory', 'GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()],
     depends: [schemas, app], timeout: 60)

# real podcasts subscribed to as the app does, off the directories' searches and charts (needs the network; not a
# test): tests/survey-subscribe.c says how to run it
executable('survey-subscribe', 'tests/survey-subscribe.c', include_directories: src, link_with: core,
           dependencies: core_deps, build_by_default: false)

# a podcast of 1200 episodes on its page while one in view downloads: its progress redraws its ring alone (the list
# not asked for again, no row bound again, the page where it was scrolled); covers decoded once, never for rows
# flung past (tests/test-downloads-ui.c)
test('ui-downloads', find_program('tests/run-ui.sh'),
     args: [executable('test-downloads-ui', 'tests/test-downloads-ui.c', resources, link_with: [ui, core],
                       dependencies: [ui_deps, dependency('cairo')]),
            'downloads', '720', '1520'],
     env: ui_env, depends: schemas, timeout: 300, is_parallel: false)

# the app on a headless weston of each size (a phone and a tablet, upright and on their sides, at scale 2): every
# screen walked to as POD_STEPS does, with a library made first. POD_TEST_SHOTS=DIR keeps a picture of each in DIR.
# Skipped (77) without weston.
test_ui = executable('test-ui', 'tests/test-ui.c', resources, link_with: [ui, core, test_server],
                     dependencies: [ui_deps, dependency('cairo')])
# ui-window: a tablet's window mode, the window resized live from 360 x 400 dp to the whole screen and back
foreach size : [['phone', '720', '1520'], ['phone-sideways', '1520', '720'], ['tablet', '1600', '2560'],
                ['tablet-sideways', '2560', '1600'], ['window', '2560', '1600']]
  # the directories' answers for Add podcast, its search and its suggestions: tests/data/directory
  test('ui-' + size[0], find_program('tests/run-ui.sh'), args: [test_ui, size[0], size[1], size[2]],
       env: ui_env, depends: schemas, timeout: size[0] == 'window' ? 900 : 600,
       is_parallel: false)
endforeach
