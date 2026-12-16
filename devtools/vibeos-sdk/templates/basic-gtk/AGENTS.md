# Working on @APP_NAME@ (`@APP_ID@`)

A native VibeOS app: C, GTK 4, libvibeos, built with Meson. VibeOS is GNOME on Debian for touch devices, so the app
must work with a finger on a phone-sized screen (about 360 x 760 dp) as well as on a tablet.

## Commands

The VibeOS tools come as MCP tools (`vibe_*`, from `/usr/libexec/vibeos-dev-mcp`) and as the `vibe-sdk` command;
both do the same, through vibeos-devd. If the `vibe_*` tools are not there, the user can add the server
(`/usr/share/vibeos-sdk/docs/agents.md` says how for each agent), or use `vibe-sdk`.

- Check first, after every change to `vibeos-app.yaml` or the file layout: `vibe_project_check` (`vibe-sdk check`).
  It lists every problem at once.
- Build: `vibe_build_start`, then `vibe_job_status` with `wait_seconds` until it is done, and `vibe_job_logs` for the
  compiler's output (`vibe-sdk build`, `vibe-sdk log JOB`).
- Run: `vibe_app_launch` (`vibe-sdk run`); `vibe_job_cancel` stops it.
- Package and install: `vibe_package_create`, `vibe_package_info`, `vibe_package_install` (`vibe-sdk package`,
  `vibe-sdk install`). App Installer asks the user; never install anything any other way (no `sudo`, `dpkg -i`,
  `meson install` into the system).
- The SDK's documents: `vibe_sdk_read` and `vibe_sdk_search` (`vibe-sdk docs`); `docs/manifest.md` is the manifest's
  reference.

## Rules

- Do not change `app.id` in `vibeos-app.yaml`: it is the desktop file's name, the GApplication id and the app's
  identity in the store. Keep the three in step if you must (`data/<id>.desktop`, `data/<id>.metainfo.xml`,
  `data/<id>.svg` and `APP_ID` in `meson.build`).
- The icon, `data/@APP_ID@.svg`, is a Font Awesome glyph in white on a rounded square of one colour, as every app of
  ours has. A new project already has one picked from its name: when you know what the app does, make it fit with
  `vibe_project_icon` (`vibe-sdk icon GLYPH COLOR`: `vibe-sdk icon calculator "#2e7d32"`; `vibe-sdk icons` lists the
  glyphs). Do not draw an icon by hand, and keep the file's name.
- Declare every permission the app uses under `permissions:` in `vibeos-app.yaml` (`network`, `location`, `camera`,
  `microphone`, `contacts`, `calendar`, `phone`, `sms`, `files`, `background`, `wifi`, `wifi-scan`, `bluetooth`,
  `modem`, `usb`) and nothing it does not use. The sandbox enforces them: what is not declared is denied, the network
  too, in the preview and once installed. `wifi`, `bluetooth` and `modem` are the radios' status, read-only, from
  `vibeos.Device.Wifi`, `vibeos.Device.Bluetooth` and `vibeos.Device.Modem` on the session bus; `usb` gives only the
  USB devices listed under `usb:` (`"1d50:6089"`, or `"1d50:*"` for a vendor's), writable only where the user's own
  udev rules make them so; `wifi-scan` is the Wi-Fi networks around (`vibeos.Device.WifiScan`: name, access point,
  channel, signal, security) and a `Scan()` to look again; never run `nmcli` or `iw`, the sandbox has neither the
  system bus nor the radios. Those that are off until the user turns them on are off in a preview too: tell the
  user to run `vibeos-sandbox set APP-ID PERMISSION allow` to try one. `docs/manifest.md` says how to use them,
  with an example.
- Install with Meson what the package needs, and only that: the program into `bindir`, the desktop file, metainfo
  and icon from `data/` as `meson.build` already does. A package refuses files anywhere else than the app's own
  places (`/usr/share/<app id>`, `/usr/lib/localapp-<app id>`…).
- Work only inside this directory. Do not read or write the user's other files, and never put secrets, keys or
  tokens in the project: `.vibeosignore` lists what a published snapshot leaves out.
- The build must work offline from this directory with Meson and the SDK's libraries only: no downloads in
  `meson.build`, no scripts that fetch anything.

## UI

**Read `ui.md` (`vibe_sdk_read`) before you write any interface**: it is the checklist for an app that fits a phone, and
it says where VibeOS's own apps are, public, to base yours on:
<https://github.com/pulpoff/vibeos/tree/main/apps> (libvibeos itself: <https://github.com/pulpoff/vibeos/tree/main/libvibeos>).
Pick the app nearest to what you are making, read how it is built and follow it. Use libvibeos's widgets, the theme's
colours, a text field styled `vibeos-entry`, buttons the user must reach while typing **at the top** (the on-screen
keyboard covers the bottom), and look at the screenshot of the running app (`vibe_app_screenshot`) before you call it
done.

**Every app has the ⋮ menu at the top right of its first screen, with "About" in it** (the template's `on_more` does
this: `vibeos_top_bar_add_action (…, "vibeos-more-symbolic")`, `vibeos_menu_append_about`). Keep it when you change
the template's screen, put the app's own actions above About, and never ship an app without it. About stays minimal: the
app's name, its icon and one line about what it is (the template's `credits` section); VibeOS adds the release and
the links.

**More than one screen: `VibeosPageStack`, never swapping the window's content by hand.** The template has one
screen, so it has nothing to go back from; a second one (a detail, a settings page, an editor) needs a page stack, or
there is nothing for the system's back gesture (an edge swipe, a hardware or on-screen Back) to work with. Make the
window's one content a `VibeosPageStack` with the first screen as its root, push each further screen onto it, and give
that pushed screen's own `VibeosTopBar` a back button connected to pop the stack — the gesture finds and clicks that
button by its accessible label, so nothing else is needed for it to work:

    /* once, in the window: the root screen stays under everything pushed on it */
    self->pages = vibeos_page_stack_new ();
    vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (self->pages), root_page);
    vibeos_window_set_content (window, self->pages);

    /* a screen pushed over it: its own VibeosTopBar, with a back button that pops the stack */
    static void
    on_detail_back (VibeosTopBar *bar, Self *self)
    {
      vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages));
    }
    ...
    GtkWidget *bar = vibeos_top_bar_new (_("Details"));
    vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
    g_signal_connect (bar, "back", G_CALLBACK (on_detail_back), self);
    /* put `bar` at the top of the pushed page, then: */
    vibeos_page_stack_push (VIBEOS_PAGE_STACK (self->pages), page);

A pushed page with no back button, or one whose "back" signal is not connected to `vibeos_page_stack_pop`, is a dead
end: tapping it does nothing and the back gesture has nothing to click, which leaves the user stuck on that screen.
Never open a second top-level window for another screen; one window, one page stack.

- Call `vibeos_init ()` once in the application's `startup`; make windows with `vibeos_window_new ()` and put the
  content in with `vibeos_window_set_content ()`.
- Sizes are dp (one GTK pixel is one dp on the phone). Touch targets are at least 48 dp. Use libvibeos's widgets
  (`vibeos_text_button_new`, `vibeos_icon_button_new`, `vibeos_fab_new`, switches, dialogs, snackbars) rather than
  GTK's desktop ones where there is one.
- Colours come from the theme: `vibeos_color (VIBEOS_PRIMARY)` and the `@vibeos_*` names in CSS, so the app follows
  light and dark. Do not hard-code colours.
- The headers are in `vibeos-1` (`pkg-config --cflags vibeos-1`); read `vibeos-style.h` first.
