project('vibeos-settings', 'c', version: '0.2', default_options: ['warning_level=2', 'c_std=gnu11'])
add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers', language: 'c')
add_project_arguments('-DNS_VERSION="@0@"'.format(meson.project_version()), language: 'c')
add_project_arguments('-DGETTEXT_PACKAGE="vibeos-settings"',
                      '-DLOCALEDIR="@0@"'.format(get_option('prefix') / get_option('localedir')), language: 'c')
# the keyring helper the pattern dialog runs, where this project installs it
add_project_arguments('-DNS_REKEY="@0@"'.format(get_option('prefix') / get_option('libexecdir') / 'vibeos-keyring-rekey'),
                      language: 'c')
# and the helper that sets the new password (through pkexec)
add_project_arguments('-DNS_SET_PASSWORD="@0@"'.format(get_option('prefix') / get_option('libexecdir') /
                                                       'vibeos-set-own-password'), language: 'c')
# and the one that turns OpenSSH's server on and off (through pkexec: src/vibeos-ssh.c)
add_project_arguments('-DNS_SSH="@0@"'.format(get_option('prefix') / get_option('libexecdir') / 'vibeos-ssh'),
                      language: 'c')
# and the one that makes the screen lock Swipe (through pkexec; vibeos-daemons has it, auth/vibeos-set-screen-lock.c)
add_project_arguments('-DNS_SET_SCREEN_LOCK="@0@"'.format(get_option('prefix') / get_option('libexecdir') /
                                                          'vibeos-set-screen-lock'), language: 'c')
# the user's picture while they have chosen none (vibeos-session's, session/faces): Users shows it when it cannot read
# the one AccountsService gives
add_project_arguments('-DNS_FACE="@0@"'.format(get_option('prefix') / get_option('datadir') / 'pixmaps' / 'faces' /
                                               'vibeos.png'), language: 'c')

gnome = import('gnome')
i18n = import('i18n')
fs = import('fs')
cc = meson.get_compiler('c')
deps = [dependency('gtk4', version: '>= 4.14'), dependency('vibeos-1'),
        # App Installer's sheet over Settings' window, for an uninstall (xdg-foreign)
        dependency('gtk4-wayland', required: false),
        dependency('json-glib-1.0'), dependency('goa-backend-1.0'), dependency('gio-unix-2.0'), dependency('gmodule-2.0'),
        # the colour swatches show what the theme engine makes of each seed
        dependency('tonal-1'),
        dependency('libnm'), dependency('libdrm'), dependency('libpulse-mainloop-glib'),
        # the account pages check a server the way GOA's dialogs do (libsoup), and hand Kerberos passwords to
        # goa-identity-service the way GOA does (gcr's secret exchange)
        dependency('libsoup-3.0'), dependency('gcr-4'),
        # the pattern dialog checks the current password the way the lock screen does
        cc.find_library('pam'), cc.find_library('m', required: false),
        # Fingerprint asks polkit for fprintd's enrolment action, and answers it for a PIN just set (ns-fpauth.c)
        dependency('polkit-gobject-1'), dependency('polkit-agent-1')]
# the lists scroll the way the launcher's drawer does (VibeOS's libspongy), where it is installed
spongy = dependency('spongy-gtk-1', required: false)
if spongy.found()
  deps += spongy
  add_project_arguments('-DHAVE_SPONGY', language: 'c')
endif
resources = gnome.compile_resources('ns-resources', 'src/vibeos-settings.gresource.xml', source_dir: 'src')

# the displays as mutter has them and the configurations Display asks it for: the app's and the tests'
gio = dependency('gio-2.0')
monitors = static_library('monitors', 'src/ns-monitors.c', dependencies: [gio, cc.find_library('m', required: false)])
mobile_modes = static_library('mobile-modes', 'src/ns-mobile-modes.c', dependencies: gio)
# which IPv6 address a network's page shows, a static address's checks, and the SSH row's links: the app's and the
# tests'
ip = static_library('ip', 'src/ns-ip.c', dependencies: gio)
# a wired network's profile as its details page reads and saves it (libnm): the app's and the tests'
libnm = dependency('libnm')
wired = static_library('wired', 'src/ns-wired.c', link_with: ip, dependencies: [gio, libnm])
# an access point name (a mobile data profile) as the SIMs page's editor reads and saves it (libnm): the app's and the
# tests'
apn = static_library('apn', 'src/ns-apn.c', dependencies: [gio, libnm])

# the languages the Language page offers: English and those of po/LINGUAS, the list the translations are made and
# checked by (update-po.py, check-po.py), read here so that there is no second copy of it; a change to it
# reconfigures. The app's and the tests'.
linguas = []
foreach line : fs.read('po/LINGUAS').split('\n')
  if not line.strip().startswith('#')
    linguas += line.split()
  endif
