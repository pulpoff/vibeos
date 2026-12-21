/* The car screen's dashboard and its apps (home.h). */
#include "home.h"
#include "home-software.h"

#include <gio/gdesktopappinfo.h>
#include <glib/gi18n.h>

#define NAVI_ID "vibeos.Navi.desktop"

/* ---- the dashboard: Navi, what plays, the phone and the messages at a glance ---- */

static void
open_navi (GtkButton *b, Home *home)
{
    home_open_app (home, NAVI_ID);
}

void
home_dash_navi_update (Home *home)
{
    if (!home->dash_navi_sub)
        return;
    gtk_label_set_text (GTK_LABEL (home->dash_navi_sub), home_app_installed (NAVI_ID) ? _("Navi")
                        /* TRANSLATORS: the car screen's "Where to?" card when Navi, the maps app, is not installed */
                        : _("Get Navi from Software on the phone"));
}

GtkWidget *
home_dash_page (Home *home)
{
    GtkWidget *grid = gtk_grid_new ();
    gtk_widget_add_css_class (grid, "car-page");
    gtk_grid_set_column_spacing (GTK_GRID (grid), 14);
    gtk_grid_set_row_spacing (GTK_GRID (grid), 14);
    gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);

    GtkWidget *navi = gtk_button_new ();
    gtk_widget_add_css_class (navi, "car-card");
    gtk_widget_add_css_class (navi, "car-card-navi");
    GtkWidget *nbox = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_valign (nbox, GTK_ALIGN_CENTER);
    GtkWidget *icon = home_icon ("diamond-turn-right", 64);
    gtk_box_append (GTK_BOX (nbox), icon);
    GtkWidget *title = gtk_label_new (_("Where to?"));
    gtk_widget_add_css_class (title, "car-title-big");
    gtk_box_append (GTK_BOX (nbox), title);
    GtkWidget *sub = gtk_label_new (NULL);
    gtk_widget_add_css_class (sub, "car-dim");
    gtk_label_set_wrap (GTK_LABEL (sub), TRUE);
    gtk_label_set_justify (GTK_LABEL (sub), GTK_JUSTIFY_CENTER);
    gtk_box_append (GTK_BOX (nbox), sub);
    home->dash_navi_sub = sub;
    home_dash_navi_update (home);
    gtk_button_set_child (GTK_BUTTON (navi), nbox);
    gtk_widget_set_vexpand (navi, TRUE);
    g_signal_connect (navi, "clicked", G_CALLBACK (open_navi), home);
    gtk_grid_attach (GTK_GRID (grid), navi, 0, 0, 1, 3);

    GtkWidget *media = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class (media, "car-card");
    gtk_box_append (GTK_BOX (media), home_media_card (home->media));
    gtk_grid_attach (GTK_GRID (grid), media, 1, 0, 1, 1);
    gtk_grid_attach (GTK_GRID (grid), home_phone_card (home->phone), 1, 1, 1, 1);
    gtk_grid_attach (GTK_GRID (grid), home_messages_card (home->messages), 1, 2, 1, 1);
    return grid;
}

/* ---- the apps ---- */

static void
tile_page (GtkButton *b, Home *home)
{
    home_show_page (home, g_object_get_data (G_OBJECT (b), "page"));
}

static void
tile_app (GtkButton *b, Home *home)
{
    home_open_app (home, g_object_get_data (G_OBJECT (b), "app"));
}

static void
tile_exit (GtkButton *b, Home *home)
{
    home_exit (home);
}

static void
tile_vibe (GtkButton *b, Home *home)
{
    home_assistant (home);
}

static void
add_tile (Home *home, GtkFlowBox *box, const char *icon, const char *label, const char *page, const char *app,
          GCallback cb)
{
    GtkWidget *tile = home_tile (icon, label);
    if (page) {
        g_object_set_data_full (G_OBJECT (tile), "page", g_strdup (page), g_free);
        g_signal_connect (tile, "clicked", G_CALLBACK (tile_page), home);
    } else if (app) {
        g_object_set_data_full (G_OBJECT (tile), "app", g_strdup (app), g_free);
        g_signal_connect (tile, "clicked", G_CALLBACK (tile_app), home);
    } else {
        g_signal_connect (tile, "clicked", cb, home);
    }
    gtk_flow_box_append (box, tile);
}

/* an app for the car: one that plays (music, podcasts, radio, audiobooks), as a car screen offers them */
static bool
car_app (GAppInfo *info)
{
    if (!G_IS_DESKTOP_APP_INFO (info) || !g_app_info_should_show (info))
        return false;
    const char *cats = g_desktop_app_info_get_categories (G_DESKTOP_APP_INFO (info));
    if (!cats)
        return false;
    g_auto (GStrv) list = g_strsplit (cats, ";", -1);
    for (char **c = list; *c; c++)
        if (g_str_equal (*c, "Audio") || g_str_equal (*c, "Music") || g_str_equal (*c, "Player") ||
            g_str_equal (*c, "Podcast"))
            return true;
    return false;
}

GtkWidget *
home_apps_page (Home *home)
{
    GtkWidget *scroll = gtk_scrolled_window_new ();
    gtk_widget_add_css_class (scroll, "car-page");
    gtk_scrolled_window_set_policy (GTK_SCROLLED_WINDOW (scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    GtkWidget *box = gtk_flow_box_new ();
    home->apps_grid = box;
    gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (box), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (box), TRUE);
    gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (box), 4);
    gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (box), 6);
    gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (box), 10);
    gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (box), 10);
    gtk_widget_set_valign (box, GTK_ALIGN_START);
    add_tile (home, GTK_FLOW_BOX (box), "diamond-turn-right", _("Navi"), NULL, NAVI_ID, NULL);
    add_tile (home, GTK_FLOW_BOX (box), "music", _("Media"), HOME_PAGE_MEDIA, NULL, NULL);
    add_tile (home, GTK_FLOW_BOX (box), "phone", _("Phone"), HOME_PAGE_PHONE, NULL, NULL);
    add_tile (home, GTK_FLOW_BOX (box), "comment", _("Messages"), HOME_PAGE_MESSAGES, NULL, NULL);
    add_tile (home, GTK_FLOW_BOX (box), "microphone", _("Vibe"), NULL, NULL, G_CALLBACK (tile_vibe));
    GList *all = g_app_info_get_all ();
    for (GList *l = all; l; l = l->next) {
        GAppInfo *info = l->data;
        if (!car_app (info))
            continue;
        const char *id = g_app_info_get_id (info);
        add_tile (home, GTK_FLOW_BOX (box), "headphones", g_app_info_get_display_name (info), NULL, id, NULL);
    }
    g_list_free_full (all, g_object_unref);
    add_tile (home, GTK_FLOW_BOX (box), "right-from-bracket", _("Exit"), NULL, NULL, G_CALLBACK (tile_exit));
    gtk_scrolled_window_set_child (GTK_SCROLLED_WINDOW (scroll), box);
    return scroll;
}
