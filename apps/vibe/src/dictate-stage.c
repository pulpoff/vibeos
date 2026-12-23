/* DictateStage: see dictate-stage.h.
 *
 * The stage is its bar and, under it, a scroller with the earlier exchanges and then the page of the one going on.
 * That page is kept exactly as tall as the scroller (its size request, set as the stage is laid out): at the bottom of
 * the scroll it is all there is on the screen, as in the design, and scrolled up the earlier ones show over it. The
 * scroll stays at the bottom while the user has not moved it up. Under the scroller, in Vibe's conversation only, the
 * field to type to Vibe in: with the on-screen keyboard up the window is shorter, so it stays over the keyboard, as
 * Messages' compose bar does. */
#include "dictate-stage.h"
#include "vibe-band.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#define BUTTON_HEIGHT       56
#define BUTTON_HEIGHT_LARGE 64
#define BUTTON_HEIGHT_KEY   72      /* Vision help: a button with its key, stacked as the volume rocker */
#define LONG_HEADLINE       80  /* characters: a headline this long is a size smaller */

struct _DictateStage
{
  GtkWidget parent;
  GtkWidget *header, *start, *right, *end, *title, *more, *full, *call;
  double header_reveal;         /* how much of the header shows: 1, or 0 in full screen (it slides away and back) */
  VibeosAnim *reveal_anim;
  GtkWidget *banner;            /* under the bar, outside the scroll: the notice, then the call going on, over an exchange */
  GtkWidget *band;              /* Vision help's colour band, over the banner (vibe-band.h); hidden otherwise */
  gboolean frame_dashed;        /* its frame round the conversation: dashed while Vibe waits for the user */
  GtkWidget *notice;            /* the banner's first line: what is missing ("No microphone") */
  GtkWidget *scroller, *column, *past, *page;
  GtkWidget *mine, *middle, *orb, *card, *text, *who, *headline, *sub, *written, *progress, *buttons, *hint;
  GtkWidget *composer, *field, *send;  /* the field to type in, and its send button while it has text */
  gboolean text_first, large_buttons;
  gboolean keys;                /* Vision help's buttons, stacked for the volume rocker (set_buttons_stacked) */
  gboolean pinned;              /* the scroll is at the bottom: it stays there as the page grows */
  gboolean held;                /* the press became a long press: its release is no tap */
  gboolean pressed_on_button;   /* the press began on a button or a field: a finger that rolls off it is no tap */
  int page_height;
  int column_max;               /* the widest the conversation and the field are; 0: the whole width */
  char *reply;                  /* the reply shown, for its announcement (dictate_stage_announce_reply) */
};

enum { SIGNAL_TAPPED, SIGNAL_MENU, SIGNAL_FULLSCREEN, SIGNAL_TYPED, SIGNAL_FIELD_PRESSED, N_SIGNALS };
static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (DictateStage, dictate_stage, GTK_TYPE_WIDGET)

/* --- the scroll at the bottom */

static gboolean
follow_idle (gpointer data)
{
  DictateStage *self = data;
  GtkAdjustment *adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroller));

  if (self->pinned)
    gtk_adjustment_set_value (adjustment, gtk_adjustment_get_upper (adjustment) -
                                          gtk_adjustment_get_page_size (adjustment));
  g_object_unref (self);
  return G_SOURCE_REMOVE;
}

static void
follow (DictateStage *self)
{
  g_idle_add_full (G_PRIORITY_LOW, follow_idle, g_object_ref (self), NULL);
}

static void
on_scrolled (GtkAdjustment *adjustment, DictateStage *self)
{
  self->pinned = gtk_adjustment_get_value (adjustment) >= gtk_adjustment_get_upper (adjustment) -
                                                         gtk_adjustment_get_page_size (adjustment) - 2;
}

/* --- layout */

static void
dictate_stage_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                       int *minimum_baseline, int *natural_baseline)
{
  DictateStage *self = DICTATE_STAGE (widget);
  int header_min, header_nat, scroll_min, scroll_nat, banner_min = 0, banner_nat = 0, field_min, field_nat;

  gtk_widget_measure (self->header, orientation, for_size, &header_min, &header_nat, NULL, NULL);
  if (orientation == GTK_ORIENTATION_VERTICAL)
    {
      header_min = (int) round (header_min * self->header_reveal);
      header_nat = (int) round (header_nat * self->header_reveal);
    }
  gtk_widget_measure (self->scroller, orientation, -1, &scroll_min, &scroll_nat, NULL, NULL);
  field_min = field_nat = 0;
  if (gtk_widget_get_visible (self->composer))
    gtk_widget_measure (self->composer, orientation, for_size, &field_min, &field_nat, NULL, NULL);
  if (gtk_widget_get_visible (self->banner))
    gtk_widget_measure (self->banner, orientation, for_size, &banner_min, &banner_nat, NULL, NULL);
  if (gtk_widget_get_visible (self->band))
    {
      int band_min, band_nat;

      gtk_widget_measure (self->band, orientation, for_size, &band_min, &band_nat, NULL, NULL);
      if (orientation == GTK_ORIENTATION_VERTICAL)
        banner_min += band_min, banner_nat += band_nat;
      else
        banner_min = MAX (banner_min, band_min), banner_nat = MAX (banner_nat, band_nat);
    }
  if (orientation == GTK_ORIENTATION_VERTICAL)
    {
      *minimum = header_min + banner_min + scroll_min + field_min;
      *natural = header_nat + banner_nat + scroll_nat + field_nat;
    }
  else
    {
      *minimum = MAX (MAX (MAX (header_min, scroll_min), banner_min), field_min);
      *natural = MAX (MAX (MAX (header_nat, scroll_nat), banner_nat), field_nat);
    }
}

static void buttons_fit (DictateStage *self);