endforeach
languages = static_library('languages', 'src/ns-languages.c', dependencies: [gio, dependency('icu-uc')],
                           c_args: '-DNS_LINGUAS="@0@"'.format(' '.join(linguas)))

# whether there is a vibration motor (what the keyboard and volume sounds default to): the app's and the tests'
motor = static_library('motor', 'src/ns-motor.c', dependencies: gio)
# the fonts Wallpaper and style offers in the language it is in: the app's and the tests'
fontconfig = dependency('fontconfig')
fonts = static_library('fonts', 'src/ns-fonts.c', dependencies: [gio, fontconfig])
# what holding the power key does (Press & hold power button): the app's and the tests'
power_hold = static_library('power-hold', 'src/ns-power-hold.c', dependencies: gio)
# when the sliders of Sound and vibration preview their values, and what with: the app's and the tests'
preview = static_library('preview', 'src/ns-preview.c', dependencies: gio)
# a change of the screen lock in two steps, the login keyring only once the root side said yes: the app's and the tests'
lockstep = static_library('lockstep', 'src/ns-lockstep.c', dependencies: gio)
# the user's picture made the way AccountsService keeps it, and set or taken away there: the app's and the tests'
pixbuf = dependency('gdk-pixbuf-2.0')
avatar = static_library('avatar', 'src/ns-avatar.c', dependencies: [gio, pixbuf])
# the unlock pattern's dots as the lock screen joins them, and its tick for each: the app's and the tests'
dots = static_library('dots', 'src/ns-dots.c', dependencies: gio)
# the PIN pad's fingers, each its own: the app's and the tests'
touches = static_library('touches', 'src/ns-touches.c', dependencies: gio)
# Fingerprint: Android's rules for the enrolment and the names (the app's and the tests'), and fprintd's D-Bus API
fpmodel = static_library('fpmodel', 'src/ns-fpmodel.c', dependencies: [gio, cc.find_library('m', required: false)])
fprint = static_library('fprint', 'src/ns-fprint.c', dependencies: gio)

# the sounds to pick from, their names and the defaults (vibeos-sounds, sounds/lib in the source): Sound's pickers
sounds_inc = include_directories('../../sounds/lib')
sounds = static_library('sounds', '../../sounds/lib/vibeos-sounds.c', include_directories: sounds_inc,
                        dependencies: gio)

# Data usage's figures as the pages show them (sizes, the daemon's replies, a typed warning): the app's and the tests'
datausage_model = static_library('datausage-model', 'src/ns-datausage-model.c', dependencies: gio)

executable('vibeos-settings',
  'src/main.c', 'src/ns-ui.c', 'src/ns-pages.c', 'src/ns-parallax.c', 'src/ns-net.c', 'src/ns-bt.c',
  'src/ns-sound.c', 'src/ns-apps.c', 'src/ns-shell.c', 'src/ns-pattern.c', 'src/ns-privacy.c', 'src/ns-system.c',
  'src/ns-displays.c', 'src/ns-caps.c', 'src/ns-charge.c', 'src/ns-accounts.c', 'src/ns-accounts-net.c',
  'src/ns-perms.c', 'src/ns-buttons.c', 'src/ns-ssh.c', 'src/ns-fingerprint.c', 'src/ns-fpauth.c',
  'src/ns-datausage.c', 'src/ns-datachart.c',
  resources,
  link_with: [monitors, motor, mobile_modes, ip, wired, apn, fonts, languages, power_hold, preview, lockstep, dots, touches,
              sounds, avatar, fpmodel, fprint, datausage_model],
  include_directories: sounds_inc,
  dependencies: deps,
  install: true)
test('monitors', executable('test-monitors', 'tests/test-monitors.c', link_with: monitors, dependencies: gio,
                            c_args: '-DTEST_DATA="@0@"'.format(meson.current_source_dir() / 'tests')))
test('motor', executable('test-motor', 'tests/test-motor.c', link_with: motor, dependencies: gio))
test('datausage-model', executable('test-datausage-model', 'tests/test-datausage-model.c', link_with: datausage_model,
                                   dependencies: gio))
test('preview', executable('test-preview', 'tests/test-preview.c', link_with: preview, dependencies: gio))
test('mobile-modes', executable('test-mobile-modes', 'tests/test-mobile-modes.c', link_with: mobile_modes,
                                dependencies: gio))
test('ip', executable('test-ip', 'tests/test-ip.c', link_with: ip, dependencies: gio))
# a wired network's profile read, saved and activated again through libnm, against a stand-in NetworkManager on a
# D-Bus of the test's own (skipped without dbus-daemon or python3-gi)
standin = files('tests/standin.py')
test('wired', find_program('sh'),
     args: [files('tests/wired.sh'), executable('test-wired', 'tests/test-wired.c', link_with: wired,
                                                dependencies: [gio, libnm]), standin],
     timeout: 600)
