/* vd-manifest: a good manifest, each kind of wrong one, hostile YAML, ids and paths, invisible characters */
#include "vd-manifest.h"

#include <glib/gstdio.h>
#include <string.h>

static const char *const FULL =
  "schema: 1\n"
  "app:\n"
  "  id: top.example.notes\n"
  "  name: Vibe Notes\n"
  "  version: 1.0.0\n"
  "  summary: A simple notes application\n"
  "  description: |\n"
  "    A native notes application.\n"
  "    Two lines.\n"
  "  category: productivity\n"
  "publisher:\n"
  "  name: Example Developer\n"
  "  website: https://example.org\n"
  "  support: mailto:help@example.org\n"
  "build:\n"
  "  system: meson\n"
  "  target: arm64\n"
  "  sdk: \">=1.0\"\n"
  "permissions:\n"
  "  - files\n"
  "  - network\n"
  "market:\n"
  "  icon: assets/icon.png\n"
  "  screenshots:\n"
  "    - assets/screenshot-main.png\n";

static const char *const MINIMAL =
  "schema: 1\napp:\n  id: top.example.notes\n  name: Notes\n  version: 1\n  summary: Notes\n";

static VdManifest *
parse (const char *text)
{
  GError *error = NULL;
  VdManifest *m = vd_manifest_parse (text, strlen (text), &error);

  g_assert_no_error (error);
  g_assert_nonnull (m);
  return m;
}

static gboolean
has_problem (const VdManifest *m, const char *part)
{
  for (guint i = 0; i < m->problems->len; i++)
    if (strstr (m->problems->pdata[i], part))
      return TRUE;
  return FALSE;
}

static void
dump (const VdManifest *m)
{
  for (guint i = 0; i < m->problems->len; i++)
    g_printerr ("problem: %s\n", (char *) m->problems->pdata[i]);
}

static void
test_full (void)
{
  g_autoptr (VdManifest) m = parse (FULL);

  dump (m);
  g_assert_true (vd_manifest_is_valid (m));
  g_assert_cmpint (m->schema, ==, 1);
  g_assert_cmpstr (m->id, ==, "top.example.notes");
  g_assert_cmpstr (m->name, ==, "Vibe Notes");
  g_assert_cmpstr (m->version, ==, "1.0.0");
  g_assert_cmpstr (m->description, ==, "A native notes application.\nTwo lines.\n");
  g_assert_cmpstr (m->category, ==, "productivity");
  g_assert_cmpstr (m->publisher_support, ==, "mailto:help@example.org");
  g_assert_cmpstr (m->build_sdk, ==, ">=1.0");
  g_assert_cmpstr (m->build_target, ==, "arm64");
  g_assert_cmpint (g_strv_length (m->permissions), ==, 2);
  g_assert_cmpstr (m->permissions[1], ==, "network");
  g_assert_cmpstr (m->icon, ==, "assets/icon.png");
  g_assert_cmpint (g_strv_length (m->screenshots), ==, 1);
}

static void
test_minimal (void)
{
  g_autoptr (VdManifest) m = parse (MINIMAL);
  g_autofree char *exe = vd_manifest_executable (m);

  dump (m);
  g_assert_true (vd_manifest_is_valid (m));
  g_assert_cmpstr (m->build_system, ==, "meson");
  g_assert_cmpstr (exe, ==, "src/notes");
  g_assert_cmpint (g_strv_length (m->permissions), ==, 0);
  g_assert_null (m->icon);
}

static void
test_device_permissions (void)
{
  g_autoptr (VdManifest) m = parse ("schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\n"
                                    "permissions: [wifi, wifi-scan, bluetooth, modem, usb]\n"
                                    "usb:\n  - '1D50:6089'\n  - '0483:*'\n");

  dump (m);
  g_assert_true (vd_manifest_is_valid (m));
  g_assert_cmpint (g_strv_length (m->permissions), ==, 5);
  g_assert_cmpint (g_strv_length (m->usb), ==, 2);
  g_assert_cmpstr (m->usb[0], ==, "1d50:6089");
  g_assert_cmpstr (m->usb[1], ==, "0483:*");
}

