/* Chat Folders as Telegram Android's (vg-folders.c), in the app on a headless weston (run-ui.sh) on the fake backend,
 * whose folders are People and Channels and whose recommended ones Unread and Personal:
 *   Settings' Chat Folders row, between Data and Storage and Devices, opens Folders: the hint, Recommended Folders,
 *   Folders (All Chats first, People, Channels), Create New Folder;
 *   Personal added from its recommendation: gone from them, a folder, and at once a tab over the chat list;
 *   New Folder: no Create until there is something in it; Add Chats: the picker's chat types and chats, each chat with
 *   the folders it is in; Groups and eight chats chosen (spans, "8 of 100 selected"), a search and a chat picked from
 *   it (the search ended); back in the folder, its name filled in (Groups) but the title still New Folder, five chats
 *   and Show 3 More Chats; a name typed (the title follows, the count of what is left); Create: the folder in the
 *   list and its tab, whose list has its chats;
 *   the folder again: no Save until changed; a chat held and taken off after its alert; Back asks (Apply Changes?),
 *   Discard leaves it as it was; renamed and saved, the tab's name too; Remove Chats: Muted left out;
 *   a new folder with only Contacts: Back asks (Create Folder?), Discard makes nothing;
 *   a folder deleted from its ⋮ (Edit, Delete) after its alert, another from its own Delete Folder: their tabs go;
 *   right to left, the list, the picker and a new folder;
 *   no warning on the way.
 * With VIBEGRAM_TEST_SHOTS=DIR, pictures of them in DIR. */
#include "vg-app.h"
#include "vg-folders.h"
#include "vg-pages.h"
#include "vg-tg-cells.h"
#include "vg-tg-filter-tabs.h"
#include "vg-window.h"

#include <glib/gstdio.h>
#include <string.h>
#include <vibeos.h>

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
      if (g_get_monotonic_time () > end)
        {
          g_autofree char *page = vg_folders_describe (window);

          g_error ("%s could not be done; the page:\n%s", what, page ? page : "(none of the folders')");
        }
      pump (50);
    }
  pump (150);
}

static void
folders (const char *what)
{
  g_autofree char *s = g_strconcat ("folders:", what, NULL);

  step (s);
}

