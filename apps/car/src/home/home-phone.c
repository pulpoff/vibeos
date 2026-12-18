/* The car screen's phone (home.h): the Phone's service (vibeos.Dialer.Calls) dials, answers and hangs up; the
 * recent calls come from its call log. The call's sound is the car's through Bluetooth, as with any phone in a car.
 * While the car moves there is no dial pad (a number is asked of Vibe, or picked from the recent calls). */
#include "home.h"

#include <glib/gi18n.h>

#define CALLS_NAME "vibeos.Dialer.Calls"
#define CALLS_PATH "/vibeos/Dialer/Calls"
#define CALLS_IFACE "vibeos.Dialer.Calls"

/* the Phone's call states and log types (apps/dialer/src/call-types.h) */
enum { ST_CONNECTING, ST_DIALING, ST_INCOMING, ST_WAITING, ST_ACTIVE, ST_HELD, ST_DISCONNECTING, ST_DISCONNECTED };
enum { LOG_INCOMING = 1, LOG_OUTGOING = 2, LOG_MISSED = 3, LOG_REJECTED = 5 };

struct HomePhone {
    Home *home;
    GDBusProxy *calls;
    GtkWidget *page, *recents, *number, *pad, *pad_note;
    GtkWidget *card_title, *card_detail;
    GtkWidget *overlay, *ov_number, *ov_state, *ov_answer, *ov_decline, *ov_hangup, *ov_mute;
    guint32 call_id;            /* the call the overlay shows */
    gint64 connected;           /* its start, Unix ms; 0 until it is up */
    guint timer_id;
    GString *typed;
};

static void
call (struct HomePhone *p, const char *method, GVariant *args)
{
    if (p->calls)
        g_dbus_proxy_call (p->calls, method, args, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, NULL, NULL);
}

static void
dial (struct HomePhone *p, const char *number)
{
    if (number && *number)
        call (p, "Dial", g_variant_new ("(s)", number));
}

/* ---- the call over everything ---- */

static gboolean
tick (gpointer data)
{
    struct HomePhone *p = data;
    if (!p->connected) {
        p->timer_id = 0;
        return G_SOURCE_REMOVE;
    }
    gint64 s = (g_get_real_time () / 1000 - p->connected) / 1000;
    g_autofree char *text = g_strdup_printf ("%" G_GINT64_FORMAT ":%02" G_GINT64_FORMAT, MAX (s, 0) / 60,
                                             MAX (s, 0) % 60);
    gtk_label_set_text (GTK_LABEL (p->ov_state), text);
    return G_SOURCE_CONTINUE;
}

static void
show_calls (struct HomePhone *p)
{
    g_autoptr (GVariant) calls = p->calls ? g_dbus_proxy_get_cached_property (p->calls, "Calls") : NULL;
    g_autoptr (GVariant) muted = p->calls ? g_dbus_proxy_get_cached_property (p->calls, "Muted") : NULL;
    GVariant *front = NULL;
    guint32 front_state = ST_DISCONNECTED;
    /* the one that matters most: a ringing call, else the one up, else any */
    for (gsize i = 0; calls && i < g_variant_n_children (calls); i++) {
        GVariant *c = g_variant_get_child_value (calls, i);
        guint32 state = ST_DISCONNECTED;
        g_variant_lookup (c, "state", "u", &state);
        int rank = state == ST_INCOMING || state == ST_WAITING ? 3 : state == ST_ACTIVE ? 2 :
                   state == ST_DISCONNECTED ? 0 : 1;
        int front_rank = !front ? -1 : front_state == ST_INCOMING || front_state == ST_WAITING ? 3 :
                         front_state == ST_ACTIVE ? 2 : front_state == ST_DISCONNECTED ? 0 : 1;
        if (rank > front_rank) {
            g_clear_pointer (&front, g_variant_unref);
            front = c;
            front_state = state;
        } else {
            g_variant_unref (c);
        }
    }
    gtk_widget_set_visible (p->overlay, front != NULL);
    if (!front) {
        p->connected = 0;
        return;
    }
    const char *number = "";
    gint64 connected = 0;
    g_variant_lookup (front, "id", "u", &p->call_id);
    g_variant_lookup (front, "number", "&s", &number);
    g_variant_lookup (front, "connected", "x", &connected);
    gtk_label_set_text (GTK_LABEL (p->ov_number), *number ? number : _("Unknown number"));
    bool ringing = front_state == ST_INCOMING || front_state == ST_WAITING;
    gtk_widget_set_visible (p->ov_answer, ringing);
    gtk_widget_set_visible (p->ov_decline, ringing);
    gtk_widget_set_visible (p->ov_hangup, !ringing && front_state != ST_DISCONNECTED);
    gtk_widget_set_visible (p->ov_mute, front_state == ST_ACTIVE || front_state == ST_HELD);
    if (muted && g_variant_get_boolean (muted))
        gtk_widget_add_css_class (p->ov_mute, "selected");
    else
        gtk_widget_remove_css_class (p->ov_mute, "selected");
    p->connected = 0;
    switch (front_state) {
    case ST_INCOMING:
    case ST_WAITING:
        gtk_label_set_text (GTK_LABEL (p->ov_state), _("Incoming call"));
        break;
    case ST_CONNECTING:
    case ST_DIALING:
        gtk_label_set_text (GTK_LABEL (p->ov_state), _("Calling…"));
        break;
    case ST_HELD:
        gtk_label_set_text (GTK_LABEL (p->ov_state), _("On hold"));
        break;
    case ST_ACTIVE:
        p->connected = connected;
        tick (p);
        if (!p->timer_id)
            p->timer_id = g_timeout_add_seconds (1, tick, p);
        break;
    default:
        gtk_label_set_text (GTK_LABEL (p->ov_state), _("Call ended"));
        break;
    }
    g_variant_unref (front);
}