static void
dictate_stage_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  DictateStage *self = DICTATE_STAGE (widget);
  int header = 0, shown, banner = 0, band = 0, field = 0, page;
  /* the header runs the window's whole width, its ⋮ in the corner; the conversation and the field keep to a column
   * in the middle on a wide window (a tablet) */
  int column = self->column_max > 0 ? MIN (width, self->column_max) : width;
  int x = (width - column) / 2;

  gtk_widget_measure (self->header, GTK_ORIENTATION_VERTICAL, width, NULL, &header, NULL, NULL);
  if (gtk_widget_get_visible (self->composer))
    gtk_widget_measure (self->composer, GTK_ORIENTATION_VERTICAL, column, NULL, &field, NULL, NULL);
  if (gtk_widget_get_visible (self->banner))
    gtk_widget_measure (self->banner, GTK_ORIENTATION_VERTICAL, column, NULL, &banner, NULL, NULL);
  if (gtk_widget_get_visible (self->band))
    gtk_widget_measure (self->band, GTK_ORIENTATION_VERTICAL, width, NULL, &band, NULL, NULL);
  /* the header slides up out of the way in full screen: the rest takes its room as it goes */
  shown = (int) round (header * self->header_reveal);
  /* Vision help's band, the window's whole width, under the bar */
  if (gtk_widget_get_visible (self->band))
    gtk_widget_size_allocate (self->band, &(GtkAllocation) { 0, shown, width, band }, -1);
  page = MAX (0, height - shown - band - banner - field);
  /* the page of the exchange going on, as tall as what shows of the scroller: laid out again in this frame */
  if (page != self->page_height)
    {
      self->page_height = page;
      gtk_widget_set_size_request (self->page, -1, page);
      follow (self);
    }
  gtk_widget_size_allocate (self->header, &(GtkAllocation) { 0, shown - header, width, header }, -1);
  shown += band;
  if (gtk_widget_get_visible (self->banner))
    gtk_widget_size_allocate (self->banner, &(GtkAllocation) { x, shown, column, banner }, -1);
  gtk_widget_size_allocate (self->scroller, &(GtkAllocation) { x, shown + banner, column, page }, -1);
  if (gtk_widget_get_visible (self->composer))
    gtk_widget_size_allocate (self->composer, &(GtkAllocation) { x, shown + banner + page, column, field }, -1);
  buttons_fit (self);
}

/* normal-r1 P2-9: the buttons side by side (each an equal share of the row) only while every label fits its share
 * whole; else one over the other, the whole width, as Vision help has them. Decided on the row's width as laid out,
 * which is the same either way, so the choice holds; a change is laid out again in the same frame, as the page's
 * height is */
static void
buttons_fit (DictateStage *self)
{
  int width = gtk_widget_get_width (self->buttons), spacing = gtk_box_get_spacing (GTK_BOX (self->buttons));
  int widest = 0, n = 0;
  GtkOrientation orientation;

  if (self->keys || !gtk_widget_get_visible (self->buttons) || width <= 0)
    return;
  for (GtkWidget *b = gtk_widget_get_first_child (self->buttons); b; b = gtk_widget_get_next_sibling (b))
    {
      int natural = 0;

      if (!gtk_widget_get_visible (b))
        continue;
      gtk_widget_measure (b, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &natural, NULL, NULL);
      widest = MAX (widest, natural);
      n++;
    }
  orientation = n > 1 && widest * n + spacing * (n - 1) > width ? GTK_ORIENTATION_VERTICAL
                                                                 : GTK_ORIENTATION_HORIZONTAL;
  if (gtk_orientable_get_orientation (GTK_ORIENTABLE (self->buttons)) != orientation)
    gtk_orientable_set_orientation (GTK_ORIENTABLE (self->buttons), orientation);
}

