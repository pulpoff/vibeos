/* vibeos-viberally: VibeRally, an arcade rally across a paper map.
 *
 * Six kit cars race from pin to pin across a relief map made from a seed: terraces, roads, woods, villages and the
 * sea. Any way to the next pin counts; a rival's fresh ink line fills the boost. Quick race makes a new map, Map of
 * the day the same one for everyone on a date. Keys, touch or a game pad (vr-game.h). */
#include "vr-game.h"

#include <glib/gi18n.h>
#include <locale.h>
#include <vibeos.h>

#define VIBERALLY_APPLICATION_ID "vibeos.VibeRally"

static void
on_quit (GSimpleAction *action, GVariant *parameter, gpointer app)
{
    g_application_quit (app);
}

static void
on_startup (GApplication *app, gpointer data)
{
    static const GActionEntry actions[] = { { "quit", on_quit, NULL, NULL, NULL, { 0 } } };
    static const char *const quit_accels[] = { "<Control>q", NULL };

    g_action_map_add_action_entries (G_ACTION_MAP (app), actions, G_N_ELEMENTS (actions), app);
    gtk_application_set_accels_for_action (GTK_APPLICATION (app), "app.quit", quit_accels);
    vibeos_init_full (VIBEOS_INIT_SCALED_TEXT);
    vibeos_css_load_resource ("/vibeos/VibeRally/viberally.css", GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
}

static void
on_activate (GApplication *app, gpointer data)
{
    GtkWindow *window = gtk_application_get_active_window (GTK_APPLICATION (app));

    if (!window) {
        window = GTK_WINDOW (vibeos_window_new (GTK_APPLICATION (app)));
        gtk_window_set_title (window, "VibeRally");
        gtk_window_set_default_size (window, 420, 860);
        gtk_widget_add_css_class (GTK_WIDGET (window), "vr");
        vibeos_window_set_content (window, vr_game_new (window));
    }
    gtk_window_present (window);
}

int
main (int argc, char **argv)
{
    g_autoptr (GtkApplication) app = NULL;

    setlocale (LC_ALL, "");
    bindtextdomain (GETTEXT_PACKAGE, LOCALEDIR);
    bind_textdomain_codeset (GETTEXT_PACKAGE, "UTF-8");
    textdomain (GETTEXT_PACKAGE);
    g_set_application_name ("VibeRally");
    app = gtk_application_new (VIBERALLY_APPLICATION_ID, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect (app, "startup", G_CALLBACK (on_startup), NULL);
    g_signal_connect (app, "activate", G_CALLBACK (on_activate), NULL);
    return g_application_run (G_APPLICATION (app), argc, argv);
}
