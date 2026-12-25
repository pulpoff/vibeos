# The session's system files, installed by a package (debian/: vibeos-session, vibeos-daemons, sim-apn)
# instead of install.sh. Its own project, like libvibeos and the apps; the programs the units start come from the
# top-level project (input-boost, vibeos-wakeup, vibeos-auth) or from here (vibeos-dock, sim-apn,
# vibeos-session-language).
#
# Left out on purpose: environment.d/60-spongy.conf (one phone's density) and org.gnome.Shell@.service.d/50-mobile.conf
# (a shell built into /opt by hand); install.sh, which enables the phone session, stays the hand-install path.
project('vibeos-session', version: '0.1.0', meson_version: '>= 1.0')

prefix = get_option('prefix')
sbindir = prefix / get_option('sbindir')
libexecdir = prefix / get_option('libexecdir')
datadir = get_option('datadir')
systemd_system = prefix / 'lib' / 'systemd' / 'system'
systemd_user = prefix / 'lib' / 'systemd' / 'user'

# the units name the hand-installed programs in /usr/local
local_paths = ['sed', '-e', 's|/usr/local/sbin/|' + sbindir + '/|g', '-e', 's|/usr/local/libexec/|' + libexecdir + '/|g',
               '@INPUT@']
foreach unit : ['vibeos.service', 'gnome-desktop.service', 'vibeos-dock.service', 'input-boost.service',
                'vibeos-wakeup.service', 'vibeos-datausage.service', 'vibeos-wifi-idle.service', 'sim-apn.service',
                'vibeos-logind-user-refresh.service']
  configure_file(input: unit, output: unit, command: local_paths, capture: true, install_dir: systemd_system)
endforeach

