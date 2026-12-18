/* The car screen's media (home.h): the players on the session bus (MPRIS), the one playing or played last in front,
 * with its title, artist, cover, position and keys; the others to switch to. */
#include "home.h"

#include <glib/gi18n.h>

#define MPRIS_PREFIX "org.mpris.MediaPlayer2."
#define MPRIS_PATH "/org/mpris/MediaPlayer2"
#define MPRIS_ROOT "org.mpris.MediaPlayer2"
#define MPRIS_PLAYER "org.mpris.MediaPlayer2.Player"

typedef struct {
    struct HomeMedia *media;
    char *name;                 /* its bus name */
    GDBusProxy *player;
    char *identity;             /* "Podcasts" */
    gint64 last_playing;        /* when it was last seen playing, monotonic */
} Player;

/* what shows one player: the page's and the dashboard card's */
typedef struct {
    GtkWidget *root;
    GtkWidget *art, *title, *artist, *source, *play, *prev, *next, *progress;
} View;

struct HomeMedia {
    Home *home;
    GHashTable *players;        /* bus name -> Player */
    Player *front;
    View page, card;
    GtkWidget *others;          /* the page's other players */
    guint names_sub;
    guint position_id;
    GCancellable *cancel;
};

static void update (struct HomeMedia *m);

static void
player_free (Player *p)
{
    g_clear_object (&p->player);
    g_free (p->name);
    g_free (p->identity);
    g_free (p);
}

static bool
playing (Player *p)
{
    g_autoptr (GVariant) status = p->player ? g_dbus_proxy_get_cached_property (p->player, "PlaybackStatus") : NULL;
    return status && g_strcmp0 (g_variant_get_string (status, NULL), "Playing") == 0;
}

static Player *
pick_front (struct HomeMedia *m)
{
    Player *best = NULL;
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init (&it, m->players);
    while (g_hash_table_iter_next (&it, NULL, &value)) {
        Player *p = value;
        if (playing (p))
            p->last_playing = g_get_monotonic_time ();
        if (!best || p->last_playing > best->last_playing)
            best = p;
    }
    return best;
}

/* ---- the metadata ---- */

static char *
meta_string (GVariant *meta, const char *key)
{
    g_autoptr (GVariant) v = meta ? g_variant_lookup_value (meta, key, NULL) : NULL;
    if (!v)
        return NULL;
    if (g_variant_is_of_type (v, G_VARIANT_TYPE_STRING))
        return g_variant_dup_string (v, NULL);
    if (g_variant_is_of_type (v, G_VARIANT_TYPE_STRING_ARRAY)) {
        g_autofree const char **list = g_variant_get_strv (v, NULL);
        return g_strjoinv (", ", (char **) list);
    }
    return NULL;
}

static gint64
meta_length (GVariant *meta)
{
    g_autoptr (GVariant) v = meta ? g_variant_lookup_value (meta, "mpris:length", NULL) : NULL;
    if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_INT64))
        return g_variant_get_int64 (v);
    if (v && g_variant_is_of_type (v, G_VARIANT_TYPE_UINT64))
        return (gint64) g_variant_get_uint64 (v);
    return 0;
}

static void
set_art (View *v, const char *url)
{
    GdkTexture *texture = NULL;
    /* a local cover only: the car screen fetches nothing from the network */
    if (url && g_str_has_prefix (url, "file://")) {
        g_autoptr (GFile) file = g_file_new_for_uri (url);
        texture = gdk_texture_new_from_file (file, NULL);
    }
    if (texture) {
        gtk_picture_set_paintable (GTK_PICTURE (v->art), GDK_PAINTABLE (texture));
        g_object_unref (texture);
        gtk_widget_remove_css_class (v->art, "car-art-none");
    } else {
        gtk_picture_set_paintable (GTK_PICTURE (v->art), NULL);
        gtk_widget_add_css_class (v->art, "car-art-none");
    }
}

