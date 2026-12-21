/* vr-screens: the cards over the map (vr-screens.h). */
#include "vr-screens.h"

#include "vr-glyph.h"
#include "vr-palette.h"

#include <glib/gi18n.h>

typedef struct {
    const VrScreenActions *a;
    void *user;
} Ctx;

static Ctx *
ctx_new (const VrScreenActions *a, void *user, GtkWidget *owner)
{
    Ctx *c = g_new (Ctx, 1);
    c->a = a;
    c->user = user;
    g_object_set_data_full (G_OBJECT (owner), "vr-ctx", c, g_free);
    return c;
}

static GtkWidget *
card (void)
{
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_add_css_class (box, "vr-card");
    return box;
}

static GtkWidget *
label (const char *text, const char *css)
{
    GtkWidget *l = gtk_label_new (text);
    gtk_label_set_wrap (GTK_LABEL (l), TRUE);
    gtk_label_set_justify (GTK_LABEL (l), GTK_JUSTIFY_CENTER);
    gtk_label_set_max_width_chars (GTK_LABEL (l), 34);
    if (css)
        gtk_widget_add_css_class (l, css);
    return l;
}

typedef void (*Action) (void *user);

static void
on_clicked (GtkButton *button, Ctx *c)
{
    g_message ("chose: %s", (const char *) g_object_get_data (G_OBJECT (button), "vr-label"));
    Action fn = g_object_get_data (G_OBJECT (button), "vr-action");
    if (fn)
        fn (c->user);
}

static GtkWidget *
button (Ctx *c, const char *text, const char *sub, Action fn, bool primary)
{
    GtkWidget *b = gtk_button_new ();
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (box), label (text, "vr-button-title"));
    if (sub)
        gtk_box_append (GTK_BOX (box), label (sub, "vr-button-sub"));
    gtk_button_set_child (GTK_BUTTON (b), box);
    gtk_widget_add_css_class (b, primary ? "vr-primary" : "vr-secondary");
    g_object_set_data_full (G_OBJECT (b), "vr-label", g_strdup (text), g_free);
    g_object_set_data (G_OBJECT (b), "vr-action", fn);
    g_signal_connect (b, "clicked", G_CALLBACK (on_clicked), c);
    return b;
}

/* the up-left arrow the shell's back gesture presses */
static GtkWidget *
back_button (Ctx *c, Action fn)
{
    GtkWidget *b = gtk_button_new_from_icon_name ("vr-back-symbolic");
    gtk_widget_add_css_class (b, "vr-round");
    gtk_widget_set_halign (b, GTK_ALIGN_START);
    gtk_widget_set_tooltip_text (b, _("Back"));
    gtk_accessible_update_property (GTK_ACCESSIBLE (b), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Back"), -1);
    g_object_set_data_full (G_OBJECT (b), "vr-label", g_strdup ("Back"), g_free);
    g_object_set_data (G_OBJECT (b), "vr-action", fn);
    g_signal_connect (b, "clicked", G_CALLBACK (on_clicked), c);
    return b;
}

static GtkWidget *
header (GtkWidget *back, const char *title)
{
    GtkWidget *o = gtk_center_box_new ();
    if (back)
        gtk_center_box_set_start_widget (GTK_CENTER_BOX (o), back);
    gtk_center_box_set_center_widget (GTK_CENTER_BOX (o), label (title, "vr-title"));
    if (back) {
        /* as wide as the arrow, so that the title stays in the middle */
        GtkWidget *pad = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_set_size_request (pad, 44, -1);
        gtk_center_box_set_end_widget (GTK_CENTER_BOX (o), pad);
    }
    return o;
}

/* ---- the controls, and a pad's choose and back ---- */

static GtkWidget *
glyph_word (VrGlyph glyph, VrPadFamily family, bool triggers, const char *word, int size)
{
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, size / 4);
    gtk_box_append (GTK_BOX (box), vr_glyph_new (glyph, family, triggers, size));
    GtkWidget *l = gtk_label_new (word);
    gtk_widget_add_css_class (l, "vr-glyph-word");
    gtk_label_set_xalign (GTK_LABEL (l), 0.0f);
    gtk_label_set_wrap (GTK_LABEL (l), TRUE);
    gtk_box_append (GTK_BOX (box), l);
    return box;
}

static void
clear (GtkWidget *box)
{
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child (box)))
        gtk_box_remove (GTK_BOX (box), child);
}

