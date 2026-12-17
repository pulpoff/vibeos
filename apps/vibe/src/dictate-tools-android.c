/* dictate-tools-android: the tools that use an Android app (dictate-android.h). Each that changes something answers
 * with the screen that came of it, so the model sees where it is without asking. */
#include "dictate-codes.h"
#include "dictate-android.h"

#include <gdk-pixbuf/gdk-pixbuf.h>

#include <gio/gdesktopappinfo.h>
#include <gio/gunixsocketaddress.h>
#include <glib/gi18n.h>
#include <string.h>

#define HELPER_SOCKET "/run/vibeos-android-apps/helper.sock"
#define HELPER_TIMEOUT_S 40
#define ANSWER_MAX (12 * 1024 * 1024)   /* a screenshot as a PNG, in base64 */
#define PICTURE_WIDTH 540
#define PICTURE_MAX (90 * 1024)  /* the JPEG: the VibeOS server takes 256 kB a question, the talk included */
#define OPEN_WAIT_S   40        /* Android starting, and the app in it */
#define SETTLE_MS     900       /* after a touch, for the app to draw what comes of it */
#define TEXT_MAX      1000      /* characters typed at once */
#define KEYS_MAX 24              /* keys tapped in one go */
#define SAME_TAPS_MAX 4          /* a number may well have a digit four times over */
#define TYPED_KEPT    3         /* what was typed, shown on the card: the last ones */

/* the screen the model last read, which its numbers are about, and what was typed since the app was opened */
static GMutex lock;
static DictateAndroidScreen *last;
static char *typed_package;
static GPtrArray *typed;        /* oldest first: a number or a name looked for, then the message */

/* with `lock` held */
static void
forget_typed (void)
{
  g_clear_pointer (&typed_package, g_free);
  g_clear_pointer (&typed, g_ptr_array_unref);
}

static const char *
helper_path (void)
{
  const char *path = g_getenv ("DICTATE_ANDROID_HELPER");

  return path && *path ? path : HELPER_SOCKET;
}

gboolean
dictate_android_installed (void)
{
  return g_file_test (helper_path (), G_FILE_TEST_EXISTS);
}

/* one request of vibeos-android-helper: what follows its "ok" */
static char *
ask (const char *request, GCancellable *cancellable, GError **error)
{
  g_autoptr (GSocketClient) client = g_socket_client_new ();
  g_autoptr (GSocketAddress) address = g_unix_socket_address_new (helper_path ());
  g_autoptr (GSocketConnection) connection = NULL;
  g_autoptr (GString) answer = g_string_new (NULL);
  g_autofree char *line = g_strconcat (request, "\n", NULL);
  char buffer[16384];
  GInputStream *in;

  g_socket_client_set_timeout (client, HELPER_TIMEOUT_S);
  connection = g_socket_client_connect (client, G_SOCKET_CONNECTABLE (address), cancellable, NULL);
  if (!connection
      || !g_output_stream_write_all (g_io_stream_get_output_stream (G_IO_STREAM (connection)), line, strlen (line),
                                     NULL, cancellable, NULL))
    {
      tool_error (error, "Android apps cannot be reached: they may not be set up on this phone.");
      return NULL;
    }
  in = g_io_stream_get_input_stream (G_IO_STREAM (connection));
  while (answer->len < ANSWER_MAX)
    {
      gssize n = g_input_stream_read (in, buffer, sizeof buffer, cancellable, NULL);

      if (n <= 0)
        break;
      g_string_append_len (answer, buffer, n);
      /* one line: a picture's is long, so only what just came is looked through */
      if (memchr (buffer, '\n', n))
        break;
    }
  g_strchomp (answer->str);
  if (!strcmp (answer->str, "ok") || g_str_has_prefix (answer->str, "ok "))
    return g_strdup (answer->str[2] ? answer->str + 3 : "");
  if (!strcmp (answer->str, "error unknown request"))
    tool_error (error, "The phone's Android apps package is too old for this: the user can update it in Software.");
  else if (g_str_has_prefix (answer->str, "error "))
    tool_error (error, "Android: %s.", answer->str + 6);
  else
    tool_error (error, "Android did not answer.");
  return NULL;
}

static gboolean
tell (const char *request, GCancellable *cancellable, GError **error)
{
  g_autofree char *answer = ask (request, cancellable, error);

  return answer != NULL;
}