void
dictate_stage_set_column (DictateStage *self, int maximum)
{
  g_return_if_fail (DICTATE_IS_STAGE (self));
  if (self->column_max == maximum)
    return;
  self->column_max = maximum;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

/* --- taps */

/* the press is on a button (or a row) of its own, which takes it, or on a field to type in (the one under the
 * conversation, a card's code): a tap there places the cursor, and never listens */
static gboolean
on_tappable (DictateStage *self, double x, double y)
{
  GtkWidget *picked = gtk_widget_pick (GTK_WIDGET (self), x, y, GTK_PICK_DEFAULT);

  for (GtkWidget *w = picked; w && w != GTK_WIDGET (self); w = gtk_widget_get_parent (w))
    if (VIBEOS_IS_PRESSABLE (w) || GTK_IS_EDITABLE (w) || w == self->composer || w == self->buttons)
      return TRUE;
  return FALSE;
}

static void
on_pressed (GtkGestureClick *gesture, int n, double x, double y, DictateStage *self)
{
  self->held = FALSE;
  /* where the finger came down decides: Install tapped with a thumb that lands a little off the button as it lifts
   * is still Install's, and never "tap anywhere and speak" */
  self->pressed_on_button = on_tappable (self, x, y);
}

static void
on_released (GtkGestureClick *gesture, int n, double x, double y, DictateStage *self)
{
  /* on a tablet the header's empty places are the window's (a double tap there makes Vibe a window: libvibeos's
   * vibeos-window-mode.h), and never start listening */
  if (n == 1 && !self->held && !self->pressed_on_button && !on_tappable (self, x, y) &&
      !vibeos_window_mode_owns_point (GTK_WIDGET (self), x, y))
    g_signal_emit (self, signals[SIGNAL_TAPPED], 0);
}

/* normal-r1 P2-10: a long press does nothing (it asked to clear the conversation): a finger rested on the text to keep
 * the place, or a slow press, is not a tap either, so its release does not start listening */
static void
on_long_press (GtkGestureLongPress *gesture, double x, double y, DictateStage *self)
{
  self->held = TRUE;
}

/* the ⋮ at the header's end: the window shows its menu (Settings, About) under it */
static void
on_more (VibeosPressable *button, DictateStage *self)
{
  g_signal_emit (self, signals[SIGNAL_MENU], 0, button);
}

/* the full screen button beside it: the window goes full screen (and leaves it by the same button, the back gesture) */
static void
on_full (VibeosPressable *button, DictateStage *self)
{
  g_signal_emit (self, signals[SIGNAL_FULLSCREEN], 0);
}

static void
on_reveal (VibeosAnim *anim, double value, gpointer data)
{
  DictateStage *self = data;

  self->header_reveal = value;
  gtk_widget_set_can_target (self->header, value > 0.5);
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
dictate_stage_set_header_shown (DictateStage *self, gboolean shown)
{
  double to = shown ? 1.0 : 0.0;

  g_return_if_fail (DICTATE_IS_STAGE (self));
  if (self->header_reveal == to && !vibeos_anim_is_running (self->reveal_anim))
    return;
  if (gtk_widget_get_mapped (GTK_WIDGET (self)))
    vibeos_anim_start (self->reveal_anim, self->header_reveal, to, 250, 0, SPONGY_FAST_OUT_SLOW_IN);
  else
    on_reveal (self->reveal_anim, to, self);
}

/* --- the field to type in */

static void
on_field_changed (GtkEditable *field, DictateStage *self)
{
  g_autofree char *text = g_strdup (gtk_editable_get_text (field));

  /* the send button, while there is something to send */
  gtk_widget_set_visible (self->send, *g_strstrip (text) != '\0');
}

static void
field_send (DictateStage *self)
{
  g_autofree char *text = g_strdup (gtk_editable_get_text (GTK_EDITABLE (self->field)));

  if (!*g_strstrip (text))
    return;
  gtk_editable_set_text (GTK_EDITABLE (self->field), "");
  self->pinned = TRUE;
  follow (self);
  g_signal_emit (self, signals[SIGNAL_TYPED], 0, text);
}

static void
on_field_activate (GtkEntry *field, DictateStage *self)
{
  field_send (self);
}

static void
on_send (VibeosPressable *button, DictateStage *self)
{
  field_send (self);
}

/* a touch on the field (seen first, and not taken: the field's own press places the cursor and asks for the
 * keyboard): the conversation goes to its end, over the field */
static void
on_field_pressed (GtkGestureClick *gesture, int n, double x, double y, DictateStage *self)
{
  self->pinned = TRUE;
  follow (self);
  g_signal_emit (self, signals[SIGNAL_FIELD_PRESSED], 0);
}

void
dictate_stage_set_typing (DictateStage *self, gboolean typing)
{
  if (!typing)
    dictate_stage_release_field (self);
  gtk_widget_set_visible (self->composer, typing);
}

void
dictate_stage_release_field (DictateStage *self)
{
  GtkRoot *root = gtk_widget_get_root (GTK_WIDGET (self));
  GtkWidget *focus = root ? gtk_root_get_focus (root) : NULL;

  /* the keyboard goes with the field's focus */
  if (!focus || (focus != self->field && !gtk_widget_is_ancestor (focus, self->field)))
    return;
  if (!gtk_widget_grab_focus (GTK_WIDGET (self)))
    gtk_root_set_focus (root, NULL);
}

static GtkWidget *
composer_new (DictateStage *self)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *arrow = gtk_image_new_from_icon_name ("dictate-send-symbolic");
  GtkGesture *press = gtk_gesture_click_new ();

  gtk_widget_add_css_class (row, "dictate-composer");
  self->field = gtk_entry_new ();
  gtk_widget_add_css_class (self->field, "dictate-composer-field");
  gtk_widget_set_hexpand (self->field, TRUE);
  gtk_widget_set_valign (self->field, GTK_ALIGN_CENTER);
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->field), _("Type to Vibe"));
  gtk_entry_set_max_length (GTK_ENTRY (self->field), 2000);
  gtk_entry_set_input_hints (GTK_ENTRY (self->field), GTK_INPUT_HINT_UPPERCASE_SENTENCES | GTK_INPUT_HINT_SPELLCHECK
                                                      | GTK_INPUT_HINT_EMOJI);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->field), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Type to Vibe"),
                                  -1);
  g_signal_connect (self->field, "changed", G_CALLBACK (on_field_changed), self);
  g_signal_connect (self->field, "activate", G_CALLBACK (on_field_activate), self);
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (press), GTK_PHASE_CAPTURE);
  g_signal_connect (press, "pressed", G_CALLBACK (on_field_pressed), self);
  gtk_widget_add_controller (self->field, GTK_EVENT_CONTROLLER (press));
  gtk_box_append (GTK_BOX (row), self->field);

  /* the round send button, an arrow */
  gtk_image_set_pixel_size (GTK_IMAGE (arrow), 24);
  self->send = vibeos_pressable_new (arrow);
  gtk_widget_add_css_class (self->send, "dictate-composer-send");
  gtk_widget_set_size_request (self->send, 48, 48);
  gtk_widget_set_valign (self->send, GTK_ALIGN_CENTER);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (self->send), VIBEOS_RIPPLE_CIRCLE, 24);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (self->send), VIBEOS_PRIMARY, FALSE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->send), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Send"), -1);
  g_signal_connect (self->send, "clicked", G_CALLBACK (on_send), self);
  gtk_widget_set_visible (self->send, FALSE);
  gtk_box_append (GTK_BOX (row), self->send);
  return row;
}

/* --- the bar */

static void
set_slot (GtkWidget *slot, GtkWidget *widget, GtkWidget *usual)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (slot)))
    gtk_box_remove (GTK_BOX (slot), child);
  gtk_box_append (GTK_BOX (slot), widget ? widget : usual);
}

void
dictate_stage_set_title (DictateStage *self, const char *title)
{
  gtk_label_set_text (GTK_LABEL (self->title), title);
}

void
dictate_stage_set_header_start (DictateStage *self, GtkWidget *widget)
{
  set_slot (self->start, widget, self->title);
}

void
dictate_stage_set_header_end (DictateStage *self, GtkWidget *widget)
{
  set_slot (self->end, widget, self->more);
  /* the full screen button beside the ⋮, kept while it is out of the slot: a page of its own at the end (the steps'
   * dots) has none (it was dropped from the slot unreferenced, and then shown or hidden after it was freed) */
  if (!widget)
    gtk_box_prepend (GTK_BOX (self->end), self->full);
}

void
dictate_stage_set_banner (DictateStage *self, GtkWidget *widget)
{
  GtkWidget *child;

  if (widget && gtk_widget_get_last_child (self->banner) == widget)
    return;
  /* the notice stays: it is the banner's first child */
  while ((child = gtk_widget_get_last_child (self->banner)) && child != self->notice)
    gtk_box_remove (GTK_BOX (self->banner), child);
  if (widget)
    gtk_box_append (GTK_BOX (self->banner), widget);
  gtk_widget_set_visible (self->banner, widget != NULL || gtk_widget_get_visible (self->notice));
}

void
dictate_stage_set_notice (DictateStage *self, const char *notice)
{
  gtk_label_set_text (GTK_LABEL (self->notice), notice ? notice : "");
  gtk_widget_set_visible (self->notice, notice != NULL);
  gtk_widget_set_visible (self->banner, notice != NULL || gtk_widget_get_last_child (self->banner) != self->notice);
}