void
vr_screen_set_input (GtkWidget *screen, VrLook look, VrInput input, VrPadFamily family, bool triggers)
{
    if (!screen)
        return;
    int size = look == VR_LOOK_TV_LARGE ? 40 : 24;
    GtkWidget *controls = g_object_get_data (G_OBJECT (screen), "vr-controls");
    if (controls) {
        clear (controls);
        if (input == VR_INPUT_PAD) {
            GtkWidget *grid = gtk_grid_new ();
            gtk_grid_set_column_spacing (GTK_GRID (grid), size / 2);
            gtk_grid_set_row_spacing (GTK_GRID (grid), size / 5);
            gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
            gtk_widget_set_halign (grid, GTK_ALIGN_CENTER);
            struct {
                VrGlyph glyph;
                const char *word;
            } items[] = {
                { VR_GLYPH_STICK, _("Steer") }, { VR_GLYPH_GAS, _("Gas") },   { VR_GLYPH_BRAKE, _("Brake") },
                { VR_GLYPH_SOUTH, _("Drift") }, { VR_GLYPH_WEST, _("Boost") }, { VR_GLYPH_START, _("Pause") },
                { VR_GLYPH_NORTH, _("Hold: back on the road") },
            };
            int columns = look == VR_LOOK_HANDHELD ? 3 : 4;
            for (unsigned i = 0; i < G_N_ELEMENTS (items); i++) {
                GtkWidget *item = glyph_word (items[i].glyph, family, triggers, items[i].word, size);
                bool last = i == G_N_ELEMENTS (items) - 1;
                gtk_grid_attach (GTK_GRID (grid), item, (int) i % columns, (int) i / columns,
                                 last ? columns - (int) i % columns : 1, 1);
            }
            gtk_box_append (GTK_BOX (controls), grid);
        } else {
            const char *text = input == VR_INPUT_TOUCH
                                   ? _("Left thumb steers; the gas is on. Right thumb: flick up to boost, hold to drift, pull down to brake.")
                                   : _("Arrows steer, W gas, S brake, Space drift, Shift boost. Hold R to get back on the road; P pauses.");
            gtk_box_append (GTK_BOX (controls), label (text, "vr-hint"));
        }
    }
    GtkWidget *prompts = g_object_get_data (G_OBJECT (screen), "vr-prompts");
    if (prompts) {
        clear (prompts);
        gtk_widget_set_visible (prompts, input == VR_INPUT_PAD);
        if (input == VR_INPUT_PAD) {
            gtk_box_append (GTK_BOX (prompts), glyph_word (VR_GLYPH_SOUTH, family, triggers, _("Choose"), size));
            if (g_object_get_data (G_OBJECT (screen), "vr-has-back"))
                gtk_box_append (GTK_BOX (prompts), glyph_word (VR_GLYPH_EAST, family, triggers, _("Back"), size));
        }
    }
}

static GtkWidget *
prompts_row (GtkWidget *screen, bool back)
{
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 24);
    gtk_widget_set_halign (row, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (row, "vr-prompts");
    gtk_widget_set_visible (row, FALSE);
    g_object_set_data (G_OBJECT (screen), "vr-prompts", row);
    if (back)
        g_object_set_data (G_OBJECT (screen), "vr-has-back", GINT_TO_POINTER (1));
    return row;
}

/* the buttons: one under the other on a phone, side by side on a television */
static GtkWidget *
actions_box (VrLook look)
{
    bool tv = look != VR_LOOK_HANDHELD;
    GtkWidget *row = gtk_box_new (tv ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, tv ? 20 : 10);
    gtk_box_set_homogeneous (GTK_BOX (row), tv);
    return row;
}

/* ---- the menu ---- */

static const char *
skill_name (VrSkill skill)
{
    const char *names[3] = { C_ ("rivals", "Relaxed"), C_ ("rivals", "Steady"), C_ ("rivals", "Sharp") };
    return names[skill % 3];
}