static DictateAndroidScreen *
read_screen (GCancellable *cancellable, GError **error)
{
  g_autofree char *encoded = ask ("ui-screen", cancellable, error);
  g_autofree guchar *bytes = NULL;
  g_autofree char *xml = NULL, *valid = NULL;
  DictateAndroidScreen *screen;
  gsize n = 0;

  if (!encoded)
    return NULL;
  bytes = g_base64_decode (encoded, &n);
  xml = g_strndup ((char *) bytes, n);
  valid = g_utf8_make_valid (xml, -1);
  screen = dictate_android_parse (valid, NULL);
  if (!screen)
    tool_error (error, "The screen cannot be read now.");
  return screen;
}

static gboolean
wait_ms (guint ms, GCancellable *cancellable)
{
  for (guint i = 0; i < ms / 50; i++)
    {
      if (g_cancellable_is_cancelled (cancellable))
        return FALSE;
      g_usleep (50 * 1000);
    }
  return TRUE;
}

/* ---------------- the apps ---------------- */

/* Waydroid writes each Android app's entry as waydroid.PACKAGE.desktop */
static char *
package_of (GAppInfo *info)
{
  const char *id = g_app_info_get_id (info);

  if (!id || !g_str_has_prefix (id, "waydroid.") || !g_str_has_suffix (id, ".desktop")
      || strlen (id) <= strlen ("waydroid..desktop"))
    return NULL;
  return g_strndup (id + strlen ("waydroid."), strlen (id) - strlen ("waydroid..desktop"));
}

static char *
app_name (const char *package)
{
  g_autofree char *id = g_strdup_printf ("waydroid.%s.desktop", package);
  g_autoptr (GDesktopAppInfo) info = g_desktop_app_info_new (id);

  return g_strdup (info ? g_app_info_get_display_name (G_APP_INFO (info)) : package);
}

/* the Android app called `name`: exactly, else with a name containing it; `names` gets every one's. Hidden entries
 * count too: Waydroid keeps all of Android's own apps (Calculator, Browser, Clock) off the home screen with
 * NoDisplay. Of two that match as well, the one on the home screen */
static GAppInfo *
find_android_app (const char *name, GString *names)
{
  GList *all = g_app_info_get_all ();
  g_autofree char *want = name ? g_utf8_casefold (name, -1) : NULL;
  GAppInfo *found = NULL;
  int best = 0;

  for (GList *l = all; l; l = l->next)
    {
      GAppInfo *info = l->data;
      g_autofree char *package = package_of (info);
      g_autofree char *display = NULL;
      int score;

      /* a keyboard is not an app one opens */
      if (!package || strstr (package, ".inputmethod."))
        continue;
      g_string_append_printf (names, "%s%s", names->len ? ", " : "", g_app_info_get_display_name (info));
      if (!want || !*want)
        continue;
      display = g_utf8_casefold (g_app_info_get_display_name (info), -1);
      score = !strcmp (display, want) ? 4 : strstr (display, want) ? 2 : 0;
      if (score && g_app_info_should_show (info))
        score++;
      if (score > best)
        {
          best = score;
          found = info;
        }
    }
  if (found)
    g_object_ref (found);
  g_list_free_full (all, g_object_unref);
  return found;
}

/* ---------------- the results ---------------- */

/* the screen as the model reads it: a sign-in code on it hidden, as in the messages (dictate-codes.h): an SMS app's,
 * a notification's (arch-a11y-b3). Element by element, each with the one before it ("Your code" and "123456" are
 * often two): a "Confirm" button elsewhere does not hide the screen's years and order numbers (arch-a11y-b4 P2-c) */
static char *
described (const DictateAndroidScreen *screen)
{
  g_autofree char *text = dictate_android_describe (screen);
  g_auto (GStrv) lines = g_strsplit (text, "\n", -1);
  GString *out = g_string_new (NULL);

  for (guint i = 0; lines[i]; i++)
    {
      g_autofree char *line = dictate_codes_hide_near (lines[i], i ? lines[i - 1] : NULL);

      if (i)
        g_string_append_c (out, '\n');
      g_string_append (out, line);
    }
  return g_string_free (out, FALSE);
}

/* the screen as the tool's result; it becomes the one the numbers are about (taken) */
static JsonNode *
result (DictateAndroidScreen *screen, const char *note)
{
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autofree char *name = app_name (screen->package);
  g_autofree char *text = described (screen);

  json_builder_begin_object (b);
  if (note)
    {
      json_builder_set_member_name (b, "note");
      json_builder_add_string_value (b, note);
    }
  json_builder_set_member_name (b, "app");
  json_builder_add_string_value (b, name);
  json_builder_set_member_name (b, "android_screen");
  json_builder_add_string_value (b, text);
  json_builder_end_object (b);
  g_mutex_lock (&lock);
  dictate_android_screen_free (last);
  last = screen;
  g_mutex_unlock (&lock);
  return json_builder_get_root (b);
}

