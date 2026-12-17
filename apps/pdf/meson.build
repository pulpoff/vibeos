project('vibeos-pdf', 'c', 'cpp', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'cpp_std=c++17', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-pdf"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      language: ['c', 'cpp'])

glib = dependency('glib-2.0', version: '>= 2.76')
m = meson.get_compiler('c').find_library('m')
# PDFium, through Qt's PDF module (libqt6pdf6: LGPL-3, PDFium BSD-3-Clause), the only engine in Debian whose licence
# lets it be linked here (poppler is GPL, MuPDF AGPL): see DESIGN.md. Called from one C++ file, built position
# independent as Qt asks.
qtpdf = dependency('Qt6Pdf', version: '>= 6.5')

json = dependency('json-glib-1.0')

# the engine and the search over a page's text: no GTK, shared by the app and the tests
engine = static_library('engine', 'src/pdf-engine.cpp', 'src/pdf-search.c', dependencies: [glib, qtpdf], pic: true)
# the recent files kept, and a page's text in paragraphs: no GTK either
core = static_library('core', 'src/pdf-recent.c', 'src/pdf-text.c', dependencies: [glib, json, m])

# the PDFs the tests open, written by a script (no PDF library): built only for the tests
pdfs = custom_target('test-pdfs', output: ['sample.pdf', 'locked.pdf', 'broken.pdf'], build_by_default: false,
                     command: [find_program('python3'), '-I', files('tests/make-pdfs.py'), '@OUTDIR@'])

# pages, labels, metadata, drawing, text and search, the outline, links, a password, a file that is no PDF
test('engine', executable('test-engine', 'tests/test-engine.c', link_with: engine, dependencies: [glib, m]),
     args: [meson.current_build_dir()], depends: pdfs)
# the search on made-up text: capitals, accents, ligatures, spaces and line breaks, broken words
test('search', executable('test-search', 'tests/test-search.c', link_with: engine, dependencies: glib))
# the lines of a page joined into paragraphs (Text view)
test('text', executable('test-text', 'tests/test-text.c', link_with: core, dependencies: glib))
# the recent files: order, limit, places, bookmarks, Undo, the file written and read again, a damaged one
test('recent', executable('test-recent', 'tests/test-recent.c', link_with: core, dependencies: [glib, json]))