void
dictate_stage_set_call_label (DictateStage *self, const char *label)
{
  gtk_label_set_text (GTK_LABEL (self->call), label ? label : "");
  gtk_widget_set_visible (self->call, label != NULL);
  dictate_orb_set_calling (DICTATE_ORB (self->orb), label != NULL);
  gtk_widget_set_visible (self->start, label == NULL);
  gtk_widget_set_visible (self->end, label == NULL);
}

/* --- the exchange going on */

static GtkWidget *
label_new (const char *css, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_widget_add_css_class (label, css);
  gtk_label_set_xalign (GTK_LABEL (label), 0);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
    }
  return label;
}

static void
set_label (GtkWidget *label, const char *text)
{
  gtk_label_set_text (GTK_LABEL (label), text ? text : "");
  gtk_widget_set_visible (label, text && *text);
}

static GtkWidget *
bubble_new (const char *text)
{
  GtkWidget *bubble = label_new ("dictate-stage-mine", TRUE);

  /* as wide as its text, up to about three quarters of a phone's column */
  gtk_label_set_max_width_chars (GTK_LABEL (bubble), 30);
  gtk_widget_set_halign (bubble, GTK_ALIGN_END);
  set_label (bubble, text);
  return bubble;
}

void
dictate_stage_set_said (DictateStage *self, const char *said)
{
  set_label (self->mine, said);
  dictate_orb_set_small (DICTATE_ORB (self->orb), said && *said);
  if (said && *said)
    {
      /* TRANSLATORS: a bubble's name for screen readers; %s is what the user said */
      g_autofree char *name = g_strdup_printf (_("You: %s"), said);

      gtk_accessible_update_property (GTK_ACCESSIBLE (self->mine), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
    }
  follow (self);
}

DictateOrb *
dictate_stage_get_orb (DictateStage *self)
{
  return DICTATE_ORB (self->orb);
}

void
dictate_stage_set_middle (DictateStage *self, GtkWidget *widget)
{
  if (self->card)
    gtk_box_remove (GTK_BOX (self->middle), self->card);
  self->card = widget;
  if (widget)
    {
      gtk_widget_set_valign (widget, GTK_ALIGN_CENTER);
      gtk_widget_set_vexpand (widget, TRUE);
      gtk_box_append (GTK_BOX (self->middle), widget);
    }
  follow (self);
}

void
dictate_stage_set_text_first (DictateStage *self, gboolean first)
{
  if (self->text_first == first)
    return;
  self->text_first = first;
  if (first)
    gtk_box_reorder_child_after (GTK_BOX (self->page), self->text, self->mine);
  else
    gtk_box_reorder_child_after (GTK_BOX (self->page), self->text, self->middle);
  gtk_widget_set_margin_top (self->text, first ? 12 : 0);
  /* the question's text is what it needs; under the orb it keeps its room, so the orb does not move */
  gtk_widget_set_size_request (self->text, -1, first ? -1 : 150);
}

void
dictate_stage_set_who (DictateStage *self, const char *who, gboolean error)
{
  set_label (self->who, who);
  if (error)
    gtk_widget_add_css_class (self->who, "dictate-stage-error");
  else
    gtk_widget_remove_css_class (self->who, "dictate-stage-error");
}

static void
set_headline (DictateStage *self, const char *headline)
{
  set_label (self->headline, headline);
  if (headline && g_utf8_strlen (headline, -1) > LONG_HEADLINE)
    gtk_widget_add_css_class (self->headline, "dictate-stage-headline-long");
  else
    gtk_widget_remove_css_class (self->headline, "dictate-stage-headline-long");
}

void
dictate_stage_set_text (DictateStage *self, const char *headline, const char *sub)
{
  gtk_label_set_use_markup (GTK_LABEL (self->headline), FALSE);
  set_headline (self, headline);
  set_label (self->sub, sub);
  follow (self);
}

/* a colour as Pango markup takes it: foreground="#rrggbb", and fgalpha when it is not opaque (Pango does not read
 * gdk_rgba_to_string ()'s "rgb(…)", and refuses the whole label then) */
static char *
dictate_stage_markup_color (const GdkRGBA *rgba)
{
  guint r = (guint) (CLAMP (rgba->red, 0.0, 1.0) * 255.0 + 0.5);
  guint g = (guint) (CLAMP (rgba->green, 0.0, 1.0) * 255.0 + 0.5);
  guint b = (guint) (CLAMP (rgba->blue, 0.0, 1.0) * 255.0 + 0.5);
  guint a = (guint) (CLAMP (rgba->alpha, 0.0, 1.0) * 100.0 + 0.5);

  return a >= 100 ? g_strdup_printf ("foreground=\"#%02x%02x%02x\"", r, g, b)
                  : g_strdup_printf ("foreground=\"#%02x%02x%02x\" fgalpha=\"%u%%\"", r, g, b, MAX (a, 1u));
}

void
dictate_stage_set_heard (DictateStage *self, const char *finished, const char *partial)
{
  GdkRGBA faint = vibeos_color (VIBEOS_OUTLINE);
  g_autofree char *color = dictate_stage_markup_color (&faint);
  g_autofree char *done = g_markup_escape_text (finished ? finished : "", -1);
  g_autofree char *going = g_markup_escape_text (partial ? partial : "", -1);
  g_autofree char *markup = *going ? g_strdup_printf ("%s%s<span %s>%s…</span>", done, *done ? " " : "", color,
                                                       going)
                                   : g_strdup (done);

  gtk_label_set_markup (GTK_LABEL (self->headline), markup);
  gtk_widget_set_visible (self->headline, *markup);
  gtk_widget_remove_css_class (self->headline, "dictate-stage-headline-long");
  set_label (self->sub, NULL);
  follow (self);
}

static gboolean
closes (gunichar c)
{
  return c == '"' || c == '\'' || c == ')' || c == ']' || c == 0x201D || c == 0x2019 || c == 0x00BB;
}

/* the end of the first sentence: a full stop, question or exclamation mark (or an ellipsis, or a line's end) with a
 * space after it, and any closing quote or bracket before the space */
void
dictate_stage_split_reply (const char *reply, char **headline, char **rest)
{
  const char *p, *end = NULL;

  reply = reply ? reply : "";
  for (p = reply; *p && !end; p = g_utf8_next_char (p))
    {
      gunichar c = g_utf8_get_char (p);
      const char *next = g_utf8_next_char (p);

      if (c == '\n')
        end = p;
      else if (c == '.' || c == '!' || c == '?' || c == 0x2026 || c == 0x3002 || c == 0xFF01 || c == 0xFF1F)
        {
          while (*next && closes (g_utf8_get_char (next)))
            next = g_utf8_next_char (next);
          if (*next && g_unichar_isspace (g_utf8_get_char (next)))
            end = next;
        }
    }
  if (!end)
    {
      *headline = g_strstrip (g_strdup (reply));
      *rest = g_strdup ("");
      return;
    }
  *headline = g_strstrip (g_strndup (reply, end - reply));
  *rest = g_strstrip (g_strdup (end));
}

void
dictate_stage_set_reply (DictateStage *self, const char *reply)
{
  g_autofree char *headline = NULL, *rest = NULL;

  dictate_stage_split_reply (reply, &headline, &rest);
  dictate_stage_set_text (self, headline, rest);
  g_free (self->reply);
  self->reply = g_strdup (reply);
  if (reply && *reply)
    {
      /* TRANSLATORS: a reply's name for screen readers; %s is what Vibe answered */
      g_autofree char *name = g_strdup_printf (_("Vibe: %s"), reply);

      gtk_accessible_update_property (GTK_ACCESSIBLE (self->text), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
    }
}

/* normal-r1 P2-13: the reply's name is on a group readers do not read out of themselves, so a reply that is only
 * written was found only by looking for it; it is announced once, whole, when it ends */
void
dictate_stage_announce_reply (DictateStage *self)
{
  g_autofree char *name = NULL;

  g_return_if_fail (DICTATE_IS_STAGE (self));
  if (!self->reply || !*self->reply)
    return;
  name = g_strdup_printf (_("Vibe: %s"), self->reply);
  gtk_accessible_announce (GTK_ACCESSIBLE (self), name, GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
}

void
dictate_stage_set_written (DictateStage *self, const char *const *lines)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (self->written)))
    gtk_box_remove (GTK_BOX (self->written), child);
  for (guint i = 0; lines && lines[i]; i++)
    {
      GtkWidget *line = label_new ("dictate-stage-written-line", TRUE);

      set_label (line, lines[i]);
      gtk_box_append (GTK_BOX (self->written), line);
    }
  gtk_widget_set_visible (self->written, lines && lines[0]);
  follow (self);
}

