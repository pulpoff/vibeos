project('vibeos', 'c', version: '0.1.0', license: 'GPL-3.0-or-later AND LGPL-2.1-or-later AND Apache-2.0',
        license_files: ['LICENSE', 'libspongy/COPYING'], meson_version: '>= 1.1',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])

add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')
cc = meson.get_compiler('c')
libm = cc.find_library('m')

subdir('libspongy')
subdir('libtonal')
subdir('vibeos-launcher')
subdir('boost')
subdir('auth')
subdir('wakeup')
subdir('datausage')
subdir('wifi')
subdir('sandbox')
subdir('unifiedpush')
subdir('sounds')