static void
on_answer (GtkButton *b, struct HomePhone *p)
{
    call (p, "Answer", g_variant_new ("(u)", p->call_id));
}

static void
on_decline (GtkButton *b, struct HomePhone *p)
{
    call (p, "Decline", g_variant_new ("(u)", p->call_id));
}

static void
on_hangup (GtkButton *b, struct HomePhone *p)
{
    call (p, "Hangup", g_variant_new ("(u)", p->call_id));
}

static void
on_mute (GtkButton *b, struct HomePhone *p)
{
    g_autoptr (GVariant) muted = p->calls ? g_dbus_proxy_get_cached_property (p->calls, "Muted") : NULL;
    call (p, "SetMuted", g_variant_new ("(b)", !(muted && g_variant_get_boolean (muted))));
}

static GtkWidget *
round_button (const char *icon, const char *label, const char *css, GCallback cb, struct HomePhone *p)
{
    GtkWidget *b = gtk_button_new ();
    gtk_widget_add_css_class (b, "car-round");
    gtk_widget_add_css_class (b, "car-round-big");
    if (css)
        gtk_widget_add_css_class (b, css);
    gtk_button_set_child (GTK_BUTTON (b), home_icon (icon, 32));
    gtk_accessible_update_property (GTK_ACCESSIBLE (b), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    g_signal_connect (b, "clicked", cb, p);
    return b;
}

GtkWidget *
home_phone_overlay (struct HomePhone *p)
{
    return p->overlay;
}

static void
build_overlay (struct HomePhone *p)
{
    p->overlay = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 20);
    gtk_widget_add_css_class (p->overlay, "car-call");
    gtk_widget_set_valign (p->overlay, GTK_ALIGN_END);
    gtk_widget_set_halign (p->overlay, GTK_ALIGN_FILL);
    GtkWidget *who = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_hexpand (who, TRUE);
    gtk_widget_set_valign (who, GTK_ALIGN_CENTER);
    p->ov_number = gtk_label_new ("");
    gtk_widget_add_css_class (p->ov_number, "car-title");
    gtk_label_set_xalign (GTK_LABEL (p->ov_number), 0);
    gtk_label_set_ellipsize (GTK_LABEL (p->ov_number), PANGO_ELLIPSIZE_END);
    p->ov_state = gtk_label_new ("");
    gtk_widget_add_css_class (p->ov_state, "car-dim");
    gtk_label_set_xalign (GTK_LABEL (p->ov_state), 0);
    gtk_box_append (GTK_BOX (who), p->ov_number);
    gtk_box_append (GTK_BOX (who), p->ov_state);
    gtk_box_append (GTK_BOX (p->overlay), home_icon ("circle-user", 48));
    gtk_box_append (GTK_BOX (p->overlay), who);
    p->ov_mute = round_button ("microphone", _("Mute"), NULL, G_CALLBACK (on_mute), p);
    p->ov_decline = round_button ("phone-slash", _("Decline"), "car-red", G_CALLBACK (on_decline), p);
    p->ov_answer = round_button ("phone", _("Answer"), "car-green", G_CALLBACK (on_answer), p);
    p->ov_hangup = round_button ("phone-slash", _("Hang up"), "car-red", G_CALLBACK (on_hangup), p);
    gtk_box_append (GTK_BOX (p->overlay), p->ov_mute);
    gtk_box_append (GTK_BOX (p->overlay), p->ov_decline);
    gtk_box_append (GTK_BOX (p->overlay), p->ov_answer);
    gtk_box_append (GTK_BOX (p->overlay), p->ov_hangup);
    gtk_widget_set_visible (p->overlay, FALSE);
}