static void
button_shape (DictateStage *self, GtkWidget *button)
{
  int height = gtk_widget_has_css_class (button, "dictate-stage-button-key") ? BUTTON_HEIGHT_KEY
               : self->large_buttons ? BUTTON_HEIGHT_LARGE : BUTTON_HEIGHT;

  gtk_widget_set_size_request (button, -1, height);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (button), VIBEOS_RIPPLE_BOUNDED, height / 2.0);
  if (self->large_buttons)
    gtk_widget_add_css_class (button, "dictate-stage-button-large");
  else
    gtk_widget_remove_css_class (button, "dictate-stage-button-large");
}

void
dictate_stage_clear_buttons (DictateStage *self)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (self->buttons)))
    gtk_box_remove (GTK_BOX (self->buttons), child);
  gtk_widget_set_visible (self->buttons, FALSE);
  self->keys = FALSE;
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self->buttons), GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_remove_css_class (self->buttons, "dictate-stage-buttons-keys");
}

/* Vision help (ui-r3-settings.md §4, ui-r4 P1-2): the buttons one over the other, as the volume rocker: the one
 * added first on top */
void
dictate_stage_set_buttons_stacked (DictateStage *self, gboolean stacked)
{
  self->keys = stacked;
  gtk_orientable_set_orientation (GTK_ORIENTABLE (self->buttons),
                                  stacked ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
  if (stacked)
    gtk_widget_add_css_class (self->buttons, "dictate-stage-buttons-keys");
  else
    gtk_widget_remove_css_class (self->buttons, "dictate-stage-buttons-keys");
}

/* a button with its key: its word and the key ("Send · Vol +"), and under it what to do ("Volume up, or say
 * send"); 72 dp tall */
void
dictate_stage_button_set_key (DictateStage *self, GtkWidget *button, const char *word, const char *line2)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *top = gtk_label_new (word), *under = gtk_label_new (line2);
  g_autofree char *name = g_strdup_printf ("%s. %s", word, line2);

  for (GtkWidget *l = top; l; l = l == top ? under : NULL)
    {
      gtk_label_set_wrap (GTK_LABEL (l), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (l), PANGO_WRAP_WORD_CHAR);
      gtk_label_set_justify (GTK_LABEL (l), GTK_JUSTIFY_CENTER);
      gtk_label_set_xalign (GTK_LABEL (l), 0.5);
    }
  gtk_widget_add_css_class (top, "dictate-stage-button-word");
  gtk_widget_add_css_class (under, "dictate-stage-button-line2");
  gtk_box_append (GTK_BOX (box), top);
  gtk_box_append (GTK_BOX (box), under);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (box, GTK_ALIGN_CENTER);
  vibeos_pressable_set_child (VIBEOS_PRESSABLE (button), box);
  gtk_widget_add_css_class (button, "dictate-stage-button-key");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  button_shape (self, button);
}

GPtrArray *
dictate_stage_steal_buttons (DictateStage *self)
{
  GPtrArray *buttons = g_ptr_array_new_with_free_func (g_object_unref);
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (self->buttons)))
    {
      g_ptr_array_add (buttons, g_object_ref (child));
      gtk_box_remove (GTK_BOX (self->buttons), child);
    }
  gtk_widget_set_visible (self->buttons, FALSE);
  return buttons;
}

void
dictate_stage_put_buttons (DictateStage *self, GPtrArray *buttons)
{
  for (guint i = 0; buttons && i < buttons->len; i++)
    {
      button_shape (self, buttons->pdata[i]);
      gtk_box_append (GTK_BOX (self->buttons), buttons->pdata[i]);
      gtk_widget_set_visible (self->buttons, TRUE);
    }
  follow (self);
}

