/* vr-screens: the cards over the map (vr-screens.h). */
#include "vr-screens.h"

#include "vr-glyph.h"
#include "vr-palette.h"

#include <glib/gi18n.h>
#include <string.h>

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
    Action fn = g_object_get_data (G_OBJECT (button), "vr-action");
    if (!fn)
        return;
    g_message ("chose: %s", (const char *) g_object_get_data (G_OBJECT (button), "vr-label"));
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
    GtkWidget *t = label (title, "vr-title");
    if (back) {
        /* clear of the arrow when a long one (a translation) fills the middle */
        gtk_widget_set_margin_start (t, 10);
        gtk_widget_set_margin_end (t, 10);
    }
    gtk_center_box_set_center_widget (GTK_CENTER_BOX (o), t);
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
                { VR_GLYPH_SELECT, _("Hold: the whole map") }, { VR_GLYPH_NORTH, _("Hold: back on the road") },
            };
            int columns = 3;
            for (unsigned i = 0; i < G_N_ELEMENTS (items); i++) {
                GtkWidget *item = glyph_word (items[i].glyph, family, triggers, items[i].word, size);
                bool last = i == G_N_ELEMENTS (items) - 1 && (int) G_N_ELEMENTS (items) % columns != 0;
                gtk_grid_attach (GTK_GRID (grid), item, (int) i % columns, (int) i / columns,
                                 last ? columns - (int) i % columns : 1, 1);
            }
            gtk_box_append (GTK_BOX (controls), grid);
        } else {
            const char *text = input == VR_INPUT_TOUCH
                                   ? _("Left thumb steers; the gas is on. Right thumb: flick up to boost, hold to drift, pull down to brake. Tap the pin count for the whole map.")
                                   : _("Arrows steer, W gas, S brake, Space drift, Shift boost. Hold R to get back on the road, Tab for the whole map; P pauses.");
            gtk_box_append (GTK_BOX (controls), label (text, "vr-hint"));
        }
    }
    GtkWidget *pad_hint = g_object_get_data (G_OBJECT (screen), "vr-pad-hint");
    if (pad_hint)
        gtk_widget_set_visible (pad_hint, input == VR_INPUT_PAD);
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

/* ---- names, times, stamps ---- */

const char *
vr_region_name (VrRegion region)
{
    switch (region) {
    case VR_REGION_MEADOW:
        return _("Meadow Hills");
    case VR_REGION_DELTA:
        return _("River Delta");
    case VR_REGION_DUNES:
        return _("Dune Coast");
    case VR_REGION_LAKES:
        return _("Lake Country");
    case VR_REGION_HIGHLAND:
        return _("Highland Steps");
    default:
        return _("Open country");
    }
}

char *
vr_atlas_map_name (VrRegion region, int index)
{
    /* TRANSLATORS: an Atlas map: the region's name and the map's number, "Meadow Hills 3" */
    return g_strdup_printf (_("%s %d"), vr_region_name (region), index + 1);
}

char *
vr_time_text (float t)
{
    int tenths = (int) (t * 10.0f + 0.5f);
    return g_strdup_printf ("%d:%02d.%d", tenths / 600, tenths / 10 % 60, tenths % 10);
}

/* the code as it is read out: two threes */
static char *
code_text (const char *code)
{
    if (!code || strlen (code) != VR_CODE_LEN)
        return g_strdup (code ? code : "");
    return g_strdup_printf ("%.3s %.3s", code, code + 3);
}

typedef struct {
    int earned;
} Stamps;

/* a stamp: a round postmark, inked red with a little flag when earned, a dashed ring when not */
static void
draw_stamp (cairo_t *cr, double cx, double cy, double r, bool earned)
{
    VrRgb ink = VR_INK, red = VR_PIN_NEXT, paper = VR_PAPER_CARD;
    double l = fmax (1.2, r * 0.14);
    cairo_save (cr);
    cairo_set_line_width (cr, l);
    cairo_new_path (cr);
    cairo_arc (cr, cx, cy, r - l * 0.5, 0, 2 * G_PI);
    if (earned) {
        cairo_set_source_rgb (cr, red.r, red.g, red.b);
        cairo_fill_preserve (cr);
        cairo_set_source_rgb (cr, ink.r, ink.g, ink.b);
        cairo_stroke (cr);
        /* the inner ring, and a flag on its pole */
        cairo_set_source_rgb (cr, paper.r, paper.g, paper.b);
        cairo_set_line_width (cr, l * 0.6);
        double dash[2] = { r * 0.22, r * 0.16 };
        cairo_set_dash (cr, dash, 2, 0);
        cairo_arc (cr, cx, cy, r * 0.68, 0, 2 * G_PI);
        cairo_stroke (cr);
        cairo_set_dash (cr, NULL, 0, 0);
        cairo_set_line_width (cr, l * 0.75);
        cairo_move_to (cr, cx - r * 0.24, cy + r * 0.38);
        cairo_line_to (cr, cx - r * 0.24, cy - r * 0.36);
        cairo_stroke (cr);
        double fx = cx - r * 0.24, fy = cy - r * 0.36, s = r * 0.17;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 2; j++)
                if ((i + j) % 2 == 0) {
                    cairo_rectangle (cr, fx + i * s, fy + j * s, s, s);
                }
        cairo_fill (cr);
        cairo_rectangle (cr, fx, fy, s * 3, s * 2);
        cairo_set_line_width (cr, l * 0.4);
        cairo_stroke (cr);
    } else {
        double dash[2] = { r * 0.3, r * 0.22 };
        cairo_set_dash (cr, dash, 2, 0);
        cairo_set_source_rgba (cr, ink.r, ink.g, ink.b, 0.45);
        cairo_stroke (cr);
    }
    cairo_restore (cr);
}

