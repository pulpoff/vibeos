/* The car screen's messages (home.h): the Messaging's conversations, read from its store (bugle_db, read-only, as
 * the Messaging app reads it), and short replies sent through its service (vibeos.Messaging.Sms). While the car
 * moves the texts are not on the screen: a conversation shows who and when, and its replies. */
#include "home.h"

#include <glib/gi18n.h>
#include <sqlite3.h>

#define SMS_NAME "vibeos.Messaging.Sms"
#define SMS_PATH "/vibeos/Messaging/Sms"
#define SMS_IFACE "vibeos.Messaging.Sms"

struct HomeMessages {
    Home *home;
    GtkWidget *page, *stack, *list, *empty;
    GtkWidget *conv_title, *conv_texts, *conv_note;
    gint64 conv_id;
    GtkWidget *card_title, *card_detail;
    guint changed_sub;
};

static sqlite3 *
open_store (void)
{
    g_autofree char *path = g_build_filename (g_get_user_data_dir (), "vibeos-messaging", "bugle_db", NULL);
    sqlite3 *db = NULL;
    if (!g_file_test (path, G_FILE_TEST_EXISTS) ||
        sqlite3_open_v2 (path, &db, SQLITE_OPEN_READONLY, NULL) != SQLITE_OK) {
        if (db)
            sqlite3_close (db);
        return NULL;
    }
    sqlite3_busy_timeout (db, 500);
    return db;
}

static char *
when_text (gint64 ms)
{
    g_autoptr (GDateTime) when = g_date_time_new_from_unix_local (ms / 1000);
    g_autoptr (GDateTime) now = g_date_time_new_now_local ();
    if (!when)
        return g_strdup ("");
    if (g_date_time_get_year (when) == g_date_time_get_year (now) &&
        g_date_time_get_day_of_year (when) == g_date_time_get_day_of_year (now))
        return g_date_time_format (when, "%H:%M");
    return g_date_time_format (when, "%d %b");
}

/* ---- one conversation ---- */

static void
show_conversation (struct HomeMessages *m)
{
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child (m->conv_texts)))
        gtk_box_remove (GTK_BOX (m->conv_texts), child);
    gtk_widget_set_visible (m->conv_note, m->home->driving);
    if (m->home->driving)
        return;
    sqlite3 *db = open_store ();
    sqlite3_stmt *q = NULL;
    if (!db || sqlite3_prepare_v2 (db,
                                   "SELECT (SELECT group_concat(text, '') FROM parts WHERE message_id = m._id),"
                                   " m.received_timestamp"
                                   " FROM messages m WHERE m.conversation_id = ?"
                                   " ORDER BY m.received_timestamp DESC, m._id DESC LIMIT 4",
                                   -1, &q, NULL) != SQLITE_OK) {
        if (db)
            sqlite3_close (db);
        return;
    }
    sqlite3_bind_int64 (q, 1, m->conv_id);
    GPtrArray *rows = g_ptr_array_new ();
    while (sqlite3_step (q) == SQLITE_ROW) {
        const char *text = (const char *) sqlite3_column_text (q, 0);
        g_autofree char *at = when_text (sqlite3_column_int64 (q, 1));
        GtkWidget *bubble = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
        gtk_widget_add_css_class (bubble, "car-bubble");
        GtkWidget *label = gtk_label_new (text ? text : "");
        gtk_label_set_wrap (GTK_LABEL (label), TRUE);
        gtk_label_set_xalign (GTK_LABEL (label), 0);
        gtk_label_set_lines (GTK_LABEL (label), 3);
        gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
        GtkWidget *time = gtk_label_new (at);
        gtk_widget_add_css_class (time, "car-dim");
        gtk_label_set_xalign (GTK_LABEL (time), 0);
        gtk_box_append (GTK_BOX (bubble), label);
        gtk_box_append (GTK_BOX (bubble), time);
        g_ptr_array_add (rows, bubble);
    }
    sqlite3_finalize (q);
    sqlite3_close (db);
    /* oldest first, the newest at the bottom */
    for (guint i = rows->len; i > 0; i--)
        gtk_box_append (GTK_BOX (m->conv_texts), rows->pdata[i - 1]);
    g_ptr_array_unref (rows);
}