# an access point name's fields, authentication type and APN protocol in and out of a profile, the form's checks, and
# everything else of the profile kept
test('apn', executable('test-apn', 'tests/test-apn.c', link_with: apn, dependencies: [gio, libnm]))
# and saved, edited (its other secrets kept, activated again where it was in use) and deleted through libnm, against
# the stand-in NetworkManager (wired.sh starts it; skipped without dbus-daemon or python3-gi)
test('apn-nm', find_program('sh'),
     args: [files('tests/wired.sh'), executable('test-apn-nm', 'tests/test-apn-nm.c', link_with: apn,
                                                dependencies: [gio, libnm]), standin],
     timeout: 600)
fonts_conf = configuration_data()
fonts_conf.set('ROBOTO', meson.current_source_dir() / '..' / '..' / 'libvibeos' / 'fonts')
fonts_conf.set('MONO', meson.current_source_dir() / '..' / 'camera' / 'data' / 'fonts')
fonts_conf.set('SANSFLEX', meson.current_source_dir() / '..' / '..' / 'fonts' / 'sansflex')
fonts_conf.set('CACHE', meson.current_build_dir() / 'test-fonts-cache')
test('fonts', executable('test-fonts', 'tests/test-fonts.c', link_with: fonts, dependencies: [gio, fontconfig]),
     env: ['FONTCONFIG_FILE=' + configure_file(input: 'tests/fonts.conf.in', output: 'test-fonts.conf',
                                               configuration: fonts_conf).full_path()])
# and a new language resetting Vibe's own pick of one, against Vibe's schema where the source tree has it
dictate_schema = meson.current_source_dir() / '..' / 'dictate' / 'data' / 'vibeos.Dictate.gschema.xml'
test('languages', executable('test-languages', 'tests/test-languages.c', link_with: languages,
                             dependencies: [gio, dependency('vibeos-1')],
                             c_args: ['-DTEST_LINGUAS="@0@"'.format(meson.current_source_dir() / 'po' / 'LINGUAS'),
                                      '-DTEST_DICTATE_SCHEMA="@0@"'.format(fs.exists(dictate_schema) ? dictate_schema
                                                                                                    : '')]))
# what holding the power key does, against the shell's schema where the source tree has it: the choices, the default
shell_schema = meson.current_source_dir() / '..' / '..' / 'vibeos-launcher' / 'data' / 'vibeos.Shell.gschema.xml'
test('power-hold', executable('test-power-hold', 'tests/test-power-hold.c', link_with: power_hold, dependencies: gio,
                              c_args: '-DTEST_SHELL_SCHEMA="@0@"'.format(fs.exists(shell_schema) ? shell_schema : '')))
test('lockstep', executable('test-lockstep', 'tests/test-lockstep.c', link_with: lockstep, dependencies: gio))
# the user's picture: made square and small enough, which file is shown, and set and taken away through the stand-in
# AccountsService on a D-Bus of the test's own (that part skipped without dbus-daemon or python3-gi)
test('avatar', find_program('sh'),
     args: [files('tests/avatar.sh'), executable('test-avatar', 'tests/test-avatar.c', link_with: avatar,
                                                 dependencies: [gio, pixbuf]), standin],
     timeout: 300)
