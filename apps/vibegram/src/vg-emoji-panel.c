/* vg-emoji-panel: Telegram's emoji keyboard (EmojiView, 13.4.6), the emoji page of it: VibeGram has no sticker or
 * GIF pages, so the bottom bar is EmojiView's one for emoji alone (its !needSearch branch: the backspace in a circle
 * at the bottom right).
 *
 * EmojiTabsStrip at the top, 36 dp: the recents' tab and the 8 categories' (msg_emoji_*), 30 dp squares spread
 * evenly between 11 dp margins, the selected one on a 30 dp round rectangle (r 8) of chat_emojiPanelIcon at 18 %
 * that slides to the next one in 350 ms (EASE_OUT_QUINT), widening by up to 30 % halfway. Under it, once the grid
 * is scrolled, chat_emojiPanelShadowLine.
 *
 * The grid: as many columns as 45 dp go into the width, square cells between 5 dp paddings, the emoji drawn 34 dp
 * across (Emoji.bigImgSize) and shrunk to 80 % while pressed; the recents first, without a header (most used first,
 * at most 48, Telegram's 34 defaults before any are picked, sorted again only as the panel opens so the rows do not
 * move under the finger), then each category under its 27 dp StickerSetNameCell (15 sp Medium,
 * chat_emojiPanelStickerSetName, 15 dp in, 5 dp down) and 44 dp of space at the end for the backspace.
 *
 * The backspace (smiles_tab_clear, chat_emojiPanelBackspace) deletes once when tapped; held, after 350 ms and then
 * every 250, 150, 50, 50 ... ms (postBackspaceRunnable).
 *
 * The emoji are Unicode's (data/emoji.txt, made by tg/tools/gen-emoji.py) in the system's colour emoji font:
 * Telegram's own emoji images are not used. Their skin-tone variants (Telegram's long press) are not offered. */
#include "vg-emoji-panel.h"

#include "spongy-gtk.h"
#include "tg/vg-tg-icon.h"
#include "tg/vg-tg-motion.h"
#include "tg/vg-tg-theme.h"
#include "vg-app.h"
#include "vg-draw.h"

#include <glib/gi18n.h>
#include <math.h>

#define STRIP_H     36    /* emojiTabs */
#define TAB         30    /* a tab's square */
#define STRIP_PAD   11    /* 5 + 6 */
#define TAB_RADIUS  8
#define GRID_PAD    5     /* emojiGridView's padding, left and right */
#define GRID_FOOT   44    /* and at the bottom */
#define CELL_MIN    45    /* columns: width / 45 dp */
#define HEADER_H    27    /* StickerSetNameCell */
#define HEADER_X    15    /* the grid's padding, the decoration's 5, the cell's own 5 */
#define HEADER_Y    5
#define EMOJI_PX    27    /* the font size at which Noto Color Emoji draws 34 dp across (Emoji.bigImgSize) */
#define RECENT_MAX  48    /* MAX_RECENT_EMOJI_COUNT */
#define BACK_BOX    48
#define BACK_RIGHT  56    /* the backspace's container: 56 wide, 2 from the edge, the button 2 into it */
#define DEFAULT_H   200   /* kbd_height before the keyboard was measured */
#define KEYBOARD_MIN 100  /* less than this is the window resized, not a keyboard */
#define SELECT_MS   350
#define PRESS_MS    100
#define UNPRESS_MS  150
#define N_CATS      8
#define N_TABS      (N_CATS + 1)

/* ---- the emoji ---- */

typedef struct {
  char  **emoji;
  guint   n;
} Category;

static Category cats[N_CATS];

static void
load_emoji (void)
{
  static gboolean loaded;
  g_autoptr (GBytes) bytes = NULL;
  g_autofree char *text = NULL;
  g_auto (GStrv) lines = NULL;
  gsize len;
  int k = 0;

  if (loaded)
    return;
  loaded = TRUE;
  bytes = g_resources_lookup_data ("/vibeos/VibeGram/emoji.txt", 0, NULL);
  if (!bytes)
    {
      g_warning ("vg-emoji-panel: no emoji list in the resources");
      return;
    }
  text = g_strndup (g_bytes_get_data (bytes, &len), g_bytes_get_size (bytes));
  lines = g_strsplit (text, "\n", -1);
  for (char **l = lines; *l && k < N_CATS; l++)
    {
      if (**l == '#' || !**l)
        continue;
      cats[k].emoji = g_strsplit (*l, " ", -1);
      cats[k].n = g_strv_length (cats[k].emoji);
      k++;
    }
}

/* Emoji.java's emojiUseHistory: the emoji and how often each was picked */
typedef struct {
  char  *emoji;
  guint  count;
} Recent;