/* the screen as a picture, for a model that looks: Android's own screenshot, made small enough for a question (a
 * server takes only so much). NULL when there is none, the screen's words then being all, as without this */
static char *
take_picture (GCancellable *cancellable)
{
  g_autofree char *encoded = ask ("ui-shot", cancellable, NULL);
  g_autofree guchar *bytes = NULL;
  g_autoptr (GInputStream) in = NULL;
  g_autoptr (GdkPixbuf) full = NULL, small = NULL;
  gsize n = 0;
  int width, height;

  if (!encoded || !*encoded)
    return NULL;
  bytes = g_base64_decode (encoded, &n);
  in = g_memory_input_stream_new_from_data (bytes, n, NULL);
  full = gdk_pixbuf_new_from_stream (in, cancellable, NULL);
  if (!full)
    return NULL;
  width = MIN (gdk_pixbuf_get_width (full), PICTURE_WIDTH);
  height = MAX (1, (int) ((gint64) gdk_pixbuf_get_height (full) * width / gdk_pixbuf_get_width (full)));
  /* without the alpha channel Android's PNG has: the JPEG is written grey from a picture with one (gdk-pixbuf 2.44) */
  small = gdk_pixbuf_new (GDK_COLORSPACE_RGB, FALSE, 8, width, height);
  if (small)
    {
      gdk_pixbuf_fill (small, 0x000000ff);
      gdk_pixbuf_composite (full, small, 0, 0, width, height, 0, 0, (double) width / gdk_pixbuf_get_width (full),
                            (double) height / gdk_pixbuf_get_height (full), GDK_INTERP_BILINEAR, 255);
    }
  for (int quality = 70; small && quality >= 30; quality -= 20)
    {
      g_autofree char *jpeg = NULL;
      g_autofree char *q = g_strdup_printf ("%d", quality);
      gsize length = 0;

      if (!gdk_pixbuf_save_to_buffer (small, &jpeg, &length, "jpeg", NULL, "quality", q, NULL))
        break;
      if (length <= PICTURE_MAX)
        return g_base64_encode ((const guchar *) jpeg, length);
    }
  return NULL;
}

static JsonNode *
screen_after (ToolRun *run, const char *note)
{
  DictateAndroidScreen *screen;

  wait_ms (SETTLE_MS, tool_run_cancellable (run));
  screen = read_screen (tool_run_cancellable (run), NULL);
  if (!screen)
    {
      /* what was asked has happened: an error would have the model do it again */
      g_autoptr (JsonBuilder) b = json_builder_new ();

      json_builder_begin_object (b);
      json_builder_set_member_name (b, "note");
      json_builder_add_string_value (b, "Done, but the screen is still changing and cannot be read yet: use "
                                        "android_screen now.");
      json_builder_end_object (b);
      return json_builder_get_root (b);
    }
  if (tool_run_wants_picture (run) && !tool_run_dry (run))
    tool_run_set_picture (run, take_picture (tool_run_cancellable (run)));
  return result (screen, note);
}

/* the element numbered "element" in the last screen read, copied; `package` its app's */
/* the number of the element saying `words`: a button or a switch before anything else; 0 when none does */
static gint64
numbered (const DictateAndroidScreen *screen, const char *words)
{
  g_autofree char *want = g_utf8_casefold (words, -1);
  gint64 other = 0;

  for (guint i = 0; i < screen->elements->len; i++)
    {
      const DictateAndroidElement *e = g_ptr_array_index (screen->elements, i);
      g_autofree char *label = g_utf8_casefold (e->label, -1);

      if (strcmp (label, want))
        continue;
      if (e->kind == DICTATE_ANDROID_BUTTON || e->kind == DICTATE_ANDROID_SWITCH)
        return i + 1;
      if (!other)
        other = i + 1;
    }
  return other;
}

static gboolean
wanted (JsonObject *args, DictateAndroidElement *out, char **package, GError **error)
{
  /* by its words, which a small model gets right far oftener than a number */
  const char *words = tool_arg_string (args, "button");
  gint64 n = tool_arg_int (args, "element", 0);
  gboolean found = FALSE;

  g_mutex_lock (&lock);
  if (last && words && *words)
    n = numbered (last, words);
  if (!last)
    tool_error (error, "No screen has been read yet: use android_open or android_screen first.");
  else if (words && *words && !n)
    tool_error (error, "Nothing on the screen says \"%s\". Use the words as the screen has them, or the number.",
                words);
  else if (n < 1 || n > last->elements->len)
    tool_error (error, "There is no element %" G_GINT64_FORMAT " on the screen.", n);
  else
    {
      const DictateAndroidElement *e = g_ptr_array_index (last->elements, n - 1);

      *out = *e;
      out->label = g_strdup (e->label);
      out->value = g_strdup (e->value);
      out->id = g_strdup (e->id);
      *package = g_strdup (last->package);
      found = TRUE;
    }
  g_mutex_unlock (&lock);
  return found;
}

