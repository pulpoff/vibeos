# vibeos-wifi-idle: a Broadcom Wi-Fi chip's power save while the phone is not in use (see vibeos-wifi-idle)
install_data('vibeos-wifi-idle', install_dir: get_option('sbindir'), install_mode: 'rwxr-xr-x')
# against a fake root and stand-ins for iw and the session (python3 only makes the fake bus socket: meson's own)
test('wifi-idle', find_program('sh'), args: [files('tests/wifi-idle-test.sh')], timeout: 150)
