project('vibeos-car', 'c', version: '0.1', meson_version: '>= 1.0',
        default_options: ['warning_level=2', 'c_std=gnu11', 'buildtype=release'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
                      '-DGETTEXT_PACKAGE="vibeos-car"', '-DG_LOG_DOMAIN="vibeos-car"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')),
                      '-DLIBEXECDIR="@0@"'.format(get_option('prefix') / get_option('libexecdir')),
                      '-DCAR_VERSION="@0@"'.format(meson.project_version()),
                      '-DCAR_USB=@0@'.format(get_option('usb') ? 1 : 0), language: 'c')

# Car: the phone's side of a car's projection protocol (a car's screen showing the phone's car view, by USB or the
# car's Wi-Fi). The protocol's definitions are VibeOS's own (src/car-proto.h); no other project's code is in here.
gio = dependency('gio-unix-2.0', version: '>= 2.74')
# TLS with the head unit, on memory buffers (car-tls.c)
ssl = [dependency('libssl', version: '>= 3.0'), dependency('libcrypto', version: '>= 3.0')]
# the H.264 encoder: the hardware's through V4L2, or OpenH264, both through GStreamer (car-video.c)
gst = [dependency('gstreamer-1.0'), dependency('gstreamer-app-1.0'), dependency('gstreamer-video-1.0')]
cairo = dependency('cairo')
# the car's sink and microphone (car-audio.c)
pipewire = dependency('libpipewire-0.3', version: '>= 0.3.40')
m = meson.get_compiler('c').find_library('m')
src = include_directories('src')

# the protocol: framing, messages, TLS, the session and the log. No GTK and no GStreamer, so the tests link it alone
core_deps = [gio, ssl, m]
core = static_library('car-core', 'src/car-pb.c', 'src/car-wire.c', 'src/car-msg.c', 'src/car-tls.c',
                      'src/car-log.c', 'src/car-session.c', 'src/car-wireless.c', 'src/car-usb.c',
                      dependencies: core_deps)

media = static_library('car-media', 'src/car-video.c', 'src/car-screen.c', 'src/car-testui.c', 'src/car-assets.c',
                       'src/car-audio.c', dependencies: [gio, gst, cairo, pipewire, m])

car = executable('vibeos-car', 'src/car-main.c', 'src/car-bus.c',
                 link_with: [core, media], install: true,
                 dependencies: [core_deps, gst, cairo])

# USB's accessory mode, as root: started by Car through pkexec when the user turns "Connect to car by USB" on
# (src/usbd, car-usb.h); off until then. Not offered yet (the usb option): built, but neither it nor its polkit action
# is installed
executable('vibeos-car-usbd', 'src/usbd/car-usbd.c', include_directories: src, link_with: core,
           dependencies: [gio, dependency('threads')], install: get_option('usb'),
           install_dir: get_option('libexecdir'))
configure_file(input: 'data/org.vibeos.car-usb.policy.in', output: 'org.vibeos.car-usb.policy',
               configuration: {'libexecdir': get_option('prefix') / get_option('libexecdir')},
               install: get_option('usb'), install_dir: get_option('datadir') / 'polkit-1/actions')

# the car's screen: the home on the car's monitor (src/home), GTK 4
gtk = dependency('gtk4', version: '>= 4.14')
sqlite = dependency('sqlite3')
gnome = import('gnome')
i18n = import('i18n')
home_resources = gnome.compile_resources('car-home-resources', 'data/car-home.gresource.xml',
                                         source_dir: 'data', c_name: 'car_home')
executable('vibeos-car-home', 'src/home/home-main.c', 'src/home/home-media.c', 'src/home/home-phone.c',
           'src/home/home-messages.c', 'src/home/home-pages.c', 'src/home/home-software.c', home_resources,
           install: true, dependencies: [gtk, gio, sqlite])

# Car's window on the phone (app id vibeos.Car): the connection's state, "Connect to car by USB", the connection log.
# libvibeos's look, as the other apps; without it (a desk with no libvibeos) it is not built
vibeos = dependency('vibeos-1', required: get_option('phone_app'))
if vibeos.found()
  app_resources = gnome.compile_resources('car-app-resources', 'data/car-app.gresource.xml', source_dir: 'data',
                                          c_name: 'car_app')
  executable('vibeos-car-app', 'src/app/car-app.c', app_resources, install: true, dependencies: [gtk, gio, vibeos])
  i18n.merge_file(input: 'data/vibeos.Car.desktop.in', output: 'vibeos.Car.desktop', type: 'desktop', po_dir: 'po',
                  install: true, install_dir: get_option('datadir') / 'applications')
  install_data('data/vibeos.Car.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
  configure_file(input: 'data/vibeos.Car.service.in', output: 'vibeos.Car.service',
                 configuration: {'bindir': get_option('prefix') / get_option('bindir')},
                 install_dir: get_option('datadir') / 'dbus-1/services')
endif
# the car service, started at the session's start (a wireless car comes by Bluetooth whenever it likes) and by its name
# on the session bus (the phone's window, the car home, the shell ask it)
install_data('data/vibeos.Car-login.desktop', install_dir: get_option('sysconfdir') / 'xdg/autostart')
configure_file(input: 'data/vibeos.Car.Link.service.in', output: 'vibeos.Car.Link.service',
               configuration: {'bindir': get_option('prefix') / get_option('bindir')},
               install_dir: get_option('datadir') / 'dbus-1/services')

test_env = ['LANG=C.UTF-8', 'LANGUAGE=', 'LC_ALL=']
foreach name : ['car-pb', 'car-wire', 'car-log', 'car-tls', 'car-session', 'car-wireless', 'car-usb']
  test(name, executable('test-' + name, 'tests/test-' + name + '.c', include_directories: src, link_with: core,
                        dependencies: core_deps),
       env: test_env)
endforeach
# the service on a private bus while "Connect to car by USB" is not offered: unavailable, SetUsb (true) refused, the
# helper never started (a stand-in for it, CAR_USBD_COMMAND, that would leave a mark)
if not get_option('usb')
  test('car-usb-off', executable('test-car-usb-off', 'tests/test-car-usb-off.c', dependencies: gio),
       args: [car], env: test_env, timeout: 180)
endif
# the car home without Navi (an app from Software): not installed, and Software asked for its page on a private bus
# (a stand-in Software), or opened as it is when it has no "show-app"
test('car-home-software', executable('test-car-home-software', 'tests/test-car-home-software.c',
                                     'src/home/home-software.c', include_directories: src, dependencies: gio),
     env: test_env, timeout: 60)
test('car-video', executable('test-car-video', 'tests/test-car-video.c', include_directories: src,
                             link_with: [core, media], dependencies: [core_deps, gst, cairo]),
     env: test_env, timeout: 60)

subdir('po')