static void
element_clear (DictateAndroidElement *e)
{
  g_free (e->label);
  g_free (e->value);
  g_free (e->id);
}
G_DEFINE_AUTO_CLEANUP_CLEAR_FUNC (DictateAndroidElement, element_clear)

static char *
tap_request (int x, int y)
{
  return g_strdup_printf ("ui-tap %d %d", x, y);
}

/* a tap's result: when it changed nothing the model is told, or it taps the same title for ever */
static JsonNode *
screen_after_tap (ToolRun *run)
{
  g_autofree char *before = NULL;
  g_autoptr (GString) fields = g_string_new (NULL);
  g_autofree char *note = NULL;
  JsonNode *node;
  JsonObject *object;

  g_mutex_lock (&lock);
  if (last)
    before = described (last);
  g_mutex_unlock (&lock);
  node = screen_after (run, NULL);
  object = json_node_get_object (node);
  if (!before || g_strcmp0 (before, json_object_get_string_member_with_default (object, "android_screen", "")))
    return node;
  g_mutex_lock (&lock);
  for (guint i = 0; last && i < last->elements->len; i++)
    if (((const DictateAndroidElement *) g_ptr_array_index (last->elements, i))->kind == DICTATE_ANDROID_FIELD)
      g_string_append_printf (fields, "%s%u", fields->len ? ", " : "", i + 1);
  g_mutex_unlock (&lock);
  /* not "it failed": what a calculator is given, for one, is nowhere in what can be read, and a model told that its
   * tap did nothing taps other things instead */
  note = g_strdup_printf ("Tapped once. Nothing readable changed, which does not mean it failed: not all of a screen "
                          "can be read. If it was one step of several (a key of a number, say), go on with the next "
                          "one; do not tap this again just to check.%s%s%s",
                          fields->len ? " To enter text, use android_type with the number of a text field (here: " : "",
                          fields->str, fields->len ? ")." : "");
  json_object_set_string_member (object, "note", note);
  return node;
}

/* ---------------- the card ---------------- */

/* the user tapped the card: the button is looked for again, and tapped only where it still is. `spec`: its kind, id
 * and label, and where it was */
static gboolean
tap_confirmed (const char *package, const char *spec, GError **error)
{
  g_auto (GStrv) part = g_strsplit (spec, "\n", 5);
  g_autoptr (DictateAndroidScreen) screen = NULL;
  g_autofree char *id = g_strdup_printf ("waydroid.%s.desktop", package);
  g_autofree char *request = NULL;
  const DictateAndroidElement *found = NULL;
  int kind, x, y, best = G_MAXINT;

  g_return_val_if_fail (g_strv_length (part) == 5, FALSE);
  kind = (int) g_ascii_strtoll (part[0], NULL, 10);
  x = (int) g_ascii_strtoll (part[1], NULL, 10);
  y = (int) g_ascii_strtoll (part[2], NULL, 10);
  /* the app comes to the front, so the user sees what the tap does */
  tool_launch_app (id, NULL, NULL);
  wait_ms (SETTLE_MS, NULL);
  screen = read_screen (NULL, NULL);
  if (screen && !strcmp (screen->package, package))
    for (guint i = 0; i < screen->elements->len; i++)
      {
        const DictateAndroidElement *e = g_ptr_array_index (screen->elements, i);
        int away = ABS (e->x - x) + ABS (e->y - y);

        if ((int) e->kind == kind && !strcmp (e->id, part[3]) && !strcmp (e->label, part[4]) && away < best)
          found = e, best = away;
      }
  if (!found)
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, _("The screen has changed, so nothing was tapped"));
      return FALSE;
    }
  request = tap_request (found->x, found->y);
  if (!tell (request, NULL, NULL))
    {
      g_set_error_literal (error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Android did not take the tap"));
      return FALSE;
    }
  g_mutex_lock (&lock);
  forget_typed ();
  g_mutex_unlock (&lock);
  return TRUE;
}

/* a label of every app's top bar, which says nothing about what the card is about */
static gboolean
plain_control (const char *label)
{
  static const char *const controls[] = { "Navigate up", "Back", "More options", "Close", "Search", "Menu", NULL };

  return g_strv_contains (controls, label);
}