static void
draw_stamps (GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    const Stamps *s = data;
    double r = h * 0.5;
    for (int i = 0; i < 3; i++)
        draw_stamp (cr, r + i * (h + h * 0.18), h * 0.5, r, i < s->earned);
}

GtkWidget *
vr_stamps_new (int earned, int size)
{
    GtkWidget *d = gtk_drawing_area_new ();
    Stamps *s = g_new (Stamps, 1);
    s->earned = earned;
    gtk_drawing_area_set_content_width (GTK_DRAWING_AREA (d), (int) (size * 3 + size * 0.36 + 1));
    gtk_drawing_area_set_content_height (GTK_DRAWING_AREA (d), size);
    gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (d), draw_stamps, s, g_free);
    gtk_widget_set_valign (d, GTK_ALIGN_CENTER);
    gtk_widget_set_halign (d, GTK_ALIGN_CENTER);
    gtk_widget_set_can_target (d, FALSE);
    g_autofree char *text = g_strdup_printf (ngettext ("%d stamp of 3", "%d stamps of 3", earned), earned);
    gtk_accessible_update_property (GTK_ACCESSIBLE (d), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
    return d;
}

static char *
opens_at (int stamps)
{
    return g_strdup_printf (ngettext ("Opens at %d stamp", "Opens at %d stamps", stamps), stamps);
}

/* ---- buttons that go somewhere ---- */

static void
on_go (GtkButton *b, Ctx *c)
{
    g_message ("chose: %s", (const char *) g_object_get_data (G_OBJECT (b), "vr-label"));
    if (c->a->go)
        c->a->go (c->user, (VrGo) GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-go")),
                  GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-go-a")),
                  GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-go-b")));
}

static void
go_on (GtkWidget *b, Ctx *c, VrGo where, int a, int bb)
{
    g_object_set_data (G_OBJECT (b), "vr-go", GINT_TO_POINTER (where));
    g_object_set_data (G_OBJECT (b), "vr-go-a", GINT_TO_POINTER (a));
    g_object_set_data (G_OBJECT (b), "vr-go-b", GINT_TO_POINTER (bb));
    g_signal_connect (b, "clicked", G_CALLBACK (on_go), c);
}

static GtkWidget *
go_button (Ctx *c, const char *text, const char *sub, VrGo where, int a, int b, bool primary)
{
    GtkWidget *w = button (c, text, sub, NULL, primary);
    go_on (w, c, where, a, b);
    return w;
}

/* the arrow at a card's top left, to the card before */
static GtkWidget *
back_to (Ctx *c, VrGo where, int a, int b)
{
    GtkWidget *w = back_button (c, NULL);
    go_on (w, c, where, a, b);
    return w;
}

/* ---- the menu ---- */

static const char *
skill_name (VrSkill skill)
{
    const char *names[3] = { C_ ("rivals", "Relaxed"), C_ ("rivals", "Steady"), C_ ("rivals", "Sharp") };
    return names[skill % 3];
}

/* a big card that is a button, for the television's rows */
static GtkWidget *
big_card (Ctx *c, const char *title, const char *sub, Action fn, bool primary)
{
    GtkWidget *b = gtk_button_new ();
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (box), label (title, "vr-big-title"));
    GtkWidget *sl = NULL;
    if (sub) {
        sl = label (sub, "vr-big-sub");
        gtk_box_append (GTK_BOX (box), sl);
    }
    gtk_button_set_child (GTK_BUTTON (b), box);
    gtk_widget_add_css_class (b, "vr-big");
    gtk_widget_add_css_class (b, primary ? "vr-primary" : "vr-secondary");
    g_object_set_data (G_OBJECT (b), "vr-sub", sl);
    g_object_set_data (G_OBJECT (b), "vr-box", box);
    g_object_set_data_full (G_OBJECT (b), "vr-label", g_strdup (title), g_free);
    if (fn) {
        g_object_set_data (G_OBJECT (b), "vr-action", fn);
        g_signal_connect (b, "clicked", G_CALLBACK (on_clicked), c);
    }
    return b;
}

static GtkWidget *
big_go (Ctx *c, const char *title, const char *sub, VrGo where, int a, int b, bool primary)
{
    GtkWidget *w = big_card (c, title, sub, NULL, primary);
    go_on (w, c, where, a, b);
    return w;
}

static char *
stamps_text (int stamps)
{
    return g_strdup_printf (ngettext ("%d of %d stamp", "%d of %d stamps", VR_ATLAS_STAMPS), stamps, VR_ATLAS_STAMPS);
}

static char *
daily_sub (const VrMenuInfo *info)
{
    if (info->daily_best <= 0.0f)
        return g_strdup (info->daily_date);
    g_autofree char *t = vr_time_text (info->daily_best);
    /* TRANSLATORS: the map of the day's date and today's best time on it, "21 December · best 1:02.3" */
    return g_strdup_printf (_("%s · best %s"), info->daily_date, t);
}

static GtkWidget *
head_card (GtkWidget *owner)
{
    GtkWidget *head = card ();
    gtk_box_append (GTK_BOX (head), label ("Racer", "vr-logo"));
    gtk_box_append (GTK_BOX (head), label (_("Race across a paper map. Any way to the next pin counts."), "vr-dim"));
    GtkWidget *controls = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
    g_object_set_data (G_OBJECT (owner), "vr-controls", controls);
    gtk_box_append (GTK_BOX (head), controls);
    gtk_box_append (GTK_BOX (head), prompts_row (owner, false));
    return head;
}