# the pattern's dots and ticks, against a stand-in feedbackd on a D-Bus of the test's own (skipped without dbus-daemon)
test('dots', executable('test-dots', 'tests/test-dots.c', link_with: dots, dependencies: gio))
# the PIN pad's fingers: a second one landing before the first lifts is never lost
test('touches', executable('test-touches', 'tests/test-touches.c', link_with: touches, dependencies: gio))
# Fingerprint's rules: the finger a new one takes, the stages and the ring, fprintd's statuses, the names
test('fpmodel', executable('test-fpmodel', 'tests/test-fpmodel.c', link_with: fpmodel, dependencies: gio))
i18n.merge_file(input: 'data/vibeos.Settings.desktop.in', output: 'vibeos.Settings.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: get_option('datadir') / 'applications')
install_data('data/vibeos.Settings.svg', install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps')
# NFC's (Connection preferences, and the shell's notifications of NFC tags), from Android's tile
install_data('data/vibeos-nfc-symbolic.svg',
             install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'status')
install_data('data/vibeos-keyring-rekey', install_dir: get_option('libexecdir'), install_mode: 'rwxr-xr-x')
# Set PIN / Set pattern: the helper that changes the user's own password after checking the current one, run through
# pkexec without a prompt for the active local session only (see src/vibeos-set-own-password.c), and its PAM service
# (in libpam's vendor directory: an administrator's /etc/pam.d/vibeos-set-own-password comes first)
set_own_password = executable('vibeos-set-own-password', 'src/vibeos-set-own-password.c',
                              dependencies: cc.find_library('pam'), install: true,
                              install_dir: get_option('libexecdir'))
# the helper for real, in a user and mount namespace with an /etc of the test's own: a new PIN or pattern takes the user
# out of vibeos-swipe first, and changes nothing when that fails (skipped where unshare cannot make one)
test('set-own-password', find_program('sh'), args: [files('tests/set-own-password.sh'), set_own_password],
     timeout: 120)
policy = configuration_data()
policy.set('libexecdir', get_option('prefix') / get_option('libexecdir'))
configure_file(input: 'data/org.vibeos.set-own-password.policy.in', output: 'org.vibeos.set-own-password.policy',
               configuration: policy, install_dir: get_option('datadir') / 'polkit-1' / 'actions')
install_data('data/50-vibeos-set-own-password.rules', install_dir: get_option('datadir') / 'polkit-1' / 'rules.d')
install_data('data/vibeos-set-own-password.pam', rename: 'vibeos-set-own-password',
             install_dir: get_option('prefix') / 'lib' / 'pam.d')
# the SSH switch (Network and internet): the helper that turns OpenSSH's server on (after the screen lock's PIN or
# pattern) and off through systemd, run through pkexec, polkit's two actions for it, and sshd's settings for logins
ssh_helper = executable('vibeos-ssh', 'src/vibeos-ssh.c', dependencies: gio, install: true,
                        install_dir: get_option('libexecdir'))
configure_file(input: 'data/org.vibeos.ssh.policy.in', output: 'org.vibeos.ssh.policy', configuration: policy,
               install_dir: get_option('datadir') / 'polkit-1' / 'actions')
install_data('data/vibeos-sshd.conf', rename: '50-vibeos.conf',
             install_dir: get_option('sysconfdir') / 'ssh' / 'sshd_config.d')
# the helper against a stand-in systemd on a D-Bus of the test's own (as root in a user, a mount and a PID namespace
# of its own: off ends OpenSSH's processes, the test's stand-ins only), and sshd's own reading of the settings (each
# skipped without what it needs)
test('ssh-helper', find_program('sh'), args: [files('tests/ssh-helper.sh'), ssh_helper, standin], timeout: 600)
test('sshd-conf', find_program('sh'), args: [files('tests/sshd-conf.sh'), files('data/vibeos-sshd.conf')])
# D-Bus activation (DBusActivatable=true): whatever opens a page through GApplication's "launch-panel" action,
# GNOME's way of opening a Settings panel, starts the app when it is not running
service = configuration_data()
service.set('bindir', get_option('prefix') / get_option('bindir'))
configure_file(input: 'data/vibeos.Settings.service.in', output: 'vibeos.Settings.service',
               configuration: service, install_dir: get_option('datadir') / 'dbus-1' / 'services')

# VibeOS Settings replaces GNOME Settings (gnome-control-center): GNOME's desktop files (the app's, and one per panel,
# which GNOME Shell's menus open), its name on the session bus (src/main.c answers it) and its command all open
# VibeOS Settings, at the panel's page
gnome_panels = ['about', 'applications', 'background', 'bluetooth', 'color', 'datetime', 'display', 'keyboard',
                'mouse', 'multitasking', 'network', 'notifications', 'online-accounts', 'power', 'printers', 'privacy',
                'region', 'search', 'sharing', 'sound', 'system', 'thunderbolt', 'universal-access', 'users', 'wacom',
                'wellbeing', 'wifi', 'wwan']
# the page a panel's desktop file opens, where it is not the panel's own name: GNOME Shell opens "network" for VPN,
# wired and Bluetooth network settings (Network and VPN), the quick-settings airplane tile for Connections
panel_pages = {'network': 'vpn'}
foreach panel : gnome_panels
  panel_conf = configuration_data()
  panel_conf.set('panel', panel)
  panel_conf.set('page', panel_pages.get(panel, panel))
  panel_in = configure_file(input: 'data/gnome-panel.desktop.in', output: 'gnome-@0@-panel.desktop.in'.format(panel),
                            configuration: panel_conf)
  i18n.merge_file(input: panel_in, output: 'gnome-@0@-panel.desktop'.format(panel), type: 'desktop', po_dir: 'po',
                  install: true, install_dir: get_option('datadir') / 'applications')
endforeach
i18n.merge_file(input: 'data/org.gnome.Settings.desktop.in', output: 'org.gnome.Settings.desktop', type: 'desktop',
                po_dir: 'po', install: true, install_dir: get_option('datadir') / 'applications')
configure_file(input: 'data/org.gnome.Settings.service.in', output: 'org.gnome.Settings.service',
               configuration: service, install_dir: get_option('datadir') / 'dbus-1' / 'services')
install_data('data/gnome-control-center', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')

# the translations, and their checks
subdir('po')