static JsonNode *
propose_tap (const DictateAndroidElement *e, const char *package, ToolRun *run)
{
  g_autofree char *name = app_name (package);
  const char *label = *e->label ? e->label : _("the button without a name");
  g_autofree char *title = g_strdup_printf (_("Tap “%s” in %s?"), label, name);
  g_autofree char *about = g_strdup_printf ("tapping \"%s\" in %s", label, name);
  g_autofree char *spec = g_strdup_printf ("%d\n%d\n%d\n%s\n%s", (int) e->kind, e->x, e->y, e->id, e->label);
  g_autoptr (GString) shows = g_string_new (NULL);
  g_autoptr (GString) wrote = g_string_new (NULL);
  g_autoptr (JsonBuilder) b = json_builder_new ();
  g_autoptr (DictateAction) action = NULL;
  const char *lines[3] = { NULL };
  guint n = 0, texts = 0;

  g_mutex_lock (&lock);
  /* what Vibe typed to get here, which is what goes out: whom it looked for, what it wrote */
  if (typed && !g_strcmp0 (typed_package, package))
    for (guint i = 0; i < typed->len; i++)
      g_string_append_printf (wrote, "%s“%s”", i ? "\n" : "", (const char *) g_ptr_array_index (typed, i));
  /* what is at the top of the screen says where this is: the chat's name, the price of the ride */
  for (guint i = 0; last && i < last->elements->len && texts < 3; i++)
    {
      const DictateAndroidElement *t = g_ptr_array_index (last->elements, i);

      /* not the top bar's own buttons: Back, the menu, a call */
      if (t->y < last->height / 5 && *t->label && t->kind != DICTATE_ANDROID_FIELD
          && g_utf8_strlen (t->label, -1) <= 60 && !plain_control (t->label)
          && !dictate_android_needs_tap (t, FALSE))
        g_string_append_printf (shows, "%s%s", texts++ ? " · " : "", t->label);
    }
  g_mutex_unlock (&lock);
  if (wrote->len)
    lines[n++] = wrote->str;
  if (shows->len)
    lines[n++] = shows->str;
  if (!n)
    lines[n++] = name;
  action = dictate_action_new ("tap a button in an Android app", title, lines, _("Tap it"), _("Tapped"), about,
                               tap_confirmed, package, spec);
  dictate_action_set_log (action, "android_tap", "whatever the app sends when its button is tapped");
  dictate_action_set_tap_only (action);
  tool_run_propose (run, action);
  /* the app is in front of Vibe: the card has to be seen */
  if (!tool_run_dry (run))
    tool_launch_app ("vibeos.Agent.desktop", run, NULL);

  json_builder_begin_object (b);
  json_builder_set_member_name (b, "not_tapped_yet");
  json_builder_add_string_value (b, "A card on the screen asks the user to confirm this tap. Nothing has happened "
                                    "yet: say in a few words what it will do and that they have to tap the card. Do "
                                    "not use any other android tool now.");
  json_builder_end_object (b);
  return json_builder_get_root (b);
}

/* ---------------- the tools ---------------- */

/* the links an app may be opened at: a map search, a place, a WhatsApp chat with its text written. No other: a link
 * is also a way to send what was read off a screen to whoever wrote on it */
static gboolean
link_allowed (const char *link)
{
  static const char *const starts[] = {
    "geo:", "google.navigation:", "https://wa.me/", "https://maps.google.com/", "https://www.google.com/maps/",
  };

  if (strlen (link) > 600 || strpbrk (link, " \n\r\t\"'\\"))
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS (starts); i++)
    if (g_str_has_prefix (link, starts[i]))
      return TRUE;
  return FALSE;
}

