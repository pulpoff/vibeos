project('vibeos-documents', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-documents"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      language: 'c')
# Every multiply and add rounded on its own, as libtonal does: on arm64 GCC otherwise fuses them, and a place turned
# into a scroll position and back is a few 1e-16 off (the top of a document not at 0, a page's edge on the next page)
add_project_arguments(meson.get_compiler('c').get_supported_arguments('-ffp-contract=off'), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
glib = [dependency('glib-2.0', version: '>= 2.76'), dependency('gio-2.0')]
json = dependency('json-glib-1.0')
m = meson.get_compiler('c').find_library('m')
# MuPDF (libmupdf: AGPL-3.0, Artifex; on VibeOS its build of Debian's source without fonts or OCR, patches/mupdf/;
# Debian's own works as well): PDF, XPS, EPUB, FictionBook, MOBI, Word, Excel and PowerPoint, plain text as HTML;
# Kindle's AZW3 through pdf-mobi.c, OpenDocument files through pdf-odf.c (GLib's XML parser), the old .doc, .xls and
# .ppt through catdoc's tools in a process of their own (pdf-msole.c; the package depends on catdoc). Fonts from fontconfig (the system's: the books' as Settings offers them, and what
# MuPDF has not built in), a text file's encoding found by uchardet: see DESIGN.md
mupdf = [dependency('mupdf', version: '>= 1.24'), dependency('fontconfig'), dependency('uchardet')]
# comic book archives (libarchive, BSD-2-Clause) and TIFF (libtiff), their pictures decoded by gdk-pixbuf: the other
# kinds of document GNOME's Papers opened, but DjVu (its only library, DjVuLibre, is GPL: DESIGN.md)
pictures = [dependency('libarchive'), dependency('libtiff-4'), dependency('gdk-pixbuf-2.0')]
# the window, its bars, sheets, dialogs and settings are libvibeos's, the scrolling libspongy's, as in the other apps
gui = [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'), dependency('spongy-gtk-1'), json, m]

# the engine and the search over a page's text: no GTK, shared by the app and the tests
engine_deps = [glib, mupdf, pictures, m]
engine = static_library('engine', 'src/pdf-engine.c', 'src/pdf-mupdf.c', 'src/pdf-mobi.c', 'src/pdf-txt.c',
                        'src/pdf-odf.c', 'src/pdf-msole.c', 'src/pdf-comics.c', 'src/pdf-tiff.c', 'src/pdf-search.c',
                        dependencies: engine_deps)
# the recent files kept, a page's text in paragraphs, where the pages go, a book's text style: no GTK either
core = static_library('core', 'src/pdf-recent.c', 'src/pdf-text.c', 'src/pdf-layout.c', 'src/pdf-style.c',
                      dependencies: [glib, json, m])
resources = gnome.compile_resources('pdf-resources', 'src/vibeos-documents.gresource.xml', source_dir: ['src', 'data'])
# the app's widgets, for the app and its tests (the resources go into each program: an object of a static library that
# nothing calls into is left out, and the resources' constructor with it)
ui = static_library('ui', 'src/pdf-doc.c', 'src/pdf-view.c', 'src/pdf-reader.c', 'src/pdf-textsheet.c',
                    'src/pdf-library.c', 'src/pdf-settings.c', 'src/pdf-window.c', link_with: [engine, core],
                    dependencies: [gui, dependency('fontconfig')])

executable('vibeos-documents', 'src/pdf-main.c', resources, link_with: [ui, engine, core], dependencies: [gui, engine_deps], install: true)

# the PDFs the tests open, written by a script (no PDF library): built only for the tests
pdfs = custom_target('test-pdfs', output: ['sample.pdf', 'locked.pdf', 'broken.pdf', 'sample.pdf.gz', 'comic.cbz',
                                           'scan.tiff', 'fonts.pdf'], build_by_default: false,
                     command: [find_program('python3'), '-I', files('tests/make-pdfs.py'), '@OUTDIR@'])
# the books, office documents and text files they open: written by a script too, but the Kindle books, which calibre
# made once (tests/books/SOURCES)
books = custom_target('test-books', output: ['book-uk.epub', 'book-en.epub', 'book-he.fb2', 'book-uk.fbz',
                                             'text-uk.txt', 'text-en.txt', 'notes.docx', 'moons.xlsx', 'slides.pptx',
                                             'pages.xps', 'book.azw3', 'book.mobi', 'book-both.mobi', 'drm.mobi',
                                             'log.odt', 'moons.ods', 'slides.odp', 'log.fodt', 'notes.doc',
                                             'moons.xls'],
                      build_by_default: false,
                      depend_files: files('tests/books/book.azw3', 'tests/books/book.mobi', 'tests/books/book-both.mobi',
                                          'tests/books/notes.doc', 'tests/books/moons.xls'),
                      command: [find_program('python3'), '-I', files('tests/make-books.py'), '@OUTDIR@',
                                meson.current_source_dir() / 'tests' / 'books'])
# the schema compiled in the build tree, for the tests
schemas = custom_target('schemas', output: 'gschemas.compiled', input: 'data/vibeos.Documents.gschema.xml',
                        command: [find_program('glib-compile-schemas'), '--strict', '--targetdir=@OUTDIR@',
                                  meson.current_source_dir() / 'data'])

# pages, labels, metadata, drawing, text and search, the outline, links, a password, a file that is no PDF; a gzipped
# PDF, a comic book and a TIFF of two pages
test('engine', executable('test-engine', 'tests/test-engine.c', link_with: engine, dependencies: [engine_deps, m]),
     args: [meson.current_build_dir()], depends: pdfs)
# books (EPUB, FictionBook, Kindle's), office documents, text and XPS: laid out, their contents, links, text, covers,
# Cyrillic and Hebrew; a text file's encoding and kind
test('books', executable('test-books', 'tests/test-books.c', link_with: [engine, core], dependencies: [engine_deps, m]),
     args: [meson.current_build_dir()], depends: books, timeout: 120)
# text in fonts MuPDF has not (VibeOS's has only the 14 standard ones): the system's stand-ins for a PDF's unembedded
# fonts (the standard ones, Russian, Hebrew, Chinese, Japanese, Korean), and for a book's letters its font has not
test('fonts', executable('test-fonts', 'tests/test-fonts.c', link_with: [engine, core], dependencies: [engine_deps, m]),
     args: [meson.current_build_dir()], depends: [pdfs, books], timeout: 120)
# OpenDocument files (pdf-odf.c) and the old Word and Excel ones (catdoc's tools, pdf-msole.c): what they show, what
# they leave out, their pictures, tables, lists and notes, a spreadsheet's repeated rows, a flat file
test('office', executable('test-office', 'tests/test-office.c', link_with: [engine, core], dependencies: [engine_deps, m]),
     args: [meson.current_build_dir()], depends: books, timeout: 120)
# a book's text style: its style sheet, its page, when it is laid out again
test('style', executable('test-style', 'tests/test-style.c', link_with: core, dependencies: glib))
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
       depends: [pdfs, books, schemas], timeout: 240, is_parallel: false)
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
