/* term-window: see term-window.h */
#include "term-window.h"
#include "term-session.h"
#include "term-appearance.h"
#include "term-settings.h"
#include "term-view.h"

#include <glib/gi18n.h>
#include <vibeos.h>

#define FULLSCREEN_MS 250         /* the bar sliding away into full screen and back */
#define REFOCUS_MS 1000         /* the shell's FOCUS_WAIT_MS (extension/oskfocus.js) and a fifth more */
#define NOTICE_MS 6000          /* the full screen notice, as long as Vibe's */

typedef struct {
  GtkWindow    *window;
  VibeosTopBar *bar;
  GtkWidget    *bar_revealer;   /* the bar slides away and back with full screen */
  GtkWidget    *pages;          /* the terminal, and Settings over it */
  GtkWidget    *back;           /* full screen's unseen Back button, for the shell's back gesture (term_window_new) */
  VibeosSnackbar *snackbar;     /* the notice on going full screen */
  TermView     *view;
  TermSession  *session;
  GSettings    *settings;       /* NULL where the schema is not installed (run from a build tree) */
  guint         refocus_id;     /* the terminal's focus back after the full screen button (toggle_fullscreen ()) */
} Window;

static const VibeosAboutSection term_legal[] = {
  /* TRANSLATORS: keep the link's markup as it is */
  { "VTE", N_("The terminal itself is <a href=\"https://gitlab.gnome.org/GNOME/vte\">VTE</a>, GNOME's terminal widget, "
              "under the GNU Lesser General Public License, version 3 or later.") },
  { NULL }
};

static const VibeosAboutInfo term_about = { .name = N_("Terminal"), .icon_name = "vibeos.Terminal",
                                            .legal = term_legal };

static void
window_free (gpointer data)
{
  Window *self = data;

  g_clear_handle_id (&self->refocus_id, g_source_remove);
  if (self->session)
    g_signal_handlers_disconnect_by_data (self->session, self);
  g_clear_object (&self->session);
  if (self->settings)
    g_signal_handlers_disconnect_by_data (self->settings, self);
  g_clear_object (&self->settings);
  g_free (self);
}

static GSettings *
terminal_settings (void)
{
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  g_autoptr (GSettingsSchema) schema = source ? g_settings_schema_source_lookup (source, "vibeos.Terminal", TRUE)
                                              : NULL;

  return schema ? g_settings_new_full (schema, NULL, NULL) : NULL;
}

static void
update_title (Window *self)
{
  const char *title = vte_terminal_get_termprop_string (VTE_TERMINAL (self->view), VTE_TERMPROP_XTERM_TITLE, NULL);

  if (!title || !*title)
    title = _("Terminal");
  gtk_window_set_title (self->window, title);
  vibeos_top_bar_set_title (self->bar, title);
}

static void
on_title_changed (VteTerminal *terminal, const char *name, Window *self)
{
  update_title (self);
}

static void
on_exited (TermSession *session, int status, Window *self)
{
  /* the shell is done: so is its window, as in GNOME Console */
  gtk_window_destroy (self->window);
}

static void
menu_new_window (gpointer data)
{
  Window *self = data;

  gtk_window_present (GTK_WINDOW (term_window_new (gtk_window_get_application (self->window))));
}

static void
menu_settings (gpointer data)
{
  Window *self = data;

  term_settings_open (VIBEOS_PAGE_STACK (self->pages), self->settings);
}

static void
menu_paste (gpointer data)
{
  Window *self = data;

  term_view_paste (self->view);
}

static void
on_more (GtkWidget *button, Window *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  vibeos_menu_append (menu, _("New window"), menu_new_window, self);
  vibeos_menu_append (menu, _("Paste"), menu_paste, self);
  if (self->settings)
    vibeos_menu_append (menu, _("Settings"), menu_settings, self);
  vibeos_menu_append_about (menu, &term_about);
  vibeos_menu_present (menu, button);
}

/* ---- full screen ---- */

