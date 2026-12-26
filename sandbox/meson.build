# vibeos-sandbox: the sandbox the apps installed from Software run in (bubblewrap, xdg-dbus-proxy and the portals'
# permission store), the user units that keep them there, and WirePlumber's part (the microphone and the cameras).
gio = dependency('gio-2.0')
gio_unix = dependency('gio-unix-2.0')
sqlite = dependency('sqlite3')
udev = dependency('libudev')

# the sandbox's flatpak-spawn (src/vs-spawn.c), alone in a directory that is laid over /usr/bin inside each sandbox
spawn_dir = get_option('prefix') / get_option('libexecdir') / 'vibeos-sandbox' / 'bin'
spawn_exe = executable('flatpak-spawn', 'src/vs-spawn.c', install: true, install_dir: spawn_dir)

sandbox_core = static_library('vibeos-sandbox-core',
  'src/vs-perms.c', 'src/vs-bwrap.c', 'src/vs-exec.c', 'src/vs-registry.c', 'src/vs-run.c', 'src/vs-follow.c',
  'src/vs-input.c', 'src/vs-usb.c', 'src/vs-dev.c', 'src/vs-companions.c', 'src/vs-seccomp.c',
  c_args: '-DVS_SPAWN_DIR="@0@"'.format(spawn_dir),
  dependencies: [gio, gio_unix, sqlite, udev])

sandbox_exe = executable('vibeos-sandbox', 'src/vs-main.c', link_with: sandbox_core,
                         dependencies: [gio, gio_unix, udev], install: true)
sandbox_path = get_option('prefix') / get_option('bindir') / 'vibeos-sandbox'

user_units = get_option('prefix') / 'lib' / 'systemd' / 'user'
configure_file(input: 'data/vibeos-sandbox-sync.service.in', output: 'vibeos-sandbox-sync.service',
               configuration: {'path': sandbox_path}, install_dir: user_units)
configure_file(input: 'data/vibeos-sandbox-follow.service.in', output: 'vibeos-sandbox-follow.service',
               configuration: {'path': sandbox_path}, install_dir: user_units)
install_data('data/vibeos-sandbox-sync.path', install_dir: user_units)

# what an app's toolkit needs here, by the package it is made with (src/vs-companions.h)
install_data('data/companions.conf', install_dir: get_option('prefix') / get_option('datadir') / 'vibeos-sandbox')

wp_dir = get_option('prefix') / get_option('datadir') / 'wireplumber'
install_data('data/sandbox-access.lua', install_dir: wp_dir / 'scripts' / 'vibeos')
install_data('data/60-vibeos-sandbox.conf', install_dir: wp_dir / 'wireplumber.conf.d')
install_data('data/60-vibeos-sandbox-pulse.conf', rename: '60-vibeos-sandbox.conf',
             install_dir: get_option('prefix') / get_option('datadir') / 'pipewire' / 'pipewire-pulse.conf.d')

test('sandbox', executable('test-sandbox', 'tests/test-sandbox.c', link_with: sandbox_core,
                           include_directories: include_directories('src'),
                           dependencies: [gio, gio_unix, sqlite, udev]),
     env: {'G_DEBUG': 'fatal-criticals',
           'VIBEOS_SANDBOX_COMPANIONS': meson.current_source_dir() / 'data' / 'companions.conf'})
# the sandbox's flatpak-spawn: what glycin and other libraries ask of Flatpak's, done in the same sandbox; --host refused
test('sandbox-spawn', find_program('tests/verify-spawn.sh'), args: [spawn_exe], timeout: 30)
# the developer's sandbox (vibeos-sandbox dev) with the real bubblewrap: what a build can see, change and reach; skipped
# (77) where bubblewrap cannot make user namespaces
test('sandbox-dev', find_program('tests/verify-dev.sh'), args: [sandbox_exe], timeout: 120)
# a game in the sandbox, with virtual game controllers and keyboards (uinput): only with VIBEOS_TEST_VIRTUAL_INPUT=1,
# bubblewrap, udev and /dev/uinput (UINPUT_AS="sudo -n" for that), and skipped otherwise
device_probe = executable('controller-probe', 'tests/controller-probe.c')
test('sandbox-controllers', find_program('tests/verify-controllers.sh'),
     args: [sandbox_exe, device_probe, executable('uinput-device', 'tests/uinput-device.c')],
     is_parallel: false, timeout: 180)
# an app's declared USB devices, with a virtual one on a virtual bus (dummy_hcd, g_zero): only with
# VIBEOS_TEST_VIRTUAL_USB=1, bubblewrap, udev and root for the modules (MODPROBE_AS="sudo -n"), and skipped otherwise
test('sandbox-usb', find_program('tests/verify-usb.sh'), args: [sandbox_exe, device_probe],
     is_parallel: false, timeout: 180)
lua = find_program('lua5.4', required: false)
if lua.found()
  test('sandbox-wireplumber', lua, args: [files('tests/test-wp-access.lua'), files('data/sandbox-access.lua')])
endif

# what an app with the wifi, wifi-scan, bluetooth or modem permission may know of the radios (vibeos.Device.*), one
# process per name, which the session bus starts
status_exe = executable('vibeos-sandbox-status', 'src/vs-status.c', dependencies: [gio], install: true,
                        install_dir: get_option('libexecdir'))
status_path = get_option('prefix') / get_option('libexecdir') / 'vibeos-sandbox-status'
foreach radio : ['Wifi', 'WifiScan', 'Bluetooth', 'Modem']
  configure_file(input: 'data/vibeos.Device.@0@.service.in'.format(radio),
                 output: 'vibeos.Device.@0@.service'.format(radio), configuration: {'path': status_path},
                 install_dir: get_option('prefix') / get_option('datadir') / 'dbus-1' / 'services')
endforeach
# against mock NetworkManager, BlueZ and ModemManager on buses of its own
test('sandbox-status', find_program('python3'),
     args: [files('tests/test-status.py'), status_exe, meson.current_build_dir()], timeout: 120)
