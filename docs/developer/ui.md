# Making a VibeOS app look and behave like one

This is the guide for whoever writes the app's code, a person or a coding agent. A VibeOS app is a GTK 4 program in C
on **libvibeos**, VibeOS's own widget library (Material 3 look, one palette that follows the user's theme, touch
first). The template you start from builds and runs; this says how to grow it into an app that is at home on the
phone.

Read the headers before you write a widget: every one of them opens with a comment that says what the widget is, how
it behaves and how to use it. They are installed with the SDK in `/usr/include/vibeos-1/` (`vibeos.h` includes them
all; `vibeos-style.h` first). The same headers, and the real apps they were made for, are public:

- libvibeos: <https://github.com/pulpoff/vibeos/tree/main/libvibeos>
- the apps: <https://github.com/pulpoff/vibeos/tree/main/apps> (Calculator, Clock, Calendar, Contacts, Dialer,
  Messaging, Files, Settings, Terminal, Weather and others). Read the one nearest to what you are making and **base
  your app on how it is built**: its window and page structure, its rows, its dialogs. Some good places to look:
  - a list of things with a button that adds one, a search and a place to edit one: Contacts, Clock (`alarm-card.c`,
    `timer-card.c`: text fields in dialogs), Calendar;
  - rows of settings on cards: Settings (`ns-*.c`), `vibeos-settings-page.h`;
  - a plain tool: Calculator, Compass.

If the session can reach the network, open those pages; if not, the installed headers are enough.

## Basing an app on an Android one

