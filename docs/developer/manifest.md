# vibeos-app.yaml

Every VibeOS app project has one, in its top directory. It says what the app is and what it needs. The SDK reads it
(`vibe-sdk check`), and the market will read the same file: what it says is checked, not trusted. This is schema 1.

```yaml
schema: 1

app:
  id: top.example.notes            # reverse-DNS; also the desktop file's name and the GApplication id
  name: Vibe Notes                 # what people see
  version: 1.0.0
  summary: A simple notes application
  description: |                   # optional
    A native notes application for VibeOS.
  category: productivity           # optional; lower case letters and hyphens

publisher:                         # optional while developing; the market requires it
  name: Example Developer
  website: https://example.org
  support: mailto:help@example.org # https:// or mailto:

build:
  system: meson                    # the only one
  target: arm64                    # the only one; the market builds for it
  sdk: ">=0.1"                     # the SDK versions it builds with
  executable: src/notes            # optional; where Meson puts the program, in the build directory

permissions:                       # what the sandbox may give it
  - files
  - network

market:
  icon: assets/icon.png
  screenshots:
    - assets/screenshot-main.png   # at most 8
```

## Rules

| Key | Rule |
|---|---|
| `schema` | `1`. Required. |
| `app.id` | At least two dot-separated parts of ASCII letters, digits and underscores; none starts with a digit; at most 120 characters. No hyphens: the id is also a D-Bus name and, with the dots as slashes, an object path (`/top/example/notes`). The project's directory has this name. Required. |
| `app.name` | 1 to 64 characters, no `"`, `\`, `<`, `>` or `&`: it goes as it is into the desktop file, the AppStream file and a C string. Required. |
| `app.version` | Starts with a digit; letters, digits and `. + ~ -`; at most 64 characters. Required. |
| `app.summary` | 1 to 120 characters, one line. Required. |
| `app.description` | At most 4000 characters, newlines allowed. |
| `app.category` | Lower case letters and hyphens, at most 32. |
| `publisher.*` | `name` as `app.name`; `website` an `https://` address; `support` an `https://` or `mailto:` address. |
| `build.system`, `build.target` | `meson`, `arm64`. |
| `build.sdk` | `>=` and a version: `>=0.1`. |
| `build.executable` | A relative path with no `..`. Default: `src/` and the id's last part in lower case (`src/notes`). |
| `permissions` | A list of the sandbox's names, each once: `network location camera microphone contacts calendar phone sms files background wifi bluetooth modem usb` (`sandbox/src/vs-perms.h`). |
| `usb` | The USB devices the `usb` permission gives, each once, at most 32: `vvvv:pppp`, the vendor's and the product's id in 4 hex digits each (`1d50:6089`), or `vvvv:*` for any product of the vendor. Any case; written lower case. Required with the `usb` permission, and not allowed without it. |
| `market.icon`, `market.screenshots` | Relative paths inside the project, to plain files (not links), at most 8 screenshots. |

No text in a manifest has a control or invisible formatting character (Unicode's Cc and Cf, and the line and
paragraph separators): no bidi override, embedding or isolate (a U+202E shows the rest of a name backwards), no
zero-width space, no soft hyphen, no byte order mark. A newline is allowed in `app.description` only. The zero-width
non-joiner and joiner (U+200C, U+200D) are allowed between two characters that show (letters, marks, symbols: not a
control, format or space character), as Persian words and emoji sequences need them, so never first or last, nor two
together; a path has none. The problem names such a character by its code point (`U+202E`).

Anything else is a problem: an unknown key, a key twice, a list where text goes. The file is at most 256 KiB, nested
at most 8 deep, with at most 2000 values, and has no YAML anchors, aliases or second document. A manifest is never
executed; these limits are there because an agent or an upload can make a hostile one.

`vibe-sdk check` adds what a manifest alone cannot say: `app.id` is the directory's name, `meson.build` is there, and
the icon and screenshots exist.

## Permissions