static GtkWidget *
menu_tv (const VrScreenActions *a, void *user, VrLook look, const VrMenuInfo *info)
{
    /* three columns: the head card over the first two and the demo's card over Quick race; the big cards; the small */
    GtkWidget *outer = gtk_grid_new ();
    gtk_grid_set_column_homogeneous (GTK_GRID (outer), TRUE);
    gtk_grid_set_column_spacing (GTK_GRID (outer), 24);
    gtk_grid_set_row_spacing (GTK_GRID (outer), 20);
    gtk_widget_add_css_class (outer, "vr-tv-menu");
    Ctx *c = ctx_new (a, user, outer);
    GtkWidget *head = head_card (outer);
    gtk_widget_set_halign (head, GTK_ALIGN_START);
    gtk_widget_set_valign (head, GTK_ALIGN_END);
    gtk_grid_attach (GTK_GRID (outer), head, 0, 0, 2, 1);
    GtkWidget *demo = big_card (c, _("Demo"), _("The cars race by themselves"), a->demo, false);
    gtk_widget_add_css_class (demo, "vr-small-card");
    gtk_widget_set_valign (demo, GTK_ALIGN_END);
    gtk_grid_attach (GTK_GRID (outer), demo, 2, 0, 1, 1);

    g_autofree char *stamps = stamps_text (info->stamps);
    g_autofree char *daily = daily_sub (info);
    GtkWidget *atlas = big_go (c, _("Atlas"), stamps, VR_GO_ATLAS, 0, 0, true);
    gtk_grid_attach (GTK_GRID (outer), atlas, 0, 1, 1, 1);
    gtk_grid_attach (GTK_GRID (outer), big_card (c, _("Map of the day"), daily, a->daily, false), 1, 1, 1, 1);
    gtk_grid_attach (GTK_GRID (outer), big_card (c, _("Quick race"), _("A new map"), a->quick, false), 2, 1, 1, 1);

    const struct {
        const char *title;
        VrGo go;
    } more[] = { { _("Garage"), VR_GO_GARAGE }, { _("Map code"), VR_GO_CODE }, { _("Options"), VR_GO_OPTIONS } };
    for (unsigned i = 0; i < G_N_ELEMENTS (more); i++) {
        GtkWidget *b = big_go (c, more[i].title, NULL, more[i].go, 0, 0, false);
        gtk_widget_add_css_class (b, "vr-small-card");
        gtk_grid_attach (GTK_GRID (outer), b, (int) i, 2, 1, 1);
    }
    g_object_set_data (G_OBJECT (outer), "vr-first", atlas);
    g_object_set_data (G_OBJECT (outer), "vr-name", (gpointer) "menu");
    g_object_set_data (G_OBJECT (outer), "vr-wide", GINT_TO_POINTER (1));
    return outer;
}

GtkWidget *
vr_screen_menu (const VrScreenActions *a, void *user, VrLook look, const VrMenuInfo *info)
{
    if (look != VR_LOOK_HANDHELD)
        return menu_tv (a, user, look, info);
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), label ("Racer", "vr-logo"));
    if (!info->compact)
        gtk_box_append (GTK_BOX (box), label (_("Race across a paper map. Any way to the next pin counts."), "vr-dim"));
    g_autofree char *stamps = stamps_text (info->stamps);
    g_autofree char *daily = daily_sub (info);
    GtkWidget *atlas = go_button (c, _("Atlas"), stamps, VR_GO_ATLAS, 0, 0, true);
    GtkWidget *buttons[4] = {
        atlas,
        button (c, _("Map of the day"), daily, a->daily, false),
        button (c, _("Demo"), _("The cars race by themselves"), a->demo, false),
        button (c, _("Quick race"), _("A new map"), a->quick, false),
    };
    if (info->compact) {
        GtkWidget *grid = gtk_grid_new ();
        gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
        gtk_grid_set_column_spacing (GTK_GRID (grid), 8);
        gtk_grid_set_row_spacing (GTK_GRID (grid), 8);
        for (int i = 0; i < 4; i++)
            gtk_grid_attach (GTK_GRID (grid), buttons[i], i % 2, i / 2, 1, 1);
        gtk_box_append (GTK_BOX (box), grid);
    } else {
        for (int i = 0; i < 4; i++)
            gtk_box_append (GTK_BOX (box), buttons[i]);
    }
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_set_homogeneous (GTK_BOX (row), TRUE);
    gtk_box_append (GTK_BOX (row), go_button (c, _("Garage"), NULL, VR_GO_GARAGE, 0, 0, false));
    gtk_box_append (GTK_BOX (row), go_button (c, _("Code"), NULL, VR_GO_CODE, 0, 0, false));
    gtk_box_append (GTK_BOX (row), go_button (c, _("Options"), NULL, VR_GO_OPTIONS, 0, 0, false));
    gtk_widget_add_css_class (row, "vr-small-row");
    gtk_box_append (GTK_BOX (box), row);
    if (!info->compact) {
        GtkWidget *controls = gtk_box_new (GTK_ORIENTATION_VERTICAL, 4);
        g_object_set_data (G_OBJECT (box), "vr-controls", controls);
        gtk_box_append (GTK_BOX (box), controls);
    }
    gtk_box_append (GTK_BOX (box), prompts_row (box, false));
    g_object_set_data (G_OBJECT (box), "vr-first", atlas);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "menu");
    return box;
}

/* ---- the Atlas ---- */

