/* vr-hud: the heads-up display (vr-hud.h). */
#include "vr-hud.h"

#include "vr-glyph.h"
#include "vr-palette.h"

#include <glib/gi18n.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    GLuint tex;
    int w, h;
    guint64 used;
} Sprite;

typedef struct {
    float x, y, u, v;
    float c[4];
} HudVert;

struct VrHud {
    GLuint prog, vao, vbo;
    GLint u_size, u_tex, u_mode;
    GHashTable *sprites;                /* key → Sprite */
    guint64 frame;
    HudVert *verts;
    size_t n, cap;
    GLuint batch_tex;
    int batch_mode;
    int width, height;
    float badge[4];                     /* the pin count's card: x, y, w, h, pixels */
    float cards[6][4];                  /* this frame's cards at the top (x, y, w, h): the pins' numbers keep off them */
    int n_cards;
};

/* a card drawn at (cx, cy), w × h: the pins' numbers are kept off it */
static void
card_at (VrHud *hud, float cx, float cy, float w, float h)
{
    if (hud->n_cards < 6) {
        float *c = hud->cards[hud->n_cards++];
        c[0] = cx - w * 0.5f;
        c[1] = cy - h * 0.5f;
        c[2] = w;
        c[3] = h;
    }
}

static void
sprite_free (gpointer p)
{
    Sprite *s = p;
    glDeleteTextures (1, &s->tex);
    g_free (s);
}

VrHud *
vr_hud_new (void)
{
    VrHud *hud = g_new0 (VrHud, 1);
    hud->prog = vr_gl_program ("hud");
    hud->u_size = glGetUniformLocation (hud->prog, "u_size");
    hud->u_tex = glGetUniformLocation (hud->prog, "u_tex");
    hud->u_mode = glGetUniformLocation (hud->prog, "u_mode");
    glGenVertexArrays (1, &hud->vao);
    glBindVertexArray (hud->vao);
    glGenBuffers (1, &hud->vbo);
    glBindBuffer (GL_ARRAY_BUFFER, hud->vbo);
    glEnableVertexAttribArray (0);
    glVertexAttribPointer (0, 2, GL_FLOAT, GL_FALSE, sizeof (HudVert), (void *) offsetof (HudVert, x));
    glEnableVertexAttribArray (1);
    glVertexAttribPointer (1, 2, GL_FLOAT, GL_FALSE, sizeof (HudVert), (void *) offsetof (HudVert, u));
    glEnableVertexAttribArray (2);
    glVertexAttribPointer (2, 4, GL_FLOAT, GL_FALSE, sizeof (HudVert), (void *) offsetof (HudVert, c));
    glBindVertexArray (0);
    hud->sprites = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, sprite_free);
    return hud;
}

void
vr_hud_free (VrHud *hud)
{
    if (!hud)
        return;
    g_hash_table_destroy (hud->sprites);
    glDeleteBuffers (1, &hud->vbo);
    glDeleteVertexArrays (1, &hud->vao);
    glDeleteProgram (hud->prog);
    g_free (hud->verts);
    g_free (hud);
}

/* ---- batching ---- */

static void
flush (VrHud *hud)
{
    if (hud->n == 0)
        return;
    glUseProgram (hud->prog);
    glUniform2f (hud->u_size, (float) hud->width, (float) hud->height);
    glUniform1i (hud->u_tex, 0);
    glUniform1i (hud->u_mode, hud->batch_mode);
    glActiveTexture (GL_TEXTURE0);
    glBindTexture (GL_TEXTURE_2D, hud->batch_tex);
    glBindVertexArray (hud->vao);
    glBindBuffer (GL_ARRAY_BUFFER, hud->vbo);
    glBufferData (GL_ARRAY_BUFFER, (GLsizeiptr) (sizeof (HudVert) * hud->n), hud->verts, GL_STREAM_DRAW);
    glDrawArrays (GL_TRIANGLES, 0, (GLsizei) hud->n);
    hud->n = 0;
}

static void
vert (VrHud *hud, float x, float y, float u, float v, const float c[4])
{
    if (hud->n == hud->cap) {
        hud->cap = hud->cap ? hud->cap * 2 : 256;
        hud->verts = g_realloc (hud->verts, sizeof (HudVert) * hud->cap);
    }
    hud->verts[hud->n++] = (HudVert) { x, y, u, v, { c[0], c[1], c[2], c[3] } };
}

static void
use (VrHud *hud, GLuint tex, int mode)
{
    if (tex != hud->batch_tex || mode != hud->batch_mode)
        flush (hud);
    hud->batch_tex = tex;
    hud->batch_mode = mode;
}

/* a sprite's quad, rotated by `angle` about its middle; alpha fades it */
static void
quad (VrHud *hud, const Sprite *s, float cx, float cy, float angle, float alpha)
{
    use (hud, s->tex, 2);
    float c[4] = { 1, 1, 1, alpha };
    float hw = (float) s->w * 0.5f, hh = (float) s->h * 0.5f;
    float ca = cosf (angle), sa = sinf (angle);
    float px[4][2] = { { -hw, -hh }, { hw, -hh }, { hw, hh }, { -hw, hh } };
    float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    static const int idx[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++) {
        const float *p = px[idx[i]];
        vert (hud, cx + p[0] * ca - p[1] * sa, cy + p[0] * sa + p[1] * ca, uv[idx[i]][0], uv[idx[i]][1], c);
    }
}

