/* vg-message-view: a chat's messages on screen (vg-message-view.h).
 *
 * Each layout: the rows' places from the content's top (a measured height, else the mean); the scroll value from the
 * anchor's row and where on screen it is kept; the rows on screen and half a screen around them given bubbles and
 * measured, and the places worked out again while a height changed; then the bubbles (and days' pills) put there on
 * whole device pixels, and the rest hidden. A bubble keeps its message when it is hidden, so scrolling back to it binds
 * nothing; a new one is bound to the bubble that showed least lately. */
#include "vg-message-view.h"

#include "vg-frames.h"
#include "tg/vg-tg-motion.h"

#include <math.h>

#define PAD_TOP     8      /* over the oldest message loaded, dp (vg_message_view_set_insets adds to these) */
#define PAD_BOTTOM  12     /* under the newest */
#define ESTIMATE    72     /* a row's height while none has been measured */
#define NEW_A_FRAME 4      /* bubbles bound in a layout for rows off screen (those on screen are bound at once) */
#define PASSES      4      /* layouts again while measuring moved rows into the window */
/* the floating date (ChatActivity's floatingDateView, CA:14373-14427): in over 150 ms as the list scrolls, out over
 * 150 ms once it has been still for 500 ms */
#define FLOAT_FADE  150
#define FLOAT_STILL 500

typedef struct {
  double   y;              /* from the content's top, as last laid out */
  int      h;              /* the bubble's height, as last measured; < 0 before it was */
  gboolean day;            /* the first message of its day: the day's pill over it */
} Row;

typedef struct {
  GtkWidget *widget;       /* an VgBubble, or a day's pill */
  VgMessage *message;      /* what it shows (a pill: its day's first message), held; or NULL */
  guint      wanted;       /* the layout it was last wanted in */
  guint      placed;       /* the layout it was last put on screen in */
  double     y;            /* where, as last put */
} Slot;

typedef struct {
  guint    index;
  double   off;            /* the row's top this far below the view's top; with `bottom`, its bottom this far above
                            * the view's bottom */
  gboolean bottom;
} Anchor;

struct _VgMessageView {
  GtkWidget      parent;
  VgMessageList *messages;
  VgBubbleHost  *host;
  GtkAdjustment *vadjustment, *hadjustment;
  GArray        *rows;               /* Row, one for each message of the list */
  GArray        *bubbles, *days;     /* Slot */
  GHashTable    *bubble_of, *day_of; /* VgMessage → its slot's index + 1 */
  int            width;              /* the width rows are measured at */
  int            height;             /* the view's, as last laid out */
  int            day_h;              /* a day's pill's height at it */
  double         measured_sum;
  guint          measured_n;
  Anchor         anchor;             /* the row kept in place */
  Anchor         top;                /* the row at the view's top, as last laid out */
  double         value;              /* the adjustment's value, as last laid out or scrolled to */
  gboolean       configuring, anchor_moved;
  guint          layout;
  double         pad_top, pad_bottom;
  GtkWidget     *footer;             /* under the newest message (a channel's sponsored message), or NULL */
  int            footer_h;           /* its height at `width`, as last laid out */
  double         footer_y;           /* its top from the content's top */
  double         footer_top;         /* and on screen, as last laid out (G_MAXDOUBLE: none, or not laid out) */
  GtkWidget     *floating;           /* the day at the top while scrolling: a day's pill of its own */
  gint           floating_day;       /* vg_message_day's of what it shows; 0 none yet */
  double         floating_f;         /* its showing, 0..1 */
  VgTgAnim      *floating_anim;
  guint          floating_still;     /* the timeout that hides it */
  gboolean       floating_pinned;    /* in the top day's pill's place, as last laid out: not hidden then */
};

enum { PROP_0, PROP_HADJUSTMENT, PROP_VADJUSTMENT, PROP_HSCROLL_POLICY, PROP_VSCROLL_POLICY };

static GSList *all_views;          /* to lay out again when the text changes (vg_message_view_text_changed) */

G_DEFINE_FINAL_TYPE_WITH_CODE (VgMessageView, vg_message_view, GTK_TYPE_WIDGET,
                               G_IMPLEMENT_INTERFACE (GTK_TYPE_SCROLLABLE, NULL))

static Row *
row_at (VgMessageView *self, guint i)
{
  return &g_array_index (self->rows, Row, i);
}

