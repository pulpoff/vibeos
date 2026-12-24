# the renderer's two backends (src/gfx.h): Vulkan, and OpenGL ES 3.0 on EGL for a GPU without a Vulkan driver
deps = [
  dependency('vulkan'),
  dependency('egl'),
  dependency('glesv2'),
  dependency('wayland-egl'),
  dependency('wayland-client'),
  dependency('glib-2.0'),
  dependency('gio-unix-2.0'),
  dependency('gdk-pixbuf-2.0'),
  dependency('librsvg-2.0'),
  dependency('cairo'),
  dependency('freetype2'),
  dependency('harfbuzz'),
  dependency('fontconfig'),
  dependency('json-glib-1.0'),
  dependency('xkbcommon'),
  dependency('threads'),
  # the home clock's date in the user's language, and a new language followed (libvibeos's vibeos-locale.c, built in)
  dependency('icu-i18n'),
  dependency('icu-uc'),
  libm,
  spongy_dep,
]

# Wayland protocols: xdg-shell for the window, viewporter + fractional scale for the exact pixel size, presentation
# time for the frame clock, text input for the drawer's search (the on-screen keyboard), cursor shape for a TV's
# mouse pointer (its requests name tablet-v2's tool, whose code comes along)
scanner = find_program('wayland-scanner')
wp = dependency('wayland-protocols', version: '>= 1.32').get_variable(pkgconfig: 'pkgdatadir')   # cursor-shape-v1
protocols = [
  wp / 'stable/xdg-shell/xdg-shell.xml',
  wp / 'stable/viewporter/viewporter.xml',
  wp / 'stable/presentation-time/presentation-time.xml',
  wp / 'staging/fractional-scale/fractional-scale-v1.xml',
  wp / 'unstable/text-input/text-input-unstable-v3.xml',
  wp / 'stable/tablet/tablet-v2.xml',
  wp / 'staging/cursor-shape/cursor-shape-v1.xml',
]
proto_src = []
foreach p : protocols
  name = p.split('/')[-1].replace('.xml', '')
  proto_src += custom_target(name + '-code', input: p, output: name + '-protocol.c',
                             command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
  proto_src += custom_target(name + '-header', input: p, output: name + '-client-protocol.h',
                             command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
endforeach

executable('vibeos-launcher',
  'src/main.c', 'src/vk.c', 'src/gfx.c', 'src/gfx-vk.c', 'src/gfx-gl.c', 'src/wl.c', 'src/text.c', 'src/image.c',
  'src/parallax.c', 'src/apps.c', 'src/icons.c', 'src/model.c', 'src/tiles.c', 'src/labels.c', 'src/home.c',
  'src/drawer.c', 'src/nav.c', 'src/popup.c', 'src/drag.c', 'src/pieces.c', 'src/look.c', 'src/accel-iio.c',
  'src/widgets.c', 'src/widget-draw.c', 'src/wedit.c', 'src/tray.c', '../libvibeos/vibeos-locale.c',
  proto_src,
  include_directories: include_directories('src', 'shaders', '../libvibeos'),
  c_args: ['-DGETTEXT_PACKAGE="vibeos-launcher"',
           '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir'))],
  dependencies: deps,
  install: true)