static void
on_skill (GtkToggleButton *b, Ctx *c)
{
    if (gtk_toggle_button_get_active (b))
        g_message ("chose: rivals %d", GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-skill")));
    if (gtk_toggle_button_get_active (b) && c->a->skill)
        c->a->skill (c->user, (VrSkill) GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-skill")));
}

/* on a television the rivals are a card that goes round them */
static void
on_skill_card (GtkButton *b, Ctx *c)
{
    VrSkill skill = (VrSkill) ((GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-skill")) + 1) % 3);
    g_message ("chose: rivals %d", (int) skill);
    g_object_set_data (G_OBJECT (b), "vr-skill", GINT_TO_POINTER (skill));
    gtk_label_set_text (GTK_LABEL (g_object_get_data (G_OBJECT (b), "vr-sub")), skill_name (skill));
    if (c->a->skill)
        c->a->skill (c->user, skill);
}

/* a big card that is a button, for the television's menu */
static GtkWidget *
big_card (Ctx *c, const char *title, const char *sub, Action fn, bool primary)
{
    GtkWidget *b = gtk_button_new ();
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (box), label (title, "vr-big-title"));
    GtkWidget *sl = label (sub ? sub : "", "vr-big-sub");
    gtk_box_append (GTK_BOX (box), sl);
    gtk_button_set_child (GTK_BUTTON (b), box);
    gtk_widget_add_css_class (b, "vr-big");
    gtk_widget_add_css_class (b, primary ? "vr-primary" : "vr-secondary");
    g_object_set_data (G_OBJECT (b), "vr-sub", sl);
    g_object_set_data_full (G_OBJECT (b), "vr-label", g_strdup (title), g_free);
    if (fn) {
        g_object_set_data (G_OBJECT (b), "vr-action", fn);
        g_signal_connect (b, "clicked", G_CALLBACK (on_clicked), c);
    }
    return b;
}

static GtkWidget *
menu_tv (const VrScreenActions *a, void *user, VrLook look, const char *daily_date, VrSkill skill)
{
    GtkWidget *outer = gtk_box_new (GTK_ORIENTATION_VERTICAL, 20);
    gtk_widget_add_css_class (outer, "vr-tv-menu");
    Ctx *c = ctx_new (a, user, outer);
    GtkWidget *head = card ();
    gtk_widget_set_halign (head, GTK_ALIGN_START);
    gtk_box_append (GTK_BOX (head), label ("Racer", "vr-logo"));
    gtk_box_append (GTK_BOX (head), label (_("Race across a paper map. Any way to the next pin counts."), "vr-dim"));
    GtkWidget *controls = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    g_object_set_data (G_OBJECT (outer), "vr-controls", controls);
    gtk_box_append (GTK_BOX (head), controls);
    gtk_box_append (GTK_BOX (head), prompts_row (outer, false));
    gtk_box_append (GTK_BOX (outer), head);

    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 24);
    gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
    GtkWidget *quick = big_card (c, _("Quick race"), _("A new map"), a->quick, true);
    gtk_box_append (GTK_BOX (row), quick);
    gtk_box_append (GTK_BOX (row), big_card (c, _("Map of the day"), daily_date, a->daily, false));
    GtkWidget *rivals = big_card (c, _("Rivals"), skill_name (skill), NULL, false);
    g_object_set_data (G_OBJECT (rivals), "vr-skill", GINT_TO_POINTER (skill));
    g_signal_connect (rivals, "clicked", G_CALLBACK (on_skill_card), c);
    gtk_widget_set_tooltip_text (rivals, _("How the five rival cars drive"));
    gtk_box_append (GTK_BOX (row), rivals);
    gtk_box_append (GTK_BOX (outer), row);
    g_object_set_data (G_OBJECT (outer), "vr-first", quick);
    g_object_set_data (G_OBJECT (outer), "vr-name", (gpointer) "menu");
    return outer;
}

GtkWidget *
vr_screen_menu (const VrScreenActions *a, void *user, VrLook look, const char *daily_date, VrSkill skill)
{
    if (look != VR_LOOK_HANDHELD)
        return menu_tv (a, user, look, daily_date, skill);
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), label ("Racer", "vr-logo"));
    gtk_box_append (GTK_BOX (box), label (_("Race across a paper map. Any way to the next pin counts."), "vr-dim"));
    GtkWidget *quick = button (c, _("Quick race"), _("A new map"), a->quick, true);
    gtk_box_append (GTK_BOX (box), quick);
    gtk_box_append (GTK_BOX (box), button (c, _("Map of the day"), daily_date, a->daily, false));

    gtk_box_append (GTK_BOX (box), label (_("Rivals"), "vr-section"));
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (row, "vr-segmented");
    gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
    GtkWidget *first = NULL;
    for (int i = 0; i < 3; i++) {
        GtkWidget *t = gtk_toggle_button_new_with_label (skill_name ((VrSkill) i));
        g_object_set_data (G_OBJECT (t), "vr-skill", GINT_TO_POINTER (i));
        if (first)
            gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (t), GTK_TOGGLE_BUTTON (first));
        else
            first = t;
        gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (t), i == (int) skill);
        g_signal_connect (t, "toggled", G_CALLBACK (on_skill), c);
        gtk_box_append (GTK_BOX (row), t);
    }
    gtk_box_append (GTK_BOX (box), row);
    GtkWidget *controls = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    g_object_set_data (G_OBJECT (box), "vr-controls", controls);
    gtk_box_append (GTK_BOX (box), controls);
    gtk_box_append (GTK_BOX (box), prompts_row (box, false));
    g_object_set_data (G_OBJECT (box), "vr-first", quick);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "menu");
    return box;
}