static gboolean
refocus (gpointer data)
{
  Window *self = data;

  self->refocus_id = 0;
  if (!gtk_window_get_focus (self->window))
    gtk_widget_grab_focus (GTK_WIDGET (self->view));
  return G_SOURCE_REMOVE;
}

/* The full screen button. A tap in a terminal's window that leaves the terminal its focus brings the keyboard up (the
 * shell's rule for VTE, which never asks for it: extension/oskfocus.js), and the bar's buttons take no focus: so the
 * button brought the keyboard over half the screen it had just given the terminal. A tap that moves the focus away
 * brings none: the button takes the terminal's focus for a moment, until the shell has stopped watching what the tap
 * did with it (a tap on the terminal meanwhile gives it back, and the keyboard with it, as ever). The keyboard, if it
 * was up, goes down with that focus. */
static void
set_fullscreen (Window *self, gboolean full)
{
  if (full)
    gtk_window_fullscreen (self->window);
  else
    gtk_window_unfullscreen (self->window);
  gtk_window_set_focus (self->window, NULL);
  g_clear_handle_id (&self->refocus_id, g_source_remove);
  self->refocus_id = g_timeout_add (REFOCUS_MS, refocus, self);
}

/* the notice's Leave: a tap in the window as the button's is, so the same hold of the terminal's focus */
static void
on_notice_leave (gpointer data)
{
  Window *self = data;

  if (gtk_window_is_fullscreen (self->window))
    set_fullscreen (self, FALSE);
}

static void
toggle_fullscreen (GtkWidget *button, Window *self)
{
  gboolean full = !gtk_window_is_fullscreen (self->window);

  set_fullscreen (self, full);
  /* the button that brought it is gone with the bar: the way out, said and at hand, as Vibe has it */
  if (full)
    /* TRANSLATORS: a notice when the Terminal goes full screen */
    vibeos_snackbar_show (self->snackbar, _("Full screen. Swipe in from the side to leave."),
                          /* TRANSLATORS: that notice's button: out of full screen */
                          C_("full screen", "Leave"), on_notice_leave, self, NOTICE_MS);
}

/* back (the shell's gesture, a Back key): the selection ends first, and only then the window leaves full screen;
 * FALSE when there was neither */
static gboolean
step_back (Window *self)
{
  if (vibeos_page_stack_pop (VIBEOS_PAGE_STACK (self->pages)))
    return TRUE;
  if (term_view_end_selection (self->view))
    return TRUE;
  if (!gtk_window_is_fullscreen (self->window))
    return FALSE;
  gtk_window_unfullscreen (self->window);
  return TRUE;
}

static void
on_back (GtkButton *button, Window *self)
{
  step_back (self);
}

static void
on_two_finger_tap (TermView *view, Window *self)
{
  if (gtk_window_is_fullscreen (self->window))
    gtk_window_unfullscreen (self->window);
}

/* full screen: no bar, the terminal over the whole screen (the shell hides its status bar), and the Back button
 * there for the gesture */
static void
on_fullscreen (GtkWindow *window, GParamSpec *pspec, Window *self)
{
  gboolean full = gtk_window_is_fullscreen (window);

  /* the bar slides up out of the way (or back down) while the terminal grows (or shrinks) with it; the program is
   * told the size it ends up at, not every step of it */
  term_view_hold_size (self->view, TRUE);
  gtk_revealer_set_reveal_child (GTK_REVEALER (self->bar_revealer), !full);
  gtk_widget_set_visible (self->back, full);
  /* out by back, a two-finger tap or the shell: the notice goes with it */
  if (!full)
    vibeos_snackbar_dismiss (self->snackbar);
}

/* the slide is over: the grid's size is final */
static void
on_bar_revealed (GtkRevealer *revealer, GParamSpec *pspec, Window *self)
{
  term_view_hold_size (self->view, FALSE);
}