static Slot *
slot_at (GArray *slots, guint i)
{
  return &g_array_index (slots, Slot, i);
}

/* a row's height on screen: its day's pill and its bubble, measured or the mean */
static double
row_height (VgMessageView *self, Row *r)
{
  double h = r->h >= 0 ? r->h : self->measured_n ? self->measured_sum / self->measured_n : ESTIMATE;

  return h + (r->day ? self->day_h : 0);
}

static void
set_day (VgMessageView *self, guint i)
{
  VgMessage *m = vg_message_list_get (self->messages, i);

  row_at (self, i)->day = i == 0 || vg_message_day (vg_message_list_get (self->messages, i - 1)) != vg_message_day (m);
}

/* ---- the model ---- */

static void
shift_anchor (Anchor *a, guint position, guint removed, guint added, guint n)
{
  if (a->index >= position + removed)
    a->index = a->index + added - removed;
  else if (a->index >= position)
    a->index = position;          /* its row went: the one in its place now */
  a->index = n ? MIN (a->index, n - 1) : 0;
}

static void
on_items_changed (GListModel *model, guint position, guint removed, guint added, VgMessageView *self)
{
  guint n;

  for (guint i = position; i < position + removed; i++)
    if (row_at (self, i)->h >= 0)
      {
        self->measured_sum -= row_at (self, i)->h;
        self->measured_n--;
      }
  g_array_remove_range (self->rows, position, removed);
  {
    g_autoptr (GArray) fresh = g_array_sized_new (FALSE, TRUE, sizeof (Row), added);

    g_array_set_size (fresh, added);
    for (guint i = 0; i < added; i++)
      g_array_index (fresh, Row, i).h = -1;
    g_array_insert_vals (self->rows, position, fresh->data, added);
  }
  n = self->rows->len;
  /* the days' firsts: the rows put in, and the one after them */
  for (guint i = position; i < n && i <= position + added; i++)
    set_day (self, i);
  if (!n)
    {
      self->anchor = self->top = (Anchor) { 0 };
      self->measured_sum = 0;
      self->measured_n = 0;
    }
  shift_anchor (&self->anchor, position, removed, added, n);
  shift_anchor (&self->top, position, removed, added, n);
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

/* ---- the slots ---- */

static Slot *
add_slot (VgMessageView *self, GArray *slots, gboolean bubble)
{
  Slot s = { bubble ? vg_bubble_new (self->host) : vg_day_header_new (), NULL, 0, 0 };

  /* under the floating date */
  gtk_widget_insert_before (s.widget, GTK_WIDGET (self), self->floating);
  gtk_widget_set_child_visible (s.widget, FALSE);
  g_array_append_val (slots, s);
  return slot_at (slots, slots->len - 1);
}

/* the slot to show `m` in `slots`: the one showing it, else the one wanted least lately (its message let go), else a
 * new one; *fresh set when it is not the one that showed it */
static Slot *
slot_for (VgMessageView *self, GArray *slots, GHashTable *of, VgMessage *m, gboolean bubble, gboolean *fresh)
{
  guint index = GPOINTER_TO_UINT (g_hash_table_lookup (of, m));
  Slot *s = NULL;

  *fresh = index == 0;
  if (index)
    return slot_at (slots, index - 1);
  for (guint i = 0; i < slots->len; i++)
    {
      Slot *t = slot_at (slots, i);

      if (t->wanted != self->layout && (!s || t->wanted < s->wanted))
        {
          s = t;
          index = i + 1;
        }
    }
  if (!s)
    {
      s = add_slot (self, slots, bubble);
      index = slots->len;
    }
  if (s->message)
    {
      g_hash_table_remove (of, s->message);
      g_object_unref (s->message);
    }
  s->message = g_object_ref (m);
  g_hash_table_insert (of, m, GUINT_TO_POINTER (index));
  return s;
}

static int
measure_height (GtkWidget *widget, int width)
{
  int h;

  gtk_widget_measure (widget, GTK_ORIENTATION_VERTICAL, width, NULL, &h, NULL, NULL);
  return h;
}

/* gives row i its bubble (bound, if it was not) and its day's pill, measured at the view's width; FALSE when it has
 * no bubble (none bound to it, and binding one not allowed); *changed set when its height changed */
static gboolean
want (VgMessageView *self, guint i, gboolean may_bind, guint *bound, gboolean *changed)
{
  VgMessage *m = vg_message_list_get (self->messages, i);
  Row *r = row_at (self, i);
  gboolean fresh;
  Slot *s;
  int h;

  if (!may_bind && !g_hash_table_contains (self->bubble_of, m))
    return FALSE;
  s = slot_for (self, self->bubbles, self->bubble_of, m, TRUE, &fresh);
  if (fresh)
    {
      vg_bubble_bind (VG_BUBBLE (s->widget), m);
      (*bound)++;
    }
  s->wanted = self->layout;
  h = measure_height (s->widget, self->width);
  if (r->h != h)
    {
      if (r->h < 0)
        {
          self->measured_sum += h;
          self->measured_n++;
        }
      else
        self->measured_sum += h - r->h;
      r->h = h;
      *changed = TRUE;
    }
  if (r->day)
    {
      s = slot_for (self, self->days, self->day_of, m, FALSE, &fresh);
      if (fresh)
        vg_day_header_set (s->widget, m->date);
      s->wanted = self->layout;
    }
  return TRUE;
}

/* a day's pill's height at `width` (all are one line) */
static int
day_height (VgMessageView *self, int width)
{
  /* the first one made, to measure (and shown later for a day) */
  if (!self->days->len)
    vg_day_header_set (add_slot (self, self->days, FALSE)->widget, 0);
  return measure_height (slot_at (self->days, 0)->widget, width);
}

/* ---- the layout ---- */

static void place_floating (VgMessageView *self, int width, double value, double scale);

/* the first row whose bottom is below `y` (or the last) */
static guint
row_below (VgMessageView *self, double y)
{
  guint lo = 0, hi = self->rows->len;

  while (lo < hi)
    {
      guint mid = (lo + hi) / 2;
      Row *r = row_at (self, mid);

      if (r->y + row_height (self, r) <= y)
        lo = mid + 1;
      else
        hi = mid;
    }
  return MIN (lo, self->rows->len - 1);
}

/* the rows' places, and the scroll value that keeps the anchor where it is on screen; `total` the content's height */
static double
place_rows (VgMessageView *self, int height, double *total)
{
  guint n = self->rows->len;
  Anchor *a = &self->anchor;
  double y = self->pad_top, value;
  Row *r;

  for (guint i = 0; i < n; i++)
    {
      r = row_at (self, i);
      r->y = y;
      y += row_height (self, r);
    }
  self->footer_y = y;
  y += self->footer ? self->footer_h : 0;
  *total = y + self->pad_bottom;
  r = row_at (self, a->index);
  if (a->bottom)
    value = r->y + row_height (self, r) + (a->index == n - 1 ? (self->footer ? self->footer_h : 0) + self->pad_bottom
                                                              : 0) + a->off - height;
  else
    value = r->y - a->off;
  return CLAMP (value, 0, MAX (0, *total - height));
}

static double
device_scale (GtkWidget *widget)
{
  GtkNative *native = gtk_widget_get_native (widget);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;

  return surface ? gdk_surface_get_scale (surface) : 1;
}

static void
put (GtkWidget *child, int width, int height, double y)
{
  gtk_widget_set_child_visible (child, TRUE);
  gtk_widget_allocate (child, width, height, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, (float) y)));
}