/* a button's title, sub and stamps, for a region or a map */
static GtkWidget *
stamped_button (Ctx *c, const char *title, const char *sub, int stamps, bool big, VrGo where, int a, int b)
{
    GtkWidget *w = gtk_button_new ();
    GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (box), label (title, big ? "vr-big-title" : "vr-button-title"));
    if (stamps >= 0)
        gtk_box_append (GTK_BOX (box), vr_stamps_new (stamps, big ? 30 : 18));
    if (sub)
        gtk_box_append (GTK_BOX (box), label (sub, big ? "vr-big-sub" : "vr-button-sub"));
    gtk_button_set_child (GTK_BUTTON (w), box);
    gtk_widget_add_css_class (w, "vr-secondary");
    if (big)
        gtk_widget_add_css_class (w, "vr-big");
    else
        gtk_widget_add_css_class (w, "vr-tile");
    g_object_set_data_full (G_OBJECT (w), "vr-label", g_strdup (title), g_free);
    go_on (w, c, where, a, b);
    return w;
}

GtkWidget *
vr_screen_atlas (const VrScreenActions *a, void *user, VrLook look, const VrAtlasInfo *info)
{
    bool tv = look != VR_LOOK_HANDHELD;
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_to (c, VR_GO_MENU, 0, 0), _("Atlas")));
    g_autofree char *stamps = stamps_text (info->stamps);
    gtk_box_append (GTK_BOX (box), label (stamps, "vr-dim"));
    GtkWidget *list = gtk_box_new (tv ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, tv ? 16 : 8);
    gtk_box_set_homogeneous (GTK_BOX (list), tv);
    GtkWidget *first = NULL;
    for (int r = 0; r < VR_ATLAS_REGIONS; r++) {
        VrRegion region = (VrRegion) (VR_REGION_MEADOW + r);
        int need = vr_unlock_region (region);
        bool open = info->stamps >= need;
        g_autofree char *sub = open ? g_strdup_printf (ngettext ("%d of %d stamp", "%d of %d stamps", 18),
                                                       info->region_stamps[r], 18)
                                    : opens_at (need);
        GtkWidget *b = go_button (c, vr_region_name (region), sub, VR_GO_REGION, region, 0, false);
        if (tv)
            gtk_widget_add_css_class (b, "vr-big");
        gtk_widget_set_sensitive (b, open);
        if (!open)
            gtk_widget_add_css_class (b, "vr-locked");
        gtk_box_append (GTK_BOX (list), b);
        if (!first)
            first = b;
    }
    gtk_box_append (GTK_BOX (box), list);
    gtk_box_append (GTK_BOX (box), label (_("Each map's stamps open the next regions, map styles and the garage's cars."),
                                          "vr-hint"));
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", first);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "atlas");
    g_object_set_data (G_OBJECT (box), "vr-wide", GINT_TO_POINTER (1));
    return box;
}

GtkWidget *
vr_screen_region (const VrScreenActions *a, void *user, VrLook look, const VrRegionInfo *info)
{
    bool tv = look != VR_LOOK_HANDHELD;
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_to (c, VR_GO_ATLAS, 0, 0), vr_region_name (info->region)));
    GtkWidget *grid = gtk_grid_new ();
    gtk_grid_set_column_spacing (GTK_GRID (grid), tv ? 16 : 8);
    gtk_grid_set_row_spacing (GTK_GRID (grid), tv ? 16 : 8);
    gtk_grid_set_column_homogeneous (GTK_GRID (grid), TRUE);
    int columns = tv ? 3 : 2;
    GtkWidget *first = NULL;
    for (int i = 0; i < VR_ATLAS_MAPS; i++) {
        g_autofree char *num = g_strdup_printf ("%d", i + 1);
        g_autofree char *best = info->best[i] > 0.0f ? vr_time_text (info->best[i]) : NULL;
        GtkWidget *b = stamped_button (c, num, best ? best : _("Not raced yet"), info->stamps[i], tv, VR_GO_MAP,
                                       info->region, i);
        g_autofree char *name = vr_atlas_map_name (info->region, i);
        g_object_set_data_full (G_OBJECT (b), "vr-label", g_strdup (name), g_free);
        gtk_accessible_update_property (GTK_ACCESSIBLE (b), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
        gtk_grid_attach (GTK_GRID (grid), b, i % columns, i / columns, 1, 1);
        if (!first || i == info->focus)
            first = b;
    }
    gtk_box_append (GTK_BOX (box), grid);
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", first);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "region");
    g_object_set_data (G_OBJECT (box), "vr-wide", GINT_TO_POINTER (1));
    return box;
}

static char *
times_text (const float times[3])
{
    if (times[0] <= 0.0f)
        return g_strdup (_("Working out the stamps' times…"));
    g_autofree char *a = vr_time_text (times[0]), *b = vr_time_text (times[1]), *c = vr_time_text (times[2]);
    /* TRANSLATORS: the times to beat for one, two and three stamps */
    return g_strdup_printf (_("Stamps at %s, %s and %s"), a, b, c);
}