/* the background chosen in Settings is a class of the window: the bar is black too. Over a dark background (black,
 * dark grey, midnight: every one but the theme's) the Terminal is dark, its bar's title and buttons and its text light
 * on it, in a light theme too (they were the light theme's dark on black, 1.6:1); over the theme's surface it follows
 * the theme, as every app */
static void
update_background (Window *self)
{
  g_autofree char *id = self->settings ? g_settings_get_string (self->settings, "background") : NULL;
  const TermBackground *look = term_background_find (id);

  vibeos_theme_set_scheme (vibeos_theme_get_default (), look->colour ? VIBEOS_SCHEME_DARK : VIBEOS_SCHEME_SYSTEM);

  for (guint i = 0; i < term_n_backgrounds; i++) {
    g_autofree char *name = g_strconcat ("term-bg-", term_backgrounds[i].id, NULL);

    if (&term_backgrounds[i] == look)
      gtk_widget_add_css_class (GTK_WIDGET (self->window), name);
    else
      gtk_widget_remove_css_class (GTK_WIDGET (self->window), name);
  }
}

static void
on_settings_key (GSettings *settings, const char *key, Window *self)
{
  update_background (self);
}

static gboolean
on_key_pressed (GtkEventControllerKey *keys, guint keyval, guint keycode, GdkModifierType state, Window *self)
{
  GdkModifierType mods = state & gtk_accelerator_get_default_mod_mask ();

  /* Escape ends a selection and is otherwise the program's (the keyboard's Esc for vim): never out of full screen */
  if (keyval == GDK_KEY_Escape && mods == 0)
    return term_view_end_selection (self->view);
  if (keyval == GDK_KEY_Back && mods == 0)
    return step_back (self);
  if (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) {
    if (keyval == GDK_KEY_C || keyval == GDK_KEY_c) {
      term_view_copy (self->view);
      return TRUE;
    }
    if (keyval == GDK_KEY_V || keyval == GDK_KEY_v) {
      term_view_paste (self->view);
      return TRUE;
    }
  }
  return FALSE;
}