static GArray *recents;

static const char *const default_recent[] = {
  "\U0001F602", "\U0001F618", "❤️", "\U0001F60D", "\U0001F60A", "\U0001F601", "\U0001F44D", "☺️",
  "\U0001F614", "\U0001F604", "\U0001F62D", "\U0001F48B", "\U0001F612", "\U0001F633", "\U0001F61C", "\U0001F648",
  "\U0001F609", "\U0001F603", "\U0001F622", "\U0001F61D", "\U0001F631", "\U0001F621", "\U0001F60F", "\U0001F61E",
  "\U0001F605", "\U0001F61A", "\U0001F64A", "\U0001F60C", "\U0001F600", "\U0001F60B", "\U0001F606", "\U0001F44C",
  "\U0001F610", "\U0001F615",
};

static void
recent_clear (gpointer data)
{
  g_free (((Recent *) data)->emoji);
}

static void
load_recents (void)
{
  g_autoptr (GVariant) saved = NULL;
  GVariantIter iter;
  const char *emoji;
  guint32 count;

  if (recents)
    return;
  recents = g_array_new (FALSE, FALSE, sizeof (Recent));
  g_array_set_clear_func (recents, recent_clear);
  if (vg_app () && vg_app ()->settings)
    saved = g_settings_get_value (vg_app ()->settings, "recent-emoji");
  if (saved)
    {
      g_variant_iter_init (&iter, saved);
      while (recents->len < RECENT_MAX && g_variant_iter_next (&iter, "(&su)", &emoji, &count))
        g_array_append_val (recents, ((Recent) { g_strdup (emoji), count }));
    }
  if (recents->len == 0)
    for (guint i = 0; i < G_N_ELEMENTS (default_recent); i++)
      g_array_append_val (recents, ((Recent) { g_strdup (default_recent[i]), G_N_ELEMENTS (default_recent) - i }));
}

static void
save_recents (void)
{
  GVariantBuilder b;

  if (!vg_app () || !vg_app ()->settings)
    return;
  g_variant_builder_init (&b, G_VARIANT_TYPE ("a(su)"));
  for (guint i = 0; i < recents->len; i++)
    {
      Recent *r = &g_array_index (recents, Recent, i);

      g_variant_builder_add (&b, "(su)", r->emoji, r->count);
    }
  g_settings_set_value (vg_app ()->settings, "recent-emoji", g_variant_builder_end (&b));
}

/* sortEmoji: most used first (ties kept in their order) */
static void
sort_recents (void)
{
  for (guint i = 1; i < recents->len; i++)
    for (guint j = i; j > 0; j--)
      {
        Recent *a = &g_array_index (recents, Recent, j - 1), *b = &g_array_index (recents, Recent, j), t;

        if (a->count >= b->count)
          break;
        t = *a;
        *a = *b;
        *b = t;
      }
}

/* addRecentEmoji: one more use; a new one, with the list full, takes the last one's place */
static void
add_recent (const char *emoji)
{
  Recent *found = NULL;

  for (guint i = 0; i < recents->len && !found; i++)
    if (g_str_equal (g_array_index (recents, Recent, i).emoji, emoji))
      found = &g_array_index (recents, Recent, i);
  if (!found && recents->len >= RECENT_MAX)
    {
      found = &g_array_index (recents, Recent, recents->len - 1);
      g_free (found->emoji);
      *found = (Recent) { g_strdup (emoji), 0 };
    }
  else if (!found)
    {
      g_array_append_val (recents, ((Recent) { g_strdup (emoji), 0 }));
      found = &g_array_index (recents, Recent, recents->len - 1);
    }
  found->count++;
  save_recents ();
}

/* ---- the keyboard's height ---- */

static int watched_w, watched_max_h, keyboard_h = DEFAULT_H;

static void
on_surface_layout (GdkSurface *surface, int width, int height, gpointer data)
{
  if (width != watched_w)
    {
      watched_w = width;
      watched_max_h = height;
    }
  else
    watched_max_h = MAX (watched_max_h, height);
}

void
vg_emoji_panel_watch (GtkWidget *widget)
{
  GtkNative *native = gtk_widget_get_native (widget);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;

  if (!surface || g_object_get_data (G_OBJECT (surface), "vg-emoji-watched"))
    return;
  g_object_set_data (G_OBJECT (surface), "vg-emoji-watched", GINT_TO_POINTER (1));
  g_signal_connect (surface, "layout", G_CALLBACK (on_surface_layout), NULL);
  on_surface_layout (surface, gdk_surface_get_width (surface), gdk_surface_get_height (surface), NULL);
}

/* ---- the grid ---- */