static void
show (struct HomeMedia *m, View *v)
{
    Player *p = m->front;
    g_autoptr (GVariant) meta = p && p->player ? g_dbus_proxy_get_cached_property (p->player, "Metadata") : NULL;
    g_autofree char *title = meta_string (meta, "xesam:title");
    g_autofree char *artist = meta_string (meta, "xesam:artist");
    g_autofree char *art = meta_string (meta, "mpris:artUrl");
    gtk_label_set_text (GTK_LABEL (v->title), p ? (title && *title ? title : p->identity) : _("Nothing playing"));
    gtk_label_set_text (GTK_LABEL (v->artist), artist ? artist : "");
    gtk_widget_set_visible (v->artist, artist && *artist);
    if (v->source)
        gtk_label_set_text (GTK_LABEL (v->source), p ? p->identity : _("Start music or a podcast on the phone"));
    set_art (v, art);
    bool on = p && playing (p);
    gtk_button_set_child (GTK_BUTTON (v->play), home_icon (on ? "pause" : "play", v == &m->page ? 40 : 28));
    gtk_widget_set_sensitive (v->play, p != NULL);
    gtk_widget_set_sensitive (v->prev, p != NULL);
    gtk_widget_set_sensitive (v->next, p != NULL);
}

static gboolean
tick_position (gpointer data)
{
    struct HomeMedia *m = data;
    Player *p = m->front;
    if (!p || !p->player || !playing (p)) {
        m->position_id = 0;
        return G_SOURCE_REMOVE;
    }
    /* Position is not announced as it changes: it is asked for */
    g_autoptr (GVariant) reply = g_dbus_connection_call_sync (
        m->home->bus, p->name, MPRIS_PATH, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new ("(ss)", MPRIS_PLAYER, "Position"), G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 500, NULL,
        NULL);
    g_autoptr (GVariant) meta = g_dbus_proxy_get_cached_property (p->player, "Metadata");
    gint64 length = meta_length (meta);
    double fraction = 0;
    if (reply && length > 0) {
        g_autoptr (GVariant) v = NULL;
        g_variant_get (reply, "(v)", &v);
        if (g_variant_is_of_type (v, G_VARIANT_TYPE_INT64))
            fraction = CLAMP ((double) g_variant_get_int64 (v) / (double) length, 0, 1);
    }
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (m->page.progress), fraction);
    gtk_widget_set_visible (m->page.progress, length > 0);
    return G_SOURCE_CONTINUE;
}

static void
others_clicked (GtkButton *button, struct HomeMedia *m)
{
    Player *p = g_hash_table_lookup (m->players, g_object_get_data (G_OBJECT (button), "player"));
    if (!p)
        return;
    p->last_playing = g_get_monotonic_time ();
    update (m);
}

static void
update (struct HomeMedia *m)
{
    m->front = pick_front (m);
    show (m, &m->page);
    show (m, &m->card);
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child (m->others)))
        gtk_box_remove (GTK_BOX (m->others), child);
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init (&it, m->players);
    while (g_hash_table_iter_next (&it, NULL, &value)) {
        Player *p = value;
        if (p == m->front)
            continue;
        GtkWidget *b = gtk_button_new_with_label (p->identity);
        gtk_widget_add_css_class (b, "car-chip");
        g_object_set_data_full (G_OBJECT (b), "player", g_strdup (p->name), g_free);
        g_signal_connect (b, "clicked", G_CALLBACK (others_clicked), m);
        gtk_box_append (GTK_BOX (m->others), b);
    }
    if (m->front && playing (m->front) && !m->position_id)
        m->position_id = g_timeout_add_seconds (1, tick_position, m);
    if (m->front)
        tick_position (m);
    else
        gtk_widget_set_visible (m->page.progress, FALSE);
}

/* ---- the players on the bus ---- */

static void
player_changed (GDBusProxy *proxy, GVariant *changed, GStrv invalidated, Player *p)
{
    update (p->media);
}