static void
hide_unplaced (VgMessageView *self, GArray *slots)
{
  for (guint i = 0; i < slots->len; i++)
    {
      Slot *s = slot_at (slots, i);

      if (s->placed != self->layout)
        gtk_widget_set_child_visible (s->widget, FALSE);
    }
}

static void
configure (VgMessageView *self, double value, double upper, int height)
{
  GtkAdjustment *adj = self->vadjustment;

  self->value = value;
  if (!adj)
    return;
  upper = MAX (upper, height);
  if (fabs (gtk_adjustment_get_value (adj) - value) < 0.001 && gtk_adjustment_get_upper (adj) == upper &&
      gtk_adjustment_get_page_size (adj) == height)
    return;
  self->configuring = TRUE;
  gtk_adjustment_configure (adj, value, 0, upper, 48, height * 0.9, height);
  self->configuring = FALSE;
}

static void
lay_out (VgMessageView *self, int width, int height)
{
  guint n = self->rows->len, bound = 0;
  double total, value = 0, margin = height / 2.0, scale = device_scale (GTK_WIDGET (self));

  self->layout++;
  /* another height: the night gradient's parts all change */
  if (height != self->height)
    {
      self->height = height;
      for (guint i = 0; i < self->bubbles->len; i++)
        slot_at (self->bubbles, i)->y = G_MAXDOUBLE;
    }
  if (width != self->width || self->day_h <= 0)
    {
      self->width = width;
      self->day_h = day_height (self, width);
    }
  self->footer_top = G_MAXDOUBLE;
  if (self->footer)
    {
      int min = 0;

      gtk_widget_measure (self->footer, GTK_ORIENTATION_VERTICAL, width, &min, &self->footer_h, NULL, NULL);
      self->footer_h = MAX (min, self->footer_h);
    }
  if (!n)
    {
      hide_unplaced (self, self->bubbles);
      hide_unplaced (self, self->days);
      if (self->footer)
        gtk_widget_set_child_visible (self->footer, FALSE);
      configure (self, 0, height, height);
      return;
    }
  self->anchor.index = MIN (self->anchor.index, n - 1);
  for (int pass = 0; pass < PASSES; pass++)
    {
      gboolean changed = FALSE;
      guint first, last;

      value = place_rows (self, height, &total);
      first = row_below (self, value - margin);
      for (last = first; last < n && row_at (self, last)->y < value + height + margin; last++)
        ;
      /* the bubbles already showing these rows are theirs: marked before any is taken for another row */
      for (guint i = first; i < last; i++)
        {
          VgMessage *message = vg_message_list_get (self->messages, i);
          guint index = GPOINTER_TO_UINT (g_hash_table_lookup (self->bubble_of, message));

          if (index)
            slot_at (self->bubbles, index - 1)->wanted = self->layout;
        }
      for (guint i = first; i < last; i++)
        {
          Row *r = row_at (self, i);
          gboolean shown = r->y < value + height && r->y + row_height (self, r) > value;

          want (self, i, shown || bound < NEW_A_FRAME, &bound, &changed);
        }
      if (!changed)
        break;
    }
  /* on screen, on whole device pixels (text drawn at a fraction of one would be rasterized again for it) */
  for (guint i = row_below (self, value - margin); i < n && row_at (self, i)->y < value + height + margin; i++)
    {
      VgMessage *m = vg_message_list_get (self->messages, i);
      guint index = GPOINTER_TO_UINT (g_hash_table_lookup (self->bubble_of, m));
      Row *r = row_at (self, i);
      double y = round ((r->y - value) * scale) / scale;
      Slot *s;

      if (!index || (s = slot_at (self->bubbles, index - 1))->wanted != self->layout)
        continue;
      if (r->day && (index = GPOINTER_TO_UINT (g_hash_table_lookup (self->day_of, m))))
        {
          Slot *d = slot_at (self->days, index - 1);

          measure_height (d->widget, width);
          put (d->widget, width, self->day_h, y);
          d->placed = self->layout;
          y += self->day_h;
        }
      put (s->widget, width, r->h, y);
      s->placed = self->layout;
      /* the night gradient: its part of it changes as it moves */
      if (s->y != y && vg_bubble_follows_view (s->widget))
        gtk_widget_queue_draw (s->widget);
      s->y = y;
    }
  hide_unplaced (self, self->bubbles);
  hide_unplaced (self, self->days);
  place_floating (self, width, value, scale);
  if (self->footer)
    {
      double y = round ((self->footer_y - value) * scale) / scale;

      if (y < height + margin && y + self->footer_h > -margin)
        {
          put (self->footer, width, self->footer_h, y);
          self->footer_top = y;
        }
      else
        gtk_widget_set_child_visible (self->footer, FALSE);
    }
  /* the row at the top, to scroll from; the anchor itself, unless it holds a row at the bottom */
  {
    guint i = row_below (self, value);

    self->top = (Anchor) { i, row_at (self, i)->y - value, FALSE };
    if (!self->anchor.bottom)
      self->anchor = self->top;
  }
  configure (self, value, total, height);
}