GtkWidget *
dictate_stage_button_new (DictateStage *self, const char *label, DictateStageButtonKind kind)
{
  static const struct { VibeosColor fill; const char *css; } KINDS[] = {
    [DICTATE_STAGE_BUTTON] = { VIBEOS_SURFACE_CONTAINER_HIGH, NULL },
    [DICTATE_STAGE_BUTTON_PRIMARY] = { VIBEOS_PRIMARY, "dictate-stage-button-primary" },
    [DICTATE_STAGE_BUTTON_TONAL] = { VIBEOS_SECONDARY_CONTAINER, "dictate-stage-button-tonal" },
    [DICTATE_STAGE_BUTTON_DANGER] = { VIBEOS_ERROR_CONTAINER, "dictate-stage-button-danger" },
  };
  GtkWidget *text = gtk_label_new (label);
  GtkWidget *button = vibeos_pressable_new (text);

  /* normal-r1 P2-9: a label too long for its button ("Abbrechen" at large text) wraps to a second line, and only
   * past that ends in "…"; before it comes to that, the row stacks its buttons (buttons_fit ()) */
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (text), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (text), 2);
  gtk_label_set_ellipsize (GTK_LABEL (text), PANGO_ELLIPSIZE_END);
  gtk_label_set_justify (GTK_LABEL (text), GTK_JUSTIFY_CENTER);
  gtk_widget_set_halign (text, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (button, "dictate-stage-button");
  if (KINDS[kind].css)
    gtk_widget_add_css_class (button, KINDS[kind].css);
  vibeos_pressable_set_fill_role (VIBEOS_PRESSABLE (button), KINDS[kind].fill, FALSE);
  gtk_widget_set_hexpand (button, TRUE);
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  button_shape (self, button);
  return button;
}

GtkWidget *
dictate_stage_add_button (DictateStage *self, const char *label, DictateStageButtonKind kind)
{
  GtkWidget *button = dictate_stage_button_new (self, label, kind);

  gtk_box_append (GTK_BOX (self->buttons), button);
  gtk_widget_set_visible (self->buttons, TRUE);
  follow (self);
  return button;
}

void
dictate_stage_set_large_buttons (DictateStage *self, gboolean large)
{
  self->large_buttons = large;
  for (GtkWidget *b = gtk_widget_get_first_child (self->buttons); b; b = gtk_widget_get_next_sibling (b))
    button_shape (self, b);
}

void
dictate_stage_set_progress (DictateStage *self, double fraction)
{
  gtk_widget_set_visible (self->progress, fraction >= 0);
  if (fraction >= 0)
    gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (self->progress), CLAMP (fraction, 0, 1));
}

void
dictate_stage_set_hint (DictateStage *self, const char *hint)
{
  set_label (self->hint, hint);
}

void
dictate_stage_reset (DictateStage *self)
{
  dictate_stage_set_said (self, NULL);
  dictate_stage_set_middle (self, NULL);
  dictate_orb_set_look (DICTATE_ORB (self->orb), DICTATE_ORB_REST, NULL);
  dictate_stage_set_who (self, NULL, FALSE);
  dictate_stage_set_text (self, NULL, NULL);
  dictate_stage_set_written (self, NULL);
  dictate_stage_set_progress (self, -1);
  dictate_stage_clear_buttons (self);
  dictate_stage_set_large_buttons (self, FALSE);
  dictate_stage_set_hint (self, NULL);
  dictate_stage_set_call_label (self, NULL);
  g_clear_pointer (&self->reply, g_free);
  gtk_accessible_reset_property (GTK_ACCESSIBLE (self->text), GTK_ACCESSIBLE_PROPERTY_LABEL);
}

/* --- the earlier exchanges */

void
dictate_stage_add_past (DictateStage *self, const char *said, const char *reply, const char *note)
{
  GtkWidget *entry = gtk_box_new (GTK_ORIENTATION_VERTICAL, 10);
  g_autofree char *headline = NULL, *rest = NULL;

  gtk_widget_add_css_class (entry, "dictate-stage-past");
  if (said && *said)
    gtk_box_append (GTK_BOX (entry), bubble_new (said));
  if (reply && *reply)
    {
      GtkWidget *who = label_new ("dictate-stage-who", FALSE), *line = label_new ("dictate-stage-past-headline", TRUE);
      GtkWidget *sub = label_new ("dictate-stage-sub", TRUE);

      dictate_stage_split_reply (reply, &headline, &rest);
      set_label (who, _("Vibe says"));
      set_label (line, headline);
      set_label (sub, rest);
      gtk_box_append (GTK_BOX (entry), who);
      gtk_box_append (GTK_BOX (entry), line);
      gtk_box_append (GTK_BOX (entry), sub);
    }
  if (note && *note)
    {
      GtkWidget *what = label_new ("dictate-stage-past-note", TRUE);

      set_label (what, note);
      gtk_box_append (GTK_BOX (entry), what);
    }
  gtk_box_append (GTK_BOX (self->past), entry);
  gtk_widget_set_visible (self->past, TRUE);
  follow (self);
}

void
dictate_stage_clear_past (DictateStage *self)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (self->past)))
    gtk_box_remove (GTK_BOX (self->past), child);
  gtk_widget_set_visible (self->past, FALSE);
  self->pinned = TRUE;
  follow (self);
}

gboolean
dictate_stage_has_past (DictateStage *self)
{
  return gtk_widget_get_first_child (self->past) != NULL;
}

/* --- a series' dots */

GtkWidget *
dictate_dots_new (guint n)
{
  GtkWidget *dots = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6);

  gtk_widget_add_css_class (dots, "dictate-dots");
  gtk_widget_set_valign (dots, GTK_ALIGN_CENTER);
  for (guint i = 0; i < n; i++)
    {
      GtkWidget *dot = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);

      gtk_widget_add_css_class (dot, "dictate-dot");
      gtk_widget_set_valign (dot, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (dots), dot);
    }
  dictate_dots_set (dots, 0);
  return dots;
}

