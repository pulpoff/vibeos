/* Telegram's people screens (SPEC A1 §6b, D6) in the app on a headless weston (run-ui.sh) on the fake TDLib:
 *   the chat list's button opens New Message: New Group, New Channel, the header, the contacts by last seen time
 *   (the online first, then those seen at a time, then recently); the sort gives them by name with letters;
 *   a contact's tap opens their chat, New Message gone;
 *   New Group: two people chosen (their chips), a search, the name, the group made and opened;
 *   New Channel: the name, Done, the channel made and opened;
 *   the ⋮ menu: Contacts and New Group; the Contacts tab: its search, and Create New Contact (importContacts) opening
 *   the new contact's chat;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of them in DIR (contacts-*.png). */
#include "vg-app.h"
#include "vg-contact-row.h"
#include "vg-contacts.h"
#include "vg-pages.h"
#include "vg-window.h"
#include "vg-tg-fab.h"
#include "vg-tg-item-options.h"

#include <glib/gstdio.h>
#include <spongy-gtk.h>
#include <string.h>
#include <vibeos.h>

#define FAKE_CHATS 200          /* run-ui.sh's VIBEGRAM_FAKE_CHATS */
#define USER_BASE  2000000

static GtkWidget *window;
static guint warnings;

static GLogWriterOutput
log_writer (GLogLevelFlags level, const GLogField *fields, gsize n_fields, gpointer data)
{
  const char *message = "";

  for (gsize i = 0; i < n_fields; i++)
    if (g_str_equal (fields[i].key, "MESSAGE") && fields[i].length < 0)
      message = fields[i].value;
  if ((level & G_LOG_LEVEL_WARNING) && gtk_get_minor_version () < 20 && strstr (message, "Unknown @ rule"))
    return G_LOG_WRITER_HANDLED;
  if (level & (G_LOG_LEVEL_WARNING | G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_ERROR))
    warnings++;
  return g_log_writer_default (level, fields, n_fields, data);
}

static void
pump (guint ms)
{
  gint64 end = g_get_monotonic_time () + ms * 1000;

  while (g_get_monotonic_time () < end)
    {
      g_main_context_iteration (NULL, FALSE);
      g_usleep (2000);
    }
  while (g_main_context_iteration (NULL, FALSE))
    ;
}

static void
step (const char *what)
{
  gint64 end = g_get_monotonic_time () + 20 * G_USEC_PER_SEC;

  while (vg_window_step (window, what, NULL, NULL) == 0)
    {
      g_assert_cmpint (g_get_monotonic_time (), <, end);
      pump (50);
    }
  pump (150);
}

