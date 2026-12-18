/* test-nt-gallery: pictures from the Gallery's pick mode (nt-gallery.h), and added to a note as Notes adds them.
 * The Gallery is a stand-in on a bus of the test's own (GTestDBus), with the real interface
 * (apps/gallery/data/vibeos.Gallery.Picker1.xml, NT_PICKER_XML): it records the options it gets and answers as told. */
#include "nt-gallery.h"
#include "nt-store.h"

#include <glib/gstdio.h>
#include <string.h>

static GDBusConnection *bus, *gallery_bus;
static guint gallery_object, gallery_name;
static gboolean gallery_owned;

/* what the stand-in answers, and what it was asked */
static guint answer_response;
static const char *const *answer_uris;
static GVariant *asked;

static void
on_method_call (GDBusConnection *connection, const char *sender, const char *path, const char *interface,
                const char *method, GVariant *parameters, GDBusMethodInvocation *invocation, gpointer data)
{
  GVariantBuilder results;

  g_assert_cmpstr (method, ==, "Pick");
  g_clear_pointer (&asked, g_variant_unref);
  asked = g_variant_get_child_value (parameters, 0);
  g_variant_builder_init (&results, G_VARIANT_TYPE_VARDICT);
  if (answer_uris)
    g_variant_builder_add (&results, "{sv}", "uris", g_variant_new_strv (answer_uris, -1));
  g_dbus_method_invocation_return_value (invocation, g_variant_new ("(ua{sv})", answer_response, &results));
}

static const GDBusInterfaceVTable vtable = { on_method_call, NULL, NULL, { 0 } };

static void
on_name_acquired (GDBusConnection *connection, const char *name, gpointer data)
{
  gallery_owned = TRUE;
}

static void
gallery_up (void)
{
  g_autofree char *xml = NULL;
  g_autoptr(GDBusNodeInfo) node = NULL;
  g_autoptr(GError) error = NULL;

  g_assert_true (g_file_get_contents (g_getenv ("NT_PICKER_XML"), &xml, NULL, &error));
  node = g_dbus_node_info_new_for_xml (xml, &error);
  g_assert_no_error (error);
  gallery_object = g_dbus_connection_register_object (gallery_bus, "/vibeos/Gallery", node->interfaces[0], &vtable,
                                                      NULL, NULL, &error);
  g_assert_no_error (error);
  gallery_owned = FALSE;
  gallery_name = g_bus_own_name_on_connection (gallery_bus, "vibeos.Gallery", G_BUS_NAME_OWNER_FLAGS_NONE,
                                               on_name_acquired, NULL, NULL, NULL);
  while (!gallery_owned)
    g_main_context_iteration (NULL, TRUE);
}

static void
gallery_down (void)
{
  g_autoptr(GVariant) owner = NULL;

  g_bus_unown_name (gallery_name);
  g_dbus_connection_unregister_object (gallery_bus, gallery_object);
  g_dbus_connection_flush_sync (gallery_bus, NULL, NULL);
  /* gone from the bus, as the client sees it */
  while ((owner = g_dbus_connection_call_sync (bus, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                               "org.freedesktop.DBus", "GetNameOwner",
                                               g_variant_new ("(s)", "vibeos.Gallery"), NULL, G_DBUS_CALL_FLAGS_NONE,
                                               -1, NULL, NULL)))
    {
      g_clear_pointer (&owner, g_variant_unref);
      g_main_context_iteration (NULL, FALSE);
    }
}

static void
on_result (GObject *source, GAsyncResult *result, gpointer data)
{
  *(GAsyncResult **) data = g_object_ref (result);
}

/* nt_gallery_pick to its answer */
static GPtrArray *
pick (gboolean multiple, const char *token, GError **error)
{
  g_autoptr(GAsyncResult) result = NULL;

  nt_gallery_pick (bus, multiple, token, NULL, on_result, &result);
  while (!result)
    g_main_context_iteration (NULL, TRUE);
  return nt_gallery_pick_finish (result, error);
}

static void
rm_rf (const char *path)
{
  g_autoptr(GDir) d = g_dir_open (path, 0, NULL);
  const char *name;

  while (d && (name = g_dir_read_name (d)))
    {
      g_autofree char *child = g_build_filename (path, name, NULL);

      if (g_file_test (child, G_FILE_TEST_IS_DIR))
        rm_rf (child);
      else
        g_unlink (child);
    }
  g_rmdir (path);
}