static void
reply (GtkButton *b, struct HomeMessages *m)
{
    const char *text = gtk_button_get_label (b);
    g_dbus_connection_call (m->home->bus, SMS_NAME, SMS_PATH, SMS_IFACE, "Send",
                            g_variant_new ("(xs)", m->conv_id, text), NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000,
                            NULL, NULL, NULL);
    gtk_stack_set_visible_child_name (GTK_STACK (m->stack), "list");
}

static void
back_to_list (GtkButton *b, struct HomeMessages *m)
{
    gtk_stack_set_visible_child_name (GTK_STACK (m->stack), "list");
}

static void
ask_vibe (GtkButton *b, struct HomeMessages *m)
{
    home_assistant (m->home);
}

static void
row_activated (GtkListBox *list, GtkListBoxRow *row, struct HomeMessages *m)
{
    m->conv_id = GPOINTER_TO_SIZE (g_object_get_data (G_OBJECT (row), "id"));
    gtk_label_set_text (GTK_LABEL (m->conv_title), g_object_get_data (G_OBJECT (row), "name"));
    g_dbus_connection_call (m->home->bus, SMS_NAME, SMS_PATH, SMS_IFACE, "MarkRead", g_variant_new ("(x)", m->conv_id),
                            NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, 5000, NULL, NULL, NULL);
    show_conversation (m);
    gtk_stack_set_visible_child_name (GTK_STACK (m->stack), "conversation");
}

/* ---- the list ---- */

static void
reload (struct HomeMessages *m)
{
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child (m->list)))
        gtk_list_box_remove (GTK_LIST_BOX (m->list), child);
    int limit = m->home->driving ? HOME_DRIVING_ROWS : 30;
    sqlite3 *db = open_store ();
    sqlite3_stmt *q = NULL;
    int n = 0, unread_total = 0;
    if (db && sqlite3_prepare_v2 (db,
                                  "SELECT c._id, c.name, c.snippet_text, c.sort_timestamp,"
                                  " EXISTS (SELECT 1 FROM messages WHERE conversation_id = c._id AND read = 0)"
                                  " FROM conversations c WHERE c.archive_status = 0"
                                  " AND c.latest_message_id IS NOT NULL"
                                  " ORDER BY c.sort_timestamp DESC, c._id DESC LIMIT 30",
                                  -1, &q, NULL) == SQLITE_OK) {
        while (sqlite3_step (q) == SQLITE_ROW) {
            gint64 id = sqlite3_column_int64 (q, 0);
            const char *name = (const char *) sqlite3_column_text (q, 1);
            const char *snippet = (const char *) sqlite3_column_text (q, 2);
            gint64 ts = sqlite3_column_int64 (q, 3);
            bool unread = sqlite3_column_int (q, 4) != 0;
            unread_total += unread;
            if (n == 0) {
                gtk_label_set_text (GTK_LABEL (m->card_title), name ? name : "");
                gtk_label_set_text (GTK_LABEL (m->card_detail), unread ? _("New message") : _("Messages"));
            }
            if (n++ >= limit)
                continue;
            GtkWidget *row = gtk_list_box_row_new ();
            g_object_set_data (G_OBJECT (row), "id", GSIZE_TO_POINTER ((gsize) id));
            g_object_set_data_full (G_OBJECT (row), "name", g_strdup (name ? name : ""), g_free);
            GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
            GtkWidget *icon = home_icon ("circle-user", 32);
            gtk_box_append (GTK_BOX (box), icon);
            GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
            gtk_widget_set_hexpand (text, TRUE);
            GtkWidget *who = gtk_label_new (name ? name : "");
            gtk_widget_add_css_class (who, unread ? "car-title" : "car-row-title");
            gtk_label_set_xalign (GTK_LABEL (who), 0);
            gtk_label_set_ellipsize (GTK_LABEL (who), PANGO_ELLIPSIZE_END);
            gtk_box_append (GTK_BOX (text), who);
            GtkWidget *what = gtk_label_new (m->home->driving ? (unread ? _("New message") : "")
                                                              : (snippet ? snippet : ""));
            gtk_widget_add_css_class (what, "car-dim");
            gtk_label_set_xalign (GTK_LABEL (what), 0);
            gtk_label_set_ellipsize (GTK_LABEL (what), PANGO_ELLIPSIZE_END);
            gtk_box_append (GTK_BOX (text), what);
            gtk_box_append (GTK_BOX (box), text);
            g_autofree char *at = when_text (ts);
            GtkWidget *time = gtk_label_new (at);
            gtk_widget_add_css_class (time, "car-dim");
            gtk_box_append (GTK_BOX (box), time);
            if (unread) {
                GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
                gtk_widget_add_css_class (dot, "car-dot");
                gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
                gtk_box_append (GTK_BOX (box), dot);
            }
            gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
            gtk_list_box_append (GTK_LIST_BOX (m->list), row);
        }
        sqlite3_finalize (q);
    }
    if (db)
        sqlite3_close (db);
    gtk_widget_set_visible (m->empty, n == 0);
    if (n == 0) {
        gtk_label_set_text (GTK_LABEL (m->card_title), _("Messages"));
        gtk_label_set_text (GTK_LABEL (m->card_detail), _("No messages"));
    } else if (unread_total > 1) {
        g_autofree char *t = g_strdup_printf (g_dngettext (NULL, "%d new conversation", "%d new conversations",
                                                           unread_total), unread_total);
        gtk_label_set_text (GTK_LABEL (m->card_detail), t);
    }
}