JsonNode *
tool_android_open (JsonObject *args, ToolRun *run, GError **error)
{
  const char *name = tool_arg_string (args, "app");
  const char *link = tool_arg_string (args, "link");
  GCancellable *cancellable = tool_run_cancellable (run);
  g_autoptr (GString) names = g_string_new (NULL);
  g_autoptr (GAppInfo) app = find_android_app (name, names);
  g_autoptr (DictateAndroidScreen) screen = NULL;
  g_autofree char *package = NULL;
  gboolean asked = FALSE;
  gint64 until;

  if (link && !link_allowed (link))
    {
      tool_error (error, "That link is not one an app can be opened at. Open the app without it and tap your way.");
      return NULL;
    }
  if (!app)
    {
      tool_error (error, "There is no Android app called \"%s\". The Android apps on the phone: %s.",
                  name ? name : "", names->len ? names->str : "none yet (they come from Google Play)");
      return NULL;
    }
  package = package_of (app);
  g_mutex_lock (&lock);
  forget_typed ();
  g_mutex_unlock (&lock);
  if (!tool_run_dry (run) && !tool_launch_app (g_app_info_get_id (app), run, error))
    return NULL;

  /* Android may have to start first */
  until = g_get_monotonic_time () + OPEN_WAIT_S * G_TIME_SPAN_SECOND;
  while (g_get_monotonic_time () < until)
    {
      g_autoptr (GError) why = NULL;

      if (!wait_ms (1500, cancellable))
        break;
      g_clear_pointer (&screen, dictate_android_screen_free);
      screen = read_screen (cancellable, &why);
      if (screen && !strcmp (screen->package, package))
        break;
      /* the phone may only have brought forward a window that Android no longer has the app in: Android is asked
       * itself, once, and not waited for */
      if (screen && !asked && !tool_run_dry (run))
        {
          const char *argv[] = { "waydroid", "app", "launch", package, NULL };

          asked = g_spawn_async (NULL, (char **) argv, NULL,
                                 G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL,
                                 NULL, NULL, NULL);
        }
    }
  if (link && screen && !tool_run_dry (run))
    {
      const char *argv[] = { "waydroid", "app", "intent", "android.intent.action.VIEW", link, NULL };

      /* not waited for: it can take a minute to return */
      if (!g_spawn_async (NULL, (char **) argv, NULL,
                          G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                          NULL, error))
        return NULL;
      wait_ms (3500, cancellable);
      return screen_after (run, NULL);
    }
  if (!screen)
    {
      tool_error (error, "Android is still starting, or cannot be read. Try again in a moment.");
      return NULL;
    }
  /* the first screen of an app is often a splash: read once more */
  return screen_after (run, strcmp (screen->package, package) ? "Another app is in front than the one asked for."
                                                              : NULL);
}

JsonNode *
tool_android_screen (JsonObject *args, ToolRun *run, GError **error)
{
  DictateAndroidScreen *screen = read_screen (tool_run_cancellable (run), error);

  return screen ? result (screen, NULL) : NULL;
}

/* "128×47=" on a keypad: each character a button of its own, as its place on the screen. FALSE when it is not that */
static gboolean
keys_of (const char *words, GArray *places, GString *said)
{
  gboolean ok = TRUE;

  g_mutex_lock (&lock);
  for (const char *p = words; ok && last && *p; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);
      char key[7] = { 0 };
      gint64 n;

      if (g_unichar_isspace (c))
        continue;
      g_unichar_to_utf8 (c, key);
      n = numbered (last, key);
      /* as a keyboard writes them, and as a calculator's keys do */
      if (!n && (c == '*' || c == 'x' || c == '/' || c == '-'))
        n = numbered (last, c == '/' ? "÷" : c == '-' ? "−" : "×");
      if (n)
        {
          const DictateAndroidElement *e = g_ptr_array_index (last->elements, n - 1);
          int place[2] = { e->x, e->y };

          ok = e->kind == DICTATE_ANDROID_BUTTON && !dictate_android_needs_tap (e, FALSE) && places->len < KEYS_MAX;
          g_array_append_val (places, place);
          g_string_append_printf (said, "%s%s", said->len ? " " : "", e->label);
        }
      else
        ok = FALSE;
    }
  g_mutex_unlock (&lock);
  return ok && places->len > 1;
}

/* B1-7: what a screen that asks for a secret says (case-folded, inside a label): a PIN pad or a password's keys are
 * buttons, not a field, so the field's password mark alone does not tell */
static const char *const SECRET_WORDS[] = {
  "pin", "password", "passcode", "passwort", "kennwort", "contraseña", "mot de passe", "code secret", "wachtwoord",
  "pincode", "пароль", "пин", "пін", "hasło", "haslo", "סיסמה", "קוד סודי", NULL,
};

/* the last screen asks for a secret: a password field, or a label that says PIN or password */
static gboolean
asks_secret (void)
{
  gboolean secret = FALSE;

  g_mutex_lock (&lock);
  for (guint i = 0; last && !secret && i < last->elements->len; i++)
    {
      const DictateAndroidElement *e = g_ptr_array_index (last->elements, i);
      g_autofree char *folded = e->label ? g_utf8_casefold (e->label, -1) : NULL;

      secret = e->password;
      for (guint w = 0; folded && !secret && SECRET_WORDS[w]; w++)
        {
          gsize n = strlen (SECRET_WORDS[w]);

          /* a whole word: "pin" and not "spinner", "shopping"; each place it is found ("Shopping PIN": the second,
           * arch-a11y-b2) */
          for (const char *at = strstr (folded, SECRET_WORDS[w]); at && !secret; at = strstr (at + 1, SECRET_WORDS[w]))
            secret = (at == folded || !g_unichar_isalnum (g_utf8_get_char (g_utf8_prev_char (at))))
                     && !g_unichar_isalnum (g_utf8_get_char (at + n));
        }
    }
  g_mutex_unlock (&lock);
  return secret;
}

