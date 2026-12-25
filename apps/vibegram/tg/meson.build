# Telegram Android's design in VibeGram (README): its colours (made here from palette/), its icons, Lotties and
# wallpaper pattern (converted once by tools/make-icons.py), and the widgets in src/tg, which go into the UI library

# Lottie (Telegram's animated icons, stickers and emoji): Debian's librlottie
rlottie = dependency('rlottie')

# vg-tg-keys.h, the table vg-tg-theme.c reads and the three colour sheets (day, night, Business)
tg_palette = custom_target('tg-palette',
                           input: ['tools/gen-palette.py', 'palette/tg-palette.json', 'palette/tg-roles.ini'],
                           output: ['vg-tg-keys.h', 'vg-tg-palette.c', 'tg-day.css', 'tg-night.css',
                                    'tg-business.css'],
                           command: [find_program('python3'), '-I', '@INPUT0@', '@INPUT1@', '@INPUT2@', '@OUTDIR@'])
tg_resources = gnome.compile_resources('vibegram-tg-resources', 'vibegram-tg.gresource.xml',
                                       source_dir: [meson.current_source_dir(), meson.current_source_dir() / '../src/tg',
                                                    meson.current_build_dir()],
                                       dependencies: tg_palette)
tg_dep = declare_dependency(include_directories: include_directories('.', '../src/tg'), sources: tg_palette[0],
                            dependencies: rlottie)
ui_sources += files('../src/tg/vg-tg-theme.c', '../src/tg/vg-tg-motion.c', '../src/tg/vg-tg-icon.c',
                    '../src/tg/vg-tg-lottie.c', '../src/tg/vg-tg-tabs.c', '../src/tg/vg-tg-dump.c',
                    '../src/tg/vg-tg-action-bar.c', '../src/tg/vg-tg-search-field.c',
                    '../src/tg/vg-tg-filter-tabs.c', '../src/tg/vg-tg-item-options.c',
                    '../src/tg/vg-tg-wallpaper.c', '../src/tg/vg-tg-swap.c', '../src/tg/vg-tg-fab.c',
                    '../src/tg/vg-tg-cells.c')
ui_sources += [tg_palette[1]]
ui_deps += [tg_dep]
# in every program with VibeGram's own resources (the app, its UI tests): tg.css, the icons, the Lotties
resources += tg_resources