static void
add_player (struct HomeMedia *m, const char *name)
{
    if (g_hash_table_contains (m->players, name))
        return;
    Player *p = g_new0 (Player, 1);
    p->media = m;
    p->name = g_strdup (name);
    p->identity = g_strdup (name + strlen (MPRIS_PREFIX));
    /* the player's own name for itself */
    g_autoptr (GVariant) id = g_dbus_connection_call_sync (
        m->home->bus, name, MPRIS_PATH, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new ("(ss)", MPRIS_ROOT, "Identity"), G_VARIANT_TYPE ("(v)"), G_DBUS_CALL_FLAGS_NONE, 1000, NULL,
        NULL);
    if (id) {
        g_autoptr (GVariant) v = NULL;
        g_variant_get (id, "(v)", &v);
        if (g_variant_is_of_type (v, G_VARIANT_TYPE_STRING)) {
            g_free (p->identity);
            p->identity = g_variant_dup_string (v, NULL);
        }
    }
    p->player = g_dbus_proxy_new_sync (m->home->bus, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, name, MPRIS_PATH,
                                       MPRIS_PLAYER, NULL, NULL);
    if (p->player)
        g_signal_connect (p->player, "g-properties-changed", G_CALLBACK (player_changed), p);
    g_hash_table_insert (m->players, g_strdup (name), p);
    update (m);
}

static void
name_owner_changed (GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                    const char *signal, GVariant *params, gpointer data)
{
    struct HomeMedia *m = data;
    const char *name, *old, *new;
    g_variant_get (params, "(&s&s&s)", &name, &old, &new);
    if (!g_str_has_prefix (name, MPRIS_PREFIX))
        return;
    if (*old && g_hash_table_remove (m->players, name)) {
        m->front = NULL;
        update (m);
    }
    if (*new)
        add_player (m, name);
}

static void
listed (GObject *source, GAsyncResult *result, gpointer data)
{
    struct HomeMedia *m = data;
    g_autoptr (GVariant) reply = g_dbus_connection_call_finish (G_DBUS_CONNECTION (source), result, NULL);
    if (!reply)
        return;
    g_autoptr (GVariantIter) it = NULL;
    const char *name;
    g_variant_get (reply, "(as)", &it);
    while (g_variant_iter_loop (it, "&s", &name))
        if (g_str_has_prefix (name, MPRIS_PREFIX))
            add_player (m, name);
}

/* ---- the keys ---- */

static void
player_call (struct HomeMedia *m, const char *method)
{
    if (!m->front || !m->front->player)
        return;
    g_dbus_proxy_call (m->front->player, method, NULL, G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL);
}

static void
on_play (GtkButton *b, struct HomeMedia *m)
{
    player_call (m, "PlayPause");
}

static void
on_prev (GtkButton *b, struct HomeMedia *m)
{
    player_call (m, "Previous");
}

static void
on_next (GtkButton *b, struct HomeMedia *m)
{
    player_call (m, "Next");
}