/* ---- pause ---- */

static void
on_opacity (GtkToggleButton *b, Ctx *c)
{
    if (gtk_toggle_button_get_active (b) && c->a->opacity)
        c->a->opacity (c->user, GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-level")));
}

GtkWidget *
vr_screen_pause (const VrScreenActions *a, void *user, VrLook look, const char *title, const char *note, int opacity)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_button (c, a->resume), title));
    if (note)
        gtk_box_append (GTK_BOX (box), label (note, "vr-dim"));
    GtkWidget *actions = actions_box (look);
    GtkWidget *resume = button (c, _("Resume"), NULL, a->resume, true);
    gtk_box_append (GTK_BOX (actions), resume);
    gtk_box_append (GTK_BOX (actions), button (c, _("Restart"), NULL, a->restart, false));
    gtk_box_append (GTK_BOX (actions), button (c, _("Leave the race"), NULL, a->quit_race, false));
    gtk_box_append (GTK_BOX (box), actions);
    if (opacity >= 0) {
        gtk_box_append (GTK_BOX (box), label (_("Touch controls"), "vr-section"));
        GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
        gtk_widget_add_css_class (row, "vr-segmented");
        gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
        const char *names[3] = { C_ ("controls", "Faint"), C_ ("controls", "Medium"), C_ ("controls", "Clear") };
        GtkWidget *first = NULL;
        for (int i = 0; i < 3; i++) {
            GtkWidget *t = gtk_toggle_button_new_with_label (names[i]);
            g_object_set_data (G_OBJECT (t), "vr-level", GINT_TO_POINTER (i));
            if (first)
                gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (t), GTK_TOGGLE_BUTTON (first));
            else
                first = t;
            gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (t), i == opacity);
            g_signal_connect (t, "toggled", G_CALLBACK (on_opacity), c);
            gtk_box_append (GTK_BOX (row), t);
        }
        gtk_box_append (GTK_BOX (box), row);
    }
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", resume);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "pause");
    return box;
}

/* ---- results ---- */

const char *
vr_car_name (const VrRace *race, int k)
{
    if (k == race->player)
        return _("You");
    static const char *names[6] = { N_ ("Orange buggy"), N_ ("Blue van"),     N_ ("Amber roadster"),
                                     N_ ("Green bubble"), N_ ("Violet buggy"), N_ ("Pink van") };
    return _(names[k % 6]);
}

typedef struct {
    int colour, pattern;
} Swatch;

static void
draw_swatch (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    const Swatch *s = data;
    VrRgb c = VR_RGB (vr_car_hex[s->colour % 6]), ink = VR_INK;
    double r = MIN (w, h) * 0.5 - 1.5;
    cairo_arc (cr, w * 0.5, h * 0.5, r, 0, 2 * G_PI);
    cairo_set_source_rgb (cr, c.r, c.g, c.b);
    cairo_fill_preserve (cr);
    /* the pattern, in ink, inside the circle */
    cairo_save (cr);
    cairo_clip (cr);
    cairo_set_source_rgb (cr, ink.r, ink.g, ink.b);
    switch (s->pattern & 3) {
    case 1:
        cairo_rectangle (cr, w * 0.5 - r * 0.22, 0, r * 0.44, h);
        cairo_fill (cr);
        break;
    case 2:
        for (int k = -1; k <= 1; k++) {
            cairo_arc (cr, w * 0.5 + k * r * 0.55, h * 0.5, r * 0.17, 0, 2 * G_PI);
            cairo_fill (cr);
        }
        break;
    case 3:
        cairo_set_line_width (cr, r * 0.2);
        cairo_move_to (cr, w * 0.5 - r, h * 0.5);
        for (int k = 0; k < 5; k++)
            cairo_line_to (cr, w * 0.5 - r + (k + 1) * r * 0.4, h * 0.5 + ((k & 1) ? r * 0.3 : -r * 0.3));
        cairo_stroke (cr);
        break;
    default:
        break;
    }
    cairo_restore (cr);
    cairo_new_path (cr);
    cairo_arc (cr, w * 0.5, h * 0.5, r, 0, 2 * G_PI);
    cairo_set_line_width (cr, MAX (2.0, r * 0.16));
    cairo_set_source_rgb (cr, ink.r, ink.g, ink.b);
    cairo_stroke (cr);
}