/* ---- the floating date ---- */

/* ChatActivity's updateMessagesVisiblePart: the day of the message at the top, under the header; pushed up by the next
 * day's pill as it comes. While the top day's own pill crosses the top the floating one takes its place, shown however
 * still the list is; at the oldest message loaded the own pill stays and the floating one goes. */
static void
place_floating (VgMessageView *self, int width, double value, double scale)
{
  double top = self->pad_top - PAD_TOP, y = top, own;
  guint n = self->rows->len, i, first, index;
  VgMessage *m;
  Slot *own_pill = NULL;

  self->floating_pinned = FALSE;
  if (!self->floating)
    return;
  if (!n)
    {
      gtk_widget_set_child_visible (self->floating, FALSE);
      return;
    }
  i = row_below (self, value + top);
  for (first = i; first > 0 && !row_at (self, first)->day; first--)
    ;
  own = row_at (self, first)->y - value;
  if ((index = GPOINTER_TO_UINT (g_hash_table_lookup (self->day_of, vg_message_list_get (self->messages, first)))) &&
      slot_at (self->days, index - 1)->placed == self->layout)
    own_pill = slot_at (self->days, index - 1);
  if (first == 0 && own + self->day_h > top)
    {
      vg_tg_anim_stop (self->floating_anim);
      g_clear_handle_id (&self->floating_still, g_source_remove);
      self->floating_f = 0;
    }
  else if (own + self->day_h > top)
    {
      /* crossing the top: pinned there */
      vg_tg_anim_stop (self->floating_anim);
      self->floating_f = 1;
      self->floating_pinned = TRUE;
    }
  if (self->floating_f <= 0)
    {
      gtk_widget_set_child_visible (self->floating, FALSE);
      return;
    }
  if (own_pill && own < top + 1)
    gtk_widget_set_child_visible (own_pill->widget, FALSE);
  m = vg_message_list_get (self->messages, i);
  if (vg_message_day (m) != self->floating_day)
    {
      self->floating_day = vg_message_day (m);
      vg_day_header_set (self->floating, m->date);
    }
  for (guint j = i + 1; j < n && row_at (self, j)->y - value < top + self->day_h; j++)
    if (row_at (self, j)->day)
      {
        y = row_at (self, j)->y - value - self->day_h;
        break;
      }
  measure_height (self->floating, width);
  put (self->floating, width, self->day_h, round (y * scale) / scale);
  gtk_widget_set_opacity (self->floating, self->floating_f);
}