static void
test_usb_ids (void)
{
  const char *good[][2] = { { "1d50:6089", "1d50:6089" }, { "0483:DF11", "0483:df11" }, { "AbCd:*", "abcd:*" } };
  const char *bad[] = { "", "1d50", "1d50:", "1d50:608", "1d50:60899", "1d5g:6089", "1d50-6089", "*:6089", "1d50:6*",
                        " 1d50:6089", "1d50:6089 ", NULL };

  for (guint i = 0; i < G_N_ELEMENTS (good); i++) {
    g_autofree char *id = vd_usb_id_normalize (good[i][0]);
    g_assert_cmpstr (id, ==, good[i][1]);
  }
  for (guint i = 0; bad[i]; i++) {
    g_autofree char *id = vd_usb_id_normalize (bad[i]);
    if (id)
      g_error ("\"%s\" taken as a USB device", bad[i]);
  }
  g_assert_null (vd_usb_id_normalize (NULL));
}

static void
test_executable (void)
{
  g_autoptr (VdManifest) m = parse ("schema: 1\napp:\n  id: top.example.Notes_App\n  name: N\n  version: 2\n  summary: S\n"
                                    "build:\n  executable: bin/notes\n");
  g_autoptr (VdManifest) d = parse ("schema: 1\napp:\n  id: top.example.Notes_App\n  name: N\n  version: 2\n  summary: S\n");
  g_autofree char *a = vd_manifest_executable (m);
  g_autofree char *b = vd_manifest_executable (d);

  g_assert_cmpstr (a, ==, "bin/notes");
  g_assert_cmpstr (b, ==, "src/notes_app");
}