void
dictate_dots_set (GtkWidget *dots, guint current)
{
  guint i = 0;
  g_autofree char *name = NULL;

  for (GtkWidget *dot = gtk_widget_get_first_child (dots); dot; dot = gtk_widget_get_next_sibling (dot), i++)
    {
      gtk_widget_remove_css_class (dot, "dictate-dot-done");
      gtk_widget_remove_css_class (dot, "dictate-dot-now");
      if (i < current)
        gtk_widget_add_css_class (dot, "dictate-dot-done");
      else if (i == current)
        gtk_widget_add_css_class (dot, "dictate-dot-now");
    }
  /* TRANSLATORS: the steps' dots for screen readers: step 2 of 6 */
  name = g_strdup_printf (_("Step %u of %u"), current + 1, i);
  gtk_accessible_update_property (GTK_ACCESSIBLE (dots), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
}

/* --- the widget */

/* the children, then Vision help's frame over them: an 8 dp border of the band's colour round the conversation, so
 * the state shows while reading, with tunnel vision too; dashed while Vibe waits for the user */
static void
dictate_stage_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  DictateStage *self = DICTATE_STAGE (widget);
  GdkRGBA colour;
  graphene_rect_t page;

  for (GtkWidget *child = gtk_widget_get_first_child (widget); child; child = gtk_widget_get_next_sibling (child))
    gtk_widget_snapshot_child (widget, child, snapshot);
  if (!gtk_widget_get_visible (self->band)
      || !vibe_band_colour_rgba (vibe_band_get_colour (VIBE_BAND (self->band)), &colour)
      || !gtk_widget_compute_bounds (self->scroller, widget, &page))
    return;
  {
    GskPathBuilder *builder = gsk_path_builder_new ();
    g_autoptr (GskPath) path = NULL;
    g_autoptr (GskStroke) stroke = gsk_stroke_new (8);
    g_autoptr (GskStroke) edge = gsk_stroke_new (10);

    gsk_path_builder_add_rect (builder, &GRAPHENE_RECT_INIT (page.origin.x + 5, page.origin.y + 5,
                                                             MAX (0, page.size.width - 10),
                                                             MAX (0, page.size.height - 10)));
    path = gsk_path_builder_free_to_path (builder);
    if (self->frame_dashed)
      {
        gsk_stroke_set_dash (stroke, (float[2]) { 24, 12 }, 2);
        gsk_stroke_set_dash (edge, (float[2]) { 24, 12 }, 2);
      }
    /* a black edge under it, for a light page (white on white) */
    gtk_snapshot_append_stroke (snapshot, path, edge, &(GdkRGBA) { 0, 0, 0, 1 });
    gtk_snapshot_append_stroke (snapshot, path, stroke, &colour);
  }
}