/* keys to be tapped in one go on a screen that asks for a secret: refused, as a password field's text is */
static gboolean
keys_refused (ToolRun *run, GError **error)
{
  if (!asks_secret ())
    return FALSE;
  tool_refuse (run, "a PIN or password pad", error, "Passwords, PINs and codes are for the user to type. Ask them to.");
  return TRUE;
}

/* the same thing tapped over and over is a model gone round in a circle */
static gboolean
going_round (const char *label)
{
  static char *before;
  static int times;
  gboolean round;

  g_mutex_lock (&lock);
  times = !g_strcmp0 (before, label) ? times + 1 : 1;
  g_set_str (&before, label);
  round = times > SAME_TAPS_MAX;
  if (round)
    times = 0;
  g_mutex_unlock (&lock);
  return round;
}

/* a keypad's keys (keys_of ()) tapped in one go, and the screen after them */
static JsonNode *
tap_keys (GArray *places, const char *keys, ToolRun *run, GError **error)
{
  JsonNode *node;

  for (guint i = 0; !tool_run_dry (run) && i < places->len; i++)
    {
      const int *place = (const int *) (places->data + i * 2 * sizeof (int));
      g_autofree char *tap = tap_request (place[0], place[1]);

      if (!tell (tap, tool_run_cancellable (run), error))
        return NULL;
    }
  node = screen_after (run, NULL);
  json_object_set_string_member (json_node_get_object (node), "tapped", keys);
  return node;
}

/* the text fields on the last screen, for the model: "4 (Search settings), 7"; NULL for none */
static char *
fields_on_screen (void)
{
  GString *list = g_string_new (NULL);

  g_mutex_lock (&lock);
  for (guint i = 0; last && i < last->elements->len; i++)
    {
      const DictateAndroidElement *e = g_ptr_array_index (last->elements, i);

      if (e->kind != DICTATE_ANDROID_FIELD)
        continue;
      g_string_append_printf (list, "%s%u", list->len ? ", " : "", i + 1);
      if (e->label && *e->label)
        g_string_append_printf (list, " (%s)", e->label);
    }
  g_mutex_unlock (&lock);
  return list->len ? g_string_free (list, FALSE) : (g_string_free (list, TRUE), NULL);
}

JsonNode *
tool_android_tap (JsonObject *args, ToolRun *run, GError **error)
{
  g_auto (DictateAndroidElement) e = { 0 };
  g_autofree char *package = NULL;
  g_autofree char *request = NULL;
  g_autoptr (GArray) places = g_array_new (FALSE, FALSE, 2 * sizeof (int));
  g_autoptr (GString) keys = g_string_new (NULL);
  const char *words = tool_arg_string (args, "button");
  gboolean written, whole;
  g_autoptr (GError) why = NULL;

  g_mutex_lock (&lock);
  whole = last && words && numbered (last, words);
  g_mutex_unlock (&lock);
  if (words && !whole && keys_of (words, places, keys))
    return keys_refused (run, error) ? NULL : tap_keys (places, keys->str, run, error);
  if (!wanted (args, &e, &package, &why))
    {
      tool_refuse (run, "no such element on the screen", error, "%s", why->message);
      return NULL;
    }
  /* a PIN pad's key tapped one at a time: refused as several at once are (arch-a11y-b2) */
  if (e.label && g_utf8_strlen (e.label, -1) == 1 && g_unichar_isalnum (g_utf8_get_char (e.label))
      && keys_refused (run, error))
    return NULL;
  if (going_round (*e.label ? e.label : e.id))
    {
      tool_error (error, "You have tapped that several times running, so it was not tapped again. Read the screen: "
                  "is it the one you want? For several keys of a keypad give them together, as button \"128\". If "
                  "you cannot get further, tell the user how far you got.");
      return NULL;
    }
  g_mutex_lock (&lock);
  written = !g_strcmp0 (typed_package, package);
  g_mutex_unlock (&lock);
  if (dictate_android_needs_tap (&e, written))
    return propose_tap (&e, package, run);
  request = tap_request (e.x, e.y);
  if (!tool_run_dry (run) && !tell (request, tool_run_cancellable (run), error))
    return NULL;
  /* said with the new screen, and kept when that screen is dropped (dictate-remote.c): the numbers the model tapped
   * mean nothing once their screens are gone, and it must know what it has pressed so far */
  {
    JsonNode *node = screen_after_tap (run);

    json_object_set_string_member (json_node_get_object (node), "tapped", *e.label ? e.label : e.id);
    return node;
  }
}