GtkWidget *
vr_screen_map (const VrScreenActions *a, void *user, VrLook look, const VrMapInfo *info)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    GtkWidget *back = info->atlas ? back_to (c, VR_GO_REGION, info->region, 0) : back_to (c, VR_GO_MENU, 0, 0);
    gtk_box_append (GTK_BOX (box), header (back, info->title));
    gtk_box_append (GTK_BOX (box), vr_stamps_new (info->stamps, 30));
    g_autofree char *best = info->best > 0.0f ? vr_time_text (info->best) : NULL;
    g_autofree char *best_line = best ? g_strdup_printf (_("Your best: %s"), best) : g_strdup (_("Not raced yet"));
    gtk_box_append (GTK_BOX (box), label (best_line, "vr-section"));
    g_autofree char *times = times_text (info->times);
    GtkWidget *tl = label (times, "vr-dim");
    g_object_set_data (G_OBJECT (box), "vr-times", tl);
    gtk_box_append (GTK_BOX (box), tl);
    g_autofree char *code = code_text (info->code);
    g_autofree char *code_line = g_strdup_printf (_("Map code %s"), code);
    gtk_box_append (GTK_BOX (box), label (code_line, "vr-code-line"));
    GtkWidget *actions = actions_box (look);
    GtkWidget *race = go_button (c, _("Race"), NULL, VR_GO_RACE_MAP, 0, 0, true);
    gtk_box_append (GTK_BOX (actions), race);
    gtk_box_append (GTK_BOX (box), actions);
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", race);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "map");
    return box;
}

void
vr_screen_map_set_times (GtkWidget *screen, const float times[3])
{
    GtkWidget *tl = screen ? g_object_get_data (G_OBJECT (screen), "vr-times") : NULL;
    if (!tl)
        return;
    g_autofree char *text = times_text (times);
    gtk_label_set_text (GTK_LABEL (tl), text);
}

/* ---- the garage ---- */

typedef struct {
    Ctx *c;
    VrSet what;
} Pick;

static void
on_pick (GtkToggleButton *b, Pick *p)
{
    if (!gtk_toggle_button_get_active (b))
        return;
    int value = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (b), "vr-value"));
    g_message ("chose: %s %d", (const char *) g_object_get_data (G_OBJECT (b), "vr-what"), value);
    if (p->c->a->set)
        p->c->a->set (p->c->user, p->what, value);
}

/* a row of choices, one of them on; those not yet open greyed, with when they open as their tooltip */
static GtkWidget *
choice_row (Ctx *c, VrSet what, const char *what_name, int n, int current, int stamps, int (*need) (int),
            GtkWidget *(*face) (int i, void *data), void *data, GtkWidget **first)
{
    GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class (row, "vr-segmented");
    /* each as wide as it needs, the room left shared out: long words do not widen the card */
    Pick *pick = g_new (Pick, 1);
    pick->c = c;
    pick->what = what;
    g_object_set_data_full (G_OBJECT (row), "vr-pick", pick, g_free);
    GtkWidget *group = NULL;
    for (int i = 0; i < n; i++) {
        GtkWidget *t = gtk_toggle_button_new ();
        gtk_widget_set_hexpand (t, TRUE);
        gtk_button_set_child (GTK_BUTTON (t), face (i, data));
        g_object_set_data (G_OBJECT (t), "vr-value", GINT_TO_POINTER (i));
        g_object_set_data (G_OBJECT (t), "vr-what", (gpointer) what_name);
        if (group)
            gtk_toggle_button_set_group (GTK_TOGGLE_BUTTON (t), GTK_TOGGLE_BUTTON (group));
        else
            group = t;
        gtk_toggle_button_set_active (GTK_TOGGLE_BUTTON (t), i == current);
        int needed = need ? need (i) : 0;
        if (stamps < needed) {
            gtk_widget_set_sensitive (t, FALSE);
            gtk_widget_add_css_class (t, "vr-locked");
            g_autofree char *tip = opens_at (needed);
            gtk_widget_set_tooltip_text (t, tip);
        }
        g_signal_connect (t, "toggled", G_CALLBACK (on_pick), pick);
        gtk_box_append (GTK_BOX (row), t);
        if (first && i == current)
            *first = t;
    }
    return row;
}

static const char *
body_name (int body)
{
    const char *names[4] = { C_ ("car", "Buggy"), C_ ("car", "Van"), C_ ("car", "Roadster"), C_ ("car", "Bubble") };
    return names[body & 3];
}

static GtkWidget *
body_face (int i, void *data)
{
    const VrGarageInfo *info = data;
    int need = vr_unlock_body (i);
    if (info->stamps < need) {
        g_autofree char *text = g_strdup_printf ("%s · %d", body_name (i), need);
        return gtk_label_new (text);
    }
    return gtk_label_new (body_name (i));
}

static GtkWidget *
colour_face (int i, void *data)
{
    const VrGarageInfo *info = data;
    GtkWidget *s = vr_car_swatch (i, info->pattern, 26);
    static const char *names[6] = { N_ ("Orange"), N_ ("Blue"), N_ ("Amber"), N_ ("Green"), N_ ("Violet"), N_ ("Pink") };
    gtk_accessible_update_property (GTK_ACCESSIBLE (s), GTK_ACCESSIBLE_PROPERTY_LABEL, _(names[i]), -1);
    return s;
}

static GtkWidget *
pattern_face (int i, void *data)
{
    const VrGarageInfo *info = data;
    GtkWidget *s = vr_car_swatch (info->colour, i, 26);
    static const char *names[4] = { N_ ("Plain"), N_ ("Stripe"), N_ ("Dots"), N_ ("Zigzag") };
    gtk_accessible_update_property (GTK_ACCESSIBLE (s), GTK_ACCESSIBLE_PROPERTY_LABEL, _(names[i]), -1);
    return s;
}