/* several pictures picked, added to a note: copies in the note's own folder, which stay when the originals go */
static void
test_pick_several (void)
{
  g_autofree char *dir = g_dir_make_tmp ("nt-gallery-XXXXXX", NULL);
  g_autofree char *pictures = g_build_filename (dir, "Pictures", NULL);
  g_autofree char *a = g_build_filename (pictures, "IMG_1.jpg", NULL);
  g_autofree char *b = g_build_filename (pictures, "screen shot.png", NULL);
  g_autofree char *notes = g_build_filename (dir, "notes", NULL);
  g_autofree char *a_uri = g_filename_to_uri (a, NULL, NULL), *b_uri = g_filename_to_uri (b, NULL, NULL);
  const char *uris[] = { a_uri, b_uri, "https://example.org/not-a-file.jpg", NULL };
  g_autoptr(GPtrArray) paths = NULL;
  g_autoptr(GError) error = NULL;
  g_autofree const char **types = NULL;
  g_autofree char *id = NULL;
  gboolean multiple = FALSE;
  const char *token = NULL;
  NtStore *store;
  NtNote *note;

  g_mkdir_with_parents (pictures, 0755);
  g_assert_true (g_file_set_contents (a, "jpeg one", -1, NULL));
  g_assert_true (g_file_set_contents (b, "png two", -1, NULL));
  answer_response = 0;
  answer_uris = uris;
  paths = pick (TRUE, "token-1", &error);
  g_assert_no_error (error);
  /* what Notes asks for: several pictures, pictures only, its window's token */
  g_assert_true (g_variant_lookup (asked, "multiple", "b", &multiple));
  g_assert_true (multiple);
  g_assert_true (g_variant_lookup (asked, "mime-types", "^a&s", &types));
  g_assert_cmpuint (g_strv_length ((char **) types), ==, 1);
  g_assert_cmpstr (types[0], ==, "image/*");
  g_assert_true (g_variant_lookup (asked, "activation-token", "&s", &token));
  g_assert_cmpstr (token, ==, "token-1");
  /* the local files, in the Gallery's order; not the URI that is no file */
  g_assert_cmpuint (paths->len, ==, 2);
  g_assert_cmpstr (paths->pdata[0], ==, a);
  g_assert_cmpstr (paths->pdata[1], ==, b);

  /* added as the editor adds them (import_picture): each one copied into the note */
  store = nt_store_new (notes, &error);
  g_assert_no_error (error);
  note = nt_store_create (store);
  id = g_strdup (note->id);
  nt_store_save (store, note);
  for (guint i = 0; i < paths->len; i++)
    {
      NtAttachment *attachment = nt_store_import (store, note, NT_ATTACHMENT_IMAGE, paths->pdata[i], &error);

      g_assert_no_error (error);
      g_assert_nonnull (attachment);
    }
  nt_store_save (store, note);
  nt_store_flush (store);
  g_assert_cmpuint (note->attachments->len, ==, 2);

  /* the originals gone, the note still has its pictures, after a restart too */
  g_unlink (a);
  g_unlink (b);
  g_object_unref (store);
  store = nt_store_new (notes, &error);
  g_assert_no_error (error);
  note = nt_store_lookup (store, id);
  g_assert_nonnull (note);
  g_assert_cmpuint (note->attachments->len, ==, 2);
  for (guint i = 0; i < 2; i++)
    {
      NtAttachment *attachment = note->attachments->pdata[i];
      g_autofree char *own = nt_store_attachment_path (store, note, attachment->file);
      g_autofree char *data = NULL;

      g_assert_cmpint (attachment->kind, ==, NT_ATTACHMENT_IMAGE);
      g_assert_true (g_str_has_prefix (own, notes));
      g_assert_true (g_file_get_contents (own, &data, NULL, NULL));
      g_assert_cmpstr (data, ==, i == 0 ? "jpeg one" : "png two");
    }
  g_object_unref (store);
  rm_rf (dir);
}

/* the user cancelled (1), or the pick ended otherwise (2): nothing, and no error */
static void
test_cancelled (void)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GPtrArray) paths = NULL;
  const char *uris[] = { "file:///never/given.jpg", NULL };

  for (guint response = 1; response <= 2; response++)
    {
      answer_response = response;
      answer_uris = uris;
      g_clear_pointer (&paths, g_ptr_array_unref);
      paths = pick (FALSE, NULL, &error);
      g_assert_no_error (error);
      g_assert_cmpuint (paths->len, ==, 0);
      /* no token: none sent */
      g_assert_false (g_variant_lookup (asked, "activation-token", "&s", NULL));
    }
}

/* no Gallery to ask: an error, which the editor answers with the file dialog */
static void
test_no_gallery (void)
{
  g_autoptr(GError) error = NULL;
  g_autoptr(GPtrArray) paths = NULL;

  gallery_down ();
  paths = pick (TRUE, NULL, &error);
  g_assert_null (paths);
  g_assert_nonnull (error);
  gallery_up ();
}

int
main (int argc, char **argv)
{
  g_autoptr(GTestDBus) test_bus = NULL;
  g_autoptr(GError) error = NULL;
  int status;

  g_test_init (&argc, &argv, NULL);
  test_bus = g_test_dbus_new (G_TEST_DBUS_NONE);
  g_test_dbus_up (test_bus);
  bus = g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (test_bus),
                                                G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
                                                  | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                NULL, NULL, &error);
  g_assert_no_error (error);
  gallery_bus = g_dbus_connection_new_for_address_sync (g_test_dbus_get_bus_address (test_bus),
                                                        G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT
                                                          | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
                                                        NULL, NULL, &error);
  g_assert_no_error (error);
  gallery_up ();

  g_test_add_func ("/gallery/pick-several", test_pick_several);
  g_test_add_func ("/gallery/cancelled", test_cancelled);
  g_test_add_func ("/gallery/no-gallery", test_no_gallery);
  status = g_test_run ();

  gallery_down ();
  g_clear_pointer (&asked, g_variant_unref);
  g_dbus_connection_close_sync (gallery_bus, NULL, NULL);
  g_dbus_connection_close_sync (bus, NULL, NULL);
  g_clear_object (&gallery_bus);
  g_clear_object (&bus);
  g_test_dbus_down (test_bus);
  return status;
}