static void
on_floating (VgTgAnim *anim, double value, gpointer data)
{
  VgMessageView *self = data;

  self->floating_f = value;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static gboolean
floating_still (gpointer data)
{
  VgMessageView *self = data;

  self->floating_still = 0;
  if (!self->floating_pinned)
    vg_tg_anim_start (self->floating_anim, self->floating_f, 0, (guint) (FLOAT_FADE * self->floating_f), 0,
                      VG_TG_DEFAULT);
  return G_SOURCE_REMOVE;
}

static void
show_floating (VgMessageView *self)
{
  if (!self->floating)
    {
      self->floating = vg_day_header_new ();
      gtk_widget_add_css_class (self->floating, "vg-day-floating");
      gtk_widget_set_can_target (self->floating, FALSE);
      gtk_widget_set_parent (self->floating, GTK_WIDGET (self));
      gtk_widget_set_child_visible (self->floating, FALSE);
      self->floating_anim = vg_tg_anim_new (GTK_WIDGET (self), on_floating, self);
    }
  if (self->floating_f < 1 && !(vg_tg_anim_is_running (self->floating_anim) &&
                                vg_tg_anim_get_to (self->floating_anim) == 1))
    vg_tg_anim_start (self->floating_anim, self->floating_f, 1, (guint) (FLOAT_FADE * (1 - self->floating_f)), 0,
                      VG_TG_DEFAULT);
  g_clear_handle_id (&self->floating_still, g_source_remove);
  self->floating_still = g_timeout_add (FLOAT_STILL, floating_still, self);
}

static void
vg_message_view_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  VgMessageView *self = VG_MESSAGE_VIEW (widget);

  /* the adjustment's handlers (the page's) can move the anchor (to the end, as the list grows there): laid out again
   * for it, as a queued allocation would be dropped now */
  for (int again = 0; again < 3; again++)
    {
      self->anchor_moved = FALSE;
      lay_out (self, width, height);
      if (!self->anchor_moved)
        break;
    }
}