#define WAIT_FOR(cond, seconds)                                                                                       \
  G_STMT_START {                                                                                                      \
    gint64 wait_end = g_get_monotonic_time () + (seconds) * G_USEC_PER_SEC;                                           \
    while (!(cond))                                                                                                   \
      {                                                                                                               \
        if (g_get_monotonic_time () > wait_end)                                                                       \
          {                                                                                                           \
            g_autofree char *page = vg_folders_describe (window);                                                     \
                                                                                                                      \
            g_error ("%s:%d: still not so after %d s: %s; the page:\n%s", __FILE__, __LINE__, (int) (seconds), #cond, \
                     page ? page : "(none of the folders')");                                                         \
          }                                                                                                           \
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
  file = g_strdup_printf ("chat-folders-%s.png", screen);
  path = g_build_filename (dir, file, NULL);
  arg = g_strconcat ("shot:", path, NULL);
  /* the page's slide in, an alert's fade in done */
  pump (450);
  step (arg);
  g_print ("chat-folders: %s\n", path);
}

/* ---- what the pages show ---- */

/* the page on top shows `line` (vg_folders_describe's) */
static gboolean
shows (const char *line)
{
  g_autofree char *page = vg_folders_describe (window);
  g_autofree char *all = page ? g_strconcat ("\n", page, NULL) : NULL;
  g_autofree char *needle = g_strconcat ("\n", line, "\n", NULL);

  return all && strstr (all, needle) != NULL;
}

/* how many of its lines start with `prefix` */
static guint
count_lines (const char *prefix)
{
  g_autofree char *page = vg_folders_describe (window);
  g_auto (GStrv) lines = page ? g_strsplit (page, "\n", -1) : NULL;
  guint n = 0;

  for (guint i = 0; lines && lines[i]; i++)
    n += g_str_has_prefix (lines[i], prefix);
  return n;
}

static gboolean
shows_prefix (const char *prefix)
{
  return count_lines (prefix) > 0;
}

static GtkWidget *
first_class (GtkWidget *widget, const char *name)
{
  if (gtk_widget_has_css_class (widget, name) && gtk_widget_get_mapped (widget))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = first_class (child, name);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
first_type (GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE (widget, type))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = first_type (child, type);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
label_is (GtkWidget *widget, const char *text)
{
  if (GTK_IS_LABEL (widget) && gtk_widget_get_mapped (widget) && g_str_equal (gtk_label_get_text (GTK_LABEL (widget)), text))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = label_is (child, text);

      if (found)
        return found;
    }
  return NULL;
}

static GtkWidget *
cell_titled (GtkWidget *widget, const char *title)
{
  if (gtk_widget_has_css_class (widget, "tg-cell") && gtk_widget_get_mapped (widget) &&
      g_strcmp0 (vg_tg_cell_get_title (widget), title) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = cell_titled (child, title);

      if (found)
        return found;
    }
  return NULL;
}

/* the mapped widget whose `key` is `value` */
static GtkWidget *
with_string (GtkWidget *widget, const char *key, const char *value)
{
  if (gtk_widget_get_mapped (widget) && g_strcmp0 (g_object_get_data (G_OBJECT (widget), key), value) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    {
      GtkWidget *found = with_string (child, key, value);

      if (found)
        return found;
    }
  return NULL;
}

/* the alert open now (the last), or NULL */
static GtkWidget *
dialog (void)
{
  GtkOverlay *overlay = vibeos_window_get_overlay (window);

  for (GtkWidget *child = gtk_widget_get_last_child (GTK_WIDGET (overlay)); child;
       child = gtk_widget_get_prev_sibling (child))
    if (VIBEOS_IS_DIALOG (child) && gtk_widget_get_mapped (child) && !g_object_get_data (G_OBJECT (child), "vg-backed") &&
        !g_object_get_data (G_OBJECT (child), "test-answered"))
      return child;
  return NULL;
}

/* the open alert, its title and button `label` pressed */
static void
press (const char *title, const char *label)
{
  GtkWidget *d, *text, *button;

  WAIT_FOR ((d = dialog ()) != NULL, 5);
  g_assert_nonnull (label_is (d, title));
  text = label_is (d, label);
  g_assert_nonnull (text);
  button = gtk_widget_get_ancestor (text, VIBEOS_TYPE_PRESSABLE);
  g_assert_nonnull (button);
  g_object_set_data (G_OBJECT (d), "test-answered", GINT_TO_POINTER (1));
  g_signal_emit_by_name (button, "clicked");
  /* its fade out */
  pump (400);
}

static guint
tabs (void)
{
  GtkWidget *bar = first_type (vg_window_get_list_page (window), VG_TYPE_TG_FILTER_TABS);

  return bar && gtk_widget_get_visible (bar) ? vg_tg_filter_tabs_get_count (VG_TG_FILTER_TABS (bar)) : 0;
}

/* the folder named `name`'s id, as TDLib gave the folders; 0 for none */
static int
folder_id (const char *name)
{
  GArray *folders = vg_store_get_folders (vg_app ()->store);

  for (guint i = 0; i < folders->len; i++)
    if (g_str_equal (g_array_index (folders, VgFolder, i).name, name))
      return g_array_index (folders, VgFolder, i).id;
  return 0;
}

/* the first `n` chats of the main list that are not groups, nor in `skip` */
static GArray *
some_chats (guint n)
{
  GListModel *model = G_LIST_MODEL (vg_store_get_list (vg_app ()->store, VG_LIST_MAIN));
  GArray *ids = g_array_new (FALSE, FALSE, sizeof (gint64));

  for (guint i = 0; i < g_list_model_get_n_items (model) && ids->len < n; i++)
    {
      g_autoptr (VgChat) chat = g_list_model_get_item (model, i);

      if (chat->kind == VG_CHAT_PRIVATE || chat->kind == VG_CHAT_CHANNEL)
        g_array_append_val (ids, chat->id);
    }
  g_assert_cmpuint (ids->len, ==, n);
  return ids;
}

static void
on_activate (GApplication *app)
{
}

int
main (int argc, char **argv)
{
  g_autoptr (GtkApplication) app = NULL;
  g_autoptr (GArray) chats = NULL;
  GtkWidget *row;
  int work, personal;
  guint tabs_before;
  VgListSwipe swipe;

  g_log_set_writer_func (log_writer, NULL, NULL);
  gtk_init ();
  vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
  vibeos_css_load_resource ("/vibeos/VibeGram/vibegram.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_icon_theme_add_resource_path (gtk_icon_theme_get_for_display (gdk_display_get_default ()),
                                    "/vibeos/VibeGram/icons");
  app = gtk_application_new ("vibeos.VibeGramChatFoldersTest", G_APPLICATION_NON_UNIQUE);
  g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
  g_assert_true (g_application_register (G_APPLICATION (app), NULL, NULL));
  vg_app_setup (app);
  g_settings_set_string (vg_app ()->settings, "theme", "light");
  window = vg_window_new ();
  gtk_window_present (GTK_WINDOW (window));
  pump (500);

  step ("login:");
  step ("login:phone:+44 20 7946 0000");
  pump (300);
  step ("login:code:12345");
  step ("ready");
  pump (1500);
  WAIT_FOR (tabs () == 3, 10);
  chats = some_chats (8);

  /* ---- Settings' row, the folders ---- */
  step ("settings");
  pump (600);
  row = cell_titled (first_class (window, "tg-settings"), "Chat Folders");
  g_assert_nonnull (row);
  g_assert_true (gtk_widget_get_prev_sibling (row) == cell_titled (first_class (window, "tg-settings"), "Data and Storage"));
  g_assert_true (gtk_widget_get_next_sibling (row) == cell_titled (first_class (window, "tg-settings"), "Devices"));
  g_signal_emit_by_name (row, "clicked");
  WAIT_FOR (shows ("suggested:Personal:Only messages from personal chats."), 10);
  g_assert_true (shows ("suggested:Unread:New messages from all chats."));
  g_assert_true (shows ("folder:0:All Chats"));
  g_assert_true (shows ("folder:1:People"));
  g_assert_true (shows ("folder:2:Channels"));
  g_assert_true (shows ("create"));
  g_assert_nonnull (label_is (vg_window_get_top_page (window),
                              "Create folders for different groups of chats and quickly switch between them."));
  /* the hint's Lottie played to its end */
  pump (3000);
  shot ("list");

  /* ---- a recommended folder added: its tab at once ---- */
  folders ("tap:add:1");
  WAIT_FOR (!shows_prefix ("suggested:Personal"), 10);
  personal = folder_id ("Personal");
  g_assert_cmpint (personal, >, 0);
  {
    g_autofree char *line = g_strdup_printf ("folder:%d:Personal", personal);

    WAIT_FOR (shows (line), 5);
  }
  g_assert_true (shows_prefix ("suggested:Unread"));
  WAIT_FOR (tabs () == 4, 5);
  shot ("added");

  /* ---- a new folder: the chats picked ---- */
  folders ("tap:create");
  WAIT_FOR (shows ("title:New Folder"), 5);
  g_assert_true (shows ("done:0"));
  g_assert_true (shows ("in:add"));
  g_assert_true (shows ("out:add"));
  g_assert_false (shows ("delete"));
  shot ("new");
  folders ("tap:in:add");
  WAIT_FOR (shows ("title:Include Chats"), 5);
  g_assert_true (shows ("subtitle:up to 100 chats"));
  g_assert_true (shows ("placeholder:Search for users and groups..."));
  for (const char **t = (const char *[]) { "contacts", "non_contacts", "groups", "channels", "bots", NULL }; *t; t++)
    {
      g_autofree char *line = g_strdup_printf ("row:type:%s:0", *t);

      g_assert_true (shows (line));
    }
  g_assert_false (shows_prefix ("row:type:muted"));
  g_assert_true (shows ("section:Chat types"));
  g_assert_true (shows ("section:Chats"));
  /* the chats, each with the folders it is in */
  g_assert_true (count_lines ("row:chat:") > 10);
  {
    g_autofree char *page = vg_folders_describe (window);

    g_assert_nonnull (strstr (page, ":People, Personal:0\n"));
  }
  folders ("pick:type:groups");
  for (guint i = 0; i < 7; i++)
    {
      g_autofree char *pick = g_strdup_printf ("pick:chat:%" G_GINT64_FORMAT, g_array_index (chats, gint64, i));

      folders (pick);
    }
  g_assert_true (shows ("subtitle:7 of 100 selected"));
  g_assert_true (shows ("span:type:groups"));
  g_assert_true (shows ("placeholder:"));
  {
    g_autofree char *line = g_strdup_printf ("span:chat:%" G_GINT64_FORMAT, g_array_index (chats, gint64, 0));

    g_assert_true (shows (line));
  }
  shot ("picker");
  /* a search, a chat picked from it: the search ends */
  {
    VgChat *chat = vg_store_get_chat (vg_app ()->store, g_array_index (chats, gint64, 7));
    g_autofree char *query = g_strdup_printf ("search:%s", chat->title);
    g_autofree char *pick = g_strdup_printf ("pick:chat:%" G_GINT64_FORMAT, chat->id);

    folders (query);
    g_assert_false (shows ("section:Chat types"));
    g_assert_true (count_lines ("row:chat:") >= 1);
    shot ("search");
    folders (pick);
    g_assert_true (shows ("section:Chat types"));
    g_assert_true (shows ("subtitle:8 of 100 selected"));
  }
  folders ("ok");
  WAIT_FOR (shows ("title:New Folder"), 5);
  /* the name filled in, not typed: the title stays */
  g_assert_true (shows ("name:Groups"));
  g_assert_true (shows ("left:6"));
  g_assert_true (shows ("done:1"));
  g_assert_true (shows ("in:type:groups"));
  g_assert_cmpuint (count_lines ("in:chat:"), ==, 5);
  g_assert_true (shows ("in:more:Show 3 More Chats"));
  shot ("new-filled");
  folders ("tap:in:more");
  g_assert_cmpuint (count_lines ("in:chat:"), ==, 8);
  g_assert_false (shows_prefix ("in:more"));
  folders ("name:Work");
  g_assert_true (shows ("title:Work"));
  g_assert_true (shows ("left:8"));
  tabs_before = tabs ();
  folders ("done");
  WAIT_FOR (shows ("create"), 10);
  work = folder_id ("Work");
  g_assert_cmpint (work, >, 0);
  {
    g_autofree char *line = g_strdup_printf ("folder:%d:Work", work);

    g_assert_true (shows (line));
  }
  WAIT_FOR (tabs () == tabs_before + 1, 5);
  shot ("created");

  /* ---- its tab: its chats ---- */
  step ("back");
  step ("back");
  pump (500);
  {
    g_autofree char *tab = g_strdup_printf ("list:tab:%u", tabs () - 1);

    step (tab);
  }
  WAIT_FOR (vg_chat_list_page_get_swipe (vg_window_get_list_page (window), &swipe) && swipe.list == work &&
            swipe.rows >= 8, 10);

  /* ---- the folder again: a chat taken off, Back asks, Discard ---- */
  step ("settings:folders");
  {
    g_autofree char *open = g_strdup_printf ("tap:folder:%d", work);
    g_autofree char *hold = g_strdup_printf ("hold:in:chat:%" G_GINT64_FORMAT, g_array_index (chats, gint64, 0));

    WAIT_FOR (shows ("create"), 10);
    folders (open);
    WAIT_FOR (shows ("title:Work"), 10);
    g_assert_true (shows ("done:0"));
    g_assert_true (shows ("delete"));
    g_assert_cmpuint (count_lines ("in:chat:"), ==, 5);
    shot ("edit");
    folders ("tap:in:more");
    folders (hold);
    shot ("remove-alert");
    press ("Remove exception", "Remove");
    g_assert_cmpuint (count_lines ("in:chat:"), ==, 7);
    g_assert_true (shows ("done:1"));
    step ("back");
    shot ("apply-alert");
    press ("Apply Changes?", "Discard");
    WAIT_FOR (shows ("create"), 5);
    /* as it was */
    folders (open);
    WAIT_FOR (shows ("title:Work"), 10);
    folders ("tap:in:more");
    g_assert_cmpuint (count_lines ("in:chat:"), ==, 8);
  }
  /* renamed, Muted left out, saved: the tab follows */
  folders ("name:Team");
  g_assert_true (shows ("title:Team"));
  folders ("tap:out:add");
  WAIT_FOR (shows ("title:Exclude Chats"), 5);
  g_assert_true (shows ("row:type:muted:0"));
  g_assert_false (shows_prefix ("row:type:groups"));
  folders ("pick:type:muted");
  shot ("exclude");
  folders ("ok");
  WAIT_FOR (shows ("out:type:muted"), 5);
  g_assert_true (shows ("in:type:groups"));
  folders ("done");
  WAIT_FOR (shows ("create"), 10);
  g_assert_cmpint (folder_id ("Team"), ==, work);
  g_assert_cmpint (folder_id ("Work"), ==, 0);

  /* ---- a new one with Contacts only, given up ---- */
  folders ("tap:create");
  WAIT_FOR (shows ("title:New Folder"), 5);
  folders ("tap:in:add");
  WAIT_FOR (shows ("title:Include Chats"), 5);
  folders ("pick:type:contacts");
  folders ("ok");
  WAIT_FOR (shows ("name:Contacts"), 5);
  g_assert_true (shows ("done:1"));
  step ("back");
  shot ("create-alert");
  press ("Create Folder?", "Discard");
  WAIT_FOR (shows ("create"), 5);
  g_assert_cmpint (folder_id ("Contacts"), ==, 0);

  /* ---- deleted: Team from its ⋮, Personal from its own page ---- */
  tabs_before = tabs ();
  {
    g_autofree char *menu = g_strdup_printf ("tap:menu:%d", work);
    GtkWidget *item;

    folders (menu);
    WAIT_FOR ((item = with_string (window, "tg-item-label", "Delete")) != NULL, 5);
    g_assert_nonnull (with_string (window, "tg-item-label", "Edit"));
    shot ("menu");
    g_signal_emit_by_name (item, "clicked");
    pump (300);
    press ("Delete Folder", "Delete");
    WAIT_FOR (folder_id ("Team") == 0, 10);
    WAIT_FOR (tabs () == tabs_before - 1, 5);
  }
  {
    g_autofree char *open = g_strdup_printf ("tap:folder:%d", personal);

    folders (open);
    WAIT_FOR (shows ("title:Personal"), 10);
    folders ("tap:delete");
    press ("Delete Folder", "Delete");
    WAIT_FOR (shows ("create"), 10);
    WAIT_FOR (folder_id ("Personal") == 0, 5);
    WAIT_FOR (tabs () == tabs_before - 2, 5);
    /* recommended again (the fake leaves out those the account has by name) */
  }
  shot ("deleted");

  /* right to left: the cells and the spans mirrored */
  gtk_widget_set_default_direction (GTK_TEXT_DIR_RTL);
  pump (300);
  shot ("rtl-list");
  folders ("tap:create");
  WAIT_FOR (shows ("title:New Folder"), 5);
  folders ("tap:in:add");
  WAIT_FOR (shows ("title:Include Chats"), 5);
  folders ("pick:type:bots");
  {
    g_autofree char *pick = g_strdup_printf ("pick:chat:%" G_GINT64_FORMAT, g_array_index (chats, gint64, 1));

    folders (pick);
  }
  shot ("rtl-picker");
  folders ("ok");
  WAIT_FOR (shows ("in:type:bots"), 5);
  shot ("rtl-edit");
  step ("back");
  press ("Create Folder?", "Discard");
  WAIT_FOR (shows ("create"), 5);
  gtk_widget_set_default_direction (GTK_TEXT_DIR_LTR);

  /* the night theme */
  g_settings_set_string (vg_app ()->settings, "theme", "dark");
  pump (500);
  shot ("list-dark");

  pump (300);
  g_assert_cmpuint (warnings, ==, 0);
  g_print ("chat-folders: the row, the list, one recommended added, one made from the picker, edited, discarded, "
           "deleted twice; the tabs following\n");
  gtk_window_destroy (GTK_WINDOW (window));
  pump (300);
  return 0;
}