GtkWidget *
vr_screen_garage (const VrScreenActions *a, void *user, VrLook look, const VrGarageInfo *info)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    /* the faces read the info: a copy for the card's life */
    VrGarageInfo *own = g_new (VrGarageInfo, 1);
    *own = *info;
    g_object_set_data_full (G_OBJECT (box), "vr-garage", own, g_free);
    gtk_box_append (GTK_BOX (box), header (back_to (c, VR_GO_MENU, 0, 0), _("Garage")));
    GtkWidget *first = NULL;
    gtk_box_append (GTK_BOX (box), label (_("Body"), "vr-section"));
    gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_BODY, "body", 4, info->body, info->stamps, vr_unlock_body,
                                               body_face, own, &first));
    gtk_box_append (GTK_BOX (box), label (_("Colour"), "vr-section"));
    gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_COLOUR, "colour", 6, info->colour, info->stamps,
                                               vr_unlock_colour, colour_face, own, NULL));
    gtk_box_append (GTK_BOX (box), label (_("Pattern"), "vr-section"));
    gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_PATTERN, "pattern", 4, info->pattern, info->stamps,
                                               vr_unlock_pattern, pattern_face, own, NULL));
    gtk_box_append (GTK_BOX (box), label (_("More bodies, colours and patterns open with the Atlas's stamps."), "vr-hint"));
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", first);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "garage");
    return box;
}

/* ---- a map code ---- */

static void
code_try (Ctx *c, GtkWidget *box)
{
    GtkWidget *entry = g_object_get_data (G_OBJECT (box), "vr-entry");
    GtkWidget *err = g_object_get_data (G_OBJECT (box), "vr-error");
    const char *text = gtk_editable_get_text (GTK_EDITABLE (entry));
    g_message ("chose: code %s", text);
    if (c->a->code && !c->a->code (c->user, text)) {
        gtk_label_set_text (GTK_LABEL (err), _("No map has this code. Six letters, as a friend sent them."));
        gtk_widget_set_visible (err, TRUE);
    }
}

static void
on_code_race (GtkButton *b, Ctx *c)
{
    code_try (c, g_object_get_data (G_OBJECT (b), "vr-card"));
}

static void
on_code_activate (GtkEntry *e, Ctx *c)
{
    code_try (c, g_object_get_data (G_OBJECT (e), "vr-card"));
}

/* the letters kept capitals as they are typed */
static void
on_code_changed (GtkEditable *e, gpointer data)
{
    const char *text = gtk_editable_get_text (e);
    g_autofree char *up = g_ascii_strup (text, -1);
    if (g_str_equal (up, text))
        return;
    int pos = gtk_editable_get_position (e);
    g_signal_handlers_block_by_func (e, on_code_changed, data);
    gtk_editable_set_text (e, up);
    gtk_editable_set_position (e, pos);
    g_signal_handlers_unblock_by_func (e, on_code_changed, data);
}

GtkWidget *
vr_screen_code (const VrScreenActions *a, void *user, VrLook look)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_to (c, VR_GO_MENU, 0, 0), _("Map code")));
    gtk_box_append (GTK_BOX (box), label (_("Six letters for a map: a friend's, sent from their results. Race the same map."), "vr-dim"));
    GtkWidget *entry = gtk_entry_new ();
    gtk_entry_set_max_length (GTK_ENTRY (entry), 7);
    gtk_editable_set_width_chars (GTK_EDITABLE (entry), 8);
    gtk_editable_set_alignment (GTK_EDITABLE (entry), 0.5f);
    gtk_entry_set_input_purpose (GTK_ENTRY (entry), GTK_INPUT_PURPOSE_ALPHA);
    gtk_entry_set_input_hints (GTK_ENTRY (entry), GTK_INPUT_HINT_UPPERCASE_CHARS | GTK_INPUT_HINT_NO_SPELLCHECK);
    gtk_entry_set_placeholder_text (GTK_ENTRY (entry), "ABCDEF");
    gtk_widget_add_css_class (entry, "vr-code-entry");
    gtk_widget_set_halign (entry, GTK_ALIGN_CENTER);
    gtk_accessible_update_property (GTK_ACCESSIBLE (entry), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Map code"), -1);
    g_object_set_data (G_OBJECT (entry), "vr-card", box);
    g_object_set_data_full (G_OBJECT (entry), "vr-label", g_strdup ("code"), g_free);
    g_signal_connect (entry, "activate", G_CALLBACK (on_code_activate), c);
    g_signal_connect (entry, "changed", G_CALLBACK (on_code_changed), NULL);
    gtk_box_append (GTK_BOX (box), entry);
    GtkWidget *err = label ("", "vr-error");
    gtk_widget_set_visible (err, FALSE);
    gtk_box_append (GTK_BOX (box), err);
    GtkWidget *hint = label (_("With a pad: up and down change a letter, left and right move along."), "vr-hint");
    g_object_set_data (G_OBJECT (box), "vr-pad-hint", hint);
    gtk_box_append (GTK_BOX (box), hint);
    GtkWidget *actions = actions_box (look);
    GtkWidget *race = button (c, _("Race this map"), NULL, NULL, true);
    g_object_set_data (G_OBJECT (race), "vr-card", box);
    g_signal_connect (race, "clicked", G_CALLBACK (on_code_race), c);
    gtk_box_append (GTK_BOX (actions), race);
    gtk_box_append (GTK_BOX (box), actions);
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-entry", entry);
    g_object_set_data (G_OBJECT (box), "vr-error", err);
    g_object_set_data (G_OBJECT (box), "vr-first", entry);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "code");
    return box;
}