/* ---- the recent calls ---- */

static void
recent_clicked (GtkListBox *list, GtkListBoxRow *row, struct HomePhone *p)
{
    dial (p, g_object_get_data (G_OBJECT (row), "number"));
}

static void
got_log (GObject *source, GAsyncResult *result, gpointer data)
{
    struct HomePhone *p = data;
    g_autoptr (GVariant) reply = g_dbus_proxy_call_finish (G_DBUS_PROXY (source), result, NULL);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child (p->recents)))
        gtk_list_box_remove (GTK_LIST_BOX (p->recents), child);
    g_autoptr (GVariant) log = reply ? g_variant_get_child_value (reply, 0) : NULL;
    gsize n = log ? g_variant_n_children (log) : 0;
    gsize shown = MIN (n, (gsize) (p->home->driving ? HOME_DRIVING_ROWS : 30));
    guint missed = 0;
    for (gsize i = 0; i < n; i++) {
        g_autoptr (GVariant) e = g_variant_get_child_value (log, i);
        const char *number = "";
        guint32 type = 0;
        gint64 date = 0;
        gboolean is_read = TRUE;
        g_variant_lookup (e, "number", "&s", &number);
        g_variant_lookup (e, "type", "u", &type);
        g_variant_lookup (e, "date", "x", &date);
        g_variant_lookup (e, "is_read", "b", &is_read);
        if (type == LOG_MISSED && !is_read)
            missed++;
        if (i == 0) {
            gtk_label_set_text (GTK_LABEL (p->card_title), *number ? number : _("Unknown number"));
            gtk_label_set_text (GTK_LABEL (p->card_detail),
                                type == LOG_MISSED ? _("Missed call") : type == LOG_OUTGOING ? _("Outgoing call")
                                                                                             : _("Incoming call"));
        }
        if (i >= shown)
            continue;
        GtkWidget *row = gtk_list_box_row_new ();
        g_object_set_data_full (G_OBJECT (row), "number", g_strdup (number), g_free);
        GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
        GtkWidget *icon = home_icon (type == LOG_MISSED || type == LOG_REJECTED ? "phone-slash" : "phone", 22);
        if (type == LOG_MISSED)
            gtk_widget_add_css_class (icon, "car-red-text");
        gtk_box_append (GTK_BOX (box), icon);
        GtkWidget *label = gtk_label_new (*number ? number : _("Unknown number"));
        gtk_label_set_xalign (GTK_LABEL (label), 0);
        gtk_widget_set_hexpand (label, TRUE);
        gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
        gtk_box_append (GTK_BOX (box), label);
        g_autoptr (GDateTime) when = g_date_time_new_from_unix_local (date / 1000);
        g_autofree char *at = when ? g_date_time_format (when, "%d %b %H:%M") : g_strdup ("");
        GtkWidget *time = gtk_label_new (at);
        gtk_widget_add_css_class (time, "car-dim");
        gtk_box_append (GTK_BOX (box), time);
        gtk_list_box_row_set_child (GTK_LIST_BOX_ROW (row), box);
        gtk_list_box_append (GTK_LIST_BOX (p->recents), row);
    }
    if (n == 0) {
        gtk_label_set_text (GTK_LABEL (p->card_title), _("Phone"));
        gtk_label_set_text (GTK_LABEL (p->card_detail), p->calls && g_dbus_proxy_get_name_owner (p->calls) ?
                                                            _("No recent calls") : _("The Phone is not running"));
    } else if (missed) {
        g_autofree char *text = g_strdup_printf (g_dngettext (NULL, "%u missed call", "%u missed calls", missed),
                                                 missed);
        gtk_label_set_text (GTK_LABEL (p->card_detail), text);
    }
}

