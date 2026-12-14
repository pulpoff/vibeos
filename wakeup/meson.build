hold = static_library('wakeup-hold', 'wakeup-hold.c', dependencies: [dependency('gio-unix-2.0')])

executable('vibeos-wakeup', 'vibeos-wakeup.c', link_with: hold, dependencies: [dependency('gio-unix-2.0')],
           install: true, install_dir: get_option('sbindir'))

# the hold after a wake-up against a logind of the test's own, on a D-Bus of its own (GTestDBus: dbus-daemon)
test('wakeup-hold', executable('test-wakeup-hold', 'tests/test-wakeup-hold.c', link_with: hold,
                               dependencies: [dependency('gio-unix-2.0')]),
     timeout: 60)