typedef struct {
  int    section;    /* 0 the recents, 1..8 the categories */
  int    first;      /* an emoji row: its first emoji's index in the section; -1 a header */
  int    count;
  double y, h;
} Row;

#define VG_TYPE_EMOJI_GRID (vg_emoji_grid_get_type ())
G_DECLARE_FINAL_TYPE (VgEmojiGrid, vg_emoji_grid, VG, EMOJI_GRID, GtkWidget)

struct _VgEmojiGrid
{
  GtkWidget      parent_instance;
  VgEmojiPanel  *panel;          /* not a reference: the panel owns the grid */
  GArray        *rows;
  int            rows_w;         /* the width the rows are for */
  double         cell;
  int            span;
  double         height;
  double         section_y[N_TABS];
  GPtrArray     *recent;         /* the recents as last laid out: a pick while open does not move the rows */
  GHashTable    *layouts;        /* emoji → PangoLayout */
  PangoLayout   *header;
  GtkAdjustment *adj;
  int            pressed;        /* the pressed emoji's index over all sections, -1 none */
  double         press;
  VgTgAnim      *press_anim;
};

G_DEFINE_FINAL_TYPE (VgEmojiGrid, vg_emoji_grid, GTK_TYPE_WIDGET)

static guint
section_n (VgEmojiGrid *self, int section)
{
  return section == 0 ? self->recent->len : cats[section - 1].n;
}

static const char *
section_emoji (VgEmojiGrid *self, int section, int i)
{
  return section == 0 ? g_ptr_array_index (self->recent, i) : cats[section - 1].emoji[i];
}

static const char *const titles[N_CATS] = {
  N_("Smileys and people"), N_("Animals and nature"), N_("Food and drink"), N_("Activity"),
  N_("Travel and places"), N_("Objects"), N_("Symbols"), N_("Flags"),
};

static void
grid_lay_out (VgEmojiGrid *self, int width)
{
  double y = 0;

  if (width == self->rows_w && self->rows->len)
    return;
  self->rows_w = width;
  g_array_set_size (self->rows, 0);
  g_ptr_array_set_size (self->recent, 0);
  for (guint i = 0; i < recents->len; i++)
    g_ptr_array_add (self->recent, g_strdup (g_array_index (recents, Recent, i).emoji));
  self->span = MAX (1, width / CELL_MIN);
  self->cell = MAX (1.0, (width - 2.0 * GRID_PAD) / self->span);
  for (int s = 0; s < N_TABS; s++)
    {
      guint n = section_n (self, s);

      self->section_y[s] = y;
      if (s > 0)
        {
          g_array_append_val (self->rows, ((Row) { s, -1, 0, y, HEADER_H }));
          y += HEADER_H;
        }
      for (guint i = 0; i < n; i += self->span)
        {
          g_array_append_val (self->rows, ((Row) { s, (int) i, (int) MIN ((guint) self->span, n - i), y,
                                                   self->cell }));
          y += self->cell;
        }
    }
  self->height = y + GRID_FOOT;
}

/* the grid's height at `width`, without laying it out (a measure for another width must not change the rows) */
static double
grid_height_for (VgEmojiGrid *self, int width)
{
  int span = MAX (1, width / CELL_MIN);
  double cell = MAX (1.0, (width - 2.0 * GRID_PAD) / span), y = 0;

  for (int s = 0; s < N_TABS; s++)
    {
      guint n = s == 0 ? (self->rows_w ? self->recent->len : recents->len) : cats[s - 1].n;

      if (s > 0)
        y += HEADER_H;
      y += ((n + span - 1) / span) * cell;
    }
  return y + GRID_FOOT;
}

/* the recents changed (sorted, one added): laid out again */
static void
grid_refresh (VgEmojiGrid *self)
{
  self->rows_w = 0;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
vg_emoji_grid_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                       int *min_base, int *nat_base)
{
  VgEmojiGrid *self = VG_EMOJI_GRID (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *min = 0;
      *nat = CELL_MIN * 8;
      return;
    }
  *min = *nat = (int) ceil (grid_height_for (self, for_size > 0 ? for_size : CELL_MIN * 8));
}

static void
vg_emoji_grid_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  grid_lay_out (VG_EMOJI_GRID (widget), width);
}

static PangoLayout *
emoji_layout (VgEmojiGrid *self, const char *emoji)
{
  PangoLayout *layout = g_hash_table_lookup (self->layouts, emoji);

  if (!layout)
    {
      PangoFontDescription *font = pango_font_description_from_string ("Noto Color Emoji");

      pango_font_description_set_absolute_size (font, EMOJI_PX * PANGO_SCALE);
      layout = gtk_widget_create_pango_layout (GTK_WIDGET (self), emoji);
      pango_layout_set_font_description (layout, font);
      pango_font_description_free (font);
      g_hash_table_insert (self->layouts, g_strdup (emoji), layout);
    }
  return layout;
}

