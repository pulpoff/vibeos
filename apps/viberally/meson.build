project('vibeos-viberally', 'c', version: '1.0', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
# -ffp-contract=off: no fused multiply-adds, which an arm64 compiler would otherwise make of a * b + c: the simulation
# must give the same numbers on a phone as on a PC (src/vr-math.h), so that a seed is the same map and race everywhere
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', '-ffp-contract=off',
                      '-DGETTEXT_PACKAGE="vibeos-viberally"', '-DG_LOG_DOMAIN="vibeos-viberally"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
m = meson.get_compiler('c').find_library('m')
bindir = get_option('prefix') / get_option('bindir')
datadir = get_option('prefix') / get_option('datadir')
src = include_directories('src')

# the game itself: the map from a seed, the cars, the routes, the rivals and the race's rules. Plain C, no GTK and
# no GL, deterministic: the tests link it alone
core = static_library('viberally-core', 'src/vr-rng.c', 'src/vr-mapgen.c', 'src/vr-route.c', 'src/vr-car.c',
                      'src/vr-race.c', 'src/vr-ai.c',
                      dependencies: m)

gtk = dependency('gtk4', version: '>= 4.14')
resources = gnome.compile_resources('viberally-resources', 'src/viberally.gresource.xml',
                                    source_dir: ['src', 'data'])
executable('vibeos-viberally', 'src/vr-main.c', 'src/vr-game.c', 'src/vr-screens.c', 'src/vr-render.c',
           'src/vr-mesh.c', 'src/vr-gl.c', 'src/vr-hud.c', 'src/vr-audio.c', 'src/vr-pad.c',
           resources,
           link_with: core, install: true, include_directories: src,
           dependencies: [gtk, m, dependency('glesv2'), dependency('libpipewire-0.3'),
                          dependency('manette-0.2'), dependency('pangocairo'), dependency('vibeos-1')])

unit = configuration_data({'bindir': bindir})
configure_file(input: 'data/vibeos.VibeRally.service.in', output: 'vibeos.VibeRally.service',
               configuration: unit, install_dir: datadir / 'dbus-1/services')
i18n.merge_file(input: 'data/vibeos.VibeRally.desktop.in', output: 'vibeos.VibeRally.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: datadir / 'applications')
install_data('data/vibeos.VibeRally.svg', install_dir: datadir / 'icons/hicolor/scalable/apps')
install_data('data/vibeos.VibeRally.gschema.xml', install_dir: datadir / 'glib-2.0/schemas')
gnome.post_install(glib_compile_schemas: true, gtk_update_icon_cache: true, update_desktop_database: true)

# the translations, and their checks
subdir('po')

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=', 'LC_MESSAGES=', 'TZ=Europe/Berlin']
foreach name : ['mapgen', 'race', 'rules']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src, link_with: core,
                        dependencies: m),
       env: test_env, timeout: 300)
endforeach