GtkWidget *
vr_car_swatch (int colour, int pattern, int size)
{
    GtkWidget *d = gtk_drawing_area_new ();
    Swatch *s = g_new (Swatch, 1);
    s->colour = colour;
    s->pattern = pattern;
    gtk_drawing_area_set_content_width (GTK_DRAWING_AREA (d), size);
    gtk_drawing_area_set_content_height (GTK_DRAWING_AREA (d), size);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (d), draw_swatch, s, g_free);
    gtk_widget_set_valign (d, GTK_ALIGN_CENTER);
    gtk_widget_add_css_class (d, "vr-swatch");
    return d;
}

static char *
time_text (float t)
{
    int tenths = (int) (t * 10.0f + 0.5f);
    return g_strdup_printf ("%d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10);
}

GtkWidget *
vr_screen_results (const VrScreenActions *a, void *user, VrLook look, const VrRace *race, const char *map_label,
                   bool new_map)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_button (c, a->menu), _("Results")));
    if (map_label)
        gtk_box_append (GTK_BOX (box), label (map_label, "vr-dim"));
    GtkWidget *grid = gtk_grid_new ();
    gtk_widget_add_css_class (grid, "vr-results");
    gtk_grid_set_column_spacing (GTK_GRID (grid), 12);
    gtk_grid_set_row_spacing (GTK_GRID (grid), 6);
    gtk_widget_set_halign (grid, GTK_ALIGN_FILL);
    for (int i = 0; i < VR_CARS; i++) {
        int k = race->order[i];
        bool you = k == race->player;
        g_autofree char *place = g_strdup_printf ("%d", i + 1);
        GtkWidget *pl = label (place, "vr-place");
        gtk_grid_attach (GTK_GRID (grid), pl, 0, i, 1, 1);
        gtk_grid_attach (GTK_GRID (grid), vr_car_swatch (race->colour[k], race->pattern[k], 24), 1, i, 1, 1);
        GtkWidget *name = label (vr_car_name (race, k), you ? "vr-you" : NULL);
        gtk_label_set_xalign (GTK_LABEL (name), 0.0f);
        gtk_widget_set_hexpand (name, TRUE);
        gtk_grid_attach (GTK_GRID (grid), name, 2, i, 1, 1);
        g_autofree char *t = time_text (race->finish_time[k]);
        /* a car that had not finished is timed from how far it still had to go */
        g_autofree char *shown = race->finish_step[k] >= 0 ? g_strdup (t) : g_strdup_printf ("≈ %s", t);
        GtkWidget *tl = label (shown, you ? "vr-you" : "vr-time");
        gtk_label_set_xalign (GTK_LABEL (tl), 1.0f);
        gtk_grid_attach (GTK_GRID (grid), tl, 3, i, 1, 1);
        if (race->finish_step[k] < 0)
            gtk_widget_set_tooltip_text (tl, _("Still on the way: timed from how far it had to go"));
    }
    gtk_box_append (GTK_BOX (box), grid);
    GtkWidget *actions = actions_box (look);
    GtkWidget *again = button (c, _("Race again"), _("The same map"), a->again, true);
    gtk_box_append (GTK_BOX (actions), again);
    if (new_map)
        gtk_box_append (GTK_BOX (actions), button (c, _("New map"), NULL, a->new_map, false));
    gtk_box_append (GTK_BOX (actions), button (c, _("Menu"), NULL, a->menu, false));
    gtk_box_append (GTK_BOX (box), actions);
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", again);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "results");
    return box;
}

GtkWidget *
vr_screen_note (const char *text)
{
    GtkWidget *box = card ();
    GtkWidget *spinner = gtk_spinner_new ();
    gtk_spinner_set_spinning (GTK_SPINNER (spinner), TRUE);
    gtk_box_append (GTK_BOX (box), spinner);
    gtk_box_append (GTK_BOX (box), label (text, "vr-section"));
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "note");
    return box;
}