/* the index of the emoji at (x, y) over all the sections (the recents first), -1 none */
static int
grid_hit (VgEmojiGrid *self, double x, double y, int *section_out, int *in_section)
{
  int base = 0;

  for (guint i = 0; i < self->rows->len; i++)
    {
      Row *r = &g_array_index (self->rows, Row, i);
      int col;

      if (y < r->y || y >= r->y + r->h)
        continue;
      if (r->first < 0)
        return -1;
      col = (int) floor ((x - GRID_PAD) / self->cell);
      if (col < 0 || col >= r->count)
        return -1;
      for (int s = 0; s < r->section; s++)
        base += (int) section_n (self, s);
      if (section_out)
        *section_out = r->section;
      if (in_section)
        *in_section = r->first + col;
      return base + r->first + col;
    }
  return -1;
}

static void
vg_emoji_grid_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgEmojiGrid *self = VG_EMOJI_GRID (widget);
  double top = self->adj ? gtk_adjustment_get_value (self->adj) : 0;
  double bottom = top + (self->adj ? gtk_adjustment_get_page_size (self->adj) : gtk_widget_get_height (widget));
  GdkRGBA name = vg_tg_color (VG_TG_CHAT_EMOJI_PANEL_STICKER_SET_NAME);
  /* a glyph with no colour of its own (no colour emoji font): the text's */
  GdkRGBA ink_color = vg_tg_color (VG_TG_WINDOW_BACKGROUND_WHITE_BLACK_TEXT);
  int base = 0, section = 0;

  grid_lay_out (self, gtk_widget_get_width (widget));
  if (!self->header)
    self->header = vg_draw_layout (widget, 15, 500);
  /* a little past the view each way: the stretch at the ends shows more */
  top -= 100;
  bottom += 100;
  for (guint i = 0; i < self->rows->len; i++)
    {
      Row *r = &g_array_index (self->rows, Row, i);

      while (section < r->section)
        base += (int) section_n (self, section++);
      if (r->y + r->h < top)
        continue;
      if (r->y > bottom)
        break;
      if (r->first < 0)
        {
          pango_layout_set_text (self->header, _(titles[r->section - 1]), -1);
          vg_draw_text (snapshot, self->header, HEADER_X, r->y + HEADER_Y, &name);
          continue;
        }
      for (int j = 0; j < r->count; j++)
        {
          PangoLayout *layout = emoji_layout (self, section_emoji (self, r->section, r->first + j));
          PangoRectangle ink, logical;
          double cx = GRID_PAD + (j + 0.5) * self->cell, cy = r->y + r->h / 2;
          gboolean pressed = base + r->first + j == self->pressed && self->press > 0;

          pango_layout_get_pixel_extents (layout, &ink, &logical);
          gtk_snapshot_save (snapshot);
          gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (cx, cy));
          if (pressed)
            {
              double s = 0.8 + 0.2 * (1 - self->press);

              gtk_snapshot_scale (snapshot, s, s);
            }
          gtk_snapshot_translate (snapshot, &GRAPHENE_POINT_INIT (-logical.width / 2.0, -logical.height / 2.0));
          gtk_snapshot_append_layout (snapshot, layout, &ink_color);
          gtk_snapshot_restore (snapshot);
        }
    }
}