static void
vg_message_view_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                         int *minimum_baseline, int *natural_baseline)
{
  /* across, a bubble's width (what GtkListView asked for its rows); along, nothing: the scroll view gives its own */
  *minimum = *natural = 0;
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *minimum = VG_BUBBLE_MIN_WIDTH;
      *natural = VG_BUBBLE_NATURAL_WIDTH;
    }
}

/* ---- scrolling ---- */

static void
on_value_changed (GtkAdjustment *adj, VgMessageView *self)
{
  double value;

  if (self->configuring)
    return;
  /* scrolled (a drag, a fling, the page): the row that was at the top moves with it, and is kept so */
  value = gtk_adjustment_get_value (adj);
  if (fabs (value - self->value) >= 1 && self->rows->len)
    show_floating (self);
  self->top.off -= value - self->value;
  self->value = value;
  self->anchor = self->top;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_message_view_scroll_to (VgMessageView *self, guint index, gboolean top)
{
  Anchor a = { index, 0, !top };

  if (index >= self->rows->len)
    return;
  if (self->anchor.index == a.index && self->anchor.off == a.off && self->anchor.bottom == a.bottom)
    return;
  self->anchor = a;
  self->anchor_moved = TRUE;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

static void
set_adjustment (VgMessageView *self, GtkAdjustment **slot, GtkAdjustment *adjustment)
{
  if (*slot && slot == &self->vadjustment)
    g_signal_handlers_disconnect_by_func (*slot, on_value_changed, self);
  g_clear_object (slot);
  if (adjustment)
    *slot = g_object_ref_sink (adjustment);
  if (*slot && slot == &self->vadjustment)
    {
      g_signal_connect (*slot, "value-changed", G_CALLBACK (on_value_changed), self);
      self->value = gtk_adjustment_get_value (*slot);
      gtk_widget_queue_allocate (GTK_WIDGET (self));
    }
}

/* ---- the object ---- */

static void
vg_message_view_set_property (GObject *object, guint id, const GValue *value, GParamSpec *pspec)
{
  VgMessageView *self = VG_MESSAGE_VIEW (object);

  switch (id)
    {
    case PROP_VADJUSTMENT:
      set_adjustment (self, &self->vadjustment, g_value_get_object (value));
      break;
    case PROP_HADJUSTMENT:
      set_adjustment (self, &self->hadjustment, g_value_get_object (value));
      break;
    case PROP_HSCROLL_POLICY:
    case PROP_VSCROLL_POLICY:
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
    }
}

static void
vg_message_view_get_property (GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
  VgMessageView *self = VG_MESSAGE_VIEW (object);

  switch (id)
    {
    case PROP_VADJUSTMENT:
      g_value_set_object (value, self->vadjustment);
      break;
    case PROP_HADJUSTMENT:
      g_value_set_object (value, self->hadjustment);
      break;
    case PROP_HSCROLL_POLICY:
    case PROP_VSCROLL_POLICY:
      g_value_set_enum (value, GTK_SCROLL_MINIMUM);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, id, pspec);
    }
}

static void
vg_message_view_dispose (GObject *object)
{
  VgMessageView *self = VG_MESSAGE_VIEW (object);
  GtkWidget *child;

  all_views = g_slist_remove (all_views, self);
  self->footer = NULL;     /* unparented with the other children */
  self->floating = NULL;
  g_clear_handle_id (&self->floating_still, g_source_remove);
  g_clear_pointer (&self->floating_anim, vg_tg_anim_free);
  set_adjustment (self, &self->vadjustment, NULL);
  set_adjustment (self, &self->hadjustment, NULL);
  if (self->messages)
    g_signal_handlers_disconnect_by_func (self->messages, on_items_changed, self);
  g_clear_object (&self->messages);
  while ((child = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (child);
  for (guint k = 0; k < 2; k++)
    {
      GArray *slots = k ? self->days : self->bubbles;

      for (guint i = 0; slots && i < slots->len; i++)
        g_clear_object (&slot_at (slots, i)->message);
    }
  g_clear_pointer (&self->bubbles, g_array_unref);
  g_clear_pointer (&self->days, g_array_unref);
  g_clear_pointer (&self->bubble_of, g_hash_table_unref);
  g_clear_pointer (&self->day_of, g_hash_table_unref);
  G_OBJECT_CLASS (vg_message_view_parent_class)->dispose (object);
}

static void
vg_message_view_finalize (GObject *object)
{
  VgMessageView *self = VG_MESSAGE_VIEW (object);

  g_array_unref (self->rows);
  G_OBJECT_CLASS (vg_message_view_parent_class)->finalize (object);
}

static void
vg_message_view_class_init (VgMessageViewClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = vg_message_view_dispose;
  object_class->finalize = vg_message_view_finalize;
  object_class->set_property = vg_message_view_set_property;
  object_class->get_property = vg_message_view_get_property;
  widget_class->measure = vg_message_view_measure;
  widget_class->size_allocate = vg_message_view_size_allocate;
  g_object_class_override_property (object_class, PROP_HADJUSTMENT, "hadjustment");
  g_object_class_override_property (object_class, PROP_VADJUSTMENT, "vadjustment");
  g_object_class_override_property (object_class, PROP_HSCROLL_POLICY, "hscroll-policy");
  g_object_class_override_property (object_class, PROP_VSCROLL_POLICY, "vscroll-policy");
  gtk_widget_class_set_css_name (widget_class, "vg-messages");
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_LIST);
}

static void
vg_message_view_init (VgMessageView *self)
{
  self->rows = g_array_new (FALSE, TRUE, sizeof (Row));
  self->bubbles = g_array_new (FALSE, TRUE, sizeof (Slot));
  self->days = g_array_new (FALSE, TRUE, sizeof (Slot));
  self->bubble_of = g_hash_table_new (NULL, NULL);
  self->day_of = g_hash_table_new (NULL, NULL);
  self->pad_top = PAD_TOP;
  self->pad_bottom = PAD_BOTTOM;
  self->footer_top = G_MAXDOUBLE;
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  all_views = g_slist_prepend (all_views, self);
}

GtkWidget *
vg_message_view_new (VgMessageList *messages, VgBubbleHost *host)
{
  VgMessageView *self = g_object_new (VG_TYPE_MESSAGE_VIEW, NULL);
  guint n = g_list_model_get_n_items (G_LIST_MODEL (messages));

  self->messages = g_object_ref (messages);
  self->host = host;
  g_signal_connect (messages, "items-changed", G_CALLBACK (on_items_changed), self);
  if (n)
    on_items_changed (G_LIST_MODEL (messages), 0, 0, n, self);
  return GTK_WIDGET (self);
}

void
vg_message_view_text_changed (void)
{
  for (GSList *l = all_views; l; l = l->next)
    {
      VgMessageView *self = l->data;

      /* every row measured again as it shows (the mean until then), the anchor's message kept where it is */
      for (guint i = 0; i < self->rows->len; i++)
        row_at (self, i)->h = -1;
      self->measured_sum = 0;
      self->measured_n = 0;
      self->day_h = 0;
      gtk_widget_queue_allocate (GTK_WIDGET (self));
    }
}

void
vg_message_view_set_insets (VgMessageView *self, double top, double bottom)
{
  g_return_if_fail (VG_IS_MESSAGE_VIEW (self));
  if (self->pad_top == PAD_TOP + top && self->pad_bottom == PAD_BOTTOM + bottom)
    return;
  self->pad_top = PAD_TOP + top;
  self->pad_bottom = PAD_BOTTOM + bottom;
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

void
vg_message_view_set_footer (VgMessageView *self, GtkWidget *footer)
{
  g_return_if_fail (VG_IS_MESSAGE_VIEW (self));
  g_return_if_fail (footer == NULL || GTK_IS_WIDGET (footer));
  if (self->footer == footer)
    return;
  if (self->footer)
    gtk_widget_unparent (self->footer);
  self->footer = footer;
  self->footer_h = 0;
  self->footer_top = G_MAXDOUBLE;
  if (footer)
    {
      gtk_widget_insert_before (footer, GTK_WIDGET (self), self->floating);
      gtk_widget_set_child_visible (footer, FALSE);
    }
  gtk_widget_queue_allocate (GTK_WIDGET (self));
}

GtkWidget *
vg_message_view_get_footer (VgMessageView *self)
{
  g_return_val_if_fail (VG_IS_MESSAGE_VIEW (self), NULL);
  return self->footer;
}

double
vg_message_view_get_footer_top (VgMessageView *self)
{
  g_return_val_if_fail (VG_IS_MESSAGE_VIEW (self), G_MAXDOUBLE);
  return self->footer ? self->footer_top : G_MAXDOUBLE;
}