static void
store_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *signal,
               GVariant *params, gpointer data)
{
    struct HomeMessages *m = data;
    reload (m);
    if (g_strcmp0 (gtk_stack_get_visible_child_name (GTK_STACK (m->stack)), "conversation") == 0)
        show_conversation (m);
}

void
home_messages_driving_changed (struct HomeMessages *m)
{
    reload (m);
    show_conversation (m);
}

struct HomeMessages *
home_messages_new (Home *home)
{
    struct HomeMessages *m = g_new0 (struct HomeMessages, 1);
    m->home = home;
    m->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class (m->page, "car-page");
    m->stack = gtk_stack_new ();
    gtk_widget_set_vexpand (m->stack, TRUE);
    gtk_box_append (GTK_BOX (m->page), m->stack);

    /* the list */
    GtkWidget *list_page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *heading = gtk_label_new (_("Messages"));
    gtk_widget_add_css_class (heading, "car-heading");
    gtk_label_set_xalign (GTK_LABEL (heading), 0);
    gtk_box_append (GTK_BOX (list_page), heading);
    m->list = gtk_list_box_new ();
    gtk_widget_add_css_class (m->list, "car-list");
    gtk_list_box_set_activate_on_single_click (GTK_LIST_BOX (m->list), TRUE);
    g_signal_connect (m->list, "row-activated", G_CALLBACK (row_activated), m);
    GtkWidget *scroll = gtk_scrolled_window_new ();
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), m->list);
    gtk_widget_set_vexpand (scroll, TRUE);
    gtk_box_append (GTK_BOX (list_page), scroll);
    m->empty = gtk_label_new (_("No messages"));
    gtk_widget_add_css_class (m->empty, "car-dim");
    gtk_widget_set_vexpand (m->empty, TRUE);
    gtk_box_append (GTK_BOX (list_page), m->empty);
    gtk_stack_add_named (GTK_STACK (m->stack), list_page, "list");

    /* a conversation */
    GtkWidget *conv = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *back = gtk_button_new ();
    gtk_widget_add_css_class (back, "car-flat");
    gtk_button_set_child (GTK_BUTTON (back), home_icon ("arrow-left", 26));
    gtk_accessible_update_property (GTK_ACCESSIBLE (back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
    g_signal_connect (back, "clicked", G_CALLBACK (back_to_list), m);
    gtk_box_append (GTK_BOX (top), back);
    m->conv_title = gtk_label_new ("");
    gtk_widget_add_css_class (m->conv_title, "car-heading");
    gtk_label_set_ellipsize (GTK_LABEL (m->conv_title), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign (GTK_LABEL (m->conv_title), 0);
    gtk_widget_set_hexpand (m->conv_title, TRUE);
    gtk_box_append (GTK_BOX (top), m->conv_title);
    GtkWidget *mic = gtk_button_new ();
    gtk_widget_add_css_class (mic, "car-round");
    gtk_widget_add_css_class (mic, "car-accent");
    gtk_button_set_child (GTK_BUTTON (mic), home_icon ("microphone", 24));
    gtk_accessible_update_property (GTK_ACCESSIBLE (mic), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Reply with Vibe"), -1);
    g_signal_connect (mic, "clicked", G_CALLBACK (ask_vibe), m);
    gtk_box_append (GTK_BOX (top), mic);
    gtk_box_append (GTK_BOX (conv), top);
    m->conv_note = gtk_label_new (_("Texts are not shown while driving."));
    gtk_widget_add_css_class (m->conv_note, "car-dim");
    gtk_box_append (GTK_BOX (conv), m->conv_note);
    m->conv_texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_vexpand (m->conv_texts, TRUE);
    gtk_box_append (GTK_BOX (conv), m->conv_texts);
    GtkWidget *replies = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    const char *const quick[] = { N_("On my way"), N_("I'm driving, I'll call you back"), N_("OK") };
    for (size_t i = 0; i < G_N_ELEMENTS (quick); i++) {
        GtkWidget *b = gtk_button_new_with_label (_(quick[i]));
        gtk_widget_add_css_class (b, "car-chip");
        g_signal_connect (b, "clicked", G_CALLBACK (reply), m);
        gtk_box_append (GTK_BOX (replies), b);
    }
    gtk_box_append (GTK_BOX (conv), replies);
    gtk_stack_add_named (GTK_STACK (m->stack), conv, "conversation");

    m->card_title = gtk_label_new ("");
    m->card_detail = gtk_label_new ("");
    m->changed_sub = g_dbus_connection_signal_subscribe (home->bus, SMS_NAME, SMS_IFACE, "Changed", SMS_PATH, NULL,
                                                         G_DBUS_SIGNAL_FLAGS_NONE, store_changed, m, NULL);
    reload (m);
    return m;
}

void
home_messages_free (struct HomeMessages *m)
{
    if (m->changed_sub)
        g_dbus_connection_signal_unsubscribe (m->home->bus, m->changed_sub);
    g_free (m);
}

GtkWidget *
home_messages_page (struct HomeMessages *m)
{
    return m->page;
}

static void
card_open (GtkButton *b, struct HomeMessages *m)
{
    home_show_page (m->home, HOME_PAGE_MESSAGES);
}

GtkWidget *
home_messages_card (struct HomeMessages *m)
{
    GtkWidget *button = gtk_button_new ();
    gtk_widget_add_css_class (button, "car-card");
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_box_append (GTK_BOX (box), home_icon ("comment", 30));
    GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class (m->card_title, "car-title");
    gtk_label_set_xalign (GTK_LABEL (m->card_title), 0);
    gtk_label_set_ellipsize (GTK_LABEL (m->card_title), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class (m->card_detail, "car-dim");
    gtk_label_set_xalign (GTK_LABEL (m->card_detail), 0);
    gtk_box_append (GTK_BOX (text), m->card_title);
    gtk_box_append (GTK_BOX (text), m->card_detail);
    gtk_box_append (GTK_BOX (box), text);
    gtk_button_set_child (GTK_BUTTON (button), box);
    g_signal_connect (button, "clicked", G_CALLBACK (card_open), m);
    return button;
}