bool
vr_screen_code_pad (GtkWidget *screen, VrPadButton button)
{
    GtkWidget *entry = screen ? g_object_get_data (G_OBJECT (screen), "vr-entry") : NULL;
    if (!entry)
        return false;
    GtkRoot *root = gtk_widget_get_root (entry);
    GtkWidget *focus = root ? gtk_root_get_focus (root) : NULL;
    if (!focus || (focus != entry && !gtk_widget_is_ancestor (focus, entry)))
        return false;
    const char *text = gtk_editable_get_text (GTK_EDITABLE (entry));
    GString *s = g_string_new (text);
    int len = (int) s->len, pos = gtk_editable_get_position (GTK_EDITABLE (entry));
    int start, end;
    if (gtk_editable_get_selection_bounds (GTK_EDITABLE (entry), &start, &end))
        pos = start;
    bool used = true;
    switch (button) {
    case VR_PAD_UP:
    case VR_PAD_DOWN:
        if (pos >= len) {
            if (len >= VR_CODE_LEN) {
                pos = len - 1;
            } else {
                g_string_append_c (s, button == VR_PAD_UP ? 'A' : 'Z');
                len++;
                break;
            }
        }
        {
            char ch = s->str[pos];
            ch = (ch < 'A' || ch > 'Z') ? 'A' : (char) ('A' + ((ch - 'A') + (button == VR_PAD_UP ? 1 : 25)) % 26);
            s->str[pos] = ch;
        }
        break;
    case VR_PAD_LEFT:
        if (pos <= 0)
            used = false;
        else
            pos--;
        break;
    case VR_PAD_RIGHT:
        if (pos >= len - 1 && len >= VR_CODE_LEN)
            used = false;
        else if (pos >= len)
            used = false;
        else
            pos++;
        break;
    default:
        used = false;
    }
    if (used) {
        gtk_editable_set_text (GTK_EDITABLE (entry), s->str);
        /* the letter at the cursor shown chosen: the one up and down turn */
        if (pos < (int) s->len)
            gtk_editable_select_region (GTK_EDITABLE (entry), pos, pos + 1);
        else
            gtk_editable_set_position (GTK_EDITABLE (entry), pos);
    }
    g_string_free (s, TRUE);
    return used;
}

/* ---- the options ---- */

static GtkWidget *
text_face (int i, void *data)
{
    const char *const *names = data;
    return gtk_label_new (names[i]);
}

static int
style_need (int style)
{
    return vr_unlock_style (style);
}

GtkWidget *
vr_screen_options (const VrScreenActions *a, void *user, VrLook look, const VrOptionsInfo *info)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_to (c, VR_GO_MENU, 0, 0), _("Options")));
    GtkWidget *first = NULL;
    static const char *skills[3];
    skills[0] = skill_name (VR_SKILL_RELAXED);
    skills[1] = skill_name (VR_SKILL_STEADY);
    skills[2] = skill_name (VR_SKILL_SHARP);
    gtk_box_append (GTK_BOX (box), label (_("Rivals"), "vr-section"));
    gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_SKILL, "rivals", 3, info->skill, 0, NULL, text_face,
                                               (void *) skills, &first));
    static const char *styles[4];
    styles[0] = C_ ("style", "Day");
    styles[1] = C_ ("style", "Sepia");
    styles[2] = C_ ("style", "Winter");
    styles[3] = C_ ("style", "Blueprint");
    gtk_box_append (GTK_BOX (box), label (_("Map style"), "vr-section"));
    gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_STYLE, "style", 4, info->style, info->stamps, style_need,
                                               text_face, (void *) styles, NULL));
    /* when the styles not open yet open */
    for (int i = 1; i < 4; i++) {
        if (info->stamps >= vr_unlock_style (i))
            continue;
        /* TRANSLATORS: a map style and the stamps it needs, "Winter opens at 20 stamps." */
        g_autofree char *more = g_strdup_printf (ngettext ("%s opens at %d stamp.", "%s opens at %d stamps.",
                                                           vr_unlock_style (i)), styles[i], vr_unlock_style (i));
        gtk_box_append (GTK_BOX (box), label (more, "vr-hint"));
    }
    static const char *music[2];
    music[0] = C_ ("music", "Off");
    music[1] = C_ ("music", "On");
    gtk_box_append (GTK_BOX (box), label (_("Music"), "vr-section"));
    gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_MUSIC, "music", 2, info->music ? 1 : 0, 0, NULL, text_face,
                                               (void *) music, NULL));
    if (info->opacity >= 0) {
        static const char *levels[3];
        levels[0] = C_ ("controls", "Faint");
        levels[1] = C_ ("controls", "Medium");
        levels[2] = C_ ("controls", "Clear");
        gtk_box_append (GTK_BOX (box), label (_("Touch controls"), "vr-section"));
        gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_OPACITY, "opacity", 3, info->opacity, 0, NULL, text_face,
                                                   (void *) levels, NULL));
    }
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", first);
    g_object_set_data (G_OBJECT (box), "vr-name", (gpointer) "options");
    return box;
}

/* ---- pause ---- */