JsonNode *
tool_android_type (JsonObject *args, ToolRun *run, GError **error)
{
  const char *text = tool_arg_string (args, "text");
  g_auto (DictateAndroidElement) e = { 0 };
  g_autofree char *package = NULL, *line = NULL, *encoded = NULL, *tap = NULL, *request = NULL;

  g_autoptr (GError) why = NULL;

  if (!text || g_utf8_strlen (text, -1) > TEXT_MAX)
    {
      tool_refuse (run, "no text, or too long", error, "text is missing, or too long.");
      return NULL;
    }
  if (!wanted (args, &e, &package, &why) || e.kind != DICTATE_ANDROID_FIELD)
    {
      g_autoptr (GArray) places = g_array_new (FALSE, FALSE, 2 * sizeof (int));
      g_autoptr (GString) keys = g_string_new (NULL);
      g_autofree char *fields = NULL;

      /* 3.1: what a keypad shows (a calculator's display is no field): its keys, tapped in one go; never a PIN's */
      if (keys_of (text, places, keys))
        return keys_refused (run, error) ? NULL : tap_keys (places, keys->str, run, error);
      if (why)
        {
          tool_refuse (run, "no such element on the screen", error, "%s", why->message);
          return NULL;
        }
      fields = fields_on_screen ();
      if (fields)
        tool_refuse (run, "not a text field", error, "That is not a text field, so nothing can be typed there. The "
                     "text fields on this screen: %s. To press buttons or keys, use android_tap.", fields);
      else
        tool_refuse (run, "not a text field", error, "That is not a text field, and this screen has none. To press "
                     "buttons or keys, use android_tap; to find a text field, tap what should open one (a search "
                     "icon, a message box).");
      return NULL;
    }
  if (e.password)
    {
      tool_refuse (run, "a password field", error, "Passwords and codes are for the user to type. Ask them to.");
      return NULL;
    }
  /* one line: in some apps a new line sends */
  line = g_strdelimit (g_strdup (text), "\r\n\t", ' ');
  encoded = g_base64_encode ((const guchar *) line, strlen (line));
  tap = tap_request (e.x, e.y);
  request = g_strconcat ("ui-text ", encoded, tool_arg_bool (args, "enter", FALSE) ? " submit" : "", NULL);
  if (!tool_run_dry (run))
    {
      if (!tell (tap, tool_run_cancellable (run), error))
        return NULL;
      wait_ms (SETTLE_MS, tool_run_cancellable (run));
      if (!tell (request, tool_run_cancellable (run), error))
        return NULL;
    }
  g_mutex_lock (&lock);
  if (g_strcmp0 (typed_package, package))
    forget_typed ();
  if (!typed)
    typed_package = g_strdup (package), typed = g_ptr_array_new_with_free_func (g_free);
  /* typed again (the first go missed): listed once */
  for (guint i = 0; i < typed->len; i++)
    if (!strcmp (g_ptr_array_index (typed, i), line))
      {
        g_ptr_array_remove_index (typed, i);
        break;
      }
  if (typed->len >= TYPED_KEPT)
    g_ptr_array_remove_index (typed, 0);
  g_ptr_array_add (typed, g_strdup (line));
  g_mutex_unlock (&lock);
  {
    JsonNode *node = screen_after (run, NULL);

    json_object_set_string_member (json_node_get_object (node), "typed", line);
    return node;
  }
}

JsonNode *
tool_android_scroll (JsonObject *args, ToolRun *run, GError **error)
{
  const char *direction = tool_arg_string (args, "direction");
  gboolean up = !g_strcmp0 (direction, "up");
  g_autofree char *request = NULL;
  int width = 0, height = 0;

  g_mutex_lock (&lock);
  if (last)
    width = last->width, height = last->height;
  g_mutex_unlock (&lock);
  if (!width || !height)
    {
      tool_error (error, "No screen has been read yet: use android_open or android_screen first.");
      return NULL;
    }
  request = g_strdup_printf ("ui-swipe %d %d %d %d", width / 2, height * (up ? 35 : 70) / 100, width / 2,
                             height * (up ? 70 : 35) / 100);
  if (!tool_run_dry (run) && !tell (request, tool_run_cancellable (run), error))
    return NULL;
  return screen_after (run, NULL);
}

JsonNode *
tool_android_back (JsonObject *args, ToolRun *run, GError **error)
{
  if (!tool_run_dry (run) && !tell ("ui-back", tool_run_cancellable (run), error))
    return NULL;
  return screen_after (run, NULL);
}