static void
on_press_anim (VgTgAnim *anim, double value, gpointer data)
{
  VgEmojiGrid *self = data;

  self->press = value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
unpress (VgEmojiGrid *self)
{
  if (self->pressed < 0)
    return;
  vg_tg_anim_start (self->press_anim, self->press, 0, UNPRESS_MS, 0, VG_TG_DEFAULT);
}

static void emoji_picked (VgEmojiPanel *self, const char *emoji);

static void grid_touched (VgEmojiPanel *self);

static void
on_grid_pressed (GtkGestureClick *click, int n, double x, double y, VgEmojiGrid *self)
{
  grid_touched (self->panel);
  self->pressed = grid_hit (self, x, y, NULL, NULL);
  if (self->pressed >= 0)
    vg_tg_anim_start (self->press_anim, self->press, 1, PRESS_MS, 0, VG_TG_LINEAR);
}

static void
on_grid_released (GtkGestureClick *click, int n, double x, double y, VgEmojiGrid *self)
{
  int section = 0, i = 0;
  int hit = grid_hit (self, x, y, &section, &i);

  unpress (self);
  if (hit >= 0 && hit == self->pressed)
    {
      g_autofree char *emoji = g_strdup (section_emoji (self, section, i));

      emoji_picked (self->panel, emoji);
    }
}

static void
on_grid_stopped (GtkGesture *gesture, VgEmojiGrid *self)
{
  unpress (self);
}

static void
on_grid_cancel (GtkGesture *gesture, GdkEventSequence *sequence, VgEmojiGrid *self)
{
  unpress (self);
}

static void
vg_emoji_grid_dispose (GObject *object)
{
  VgEmojiGrid *self = VG_EMOJI_GRID (object);

  g_clear_pointer (&self->press_anim, vg_tg_anim_free);
  g_clear_pointer (&self->layouts, g_hash_table_unref);
  g_clear_object (&self->header);
  g_clear_pointer (&self->rows, g_array_unref);
  g_clear_pointer (&self->recent, g_ptr_array_unref);
  G_OBJECT_CLASS (vg_emoji_grid_parent_class)->dispose (object);
}

static void
vg_emoji_grid_class_init (VgEmojiGridClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_emoji_grid_dispose;
  widget_class->measure = vg_emoji_grid_measure;
  widget_class->size_allocate = vg_emoji_grid_size_allocate;
  widget_class->snapshot = vg_emoji_grid_snapshot;
}

static void
vg_emoji_grid_init (VgEmojiGrid *self)
{
  GtkGesture *click = gtk_gesture_click_new ();

  self->rows = g_array_new (FALSE, FALSE, sizeof (Row));
  self->recent = g_ptr_array_new_with_free_func (g_free);
  self->layouts = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, g_object_unref);
  self->pressed = -1;
  self->press_anim = vg_tg_anim_new (GTK_WIDGET (self), on_press_anim, self);
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (click), 0);
  g_signal_connect (click, "pressed", G_CALLBACK (on_grid_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_grid_released), self);
  g_signal_connect (click, "stopped", G_CALLBACK (on_grid_stopped), self);
  g_signal_connect (click, "cancel", G_CALLBACK (on_grid_cancel), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (click));
}

/* ---- the panel ---- */

struct _VgEmojiPanel
{
  GtkWidget    parent_instance;
  GtkWidget   *scroll;
  VgEmojiGrid *grid;
  GtkWidget   *back;
  int          height;           /* dp, as opened */
  gboolean     open;
  double       tab;              /* the selector's place: 0..8, between two while it slides */
  double       tab_from;
  int          tab_to;
  double       slide;            /* how far the slide is, 0..1 (its middle widens the selector) */
  VgTgAnim    *tab_anim;
  VgTgAnim    *scroll_anim;      /* a tab tapped: the grid to its section */
  int          scrolling_to;     /* that tab, -1 none */
  guint        repeat_id;        /* the backspace held */
  guint        repeat_ms;
  gboolean     repeated;
};

G_DEFINE_FINAL_TYPE (VgEmojiPanel, vg_emoji_panel, GTK_TYPE_WIDGET)

enum { SIG_PICKED, SIG_BACKSPACE, SIG_CLOSED, N_SIGNALS };
static guint signals[N_SIGNALS];

static VgEmojiPanel *open_panel;

static const char *const tab_icons[N_TABS] = {
  "msg_emoji_recent", "msg_emoji_smiles", "msg_emoji_cat", "msg_emoji_food", "msg_emoji_activities",
  "msg_emoji_travel", "msg_emoji_objects", "msg_emoji_other", "msg_emoji_flags",
};

static void
emoji_picked (VgEmojiPanel *self, const char *emoji)
{
  add_recent (emoji);
  g_signal_emit (self, signals[SIG_PICKED], 0, emoji);
}

static double
tab_x (VgEmojiPanel *self, int i)
{
  int w = gtk_widget_get_width (GTK_WIDGET (self));
  double margin = (w - 2.0 * STRIP_PAD - N_TABS * TAB) / (N_TABS - 1);

  return STRIP_PAD + i * (TAB + margin);
}

static void
on_tab_anim (VgTgAnim *anim, double value, gpointer data)
{
  VgEmojiPanel *self = data;

  self->slide = value;
  self->tab = self->tab_from + (self->tab_to - self->tab_from) * value;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
slide_to (VgEmojiPanel *self, int tab)
{
  if (tab == self->tab_to && (vg_tg_anim_is_running (self->tab_anim) || self->tab == tab))
    return;
  self->tab_from = self->tab;
  self->tab_to = tab;
  vg_tg_anim_start (self->tab_anim, 0, 1, SELECT_MS, 0, VG_TG_EASE_OUT_QUINT);
}

/* the section at the top of the grid: its tab */
static int
tab_at_top (VgEmojiPanel *self)
{
  GtkAdjustment *adj = self->grid->adj;
  double v = adj ? gtk_adjustment_get_value (adj) : 0;
  int tab = 0;

  /* at the very end the last section is the one seen, however short */
  if (adj && v >= gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj) - 1 && v > 0)
    return N_TABS - 1;
  for (int s = 0; s < N_TABS; s++)
    if (self->grid->section_y[s] <= v + 1)
      tab = s;
  return tab;
}