GtkWidget *
vr_screen_pause (const VrScreenActions *a, void *user, VrLook look, const char *title, const char *note,
                 const char *code, int opacity)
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
        static const char *levels[3];
        levels[0] = C_ ("controls", "Faint");
        levels[1] = C_ ("controls", "Medium");
        levels[2] = C_ ("controls", "Clear");
        gtk_box_append (GTK_BOX (box), label (_("Touch controls"), "vr-section"));
        gtk_box_append (GTK_BOX (box), choice_row (c, VR_SET_OPACITY, "opacity", 3, opacity, 0, NULL, text_face,
                                                   (void *) levels, NULL));
    }
    if (code) {
        g_autofree char *ct = code_text (code);
        g_autofree char *line = g_strdup_printf (_("Map code %s"), ct);
        gtk_box_append (GTK_BOX (box), label (line, "vr-hint"));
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
    /* TRANSLATORS: a car's body, only in "Orange %s" and the like below (a rival given another colour than its
     * own): capitalised where the body comes first */
    static const char *bodies[4] = { N_ ("buggy"), N_ ("van"), N_ ("roadster"), N_ ("bubble") };
    /* TRANSLATORS: a rival by its colour and body, "Orange van": %s is one of buggy, van, roadster and bubble above;
     * words that agree with all four */
    static const char *colours[6] = { N_ ("Orange %s"), N_ ("Blue %s"), N_ ("Amber %s"), N_ ("Green %s"),
                                      N_ ("Violet %s"), N_ ("Pink %s") };
    /* the usual six by their names; a rival given another colour (the player took its own) by colour and body */
    if (race->colour[k] == k % 6 && race->body[k] == k % 4)
        return _(names[k % 6]);
    static char buf[VR_CARS][64];
    g_snprintf (buf[k], sizeof buf[k], _(colours[race->colour[k] % 6]), _(bodies[race->body[k] % 4]));
    return buf[k];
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


GtkWidget *
vr_screen_results (const VrScreenActions *a, void *user, VrLook look, const VrRace *race, const VrResultsInfo *info)
{
    GtkWidget *box = card ();
    Ctx *c = ctx_new (a, user, box);
    gtk_box_append (GTK_BOX (box), header (back_button (c, a->menu), _("Results")));
    if (info->map_label)
        gtk_box_append (GTK_BOX (box), label (info->map_label, "vr-dim"));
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
        g_autofree char *t = vr_time_text (race->finish_time[k]);
        /* a car that had not finished is timed from how far it still had to go */
        g_autofree char *shown = race->finish_step[k] >= 0 ? g_strdup (t) : g_strdup_printf ("≈ %s", t);
        GtkWidget *tl = label (shown, you ? "vr-you" : "vr-time");
        gtk_label_set_xalign (GTK_LABEL (tl), 1.0f);
        gtk_grid_attach (GTK_GRID (grid), tl, 3, i, 1, 1);
        if (race->finish_step[k] < 0)
            gtk_widget_set_tooltip_text (tl, _("Still on the way: timed from how far it had to go"));
    }
    gtk_box_append (GTK_BOX (box), grid);

    /* the stamps this race earned, and the times for them */
    if (info->stamps >= 0) {
        GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_halign (row, GTK_ALIGN_CENTER);
        gtk_box_append (GTK_BOX (row), vr_stamps_new (info->stamps, 26));
        g_autofree char *what = NULL;
        if (info->new_best && info->best > 0.0f) {
            g_autofree char *b = vr_time_text (info->best);
            what = g_strdup_printf (_("A new best (it was %s)"), b);
        } else if (info->new_best) {
            what = g_strdup (_("Your first time here"));
        } else if (info->best > 0.0f) {
            g_autofree char *b = vr_time_text (info->best);
            what = g_strdup_printf (_("Your best: %s"), b);
        }
        if (what) {
            GtkWidget *wl = label (what, "vr-section");
            gtk_label_set_wrap (GTK_LABEL (wl), FALSE);
            gtk_box_append (GTK_BOX (row), wl);
        }
        gtk_box_append (GTK_BOX (box), row);
        g_autofree char *times = times_text (info->times);
        gtk_box_append (GTK_BOX (box), label (times, "vr-hint"));
    }
    if (info->opened) {
        g_autofree char *opened = g_strdup_printf (_("Opened: %s"), info->opened);
        gtk_box_append (GTK_BOX (box), label (opened, "vr-opened"));
    }

    GtkWidget *actions = actions_box (look);
    GtkWidget *again = button (c, _("Race again"), _("The same map"), a->again, !info->next_map);
    if (info->next_map) {
        GtkWidget *next = go_button (c, _("Next map"), NULL, VR_GO_NEXT_MAP, 0, 0, true);
        gtk_box_append (GTK_BOX (actions), next);
    }
    gtk_box_append (GTK_BOX (actions), again);
    if (info->new_map)
        gtk_box_append (GTK_BOX (actions), button (c, _("New map"), NULL, a->new_map, false));
    gtk_box_append (GTK_BOX (actions), button (c, _("Menu"), NULL, a->menu, false));
    gtk_box_append (GTK_BOX (box), actions);
    if (info->code) {
        GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 10);
        gtk_widget_set_halign (row, GTK_ALIGN_CENTER);
        g_autofree char *ct = code_text (info->code);
        g_autofree char *line = g_strdup_printf (_("Map code %s"), ct);
        GtkWidget *cl = label (line, "vr-code-line");
        gtk_label_set_wrap (GTK_LABEL (cl), FALSE);
        gtk_box_append (GTK_BOX (row), cl);
        GtkWidget *copy = go_button (c, _("Copy"), NULL, VR_GO_COPY_CODE, 0, 0, false);
        gtk_widget_add_css_class (copy, "vr-small");
        gtk_widget_set_tooltip_text (copy, _("Copy the code, to send it to a friend"));
        gtk_box_append (GTK_BOX (row), copy);
        gtk_box_append (GTK_BOX (box), row);
    }
    gtk_box_append (GTK_BOX (box), prompts_row (box, true));
    g_object_set_data (G_OBJECT (box), "vr-first", info->next_map ? gtk_widget_get_first_child (actions) : again);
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
