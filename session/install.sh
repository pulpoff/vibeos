#!/bin/sh
# Installs the session files on the phone (as root): the session unit (and vibeos-session-language, which starts it
# in the user's language), the shell's drop-in, the input boost (its binary from the build:
# /usr/local/sbin/input-boost), the lock screen's PAM service (for /usr/local/libexec/vibeos-auth),
# the session's environment (libspongy's density) and the dock switcher (vibeos-dock, its unit and udev rule, and the
# docked desktop's session unit), sim-apn (a mobile data profile for every new SIM) and vibeos-wakeup (wakes the phone
# for alarm clocks; its binary from the build: /usr/local/sbin/vibeos-wakeup), logind's drop-in that leaves the power
# key's long press to the shell (read at the next boot), and WirePlumber's that give a car's hands-free kit the calls,
# modem calls and an app's, the assistant and the directions (call-routing.lua and ducking.lua, in /usr/local/share),
# and keep a Bluetooth microphone from being the default one (read at the next boot too: never restart PipeWire or
# WirePlumber under the session for it),
# bluetoothd's that leaves every pairing to the user and serves no network (read at the next boot), and obexd's that
# serves Object Push only (read when it starts next).
# VibeOS becomes the session the phone boots into.
set -e
cd "$(dirname "$0")"
install -m 644 vibeos.service gnome-desktop.service vibeos-dock.service input-boost.service sim-apn.service \
    vibeos-wakeup.service /etc/systemd/system/
install -m 755 vibeos-dock sim-apn /usr/local/sbin/
install -D -m 755 vibeos-session-language /usr/local/libexec/vibeos-session-language
install -m 644 71-vibeos-dock.rules /etc/udev/rules.d/
install -m 644 90-vibeos-internal-storage.rules /etc/udev/rules.d/
install -m 644 90-vibeos-nfc.rules /etc/udev/rules.d/
install -m 644 pam.d/vibeos /etc/pam.d/
install -D -m 644 geoclue/50-vibeos-location.conf /etc/geoclue/conf.d/50-vibeos-location.conf
install -m 644 environment.d/60-spongy.conf /etc/environment.d/
install -m 644 vibeos.Wakeup.conf /etc/dbus-1/system.d/
install -m 644 vibeos-neard.conf /etc/dbus-1/system.d/
install -D -m 644 logind.conf.d/vibeos-power-key.conf /etc/systemd/logind.conf.d/vibeos-power-key.conf
install -D -m 644 wireplumber/60-vibeos-bluetooth.conf /etc/wireplumber/wireplumber.conf.d/60-vibeos-bluetooth.conf
install -D -m 644 wireplumber/60-vibeos-web-volume.conf /etc/wireplumber/wireplumber.conf.d/60-vibeos-web-volume.conf
install -D -m 644 wireplumber/61-vibeos-call-routing.conf /etc/wireplumber/wireplumber.conf.d/61-vibeos-call-routing.conf
install -D -m 644 wireplumber/scripts/vibeos/call-routing.lua /usr/local/share/wireplumber/scripts/vibeos/call-routing.lua
install -D -m 644 wireplumber/scripts/vibeos/ducking.lua /usr/local/share/wireplumber/scripts/vibeos/ducking.lua
install -D -m 644 systemd-system/bluetooth.service.d/50-vibeos.conf /etc/systemd/system/bluetooth.service.d/50-vibeos.conf
install -D -m 644 systemd-system/neard.service.d/50-vibeos.conf /etc/systemd/system/neard.service.d/50-vibeos.conf
install -D -m 644 systemd-user/obex.service.d/50-vibeos.conf /etc/systemd/user/obex.service.d/50-vibeos.conf
for unit in xdg-desktop-portal xdg-desktop-portal-gnome xdg-desktop-portal-gtk; do
    install -D -m 644 systemd-user/$unit.service.d/50-vibeos.conf /etc/systemd/user/$unit.service.d/50-vibeos.conf
done
install -D -m 644 systemd-user/org.gnome.SettingsDaemon.ScreensaverProxy.service.d/50-vibeos.conf \
	/etc/systemd/user/org.gnome.SettingsDaemon.ScreensaverProxy.service.d/50-vibeos.conf
install -d /etc/systemd/user/org.gnome.Shell@.service.d
install -m 644 org.gnome.Shell@.service.d/50-mobile.conf /etc/systemd/user/org.gnome.Shell@.service.d/
systemctl reload dbus
systemctl daemon-reload
systemctl enable input-boost.service vibeos.service vibeos-dock.service sim-apn.service vibeos-wakeup.service