static void
on_grid_scrolled (GtkAdjustment *adj, VgEmojiPanel *self)
{
  if (self->scrolling_to < 0)
    slide_to (self, tab_at_top (self));
  gtk_widget_queue_draw (GTK_WIDGET (self));
  gtk_widget_queue_draw (GTK_WIDGET (self->grid));
}

/* a finger on the grid: a tab's scroll gives way to it */
static void
grid_touched (VgEmojiPanel *self)
{
  if (self->scrolling_to < 0)
    return;
  vg_tg_anim_stop (self->scroll_anim);
  self->scrolling_to = -1;
}

static void
on_scroll_anim (VgTgAnim *anim, double value, gpointer data)
{
  VgEmojiPanel *self = data;

  spongy_scroll_view_scroll_to (SPONGY_SCROLL_VIEW (self->scroll), value);
  if (!vg_tg_anim_is_running (anim) || value == vg_tg_anim_get_to (anim))
    self->scrolling_to = -1;
}

void
vg_emoji_panel_select (VgEmojiPanel *self, int tab)
{
  GtkAdjustment *adj = self->grid->adj;
  double to, max;

  g_return_if_fail (VG_IS_EMOJI_PANEL (self));
  if (tab < 0 || tab >= N_TABS || !adj)
    return;
  grid_lay_out (self->grid, MAX (1, gtk_widget_get_width (GTK_WIDGET (self->grid))));
  max = MAX (0, gtk_adjustment_get_upper (adj) - gtk_adjustment_get_page_size (adj));
  to = MIN (self->grid->section_y[tab], max);
  self->scrolling_to = tab;
  slide_to (self, tab);
  vg_tg_anim_start (self->scroll_anim, gtk_adjustment_get_value (adj), to, SELECT_MS, 0, VG_TG_EASE_OUT_QUINT);
}

int
vg_emoji_panel_get_tab (VgEmojiPanel *self)
{
  g_return_val_if_fail (VG_IS_EMOJI_PANEL (self), 0);
  return self->tab_to;
}

static void
on_strip_released (GtkGestureClick *click, int n, double x, double y, VgEmojiPanel *self)
{
  if (y >= STRIP_H)
    return;
  for (int i = 0; i < N_TABS; i++)
    {
      double tx = tab_x (self, i);

      if (x >= tx - 4 && x < tx + TAB + 4)
        {
          vg_emoji_panel_select (self, i);
          return;
        }
    }
}

/* ---- the backspace ---- */

static gboolean
on_repeat (gpointer data)
{
  VgEmojiPanel *self = data;

  self->repeat_id = 0;
  self->repeated = TRUE;
  g_signal_emit (self, signals[SIG_BACKSPACE], 0);
  self->repeat_ms = MAX (50, self->repeat_ms - 100);
  self->repeat_id = g_timeout_add (self->repeat_ms, on_repeat, self);
  return G_SOURCE_REMOVE;
}

static void
on_back_pressed (GtkGestureClick *click, int n, double x, double y, VgEmojiPanel *self)
{
  g_clear_handle_id (&self->repeat_id, g_source_remove);
  self->repeated = FALSE;
  self->repeat_ms = 350;
  self->repeat_id = g_timeout_add (self->repeat_ms, on_repeat, self);
}

static void
on_back_released (GtkGestureClick *click, int n, double x, double y, VgEmojiPanel *self)
{
  g_clear_handle_id (&self->repeat_id, g_source_remove);
  if (!self->repeated)
    g_signal_emit (self, signals[SIG_BACKSPACE], 0);
  self->repeated = TRUE;
}

static void
on_back_stopped (GtkGesture *gesture, VgEmojiPanel *self)
{
  g_clear_handle_id (&self->repeat_id, g_source_remove);
}

/* ---- the panel's widget ---- */

static void
vg_emoji_panel_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                        int *min_base, int *nat_base)
{
  VgEmojiPanel *self = VG_EMOJI_PANEL (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *min = 0;
      *nat = CELL_MIN * 8;
    }
  else
    *min = *nat = self->height;
}

static void
vg_emoji_panel_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgEmojiPanel *self = VG_EMOJI_PANEL (widget);
  int bw, bh, min;

  gtk_widget_allocate (self->scroll, width, MAX (0, height - STRIP_H), -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, STRIP_H)));
  gtk_widget_measure (self->back, GTK_ORIENTATION_HORIZONTAL, -1, &min, &bw, NULL, NULL);
  gtk_widget_measure (self->back, GTK_ORIENTATION_VERTICAL, -1, &min, &bh, NULL, NULL);
  bw = MAX (bw, BACK_BOX);
  bh = MAX (bh, BACK_BOX);
  gtk_widget_allocate (self->back, bw, bh, -1,
                       gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (width - BACK_RIGHT, height - bh)));
}

