# vibeos.Theme, vibeos.Interface and the interface and accessibility keys they go with, and the Formats region, in a
# schema directory of the tests' own; the settings in memory only
test_schemas = custom_target('test-schemas',
  input: ['../../libtonal/data/vibeos.Theme.gschema.xml', 'org.gnome.desktop.interface.gschema.xml',
          '../data/vibeos.Interface.gschema.xml', 'org.gnome.desktop.a11y.interface.gschema.xml',
          'org.gnome.system.locale.gschema.xml', 'org.gnome.system.location.gschema.xml'],
  output: 'gschemas.compiled',
  command: [find_program('glib-compile-schemas'), '--strict', '--targetdir=@OUTDIR@',
            '--schema-file=@INPUT0@', '--schema-file=@INPUT1@', '--schema-file=@INPUT2@', '--schema-file=@INPUT3@',
            '--schema-file=@INPUT4@', '--schema-file=@INPUT5@'])
test_theme = executable('test-theme', 'test-theme.c', test_schemas, dependencies: vibeos_dep)
# no system or user schemas at all (XDG_DATA_DIRS, XDG_DATA_HOME), so that what is installed on the build machine plays no part
test_env = ['GSETTINGS_BACKEND=memory', 'XDG_DATA_DIRS=/nonexistent', 'XDG_DATA_HOME=/nonexistent',
            'VIBEOS_COLOR_SCHEME=', 'VIBEOS_SEED=',
            'VIBEOS_CONTRAST=', 'VIBEOS_FONT=']
test('theme', test_theme, args: ['settings'],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()])
test('theme-no-schema', test_theme, args: ['no-schema'], env: test_env + ['GSETTINGS_SCHEMA_DIR='])
test('theme-environment', test_theme, args: ['environment'],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'VIBEOS_COLOR_SCHEME=light',
                   'VIBEOS_SEED=#24222D'])

# an app following the theme at once on a display: what it draws itself, libvibeos's styles and its own stylesheet in
# the new primary after a new seed, dark and High contrast, redrawn without the app doing anything; then in a font
# picked, monospaced text in its own (tests/test-live-theme.sh: a headless weston of its own; skipped without weston)
test_live = executable('test-live-theme', 'test-live-theme.c', test_schemas, dependencies: vibeos_dep)
test('live-theme', find_program('test-live-theme.sh'), args: [test_live],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()], timeout: 60)

# the keyboard focus: Tab, Space and Enter reach every pressable, row and switch (normal-r1 P1-5), while the focus a
# window first shown, a page pushed or a dialog presented gets by itself is where it was before they took it (a field,
# or nothing): on a headless weston of its own, as live-theme's (test-live-theme.sh runs any test so)
test_focus = executable('test-focus', 'test-focus.c', test_schemas, dependencies: vibeos_dep)
test('focus', find_program('test-live-theme.sh'), args: [test_focus],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()], timeout: 60)

# window mode on a tablet (vibeos-window-mode.h): its rules, then a window put in and out of a window of its own,
# its × and the ⋮s that move in for it, and its menu row; the display's as test-focus's, the screen a tablet's
test_window_mode = executable('test-window-mode', 'test-window-mode.c', test_schemas, dependencies: vibeos_dep)
test('window-mode', find_program('test-live-theme.sh'), args: [test_window_mode],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'VIBEOS_WINDOW_MODE=1'], timeout: 60)

# Font size, Bold text and the font: the curve and the stylesheets, then the settings as they change, the environment
# over them, and no schemas at all
test_text = executable('test-text', 'test-text.c', test_schemas, dependencies: vibeos_dep)
text_env = test_env + ['VIBEOS_FONT_SCALE=', 'VIBEOS_BOLD_TEXT=']
test('text', test_text, env: text_env + ['GSETTINGS_SCHEMA_DIR='])
test('text-settings', test_text, args: ['settings'], env: text_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()])
test('text-environment', test_text, args: ['environment'],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'VIBEOS_FONT_SCALE=1.5', 'VIBEOS_BOLD_TEXT=0',
                   'VIBEOS_FONT=P052'])
test('text-no-schema', test_text, args: ['no-schema'], env: text_env + ['GSETTINGS_SCHEMA_DIR='])

# the theme's colours by the original rules, against what the reference phone draws, in both modes
test_original = executable('test-original-colors', 'test-original-colors.c', test_schemas, dependencies: vibeos_dep)
test('original-colors', test_original, env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()])

# the locale from the session's environment, and dates and times in its language and order
test_locale = executable('test-locale', 'test-locale.c', test_schemas, dependencies: vibeos_dep)
test('locale', test_locale, env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()])

# one style in every app (the owner, 2026-12-19): the titles' size, weight and start, one end inset, medium 500, the
# search bar's and fields' 52 dp and 16 sp, the buttons', chips' and tabs' sizes; on a headless weston, as focus's
test_one_style = executable('test-one-style', 'test-one-style.c', test_schemas, dependencies: vibeos_dep)
test('one-style', find_program('test-live-theme.sh'), args: [test_one_style],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()], timeout: 60)
# and on a tablet's wide screen: a search field a phone's, in the middle (VIBEOS_TEST_WIDTH: the display's width)
test('one-style-wide', find_program('test-live-theme.sh'), args: [test_one_style],
  env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir(), 'VIBEOS_TEST_WIDTH=1280',
                   'VIBEOS_TEST_HEIGHT=800'], timeout: 60)

# a program starting over in the session's new language (vibeos-restart.c): in place, or by systemd for a Type=dbus
# service, on a bus of the test's own with a mock systemd user manager
test_restart_child = executable('test-restart-child', 'test-restart-child.c', '../vibeos-restart.c',
  include_directories: include_directories('..'), dependencies: dependency('gio-2.0'))
test('restart', find_program('python3'), args: [files('test-restart.py'), meson.current_build_dir()],
  depends: test_restart_child, env: test_env, timeout: 120)

# VibeosFitLabel's scale, measured in the font in libvibeos/fonts
test_fit = executable('test-fit', 'test-fit.c',
  dependencies: [vibeos_dep, dependency('fontconfig'), dependency('pangocairo'), libm],
  c_args: ['-DFONT="@0@"'.format(meson.current_source_dir() / '..' / 'fonts' / 'VibeosRoboto.ttf')])
test('fit', test_fit, env: test_env)

# an app's icon from the launcher's icon pack (vibeos-app-icon.h), in a data dir and a schema dir of the test's own
test_app_icon = executable('test-app-icon', 'test-app-icon.c', dependencies: [vibeos_dep, dependency('gio-unix-2.0')])
test('app-icon', test_app_icon,
  args: [meson.project_source_root() / '..' / 'vibeos-launcher' / 'data' / 'vibeos.Shell.gschema.xml'])

# Location's switch (in memory) and its refusals, the shell's offer against a stand-in vibeos.Shell on a D-Bus of the
# test's own (GTestDBus), the switch followed; then no switch at all. GLib and GIO only, as the file is
test_location = executable('test-location', 'test-location.c', '../vibeos-location.c', test_schemas,
  include_directories: include_directories('..'), dependencies: dependency('gio-2.0'))
test('location', test_location, env: test_env + ['GSETTINGS_SCHEMA_DIR=' + meson.current_build_dir()], timeout: 60)
test('location-no-schema', test_location, args: ['no-schema'], env: test_env + ['GSETTINGS_SCHEMA_DIR='])