#define WAIT_FOR(cond, seconds)                                                                                       \
  G_STMT_START {                                                                                                      \
    gint64 wait_end = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;                                           \
    while (!(cond))                                                                                                   \
      {                                                                                                               \
        if (g_get_monotonic_time () > wait_end)                                                                       \
          g_error ("%s:%d: still not so after %d s: %s", __FILE__, __LINE__, (int) (seconds), #cond);              \
        pump (20);                                                                                                    \
      }                                                                                                               \
  } G_STMT_END

static void
shot (const char *screen)
{
  const char *dir = g_getenv ("VIBEGRAM_TEST_SHOTS");
  g_autofree char *file = NULL, *path = NULL, *arg = NULL;

  if (!dir || !*dir)
    return;
  g_mkdir_with_parents (dir, 0755);
  file = g_strdup_printf ("contacts-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  step (arg);
  g_print ("contacts: %s\n", path);
}

/* ---- the widgets ---- */

static GtkWidget *
find_type (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_type (child, type);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
find_tooltip (GtkWidget *widget, const char *text)
{
  if (gtk_widget_get_mapped (widget) && g_strcmp0 (gtk_widget_get_tooltip_text (widget), text) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_tooltip (child, text);

      if (found)
        return found;
    }
  return NULL;
}

/* a menu's row (vg_tg_item_options_add's), by its label */
static GtkWidget *
find_item (GtkWidget *widget, const char *text)
{
  if (VIBEOS_IS_PRESSABLE (widget) && g_strcmp0 (g_object_get_data (G_OBJECT (widget), "tg-item-label"), text) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = find_item (child, text);

      if (found)
        return found;
    }
  return NULL;
}

static guint
count_class (GtkWidget *widget, const char *css)
{
  guint n = gtk_widget_has_css_class (widget, css) && gtk_widget_get_mapped (widget) ? 1 : 0;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    n += count_class (child, css);
  return n;
}

static GtkWidget *
top (void)
{
  return vg_window_get_top_page (window);
}

/* the page on top when it is one of vg-contacts' (its list), else NULL */
static GtkWidget *
contacts_view (void)
{
  GtkWidget *page = top ();

  return page && gtk_widget_get_mapped (page) ? vg_contacts_page_get_view (page) : NULL;
}

static GListModel *
model (GtkWidget *view)
{
  return G_LIST_MODEL (gtk_list_view_get_model (GTK_LIST_VIEW (view)));
}

static VgContactItem *
item_at (GtkWidget *view, guint i)
{
  VgContactItem *item = g_list_model_get_item (model (view), i);

  g_object_unref (item);    /* the model keeps it */
  return item;
}

static guint
count_kind (GtkWidget *view, VgContactKind kind)
{
  guint n = 0;

  for (guint i = 0; i < g_list_model_get_n_items (model (view)); i++)
    n += item_at (view, i)->kind == kind;
  return n;
}

static int
find_kind (GtkWidget *view, VgContactKind kind, guint nth)
{
  for (guint i = 0; i < g_list_model_get_n_items (model (view)); i++)
    if (item_at (view, i)->kind == kind && nth-- == 0)
      return (int) i;
  return -1;
}

static void
activate (GtkWidget *view, int position)
{
  g_assert_cmpint (position, >=, 0);
  g_signal_emit_by_name (view, "activate", (guint) position);
  pump (300);
}

/* the fake's contacts: the first 80 chats' private ones, but every fourth */
static guint
n_contacts (void)
{
  guint n = 0;

  for (int i = 0; i < MIN (FAKE_CHATS, 80); i++)
    n += i % 10 <= 5 && i % 4 != 3;
  return n;
}

static int
seen_class (gint64 user)
{
  const VgUserData *u = vg_store_get_user (vg_app ()->store, user);

  g_assert_nonnull (u);
  return u->status == VG_STATUS_ONLINE ? 0 : u->status == VG_STATUS_OFFLINE ? 1 : 2;
}

static GtkWidget *
chat_list_fab (void)
{
  return find_type (window, VG_TYPE_TG_FAB);
}

static gint64
open_chat (void)
{
  return vg_window_get_open_chat (window);
}

/* ---- the checks ---- */

static void
check_new_message (void)
{
  GtkWidget *fab, *view, *sort;
  guint users;
  int first;
  g_autofree char *first_name = NULL, *second_name = NULL;

  fab = chat_list_fab ();
  g_assert_nonnull (fab);
  g_assert_true (vg_tg_fab_get_shown (VG_TG_FAB (fab)));
  shot ("chat-list");
  g_signal_emit_by_name (fab, "clicked");
  WAIT_FOR ((view = contacts_view ()) != NULL, 5);
  WAIT_FOR (count_kind (view, VG_CONTACT_USER) == n_contacts (), 10);
  /* New Group, New Channel, the shadow, the header, then the contacts */
  g_assert_cmpint (item_at (view, 0)->kind, ==, VG_CONTACT_ACTION);
  g_assert_cmpint (item_at (view, 1)->kind, ==, VG_CONTACT_ACTION);
  g_assert_cmpint (item_at (view, 2)->kind, ==, VG_CONTACT_SHADOW);
  g_assert_cmpint (item_at (view, 3)->kind, ==, VG_CONTACT_HEADER);
  g_assert_cmpstr (item_at (view, 3)->text, ==, "Sorted by last seen time");
  /* by last seen: online, then seen at a time, then recently */
  first = find_kind (view, VG_CONTACT_USER, 0);
  users = count_kind (view, VG_CONTACT_USER);
  g_assert_cmpint (seen_class (item_at (view, first)->user), ==, 0);
  for (guint i = 1; i < users; i++)
    g_assert_cmpint (seen_class (item_at (view, first + i - 1)->user), <=, seen_class (item_at (view, first + i)->user));
  pump (500);
  shot ("new-message");

  /* by name: the letters, the names in order */
  sort = find_tooltip (top (), "Change sorting");
  g_assert_nonnull (sort);
  g_signal_emit_by_name (sort, "clicked");
  pump (300);
  g_assert_true (g_settings_get_boolean (vg_app ()->settings, "contacts-sort-by-name"));
  g_assert_cmpstr (item_at (view, 3)->text, ==, "Sorted by name");
  first = find_kind (view, VG_CONTACT_USER, 0);
  g_assert_true (item_at (view, first)->by_name);
  g_assert_nonnull (item_at (view, first)->text);
  first_name = vg_contact_name (item_at (view, first)->user);
  second_name = vg_contact_name (item_at (view, first + 1)->user);
  g_assert_cmpint (g_utf8_collate (first_name, second_name), <=, 0);
  pump (400);
  shot ("by-name");
  g_signal_emit_by_name (sort, "clicked");
  pump (300);
  g_assert_false (g_settings_get_boolean (vg_app ()->settings, "contacts-sort-by-name"));

  /* a contact: their chat, New Message gone */
  {
    gint64 user = item_at (view, find_kind (view, VG_CONTACT_USER, 0))->user;

    activate (view, find_kind (view, VG_CONTACT_USER, 0));
    WAIT_FOR (open_chat () == user, 10);
    WAIT_FOR (contacts_view () == NULL, 5);
    pump (600);
    step ("back");
    pump (600);
  }
}

static void
check_new_group (void)
{
  GtkWidget *view, *entry;
  gint64 a, b;
  guint all;

  g_signal_emit_by_name (chat_list_fab (), "clicked");
  WAIT_FOR ((view = contacts_view ()) != NULL && count_kind (view, VG_CONTACT_USER) > 0, 10);
  activate (view, 0);
  WAIT_FOR ((view = contacts_view ()) != NULL && count_kind (view, VG_CONTACT_PICK) == n_contacts (), 10);
  /* by name, with letters */
  g_assert_cmpint (item_at (view, 0)->kind, ==, VG_CONTACT_SECTION);
  all = g_list_model_get_n_items (model (view));
  a = item_at (view, find_kind (view, VG_CONTACT_PICK, 0))->user;
  b = item_at (view, find_kind (view, VG_CONTACT_PICK, 2))->user;
  activate (view, find_kind (view, VG_CONTACT_PICK, 0));
  activate (view, find_kind (view, VG_CONTACT_PICK, 2));
  g_assert_true (item_at (view, find_kind (view, VG_CONTACT_PICK, 0))->checked);
  g_assert_false (item_at (view, find_kind (view, VG_CONTACT_PICK, 1))->checked);
  g_assert_cmpuint (count_class (top (), "vg-chip"), ==, 2);
  /* a tap again: off, and on again */
  activate (view, find_kind (view, VG_CONTACT_PICK, 2));
  g_assert_cmpuint (count_class (top (), "vg-chip"), ==, 1);
  activate (view, find_kind (view, VG_CONTACT_PICK, 2));
  g_assert_cmpuint (count_class (top (), "vg-chip"), ==, 2);
  pump (500);
  shot ("new-group");

  /* the search: the matches only, no letters */
  entry = g_object_get_data (G_OBJECT (top ()), "vg-contacts-entry");
  g_assert_nonnull (entry);
  gtk_editable_set_text (GTK_EDITABLE (entry), "anna");
  pump (300);
  g_assert_cmpuint (count_kind (view, VG_CONTACT_SECTION), ==, 0);
  g_assert_cmpuint (count_kind (view, VG_CONTACT_PICK), >, 0);
  g_assert_cmpuint (g_list_model_get_n_items (model (view)), <, all);
  gtk_editable_set_text (GTK_EDITABLE (entry), "");
  pump (300);
  g_assert_cmpuint (g_list_model_get_n_items (model (view)), ==, all);

  /* Next: the name */
  g_signal_emit_by_name (vg_contacts_page_get_fab (top ()), "clicked");
  WAIT_FOR (top () && g_object_get_data (G_OBJECT (top ()), "vg-final") && gtk_widget_get_mapped (top ()), 5);
  view = vg_contacts_page_get_view (top ());
  g_assert_cmpuint (count_kind (view, VG_CONTACT_PICK), ==, 2);
  g_assert_cmpint (item_at (view, find_kind (view, VG_CONTACT_PICK, 0))->user, ==, a);
  g_assert_cmpint (item_at (view, find_kind (view, VG_CONTACT_PICK, 1))->user, ==, b);
  entry = g_object_get_data (G_OBJECT (top ()), "vg-contacts-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), "Hiking friends");
  pump (500);
  shot ("group-name");
  g_signal_emit_by_name (vg_contacts_page_get_fab (top ()), "clicked");
  WAIT_FOR (open_chat () != 0 && vg_store_get_chat (vg_app ()->store, open_chat ()) &&
            g_strcmp0 (vg_store_get_chat (vg_app ()->store, open_chat ())->title, "Hiking friends") == 0, 10);
  g_assert_cmpint (vg_store_get_chat (vg_app ()->store, open_chat ())->kind, ==, VG_CHAT_GROUP);
  WAIT_FOR (contacts_view () == NULL, 5);
  pump (600);
  step ("back");
  pump (600);
}

static void
check_new_channel (void)
{
  GtkWidget *view, *entry, *done;

  g_signal_emit_by_name (chat_list_fab (), "clicked");
  WAIT_FOR ((view = contacts_view ()) != NULL && count_kind (view, VG_CONTACT_USER) > 0, 10);
  activate (view, 1);
  WAIT_FOR (top () && (done = g_object_get_data (G_OBJECT (top ()), "vg-contacts-done")) && gtk_widget_get_mapped (top ()),
            5);
  entry = g_object_get_data (G_OBJECT (top ()), "vg-contacts-entry");
  gtk_editable_set_text (GTK_EDITABLE (entry), "Garden notes");
  pump (500);
  shot ("new-channel");
  g_signal_emit_by_name (done, "clicked");
  WAIT_FOR (open_chat () != 0 && vg_store_get_chat (vg_app ()->store, open_chat ()) &&
            g_strcmp0 (vg_store_get_chat (vg_app ()->store, open_chat ())->title, "Garden notes") == 0, 10);
  g_assert_cmpint (vg_store_get_chat (vg_app ()->store, open_chat ())->kind, ==, VG_CHAT_CHANNEL);
  pump (600);
  step ("back");
  pump (600);
}

static void
check_menu (void)
{
  GtkWidget *menu, *item, *view;

  step ("list:menu");
  WAIT_FOR ((menu = find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VG_TYPE_TG_ITEM_OPTIONS)), 5);
  pump (400);
  g_assert_nonnull (find_item (menu, "New Group"));
  shot ("menu");
  item = find_item (menu, "Contacts");
  g_assert_nonnull (item);
  g_signal_emit_by_name (item, "clicked");
  WAIT_FOR ((view = contacts_view ()) != NULL && count_kind (view, VG_CONTACT_USER) == n_contacts (), 10);
  /* the ⋮ menu's: no New Group and New Channel rows */
  g_assert_cmpuint (count_kind (view, VG_CONTACT_ACTION), ==, 0);
  pump (600);
  step ("back");
  pump (600);
  g_assert_null (contacts_view ());
}

static void
check_tab (void)
{
  GtkWidget *page, *view, *fab, *search, *sheet;
  GtkWidget *entries[3];
  int n = 0;

  step ("maintab:1");
  pump (600);
  page = NULL;
  for (GtkWidget *w = find_tooltip (window, "Change sorting"); w; w = gtk_widget_get_parent (w))
    if (vg_contacts_page_get_fab (w))
      {
        page = w;
        break;
      }
  g_assert_nonnull (page);
  view = vg_contacts_page_get_view (page);
  WAIT_FOR (count_kind (view, VG_CONTACT_USER) == n_contacts (), 10);
  fab = vg_contacts_page_get_fab (page);
  g_assert_true (gtk_widget_get_mapped (fab));
  pump (500);
  shot ("tab");

  /* its search */
  search = find_tooltip (page, "Search Contacts");
  g_assert_nonnull (search);
  g_signal_emit_by_name (search, "clicked");
  WAIT_FOR (find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VIBEOS_TYPE_SEARCH_VIEW), 5);
  pump (400);
  vibeos_search_view_set_text (VIBEOS_SEARCH_VIEW (find_type (GTK_WIDGET (vibeos_window_get_overlay (window)),
                                                              VIBEOS_TYPE_SEARCH_VIEW)), "anna");
  pump (400);
  WAIT_FOR (count_kind (vg_contacts_page_get_view (page), VG_CONTACT_USER) > 0 &&
            count_kind (vg_contacts_page_get_view (page), VG_CONTACT_USER) < n_contacts (), 5);
  shot ("search");
  step ("back");
  pump (500);
  g_assert_null (find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VIBEOS_TYPE_SEARCH_VIEW));

  /* Create New Contact */
  WAIT_FOR (vg_tg_fab_get_shown (VG_TG_FAB (fab)), 5);
  pump (500);
  g_signal_emit_by_name (fab, "clicked");
  WAIT_FOR ((sheet = find_type (GTK_WIDGET (vibeos_window_get_overlay (window)), VIBEOS_TYPE_SHEET)), 5);
  pump (500);
  for (GtkWidget *w = find_type (sheet, GTK_TYPE_ENTRY); w && n < 3; )
    {
      entries[n++] = w;
      w = NULL;
      for (GtkWidget *c = gtk_widget_get_next_sibling (entries[n - 1]); c; c = gtk_widget_get_next_sibling (c))
        if (GTK_IS_ENTRY (c))
          {
            w = c;
            break;
          }
    }
  g_assert_cmpint (n, ==, 3);
  gtk_editable_set_text (GTK_EDITABLE (entries[0]), "Mira");
  gtk_editable_set_text (GTK_EDITABLE (entries[1]), "Holm");
  gtk_editable_set_text (GTK_EDITABLE (entries[2]), "+44 7700 900123");
  pump (300);
  shot ("new-contact");
  g_signal_emit_by_name (find_type (sheet, GTK_TYPE_BUTTON), "clicked");
  WAIT_FOR (open_chat () != 0 && vg_store_get_chat (vg_app ()->store, open_chat ()) &&
            g_strcmp0 (vg_store_get_chat (vg_app ()->store, open_chat ())->title, "Mira Holm") == 0, 10);
  pump (600);
  step ("back");
  pump (600);
  step ("maintab:0");
  pump (400);
}

static void
on_activate (GtkApplication *app)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");

  app = gtk_application_new ("vibeos.VibeGramContactsTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  g_settings_set_boolean (vg_app ()->settings, "archive-hint-shown", TRUE);
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1500);

  check_new_message ();
  check_new_group ();
  check_new_channel ();
  check_menu ();
  check_tab ();
  g_assert_cmpuint (warnings, ==, 0);
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