static void
vg_emoji_panel_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgEmojiPanel *self = VG_EMOJI_PANEL (widget);
  int w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  GdkRGBA bg = vg_tg_color (VG_TG_CHAT_EMOJI_PANEL_BACKGROUND), icon = vg_tg_color (VG_TG_CHAT_EMOJI_PANEL_ICON);
  GdkRGBA selected = vg_tg_color (VG_TG_CHAT_EMOJI_PANEL_ICON_SELECTED), selector = icon, line;
  GtkAdjustment *adj = self->grid->adj;
  int lo = (int) floor (self->tab), hi = MIN (N_TABS - 1, lo + 1);
  double t = self->tab - lo, mid = 4 * self->slide * (1 - self->slide);
  double x = tab_x (self, lo) + (tab_x (self, hi) - tab_x (self, lo)) * t, y = (STRIP_H - TAB) / 2.0;
  double hw = TAB / 2.0 * (1 + mid * 0.3), hh = TAB / 2.0 * (1 - mid * 0.05);
  double scrolled = adj ? CLAMP (gtk_adjustment_get_value (adj) / 8.0, 0, 1) : 0;

  gtk_snapshot_append_color (snapshot, &bg, &GRAPHENE_RECT_INIT (0, 0, w, h));
  gtk_widget_snapshot_child (widget, self->scroll, snapshot);
  /* the strip over the grid */
  gtk_snapshot_append_color (snapshot, &bg, &GRAPHENE_RECT_INIT (0, 0, w, STRIP_H));
  selector.alpha *= 0.18f;
  vg_draw_rect (snapshot, x + TAB / 2.0 - hw, y + TAB / 2.0 - hh, 2 * hw, 2 * hh, TAB_RADIUS, &selector);
  for (int i = 0; i < N_TABS; i++)
    {
      double on = CLAMP (1 - fabs (self->tab - i), 0, 1);
      GdkRGBA c = {
        icon.red + (selected.red - icon.red) * on, icon.green + (selected.green - icon.green) * on,
        icon.blue + (selected.blue - icon.blue) * on, icon.alpha + (selected.alpha - icon.alpha) * on,
      };

      vg_tg_icon_snapshot (snapshot, widget, tab_icons[i], tab_x (self, i), y, TAB, &c);
    }
  if (scrolled > 0)
    {
      line = vg_tg_color (VG_TG_CHAT_EMOJI_PANEL_SHADOW_LINE);
      line.alpha *= scrolled;
      gtk_snapshot_append_color (snapshot, &line,
                                 &GRAPHENE_RECT_INIT (0, STRIP_H, w, 1.0 / MAX (1, gtk_widget_get_scale_factor (widget))));
    }
  gtk_widget_snapshot_child (widget, self->back, snapshot);
}

static void
vg_emoji_panel_dispose (GObject *object)
{
  VgEmojiPanel *self = VG_EMOJI_PANEL (object);

  if (open_panel == self)
    open_panel = NULL;
  g_clear_handle_id (&self->repeat_id, g_source_remove);
  g_clear_pointer (&self->tab_anim, vg_tg_anim_free);
  g_clear_pointer (&self->scroll_anim, vg_tg_anim_free);
  g_clear_pointer (&self->scroll, gtk_widget_unparent);
  g_clear_pointer (&self->back, gtk_widget_unparent);
  G_OBJECT_CLASS (vg_emoji_panel_parent_class)->dispose (object);
}

static void
vg_emoji_panel_class_init (VgEmojiPanelClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = vg_emoji_panel_dispose;
  widget_class->measure = vg_emoji_panel_measure;
  widget_class->size_allocate = vg_emoji_panel_size_allocate;
  widget_class->snapshot = vg_emoji_panel_snapshot;
  gtk_widget_class_set_css_name (widget_class, "vg-emoji-panel");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_GROUP);
  signals[SIG_PICKED] = g_signal_new ("picked", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIG_BACKSPACE] = g_signal_new ("backspace", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                         NULL, G_TYPE_NONE, 0);
  signals[SIG_CLOSED] = g_signal_new ("closed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                      G_TYPE_NONE, 0);
}

