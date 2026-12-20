# Security

## Reporting a problem

Please report security problems privately, not in a public issue:

1. Open the repository's **Security** tab on GitHub.
2. Choose **Report a vulnerability**, and describe what you found, on which device and VibeOS version
   (Settings → About phone), and how to see it again.

Only the maintainer sees the report. You get an answer there, and we agree on when the fix and the problem are made
public. If the form is not there, open an issue that asks for a private way to report, without any details.

This covers VibeOS's own code in this repository, the packages in the apt archive at vibeos.top, the install zips,
and the services the phone talks to at vibeos.top: the app store, push messages, the map server and Vibe's server.

## Which versions get fixes

The current release. Fixes come as updates through the apt archive: a phone gets them in Software's System update
(or Settings → System updates), whether it was installed from a zip or with apt.

## What VibeOS protects, and what it does not

- **Updates are signed.** The apt archive is signed with the key whose fingerprint is
  `0802 5010 73FA FEAC CFF5 B808 FF24 1881 81F7 82CB`, and the zips' `SHA256SUMS` are signed with it too.
- **Apps from Software run in a sandbox.** An app installed from the store runs in `vibeos-sandbox` (bubblewrap),
  without the system bus, and asks before it uses the camera, the microphone, the location, the radios or USB
  devices, as on Android ([`sandbox/`](sandbox)). VibeOS's own apps, and programs installed with apt, are not
  sandboxed: they can do what your user can do.
- **The lock screen.** The PIN, pattern or password is your user's password, checked through PAM. The zips start
  with the password `147147`: set a PIN or pattern in Settings → Security and privacy → Lock screen to replace it.
- **Vibe.** Speech recognition runs on the phone, but Vibe's answers come from a language model on VibeOS's server,
  so what you ask Vibe is sent there. Dictate sends nothing.
- **Not protected:** the zips put the system on a plain ext4 partition, so the storage is not encrypted. The phone's
  bootloader stays unlocked, so anyone holding the phone can start its recovery and install something else.