/* ---- sprites ---- */

typedef void (*DrawFn) (cairo_t *cr, int w, int h, const void *data);

static Sprite *
sprite (VrHud *hud, const char *key, int w, int h, DrawFn draw, const void *data)
{
    Sprite *s = g_hash_table_lookup (hud->sprites, key);
    if (s) {
        s->used = hud->frame;
        return s;
    }
    w = MAX (w, 1);
    h = MAX (h, 1);
    cairo_surface_t *surface = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create (surface);
    draw (cr, w, h, data);
    cairo_destroy (cr);
    cairo_surface_flush (surface);
    int stride = cairo_image_surface_get_stride (surface);
    uint8_t *px = cairo_image_surface_get_data (surface);
    /* cairo's ARGB32 is BGRA in memory on a little-endian machine; GL ES wants RGBA */
    uint8_t *rgba = g_malloc ((size_t) w * (size_t) h * 4);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            const uint8_t *p = px + j * stride + i * 4;
            uint8_t *q = rgba + ((size_t) j * (size_t) w + (size_t) i) * 4;
            uint32_t v = *(const uint32_t *) p;
            q[0] = (uint8_t) (v >> 16);
            q[1] = (uint8_t) (v >> 8);
            q[2] = (uint8_t) v;
            q[3] = (uint8_t) (v >> 24);
        }
    cairo_surface_destroy (surface);
    s = g_new0 (Sprite, 1);
    s->w = w;
    s->h = h;
    s->used = hud->frame;
    glGenTextures (1, &s->tex);
    glBindTexture (GL_TEXTURE_2D, s->tex);
    glPixelStorei (GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D (GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    g_free (rgba);
    g_hash_table_insert (hud->sprites, g_strdup (key), s);
    return s;
}

static gboolean
stale (gpointer key, gpointer value, gpointer user)
{
    const Sprite *s = value;
    return s->used + 90 < *(guint64 *) user;
}

static void
rgb (cairo_t *cr, VrRgb c, double a)
{
    cairo_set_source_rgba (cr, c.r, c.g, c.b, a);
}

static void
round_rect (cairo_t *cr, double x, double y, double w, double h, double r)
{
    cairo_new_sub_path (cr);
    cairo_arc (cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc (cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc (cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc (cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path (cr);
}

/* text */

typedef struct {
    const char *markup;
    double px;                          /* the font's size */
    int weight;
    VrRgb colour;
    double pad;
    bool card;                          /* on a paper card */
    double line;                        /* the card's ink line */
    bool round;                         /* the card a circle */
} TextSpec;

static PangoLayout *
layout_for (cairo_t *cr, const TextSpec *t)
{
    PangoLayout *layout = pango_cairo_create_layout (cr);
    PangoFontDescription *fd = pango_font_description_new ();
    pango_font_description_set_family (fd, "Roboto");
    pango_font_description_set_absolute_size (fd, t->px * PANGO_SCALE);
    pango_font_description_set_weight (fd, (PangoWeight) t->weight);
    pango_layout_set_font_description (layout, fd);
    pango_font_description_free (fd);
    pango_layout_set_markup (layout, t->markup, -1);
    pango_layout_set_alignment (layout, PANGO_ALIGN_CENTER);
    return layout;
}

static void
draw_text (cairo_t *cr, int w, int h, const void *data)
{
    const TextSpec *t = data;
    if (t->card && t->round) {
        double l = t->line, r = (w - 2 * l) * 0.5;
        rgb (cr, VR_INK, 0.16);
        cairo_arc (cr, w * 0.5, l + r + l * 1.2, r, 0, 2 * G_PI);
        cairo_fill (cr);
        cairo_arc (cr, w * 0.5, l + r, r, 0, 2 * G_PI);
        rgb (cr, VR_PAPER_CARD, 1.0);
        cairo_fill_preserve (cr);
        rgb (cr, VR_INK, 1.0);
        cairo_set_line_width (cr, l);
        cairo_stroke (cr);
    } else if (t->card) {
        double l = t->line;
        rgb (cr, VR_INK, 0.16);
        round_rect (cr, l, l * 2.2, w - 2 * l, h - 3.2 * l, (h - 3.2 * l) * 0.32);
        cairo_fill (cr);
        round_rect (cr, l, l, w - 2 * l, h - 3.2 * l, (h - 3.2 * l) * 0.32);
        rgb (cr, VR_PAPER_CARD, 1.0);
        cairo_fill_preserve (cr);
        rgb (cr, VR_INK, 1.0);
        cairo_set_line_width (cr, l);
        cairo_stroke (cr);
    }
    PangoLayout *layout = layout_for (cr, t);
    PangoRectangle ink, logical;
    pango_layout_get_pixel_extents (layout, &ink, &logical);
    double card_h = t->card ? (t->round ? h - 1.2 * t->line : h - 3.2 * t->line + t->line) : h;
    cairo_move_to (cr, (w - logical.width) / 2.0 - logical.x, (card_h - logical.height) / 2.0 - logical.y);
    rgb (cr, t->colour, 1.0);
    pango_cairo_show_layout (cr, layout);
    g_object_unref (layout);
}

static Sprite *
text (VrHud *hud, const TextSpec *t)
{
    g_autofree char *key = g_strdup_printf ("t|%s|%.1f|%d|%.3f%.3f%.3f|%.1f|%d|%.1f|%d", t->markup, t->px, t->weight,
                                            t->colour.r, t->colour.g, t->colour.b, t->pad, t->card, t->line, t->round);
    Sprite *s = g_hash_table_lookup (hud->sprites, key);
    if (s) {
        s->used = hud->frame;
        return s;
    }
    cairo_surface_t *scratch = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t *cr = cairo_create (scratch);
    PangoLayout *layout = layout_for (cr, t);
    PangoRectangle logical;
    pango_layout_get_pixel_extents (layout, NULL, &logical);
    g_object_unref (layout);
    cairo_destroy (cr);
    cairo_surface_destroy (scratch);
    int w = logical.width + (int) ceil (t->pad * 2), h = logical.height + (int) ceil (t->pad * 2);
    if (t->card && t->round) {
        w = h = MAX (w, h) + (int) ceil (t->line * 2);
        h += (int) ceil (t->line * 1.2);
    } else if (t->card) {
        w += (int) ceil (t->line * 2);
        h += (int) ceil (t->line * 3.2);
    }
    return sprite (hud, key, w, h, draw_text, t);
}

/* a drop of boost: filled `fill` (0 .. 1) from the bottom */

typedef struct {
    double fill, line;
    bool lit;
} DropSpec;

static void
drop_path (cairo_t *cr, double w, double h, double l)
{
    double r = w * 0.5 - l;
    double cx = w * 0.5, cy = h - r - l;
    cairo_new_path (cr);
    cairo_move_to (cr, cx, l);
    cairo_curve_to (cr, cx + r * 0.25, cy - r * 1.35, cx + r, cy - r * 0.75, cx + r, cy);
    cairo_arc (cr, cx, cy, r, 0, G_PI);
    cairo_curve_to (cr, cx - r, cy - r * 0.75, cx - r * 0.25, cy - r * 1.35, cx, l);
    cairo_close_path (cr);
}

static void
draw_drop (cairo_t *cr, int w, int h, const void *data)
{
    const DropSpec *d = data;
    drop_path (cr, w, h, d->line);
    rgb (cr, VR_PAPER_CARD, 1.0);
    cairo_fill_preserve (cr);
    cairo_save (cr);
    cairo_clip (cr);
    double top = h - (h - d->line) * d->fill;
    VrRgb blue = d->lit ? VR_RGB (0x2a7fc1) : VR_RGB (0x6c9fc8);
    rgb (cr, blue, 1.0);
    cairo_rectangle (cr, 0, top, w, h);
    cairo_fill (cr);
    if (d->fill >= 0.999) {
        /* a highlight on a full one */
        rgb (cr, VR_PAPER_CARD, 0.75);
        cairo_arc (cr, w * 0.36, h * 0.62, w * 0.09, 0, 2 * G_PI);
        cairo_fill (cr);
    }
    cairo_restore (cr);
    drop_path (cr, w, h, d->line);
    rgb (cr, VR_INK, 1.0);
    cairo_set_line_width (cr, d->line);
    cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke (cr);
}

/* a pin's number: a round badge */

typedef struct {
    int number;
    bool next, finish;
    double line;
} BadgeSpec;

static void
draw_badge (cairo_t *cr, int w, int h, const void *data)
{
    const BadgeSpec *b = data;
    double r = w * 0.5 - b->line;
    cairo_arc (cr, w * 0.5, h * 0.5, r, 0, 2 * G_PI);
    rgb (cr, b->next ? VR_PIN_NEXT : VR_PAPER_CARD, 1.0);
    cairo_fill_preserve (cr);
    rgb (cr, VR_INK, 1.0);
    cairo_set_line_width (cr, b->line);
    cairo_stroke (cr);
    char num[16];
    if (b->finish)
        g_snprintf (num, sizeof num, "%s", "⚑");
    else
        g_snprintf (num, sizeof num, "%d", b->number);
    TextSpec t = { num, r * 1.15, 700, b->next ? VR_PAPER_CARD : VR_INK, 0, false, 0 };
    PangoLayout *layout = layout_for (cr, &t);
    PangoRectangle ink;
    pango_layout_get_pixel_extents (layout, &ink, NULL);
    cairo_move_to (cr, w * 0.5 - ink.x - ink.width * 0.5, h * 0.5 - ink.y - ink.height * 0.5);
    rgb (cr, t.colour, 1.0);
    pango_cairo_show_layout (cr, layout);
    g_object_unref (layout);
}

/* the arrow at the screen's edge: points along +x */

typedef struct {
    double line;
} ArrowSpec;

static void
draw_arrow (cairo_t *cr, int w, int h, const void *data)
{
    const ArrowSpec *a = data;
    double l = a->line;
    cairo_move_to (cr, w - l, h * 0.5);
    cairo_line_to (cr, l, l);
    cairo_line_to (cr, w * 0.3, h * 0.5);
    cairo_line_to (cr, l, h - l);
    cairo_close_path (cr);
    rgb (cr, VR_PIN_NEXT, 1.0);
    cairo_fill_preserve (cr);
    rgb (cr, VR_INK, 1.0);
    cairo_set_line_width (cr, l);
    cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
    cairo_stroke (cr);
}

/* the touch controls: the steering slider and its knob, the right thumb's pad; drawn opaque, faded as a whole */

typedef struct {
    int kind;                           /* 0 a knob, 1 the steering track, 2 the right thumb's pad */
    double line;
} GuideSpec;

static void
chevron (cairo_t *cr, double x, double y, double s, double angle)
{
    /* pointing along `angle` (0: right), its tip at x, y */
    double c = cos (angle), d = sin (angle);
    cairo_move_to (cr, x - s * c - s * 0.8 * -d, y - s * d - s * 0.8 * c);
    cairo_line_to (cr, x, y);
    cairo_line_to (cr, x - s * c + s * 0.8 * -d, y - s * d + s * 0.8 * c);
}

static void
draw_guide (cairo_t *cr, int w, int h, const void *data)
{
    const GuideSpec *g = data;
    double l = g->line;
    cairo_set_line_width (cr, l);
    cairo_set_line_cap (cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join (cr, CAIRO_LINE_JOIN_ROUND);
    if (g->kind == 0) {
        double r = w * 0.5 - l;
        cairo_arc (cr, w * 0.5, h * 0.5, r, 0, 2 * G_PI);
        rgb (cr, VR_PAPER_CARD, 1.0);
        cairo_fill_preserve (cr);
        rgb (cr, VR_INK, 1.0);
        cairo_stroke (cr);
        cairo_arc (cr, w * 0.5, h * 0.5, r * 0.32, 0, 2 * G_PI);
        cairo_fill (cr);
    } else if (g->kind == 1) {
        round_rect (cr, l, l, w - 2 * l, h - 2 * l, (h - 2 * l) * 0.5);
        rgb (cr, VR_PAPER_CARD, 0.9);
        cairo_fill_preserve (cr);
        rgb (cr, VR_INK, 1.0);
        cairo_stroke (cr);
        /* the groove, and which way is which at its ends */
        double gy = h * 0.5, inset = h * 0.62;
        cairo_move_to (cr, inset + h * 0.2, gy);
        cairo_line_to (cr, w - inset - h * 0.2, gy);
        rgb (cr, VR_INK, 0.45);
        cairo_stroke (cr);
        rgb (cr, VR_INK, 1.0);
        chevron (cr, h * 0.3, gy, h * 0.13, G_PI);
        chevron (cr, w - h * 0.3, gy, h * 0.13, 0);
        cairo_stroke (cr);
    } else {
        double r = w * 0.5 - l, cx = w * 0.5, cy = h * 0.5;
        cairo_arc (cr, cx, cy, r, 0, 2 * G_PI);
        rgb (cr, VR_PAPER_CARD, 0.9);
        cairo_fill_preserve (cr);
        rgb (cr, VR_INK, 1.0);
        cairo_stroke (cr);
        /* up: boost, a drop over a chevron; down: brake, a bar under one; the middle: hold to drift, a curl */
        double s = r * 0.16;
        chevron (cr, cx, cy - r * 0.58, s, -G_PI / 2);
        chevron (cr, cx, cy + r * 0.58, s, G_PI / 2);
        cairo_stroke (cr);
        double dy = cy - r * 0.78, dr = r * 0.075;
        cairo_move_to (cr, cx, dy - dr * 1.9);
        cairo_curve_to (cr, cx + dr * 0.5, dy - dr, cx + dr, dy - dr * 0.4, cx + dr, dy + dr * 0.2);
        cairo_arc (cr, cx, dy + dr * 0.2, dr, 0, G_PI);
        cairo_curve_to (cr, cx - dr, dy - dr * 0.4, cx - dr * 0.5, dy - dr, cx, dy - dr * 1.9);
        rgb (cr, VR_SEA_LINE, 1.0);
        cairo_fill_preserve (cr);
        rgb (cr, VR_INK, 1.0);
        cairo_set_line_width (cr, l * 0.6);
        cairo_stroke (cr);
        cairo_set_line_width (cr, l * 1.3);
        cairo_move_to (cr, cx - s * 0.9, cy + r * 0.8);
        cairo_line_to (cr, cx + s * 0.9, cy + r * 0.8);
        cairo_stroke (cr);
        cairo_set_line_width (cr, l);
        cairo_arc (cr, cx, cy, r * 0.17, -G_PI * 0.15, G_PI * 1.25);
        cairo_stroke (cr);
        chevron (cr, cx + r * 0.17 * cos (-G_PI * 0.15), cy + r * 0.17 * sin (-G_PI * 0.15), s * 0.55, G_PI * 0.4);
        cairo_stroke (cr);
    }
}

/* the pad's buttons for the race, explained: glyph and word, wrapped into rows */

typedef struct {
    VrPadFamily family;
    bool triggers;
    double size, line, max_w;
} PromptsSpec;

typedef struct {
    VrGlyph glyph;
    const char *word;
} Prompt;

static int
prompts_list (Prompt *out)
{
    int n = 0;
    out[n++] = (Prompt) { VR_GLYPH_STICK, _("Steer") };
    out[n++] = (Prompt) { VR_GLYPH_GAS, _("Gas") };
    out[n++] = (Prompt) { VR_GLYPH_BRAKE, _("Brake") };
    out[n++] = (Prompt) { VR_GLYPH_SOUTH, _("Drift") };
    out[n++] = (Prompt) { VR_GLYPH_WEST, _("Boost") };
    out[n++] = (Prompt) { VR_GLYPH_SELECT, _("Hold: the whole map") };
    out[n++] = (Prompt) { VR_GLYPH_NORTH, _("Hold: back on the road") };
    return n;
}

/* lays the prompts out (draws them when cr is not NULL); returns the size */
static void
prompts_layout (cairo_t *cr, cairo_t *measure, const PromptsSpec *p, double *out_w, double *out_h)
{
    Prompt items[8];
    int n = prompts_list (items);
    PangoLayout *layout = pango_cairo_create_layout (measure);
    PangoFontDescription *fd = pango_font_description_from_string ("Roboto");
    pango_font_description_set_absolute_size (fd, p->size * 0.62 * PANGO_SCALE);
    pango_font_description_set_weight (fd, PANGO_WEIGHT_MEDIUM);
    pango_layout_set_font_description (layout, fd);
    pango_font_description_free (fd);
    double pad = p->size * 0.45, gap = p->size * 0.7, x = pad, y = pad, row_h = p->size, widest = 0;
    for (int i = 0; i < n; i++) {
        pango_layout_set_text (layout, items[i].word, -1);
        int tw, th;
        pango_layout_get_pixel_size (layout, &tw, &th);
        double gw = vr_glyph_width (items[i].glyph, p->family, p->triggers, p->size);
        double item = gw + p->size * 0.25 + tw;
        if (x > pad && x + item + pad > p->max_w) {
            x = pad;
            y += row_h + p->size * 0.3;
        }
        if (cr) {
            vr_glyph_draw (cr, x, y, p->size, items[i].glyph, p->family, p->triggers);
            cairo_move_to (cr, x + gw + p->size * 0.25, y + (row_h - th) * 0.5);
            VrRgb ink = VR_INK;
            cairo_set_source_rgb (cr, ink.r, ink.g, ink.b);
            pango_cairo_show_layout (cr, layout);
        }
        x += item;
        widest = fmax (widest, x);
        x += gap;
    }
    g_object_unref (layout);
    *out_w = widest + pad;
    *out_h = y + row_h + pad + p->line * 1.2;
}

static void
draw_prompts (cairo_t *cr, int w, int h, const void *data)
{
    const PromptsSpec *p = data;
    double l = p->line;
    rgb (cr, VR_INK, 0.16);
    round_rect (cr, l, l * 2.2, w - 2 * l, h - 3.2 * l, p->size * 0.5);
    cairo_fill (cr);
    round_rect (cr, l, l, w - 2 * l, h - 3.2 * l, p->size * 0.5);
    rgb (cr, VR_PAPER_CARD, 1.0);
    cairo_fill_preserve (cr);
    rgb (cr, VR_INK, 1.0);
    cairo_set_line_width (cr, l);
    cairo_stroke (cr);
    double pw, ph;
    prompts_layout (cr, cr, p, &pw, &ph);
}

/* ---- the display ---- */

static const char *
ordinal (int place)
{
    switch (place) {
    case 1:
        return C_ ("place", "1st");
    case 2:
        return C_ ("place", "2nd");
    case 3:
        return C_ ("place", "3rd");
    case 4:
        return C_ ("place", "4th");
    case 5:
        return C_ ("place", "5th");
    default:
        return C_ ("place", "6th");
    }
}

static void
pin_marks (VrHud *hud, const VrHudFrame *f, float u, float margin, int width, int height)
{
    const VrRace *race = f->race;
    const VrMap *map = race->map;
    int next = race->next_pin[f->focus];
    if (next >= map->n_pins)
        return;
    for (int k = map->n_pins - 1; k >= next; k--) {
        const VrPin *p = &map->pins[k];
        float g = vr_map_ground (map, p->x, p->z);
        float head[3] = { p->x, g + (k == next ? 6.9f : 6.2f), p->z }, s[3];
        bool on = vr_mat4_project (f->vp, head, s);
        float sx = (s[0] * 0.5f + 0.5f) * (float) width, sy = (0.5f - s[1] * 0.5f) * (float) height;
        BadgeSpec b = { k, k == next, k == map->n_pins - 1, 2.0 * u };
        int size = (int) ((k == next ? 30.0f : 24.0f) * u);
        g_autofree char *key = g_strdup_printf ("b|%d|%d|%d|%d", k, b.next, b.finish, size);
        Sprite *sp = sprite (hud, key, size, size, draw_badge, &b);
        bool inside = on && sx > margin && sx < width - margin && sy > margin + f->top_inset && sy < height - margin;
        if (inside) {
            /* under a card at the top: just below it instead */
            float r = (float) size * 0.5f;
            for (int c = 0; c < hud->n_cards; c++) {
                const float *cd = hud->cards[c];
                if (sx + r > cd[0] && sx - r < cd[0] + cd[2] && sy + r > cd[1] && sy - r < cd[1] + cd[3])
                    sy = cd[1] + cd[3] + r + 3.0f * u;
            }
            quad (hud, sp, sx, sy, 0.0f, k == next ? 1.0f : 0.85f);
            continue;
        }
        if (k != next)
            continue;
        /* off the screen: an arrow at its edge, towards it */
        float cx = width * 0.5f, cy = height * 0.55f;
        float dx = sx - cx, dy = sy - cy;
        if (!on) {
            dx = -dx;
            dy = -dy;
            if (dy > 0)
                dy = -dy;
        }
        float len = sqrtf (dx * dx + dy * dy);
        if (len < 1.0f)
            continue;
        dx /= len;
        dy /= len;
        float ex = (float) width * 0.5f - margin - 24 * u, ey = (float) height * 0.5f - margin - 24 * u;
        float t = fminf (fabsf (dx) > 1e-4f ? ex / fabsf (dx) : 1e9f, fabsf (dy) > 1e-4f ? ey / fabsf (dy) : 1e9f);
        float ax = cx + dx * t, ay = cy + dy * t;
        /* below the place and pin cards, the clock and the pause button */
        ay = fmaxf (ay, margin + f->top_inset + 100 * u);
        /* and over the touch controls */
        if (f->touch)
            ay = fminf (ay, (float) height - margin - 150 * u);
        ArrowSpec as = { 2.0 * u };
        int aw = (int) (34 * u), ah = (int) (28 * u);
        g_autofree char *akey = g_strdup_printf ("a|%d", aw);
        Sprite *arrow = sprite (hud, akey, aw, ah, draw_arrow, &as);
        quad (hud, arrow, ax, ay, atan2f (dy, dx), 1.0f);
        quad (hud, sp, ax - dx * 30 * u, ay - dy * 30 * u, 0.0f, 1.0f);
    }
}

/* the touch controls, always there while the race is played by touch: the steering slider at the bottom left (at
 * the left thumb, while it is down), the right thumb's pad at the bottom right (at the right thumb), faint at rest and
 * clearer under a thumb; in the first races, what they do in words. Clear of the gesture edges: the bottom's and the
 * sides'. The drops go over the pad (`drops_right`, `drops_y`). */
static void
controls (VrHud *hud, const VrHudFrame *f, float u, float margin, int width, int height, float *drops_right,
          float *drops_y)
{
    float side = margin + 10 * u, bottom = (float) height - margin - 14 * u;
    float rest = f->rest, active = f->active;
    GuideSpec track = { 1, 2.0 * u }, knob = { 0, 2.0 * u }, ring = { 2, 2.0 * u };

    /* the left: the slider, and a knob where the steering is */
    int tw = (int) (156 * u), th = (int) (46 * u);
    g_autofree char *tkey = g_strdup_printf ("g1|%d", tw);
    Sprite *ts = sprite (hud, tkey, tw, th, draw_guide, &track);
    float tx = side + tw * 0.5f, ty = bottom - th * 0.5f;
    if (f->left.active) {
        tx = f->left.x0;
        ty = f->left.y0;
    }
    float la = f->left.active ? active : rest;
    quad (hud, ts, tx, ty, 0.0f, la);
    int ks = (int) (40 * u);
    g_autofree char *kkey = g_strdup_printf ("g0|%d", ks);
    Sprite *ksp = sprite (hud, kkey, ks, ks, draw_guide, &knob);
    quad (hud, ksp, tx + vr_clampf (f->steer, -1.0f, 1.0f) * (tw * 0.5f - th * 0.5f), ty, 0.0f, fminf (1.0f, la + 0.15f));

    /* the right: the pad, and the thumb on it */
    int rd = (int) (84 * u);
    g_autofree char *rkey = g_strdup_printf ("g2|%d", rd);
    Sprite *rs = sprite (hud, rkey, rd, rd, draw_guide, &ring);
    float rx = (float) width - side - rd * 0.5f, ry = bottom - rd * 0.5f;
    float ra = f->right.active ? active : rest;
    if (f->right.active) {
        rx = f->right.x0;
        ry = f->right.y0;
    }
    quad (hud, rs, rx, ry, 0.0f, ra);
    if (f->right.active) {
        float dx = f->right.x - f->right.x0, dy = f->right.y - f->right.y0, len = sqrtf (dx * dx + dy * dy);
        float most = rd * 0.32f;
        if (len > most) {
            dx *= most / len;
            dy *= most / len;
        }
        int ss = (int) (30 * u);
        g_autofree char *skey = g_strdup_printf ("g0|%d", ss);
        Sprite *sp = sprite (hud, skey, ss, ss, draw_guide, &knob);
        quad (hud, sp, rx + dx, ry + dy, 0.0f, fminf (1.0f, active + 0.15f));
    }
    /* the drops over the pad, at its home, and the words over them */
    float home_top = bottom - rd;
    *drops_right = (float) width - side;
    *drops_y = home_top - 12 * u - 20 * u;
    if (f->guide > 0.01f) {
        float a = f->guide;
        TextSpec steer = { _("Steer"), 13.0 * u, 600, VR_INK, 2 * u, false, 0 };
        Sprite *hs = text (hud, &steer);
        if (!f->left.active)
            quad (hud, hs, side + tw * 0.5f, bottom - th - hs->h * 0.5f - 4 * u, 0.0f, a);
        TextSpec how = { _("Flick up: boost\nHold: drift\nPull down: brake"), 12.0 * u, 600, VR_INK, 6 * u, true, 1.5 * u };
        Sprite *ws = text (hud, &how);
        quad (hud, ws, (float) width - side - ws->w * 0.5f, *drops_y - 20 * u - 8 * u - ws->h * 0.5f, 0.0f, a);
    }
}

/* with a pad, in the first races: its buttons for the race, along the bottom */
static void
pad_prompts (VrHud *hud, const VrHudFrame *f, float u, float margin, int width, int height)
{
    PromptsSpec p = { f->family, f->triggers, 26.0 * u, 2.0 * u, (float) width - 2 * margin - 40 * u };
    g_autofree char *key = g_strdup_printf ("pp|%d|%d|%d|%d", f->family, f->triggers, (int) p.size, (int) p.max_w);
    double w = 1, h = 1;
    if (!g_hash_table_contains (hud->sprites, key)) {
        cairo_surface_t *tmp = cairo_image_surface_create (CAIRO_FORMAT_ARGB32, 1, 1);
        cairo_t *cr = cairo_create (tmp);
        prompts_layout (NULL, cr, &p, &w, &h);
        cairo_destroy (cr);
        cairo_surface_destroy (tmp);
    }
    Sprite *s = sprite (hud, key, (int) ceil (w), (int) ceil (h), draw_prompts, &p);
    quad (hud, s, (float) width * 0.5f, (float) height - margin - s->h * 0.5f, 0.0f, f->guide);
}

void
vr_hud_draw (VrHud *hud, const VrHudFrame *f, int width, int height)
{
    hud->frame++;
    hud->width = width;
    hud->height = height;
    const VrRace *race = f->race;
    const VrMap *map = race->map;
    float short_dp = (float) MIN (width, height) / f->scale;
    /* larger on a larger screen, up to a tablet's; more again on a television, seen from the sofa */
    float u = f->scale * vr_clampf (short_dp / 400.0f, 1.0f, short_dp >= 900.0f ? 2.5f : 1.7f);
    /* on a television, as large for its height whatever its scale: seen from the sofa */
    if (f->tv > 0.5f)
        u = fmaxf (u, (float) MIN (width, height) / 430.0f);
    float margin = (f->tv > 0.5f ? 0.05f * (float) MIN (width, height) : 0.0f) + 14.0f * u;

    glDisable (GL_DEPTH_TEST);
    glDisable (GL_CULL_FACE);
    glEnable (GL_BLEND);
    glBlendFunc (GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glViewport (0, 0, width, height);

    hud->n_cards = 0;

    int k = f->focus;
    if (race->phase != VR_PHASE_COUNTDOWN || true) {
        /* the place, and the pins */
        char buf[128];
        int pins = map->n_pins - 1, done = MIN (race->next_pin[k] - 1, pins);
        g_snprintf (buf, sizeof buf, "<span size='160%%' weight='bold'>%s</span>  %s", ordinal (race->place[k]),
                    /* TRANSLATORS: the cars in the race */ _("of 6"));
        TextSpec place = { buf, 15.0 * u, 500, VR_INK, 10.0 * u, true, 2.0 * u };
        Sprite *s = text (hud, &place);
        float top = margin + f->top_inset;
        quad (hud, s, margin + s->w * 0.5f, top + s->h * 0.5f, 0.0f, 1.0f);
        card_at (hud, margin + s->w * 0.5f, top + s->h * 0.5f, s->w, s->h);
        float below = top + s->h + 4 * u;

        g_snprintf (buf, sizeof buf, _("Pin %d of %d"), MIN (done + 1, pins), pins);
        if (race->next_pin[k] >= map->n_pins)
            g_snprintf (buf, sizeof buf, "%s", _("Finished"));
        TextSpec pin = { buf, 14.0 * u, 500, VR_INK, 6.0 * u, true, 1.5 * u };
        Sprite *ps = text (hud, &pin);
        quad (hud, ps, margin + ps->w * 0.5f, below + ps->h * 0.5f, 0.0f, 1.0f);
        card_at (hud, margin + ps->w * 0.5f, below + ps->h * 0.5f, ps->w, ps->h);
        hud->badge[0] = margin;
        hud->badge[1] = top;
        hud->badge[2] = fmaxf (ps->w, s->w);
        hud->badge[3] = below + ps->h - top;

        /* the demo's tag: under the pin count, clear of the countdown */
        if (f->demo) {
            g_autofree char *esc = g_markup_escape_text (f->demo, -1);
            g_autofree char *markup = g_strdup_printf (
                "<span weight='900' size='130%%' foreground='#e4413a'>%s</span>\n%s",
                /* TRANSLATORS: the tag over the demo's race */ _("Demo"), esc);
            TextSpec tag = { markup, 12.0 * u, 500, VR_INK, 6.0 * u, true, 1.5 * u };
            Sprite *ts = text (hud, &tag);
            float ty = below + ps->h + 4 * u;
            quad (hud, ts, margin + ts->w * 0.5f, ty + ts->h * 0.5f, 0.0f, 1.0f);
            card_at (hud, margin + ts->w * 0.5f, ty + ts->h * 0.5f, ts->w, ts->h);
        }

        /* the clock */
        float t = race->finish_step[k] >= 0 ? (float) (race->finish_step[k] - VR_COUNTDOWN_STEPS) / VR_HZ
                                            : fmaxf (vr_race_time (race), 0.0f);
        int tenths = (int) (t * 10.0f);
        g_snprintf (buf, sizeof buf, "<span font_features='tnum'>%d:%02d.%d</span>", tenths / 600, tenths / 10 % 60,
                    tenths % 10);
        TextSpec clock = { buf, 20.0 * u, 700, VR_INK, 8.0 * u, true, 2.0 * u };
        Sprite *cs = text (hud, &clock);
        float cx = (float) width - margin - cs->w * 0.5f - (f->top_inset > 0 ? 0 : 0);
        float cy = margin + f->top_inset + cs->h * 0.5f;
        if (f->top_inset <= 0) {
            /* the pause button is at the top right: the clock goes in the middle */
            cx = (float) width * 0.5f;
            cy = margin + cs->h * 0.5f;
        }
        quad (hud, cs, cx, cy, 0.0f, 1.0f);
        card_at (hud, cx, cy, cs->w, cs->h);

    }

    /* the pins' numbers (and the arrow to the next, off the screen), drawn after the cards they keep off */
    pin_marks (hud, f, u, margin, width, height);

    /* the touch controls, and the pad's buttons, at the bottom */
    float drops_y = (float) height - margin - 20 * u, drops_right = (float) width - margin;
    if (f->touch)
        controls (hud, f, u, margin, width, height, &drops_right, &drops_y);
    else if (f->pad && f->guide > 0.01f)
        pad_prompts (hud, f, u, margin, width, height);

    /* the boost's drops: at the bottom right, or over the right thumb's pad */
    {
        float drops = race->drops[k];
        float dw = 30 * u, dh = 40 * u, gap = 8 * u;
        float x0 = drops_right - 3 * dw - 2 * gap, y = drops_y;
        for (int i = 0; i < VR_DROPS; i++) {
            float fill = vr_clampf (drops - (float) i, 0.0f, 1.0f);
            int q = (int) (fill * 12.0f + 0.5f);
            DropSpec d = { q / 12.0, 2.0 * u, q == 12 };
            g_autofree char *key = g_strdup_printf ("d|%d|%d", q, (int) dw);
            Sprite *s = sprite (hud, key, (int) dw, (int) dh, draw_drop, &d);
            quad (hud, s, x0 + dw * 0.5f + (float) i * (dw + gap), y, 0.0f, 1.0f);
        }
    }

    /* the countdown, and the go */
    float t = vr_race_time (race);
    if (race->phase == VR_PHASE_COUNTDOWN || (t >= 0.0f && t < 0.8f && race->phase == VR_PHASE_RACE)) {
        char buf[64];
        float scale_in = 1.0f;
        if (t < 0.0f) {
            int n = (int) ceilf (-t);
            g_snprintf (buf, sizeof buf, "%d", MAX (n, 1));
            float frac = -t - floorf (-t);
            scale_in = 0.85f + 0.15f * frac;
        } else {
            g_snprintf (buf, sizeof buf, "%s", _("Go!"));
        }
        TextSpec cd = { buf, 60.0 * u, 900, t < 0.0f ? VR_INK : VR_PIN_NEXT, 16.0 * u, true, 3.0 * u, true };
        Sprite *s = text (hud, &cd);
        quad (hud, s, (float) width * 0.5f, (float) height * 0.4f, 0.0f, t >= 0.0f ? 1.0f - t / 0.8f : 1.0f);
        (void) scale_in;
    }
    /* finished: the place, big, until the results */
    if (race->finish_step[k] >= 0 && race->phase == VR_PHASE_RACE) {
        char buf[128];
        g_snprintf (buf, sizeof buf, "<span size='70%%'>%s</span>\n%s", _("Finished"), ordinal (race->place[k]));
        TextSpec fin = { buf, 40.0 * u, 800, VR_INK, 16.0 * u, true, 3.0 * u };
        Sprite *s = text (hud, &fin);
        quad (hud, s, (float) width * 0.5f, (float) height * 0.38f, 0.0f, 1.0f);
    }
    flush (hud);
    glDisable (GL_BLEND);
    glBindVertexArray (0);
    g_hash_table_foreach_remove (hud->sprites, stale, &hud->frame);
}

bool
vr_hud_on_badge (VrHud *hud, float x, float y)
{
    float pad = 12.0f;
    return hud && hud->badge[2] > 0.0f && x >= hud->badge[0] - pad && x <= hud->badge[0] + hud->badge[2] + pad
           && y >= hud->badge[1] - pad && y <= hud->badge[1] + hud->badge[3] + pad;
}