static void
vg_emoji_panel_init (VgEmojiPanel *self)
{
  GtkGesture *strip = gtk_gesture_click_new (), *back = gtk_gesture_click_new ();
  GtkWidget *icon;

  load_emoji ();
  load_recents ();
  sort_recents ();
  self->height = DEFAULT_H;
  self->scrolling_to = -1;
  self->tab_anim = vg_tg_anim_new (GTK_WIDGET (self), on_tab_anim, self);
  self->scroll_anim = vg_tg_anim_new (GTK_WIDGET (self), on_scroll_anim, self);
  self->grid = g_object_new (VG_TYPE_EMOJI_GRID, NULL);
  self->grid->panel = self;
  self->scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroll), GTK_WIDGET (self->grid));
  gtk_widget_set_parent (self->scroll, GTK_WIDGET (self));
  self->grid->adj = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroll));
  g_signal_connect_object (self->grid->adj, "value-changed", G_CALLBACK (on_grid_scrolled), self, 0);

  icon = vg_tg_icon_image ("smiles_tab_clear", 0);
  self->back = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class (self->back, "vg-emoji-backspace");
  gtk_widget_set_hexpand (icon, TRUE);
  gtk_widget_set_halign (icon, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (icon, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (self->back), icon);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->back), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Backspace"), -1);
  gtk_widget_set_parent (self->back, GTK_WIDGET (self));
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (back), 0);
  g_signal_connect (back, "pressed", G_CALLBACK (on_back_pressed), self);
  g_signal_connect (back, "released", G_CALLBACK (on_back_released), self);
  g_signal_connect (back, "stopped", G_CALLBACK (on_back_stopped), self);
  gtk_widget_add_controller (self->back, GTK_EVENT_CONTROLLER (back));

  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (strip), 0);
  g_signal_connect (strip, "released", G_CALLBACK (on_strip_released), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (strip));
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  gtk_widget_set_visible (GTK_WIDGET (self), FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Emoji"), -1);
}

GtkWidget *
vg_emoji_panel_new (void)
{
  return g_object_new (VG_TYPE_EMOJI_PANEL, NULL);
}

void
vg_emoji_panel_open (VgEmojiPanel *self, gboolean keyboard_up)
{
  GtkNative *native;
  GdkSurface *surface;

  g_return_if_fail (VG_IS_EMOJI_PANEL (self));
  native = gtk_widget_get_native (GTK_WIDGET (self));
  surface = native ? gtk_native_get_surface (native) : NULL;
  /* the keyboard is up: the window is shorter than it was at this width by its height */
  if (keyboard_up && surface && gdk_surface_get_width (surface) == watched_w)
    {
      int shrunk = watched_max_h - gdk_surface_get_height (surface);

      if (shrunk >= KEYBOARD_MIN && shrunk <= watched_max_h * 6 / 10)
        keyboard_h = shrunk;
    }
  self->height = keyboard_h;
  if (open_panel && open_panel != self)
    vg_emoji_panel_close (open_panel);
  open_panel = self;
  if (!self->open)
    {
      /* sortEmoji as it shows: the picks since are in their places now */
      sort_recents ();
      grid_refresh (self->grid);
    }
  self->open = TRUE;
  gtk_widget_set_visible (GTK_WIDGET (self), TRUE);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
vg_emoji_panel_close (VgEmojiPanel *self)
{
  g_return_if_fail (VG_IS_EMOJI_PANEL (self));
  if (open_panel == self)
    open_panel = NULL;
  self->open = FALSE;
  g_clear_handle_id (&self->repeat_id, g_source_remove);
  gtk_widget_set_visible (GTK_WIDGET (self), FALSE);
}

gboolean
vg_emoji_panel_is_open (VgEmojiPanel *self)
{
  return VG_IS_EMOJI_PANEL (self) && self->open;
}

gboolean
vg_emoji_panel_back (GtkWidget *window)
{
  VgEmojiPanel *self = open_panel;

  if (!self || !gtk_widget_get_mapped (GTK_WIDGET (self)) ||
      (window && gtk_widget_get_root (GTK_WIDGET (self)) != GTK_ROOT (window)))
    return FALSE;
  vg_emoji_panel_close (self);
  g_signal_emit (self, signals[SIG_CLOSED], 0);
  return TRUE;
}

const char *
vg_emoji_panel_pick (VgEmojiPanel *self, guint index)
{
  g_return_val_if_fail (VG_IS_EMOJI_PANEL (self), NULL);
  grid_lay_out (self->grid, MAX (1, gtk_widget_get_width (GTK_WIDGET (self->grid))));
  for (int s = 0; s < N_TABS; s++)
    {
      if (index < section_n (self->grid, s))
        {
          const char *emoji = section_emoji (self->grid, s, (int) index);

          emoji_picked (self, emoji);
          return emoji;
        }
      index -= section_n (self->grid, s);
    }
  return NULL;
}