static void
read_log (struct HomePhone *p)
{
    if (p->calls)
        g_dbus_proxy_call (p->calls, "GetCallLog", NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, got_log, p);
}

static void
calls_signal (GDBusProxy *proxy, const char *sender, const char *signal, GVariant *params, struct HomePhone *p)
{
    if (g_str_equal (signal, "CallLogChanged"))
        read_log (p);
}

static void
calls_changed (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, struct HomePhone *p)
{
    show_calls (p);
}

static void
owner_changed (GDBusProxy *proxy, GParamSpec *pspec, struct HomePhone *p)
{
    show_calls (p);
    read_log (p);
}

/* ---- the dial pad ---- */

static void
show_typed (struct HomePhone *p)
{
    gtk_label_set_text (GTK_LABEL (p->number), p->typed->len ? p->typed->str : _("Number"));
    if (p->typed->len)
        gtk_widget_remove_css_class (p->number, "car-dim");
    else
        gtk_widget_add_css_class (p->number, "car-dim");
}

static void
pad_key (GtkButton *b, struct HomePhone *p)
{
    if (p->typed->len < 32)
        g_string_append (p->typed, g_object_get_data (G_OBJECT (b), "key"));
    show_typed (p);
}

static void
pad_back (GtkButton *b, struct HomePhone *p)
{
    if (p->typed->len)
        g_string_truncate (p->typed, p->typed->len - 1);
    show_typed (p);
}

static void
pad_call (GtkButton *b, struct HomePhone *p)
{
    dial (p, p->typed->str);
    g_string_truncate (p->typed, 0);
    show_typed (p);
}

