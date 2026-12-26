# The vibeos GNOME Shell extension, installed system-wide (debian/: gnome-shell-extension-vibeos).
# Its own project, like libvibeos and the apps. Everything in this directory is the extension except the generators in
# tools/ (vd2js.py, l3icons.py: they read an Android source tree; fa2js.py, Font Awesome's SVGs), Python's caches and
# COPYING (the GPL-2.0's text; the package's copyright file carries the licence).
project('gnome-shell-extension-vibeos', version: '0.1.0', meson_version: '>= 1.0')

uuid = 'shell@vibeos'
extdir = get_option('datadir') / 'gnome-shell' / 'extensions' / uuid
bindir = get_option('prefix') / get_option('bindir')

install_subdir('.', install_dir: extdir, strip_directory: true,
  exclude_directories: ['tools', 'tests', 'po', '__pycache__'],
  exclude_files: ['meson.build', 'home.js', 'appmem.py', 'sounds/README', 'COPYING'])

# appmem.py runs as a program of its own (recents.js)
install_data('appmem.py', install_dir: extdir, install_mode: 'rwxr-xr-x')

# home.js starts the launcher by its path; a hand-installed launcher lives in /usr/local, the packaged one in bindir
configure_file(input: 'home.js', output: 'home.js', install_dir: extdir,
  command: ['sed', '-e', 's|/usr/local/bin/vibeos-launcher|' + bindir + '/vibeos-launcher|', '@INPUT@'], capture: true)

# the power key's handlers driven directly, never with a real key (tests/power-keys.sh); needs gjs and a D-Bus daemon.
# Alone: its chords are 250 ms apart, which tests running beside it on a loaded machine can stretch. About 15 s of
# waits, four times that under emulation (VIBEOS_TEST_EMULATED)
gjs = find_program('gjs', required: false)
dbus_run_session = find_program('dbus-run-session', required: false)
if gjs.found() and dbus_run_session.found()
  test('power-keys', find_program('tests/power-keys.sh'), args: [meson.current_source_dir()], timeout: 300,
    is_parallel: false)
endif

# every lock that comes through GNOME Shell (logind's Lock, its lock action, its dialog, its idle path,
# org.gnome.ScreenSaver) goes to the VibeOS keyguard, never to GNOME's own lock screen, and org.gnome.ScreenSaver stays
# the extension's across a disable and enable (tests/lock-route.sh); needs gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('lock-route', find_program('tests/lock-route.sh'), args: [meson.current_source_dir(), meson.current_build_dir()],
    timeout: 60)
endif