/* every wrong manifest: its text and what the problem list must mention */
static const struct {
  const char *what;
  const char *text;
  const char *problem;
} WRONG[] = {
  { "empty", "", "manifest: empty" },
  { "a list", "- a\n- b\n", "must be a list of keys" },
  { "no schema", "app:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\n", "schema: missing" },
  { "a newer schema", "schema: 2\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\n", "schema: 2" },
  { "no app", "schema: 1\n", "app: missing" },
  { "app is text", "schema: 1\napp: hello\n", "app: must be a section" },
  { "no id", "schema: 1\napp:\n  name: A\n  version: 1\n  summary: S\n", "app.id: missing" },
  { "an id with one part", "schema: 1\napp:\n  id: notes\n  name: A\n  version: 1\n  summary: S\n", "not an app id" },
  { "an id starting with a digit", "schema: 1\napp:\n  id: top.1example.a\n  name: A\n  version: 1\n  summary: S\n", "not an app id" },
  { "an id with a hyphen", "schema: 1\napp:\n  id: top.my-app.a\n  name: A\n  version: 1\n  summary: S\n", "not an app id" },
  { "an id with a slash", "schema: 1\napp:\n  id: top.example/../a\n  name: A\n  version: 1\n  summary: S\n", "not an app id" },
  { "no name", "schema: 1\napp:\n  id: top.example.a\n  version: 1\n  summary: S\n", "app.name: missing" },
  { "a name with a quote", "schema: 1\napp:\n  id: top.example.a\n  name: 'A \"b\"'\n  version: 1\n  summary: S\n", "app.name: has a character" },
  { "a name with markup", "schema: 1\napp:\n  id: top.example.a\n  name: A<b>\n  version: 1\n  summary: S\n", "app.name: has a character" },
  { "a name too long", "schema: 1\napp:\n  id: top.example.a\n  name: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n  version: 1\n  summary: S\n", "app.name: longer than 64" },
  { "a version of words", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: latest\n  summary: S\n", "app.version" },
  { "a version with a space", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: '1 0'\n  summary: S\n", "app.version" },
  { "no summary", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n", "app.summary: missing" },
  { "a category in capitals", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\n  category: Games\n", "app.category" },
  { "an unknown key", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\n  colour: red\n", "app.colour: unknown key" },
  { "an unknown section", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nextras: 1\n", "extras: unknown key" },
  { "a key twice", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  name: B\n  version: 1\n  summary: S\n", "app.name: given twice" },
  { "a plain website", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npublisher:\n  website: http://example.org\n", "publisher.website" },
  { "a script as support", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npublisher:\n  support: 'javascript:alert(1)'\n", "publisher.support" },
  { "cmake", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nbuild:\n  system: cmake\n", "only meson" },
  { "x86", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nbuild:\n  target: x86_64\n", "only arm64" },
  { "an sdk of words", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nbuild:\n  sdk: new\n", "build.sdk" },
  { "an executable out of the build directory", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nbuild:\n  executable: ../../bin/sh\n", "build.executable" },
  { "an absolute executable", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nbuild:\n  executable: /bin/sh\n", "build.executable" },
  { "an unknown permission", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions:\n  - root\n", "\"root\" is not a permission" },
  { "a permission twice", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions:\n  - files\n  - files\n", "listed twice" },
  { "permissions as text", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: files\n", "permissions: must be a list" },
  { "usb with no devices", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: [usb]\n", "usb gives the app the USB devices listed under usb:" },
  { "usb devices without usb", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nusb: ['1d50:6089']\n", "add usb to permissions" },
  { "a usb device of words", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: [usb]\nusb: [flipper]\n", "\"flipper\" is not a USB device" },
  { "a usb device with a short id", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: [usb]\nusb: ['1d5:6089']\n", "is not a USB device" },
  { "any usb device", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: [usb]\nusb: ['*:*']\n", "is not a USB device" },
  { "a usb device twice", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: [usb]\nusb: ['1d50:6089', '1D50:6089']\n", "usb: \"1d50:6089\" is listed twice" },
  { "usb as text", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\npermissions: [usb]\nusb: '1d50:6089'\n", "usb: must be a list" },
  { "an icon out of the project", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nmarket:\n  icon: ../../.ssh/id_rsa\n", "market.icon" },
  { "a screenshot out of the project", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nmarket:\n  screenshots:\n    - /etc/passwd\n", "market.screenshots" },
  { "too many screenshots", "schema: 1\napp:\n  id: top.example.a\n  name: A\n  version: 1\n  summary: S\nmarket:\n  screenshots: [a, b, c, d, e, f, g, h, i]\n", "more than 8" },
};

static void
test_wrong (void)
{
  for (guint i = 0; i < G_N_ELEMENTS (WRONG); i++) {
    g_autoptr (VdManifest) m = parse (WRONG[i].text);

    if (!has_problem (m, WRONG[i].problem)) {
      dump (m);
      g_error ("%s: no problem mentioning \"%s\"", WRONG[i].what, WRONG[i].problem);
    }
    g_assert_false (vd_manifest_is_valid (m));
  }
}

static void
test_all_problems_at_once (void)
{
  g_autoptr (VdManifest) m = parse ("schema: 1\napp:\n  id: nope\n  version: x\npermissions: [root]\n");

  g_assert_true (has_problem (m, "app.id"));
  g_assert_true (has_problem (m, "app.name: missing"));
  g_assert_true (has_problem (m, "app.version"));
  g_assert_true (has_problem (m, "app.summary: missing"));
  g_assert_true (has_problem (m, "\"root\""));
}

/* YAML that is not a manifest at all: no manifest comes back, an error does */
static void
test_hostile (void)
{
  GString *deep = g_string_new ("schema: 1\napp: ");
  GString *wide = g_string_new ("schema: 1\nx: [");
  GString *big = g_string_new ("schema: 1\napp:\n  id: top.example.a\n  description: ");
  const char *bad[] = {
    "schema: 1\napp: &a\n  id: x\nagain: *a\n",       /* an alias (and an anchor) */
    "schema: 1\napp: &a\n  id: top.example.a\n",       /* an anchor */
    "schema: 1\n---\nschema: 1\n",                     /* two documents */
    "schema: 1\napp: [unclosed\n",                     /* syntax */
    "schema: 1\napp:\n\tid: tab\n",                    /* a tab */
    "schema: !!binary AAEC\n",                         /* binary (with a NUL) */
  };

  for (guint i = 0; i < G_N_ELEMENTS (bad); i++) {
    GError *error = NULL;
    VdManifest *m = vd_manifest_parse (bad[i], strlen (bad[i]), &error);

    if (m && !error) {
      /* only the binary one may parse, as text; it must then be wrong */
      g_assert_false (vd_manifest_is_valid (m));
      vd_manifest_free (m);
    } else {
      g_assert_null (m);
      g_assert_nonnull (error);
      g_clear_error (&error);
    }
  }

  for (int i = 0; i < 50; i++)
    g_string_append (deep, "{a: ");
  g_string_append (deep, "1");
  for (int i = 0; i < 50; i++)
    g_string_append_c (deep, '}');
  g_string_append_c (deep, '\n');
  {
    GError *error = NULL;
    VdManifest *m = vd_manifest_parse (deep->str, deep->len, &error);

    g_assert_null (m);
    g_assert_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_TOO_BIG);
    g_clear_error (&error);
  }

  for (int i = 0; i < 3000; i++)
    g_string_append (wide, "1, ");
  g_string_append (wide, "1]\n");
  {
    GError *error = NULL;
    VdManifest *m = vd_manifest_parse (wide->str, wide->len, &error);

    g_assert_null (m);
    g_assert_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_TOO_BIG);
    g_clear_error (&error);
  }

  for (int i = 0; i < VD_MANIFEST_MAX_BYTES / 8 + 10; i++)
    g_string_append (big, "xxxxxxxx");
  {
    GError *error = NULL;
    VdManifest *m = vd_manifest_parse (big->str, big->len, &error);

    g_assert_null (m);
    g_assert_error (error, VD_MANIFEST_ERROR, VD_MANIFEST_ERROR_TOO_BIG);
    g_clear_error (&error);
  }
  g_string_free (deep, TRUE);
  g_string_free (wide, TRUE);
  g_string_free (big, TRUE);
}

static void
test_load (void)
{
  g_autofree char *dir = g_dir_make_tmp ("vd-manifest-XXXXXX", NULL);
  g_autofree char *path = g_build_filename (dir, VD_MANIFEST_FILE, NULL);
  GError *error = NULL;
  VdManifest *m;

  m = vd_manifest_load (path, &error);
  g_assert_null (m);
  g_assert_error (error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
  g_clear_error (&error);

  g_assert_true (g_file_set_contents (path, FULL, -1, NULL));
  m = vd_manifest_load (path, &error);
  g_assert_no_error (error);
  g_assert_true (vd_manifest_is_valid (m));
  vd_manifest_free (m);

  g_remove (path);
  g_rmdir (dir);
}

static void
test_ids_and_paths (void)
{
  g_autofree char *p = vd_app_id_to_path ("top.vibeos.notes");

  g_assert_true (vd_app_id_is_valid ("vibeos.Terminal"));
  g_assert_true (vd_app_id_is_valid ("top.example.Notes_2"));
  g_assert_false (vd_app_id_is_valid (NULL));
  g_assert_false (vd_app_id_is_valid (""));
  g_assert_true (vd_app_id_is_valid ("a.b"));
  g_assert_false (vd_app_id_is_valid ("ab"));           /* one part */
  g_assert_false (vd_app_id_is_valid ("a."));
  g_assert_false (vd_app_id_is_valid ("top..notes"));
  g_assert_false (vd_app_id_is_valid (".top.notes"));
  g_assert_false (vd_app_id_is_valid ("top.notes."));
  g_assert_false (vd_app_id_is_valid ("top.n\xc3\xb6tes"));
  g_assert_false (vd_app_id_is_valid ("top.notes\n"));
  g_assert_cmpstr (p, ==, "/top/vibeos/notes");
  g_assert_null (vd_app_id_to_path ("../x"));

  g_assert_true (vd_app_name_is_valid ("Vibe Notes"));
  g_assert_true (vd_app_name_is_valid ("Caf\xc3\xa9 \xe2\x98\x95"));
  g_assert_false (vd_app_name_is_valid (""));
  g_assert_false (vd_app_name_is_valid (NULL));
  g_assert_false (vd_app_name_is_valid ("a\"b"));
  g_assert_false (vd_app_name_is_valid ("a\\b"));
  g_assert_false (vd_app_name_is_valid ("<b>"));
  g_assert_false (vd_app_name_is_valid ("a\nb"));
  g_assert_false (vd_app_name_is_valid ("\xff"));

  g_assert_true (vd_path_is_safe ("assets/icon.png"));
  g_assert_true (vd_path_is_safe ("a"));
  g_assert_false (vd_path_is_safe (NULL));
  g_assert_false (vd_path_is_safe (""));
  g_assert_false (vd_path_is_safe ("/etc/passwd"));
  g_assert_false (vd_path_is_safe ("../x"));
  g_assert_false (vd_path_is_safe ("a/../x"));
  g_assert_false (vd_path_is_safe ("a//x"));
  g_assert_false (vd_path_is_safe ("./x"));
  g_assert_false (vd_path_is_safe ("a\\x"));
  g_assert_false (vd_path_is_safe ("a\nx"));
}

/* control and invisible formatting characters: in no field, said by their code points */
static void
test_invisible (void)
{
  /* RLO, LRE, PDF, RLI, PDI, LRM, ALM, ZWSP, WORD JOINER, BOM, SOFT HYPHEN, C1 NEL, C1 CSI, DEL, LINE SEPARATOR,
   * PARAGRAPH SEPARATOR, a TAG, INTERLINEAR ANNOTATION ANCHOR (the joiners: test_joiners) */
  const gunichar bad[] = { 0x202e, 0x202a, 0x202c, 0x2067, 0x2069, 0x200e, 0x061c, 0x200b, 0x2060,
                           0xfeff, 0x00ad, 0x0085, 0x009b, 0x007f, 0x2028, 0x2029, 0xe0041, 0xfff9 };
  const char *fields[] = { "name", "summary", "description", "publisher" };

  for (guint i = 0; i < G_N_ELEMENTS (bad); i++) {
    char ch[8] = { 0 };
    g_autofree char *name = NULL;
    g_autofree char *code = g_strdup_printf ("U+%04X", bad[i]);

    g_unichar_to_utf8 (bad[i], ch);
    name = g_strconcat ("Notes", ch, "txt.exe", NULL);
    g_assert_true (vd_char_is_invisible (bad[i]));
    g_assert_false (vd_app_name_is_valid (name));
    /* as YAML's escape (a double-quoted "\\u202E", which YAML's reader takes from any file) and as itself (which
     * the reader refuses for most of them, as YAML has no such characters) */
    for (guint f = 0; f < G_N_ELEMENTS (fields); f++)
      for (int raw = 0; raw < 2; raw++) {
        g_autofree char *escape = bad[i] > 0xffff ? g_strdup_printf ("\\U%08X", bad[i])
                                                  : g_strdup_printf ("\\u%04X", bad[i]);
        g_autofree char *value = g_strconcat ("Notes", raw ? ch : escape, "txt.exe", NULL);
        g_autofree char *text = NULL;
        GError *error = NULL;
        VdManifest *m;

        if (!strcmp (fields[f], "publisher"))
          text = g_strdup_printf ("%spublisher:\n  name: \"%s\"\n", MINIMAL, value);
        else
          text = g_strdup_printf ("schema: 1\napp:\n  id: top.example.notes\n  name: \"%s\"\n  version: 1\n"
                                  "  summary: \"%s\"\n  description: \"%s\"\n",
                                  !strcmp (fields[f], "name") ? value : "N",
                                  !strcmp (fields[f], "summary") ? value : "S",
                                  !strcmp (fields[f], "description") ? value : "D");
        m = vd_manifest_parse (text, strlen (text), &error);
        if (raw && !m) {
          g_assert_nonnull (error);
          g_clear_error (&error);
          continue;
        }
        g_assert_no_error (error);
        /* (a line break of YAML's own, NEL or a separator, is folded to a space where it is written as itself) */
        if (raw && vd_manifest_is_valid (m)) {
          const char *got[] = { m->name, m->summary, m->description, m->publisher_name };

          for (guint g = 0; g < G_N_ELEMENTS (got); g++)
            g_assert_true (!got[g] || !strstr (got[g], ch));
          vd_manifest_free (m);
          continue;
        }
        if (vd_manifest_is_valid (m) || !has_problem (m, code))
          dump (m);
        g_assert_false (vd_manifest_is_valid (m));
        g_assert_true (has_problem (m, code));
        g_assert_true (has_problem (m, fields[f]));
        /* the problem does not carry the character itself */
        for (guint p = 0; p < m->problems->len; p++)
          g_assert_null (strstr (m->problems->pdata[p], ch));
        vd_manifest_free (m);
      }
    {
      g_autofree char *path = g_strconcat ("assets/icon", ch, "gnp.png", NULL);

      g_assert_false (vd_path_is_safe (path));
    }
  }

  /* what is text: letters of any script, symbols, a newline in the description */
  {
    const char *good = "schema: 1\napp:\n  id: top.example.notes\n"
                       "  name: \"Caf\xc3\xa9 \xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 "
                       "\xd7\xa9\xd7\x9c\xd7\x95\xd7\x9d "
                       "\xe6\x97\xa5\xe6\x9c\xac \xe2\x98\x95\"\n"
                       "  version: 1\n  summary: \"\xce\x9a\xce\xb1\xce\xbb\xce\xb7\xce\xbc\xce\xad\xcf\x81\xce\xb1 "
                       "\xf0\x9f\x98\x80\"\n  description: |\n    One line.\n    Two lines.\n";
    g_autoptr (VdManifest) m = parse (good);

    if (!vd_manifest_is_valid (m))
      dump (m);
    g_assert_true (vd_manifest_is_valid (m));
    g_assert_false (vd_char_is_invisible ('a'));
    g_assert_false (vd_char_is_invisible (0x05d0));     /* HEBREW LETTER ALEF */
    g_assert_false (vd_char_is_invisible (0x1f600));
    g_assert_true (vd_path_is_safe ("assets/\xc3\xa9t\xc3\xa9.png"));
    g_assert_false (vd_path_is_safe ("assets/\xff.png"));
  }
}

static VdManifest *
with_texts (const char *name, const char *summary, const char *description)
{
  g_autofree char *text = g_strdup_printf ("schema: 1\napp:\n  id: top.example.notes\n  name: \"%s\"\n  version: 1\n"
                                           "  summary: \"%s\"\n  description: \"%s\"\n", name, summary, description);

  return parse (text);
}

/* the zero-width non-joiner and joiner: between two characters that show, and nowhere else */
static void
test_joiners (void)
{
  /* Persian "notes", یادداشت‌ها, with its non-joiner; a family and a heart on fire, emoji joined, one with a
   * variation selector (a mark) before the joiner; a skin tone (a modifier symbol) before one */
  const char *persian = "\xdb\x8c\xd8\xa7\xd8\xaf\xd8\xaf\xd8\xa7\xd8\xb4\xd8\xaa\xe2\x80\x8c\xd9\x87\xd8\xa7";
  const char *family = "\xf0\x9f\x91\xa8\xe2\x80\x8d\xf0\x9f\x91\xa9\xe2\x80\x8d\xf0\x9f\x91\xa7";
  const char *fire = "\xe2\x9d\xa4\xef\xb8\x8f\xe2\x80\x8d\xf0\x9f\x94\xa5";
  const char *cook = "\xf0\x9f\xa7\x91\xf0\x9f\x8f\xbd\xe2\x80\x8d\xf0\x9f\x8d\xb3";
  const char *good[] = { persian, family, fire, cook, NULL };

  for (guint i = 0; good[i]; i++) {
    g_autofree char *summary = g_strconcat ("Notes ", good[i], " for you", NULL);
    g_autofree char *description = g_strconcat (good[i], "\\n", good[i], NULL);
    g_autoptr (VdManifest) m = with_texts (good[i], summary, description);

    if (!vd_manifest_is_valid (m))
      dump (m);
    g_assert_true (vd_manifest_is_valid (m));
    g_assert_cmpstr (m->name, ==, good[i]);
    g_assert_true (vd_app_name_is_valid (good[i]));
  }
  /* they are still not shown themselves, and no path has them */
  g_assert_true (vd_char_is_invisible (0x200c));
  g_assert_true (vd_char_is_invisible (0x200d));
  g_assert_false (vd_path_is_safe ("assets/a\xe2\x80\x8d" "b.png"));

  /* first, last, two together, next to a space, a newline, a tab, another format character or a separator */
  for (const char *j[] = { "\\u200C", "\\u200D", NULL }, **joiner = j; *joiner; joiner++) {
    const char *patterns[] = { "%sab", "ab%s", "a%s%sb", "a %sb", "a%s b", "a\\n%sb", "a%s\\nb", "a\\t%sb",
                               "a\\u202E%sb", "a%s\\uFEFFb", "a\\u2028%sb", "a%s\\u00A0b", "%s" };
    const char *code = !strcmp (*joiner, "\\u200C") ? "U+200C" : "U+200D";

    for (guint i = 0; i < G_N_ELEMENTS (patterns); i++) {
      g_autofree char *other = g_strdup (!strcmp (*joiner, "\\u200C") ? "\\u200D" : "\\u200C");
      /* (where the pattern has two, the second is the other joiner) */
      g_autofree char *value = g_strdup_printf (patterns[i], *joiner, other);
      const char *fields[] = { "name", "summary", "description" };

      for (guint f = 0; f < G_N_ELEMENTS (fields); f++) {
        g_autoptr (VdManifest) m = with_texts (f == 0 ? value : "N", f == 1 ? value : "S", f == 2 ? value : "D");

        if (vd_manifest_is_valid (m))
          g_printerr ("accepted: %s in %s\n", value, fields[f]);
        g_assert_false (vd_manifest_is_valid (m));
        g_assert_true (has_problem (m, fields[f]));
        g_assert_true (has_problem (m, code) || has_problem (m, "U+"));
      }
    }
  }
}

int
main (int argc, char **argv)
{
  g_test_init (&argc, &argv, NULL);
  g_test_add_func ("/manifest/full", test_full);
  g_test_add_func ("/manifest/minimal", test_minimal);
  g_test_add_func ("/manifest/device-permissions", test_device_permissions);
  g_test_add_func ("/manifest/usb-ids", test_usb_ids);
  g_test_add_func ("/manifest/executable", test_executable);
  g_test_add_func ("/manifest/wrong", test_wrong);
  g_test_add_func ("/manifest/all-problems", test_all_problems_at_once);
  g_test_add_func ("/manifest/hostile", test_hostile);
  g_test_add_func ("/manifest/load", test_load);
  g_test_add_func ("/manifest/ids-and-paths", test_ids_and_paths);
  g_test_add_func ("/manifest/invisible", test_invisible);
  g_test_add_func ("/manifest/joiners", test_joiners);
  return g_test_run ();
}