GtkWidget *
term_window_new (GtkApplication *app)
{
  Window *self = g_new0 (Window, 1);
  GtkWidget *window = vibeos_window_new (app);
  GtkWidget *content = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *full, *more;
  GtkEventController *keys = gtk_event_controller_key_new ();
  g_autoptr (GError) error = NULL;

  self->window = GTK_WINDOW (window);
  g_object_set_data_full (G_OBJECT (window), "term-window", self, window_free);
  gtk_widget_add_css_class (window, "terminal");

  self->bar = VIBEOS_TOP_BAR (vibeos_top_bar_new (_("Terminal")));
  /* beside the ⋮, as the Video Player has it: full screen, out of which a two-finger tap or back takes the window */
  full = vibeos_top_bar_add_action (self->bar, "term-fullscreen-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (full), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Full screen"), -1);
  g_signal_connect (full, "clicked", G_CALLBACK (toggle_fullscreen), self);
  more = vibeos_top_bar_add_action (self->bar, "vibeos-more-symbolic");
  g_signal_connect (more, "clicked", G_CALLBACK (on_more), self);
  self->bar_revealer = gtk_revealer_new ();
  gtk_revealer_set_transition_type (GTK_REVEALER (self->bar_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  gtk_revealer_set_transition_duration (GTK_REVEALER (self->bar_revealer), FULLSCREEN_MS);
  gtk_revealer_set_reveal_child (GTK_REVEALER (self->bar_revealer), TRUE);
  gtk_revealer_set_child (GTK_REVEALER (self->bar_revealer), GTK_WIDGET (self->bar));
  g_signal_connect (self->bar_revealer, "notify::child-revealed", G_CALLBACK (on_bar_revealed), self);
  gtk_box_append (GTK_BOX (content), self->bar_revealer);

  self->view = term_view_new ();
  gtk_widget_set_vexpand (GTK_WIDGET (self->view), TRUE);
  gtk_widget_set_hexpand (GTK_WIDGET (self->view), TRUE);
  gtk_box_append (GTK_BOX (content), GTK_WIDGET (self->view));
  /* the text size a pinch sets (term-view.h), kept for the next window, and every window's the same */
  self->settings = terminal_settings ();
  if (self->settings) {
    g_settings_bind (self->settings, "font-scale", self->view, "font-scale", G_SETTINGS_BIND_DEFAULT);
    /* and the looks Settings keep: background (black), colours, font */
    term_view_set_settings (self->view, self->settings);
    g_signal_connect (self->settings, "changed::background", G_CALLBACK (on_settings_key), self);
  }
  update_background (self);

  /* the keyboard comes up over the window, which the shell slides up as far as the cursor's line needs (its extra keys,
   * Esc, Tab, Ctrl, Alt and the arrows, are the keyboard's own in a terminal's field) */
  /* the terminal is the root of the pages; Settings opens over it */
  self->pages = vibeos_page_stack_new ();
  vibeos_page_stack_set_root (VIBEOS_PAGE_STACK (self->pages), content);
  vibeos_window_set_content (self->window, self->pages);
  update_title (self);

  /* Full screen has no bar, and back leaves it. The shell's back gesture asks the window over the accessibility bus
   * whether a Back button shows in its top band, and clicks one it finds; with none it takes the app home (on a phone
   * held sideways, it sends Escape instead: extension/a11y.js, back.js, sideways.js). So full screen has a Back button
   * that no one sees or touches, as the Browser has one; out of full screen there is none, and back is as before. The
   * gesture's Escape (a dialog's: the selection's toolbar is one) still ends the selection first. Escape itself never
   * leaves full screen: the keyboard's Esc is the program's (vim's). */
  self->back = gtk_button_new ();
  gtk_widget_add_css_class (self->back, "term-back-probe");
  gtk_widget_set_focusable (self->back, FALSE);
  gtk_widget_set_can_target (self->back, FALSE);
  gtk_widget_set_halign (self->back, GTK_ALIGN_START);
  gtk_widget_set_valign (self->back, GTK_ALIGN_START);
  /* TRANSLATORS: the shell's back gesture clicks the showing button named "Back" */
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  _("Exit full screen"), -1);
  gtk_widget_set_visible (self->back, FALSE);
  g_signal_connect (self->back, "clicked", G_CALLBACK (on_back), self);
  gtk_overlay_add_overlay (vibeos_window_get_overlay (window), self->back);
  /* the notice on going full screen, at the bottom over the terminal (the keyboard goes down with the button's tap) */
  self->snackbar = VIBEOS_SNACKBAR (vibeos_snackbar_new ());
  gtk_overlay_add_overlay (vibeos_window_get_overlay (window), GTK_WIDGET (self->snackbar));
  g_signal_connect (window, "notify::fullscreened", G_CALLBACK (on_fullscreen), self);
  g_signal_connect (self->view, "two-finger-tap", G_CALLBACK (on_two_finger_tap), self);
  g_signal_connect (self->view, "termprop-changed::" VTE_TERMPROP_XTERM_TITLE, G_CALLBACK (on_title_changed), self);

  /* before the terminal: capture */
  gtk_event_controller_set_propagation_phase (keys, GTK_PHASE_CAPTURE);
  g_signal_connect (keys, "key-pressed", G_CALLBACK (on_key_pressed), self);
  gtk_widget_add_controller (window, keys);

  self->session = term_session_new (VTE_TERMINAL (self->view));
  term_view_set_session (self->view, self->session);
  g_signal_connect (self->session, "exited", G_CALLBACK (on_exited), self);
  if (!term_session_start (self->session, NULL, &error)) {
    g_autofree char *text = g_strdup_printf ("%s\r\n", error->message);
    vte_terminal_feed (VTE_TERMINAL (self->view), text, -1);
  }
  gtk_widget_grab_focus (GTK_WIDGET (self->view));
  return window;
}
