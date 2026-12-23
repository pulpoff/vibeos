# vibeos-datausage: each app's mobile data and Wi-Fi, as Settings' Data usage shows it (see vibeos-datausage.c)
du_deps = [dependency('gio-unix-2.0')]
du_core = static_library('datausage-core', 'du-cycle.c', 'du-store.c', 'du-apps.c', 'du-net.c', 'du-account.c',
                         dependencies: du_deps)
du_bpf = static_library('datausage-bpf', 'du-bpf.c', dependencies: du_deps)

du_daemon = executable('vibeos-datausage', 'vibeos-datausage.c', link_with: [du_core, du_bpf], dependencies: du_deps,
                       install: true, install_dir: get_option('sbindir'))

foreach t : ['cycle', 'store', 'apps', 'net', 'account']
  test('datausage-' + t, executable('test-du-' + t, 'tests/test-du-' + t + '.c', link_with: du_core,
                                    dependencies: du_deps),
       env: ['G_DEBUG=fatal-warnings'], timeout: 60)
endforeach
# the counters in the kernel, for real: as root only, in a control group of its own (see the file); skipped otherwise
test('datausage-bpf', executable('test-du-bpf', 'tests/test-du-bpf.c', link_with: du_bpf, dependencies: du_deps))
# vibeos.DataUsage's methods on a bus of the test's own, the daemon serving a made-up store (skipped without dbus)
test('datausage-serve', find_program('sh'), args: [files('tests/serve.sh'), du_daemon], timeout: 60)
