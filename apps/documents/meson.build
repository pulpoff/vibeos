project('vibeos-documents', 'c', 'cpp', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'cpp_std=c++17'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-documents"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      language: ['c', 'cpp'])
# Every multiply and add rounded on its own, as libtonal does: on arm64 GCC otherwise fuses them, and a place turned
# into a scroll position and back is a few 1e-16 off (the top of a document not at 0, a page's edge on the next page)
add_project_arguments(meson.get_compiler('c').get_supported_arguments('-ffp-contract=off'), language: 'c')
add_project_arguments(meson.get_compiler('cpp').get_supported_arguments('-ffp-contract=off'), language: 'cpp')

gnome = import('gnome')
i18n = import('i18n')
glib = [dependency('glib-2.0', version: '>= 2.76'), dependency('gio-2.0')]
json = dependency('json-glib-1.0')
m = meson.get_compiler('c').find_library('m')
# PDFium, through Qt's PDF module (libqt6pdf6: LGPL-3, PDFium BSD-3-Clause), the only engine in Debian whose licence
# lets it be linked here (poppler is GPL, MuPDF AGPL): see DESIGN.md. Called from one C++ file, built position
# independent as Qt asks.
qtpdf = dependency('Qt6Pdf', version: '>= 6.5')
# comic book archives (libarchive, BSD-2-Clause) and TIFF (libtiff), their pictures decoded by gdk-pixbuf: the other
# kinds of document GNOME's Papers opened, but DjVu (its only library, DjVuLibre, is GPL: DESIGN.md)
pictures = [dependency('libarchive'), dependency('libtiff-4'), dependency('gdk-pixbuf-2.0')]
# the window, its bars, sheets, dialogs and settings are libvibeos's, the scrolling libspongy's, as in the other apps
gui = [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'), dependency('spongy-gtk-1'), json, m]

# the engine and the search over a page's text: no GTK, shared by the app and the tests
engine_deps = [glib, qtpdf, pictures]
engine = static_library('engine', 'src/pdf-engine.c', 'src/pdf-qt.cpp', 'src/pdf-comics.c', 'src/pdf-tiff.c',
                        'src/pdf-search.c', dependencies: engine_deps, pic: true)
# the recent files kept, a page's text in paragraphs, where the pages go: no GTK either
core = static_library('core', 'src/pdf-recent.c', 'src/pdf-text.c', 'src/pdf-layout.c', dependencies: [glib, json, m])
resources = gnome.compile_resources('pdf-resources', 'src/vibeos-documents.gresource.xml', source_dir: ['src', 'data'])
# the app's widgets, for the app and its tests (the resources go into each program: an object of a static library that
# nothing calls into is left out, and the resources' constructor with it)
ui = static_library('ui', 'src/pdf-doc.c', 'src/pdf-view.c', 'src/pdf-reader.c', 'src/pdf-library.c',
                    'src/pdf-settings.c', 'src/pdf-window.c', link_with: [engine, core], dependencies: gui)

executable('vibeos-documents', 'src/pdf-main.c', resources, link_with: [ui, engine, core], dependencies: [gui, engine_deps], install: true)

# the PDFs the tests open, written by a script (no PDF library): built only for the tests
pdfs = custom_target('test-pdfs', output: ['sample.pdf', 'locked.pdf', 'broken.pdf', 'sample.pdf.gz', 'comic.cbz',
                                           'scan.tiff'], build_by_default: false,
                     command: [find_program('python3'), '-I', files('tests/make-pdfs.py'), '@OUTDIR@'])
# the schema compiled in the build tree, for the tests
schemas = custom_target('schemas', output: 'gschemas.compiled', input: 'data/vibeos.Documents.gschema.xml',
                        command: [find_program('glib-compile-schemas'), '--strict', '--targetdir=@OUTDIR@',
                                  meson.current_source_dir() / 'data'])

# pages, labels, metadata, drawing, text and search, the outline, links, a password, a file that is no PDF; a gzipped
# PDF, a comic book and a TIFF of two pages
test('engine', executable('test-engine', 'tests/test-engine.c', link_with: engine, dependencies: [engine_deps, m]),
     args: [meson.current_build_dir()], depends: pdfs)
# the search on made-up text: capitals, accents, ligatures, spaces and line breaks, broken words
test('search', executable('test-search', 'tests/test-search.c', link_with: engine, dependencies: engine_deps))
# the lines of a page joined into paragraphs (Text view)
test('text', executable('test-text', 'tests/test-text.c', link_with: core, dependencies: glib))
# the recent files: order, limit, places, bookmarks, Undo, the file written and read again, a damaged one
test('recent', executable('test-recent', 'tests/test-recent.c', link_with: core, dependencies: [glib, json]))
# where the pages are on a phone and a tablet, upright and on its side, spreads, page by page, the zoom, and the place
# kept through a rotation
test('layout', executable('test-layout', 'tests/test-layout.c', link_with: core, dependencies: [glib, m]))
# the app on a headless weston of each size (a phone and a tablet, upright and on their sides, at scale 2): the
# library, a page, the search, dark pages, the contents, a password, a link, Settings, the keys and what screen readers
# are told. PDF_TEST_SHOTS=DIR keeps a picture of each in DIR. Skipped (77) without weston.
test_ui = executable('test-ui', 'tests/test-ui.c', resources, link_with: [ui, engine, core], dependencies: [gui, engine_deps])
foreach size : [['phone', '720', '1520'], ['phone-sideways', '1520', '720'], ['tablet', '1600', '2560'],
                ['tablet-sideways', '2560', '1600']]
  test('ui-' + size[0], find_program('tests/run-ui.sh'), args: [test_ui, size[0], size[1], size[2]],
       env: {'PDF_TEST_DIR': meson.current_build_dir(), 'GSETTINGS_SCHEMA_DIR': meson.current_build_dir()},
       depends: [pdfs, schemas], timeout: 240, is_parallel: false)
endforeach

i18n.merge_file(input: 'data/vibeos.Documents.desktop.in', output: 'vibeos.Documents.desktop', type: 'desktop', po_dir: 'po',
                install: true, install_dir: get_option('datadir') / 'applications')
# started by its D-Bus name, with the session's activation environment (a language changed in Settings)
configure_file(input: 'data/vibeos.Documents.service.in', output: 'vibeos.Documents.service',
               configuration: {'bindir': get_option('prefix') / get_option('bindir')},
               install_dir: get_option('datadir') / 'dbus-1/services')
install_data('data/vibeos.Documents.svg', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps')
# vibeos.Documents: how pages are read and coloured, the screen kept on, the recent files
install_data('data/vibeos.Documents.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')