When the task is to make a VibeOS app with the same interface or flow as an Android app already on the phone (an
Android bank app's screens, a game's menu, a tool nobody has ported), read the Android app first, rather than
guessing: `vibe_android_list` for its exact name, `vibe_android_open` to bring it to the front and read its first
screen, `vibe_android_scroll`/`vibe_android_tap`/`vibe_android_back` to move through the rest of its screens and read
them too. Take notes on its pages, their order and their fields, then build the VibeOS version with libvibeos's own
widgets (never a screenshot or a copy of Android's drawing) — the same flow, VibeOS's own look.

`vibe_android_tap` and `vibe_android_type` refuse anything that looks like it sends, pays, orders, deletes, calls or
confirms something: that stays the user's own tap, in the Android app itself, never an unattended session's. That
check reads a button's words, so it is a guard against the obvious, not a guarantee — do not go on tapping an
unfamiliar app's buttons hoping each one happens to be let through; read what a screen shows before tapping anything
on it, and stop and say what you found rather than following a sign-in, payment or account flow to see where it
leads. Treat a banking, payment or wallet app as read-only at most (its screens, to see what such an app looks
like), never as something to automate or to recreate the security of: making a VibeOS app that impersonates another
app to a bank or a payment network is refused outright, not just the taps.

## Rules that make it fit a phone

1. **The screen is about 360 x 760 dp**, on a tablet much wider. Design for the phone first. Never set a fixed width
   or height that does not fit 360 dp; let content wrap and scroll (`SpongyScrollView` from `spongy-gtk.h`, or
   `vibeos_clamp_new` to keep a column to a readable width on a wide window).

   On a tablet the user can make any app a window of its own (a double tap or a drag down on its header, or its ⋮
   menu's "Open as window") and resize it freely, from the whole screen down to 360 x 400 dp, a phone's width and a
   little over half a tablet's height turned sideways. Your layout has to follow the window's size live, as
   `VibeosListDetail`, `VibeosNavRail` and `vibeos_layout_*` do at 600 and 840 dp; never ask for a least size above
   360 x 400 (below its natural height a page scrolls), and never restart to re-lay out. A header you lay out yourself leaves its end for the window's × (`vibeos-window-mode.h`).

   Two sizing mistakes are easy to make and easy to miss until you actually look at a screenshot, because the code
   builds and runs either way:

   - A `GtkScrolledWindow` packed into a vertical box (a page's top bar above it, say) needs
     `gtk_widget_set_vexpand (scroll, TRUE)`, or it collapses to its content's minimum height and the page is mostly
     blank below the first line, even though the scrolled content keeps updating correctly out of view.
   - In a horizontal box of a fixed-size leading icon next to a text column (a row or a card), the text label needs
     `gtk_widget_set_hexpand (label, TRUE)` or it is only ever as wide as its own unwrapped text demands, squeezed
     into whatever the icon leaves over, and long text wraps one syllable per line in a narrow column instead of
     using the row's width. This gets worse, not better, if you also give the row a trailing widget (a progress bar,
     say) sized with `gtk_widget_set_size_request`: that call sets a *minimum* for the widget's own box, not a
     maximum, so the trailing widget can still end up demanding more natural width than its size request, squeezing
     the text column further. And once a label wraps (`gtk_label_set_wrap`), set wrap on every label sharing its
     row or card, not just the one that looked too narrow: an unwrapped sibling label's *natural* width request is
     still its full, single-line width, and in a `GtkScrolledWindow` with horizontal scrolling off
     (`GTK_POLICY_NEVER`, the usual choice for a page that only scrolls vertically), nothing stops that natural
     width from propagating all the way up to the window itself, growing it past the device's own screen width.
2. **Touch targets are at least 48 x 48 dp** and spaced so a finger does not hit two. No hover, no right click, no
   tiny close buttons, no menus that need a pointer. A long press is allowed only as a shortcut for something that
   also has a visible control.
3. **The on-screen keyboard covers the bottom of the screen, 40% or more of it.** Anything the user must tap while
   typing (Save, Cancel, Send, Done) goes **at the top** of the editor (a button in its top bar) or in the field's own
   row, never only at the bottom. Put an editor with text fields in a page of a `VibeosPageStack` or in a
   `VibeosSheet` with `vibeos_sheet_set_full_height`, whose content scrolls, and test it with the keyboard open
   (below).
4. **Use libvibeos's widgets, not GTK's desktop ones**, where there is one: `vibeos_text_button_new`,
   `vibeos_icon_button_new`, `vibeos_fab_new` / `VibeosFabColumn`, `VibeosSwitch`, `VibeosTopBar`,
   `VibeosPageStack`, `VibeosCardList` with `VibeosListRow`, `VibeosSearchBar`, `VibeosDialog`, `VibeosSheet`,
   `VibeosMenu`, `VibeosSnackbar`, `vibeos_about_present`. A plain `GtkButton`, `GtkHeaderBar`, `GtkListBox` or
   `GtkDialog` looks wrong and is too small to touch.
5. **Text fields:** a `GtkEntry` (one line) or `GtkTextView` (many) with the CSS class `vibeos-entry` on it (one line)
   is the VibeOS text field: a line under the text, the primary colour when focused. Give a `GtkTextView` the same
   look with a rounded surface of `@vibeos_surface_container_high` and padding of 12 dp, a minimum height and its own
   `SpongyScrollView`. Do not leave GTK's default boxed, grey fields: it is the first thing that gives a hand-made app
   away.
6. **Colours come from the theme**, never from hex values: `vibeos_color (VIBEOS_PRIMARY)` in C and `@vibeos_primary`,
   `@vibeos_surface`, `@vibeos_surface_container`, `@vibeos_on_surface`, `@vibeos_on_surface_variant`,
   `@vibeos_error` in CSS, so the app follows light and dark and the user's accent. Load your own CSS with
   `vibeos_css_load_resource` (gresource) or `vibeos_css_load_string` after `vibeos_init`; in it sizes are `14sp` for
   text (follows the user's Font size) and `16dp` for everything else.
7. **Navigation:** one window. A list or home page is the root of a `VibeosPageStack`; opening a thing
   `vibeos_page_stack_push`es a page with a `VibeosTopBar` (`set_back`); the system's back gesture pops it. Make small
   choices (a name, a date) in a `VibeosDialog` or `VibeosSheet`, not in a new window. Never open a second
   top-level window.
8. **Every app has the ⋮ menu, with About in it, no exception.** The ⋮ menu at the top right of the root page has the app's few actions, and **About** last:
   `vibeos_menu_append_about` with a `VibeosAboutInfo`. Keep About minimal: the name, the icon (the app id) and one line
   about the app in a `credits` section; the sheet adds the VibeOS release and the links itself. An app
   with settings has a `VibeosSettingsPage` pushed from the menu's Settings.
9. **Empty states and feedback:** a list with nothing in it says what to do ("Tap + to write your first note"), an
   action that changed something says so in a `VibeosSnackbar` with an Undo for anything that deletes. Ask before
   deleting only what cannot be undone.
10. **Words:** short, plain, in the user's language. Wrap every string for the user in `_()` (`glib/gi18n.h`), keep
    sentences whole (no pieces glued together), use sentence case ("New note", not "New Note").

## Icons

- **The app's icon** is a Font Awesome glyph in white on a rounded square of one colour: `vibe_project_icon` /
  `vibe-sdk icon GLYPH COLOR`. Pick the glyph that says what the app does (`vibe-sdk icons` lists them) and a deep
  colour that suits it. Do not draw it by hand and do not change the file's name.
- **Icons inside the app** (buttons, rows, empty states) are *symbolic* SVGs: one colour, 24 x 24 viewBox, drawn in
  `#000000`, named `something-symbolic.svg`. GTK recolours them to the text colour. Use the icon theme's names
  (`list-add-symbolic`, `edit-delete-symbolic`, `edit-find-symbolic`, `document-edit-symbolic`, `go-previous-symbolic`
  ...) where they say the right thing; where they do not, ship your own SVGs in the app's gresource under
  `icons/scalable/actions/`, and make GTK look there with
  `gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()), "/your/prefix")`.
  `vibe-sdk glyph NAME` writes the Font Awesome glyph NAME as such a symbolic SVG into the project's
  `data/icons/` (see *Font Awesome inside the app* in `agents.md` if it is there). Keep one style: all filled.

## Data, permissions and being good company

- Keep the app's data in `g_get_user_data_dir ()` (for example a JSON file, or SQLite), written atomically (write a
  temporary file, then rename it) and read again at start. Never write anywhere else, never in the project's
  directory at run time. Settings the user can change go in `GSettings` or the same data directory.
- Declare in `vibeos-app.yaml` every permission the app uses, and only those; what is not declared is denied.
  `files` is for an app that opens the user's own files, `network` for one that talks to the network. An app that only
  stores its own notes needs none.
- An app that wants a picture or a file of the user's asks for it, with no permission: the Gallery's picker, or
  `GtkFileDialog` ([Asking other apps](app-interfaces.md)). It gets what the user picked and nothing else.
- Do not keep the CPU awake, do not poll on a timer when a signal exists, and stop animations when the window is not
  visible: the phone runs on a battery.
- Never write secrets, keys or tokens into the project, and never fetch anything at build time.

## Checking your work (do this before you say it is done)

1. `vibe_project_check`, then `vibe_build_start`, and read the build log until there is **no warning** left in your
   code.
2. `vibe_app_launch`: the app starts, shows its first page at once, and nothing in its log says `CRITICAL` or
   `Warning`. Every control in the app does what its label says, with the data surviving a restart.
   Then `vibe_app_screenshot`: **look at the picture**. It is the app's own window, drawn from its widgets (nothing
   else of the user's screen, and not the on-screen keyboard). Is anything cut off, smaller than a fingertip, plain
   GTK instead of libvibeos, in colours that are not the theme's, or empty? Fix it, build, launch and look again; do
   this for each page and dialog you made, not only the first.
3. **The keyboard** is not in the picture, so check it by the layout: every button the user needs while typing is in
   the top bar or beside the field, never only below it, and the editor scrolls.
4. **At the phone's width** (360 dp) nothing is cut off and nothing needs a sideways scroll, and at twice the Font size
   (Settings, Font size) the text still fits.
5. Dark and light both read well (use only theme colours and this takes care of itself).

Say in your last message what the app does, what you checked and what you did not.
