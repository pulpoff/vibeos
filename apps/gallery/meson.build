project('vibeos-gallery', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-gallery"', '-DG_LOG_DOMAIN="vibeos-gallery"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DGAL_VERSION="@0@"'.format(meson.project_version()), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
# g_unix_mount_entries_get is 2.84
gio = dependency('gio-unix-2.0', version: '>= 2.84')
pixbuf = dependency('gdk-pixbuf-2.0')
# the photos' EXIF (when they were taken, the camera, the place): libexif, LGPL 2.1 or later
exif = dependency('libexif')
# the freedesktop.org thumbnail cache, and videos' thumbnails from the system's thumbnailers (ffmpegthumbnailer)
thumbnailer = dependency('gnome-desktop-4')
spongy = dependency('spongy-1')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# dates in the user's language: libvibeos's vibeos-locale (GLib and ICU only), which the app has from libvibeos and
# the tests, without GTK, build in
icu = [dependency('icu-i18n'), dependency('icu-uc')]
locale_inc = include_directories('../../libvibeos')
locale_src = files('../../libvibeos/vibeos-locale.c')

# the library's scan, the dates, EXIF, the trash, the thumbnails, the viewer's touch and the grid's layout: no GTK,
# so the tests link them alone
core_deps = [gio, pixbuf, exif, thumbnailer, spongy, icu, m]
core = static_library('gallery-core', 'src/gal-media.c', 'src/gal-exif.c', 'src/gal-dates.c', 'src/gal-trash.c',
                      'src/gal-thumb.c', 'src/gal-zoom.c', 'src/gal-grid-layout.c',
                      include_directories: locale_inc, dependencies: core_deps)

gtk = dependency('gtk4', version: '>= 4.14')
resources = gnome.compile_resources('gallery-resources', 'src/gallery.gresource.xml', source_dir: ['src', 'data'])
gallery = executable('vibeos-gallery', 'src/gal-main.c', 'src/gal-window.c', 'src/gal-thumbs.c', 'src/gal-grid.c',
           'src/gal-viewer.c', 'src/gal-albums.c', 'src/gal-details.c', 'src/gal-actions.c', 'src/gal-library.c',
           'src/gal-picker.c', resources,
           link_with: core, install: true,
           include_directories: locale_inc,
           dependencies: [core_deps, gtk, dependency('vibeos-1'), dependency('spongy-gtk-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.Gallery.service.in', output: 'vibeos.Gallery.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.Gallery.desktop.in', output: 'vibeos.Gallery.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.Gallery.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
# the pick mode's interface, for other apps (in the resources too, where the app reads it)
install_data('data/vibeos.Gallery.Picker1.xml', install_dir: datadir / 'dbus-1/interfaces')
gnome.post_install(gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_TIME=', 'LC_MESSAGES=', 'TZ=Europe/Berlin']
foreach name : ['gal-media', 'gal-dates', 'gal-exif', 'gal-trash', 'gal-thumb', 'gal-zoom', 'gal-grid-layout']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', 'tests/gal-test-images.c', locale_src,
                        include_directories: [src, locale_inc], link_with: core,
                        dependencies: [core_deps, dependency('libjpeg')]),
       env: test_env)
endforeach
# the pick mode end to end: the Gallery on a bus and a headless weston of their own (skipped without weston)
test('picker', executable('test-picker', 'tests/test-picker.c', 'tests/gal-test-images.c', locale_src,
                          include_directories: [src, locale_inc], link_with: core,
                          dependencies: [core_deps, dependency('libjpeg')]),
     env: test_env + ['GAL_BINARY=' + gallery.full_path()], depends: gallery, is_parallel: false, timeout: 300)