static GtkWidget *
build_pad (struct HomePhone *p)
{
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    p->number = gtk_label_new ("");
    gtk_widget_add_css_class (p->number, "car-title-big");
    gtk_widget_set_hexpand (p->number, TRUE);
    gtk_label_set_ellipsize (GTK_LABEL (p->number), PANGO_ELLIPSIZE_START);
    gtk_box_append (GTK_BOX (top), p->number);
    GtkWidget *back = gtk_button_new ();
    gtk_widget_add_css_class (back, "car-flat");
    gtk_button_set_child (GTK_BUTTON (back), home_icon ("delete-left", 26));
    gtk_accessible_update_property (GTK_ACCESSIBLE (back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Delete"), -1);
    g_signal_connect (back, "clicked", G_CALLBACK (pad_back), p);
    gtk_box_append (GTK_BOX (top), back);
    gtk_box_append (GTK_BOX (box), top);
    GtkWidget *grid = gtk_grid_new ();
    gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
    gtk_grid_set_column_spacing (GTK_GRID (grid), 6);
    gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
    static const char *const keys[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "*", "0", "#" };
    for (int i = 0; i < 12; i++) {
        GtkWidget *k = gtk_button_new_with_label (keys[i]);
        gtk_widget_add_css_class (k, "car-key");
        g_object_set_data (G_OBJECT (k), "key", (gpointer) keys[i]);
        g_signal_connect (k, "clicked", G_CALLBACK (pad_key), p);
        gtk_grid_attach (GTK_GRID (grid), k, i % 3, i / 3, 1, 1);
    }
    gtk_box_append (GTK_BOX (box), grid);
    GtkWidget *dial_button = round_button ("phone", _("Call"), "car-green", G_CALLBACK (pad_call), p);
    gtk_widget_set_halign (dial_button, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (box), dial_button);
    return box;
}

void
home_phone_driving_changed (struct HomePhone *p)
{
    gtk_widget_set_visible (p->pad, !p->home->driving);
    gtk_widget_set_visible (p->pad_note, p->home->driving);
    read_log (p);
}

static void
ask_vibe (GtkButton *b, struct HomePhone *p)
{
    home_assistant (p->home);
}

struct HomePhone *
home_phone_new (Home *home)
{
    struct HomePhone *p = g_new0 (struct HomePhone, 1);
    p->home = home;
    p->typed = g_string_new (NULL);
    build_overlay (p);

    p->page = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 24);
    gtk_widget_add_css_class (p->page, "car-page");
    GtkWidget *left = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_hexpand (left, TRUE);
    GtkWidget *heading = gtk_label_new (_("Recent calls"));
    gtk_widget_add_css_class (heading, "car-heading");
    gtk_label_set_xalign (GTK_LABEL (heading), 0);
    gtk_box_append (GTK_BOX (left), heading);
    p->recents = gtk_list_box_new ();
    gtk_widget_add_css_class (p->recents, "car-list");
    gtk_list_box_set_activate_on_single_click (GTK_LIST_BOX (p->recents), TRUE);
    g_signal_connect (p->recents, "row-activated", G_CALLBACK (recent_clicked), p);
    GtkWidget *scroll = gtk_scrolled_window_new ();
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), p->recents);
    gtk_widget_set_vexpand (scroll, TRUE);
    gtk_box_append (GTK_BOX (left), scroll);
    gtk_box_append (GTK_BOX (p->page), left);

    p->pad = build_pad (p);
    gtk_widget_set_size_request (p->pad, 280, -1);
    gtk_box_append (GTK_BOX (p->page), p->pad);
    p->pad_note = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_valign (p->pad_note, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request (p->pad_note, 260, -1);
    GtkWidget *note = gtk_label_new (_("No dial pad while driving. Ask Vibe to call someone."));
    gtk_label_set_wrap (GTK_LABEL (note), TRUE);
    gtk_label_set_justify (GTK_LABEL (note), GTK_JUSTIFY_CENTER);
    gtk_box_append (GTK_BOX (p->pad_note), note);
    GtkWidget *mic = round_button ("microphone", _("Vibe"), "car-accent", G_CALLBACK (ask_vibe), p);
    gtk_widget_set_halign (mic, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (p->pad_note), mic);
    gtk_box_append (GTK_BOX (p->page), p->pad_note);
    show_typed (p);

    p->card_title = gtk_label_new ("");
    p->card_detail = gtk_label_new ("");

    p->calls = g_dbus_proxy_new_sync (home->bus, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, CALLS_NAME, CALLS_PATH,
                                      CALLS_IFACE, NULL, NULL);
    if (p->calls) {
        g_signal_connect (p->calls, "g-properties-changed", G_CALLBACK (calls_changed), p);
        g_signal_connect (p->calls, "g-signal", G_CALLBACK (calls_signal), p);
        g_signal_connect (p->calls, "notify::g-name-owner", G_CALLBACK (owner_changed), p);
    }
    home_phone_driving_changed (p);
    show_calls (p);
    return p;
}

void
home_phone_free (struct HomePhone *p)
{
    g_clear_handle_id (&p->timer_id, g_source_remove);
    g_clear_object (&p->calls);
    g_string_free (p->typed, TRUE);
    g_free (p);
}

GtkWidget *
home_phone_page (struct HomePhone *p)
{
    return p->page;
}

static void
card_open (GtkButton *b, struct HomePhone *p)
{
    home_show_page (p->home, HOME_PAGE_PHONE);
}

GtkWidget *
home_phone_card (struct HomePhone *p)
{
    GtkWidget *button = gtk_button_new ();
    gtk_widget_add_css_class (button, "car-card");
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_box_append (GTK_BOX (box), home_icon ("phone", 30));
    GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_add_css_class (p->card_title, "car-title");
    gtk_label_set_xalign (GTK_LABEL (p->card_title), 0);
    gtk_label_set_ellipsize (GTK_LABEL (p->card_title), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class (p->card_detail, "car-dim");
    gtk_label_set_xalign (GTK_LABEL (p->card_detail), 0);
    gtk_box_append (GTK_BOX (text), p->card_title);
    gtk_box_append (GTK_BOX (text), p->card_detail);
    gtk_box_append (GTK_BOX (box), text);
    gtk_button_set_child (GTK_BUTTON (button), box);
    g_signal_connect (button, "clicked", G_CALLBACK (card_open), p);
    return button;
}