void
dictate_stage_set_band (DictateStage *self, gboolean shown, int colour, const char *icon, const char *word,
                        const char *line2, gboolean dashed)
{
  g_return_if_fail (DICTATE_IS_STAGE (self));
  if (shown)
    vibe_band_set (VIBE_BAND (self->band), colour, icon, word, line2);
  if (shown != gtk_widget_get_visible (self->band))
    {
      gtk_widget_set_visible (self->band, shown);
      gtk_widget_queue_resize (GTK_WIDGET (self));
    }
  self->frame_dashed = dashed;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
dictate_stage_dispose (GObject *object)
{
  DictateStage *self = DICTATE_STAGE (object);

  g_clear_object (&self->title);
  g_clear_object (&self->more);
  g_clear_object (&self->full);
  g_clear_pointer (&self->header, gtk_widget_unparent);
  g_clear_pointer (&self->banner, gtk_widget_unparent);
  g_clear_pointer (&self->band, gtk_widget_unparent);
  g_clear_pointer (&self->scroller, gtk_widget_unparent);
  g_clear_pointer (&self->composer, gtk_widget_unparent);
  g_clear_pointer (&self->reply, g_free);
  G_OBJECT_CLASS (dictate_stage_parent_class)->dispose (object);
}

static void
dictate_stage_class_init (DictateStageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = dictate_stage_dispose;
  widget_class->measure = dictate_stage_measure;
  widget_class->size_allocate = dictate_stage_size_allocate;
  widget_class->snapshot = dictate_stage_snapshot;
  gtk_widget_class_set_css_name (widget_class, "dictate-stage");
  signals[SIGNAL_TAPPED] = g_signal_new ("tapped", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 0);
  signals[SIGNAL_MENU] = g_signal_new ("menu", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 1, GTK_TYPE_WIDGET);
  signals[SIGNAL_FULLSCREEN] = g_signal_new ("fullscreen", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                             NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_TYPED] = g_signal_new ("typed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                        G_TYPE_NONE, 1, G_TYPE_STRING);
  signals[SIGNAL_FIELD_PRESSED] = g_signal_new ("field-pressed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                                NULL, NULL, G_TYPE_NONE, 0);
}

static void
dictate_stage_init (DictateStage *self)
{
  GtkWidget *widget = GTK_WIDGET (self);
  GtkGesture *click = gtk_gesture_click_new (), *hold = gtk_gesture_long_press_new ();
  GtkAdjustment *adjustment;

  gtk_widget_add_css_class (widget, "dictate-stage");
  self->pinned = TRUE;
  /* the window's first focus is the stage's, not the field's: the keyboard comes only when the field is tapped */
  gtk_widget_set_focusable (widget, TRUE);

  /* the bar: the app's name, and Settings */
  /* the name on the left, the orb in the middle, Full screen and the menu on the right */
  self->header = gtk_center_box_new ();
  gtk_widget_add_css_class (self->header, "dictate-stage-header");
  self->start = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_valign (self->start, GTK_ALIGN_CENTER);
  /* every bar's title (vibeos-top-bar.h: 22 sp regular, 24 dp from the start) */
  self->title = g_object_ref_sink (label_new ("vibeos-top-bar-title", FALSE));
  gtk_label_set_ellipsize (GTK_LABEL (self->title), PANGO_ELLIPSIZE_END);
  gtk_label_set_text (GTK_LABEL (self->title), _("Vibe"));
  gtk_box_append (GTK_BOX (self->start), self->title);
  self->call = label_new ("dictate-stage-call", FALSE);
  gtk_widget_set_valign (self->call, GTK_ALIGN_CENTER);
  gtk_widget_set_visible (self->call, FALSE);
  self->right = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_set_halign (self->right, GTK_ALIGN_START);
  gtk_widget_set_hexpand (self->right, TRUE);
  gtk_box_append (GTK_BOX (self->right), self->call);
  gtk_box_append (GTK_BOX (self->right), self->start);
  self->end = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_valign (self->end, GTK_ALIGN_CENTER);
  gtk_widget_set_halign (self->end, GTK_ALIGN_END);
  gtk_widget_set_hexpand (self->end, TRUE);
  /* on a tablet's window of its own, in by the window's × with whatever is at the end (the ⋮, the introduction's
   * Skip): libvibeos's vibeos-window-mode.h */
  gtk_widget_add_css_class (self->end, "vibeos-header-end");
  self->header_reveal = 1.0;
  self->reveal_anim = vibeos_anim_new (widget, on_reveal, self);
  gtk_widget_set_overflow (widget, GTK_OVERFLOW_HIDDEN);
  /* the orb, what Vibe is doing at a glance, is in the middle of the bar, and stays there: it is not in the
   * conversation. A tap on it, as anywhere on the stage, listens. */
  self->orb = dictate_orb_new (NULL);
  dictate_orb_set_compact (DICTATE_ORB (self->orb), TRUE);
  gtk_widget_set_valign (self->orb, GTK_ALIGN_CENTER);
  /* its name is its state ("Vibe is listening"), which it keeps itself (normal-r1 P2-7) */
  gtk_center_box_set_center_widget (GTK_CENTER_BOX (self->header), self->orb);
  self->full = g_object_ref_sink (vibeos_icon_button_new ("dictate-fullscreen-symbolic"));
  gtk_widget_add_css_class (self->full, "dictate-stage-action");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->full), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Full screen"), -1);
  g_signal_connect (self->full, "clicked", G_CALLBACK (on_full), self);
  gtk_box_append (GTK_BOX (self->end), self->full);
  self->more = g_object_ref_sink (vibeos_icon_button_new ("vibeos-more-symbolic"));
  gtk_widget_add_css_class (self->more, "vibeos-top-bar-end");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->more), GTK_ACCESSIBLE_PROPERTY_LABEL, _("More options"), -1);
  g_signal_connect (self->more, "clicked", G_CALLBACK (on_more), self);
  gtk_box_append (GTK_BOX (self->end), self->more);
  gtk_center_box_set_start_widget (GTK_CENTER_BOX (self->header), self->right);
  gtk_center_box_set_end_widget (GTK_CENTER_BOX (self->header), self->end);
  gtk_widget_set_parent (self->header, widget);
  self->banner = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->banner, "dictate-stage-banner");
  self->notice = gtk_label_new (NULL);
  gtk_widget_add_css_class (self->notice, "dictate-notice");
  gtk_label_set_wrap (GTK_LABEL (self->notice), TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->notice), 0);
  gtk_widget_set_visible (self->notice, FALSE);
  gtk_box_append (GTK_BOX (self->banner), self->notice);
  gtk_widget_set_visible (self->banner, FALSE);
  gtk_widget_set_parent (self->banner, widget);
  self->band = vibe_band_new ();
  gtk_widget_set_visible (self->band, FALSE);
  gtk_widget_set_parent (self->band, widget);

  /* the page of the exchange going on */
  self->page = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->page, "dictate-stage-page");
  self->mine = bubble_new (NULL);
  gtk_widget_set_margin_top (self->mine, 8);
  gtk_box_append (GTK_BOX (self->page), self->mine);
  self->middle = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->middle, "dictate-stage-middle");
  gtk_widget_set_vexpand (self->middle, TRUE);
  gtk_box_append (GTK_BOX (self->page), self->middle);
  /* a group, so that its name ("Vibe: …") is read as the reply's (normal-r1 P2-13) */
  self->text = g_object_new (GTK_TYPE_BOX, "orientation", GTK_ORIENTATION_VERTICAL, "spacing", 10,
                             "accessible-role", GTK_ACCESSIBLE_ROLE_GROUP, NULL);
  gtk_widget_set_size_request (self->text, -1, 150);
  self->who = label_new ("dictate-stage-who", TRUE);
  self->headline = label_new ("dictate-stage-headline", TRUE);
  self->sub = label_new ("dictate-stage-sub", TRUE);
  gtk_box_append (GTK_BOX (self->text), self->who);
  gtk_box_append (GTK_BOX (self->text), self->headline);
  gtk_box_append (GTK_BOX (self->text), self->sub);
  gtk_box_append (GTK_BOX (self->page), self->text);
  self->written = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->written, "dictate-stage-written");
  gtk_box_append (GTK_BOX (self->page), self->written);
  self->progress = gtk_progress_bar_new ();
  gtk_widget_add_css_class (self->progress, "dictate-stage-progress");
  gtk_widget_set_visible (self->progress, FALSE);
  gtk_box_append (GTK_BOX (self->page), self->progress);
  self->buttons = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_box_set_homogeneous (GTK_BOX (self->buttons), TRUE);
  gtk_widget_add_css_class (self->buttons, "dictate-stage-buttons");
  gtk_box_append (GTK_BOX (self->page), self->buttons);
  self->hint = label_new ("dictate-stage-hint", TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->hint), 0.5);
  gtk_label_set_justify (GTK_LABEL (self->hint), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (self->page), self->hint);

  /* the earlier exchanges over it, in a scroller */
  self->past = gtk_box_new (GTK_ORIENTATION_VERTICAL, 32);
  gtk_widget_add_css_class (self->past, "dictate-stage-pasts");
  self->column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (self->column), self->past);
  gtk_box_append (GTK_BOX (self->column), self->page);
  self->scroller = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (self->scroller), self->column);
  gtk_widget_set_parent (self->scroller, widget);
  adjustment = spongy_scroll_view_get_vadjustment (SPONGY_SCROLL_VIEW (self->scroller));
  g_signal_connect (adjustment, "value-changed", G_CALLBACK (on_scrolled), self);
  self->composer = composer_new (self);
  gtk_widget_set_visible (self->composer, FALSE);
  gtk_widget_set_parent (self->composer, widget);

  /* a tap anywhere but on a button: in the capture phase and never claimed, so the buttons still get theirs; a
   * scroll moves past the click's threshold and is no tap */
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (click), GTK_PHASE_CAPTURE);
  g_signal_connect (click, "pressed", G_CALLBACK (on_pressed), self);
  g_signal_connect (click, "released", G_CALLBACK (on_released), self);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (click));
  gtk_event_controller_set_propagation_phase (GTK_EVENT_CONTROLLER (hold), GTK_PHASE_CAPTURE);
  g_signal_connect (hold, "pressed", G_CALLBACK (on_long_press), self);
  gtk_widget_add_controller (widget, GTK_EVENT_CONTROLLER (hold));

  dictate_stage_reset (self);
  gtk_widget_set_visible (self->past, FALSE);
}

GtkWidget *
dictate_stage_new (DictateEngine *engine)
{
  DictateStage *self = g_object_new (DICTATE_TYPE_STAGE, NULL);

  /* the orb that listens: its halo follows the engine's loudness */
  dictate_orb_set_engine (DICTATE_ORB (self->orb), engine);
  return GTK_WIDGET (self);
}