The sandbox enforces these fifteen (`vibeos-sandbox`, the portals' permission store). An app gets nothing it does
not declare: a preview (`vibe-sdk run`) runs without it, and a package carries the list in its desktop file
(`X-VibeOS-Permissions`, and the USB devices in `X-VibeOS-USB-Devices`), so the installed app is registered with the
rest denied. Of what it declares, network is allowed; location, camera and the microphone are asked for the first time
the app wants them; contacts, calendar, phone, SMS, files, Wi-Fi status, nearby Wi-Fi networks, Bluetooth and mobile
network status and USB devices are off until the user turns them on in Settings, and the app gets them at its next start (taking USB devices away
stops it at once). A preview has no page in Settings: to try one of these in it, turn it on with
`vibeos-sandbox set APP-ID PERMISSION allow` (`vibeos-sandbox set vibeos.WifiMon wifi-scan allow`; `deny` takes it
away again, `vibeos-sandbox permissions APP-ID` lists them). Declaring a permission
tells the user before they install; it does not turn it on. Declare what the app uses and nothing else: the market
compares the two.

### Wi-Fi, Bluetooth and mobile network status

`wifi`, `bluetooth` and `modem` let the app read how the radios are, nothing more: it cannot turn them on or off,
scan, connect or pair, and learns no network name, address or phone identity. Each is a service on the session bus,
its interface named as the service, with properties only (no methods) and `PropertiesChanged` when they change:

| Permission | Service and object path | Properties |
|---|---|---|
| `wifi` | `vibeos.Device.Wifi`, `/vibeos/Device/Wifi` | `Enabled` b: Wi-Fi is on. `Connected` b: it is connected. `Strength` u: the signal, 0 to 100. |
| `bluetooth` | `vibeos.Device.Bluetooth`, `/vibeos/Device/Bluetooth` | `Powered` b: Bluetooth is on. `Devices` a(sb): the paired devices, each its name and whether it is connected. |
| `modem` | `vibeos.Device.Modem`, `/vibeos/Device/Modem` | `Present` b: there is a modem. `SimState` s: `ready`, `missing`, `locked` or `""`. `Registration` s: `home`, `roaming`, `searching`, `denied`, `idle`, `unknown` or `""`. `Operator` s: the network's name. `Technology` s: `5g`, `4g`, `3g`, `2g` or `""`. `SignalQuality` u: 0 to 100. |

Without the permission the name is not there for the app: a call to it fails and a proxy has no properties, the same
as on a device without that radio's service. Show the app's own "not available" then.

```c
static void
show_wifi (GDBusProxy *wifi)
{
  g_autoptr (GVariant) on = g_dbus_proxy_get_cached_property (wifi, "Enabled");
  g_autoptr (GVariant) strength = g_dbus_proxy_get_cached_property (wifi, "Strength");

  if (on && strength)
    g_print ("Wi-Fi %s, %u%%\n", g_variant_get_boolean (on) ? "on" : "off", g_variant_get_uint32 (strength));
}

static void
on_wifi_changed (GDBusProxy *wifi, GVariant *changed, GStrv invalidated, gpointer data)
{
  show_wifi (wifi);
}

  /* once, in startup: a proxy keeps the properties and follows PropertiesChanged */
  g_autoptr (GError) error = NULL;
  GDBusProxy *wifi = g_dbus_proxy_new_for_bus_sync (G_BUS_TYPE_SESSION, G_DBUS_PROXY_FLAGS_NONE, NULL,
                                                    "vibeos.Device.Wifi", "/vibeos/Device/Wifi",
                                                    "vibeos.Device.Wifi", NULL, &error);
  if (wifi) {
    g_signal_connect (wifi, "g-properties-changed", G_CALLBACK (on_wifi_changed), NULL);
    show_wifi (wifi);
  }
```

The same goes for the other two: `Devices` is read with `g_variant_iter_next (iter, "(&sb)", &name, &connected)`.

### Nearby Wi-Fi networks

`wifi-scan` lets the app see the Wi-Fi networks around the phone, as a Wi-Fi analyser needs them, and ask for a new
look; it still cannot connect, disconnect or change anything. The networks around tell where the phone is, so this is a
permission of its own, apart from `wifi`: declare both when the app also shows the phone's own connection.

| Permission | Service and object path | Properties and methods |
|---|---|---|
| `wifi-scan` | `vibeos.Device.WifiScan`, `/vibeos/Device/WifiScan` | `Networks` a(ssuuusb): the networks the last scan found, the strongest first, each its name (`""` for a hidden one), its access point's address (`aa:bb:cc:dd:ee:ff`), frequency in MHz, channel (2.4, 5 and 6 GHz; 0 for another band), strength 0 to 100, security as `nmcli` writes it (`WPA2`, `WPA2 WPA3`, `WPA1 WPA2 802.1X`, `WEP`, `OWE`; `""` for an open network) and whether the phone is connected to it. `Scan()`: asks for a new scan and returns at once; the networks change when it is done, a few seconds later, with `PropertiesChanged`. Asked more often than every 10 seconds, it does nothing. |

One network can show several times, once per access point. Without the permission the name is not there, as above.

```c
static void
show_networks (GDBusProxy *scan)
{
  g_autoptr (GVariant) networks = g_dbus_proxy_get_cached_property (scan, "Networks");
  GVariantIter iter;
  const char *ssid, *bssid, *security;
  guint32 mhz, channel, strength;
  gboolean active;

  if (!networks)
    return;
  g_variant_iter_init (&iter, networks);
  while (g_variant_iter_next (&iter, "(&s&suuu&sb)", &ssid, &bssid, &mhz, &channel, &strength, &security, &active))
    g_print ("%s%s  ch %u  %u%%  %s\n", active ? "* " : "", *ssid ? ssid : "(hidden)", channel, strength, security);
}

  /* the proxy as for vibeos.Device.Wifi above, with "vibeos.Device.WifiScan" and "/vibeos/Device/WifiScan"; then, on
   * the app's Refresh button: */
  g_dbus_proxy_call (scan, "Scan", NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
```

### USB devices

`usb` gives the app the device nodes (`/dev/bus/usb/BBB/DDD`) of the USB devices its manifest lists under `usb:`, and
no other: libusb finds them as it does anywhere (`libusb_get_device_list`, then `libusb_open`). One plugged in while the
app runs comes in at its usual path, one unplugged goes; that path is a link, so open it rather than `lstat` it. The
app needs both: the permission, which the user turns on, and the device in `usb:`, which the package carries; nothing
else of `/dev/bus/usb`, and no other USB device, whatever the user allows. Taking the permission away in Settings stops
the app if it is running.

The node keeps the system's own owner and mode, which on Debian are root's and 0664: every app with the device can read
its descriptors, but opens it for writing (claiming an interface, transfers) only where the user can already, which
takes a udev rule with `TAG+="uaccess"` for its vendor and product (some devices' own packages have one).

```yaml
permissions:
  - usb
usb:
  - "1d50:6089"      # one product
  - "0483:*"         # any product of this vendor
```