# the Bluetooth agent, trust after pairing and reconnection against a BlueZ stand-in (tests/bt-agent.sh); needs gjs and a
# D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('bt-agent', find_program('tests/bt-agent.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# the keyboard's click and the volume sound (sounds.js): the motor, the defaults, what is held ready and when, what is
# left out, the connection, the compositor's player without GStreamer, when they are silent, the throttle, the calls,
# a Backspace with nothing to delete and the keyboard's stream, against stand-ins on a bus of the test's own
# (tests/sounds.sh); needs gjs and a D-Bus daemon
glib_compile_schemas = find_program('glib-compile-schemas', required: false)
if gjs.found() and dbus_run_session.found() and glib_compile_schemas.found()
  test('sounds', find_program('tests/sounds.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# the volume keys from mutter's bindings to the sink, through the volume dialog, its grabs and the chord: up and down
# right after the extension is disabled and enabled again, gnome-settings-daemon's keys given back on a disable (through
# dconf too, where it is installed), quick presses against a server that answers late (tests/volume-keys.sh); needs
# gjs and a D-Bus daemon. Alone: a press must land while the panel slides out. About 20 s of waits, four times that
# under emulation
if gjs.found() and dbus_run_session.found() and glib_compile_schemas.found()
  test('volume-keys', find_program('tests/volume-keys.sh'), args: [meson.current_source_dir()], timeout: 300,
    is_parallel: false)
endif

# the notifications' sounds (notifysound.js): what plays (the chosen sound, the default, an app's own file, None) and
# when it is silent, on a stand-in message tray (tests/notify-sound.sh); needs gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found() and glib_compile_schemas.found()
  test('notify-sound', find_program('tests/notify-sound.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# a tablet's lock and unlock sounds (locksound.js) and units.js's deviceIsTablet(): none for the lock the session starts
# in or for waking to the lock screen, one per lock and per unlock as each starts, held ready while they can be wanted,
# none on a phone until its owner turns them on (a docked one too), the switch and the silence rules, on a stand-in
# keyguard and power
# (tests/lock-sound.sh); needs gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found() and glib_compile_schemas.found()
  test('lock-sound', find_program('tests/lock-sound.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# the charger's plug and unplug sounds off with libcanberra's .disabled files (chargesound.js), in a temporary data
# directory against the real schema (tests/charging-sound.sh); needs gjs
if gjs.found() and glib_compile_schemas.found()
  test('charging-sound', find_program('tests/charging-sound.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# fingerprint unlock (fingerprint.js) on a stand-in keyguard and power against a stand-in fprintd on the test's own bus:
# the device held only while the lock screen is up with the screen on, fprintd's cancel (VerifyStop's verify-no-match)
# never counted, the 5 / 20 lockouts, the PIN after a restart, a lockdown and 72 h (tests/fingerprint-unlock.sh); needs
# gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('fingerprint-unlock', find_program('tests/fingerprint-unlock.sh'), args: [meson.current_source_dir()],
    timeout: 120)
endif

# units.js's device class kept across Display size steps made while the shell runs: a phone at 150 % (720 dp) stays a
# phone, and its shade's layout a phone's, until the next start (tests/scale-class.sh); needs gjs
if gjs.found()
  test('scale-class', find_program('tests/scale-class.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the Material top shade's maths and its layout (shadematerial.js, shadelayout.js) against what a POCO X3 NFC showed
# frame by frame (tests/shade-material.sh); needs gjs. Its run in a whole shell is tests/shade-material-shell.sh, not
# run here (it starts one)
if gjs.found()
  test('shade-material', find_program('tests/shade-material.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the click and the volume sound held ready and really played, through a PipeWire of the test's own with two null
# sinks, each recorded (tests/sounds-pipewire.sh): what is heard where, and that no tap, step or letting go costs the
# main loop 25 ms; needs PipeWire, WirePlumber, pipewire-pulse and GStreamer (pulsesink, the Ogg and Vorbis decoders),
# and is skipped without them. Alone: what it records and how long a play takes are what it checks
if gjs.found() and dbus_run_session.found()
  test('sounds-pipewire', find_program('tests/sounds-pipewire.sh'), args: [meson.current_source_dir()], timeout: 180,
    is_parallel: false)
endif

# a tablet's lock sound held ready (readysound.js) through the same private PipeWire (tests/lock-sound-pipewire.js):
# the output still suspends while it is held, making and playing it do not wait on the main loop, its first sample
# soon after play(), 6 dB down; needs GStreamer (pulsesink, pulsesrc, the Ogg and Vorbis decoders) too, and is skipped
# without it. Alone, as sounds-pipewire
if gjs.found() and dbus_run_session.found()
  test('lock-sound-pipewire', find_program('tests/sounds-pipewire.sh'),
    args: [meson.current_source_dir(), 'lock-sound-pipewire.js'], timeout: 180, is_parallel: false)
endif

# how long the keyboard's click takes to be heard held ready, and libcanberra's as it was played before, with the
# keyboard's stream of silence (sounds.js ClickStream), through the same private PipeWire (tests/key-click-latency.js):
# a measurement, printed, not a check (meson test --benchmark); needs GStreamer's pulsesrc too, and is skipped without
# it
if gjs.found() and dbus_run_session.found()
  benchmark('key-click-latency', find_program('tests/sounds-pipewire.sh'),
    args: [meson.current_source_dir(), 'key-click-latency.js'], timeout: 300)
endif

# what a Back button is called in an app's language, from catalogs it compiles (tests/back-names.sh); needs gjs and
# msgfmt. Its question asked of a real app over a real accessibility bus is tests/back-probe.sh, not run here (it
# starts a compositor).
msgfmt = find_program('msgfmt', required: false)
if gjs.found() and msgfmt.found()
  test('back-names', find_program('tests/back-names.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# Home's rule and a window asking for attention, with GNOME Shell's stand-ins (tests/home-attention.sh); needs gjs
if gjs.found()
  test('home-attention', find_program('tests/home-attention.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a window that maps by itself while recents is up becomes a card and recents stays (a call still takes the screen), and
# an Android app's close is never a SIGKILL, on recents.js with GNOME Shell's stand-ins (tests/recents-arrivals.sh);
# needs gjs. About 7 s (KILL_MS is waited out once)
if gjs.found()
  test('recents-arrivals', find_program('tests/recents-arrivals.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# a window's own orientation, its toplevel tag over its app's desktop file (tests/rotation-tag.sh); needs gjs
if gjs.found()
  test('rotation-tag', find_program('tests/rotation-tag.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# Android's rotation suggestion with the orientation lock on: when the accelerometer is claimed for it, when the button
# shows, its corner for each way the phone is held, its timeout, a tap turning the panel with the lock kept, the lock
# screen, the phone lying flat, a tablet, against a stand-in iio-sensor-proxy and DisplayConfig on a bus of the test's
# own (tests/rotation-suggest.sh); needs gjs and a D-Bus daemon. Its pictures: tests/rotate-button.sh (a whole shell)
if gjs.found() and dbus_run_session.found()
  test('rotation-suggest', find_program('tests/rotation-suggest.sh'), args: [meson.current_source_dir()],
    timeout: 180)
endif

# iio-sensor-proxy gone and started again (it crashed on the Xiaomi Pad 5, 12-19): the panel kept as it is (mutter
# turned a tablet lying in landscape back to portrait), the first readings after it is back turning nothing until one
# has held, the rule's own claims made again (tests/rotation-restart.sh); needs gjs, a D-Bus daemon and
# glib-compile-schemas
if gjs.found() and dbus_run_session.found() and glib_compile_schemas.found()
  test('rotation-restart', find_program('tests/rotation-restart.sh'), args: [meson.current_source_dir()],
    timeout: 120)
endif

# the apps' idle inhibitors as the screen's timeout counts them (an app's only while it is in front; a film playing,
# the Phone, Navi, the shell's own always) and the shell's org.freedesktop.ScreenSaver (forwarded in the caller's
# app's name), against a stand-in gnome-session and MPRIS player on a bus of the test's own (tests/idle-inhibit.sh);
# needs gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('idle-inhibit', find_program('tests/idle-inhibit.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# the charging label's rule on fake power supply trees (tests/charge-power.sh); needs gjs
if gjs.found()
  test('charge-power', find_program('tests/charge-power.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the AOD's panel on fake DSI trees (the panel's clock or the shell's time, in low power mode) and vibeos.Shell
# AodShowing on a bus of the test's own (tests/aod-showing.sh); needs gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('aod-showing', find_program('tests/aod-showing.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a charger plugged in or out with the screen off, on a tablet and on the phones: the panel stays dark whatever
# gnome-settings-daemon asks of the outputs (its "temporary unidle", an input, a resume) and whichever charging
# animation was picked (it plays only over the lit lock screen), against stand-ins for mutter's power save mode and
# frames and gnome-settings-daemon's power plugin on a bus of the test's own (tests/plug-asleep.sh); needs gjs and a
# D-Bus daemon. About 50 s of waits, four times that under emulation (VIBEOS_TEST_EMULATED)
if gjs.found() and dbus_run_session.found()
  test('plug-asleep', find_program('tests/plug-asleep.sh'), args: [meson.current_source_dir()], timeout: 300)
endif

# the screen off at the ear in a call: when the proximity sensor is claimed (the call, its sound's route, the screen
# awake, a tablet, no sensor), near and far, the power key's way out, the sensor or the Phone's service going, against
# stand-ins for iio-sensor-proxy and the Phone's service on a bus of the test's own; and power.js's cover() on
# GNOME Shell stand-ins (tests/proximity.sh); needs gjs and a D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('proximity', find_program('tests/proximity.sh'), args: [meson.current_source_dir()], timeout: 120)
endif

# the LAN and the VPN: state.js's ethernet and vpn on a stand-in NetworkManager client; the status bar's icons drawn
# on the S10e's, the S20 FE's and a tablet's bars, nothing past the punch hole or into the notification icons, the rest
# a dot; the Ethernet tile only with an adapter, after Mobile data (tests/lan-status.sh); needs gjs with PangoCairo,
# GdkPixbuf and cairo, else skipped
if gjs.found()
  test('lan-status', find_program('tests/lan-status.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a tablet's app window of its own: its first size and place, its limits, its resize handles and where it goes when
# the screen turns (tests/free-geometry.sh); needs gjs
if gjs.found()
  test('free-geometry', find_program('tests/free-geometry.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the × in the title bars: the layout for each setting, docked and pointer, and the user's own put back
# (tests/closebutton.sh); needs gjs and glib-compile-schemas
if gjs.found() and glib_compile_schemas.found()
  test('closebutton', find_program('tests/closebutton.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a game controller's virtual mouse only while it works a TV: one made at the shell's start held mutter out of touch
# mode, and a phone's panel stopped turning (tests/tvpad.sh); needs gjs
if gjs.found()
  test('tvpad', find_program('tests/tvpad.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# Car's part of the shell with no car: till Car's service is on the bus, no name, no signal, no D-Bus call, no timer,
# nothing on windows or monitors, and a virtual monitor is a display as before (tests/car-idle.sh); needs gjs and a
# D-Bus daemon
if gjs.found() and dbus_run_session.found()
  test('car-idle', find_program('tests/car-idle.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the colour behind the icon a window flies home into, read off the shell's main loop: read on it, a stuck image
# loader froze the shell for a minute (tests/plate-colour.sh); needs gjs and mkfifo
if gjs.found()
  test('plate-colour', find_program('tests/plate-colour.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a media player gone from the bus before the shell's two proxies for it are ready: the second's callback does nothing
# instead of throwing in a promise (an "Unhandled promise rejection" at each of Podcasts' background refreshes), and the
# shell's own callbacks come back on a disable (tests/mpris-guard.sh); needs gjs
if gjs.found()
  test('mpris-guard', find_program('tests/mpris-guard.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a phone's turns as the panel's transforms, on a panel portrait or landscape in its natural orientation
# (tests/rotation-turns.sh); needs gjs
if gjs.found()
  test('rotation-turns', find_program('tests/rotation-turns.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# a phone's shade turned sideways: its two pages' layout and the swipe between them (tests/shade-pages.sh); needs gjs
if gjs.found()
  test('shade-pages', find_program('tests/shade-pages.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the quick settings tiles' order as the edit mode sets it, against the real vibeos.Shell schema, and the edit mode's
# grid and drops (tests/tile-order.sh); needs gjs
if gjs.found()
  test('tile-order', find_program('tests/tile-order.sh'), args: [meson.current_source_dir()], timeout: 60)
endif
# what an NFC tag opens, and what it never does (tests/nfc-records.sh); needs gjs
if gjs.found()
  test('nfc-records', find_program('tests/nfc-records.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the shell's components kept to the session mode, the keyring's dialog off under the lock (tests/componentsync.sh)
if gjs.found()
  test('componentsync', find_program('tests/componentsync.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the brightness kept through a start, a monitor change (a scale, a turn) and an idle dim, no level saved, never a
# backlight at 0, over GNOME Shell's own BrightnessManager on a stand-in EDID-less panel (tests/brightness-keep.sh);
# needs gjs, gresource and glib-compile-schemas, and an installed GNOME Shell of 49 or later to take its
# brightnessManager.js from, else skipped
gresource = find_program('gresource', required: false)
if gjs.found() and gresource.found() and glib_compile_schemas.found()
  test('brightness-keep', find_program('tests/brightness-keep.sh'), args: [meson.current_source_dir()], timeout: 60)
endif
# only the user and auto brightness change the brightness, through iio-sensor-proxy going and coming back: the shell's
# own claim of the light, readings that have held, nothing written with auto off (tests/brightness-auto.sh); the same
# needs and a D-Bus daemon
if gjs.found() and gresource.found() and glib_compile_schemas.found() and dbus_run_session.found()
  test('brightness-auto', find_program('tests/brightness-auto.sh'), args: [meson.current_source_dir()],
    timeout: 180)
  # a shell start keeps the backlight as it is (a saved level put back at one: the S10e's 18 to 102 of 255, the Xiaomi
  # Pad 5 left at 826 of 2047, 12-19), and the shell's own auto brightness on a target of gsd-power's from before the
  # extension is turned off, the backlight back where the shell started; a level of an older VibeOS's that the shell
  # put back on its straight line goes back on the curve (87 of 2047 put back as 357); the first reading that has held
  # as the screen comes on keeps the level, and auto eases from there as the light changes (owner, 11-20); after a
  # start it eases to the user's distance kept from before, as the level found is no one's; auto off moves nothing
  # (tests/brightness-start.js). About 100 s of real eases and waits, 280 s under emulation
  test('brightness-start', find_program('tests/brightness-auto.sh'),
    args: [meson.current_source_dir(), 'brightness-start.js'], timeout: 420)
endif

# the owner's secret (Swipe as root has it in /etc/group, how it is asked for, the count of wrong attempts kept), and the
# admin prompts' flow against stand-ins of polkit's helper, the lock screen and the views (tests/owner-secret.sh,
# tests/auth-flow.sh); need gjs
if gjs.found()
  test('owner-secret', find_program('tests/owner-secret.sh'), args: [meson.current_source_dir()], timeout: 60)
  test('auth-flow', find_program('tests/auth-flow.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the shell in a new language from Settings: its language variables and locale, its polkit agent registered again with
# the new LANG, never while a prompt is up or the session is locked (tests/language-follow.sh); needs gjs. About 15 s:
# the retries are timeout_add_seconds, which GLib may put off by up to a second
if gjs.found()
  test('language-follow', find_program('tests/language-follow.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the lock screen's picture of the wallpaper at rest: made by the launcher once and taken from the cache, a launcher
# that never ends ended after a timeout, and the first picture never held up by it (the boot splash's wait), against a
# stand-in launcher (tests/rest-picture.sh); needs gjs. About 5 s, and nearer 50 s under emulation, where its
# timeouts are stretched four times (VIBEOS_TEST_EMULATED)
if gjs.found()
  test('rest-picture', find_program('tests/rest-picture.sh'), args: [meson.current_source_dir()], timeout: 180)
endif

# the shell's colours following the system theme (Settings' Wallpaper and style) at once: the colours in place, the ones
# baked into actors set again, everything drawn again, vibeos-theme --apply run where the stored palettes are not the
# seed's, High contrast over them; the shell's text in the font picked (vibeos.Interface font) at once; and no palette
# colour baked into an actor as it is made (tests/theme-colors.sh).
# Against libtonal's vibeos-theme when VIBEOS_THEME_TOOL names it (debian/rules: then the colours the shell starts with
# are checked against the default seed's), otherwise a stand-in; needs gjs and glib-compile-schemas. About 11 s on a
# PC, 95 s under qemu-user on a busy one (the package build's), so a timeout for that
if gjs.found() and glib_compile_schemas.found()
  test('theme-colors', find_program('tests/theme-colors.sh'), args: [meson.current_source_dir()], timeout: 600)
endif

# the cover a power off or a restart from the power menu puts over the screen (tests/end-cover.sh): the boot splash's
# pictures on each monitor, the cover up and the input taken before logind is asked, and gone again when it says no;
# needs gjs (and GdkPixbuf's typelib, else skipped)
if gjs.found()
  test('end-cover', find_program('tests/end-cover.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# every name a module uses is declared or imported (tests/undefined-names.sh); needs TypeScript's checker
# TypeScript 5 or later: tests/tsconfig.json's moduleResolution "bundler" is 5.0's (4.x refuses the configuration, and
# 6 no longer reads 4.x's "node"); an older checker leaves the test out
tsc = find_program('tsc', required: false, version: '>= 5.0')
if tsc.found()
  test('undefined-names', find_program('tests/undefined-names.sh'), args: [meson.current_source_dir(), tsc],
       timeout: 900)
endif

# a sculpted look's app icons from the launcher's icon packs (packicon.js), found as the launcher finds them, against
# packs of the test's own (tests/pack-icon.sh); needs gjs. The looks in a whole shell are tests/shade-skins-shell.sh,
# not run here (it starts one, under emulation for the phones' GNOME Shell)
if gjs.found()
  test('pack-icon', find_program('tests/pack-icon.sh'), args: [meson.current_source_dir()], timeout: 60)
endif

# the extension's words in the session's language: the vibeos-shell domain (metadata.json's gettext-domain, l10n.js)
i18n = import('i18n')
subdir('po')