static GtkWidget *
key (struct HomeMedia *m, const char *icon, int size, GCallback cb, const char *label)
{
    GtkWidget *b = gtk_button_new ();
    gtk_widget_add_css_class (b, "car-round");
    gtk_button_set_child (GTK_BUTTON (b), home_icon (icon, size));
    gtk_accessible_update_property (GTK_ACCESSIBLE (b), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    g_signal_connect (b, "clicked", cb, m);
    return b;
}

static void
build_view (struct HomeMedia *m, View *v, bool page)
{
    int art = page ? 190 : 64, icon = page ? 34 : 22;
    v->root = gtk_box_new (page ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, page ? 28 : 10);
    v->art = gtk_picture_new ();
    gtk_widget_add_css_class (v->art, "car-art");
    gtk_widget_set_size_request (v->art, art, art);
    gtk_picture_set_content_fit (GTK_PICTURE (v->art), GTK_CONTENT_FIT_COVER);
    gtk_widget_set_halign (v->art, page ? GTK_ALIGN_START : GTK_ALIGN_START);
    gtk_widget_set_valign (v->art, GTK_ALIGN_CENTER);

    GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
    gtk_widget_set_hexpand (text, TRUE);
    if (page) {
        v->source = gtk_label_new ("");
        gtk_widget_add_css_class (v->source, "car-dim");
        gtk_label_set_xalign (GTK_LABEL (v->source), 0);
        gtk_box_append (GTK_BOX (text), v->source);
    }
    v->title = gtk_label_new ("");
    gtk_widget_add_css_class (v->title, page ? "car-title-big" : "car-title");
    gtk_label_set_xalign (GTK_LABEL (v->title), 0);
    gtk_label_set_ellipsize (GTK_LABEL (v->title), PANGO_ELLIPSIZE_END);
    gtk_label_set_lines (GTK_LABEL (v->title), 2);
    gtk_label_set_wrap (GTK_LABEL (v->title), TRUE);
    gtk_box_append (GTK_BOX (text), v->title);
    v->artist = gtk_label_new ("");
    gtk_widget_add_css_class (v->artist, "car-dim");
    gtk_label_set_xalign (GTK_LABEL (v->artist), 0);
    gtk_label_set_ellipsize (GTK_LABEL (v->artist), PANGO_ELLIPSIZE_END);
    gtk_box_append (GTK_BOX (text), v->artist);
    if (page) {
        v->progress = gtk_progress_bar_new ();
        gtk_widget_add_css_class (v->progress, "car-progress");
        gtk_widget_set_margin_top (v->progress, 12);
        gtk_box_append (GTK_BOX (text), v->progress);
    }

    GtkWidget *keys = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, page ? 24 : 12);
    gtk_widget_set_margin_top (keys, page ? 18 : 4);
    v->prev = key (m, "backward-step", icon, G_CALLBACK (on_prev), _("Previous"));
    v->play = key (m, "play", icon, G_CALLBACK (on_play), _("Play or pause"));
    gtk_widget_add_css_class (v->play, "car-accent");
    v->next = key (m, "forward-step", icon, G_CALLBACK (on_next), _("Next"));
    gtk_box_append (GTK_BOX (keys), v->prev);
    gtk_box_append (GTK_BOX (keys), v->play);
    gtk_box_append (GTK_BOX (keys), v->next);

    if (page) {
        gtk_box_append (GTK_BOX (text), keys);
        gtk_box_append (GTK_BOX (v->root), v->art);
        gtk_box_append (GTK_BOX (v->root), text);
    } else {
        GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 14);
        gtk_box_append (GTK_BOX (top), v->art);
        gtk_box_append (GTK_BOX (top), text);
        gtk_box_append (GTK_BOX (v->root), top);
        gtk_widget_set_halign (keys, GTK_ALIGN_CENTER);
        gtk_box_append (GTK_BOX (v->root), keys);
    }
}

struct HomeMedia *
home_media_new (Home *home)
{
    struct HomeMedia *m = g_new0 (struct HomeMedia, 1);
    m->home = home;
    m->players = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, (GDestroyNotify) player_free);
    build_view (m, &m->page, true);
    build_view (m, &m->card, false);
    m->others = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
    update (m);
    m->names_sub = g_dbus_connection_signal_subscribe (home->bus, "org.freedesktop.DBus", "org.freedesktop.DBus",
                                                       "NameOwnerChanged", "/org/freedesktop/DBus", NULL,
                                                       G_DBUS_SIGNAL_FLAGS_NONE, name_owner_changed, m, NULL);
    g_dbus_connection_call (home->bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                            "ListNames", NULL, G_VARIANT_TYPE ("(as)"), G_DBUS_CALL_FLAGS_NONE, 3000, NULL, listed, m);
    return m;
}

void
home_media_free (struct HomeMedia *m)
{
    g_clear_handle_id (&m->position_id, g_source_remove);
    if (m->names_sub)
        g_dbus_connection_signal_unsubscribe (m->home->bus, m->names_sub);
    g_hash_table_unref (m->players);
    g_free (m);
}

GtkWidget *
home_media_page (struct HomeMedia *m)
{
    GtkWidget *page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 18);
    gtk_widget_add_css_class (page, "car-page");
    gtk_widget_set_valign (m->page.root, GTK_ALIGN_CENTER);
    gtk_widget_set_vexpand (m->page.root, TRUE);
    gtk_box_append (GTK_BOX (page), m->page.root);
    gtk_box_append (GTK_BOX (page), m->others);
    return page;
}

GtkWidget *
home_media_card (struct HomeMedia *m)
{
    return m->card.root;
}