install_data('vibeos-dock', 'sim-apn', install_dir: sbindir, install_mode: 'rwxr-xr-x')
# the dock switcher docks only once the phone is unlocked (owner, 12-05), on stand-ins of systemctl, logind's
# LockedHint and the display's status (tests/vibeos-dock.sh)
test('vibeos-dock', find_program('tests/vibeos-dock.sh'), args: [meson.current_source_dir()])
# the session units start gnome-session through it, in the user's language (see the file)
install_data('vibeos-session-language', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
# logind's record of the logged-in user brought up to date after an automatic login, for polkit (see the file)
install_data('vibeos-logind-user-refresh', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
test('logind-user-refresh', find_program('tests/logind-user-refresh.sh'), args: [meson.current_source_dir()])
# GDM starts once the sessions of the GDM before it have ended, so that a restart of GDM logs the user in again
# instead of showing its login screen (see vibeos-wait-session-end)
install_data('vibeos-wait-session-end', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
configure_file(input: 'systemd-system/gdm.service.d/50-vibeos.conf', output: '50-vibeos.conf', command: local_paths,
               capture: true, install_dir: systemd_system / 'gdm.service.d')
# about 28 s of its own under emulation (qemu-user: every look runs a few processes), so more than meson's 30 s default
test('wait-session-end', find_program('tests/wait-session-end.sh'),
     args: [meson.current_source_dir(), meson.current_build_dir()], timeout: 120)
# and a session that ends while GDM runs comes back through GDM's timed login (see vibeos-gdm-timed-login)
install_data('vibeos-gdm-timed-login', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
test('gdm-timed-login', find_program('tests/gdm-timed-login.sh'),
     args: [meson.current_source_dir(), meson.current_build_dir()])
# GNOME's apps that a VibeOS app replaces, hidden from the app lists (see the file; run by the package's trigger)
install_data('vibeos-hide-replaced-apps', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
# /usr/share/vibeos first in XDG_DATA_DIRS, where the copies are (see the file)
install_data('profile.d/vibeos-data-dirs.sh', install_dir: get_option('sysconfdir') / 'profile.d')
test('hide-replaced-apps', find_program('tests/hide-replaced-apps.sh'), args: [meson.current_source_dir()],
     timeout: 120)  # 13-19 s in an emulated (qemu) arm64 build, more on a loaded host
# the dock switcher's udev rule is opt-in: on a plug or an unplug vibeos-dock starts a session, which would take over a
# desktop that did not ask for it. Linked into /etc/udev/rules.d by whoever wants it
install_data('71-vibeos-dock.rules', install_dir: datadir / 'vibeos-session')
# the phone's own storage hidden from Files and the file picker (see the file)
install_data('90-vibeos-internal-storage.rules', install_dir: prefix / 'lib' / 'udev' / 'rules.d')
# GeoClue: location from the phone's own GNSS only, no online lookups (see the file); a conf.d drop-in, so that an
# upgrade of geoclue-2.0 keeps it, read before a device's own 90-*.conf
install_data('geoclue/50-vibeos-location.conf', install_dir: get_option('sysconfdir') / 'geoclue' / 'conf.d')
# the lock screen's PAM service (vibeos-auth)
install_data('pam.d/vibeos', install_dir: get_option('sysconfdir') / 'pam.d')
# vibeos-wakeup's bus name
install_data('vibeos.Wakeup.conf', install_dir: datadir / 'dbus-1' / 'system.d')
# vibeos-datausage's
install_data('vibeos.DataUsage.conf', install_dir: datadir / 'dbus-1' / 'system.d')
# NFC (the shell's extension/nfc.js, through Debian's neard): neard started as the kernel's adapter comes and only where
# there is one, and the device's user (netdev) let turn it on and off and poll with it, nothing more (see the files)
install_data('90-vibeos-nfc.rules', install_dir: prefix / 'lib' / 'udev' / 'rules.d')
install_data('systemd-system/neard.service.d/50-vibeos.conf', install_dir: systemd_system / 'neard.service.d')
install_data('vibeos-neard.conf', install_dir: datadir / 'dbus-1' / 'system.d')
# ... the shell's calls let through and the rest refused, on a bus of the test's own (tests/neard-policy.sh)
test('neard-policy', find_program('tests/neard-policy.sh'), args: [meson.current_source_dir()], timeout: 60)
# logind leaves the power key's long press to the shell (see the file)
install_data('logind.conf.d/vibeos-power-key.conf', install_dir: prefix / 'lib' / 'systemd' / 'logind.conf.d')
# logind leaves a cover's lid switch to the shell (see the file)
install_data('logind.conf.d/vibeos-lid.conf', install_dir: prefix / 'lib' / 'systemd' / 'logind.conf.d')
# no transparent huge pages for programs' own memory (see the file), on every device
install_data('tmpfiles.d/vibeos-hugepages.conf', install_dir: prefix / 'lib' / 'tmpfiles.d')
test('hugepages', find_program('tests/hugepages.sh'), args: [meson.current_source_dir(), meson.current_build_dir()])
# the phone's and the docked desktop's shells without X11 (see systemd-user/org.gnome.Shell@vibeos.service.d)
install_data('vibeos-shell', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
install_data('systemd-user/org.gnome.Shell@vibeos.service.d/60-vibeos-no-x11.conf',
             install_dir: systemd_user / 'org.gnome.Shell@vibeos.service.d')
install_data('systemd-user/org.gnome.Shell@user.service.d/60-vibeos-no-x11.conf',
             install_dir: systemd_user / 'org.gnome.Shell@user.service.d')
test('no-x11', find_program('tests/no-x11.sh'), args: [meson.current_source_dir(), meson.current_build_dir()])
# GNOME's smartcard, USB protection and sharing daemons skipped on a phone, which has nothing for them (see the files)
foreach u : ['Smartcard', 'UsbProtection', 'Sharing']
  install_data('systemd-user/org.gnome.SettingsDaemon.' + u + '.service.d/50-vibeos.conf',
               install_dir: systemd_user / ('org.gnome.SettingsDaemon.' + u + '.service.d'))
endforeach
# IBus without its emoji and Unicode picker, a GTK 3 window at every login (see the file)
install_data('systemd-user/org.freedesktop.IBus.session.GNOME.service.d/50-vibeos.conf',
             install_dir: systemd_user / 'org.freedesktop.IBus.session.GNOME.service.d')
# no file indexer on a phone (see the file)
install_data('systemd-user/localsearch-3.service.d/50-vibeos.conf', install_dir: systemd_user / 'localsearch-3.service.d')
test('idle-services', find_program('tests/idle-services.sh'), args: [meson.current_source_dir(), meson.current_build_dir()])

# bluetoothd without its autopair plugin (every pairing is the user's) and PAN, obexd with Object Push its only server
# (see the files); check-bluetooth.py, the image's check of them, run on a made-up system with this machine's BlueZ
install_data('systemd-system/bluetooth.service.d/50-vibeos.conf', install_dir: systemd_system / 'bluetooth.service.d')
install_data('systemd-user/obex.service.d/50-vibeos.conf', install_dir: systemd_user / 'obex.service.d')
# GNOME's org.freedesktop.ScreenSaver proxy skipped where VibeOS's shell serves it (see the file)
install_data('systemd-user/org.gnome.SettingsDaemon.ScreensaverProxy.service.d/50-vibeos.conf',
             install_dir: systemd_user / 'org.gnome.SettingsDaemon.ScreensaverProxy.service.d')
test('bluetooth-dropins', find_program('tests/bluetooth-dropins.sh'), args: [meson.current_source_dir()],
     timeout: 120)  # 13-21 s in an emulated (qemu) arm64 build, more on a loaded host
# iio-sensor-proxy started again when it crashes (the Xiaomi Pad 5's died of SIGSEGV as Compass opened, 12-19, and
# nothing started it again: no rotation, no auto brightness); a service that keeps dying is left stopped (see the file).
# The test runs services of the user's own systemd with its settings, skipped where there is none (a package build)
install_data('systemd-system/iio-sensor-proxy.service.d/40-vibeos.conf',
             install_dir: systemd_system / 'iio-sensor-proxy.service.d')
test('iio-sensor-proxy-restart', find_program('tests/iio-sensor-proxy-restart.sh'), args: [meson.current_source_dir()],
     timeout: 120, is_parallel: false)
# a car's hands-free kit gets the phone's calls from ModemManager (PipeWire's HFP gateway), and an app's call
# (call-routing.lua); a Bluetooth microphone is never the default one; a web page plays at its own volume
install_data('wireplumber/60-vibeos-bluetooth.conf', 'wireplumber/60-vibeos-no-v4l2.conf',
             'wireplumber/60-vibeos-web-volume.conf', 'wireplumber/61-vibeos-call-routing.conf',
             install_dir: datadir / 'wireplumber' / 'wireplumber.conf.d')
install_data('wireplumber/scripts/vibeos/call-routing.lua', 'wireplumber/scripts/vibeos/ducking.lua',
             install_dir: datadir / 'wireplumber' / 'scripts' / 'vibeos')
test('sim-apn', find_program('tests/sim-apn.sh'), args: [meson.current_source_dir()])
test('call-routing', find_program('tests/call-routing.sh'), args: [meson.current_source_dir()],
     timeout: 300)  # 72-81 s in an emulated (qemu) arm64 build, over 120 s on a loaded host
# the car's sound as on Android, with pipewire-pulse and GStreamer apps (the assistant, the directions, the browser,
# a call) for a car with both profiles, one with hands-free only, a headset and none. Under qemu-user (the package
# build on a PC) it would take a quarter of an hour, and is skipped unless CAR_AUDIO_EMULATED=1 (tests/car-audio.sh)
test('car-audio', find_program('tests/car-audio.sh'),
     args: [meson.current_source_dir(), meson.current_source_dir() / '..' / 'sandbox'], timeout: 1800,
     is_parallel: false)

# VibeOS as a session a display manager offers (gdm/): GNOME's own session with the shell in the vibeos
# mode, whose differences are the extension, always on, and lockedStartup: the shell shows nothing until the
# extension's lock screen is up (patches/gnome-shell/0006; a shell without it ignores the key)
install_data('gdm/vibeos.json', install_dir: datadir / 'gnome-shell' / 'modes')
install_data('gdm/vibeos.session', install_dir: datadir / 'gnome-session' / 'sessions')
install_data('gdm/vibeos.session.conf', install_dir: systemd_user / 'gnome-session@vibeos.target.d')
install_data('gdm/vibeos.desktop', install_dir: datadir / 'wayland-sessions')
# the VibeOS logo as the user's picture while they have chosen none (see vibeos-default-face): the picture, and the
# oneshot every VibeOS session starts (gdm/vibeos-default-face.conf) before its shell
install_data('faces/vibeos.png', install_dir: datadir / 'pixmaps' / 'faces')
install_data('vibeos-default-face', install_dir: libexecdir, install_mode: 'rwxr-xr-x')
configure_file(input: 'vibeos-default-face.service', output: 'vibeos-default-face.service', command: local_paths,
               capture: true, install_dir: systemd_user)
install_data('gdm/vibeos-default-face.conf', install_dir: systemd_user / 'gnome-session@vibeos.target.d')
test('default-face', find_program('tests/default-face.sh'), args: [meson.current_source_dir()])
# the standard folders keep their English names in every language, and nothing asks to rename them after a language
# change (see the files)
install_data('systemd-user/xdg-user-dirs.service.d/50-vibeos.conf', install_dir: systemd_user / 'xdg-user-dirs.service.d')
# the desktop portals restarted when they fail or hang at start (a shell crash left Weather and Settings on their splash)
foreach unit : ['xdg-desktop-portal', 'xdg-desktop-portal-gnome', 'xdg-desktop-portal-gtk']
  install_data('systemd-user/' + unit + '.service.d/50-vibeos.conf', install_dir: systemd_user / (unit + '.service.d'))
endforeach

install_data('systemd-user/user-dirs-update-gtk.service.d/50-vibeos.conf',
             install_dir: systemd_user / 'user-dirs-update-gtk.service.d')
# GNOME's own screen lock off: the keyguard is the lock screen (see the file)
install_data('90_vibeos.gschema.override', install_dir: datadir / 'glib-2.0' / 'schemas')
# GNOME's own fingerprint login and unlock off: only the lock screen and Settings claim the sensor (see the file)
test('fingerprint-login-screen', find_program('tests/fingerprint-login-screen.sh'),
     args: [meson.current_source_dir(), meson.current_build_dir()])
# the session's default apps: App Installer for .deb files, Files for folders, the Gallery for pictures, Documents for
# PDFs and comic books (see the file)
install_data('gnome-mimeapps.list', install_dir: get_option('sysconfdir') / 'xdg')
# pictures and documents open in the Gallery and Documents, over Debian's list, as GLib resolves them (gio)
gio_tool = find_program('gio', required: false)
if gio_tool.found()
  test('default-viewers', find_program('tests/default-viewers.sh'), args: [meson.current_source_dir()], timeout: 120)
endif
# the file chooser of every app is Files' (apps/files/data/vibeos.Files.portal)
install_data('gnome-portals.conf', install_dir: get_option('sysconfdir') / 'xdg-desktop-portal')
