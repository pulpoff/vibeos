# Asking other apps

VibeOS's apps hand things to each other over the session bus. This page lists what an app can ask for, and whether
an app in the sandbox (every app installed from Software or made with App Studio) can ask for it.

| What | How | From the sandbox |
| --- | --- | --- |
| Pictures from the Gallery | `vibeos.Gallery.Picker1.Pick` (below) | yes, as read-only documents |
| Any file, in a file dialog | `GtkFileDialog`: the file chooser portal, which Files answers | yes, as documents |
| A URI or file opened in the app for it | `GtkUriLauncher`, `GtkFileLauncher`: the OpenURI portal | yes |
| Settings, at one of its pages | its `launch-panel` action, `(sav)` (below) | yes, and nothing else of Settings |
| A contact from Contacts | the `pick-contact` action of `vibeos.Contacts` (below) | no |
| Installing or removing a package | `vibeos.Installer1` on `vibeos.Installer` (its XML) | no |

Settings opens a page with `org.gtk.Actions.Activate` of `launch-panel` on `vibeos.Settings`, object
`/vibeos/Settings`: `(sav)`, the page and its parameters. App Installer's interface is
`/usr/share/dbus-1/interfaces/vibeos.Installer1.xml`.

The Camera does not return a photo to the app that started it; an app that wants a new photo starts the Camera and
then picks the photo from the Gallery, where it is the newest.

## Pictures from the Gallery

`vibeos.Gallery.Picker1` on `vibeos.Gallery`, object `/vibeos/Gallery`. Its introspection XML, with every option, is
`/usr/share/dbus-1/interfaces/vibeos.Gallery.Picker1.xml` (`apps/gallery/data/` in this repository).

`Pick (a{sv} options) → (u response, a{sv} results)` opens the Gallery in a window of its own over the app: the user's
photos and albums, with a bar that says *Select a picture* or *Select pictures*, and ✕ to cancel. Picking one, a tap
picks it; picking several, the user selects them (across the albums too) and taps the check. The call returns when
the user is done, so make it asynchronously and without a timeout:

| Option | Type | |
| --- | --- | --- |
| `multiple` | `b` | several pictures (default: one) |
| `mime-types` | `as` | what to offer, as `image/*` (the default) or `image/png`; videos only if asked, `video/*` |
| `title` | `s` | the bar's text, instead of *Select a picture* / *Select pictures* |
| `activation-token` | `s` | your XDG activation token, so the Gallery's window comes to the front |
| `handle_token` | `s` | a word of yours, for `Cancel (s handle_token)` |

The response is the file chooser portal's: `0` with `results["uris"]` (`as`, `file://` URIs, newest first), `1` when
the user cancelled, `2` when the pick ended otherwise (your `Cancel`, or the Gallery quit). Wrong options are an
`org.freedesktop.DBus.Error.InvalidArgs` error, and a second `Pick` while yours is open is
`org.freedesktop.DBus.Error.LimitsExceeded`. If your app quits during a pick, the Gallery closes its window by
itself.

```c
static void
on_picked (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, &error);
  g_autoptr(GVariant) results = NULL;
  g_autofree const char **uris = NULL;
  guint32 response;

  if (!reply)
    {
      /* no Gallery, or an old one: offer GtkFileDialog instead */
      g_warning ("Gallery: %s", error->message);
      return;
    }
  g_variant_get (reply, "(u@a{sv})", &response, &results);
  if (response != 0 || !g_variant_lookup (results, "uris", "^a&s", &uris))
    return;                           /* cancelled: nothing to do */
  for (guint i = 0; uris[i]; i++)
    {
      g_autoptr(GFile) file = g_file_new_for_uri (uris[i]);
      /* copy it into your own data: see below */
    }
}

static void
choose_pictures (GtkWidget *widget)
{
  GdkAppLaunchContext *context = gdk_display_get_app_launch_context (gtk_widget_get_display (widget));
  g_autofree char *token = g_app_launch_context_get_startup_notify_id (G_APP_LAUNCH_CONTEXT (context), NULL, NULL);
  GVariantBuilder options;

  g_variant_builder_init (&options, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add (&options, "{sv}", "multiple", g_variant_new_boolean (TRUE));
  if (token)
    g_variant_builder_add (&options, "{sv}", "activation-token", g_variant_new_string (token));
  g_dbus_connection_call (g_application_get_dbus_connection (g_application_get_default ()), "vibeos.Gallery",
                          "/vibeos/Gallery", "vibeos.Gallery.Picker1", "Pick",
                          g_variant_new ("(a{sv})", &options), G_VARIANT_TYPE ("(ua{sv})"),
                          G_DBUS_CALL_FLAGS_NONE, G_MAXINT, NULL, on_picked, NULL);
  g_object_unref (context);
}
```

Offer *Choose from Gallery* only when the Gallery is installed (`vibeos.Gallery.desktop`, as
`g_desktop_app_info_new` finds it), and keep `GtkFileDialog` as *From files* beside it.

**In the sandbox** your app needs no permission for this: `vibeos-sandbox` lets every app call `Pick` and `Cancel`,
and nothing else of the Gallery. The Gallery sees that the caller is sandboxed (its `/.flatpak-info`, as the portals
do) and hands it each picture through the document portal, read-only and for your app alone: the URIs are under
`/run/user/UID/doc/`, which your app can read without the `files` permission. What the user did not pick stays out
of reach. Two things are left out for sandboxed apps:

- the pictures are read-only: copy one into your app's data to change it, and expect nothing you write to reach the
  user's Pictures (to save a picture there, use `GtkFileDialog`'s save);
- a VibeOS older than the Gallery's pick mode answers the call with an error (the sandbox's proxy refuses it, or the
  Gallery has no such method): on any error, fall back to `GtkFileDialog`.

Either way, copy what you keep: a document or a file in Pictures can be deleted or moved by the user at any time.
VibeOS's Notes copies each picked picture into the note's attachments.

## A contact from Contacts

VibeOS's own apps (not sandboxed ones: the sandbox does not let an app reach Contacts) activate
`pick-contact` on `vibeos.Contacts` with `org.freedesktop.Application.ActivateAction` at `/vibeos/Contacts`. Its
parameter is `(sss)`: your application id, the name of one of your own actions, and what the contact must have (`""`,
`"phone"` or `"email"`). Contacts shows its list to pick from, then activates your action the same way, with `(ss)`:
the contact's vCard UID and its vCard, or `("", "")` when the user left without picking. A sandboxed app uses the
contacts permission and evolution-data-server instead.