# the launcher's settings (vibeos.Shell), which the vibeos extension and VibeOS Settings read too
install_data('data/vibeos.Shell.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')
# the first start's home screen (model.c); a device or distribution can put its own in /etc/xdg/vibeos-launcher
install_data('data/layout.json', install_dir: get_option('datadir') / 'vibeos-launcher')
# the Business clock widget's pictures (tools/iconpack-business/make-business-pack.py --widgets makes them)
install_subdir('widgets/business', install_dir: get_option('datadir') / 'vibeos-launcher' / 'widgets')
# and the Space clock's (tools/iconpack-space/make-space-pack.py --widgets)
install_subdir('widgets/space', install_dir: get_option('datadir') / 'vibeos-launcher' / 'widgets')
# the icon packs: VibeOS (tools/iconpack-vibeos makes it), packaged apart as vibeos-iconpack-vibeos with its default
# override, and gnome-free (tools/iconpack-gnome-free; called Round before VibeOS), packaged as vibeos-iconpack-gnome-free
install_subdir('iconpacks/vibeos', install_dir: get_option('datadir') / 'vibeos-launcher' / 'iconpacks')
install_subdir('iconpacks/gnome-free', install_dir: get_option('datadir') / 'vibeos-launcher' / 'iconpacks')
# and Business (tools/iconpack-business makes it: leather in rose-gold rims), packaged as
# vibeos-iconpack-business
install_subdir('iconpacks/business', install_dir: get_option('datadir') / 'vibeos-launcher' / 'iconpacks')
# and Space (tools/iconpack-space makes it: gunmetal plates with screws and lit slots), packaged as
# vibeos-iconpack-space
install_subdir('iconpacks/space', install_dir: get_option('datadir') / 'vibeos-launcher' / 'iconpacks')
# and Dark Glass, by catbomb (tools/iconpack-dark-glass makes it: dark glass squircles with a glowing accent),
# packaged as vibeos-iconpack-dark-glass
install_subdir('iconpacks/dark-glass', install_dir: get_option('datadir') / 'vibeos-launcher' / 'iconpacks')
install_data('iconpacks/95_vibeos-iconpack-vibeos.gschema.override',
             install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')
# the NASA solar-system parallax set (tools/parallax-solar-system makes it), packaged apart as vibeos-parallax-solar-system
install_subdir('parallax/solar-system', install_dir: get_option('datadir') / 'vibeos-launcher' / 'parallax')
install_data('parallax/95_vibeos-parallax-solar-system.gschema.override',
             install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')
install_data('parallax/vibeos-parallax-solar-system.xml', install_dir: get_option('datadir') / 'gnome-background-properties')
# VibeOS's own wallpapers (Dark Waves, its wide version and Violet Glass, 2026-12-24), flat in /usr/share/backgrounds
# where Settings lists them, with GNOME's list of them; Dark Waves is the default without a parallax set (its override
# sorts after Debian's 10_desktop-base and before vibeos-parallax-solar-system's 95)
install_data('wallpapers/vibeos-dark-waves.jpg', 'wallpapers/vibeos-dark-waves-wide.jpg', 'wallpapers/vibeos-violet-glass.jpg',
             install_dir: get_option('datadir') / 'backgrounds')
install_data('wallpapers/vibeos-wallpapers.xml', install_dir: get_option('datadir') / 'gnome-background-properties')
install_data('wallpapers/90_vibeos-wallpapers.gschema.override',
             install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')

# the widgets: the kinds there are, the cells each takes and may be resized to
test('widgets', executable('test-widgets', 'tests/test-widgets.c', 'src/widgets.c',
                           include_directories: include_directories('src'),
                           c_args: ['-DGETTEXT_PACKAGE="vibeos-launcher"'],
                           dependencies: [dependency('glib-2.0'), libm]))

# the home layout: its file read and written (the widgets, a file from before them), another grid, the icons and the
# widgets never over each other; in a home directory of the test's own
test('model', executable('test-model', 'tests/test-model.c', 'src/model.c', 'src/apps.c', 'src/widgets.c',
                         include_directories: include_directories('src'),
                         c_args: ['-DGETTEXT_PACKAGE="vibeos-launcher"'],
                         dependencies: [dependency('glib-2.0'), dependency('gio-unix-2.0'), dependency('json-glib-1.0'),
                                        libm]))

# the parts of a parallax layer it draws: all it shows, nothing twice
test('pieces', executable('test-pieces', 'tests/test-pieces.c', 'src/pieces.c',
                          include_directories: include_directories('src'),
                          dependencies: [dependency('glib-2.0'), libm]))

# the text in the font picked in Settings, and the glyph atlas emptied for a new font: on the repository's VibeOS Roboto
# and Droid Sans Mono alone, with a renderer of the test's own
text_fonts = configuration_data()
text_fonts.set('ROBOTO', meson.current_source_dir() / '..' / 'libvibeos' / 'fonts')
text_fonts.set('MONO', meson.current_source_dir() / '..' / 'apps' / 'camera' / 'data' / 'fonts')
text_fonts.set('CACHE', meson.current_build_dir() / 'test-text-cache')
test('text', executable('test-text', 'tests/test-text.c', 'src/text.c',
                        include_directories: include_directories('src'),
                        dependencies: [dependency('glib-2.0'), dependency('freetype2'), dependency('harfbuzz'),
                                       dependency('fontconfig'), dependency('icu-uc'), libm]),
     env: ['FONTCONFIG_FILE=' + configure_file(input: 'tests/fonts.conf.in', output: 'test-text-fonts.conf',
                                               configuration: text_fonts).full_path()])

# a frame's textures on the GPU when its draws run, those written while it is drawn too: the widgets' clocks laid out
# as they are drawn, every minute of a day and every date of a year in the first frame that draws them; gfx.c and
# text.c over a backend of the test's, on the text test's fonts
test('frame', executable('test-frame', 'tests/test-frame.c', 'src/gfx.c', 'src/text.c',
                         include_directories: include_directories('src'),
                         dependencies: [dependency('glib-2.0'), dependency('freetype2'), dependency('harfbuzz'),
                                        dependency('fontconfig'), dependency('icu-uc'), libm]),
     env: ['FONTCONFIG_FILE=' + meson.current_build_dir() / 'test-text-fonts.conf', 'TZ=UTC'],
     timeout: 300)

# a saved home screen when VibeOS's own app comes for GNOME's (the Gallery for the Image Viewer, Documents for Papers),
# and the shipped home screens naming ours; on a file from before widgets and on one with them
test('replaced', executable('test-replaced', 'tests/test-replaced.c', 'src/model.c', 'src/apps.c', 'src/widgets.c',
                            include_directories: include_directories('src'),
                            c_args: ['-DGETTEXT_PACKAGE="vibeos-launcher"',
                                     '-DSRCDIR="@0@"'.format(meson.project_source_root())],
                            dependencies: [dependency('glib-2.0'), dependency('gio-unix-2.0'),
                                           dependency('json-glib-1.0'), libm]))

# the apps' labels at the system's Font size (labels.c): libvibeos's curve, and every default app's name in the ten
# languages on one or two lines without "…"
labels_fonts = configuration_data()
labels_fonts.set('ROBOTO', meson.current_source_dir() / '..' / 'libvibeos' / 'fonts')
labels_fonts.set('DEJAVU', '/usr/share/fonts/truetype/dejavu')
labels_fonts.set('CACHE', meson.current_build_dir() / 'test-labels-cache')
test('labels', executable('test-labels', 'tests/test-labels.c', 'src/labels.c', 'src/text.c',
                          include_directories: include_directories('src'),
                          dependencies: [dependency('glib-2.0'), dependency('freetype2'), dependency('harfbuzz'),
                                         dependency('fontconfig'), dependency('icu-uc'), libm]),
     env: ['FONTCONFIG_FILE=' + configure_file(input: 'tests/labels-fonts.conf.in', output: 'test-labels-fonts.conf',
                                               configuration: labels_fonts).full_path()])

gnome = import('gnome')
gnome.post_install(glib_compile_schemas: true)

# the launcher's translations, and their checks
subdir('po')

# the accelerometer read in a thread of its own: the main loop never waits on a slow sensor
test('accel-iio', executable('test-accel-iio', 'tests/test-accel-iio.c', 'src/accel-iio.c',
                             include_directories: include_directories('src'),
                             dependencies: [dependency('glib-2.0'), dependency('threads')]))

# the parallax's accelerometer when it comes after the launcher started, or comes back as another IIO device: followed
# from the next showing of the home, or 2 s after its readings stop; parallax.c without the GPU and the pictures
test('parallax-accel', executable('test-parallax-accel', 'tests/test-parallax-accel.c', 'src/parallax.c',
                                  'src/accel-iio.c',
                                  include_directories: include_directories('src'),
                                  dependencies: [dependency('glib-2.0'), dependency('gio-2.0'),
                                                 dependency('json-glib-1.0'), dependency('gdk-pixbuf-2.0'),
                                                 dependency('threads'), libm]),
     timeout: 60)

# an app installed while the launcher runs has its own icon: the icon theme's folders are listed again after a reset
test('icon-theme', executable('test-icon-theme', 'tests/test-icon-theme.c', 'src/image.c',
                              include_directories: include_directories('src'),
                              dependencies: [dependency('glib-2.0'), dependency('gio-unix-2.0'),
                                             dependency('gdk-pixbuf-2.0'), dependency('librsvg-2.0'),
                                             dependency('cairo'), libm]))

# the icon cache's PNGs come whole, by a rename: a reader of one being written (the shell, through gdk-pixbuf's loader)
# hung on half a PNG and froze the shell (12-18)
test('icon-cache', executable('test-icon-cache', 'tests/test-icon-cache.c', 'src/icons.c', 'src/image.c',
                              include_directories: include_directories('src'),
                              c_args: ['-DG_LOG_DOMAIN="vibeos-launcher"',
                                       '-DSRCDIR="@0@"'.format(meson.current_source_dir())],
                              dependencies: [dependency('glib-2.0'), dependency('gio-unix-2.0'),
                                             dependency('gdk-pixbuf-2.0'), dependency('librsvg-2.0'),
                                             dependency('cairo'), dependency('json-glib-1.0'), libm]))

# a tablet's drawer sheet blurs as the shade does: its verdict read as shadelook.js writes it, the blur without one
test('shade-look', executable('test-look', 'tests/test-look.c', 'src/look.c',
                              include_directories: include_directories('src'),
                              dependencies: [dependency('glib-2.0'), dependency('json-glib-1.0')]))

# the apps the launcher shows: LibreOffice's Start Center, which libreoffice-common brings without any LibreOffice app,
# only once one of them is installed (also from Software, sandboxed), and then as soon as the app monitor says so
test('apps', executable('test-apps', 'tests/test-apps.c', 'src/apps.c',
                        include_directories: include_directories('src'),
                        c_args: ['-DGETTEXT_PACKAGE="vibeos-launcher"'],
                        dependencies: [dependency('glib-2.0'), dependency('gio-unix-2.0')]))
