# the app and its reminder service (the top meson.build builds the core and its tests without them: -Dapp=false)
gtk = dependency('gtk4', version: '>= 4.14')
vibeos = dependency('vibeos-1')
spongy = dependency('spongy-gtk-1')
speech = dependency('vibeos-speech-1')
gst = dependency('gstreamer-1.0')
pixbuf = dependency('gdk-pixbuf-2.0')

resources = gnome.compile_resources('notes-resources', '../data/notes.gresource.xml',
                                    source_dir: [meson.current_source_dir(), meson.project_source_root() / 'data'])
executable('vibeos-notes', 'nt-main.c', 'nt-window.c', 'nt-drawer.c', 'nt-grid.c', 'nt-card.c', 'nt-editor.c',
           'nt-checklist.c', 'nt-sheets.c', 'nt-labels.c', 'nt-search.c', 'nt-reminder-ui.c', 'nt-settings.c',
           'nt-drawing.c', 'nt-voice.c', 'nt-widgets.c', 'nt-thumbs.c', 'nt-touch.c', 'nt-palette.c', 'nt-format.c',
           locale_src, resources,
           include_directories: locale_inc, link_with: core, install: true,
           dependencies: [core_deps, icu, gtk, vibeos, spongy, speech, gst, pixbuf])

# the reminder service: notifies at each reminder, and wakes the phone for it, with the app closed
executable('vibeos-notes-reminders', 'nt-reminders-main.c', link_with: core, install: true,
           dependencies: core_deps)

unit = configuration_data({'bindir': bindir})
configure_file(input: '../data/vibeos-notes-reminders.service.in', output: 'vibeos-notes-reminders.service',
               configuration: unit, install_dir: get_option('prefix') / 'lib/systemd/user')
configure_file(input: '../data/vibeos.Notes.Reminders.service.in', output: 'vibeos.Notes.Reminders.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
configure_file(input: '../data/vibeos.Notes.service.in', output: 'vibeos.Notes.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: '../data/vibeos.Notes.desktop.in', output: 'vibeos.Notes.desktop', type: 'desktop',
                po_dir: '../po', install: true, install_dir: datadir / 'applications')
install_data('../data/vibeos.Notes.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('../data/vibeos.Notes.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the screenshots' notes (tests/screenshots.sh): a folder of sample notes, written with the store
executable('nt-seed', '../tests/nt-seed.c', include_directories: '.', link_with: core,
           dependencies: [core_deps, dependency('cairo')],
           build_by_default: true, install: false)
