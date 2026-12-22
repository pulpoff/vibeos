/* PdfView: see pdf-view.h */
#include "pdf-view.h"

#include <glib/gi18n.h>
#include <math.h>
#include <spongy-gtk.h>
#include <vibeos.h>

#include "pdf-style.h"

#define BASE_MAX_PIXELS   2400000.0  /* a page drawn whole at most this large; sharper is the part on the screen */
#define CACHE_BYTES       (128 * 1024 * 1024)
#define DETAIL_SLACK      1.15       /* the whole page's drawing shown this much enlarged: the part on the screen
                                        is drawn again */
#define DETAIL_MS         140        /* the pages still this long before the part on the screen is drawn */
#define SETTLE_MS         350
#define TEXT_MS           500        /* on a page this long before its text is read for screen readers */
#define DESCRIPTION_MAX   3000       /* characters of a page's text in its description */
#define DOUBLE_TAP_ZOOM   2.5
#define ZOOM_MS           250
#define SNAP_MS           260
#define MIN_FLING         150        /* px/s */
#define PAGE_FLING        350        /* px/s: page by page, a swipe this fast goes on to the next page */
#define KEY_STEP          56
#define OVERPULL          0.22       /* page by page, zoomed in: pulled past the screen's edge this share of the
                                        window, the next page comes */
#define REFLOW_MS         150        /* a book laid out again once the view's size has stayed this long */

typedef struct {
  GdkTexture *texture;
  int width, height;
  GCancellable *pending;
  int pending_width, pending_height;
  guint64 used;
} Base;

typedef struct {
  GdkTexture *texture;
  double zoom;                   /* the zoom it was drawn for */
  PdfBox rect;                   /* where it goes in the content at that zoom */
  GCancellable *pending;
  double pending_zoom;
  PdfBox pending_rect;
} Detail;

typedef enum {
  ANIM_NONE,
  ANIM_SCROLL,
  ANIM_ZOOM,
} AnimKind;

struct _PdfView {
  GtkWidget parent;
  PdfDoc *doc;
  PdfLayout *layout;
  GCancellable *cancel;          /* everything asked of the document; cancelled when the view goes */
  double sx, sy;
  int width, height;
  int inset_top, inset_bottom;
  gboolean place_pending;
  PdfPlace pending;
  PdfColors colors;
  int page;

  GHashTable *bases, *details;
  guint64 frame;
  gsize cache_bytes;
  guint requests_idle, detail_timeout, settle_timeout, text_timeout, tap_timeout, reflow_timeout;
  double em;                     /* a book's text */
  char *css;
  double position;               /* a book's place while it is laid out again */
  double anchor_sx, anchor_sy;   /* the scroll that showed it after: unmoved since, the same words are kept, not the
                                    top of their page (a size changed twice drifts no page back) */
  gboolean anchored;
  gulong layout_changing, layout_changed;

  GHashTable *hits;
  int hit_page, hit_index;

  GtkGesture *drag, *pinch, *click;
  gboolean dragging, pinching, pinched, stopped;
  double drag_sx, drag_sy;
  int drag_slot;
  SpongyVelocity velocity;
  double pinch_zoom, pinch_cx, pinch_cy;
  double tap_x, tap_y;
  double wheel;

  VibeosAnim *anim;
  AnimKind anim_kind;
  double from_sx, from_sy, to_sx, to_sy;
  double from_zoom, to_zoom, focus_x, focus_y, focus_cx, focus_cy;
};

enum {
  SIGNAL_PAGE_CHANGED,
  SIGNAL_SETTLED,
  SIGNAL_TAPPED,
  SIGNAL_LINK,
  SIGNAL_RELAID_OUT,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

G_DEFINE_FINAL_TYPE (PdfView, pdf_view, GTK_TYPE_WIDGET)

static void
base_free (Base *base)
{
  if (base->pending)
    g_cancellable_cancel (base->pending);
  g_clear_object (&base->pending);
  g_clear_object (&base->texture);
  g_free (base);
}

static void
detail_free (Detail *detail)
{
  if (detail->pending)
    g_cancellable_cancel (detail->pending);
  g_clear_object (&detail->pending);
  g_clear_object (&detail->texture);
  g_free (detail);
}

static double
device_scale (PdfView *self)
{
  return MAX (vibeos_device_scale (GTK_WIDGET (self)), 1);
}

static gboolean
has_pages (PdfView *self)
{
  return self->doc && pdf_doc_get_n_pages (self->doc) > 0 && self->width > 0;
}

/* ---- drawing the pages ---------------------------------------------------------------------------------------- */

static void schedule_requests (PdfView *self);

/* the size a page is drawn whole at: as it fits the window (at zoom 1), at most BASE_MAX_PIXELS */
static void
base_size (PdfView *self, int page, int *width, int *height)
{
  PdfBox b;
  double scale = device_scale (self), zoom = pdf_layout_get_zoom (self->layout), w, h;

  pdf_layout_get_box (self->layout, page, &b);
  w = b.width / zoom * scale;
  h = b.height / zoom * scale;
  if (w * h > BASE_MAX_PIXELS)
    {
      double f = sqrt (BASE_MAX_PIXELS / (w * h));

      w *= f;
      h *= f;
    }
  *width = MAX (1, (int) round (w));
  *height = MAX (1, (int) round (h));
}

typedef struct {
  PdfView *view;
  int page;
  GCancellable *cancellable;
} Request;

static void
evict (PdfView *self)
{
  while (self->cache_bytes > CACHE_BYTES)
    {
      GHashTableIter iter;
      gpointer key, value;
      int oldest = -1;
      guint64 used = G_MAXUINT64;

      g_hash_table_iter_init (&iter, self->bases);
      while (g_hash_table_iter_next (&iter, &key, &value))
        {
          Base *base = value;

          if (base->texture && base->used < used && base->used + 1 < self->frame)
            {
              used = base->used;
              oldest = GPOINTER_TO_INT (key);
            }
        }
      if (oldest < 0)
        break;
      {
        Base *base = g_hash_table_lookup (self->bases, GINT_TO_POINTER (oldest));

        self->cache_bytes -= (gsize) base->width * base->height * 4;
        g_hash_table_remove (self->bases, GINT_TO_POINTER (oldest));
      }
    }
}

static void
on_base (GdkTexture *texture, gpointer data)
{
  Request *r = data;
  PdfView *self = r->view;
  Base *base = g_hash_table_lookup (self->bases, GINT_TO_POINTER (r->page));

  if (base && base->pending == r->cancellable)
    {
      g_clear_object (&base->pending);
      if (texture)
        {
          if (base->texture)
            self->cache_bytes -= (gsize) base->width * base->height * 4;
          g_set_object (&base->texture, texture);
          base->width = base->pending_width;
          base->height = base->pending_height;
          base->used = self->frame;
          self->cache_bytes += (gsize) base->width * base->height * 4;
          evict (self);
          gtk_widget_queue_draw (GTK_WIDGET (self));
        }
    }
  g_object_unref (r->cancellable);
  g_free (r);
}

static void
request_base (PdfView *self, int page, PdfPriority priority)
{
  Base *base = g_hash_table_lookup (self->bases, GINT_TO_POINTER (page));
  Request *r;
  int w, h;

  if (page < 0 || page >= pdf_doc_get_n_pages (self->doc))
    return;
  base_size (self, page, &w, &h);
  if (!base)
    {
      base = g_new0 (Base, 1);
      g_hash_table_insert (self->bases, GINT_TO_POINTER (page), base);
    }
  base->used = self->frame;
  /* drawn at this size already (within a pixel or two), or on its way */
  if (base->texture && abs (base->width - w) <= 2 && abs (base->height - h) <= 2)
    return;
  if (base->pending && base->pending_width == w && base->pending_height == h)
    return;
  if (base->pending)
    g_cancellable_cancel (base->pending);
  g_clear_object (&base->pending);
  base->pending = g_cancellable_new ();
  base->pending_width = w;
  base->pending_height = h;
  r = g_new0 (Request, 1);
  r->view = self;
  r->page = page;
  r->cancellable = g_object_ref (base->pending);
  pdf_doc_render (self->doc, page, w, h, 0, 0, w, h, priority, base->pending, on_base, r);
}

static void
on_detail (GdkTexture *texture, gpointer data)
{
  Request *r = data;
  PdfView *self = r->view;
  Detail *detail = g_hash_table_lookup (self->details, GINT_TO_POINTER (r->page));

  if (detail && detail->pending == r->cancellable)
    {
      g_clear_object (&detail->pending);
      if (texture)
        {
          g_set_object (&detail->texture, texture);
          detail->zoom = detail->pending_zoom;
          detail->rect = detail->pending_rect;
          gtk_widget_queue_draw (GTK_WIDGET (self));
        }
    }
  g_object_unref (r->cancellable);
  g_free (r);
}

/* the part of a page on the screen, at the screen's sharpness, when the page's whole drawing is shown enlarged */
static void
request_detail (PdfView *self, int page)
{
  Base *base = g_hash_table_lookup (self->bases, GINT_TO_POINTER (page));
  Detail *detail = g_hash_table_lookup (self->details, GINT_TO_POINTER (page));
  double scale = device_scale (self), zoom = pdf_layout_get_zoom (self->layout);
  double x0, y0, x1, y1;
  int full_w, full_h, px, py, pw, ph, bw, bh;
  PdfBox b, rect;
  Request *r;

  pdf_layout_get_box (self->layout, page, &b);
  base_size (self, page, &bw, &bh);
  if (b.width * scale <= (base ? MAX (base->width, bw) : bw) * DETAIL_SLACK)
    {
      g_hash_table_remove (self->details, GINT_TO_POINTER (page));
      return;
    }
  x0 = MAX (b.x, self->sx);
  y0 = MAX (b.y, self->sy);
  x1 = MIN (b.x + b.width, self->sx + self->width);
  y1 = MIN (b.y + b.height, self->sy + self->height);
  if (x1 <= x0 || y1 <= y0)
    return;
  full_w = (int) round (b.width * scale);
  full_h = (int) round (b.height * scale);
  px = (int) floor ((x0 - b.x) * scale);
  py = (int) floor ((y0 - b.y) * scale);
  pw = MIN ((int) ceil ((x1 - b.x) * scale), full_w) - px;
  ph = MIN ((int) ceil ((y1 - b.y) * scale), full_h) - py;
  if (pw <= 0 || ph <= 0)
    return;
  rect = (PdfBox) { b.x + px / scale, b.y + py / scale, pw / scale, ph / scale };
  if (!detail)
    {
      detail = g_new0 (Detail, 1);
      g_hash_table_insert (self->details, GINT_TO_POINTER (page), detail);
    }
  if (detail->texture && detail->zoom == zoom && !memcmp (&detail->rect, &rect, sizeof rect))
    return;
  if (detail->pending && detail->pending_zoom == zoom && !memcmp (&detail->pending_rect, &rect, sizeof rect))
    return;
  if (detail->pending)
    g_cancellable_cancel (detail->pending);
  g_clear_object (&detail->pending);
  detail->pending = g_cancellable_new ();
  detail->pending_zoom = zoom;
  detail->pending_rect = rect;
  r = g_new0 (Request, 1);
  r->view = self;
  r->page = page;
  r->cancellable = g_object_ref (detail->pending);
  pdf_doc_render (self->doc, page, full_w, full_h, px, py, pw, ph, PDF_PRIORITY_VISIBLE, detail->pending,
                  on_detail, r);
}

static gboolean
on_detail_timeout (gpointer data)
{
  PdfView *self = data;
  int first, last;

  self->detail_timeout = 0;
  if (!has_pages (self) || self->pinching || self->dragging || vibeos_anim_is_running (self->anim))
    return G_SOURCE_REMOVE;
  if (pdf_layout_get_visible (self->layout, self->sx, self->sy, &first, &last))
    {
      GHashTableIter iter;
      gpointer key;

      /* the parts of pages no longer on the screen go */
      g_hash_table_iter_init (&iter, self->details);
      while (g_hash_table_iter_next (&iter, &key, NULL))
        if (GPOINTER_TO_INT (key) < first || GPOINTER_TO_INT (key) > last)
          g_hash_table_iter_remove (&iter);
      for (int i = first; i <= last; i++)
        request_detail (self, i);
    }
  return G_SOURCE_REMOVE;
}

static gboolean
on_requests_idle (gpointer data)
{
  PdfView *self = data;
  int first, last, n;

  self->requests_idle = 0;
  if (!has_pages (self))
    return G_SOURCE_REMOVE;
  n = pdf_doc_get_n_pages (self->doc);
  if (pdf_layout_get_visible (self->layout, self->sx, self->sy, &first, &last))
    {
      for (int i = first; i <= last; i++)
        request_base (self, i, PDF_PRIORITY_VISIBLE);
      /* the pages either side, for the next swipe */
      for (int i = 1; i <= 2; i++)
        {
          if (last + i < n)
            request_base (self, last + i, PDF_PRIORITY_NEAR);
          if (first - i >= 0)
            request_base (self, first - i, PDF_PRIORITY_NEAR);
        }
    }
  g_clear_handle_id (&self->detail_timeout, g_source_remove);
  self->detail_timeout = g_timeout_add (DETAIL_MS, on_detail_timeout, self);
  return G_SOURCE_REMOVE;
}

static void
schedule_requests (PdfView *self)
{
  if (!self->requests_idle)
    self->requests_idle = g_idle_add_full (G_PRIORITY_DEFAULT_IDLE, on_requests_idle, self, NULL);
}

static void
clear_cache (PdfView *self)
{
  g_hash_table_remove_all (self->bases);
  g_hash_table_remove_all (self->details);
  self->cache_bytes = 0;
}

/* ---- where the reader is --------------------------------------------------------------------------------------- */

static void
on_text (PdfDoc *doc, int page, const char *text, gpointer data)
{
  PdfView *self = data;
  g_autofree char *short_text = NULL;

  if (page != self->page)
    return;
  if (g_utf8_strlen (text, -1) > DESCRIPTION_MAX)
    short_text = g_utf8_substring (text, 0, DESCRIPTION_MAX);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION,
                                  short_text ? short_text : text, -1);
}

static gboolean
on_text_timeout (gpointer data)
{
  PdfView *self = data;

  self->text_timeout = 0;
  if (has_pages (self))
    pdf_doc_text (self->doc, self->page, PDF_PRIORITY_NEAR, self->cancel, on_text, self);
  return G_SOURCE_REMOVE;
}

static void
update_label (PdfView *self)
{
  g_autofree char *label = NULL;
  const char *name = self->doc ? pdf_doc_get_page_label (self->doc, self->page) : NULL;
  int n = self->doc ? pdf_doc_get_n_pages (self->doc) : 0;

  if (n == 0)
    return;
  /* Translators: the page shown, for screen readers: "Page 3 of 12" */
  if (!name)
    label = g_strdup_printf (_("Page %d of %d"), self->page + 1, n);
  else
    /* Translators: a page with a label of its own (a book's "iv"): "Page iv (4 of 12)" */
    label = g_strdup_printf (_("Page %s (%d of %d)"), name, self->page + 1, n);
  gtk_accessible_update_property (GTK_ACCESSIBLE (self), GTK_ACCESSIBLE_PROPERTY_LABEL, label,
                                  GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, "", -1);
}

static gboolean
on_settle_timeout (gpointer data)
{
  PdfView *self = data;

  self->settle_timeout = 0;
  if (self->dragging || self->pinching || vibeos_anim_is_running (self->anim))
    return G_SOURCE_REMOVE;
  g_signal_emit (self, signals[SIGNAL_SETTLED], 0);
  return G_SOURCE_REMOVE;
}

static void
settle_soon (PdfView *self)
{
  g_clear_handle_id (&self->settle_timeout, g_source_remove);
  self->settle_timeout = g_timeout_add (SETTLE_MS, on_settle_timeout, self);
}

/* after any move: the pages to draw, the page the reader is on */
static void
moved (PdfView *self)
{
  int page;

  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (!has_pages (self))
    return;
  schedule_requests (self);
  page = pdf_layout_get_current (self->layout, self->sx, self->sy);
  if (page != self->page)
    {
      self->page = page;
      update_label (self);
      g_clear_handle_id (&self->text_timeout, g_source_remove);
      self->text_timeout = g_timeout_add (TEXT_MS, on_text_timeout, self);
      g_signal_emit (self, signals[SIGNAL_PAGE_CHANGED], 0, page);
    }
}

static void
scroll_to (PdfView *self, double x, double y)
{
  pdf_layout_clamp (self->layout, &x, &y);
  self->sx = x;
  self->sy = y;
  moved (self);
}

static void
stop_anim (PdfView *self)
{
  vibeos_anim_stop (self->anim);
  self->anim_kind = ANIM_NONE;
}

static void
on_anim (VibeosAnim *anim, double t, gpointer data)
{
  PdfView *self = data;

  if (self->anim_kind == ANIM_SCROLL)
    {
      self->sx = self->from_sx + (self->to_sx - self->from_sx) * t;
      self->sy = self->from_sy + (self->to_sy - self->from_sy) * t;
      moved (self);
    }
  else if (self->anim_kind == ANIM_ZOOM)
    {
      double zoom = self->from_zoom + (self->to_zoom - self->from_zoom) * t, x, y;
      int slot = pdf_layout_get_slot (self->layout, self->page);

      pdf_layout_set_zoom (self->layout, zoom);
      /* the point zoomed round stays where it was on the screen, as far as the edges let it */
      x = self->focus_cx * zoom - self->focus_x;
      y = self->focus_cy * zoom - self->focus_y;
      if (pdf_layout_get_paged (self->layout))
        pdf_layout_clamp_to_slot (self->layout, slot, &x, &y);
      else
        pdf_layout_clamp (self->layout, &x, &y);
      self->sx = x;
      self->sy = y;
      moved (self);
    }
  if (!vibeos_anim_is_running (anim))
    {
      self->anim_kind = ANIM_NONE;
      settle_soon (self);
      schedule_requests (self);
    }
}

static void
animate_scroll (PdfView *self, double x, double y, guint ms, SpongyCurve curve)
{
  stop_anim (self);
  pdf_layout_clamp (self->layout, &x, &y);
  if (ms == 0 || (fabs (x - self->sx) < 0.5 && fabs (y - self->sy) < 0.5))
    {
      scroll_to (self, x, y);
      settle_soon (self);
      return;
    }
  self->anim_kind = ANIM_SCROLL;
  self->from_sx = self->sx;
  self->from_sy = self->sy;
  self->to_sx = x;
  self->to_sy = y;
  vibeos_anim_start (self->anim, 0, 1, ms, 0, curve);
}

/* zooms to `zoom` round the window's point (`fx`, `fy`) */
static void
animate_zoom (PdfView *self, double zoom, double fx, double fy, guint ms)
{
  double z = pdf_layout_get_zoom (self->layout);

  stop_anim (self);
  zoom = CLAMP (zoom, PDF_LAYOUT_MIN_ZOOM, PDF_LAYOUT_MAX_ZOOM);
  self->anim_kind = ANIM_ZOOM;
  self->from_zoom = z;
  self->to_zoom = zoom;
  self->focus_x = fx;
  self->focus_y = fy;
  self->focus_cx = (self->sx + fx) / z;
  self->focus_cy = (self->sy + fy) / z;
  if (ms == 0)
    {
      on_anim (self->anim, 1, self);
      self->anim_kind = ANIM_NONE;
      settle_soon (self);
      return;
    }
  vibeos_anim_start (self->anim, 0, 1, ms, 0, SPONGY_FAST_OUT_SLOW_IN);
}

/* the layout changed (the window's size, the bars, spreads, the way of reading): the same place shown again */
static void
relayout (PdfView *self, double width, double height, int top, int bottom)
{
  PdfPlace place;
  double x, y;

  if (self->place_pending || !has_pages (self))
    {
      pdf_layout_set_viewport (self->layout, width, height, top, bottom);
      return;
    }
  stop_anim (self);
  pdf_layout_get_place (self->layout, self->sx, self->sy, &place);
  pdf_layout_set_viewport (self->layout, width, height, top, bottom);
  pdf_layout_scroll_for (self->layout, &place, &x, &y);
  self->sx = x;
  self->sy = y;
  g_hash_table_remove_all (self->details);
  moved (self);
}

/* ---- a book laid out to the view -------------------------------------------------------------------------------- */

static gboolean
is_book (PdfView *self)
{
  return self->doc && pdf_doc_is_reflowable (self->doc);
}

/* the book laid out to the view's room and the text, if it is not already */
static gboolean
on_reflow_timeout (gpointer data)
{
  PdfView *self = data;
  const PdfReflow *now;
  PdfReflow reflow = { 0 };

  self->reflow_timeout = 0;
  if (!is_book (self) || self->width <= 0)
    return G_SOURCE_REMOVE;
  now = pdf_doc_get_reflow (self->doc);
  pdf_style_page (self->width, self->height, self->inset_top, self->inset_bottom,
                  pdf_layout_get_spreads (self->layout), &reflow.width, &reflow.height);
  /* a little more room (full screen) keeps the pages as they are */
  if (!pdf_style_page_changed (now->width, now->height, reflow.width, reflow.height))
    {
      reflow.width = now->width;
      reflow.height = now->height;
    }
  reflow.em = self->em > 0 ? self->em : now->em;
  reflow.css = self->css ? self->css : now->css;
  pdf_doc_relayout (self->doc, &reflow);
  return G_SOURCE_REMOVE;
}

static void
reflow_soon (PdfView *self)
{
  if (!is_book (self))
    return;
  g_clear_handle_id (&self->reflow_timeout, g_source_remove);
  self->reflow_timeout = g_timeout_add (REFLOW_MS, on_reflow_timeout, self);
}

static void
on_layout_changing (PdfDoc *doc, PdfView *self)
{
  PdfPlace place;

  if (self->anchored && self->sx == self->anchor_sx && self->sy == self->anchor_sy)
    return;
  pdf_view_get_place (self, &place);
  self->position = pdf_doc_position (doc, place.page, MAX (place.y, 0));
  self->anchored = FALSE;
}

static void
on_layout_changed (PdfDoc *doc, PdfView *self)
{
  int n = pdf_doc_get_n_pages (doc);
  g_autofree double *sizes = g_new (double, 2 * MAX (n, 1));
  PdfPlace place = { 0, 0, 0.5 };

  stop_anim (self);
  clear_cache (self);
  pdf_view_clear_hits (self);
  for (int i = 0; i < n; i++)
    pdf_doc_get_page_size (doc, i, &sizes[2 * i], &sizes[2 * i + 1]);
  pdf_layout_set_pages (self->layout, n, sizes);
  pdf_layout_set_right_to_left (self->layout, pdf_doc_is_right_to_left (doc));
  pdf_doc_find_position (doc, self->position, &place.page, &place.y);
  /* page by page, the page the words are on, from its top */
  if (pdf_layout_get_paged (self->layout))
    place.y = 0;
  self->page = -1;
  if (self->place_pending || self->width <= 0)
    {
      self->pending = place;
      self->place_pending = TRUE;
    }
  else
    {
      double x, y;

      pdf_layout_scroll_for (self->layout, &place, &x, &y);
      self->sx = x;
      self->sy = y;
      moved (self);
      settle_soon (self);
      self->anchor_sx = self->sx;
      self->anchor_sy = self->sy;
      self->anchored = TRUE;
    }
  g_signal_emit (self, signals[SIGNAL_RELAID_OUT], 0);
}

/* ---- the widget ------------------------------------------------------------------------------------------------ */

static void
pdf_view_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  PdfView *self = PDF_VIEW (widget);
  gboolean first = self->width == 0;

  if (width == self->width && height == self->height)
    return;
  reflow_soon (self);
  /* the place kept is that of the old size, made before the new size is taken */
  if (!first)
    relayout (self, width, height, self->inset_top, self->inset_bottom);
  self->width = width;
  self->height = height;
  if (first || self->place_pending)
    {
      pdf_layout_set_viewport (self->layout, width, height, self->inset_top, self->inset_bottom);
      if (self->place_pending && has_pages (self))
        {
          double x, y;

          self->place_pending = FALSE;
          pdf_layout_scroll_for (self->layout, &self->pending, &x, &y);
          self->sx = x;
          self->sy = y;
          self->page = -1;
        }
      moved (self);
    }
}

/* dark pages: white to a dark grey, black to a light one, every hue kept (turned round, then its hue turned half a
 * circle back); sepia: white to cream. GTK's colour matrix takes its floats with the input colour's channels as
 * the rows. */
static void
colors_matrix (PdfColors colors, graphene_matrix_t *matrix, graphene_vec4_t *offset)
{
  /* the hue turned 180°, the luminance kept */
  static const float hue[3][3] = {
    { -0.574f, 1.430f, 0.144f },
    { 0.426f, 0.430f, 0.144f },
    { 0.426f, 1.430f, -0.856f },
  };
  float m[16] = { 0 };

  if (colors == PDF_COLORS_DARK)
    {
      const float light = 0.88f, dark = 0.11f, k = light - dark;

      /* out = light - k * hue · in: white (whose hue · in is white) to `dark`, black to `light` */
      for (int out = 0; out < 3; out++)
        for (int in = 0; in < 3; in++)
          m[in * 4 + out] = -k * hue[out][in];
      m[15] = 1;
      graphene_vec4_init (offset, light, light, light, 0);
    }
  else
    {
      m[0] = 1.0f;
      m[5] = 0.94f;
      m[10] = 0.82f;
      m[15] = 1;
      graphene_vec4_init (offset, 0, 0, 0, 0);
    }
  graphene_matrix_init_from_float (matrix, m);
}

static void
snapshot_hits (PdfView *self, GtkSnapshot *snapshot, int page, const PdfBox *b)
{
  GPtrArray *hits = g_hash_table_lookup (self->hits, GINT_TO_POINTER (page));
  double pw, ph, kx, ky;
  GdkRGBA other = vibeos_color_alpha (VIBEOS_TERTIARY, 0.32f), current = vibeos_color_alpha (VIBEOS_PRIMARY, 0.45f);
  GdkRGBA line = vibeos_color (VIBEOS_PRIMARY);

  if (!hits)
    return;
  pdf_doc_get_page_size (self->doc, page, &pw, &ph);
  kx = b->width / pw;
  ky = b->height / ph;
  for (guint i = 0; i < hits->len; i++)
    {
      GArray *rects = hits->pdata[i];
      gboolean is_current = page == self->hit_page && (int) i == self->hit_index;

      for (guint k = 0; k < rects->len; k++)
        {
          PdfRect *r = &g_array_index (rects, PdfRect, k);
          GskRoundedRect rr;
          graphene_rect_t rect = GRAPHENE_RECT_INIT (b->x - self->sx + r->x * kx - 1, b->y - self->sy + r->y * ky - 1,
                                                     r->width * kx + 2, r->height * ky + 2);

          gsk_rounded_rect_init_from_rect (&rr, &rect, 3);
          gtk_snapshot_push_rounded_clip (snapshot, &rr);
          gtk_snapshot_append_color (snapshot, is_current ? &current : &other, &rect);
          gtk_snapshot_pop (snapshot);
          if (is_current)
            {
              const GdkRGBA lines[4] = { line, line, line, line };
              const float widths[4] = { 2, 2, 2, 2 };

              gtk_snapshot_append_border (snapshot, &rr, widths, lines);
            }
        }
    }
}

static void
pdf_view_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PdfView *self = PDF_VIEW (widget);
  double scale = device_scale (self), zoom;
  GdkRGBA background = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST), paper = { 1, 1, 1, 1 };
  int first, last;

  if (self->colors == PDF_COLORS_DARK && !vibeos_theme_get_dark (vibeos_theme_get_default ()))
    background = (GdkRGBA) { 0.07f, 0.07f, 0.08f, 1 };
  else if (self->colors == PDF_COLORS_DARK)
    background = vibeos_color (VIBEOS_SURFACE_CONTAINER_LOWEST);
  gtk_snapshot_append_color (snapshot, &background, &GRAPHENE_RECT_INIT (0, 0, self->width, self->height));
  if (!has_pages (self) || !pdf_layout_get_visible (self->layout, self->sx, self->sy, &first, &last))
    return;
  self->frame++;
  zoom = pdf_layout_get_zoom (self->layout);
  if (self->colors != PDF_COLORS_ORIGINAL)
    {
      graphene_matrix_t matrix;
      graphene_vec4_t offset;

      colors_matrix (self->colors, &matrix, &offset);
      gtk_snapshot_push_color_matrix (snapshot, &matrix, &offset);
    }
  for (int i = first; i <= last; i++)
    {
      Base *base = g_hash_table_lookup (self->bases, GINT_TO_POINTER (i));
      Detail *detail = g_hash_table_lookup (self->details, GINT_TO_POINTER (i));
      PdfBox b;
      graphene_rect_t rect;
      double x0, y0, x1, y1;

      pdf_layout_get_box (self->layout, i, &b);
      /* on whole screen pixels, so the page's drawing is not blurred by half a pixel */
      x0 = round ((b.x - self->sx) * scale) / scale;
      y0 = round ((b.y - self->sy) * scale) / scale;
      x1 = round ((b.x + b.width - self->sx) * scale) / scale;
      y1 = round ((b.y + b.height - self->sy) * scale) / scale;
      rect = GRAPHENE_RECT_INIT (x0, y0, x1 - x0, y1 - y0);
      gtk_snapshot_append_color (snapshot, &paper, &rect);
      if (base)
        {
          base->used = self->frame;
          if (base->texture)
            gtk_snapshot_append_scaled_texture (snapshot, base->texture, GSK_SCALING_FILTER_LINEAR, &rect);
        }
      if (detail && detail->texture)
        {
          double k = zoom / detail->zoom;
          double dx = round ((detail->rect.x * k - self->sx) * scale) / scale;
          double dy = round ((detail->rect.y * k - self->sy) * scale) / scale;

          gtk_snapshot_push_clip (snapshot, &rect);
          gtk_snapshot_append_scaled_texture (snapshot, detail->texture,
                                              k == 1 ? GSK_SCALING_FILTER_NEAREST : GSK_SCALING_FILTER_LINEAR,
                                              &GRAPHENE_RECT_INIT (dx, dy, detail->rect.width * k,
                                                                   detail->rect.height * k));
          gtk_snapshot_pop (snapshot);
        }
    }
  if (self->colors != PDF_COLORS_ORIGINAL)
    gtk_snapshot_pop (snapshot);
  for (int i = first; i <= last; i++)
    {
      PdfBox b;

      pdf_layout_get_box (self->layout, i, &b);
      snapshot_hits (self, snapshot, i, &b);
    }
}

static void
pdf_view_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                  int *minimum_baseline, int *natural_baseline)
{
  *minimum = 0;
  *natural = 200;
}

/* ---- touch, mouse and keys ------------------------------------------------------------------------------------ */

static double
event_ms (GtkGesture *gesture)
{
  return gtk_event_controller_get_current_event_time (GTK_EVENT_CONTROLLER (gesture));
}

static int
slot_now (PdfView *self)
{
  return pdf_layout_get_slot (self->layout, pdf_layout_get_current (self->layout, self->sx, self->sy));
}

static void
drag_begin (GtkGestureDrag *drag, double x, double y, PdfView *self)
{
  if (!has_pages (self))
    {
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  self->dragging = FALSE;
  self->pinched = self->pinching;
  self->drag_sx = self->sx;
  self->drag_sy = self->sy;
  self->drag_slot = slot_now (self);
  spongy_velocity_clear (&self->velocity);
  spongy_velocity_add (&self->velocity, event_ms (GTK_GESTURE (drag)), x, y);
}

/* page by page, zoomed in: the scroll held in its screen, pulled past an edge only a little */
static double
pull (double value, double lo, double hi, double span)
{
  if (value < lo)
    return lo - span * spongy_edge_damp ((lo - value) / span);
  if (value > hi)
    return hi + span * spongy_edge_damp ((value - hi) / span);
  return value;
}

static void
drag_update (GtkGestureDrag *drag, double dx, double dy, PdfView *self)
{
  double x0, y0, x, y;

  gtk_gesture_drag_get_start_point (drag, &x0, &y0);
  spongy_velocity_add (&self->velocity, event_ms (GTK_GESTURE (drag)), x0 + dx, y0 + dy);
  if (self->pinching || self->pinched)
    return;
  if (!self->dragging)
    {
      if (hypot (dx, dy) < 8)
        return;
      self->dragging = TRUE;
      stop_anim (self);
      gtk_gesture_set_state (GTK_GESTURE (drag), GTK_EVENT_SEQUENCE_CLAIMED);
      /* from where the finger is now, without a jump of the slop */
      self->drag_sx = self->sx + dx;
      self->drag_sy = self->sy + dy;
    }
  x = self->drag_sx - dx;
  y = self->drag_sy - dy;
  if (pdf_layout_get_paged (self->layout) && pdf_layout_get_zoom (self->layout) > 1.001)
    {
      double left = pdf_layout_get_slot_x (self->layout, self->drag_slot);
      double span = self->width * pdf_layout_get_zoom (self->layout);

      x = pull (x, left, left + span - self->width, self->width);
    }
  pdf_layout_clamp (self->layout, NULL, &y);
  if (!pdf_layout_get_paged (self->layout))
    pdf_layout_clamp (self->layout, &x, NULL);
  else
    {
      double w;

      pdf_layout_get_size (self->layout, &w, NULL);
      x = pull (x, 0, MAX (w - self->width, 0), self->width);
    }
  self->sx = x;
  self->sy = y;
  moved (self);
}

/* page by page, let go: the screen it goes to, by how far and how fast it was swiped. In screens from the left (a book
 * right to left has its first on the right: pdf_layout_get_screen) */
static void
snap (PdfView *self, double vx)
{
  double zoom = pdf_layout_get_zoom (self->layout), span = self->width * zoom;
  int n = pdf_layout_get_n_slots (self->layout), screen = pdf_layout_get_screen (self->layout, self->drag_slot);
  int target = screen;
  double left = pdf_layout_get_slot_x (self->layout, self->drag_slot), x, y = self->sy;

  if (zoom > 1.001)
    {
      /* zoomed in: pulled well past the screen's edge, on to the next screen, at its near side */
      if (self->sx < left - self->width * OVERPULL && screen > 0)
        target = screen - 1;
      else if (self->sx > left + span - self->width + self->width * OVERPULL && screen < n - 1)
        target = screen + 1;
      if (target == screen)
        {
          double xl = left, xh = left + span - self->width, distance;

          x = CLAMP (self->sx, xl, xh);
          if (fabs (vx) > MIN_FLING && x == self->sx)
            {
              distance = spongy_fling_distance (fabs (vx));
              x = CLAMP (self->sx - (vx > 0 ? distance : -distance), xl, xh);
              animate_scroll (self, x, y, (guint) CLAMP (3000 * distance / fabs (vx), 120, 1200),
                              SPONGY_DECELERATE_CUBIC);
              return;
            }
          animate_scroll (self, x, y, SNAP_MS, SPONGY_FAST_OUT_SLOW_IN);
          return;
        }
      x = pdf_layout_get_slot_x (self->layout, pdf_layout_get_screen (self->layout, target));
      if (target < screen)
        x += span - self->width;
      animate_scroll (self, x, y, SNAP_MS, SPONGY_FAST_OUT_SLOW_IN);
      return;
    }
  if (vx < -PAGE_FLING && self->sx > left)
    target = screen + 1;
  else if (vx > PAGE_FLING && self->sx < left)
    target = screen - 1;
  else
    target = (int) round (self->sx / span);
  target = CLAMP (target, MAX (screen - 1, 0), MIN (screen + 1, n - 1));
  animate_scroll (self, pdf_layout_get_slot_x (self->layout, pdf_layout_get_screen (self->layout, target)), y, SNAP_MS,
                  SPONGY_FAST_OUT_SLOW_IN);
}

static void
drag_end (GtkGestureDrag *drag, double dx, double dy, PdfView *self)
{
  float vx = 0, vy = 0;
  double speed;

  if (!self->dragging)
    {
      self->pinched = FALSE;
      return;
    }
  self->dragging = FALSE;
  spongy_velocity_get (&self->velocity, event_ms (GTK_GESTURE (drag)), &vx, &vy);
  if (self->pinched)
    vx = vy = 0;
  self->pinched = FALSE;
  if (pdf_layout_get_paged (self->layout))
    {
      snap (self, vx);
      return;
    }
  speed = hypot (vx, vy);
  if (speed < MIN_FLING)
    {
      settle_soon (self);
      schedule_requests (self);
      return;
    }
  {
    double distance = spongy_fling_distance (speed);
    double ms = CLAMP (3000 * distance / speed, 120, 2500);

    animate_scroll (self, self->sx - vx / speed * distance, self->sy - vy / speed * distance, (guint) ms,
                    SPONGY_DECELERATE_CUBIC);
  }
}

static void
pinch_begin (GtkGesture *gesture, GdkEventSequence *sequence, PdfView *self)
{
  double mx, my, zoom;

  if (!has_pages (self) || !gtk_gesture_get_bounding_box_center (gesture, &mx, &my))
    {
      gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_DENIED);
      return;
    }
  gtk_gesture_set_state (gesture, GTK_EVENT_SEQUENCE_CLAIMED);
  stop_anim (self);
  zoom = pdf_layout_get_zoom (self->layout);
  self->pinching = self->pinched = TRUE;
  self->pinch_zoom = zoom;
  self->pinch_cx = (self->sx + mx) / zoom;
  self->pinch_cy = (self->sy + my) / zoom;
  self->drag_slot = slot_now (self);
}

static void
pinch_scale (GtkGestureZoom *gesture, double scale, PdfView *self)
{
  double mx, my, zoom, x, y;

  if (!self->pinching || !gtk_gesture_get_bounding_box_center (GTK_GESTURE (gesture), &mx, &my))
    return;
  zoom = CLAMP (self->pinch_zoom * scale, PDF_LAYOUT_MIN_ZOOM, PDF_LAYOUT_MAX_ZOOM);
  pdf_layout_set_zoom (self->layout, zoom);
  /* the point under the fingers stays under them, and follows them */
  x = self->pinch_cx * zoom - mx;
  y = self->pinch_cy * zoom - my;
  if (pdf_layout_get_paged (self->layout))
    pdf_layout_clamp_to_slot (self->layout, self->drag_slot, &x, &y);
  else
    pdf_layout_clamp (self->layout, &x, &y);
  self->sx = x;
  self->sy = y;
  moved (self);
}

static void
pinch_end (GtkGesture *gesture, GdkEventSequence *sequence, PdfView *self)
{
  if (!self->pinching)
    return;
  self->pinching = FALSE;
  settle_soon (self);
  schedule_requests (self);
}

/* a link at the point tapped: on the page under it, its links read first if they were not yet */
typedef struct {
  PdfView *view;
  double x, y;
} Tap;

static gboolean
link_at (PdfView *self, int page, GPtrArray *links, double x, double y)
{
  PdfBox b;
  double pw, ph, px, py;

  if (!links)
    return FALSE;
  pdf_layout_get_box (self->layout, page, &b);
  pdf_doc_get_page_size (self->doc, page, &pw, &ph);
  px = (self->sx + x - b.x) / b.width * pw;
  py = (self->sy + y - b.y) / b.height * ph;
  for (guint i = 0; i < links->len; i++)
    {
      PdfLink *link = links->pdata[i];
      /* a finger is wider than a link's line: a little room round it */
      double slack = 4;

      if (px >= link->x - slack && px <= link->x + link->width + slack && py >= link->y - slack
          && py <= link->y + link->height + slack)
        {
          g_signal_emit (self, signals[SIGNAL_LINK], 0, link);
          return TRUE;
        }
    }
  return FALSE;
}

static void
on_tap_links (PdfDoc *doc, int page, GPtrArray *links, gpointer data)
{
  Tap *tap = data;
  PdfView *self = tap->view;

  if (!link_at (self, page, links, tap->x, tap->y))
    g_signal_emit (self, signals[SIGNAL_TAPPED], 0);
  g_free (tap);
}

static gboolean
on_tap_timeout (gpointer data)
{
  PdfView *self = data;
  int page;

  self->tap_timeout = 0;
  page = pdf_layout_page_at (self->layout, self->sx + self->tap_x, self->sy + self->tap_y);
  if (page < 0)
    g_signal_emit (self, signals[SIGNAL_TAPPED], 0);
  else
    {
      Tap *tap = g_new0 (Tap, 1);

      tap->view = self;
      tap->x = self->tap_x;
      tap->y = self->tap_y;
      pdf_doc_links (self->doc, page, self->cancel, on_tap_links, tap);
    }
  return G_SOURCE_REMOVE;
}

static void
click_pressed (GtkGestureClick *click, int n_press, double x, double y, PdfView *self)
{
  /* a tap on moving pages only stops them */
  self->stopped = vibeos_anim_is_running (self->anim) && self->anim_kind == ANIM_SCROLL;
  if (self->stopped)
    {
      stop_anim (self);
      settle_soon (self);
      schedule_requests (self);
    }
  gtk_widget_grab_focus (GTK_WIDGET (self));
  if (n_press == 2 && has_pages (self))
    {
      double zoom = pdf_layout_get_zoom (self->layout);

      g_clear_handle_id (&self->tap_timeout, g_source_remove);
      animate_zoom (self, zoom > 1.2 ? 1 : DOUBLE_TAP_ZOOM, x, y, ZOOM_MS);
    }
}

static void
click_released (GtkGestureClick *click, int n_press, double x, double y, PdfView *self)
{
  int ms = 400;

  if (n_press != 1 || self->stopped || self->dragging || !has_pages (self))
    return;
  g_object_get (gtk_widget_get_settings (GTK_WIDGET (self)), "gtk-double-click-time", &ms, NULL);
  self->tap_x = x;
  self->tap_y = y;
  g_clear_handle_id (&self->tap_timeout, g_source_remove);
  self->tap_timeout = g_timeout_add (MAX (ms, 150), on_tap_timeout, self);
}

static gboolean
on_scroll (GtkEventControllerScroll *controller, double dx, double dy, PdfView *self)
{
  GdkModifierType mods = gtk_event_controller_get_current_event_state (GTK_EVENT_CONTROLLER (controller));
  gboolean wheel = gtk_event_controller_scroll_get_unit (controller) == GDK_SCROLL_UNIT_WHEEL;

  if (!has_pages (self))
    return FALSE;
  if (mods & GDK_CONTROL_MASK)
    {
      double fx = self->width / 2.0, fy = self->height / 2.0;
      GdkEvent *event = gtk_event_controller_get_current_event (GTK_EVENT_CONTROLLER (controller));

      if (event)
        {
          graphene_point_t p;
          double ex, ey;

          if (gdk_event_get_position (event, &ex, &ey)
              && gtk_widget_compute_point (GTK_WIDGET (gtk_widget_get_root (GTK_WIDGET (self))), GTK_WIDGET (self),
                                           &GRAPHENE_POINT_INIT (ex, ey), &p))
            {
              fx = p.x;
              fy = p.y;
            }
        }
      animate_zoom (self, pdf_layout_get_zoom (self->layout) * pow (1.15, -dy * (wheel ? 1 : 0.1)), fx, fy, 0);
      return TRUE;
    }
  stop_anim (self);
  if (pdf_layout_get_paged (self->layout) && pdf_layout_get_zoom (self->layout) <= 1.001)
    {
      /* a screen at a time: a wheel's step, or a touchpad's swipe of some length (sideways: the way the pages go) */
      double across = pdf_layout_get_right_to_left (self->layout) ? -dx : dx;

      self->wheel += wheel ? dy + across : (dy + across) / 120;
      if (fabs (self->wheel) >= 1)
        {
          pdf_view_step (self, self->wheel > 0 ? 1 : -1);
          self->wheel = 0;
        }
      return TRUE;
    }
  if (wheel)
    {
      dx *= 64;
      dy *= 64;
    }
  scroll_to (self, self->sx + dx, self->sy + dy);
  settle_soon (self);
  return TRUE;
}

static void
key_scroll (PdfView *self, double dx, double dy)
{
  double x = self->sx + dx, y = self->sy + dy;

  if (pdf_layout_get_paged (self->layout))
    pdf_layout_clamp_to_slot (self->layout, slot_now (self), &x, &y);
  animate_scroll (self, x, y, 140, SPONGY_FAST_OUT_SLOW_IN);
}

static gboolean
on_key (GtkEventControllerKey *controller, guint keyval, guint keycode, GdkModifierType state, PdfView *self)
{
  gboolean paged, zoomed, ctrl = state & GDK_CONTROL_MASK;
  double screen;

  if (!has_pages (self))
    return FALSE;
  paged = pdf_layout_get_paged (self->layout);
  zoomed = pdf_layout_get_zoom (self->layout) > 1.001;
  screen = MAX (self->height - self->inset_top - self->inset_bottom - KEY_STEP, KEY_STEP);
  if (ctrl)
    switch (keyval)
      {
      case GDK_KEY_plus:
      case GDK_KEY_equal:
      case GDK_KEY_KP_Add:
        pdf_view_zoom (self, 1.25);
        return TRUE;
      case GDK_KEY_minus:
      case GDK_KEY_KP_Subtract:
        pdf_view_zoom (self, 0.8);
        return TRUE;
      case GDK_KEY_0:
      case GDK_KEY_KP_0:
        pdf_view_zoom (self, 0);
        return TRUE;
      case GDK_KEY_Home:
        pdf_view_go_to (self, 0, -1);
        return TRUE;
      case GDK_KEY_End:
        pdf_view_go_to (self, pdf_doc_get_n_pages (self->doc) - 1, -1);
        return TRUE;
      default:
        return FALSE;
      }
  if (state & (GDK_ALT_MASK | GDK_SUPER_MASK))
    return FALSE;
  switch (keyval)
    {
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
      if (paged && !zoomed)
        pdf_view_step (self, 1);
      else
        key_scroll (self, 0, KEY_STEP);
      return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      if (paged && !zoomed)
        pdf_view_step (self, -1);
      else
        key_scroll (self, 0, -KEY_STEP);
      return TRUE;
    /* to the next page or the one before, whichever is that way (a book right to left: its next on the left) */
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
      if (zoomed)
        key_scroll (self, KEY_STEP, 0);
      else
        pdf_view_step (self, pdf_layout_get_right_to_left (self->layout) ? -1 : 1);
      return TRUE;
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
      if (zoomed)
        key_scroll (self, -KEY_STEP, 0);
      else
        pdf_view_step (self, pdf_layout_get_right_to_left (self->layout) ? 1 : -1);
      return TRUE;
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down:
    case GDK_KEY_space:
      if ((state & GDK_SHIFT_MASK) && keyval == GDK_KEY_space)
        {
          if (paged)
            pdf_view_step (self, -1);
          else
            key_scroll (self, 0, -screen);
        }
      else if (paged)
        pdf_view_step (self, 1);
      else
        key_scroll (self, 0, screen);
      return TRUE;
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up:
      if (paged)
        pdf_view_step (self, -1);
      else
        key_scroll (self, 0, -screen);
      return TRUE;
    case GDK_KEY_Home:
    case GDK_KEY_KP_Home:
      pdf_view_go_to (self, 0, -1);
      return TRUE;
    case GDK_KEY_End:
    case GDK_KEY_KP_End:
      pdf_view_go_to (self, pdf_doc_get_n_pages (self->doc) - 1, -1);
      return TRUE;
    default:
      return FALSE;
    }
}

static void
on_theme_changed (VibeosTheme *theme, PdfView *self)
{
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* another display size: every page drawn again at the screen's new sharpness */
static void
on_scale_changed (PdfView *self, GParamSpec *pspec, gpointer data)
{
  g_hash_table_remove_all (self->details);
  schedule_requests (self);
}

static void
pdf_view_dispose (GObject *object)
{
  PdfView *self = PDF_VIEW (object);

  g_cancellable_cancel (self->cancel);
  g_clear_handle_id (&self->requests_idle, g_source_remove);
  g_clear_handle_id (&self->detail_timeout, g_source_remove);
  g_clear_handle_id (&self->settle_timeout, g_source_remove);
  g_clear_handle_id (&self->text_timeout, g_source_remove);
  g_clear_handle_id (&self->tap_timeout, g_source_remove);
  g_clear_handle_id (&self->reflow_timeout, g_source_remove);
  g_clear_pointer (&self->anim, vibeos_anim_free);
  if (self->bases)
    clear_cache (self);
  g_signal_handlers_disconnect_by_func (vibeos_theme_get_default (), on_theme_changed, self);
  if (self->doc)
    {
      g_clear_signal_handler (&self->layout_changing, self->doc);
      g_clear_signal_handler (&self->layout_changed, self->doc);
    }
  g_clear_object (&self->doc);
  G_OBJECT_CLASS (pdf_view_parent_class)->dispose (object);
}

static void
pdf_view_finalize (GObject *object)
{
  PdfView *self = PDF_VIEW (object);

  g_clear_object (&self->cancel);
  g_free (self->css);
  g_hash_table_unref (self->bases);
  g_hash_table_unref (self->details);
  g_hash_table_unref (self->hits);
  pdf_layout_free (self->layout);
  G_OBJECT_CLASS (pdf_view_parent_class)->finalize (object);
}

static void
pdf_view_class_init (PdfViewClass *klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  object_class->dispose = pdf_view_dispose;
  object_class->finalize = pdf_view_finalize;
  widget_class->snapshot = pdf_view_snapshot;
  widget_class->measure = pdf_view_measure;
  widget_class->size_allocate = pdf_view_size_allocate;
  gtk_widget_class_set_accessible_role (widget_class, GTK_ACCESSIBLE_ROLE_DOCUMENT);
  gtk_widget_class_set_css_name (widget_class, "pdf-view");

  signals[SIGNAL_PAGE_CHANGED] = g_signal_new ("page-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                               NULL, NULL, G_TYPE_NONE, 1, G_TYPE_INT);
  signals[SIGNAL_SETTLED] = g_signal_new ("settled", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                          NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_TAPPED] = g_signal_new ("tapped", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                         G_TYPE_NONE, 0);
  signals[SIGNAL_LINK] = g_signal_new ("link", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                       G_TYPE_NONE, 1, G_TYPE_POINTER);
  signals[SIGNAL_RELAID_OUT] = g_signal_new ("relaid-out", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                             NULL, NULL, G_TYPE_NONE, 0);
}

static void
pdf_view_init (PdfView *self)
{
  GtkEventController *controller;

  self->layout = pdf_layout_new ();
  self->cancel = g_cancellable_new ();
  self->bases = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) base_free);
  self->details = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) detail_free);
  self->hits = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) g_ptr_array_unref);
  self->hit_page = self->hit_index = -1;
  self->page = -1;
  self->anim = vibeos_anim_new (GTK_WIDGET (self), on_anim, self);
  gtk_widget_set_focusable (GTK_WIDGET (self), TRUE);
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
  gtk_widget_set_vexpand (GTK_WIDGET (self), TRUE);

  self->drag = gtk_gesture_drag_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (self->drag), GDK_BUTTON_PRIMARY);
  g_signal_connect (self->drag, "drag-begin", G_CALLBACK (drag_begin), self);
  g_signal_connect (self->drag, "drag-update", G_CALLBACK (drag_update), self);
  g_signal_connect (self->drag, "drag-end", G_CALLBACK (drag_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (self->drag));

  self->pinch = gtk_gesture_zoom_new ();
  g_signal_connect (self->pinch, "begin", G_CALLBACK (pinch_begin), self);
  g_signal_connect (self->pinch, "scale-changed", G_CALLBACK (pinch_scale), self);
  g_signal_connect (self->pinch, "end", G_CALLBACK (pinch_end), self);
  g_signal_connect (self->pinch, "cancel", G_CALLBACK (pinch_end), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (self->pinch));

  self->click = gtk_gesture_click_new ();
  gtk_gesture_single_set_button (GTK_GESTURE_SINGLE (self->click), GDK_BUTTON_PRIMARY);
  g_signal_connect (self->click, "pressed", G_CALLBACK (click_pressed), self);
  g_signal_connect (self->click, "released", G_CALLBACK (click_released), self);
  gtk_widget_add_controller (GTK_WIDGET (self), GTK_EVENT_CONTROLLER (self->click));

  controller = gtk_event_controller_scroll_new (GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  g_signal_connect (controller, "scroll", G_CALLBACK (on_scroll), self);
  gtk_widget_add_controller (GTK_WIDGET (self), controller);

  controller = gtk_event_controller_key_new ();
  g_signal_connect (controller, "key-pressed", G_CALLBACK (on_key), self);
  gtk_widget_add_controller (GTK_WIDGET (self), controller);

  g_signal_connect (vibeos_theme_get_default (), "changed", G_CALLBACK (on_theme_changed), self);
  g_signal_connect (self, "notify::scale-factor", G_CALLBACK (on_scale_changed), NULL);
}

GtkWidget *
pdf_view_new (void)
{
  return g_object_new (PDF_TYPE_VIEW, NULL);
}

void
pdf_view_set_doc (PdfView *self, PdfDoc *doc, const PdfPlace *place)
{
  int n = doc ? pdf_doc_get_n_pages (doc) : 0;
  g_autofree double *sizes = g_new (double, 2 * MAX (n, 1));

  clear_cache (self);
  pdf_view_clear_hits (self);
  if (self->doc)
    {
      g_clear_signal_handler (&self->layout_changing, self->doc);
      g_clear_signal_handler (&self->layout_changed, self->doc);
    }
  g_set_object (&self->doc, doc);
  self->anchored = FALSE;
  if (doc)
    {
      self->layout_changing = g_signal_connect (doc, "layout-changing", G_CALLBACK (on_layout_changing), self);
      self->layout_changed = g_signal_connect (doc, "layout-changed", G_CALLBACK (on_layout_changed), self);
    }
  for (int i = 0; i < n; i++)
    pdf_doc_get_page_size (doc, i, &sizes[2 * i], &sizes[2 * i + 1]);
  pdf_layout_set_pages (self->layout, n, sizes);
  pdf_layout_set_natural (self->layout, is_book (self));
  pdf_layout_set_right_to_left (self->layout, doc && pdf_doc_is_right_to_left (doc));
  pdf_layout_set_zoom (self->layout, 1);
  self->sx = self->sy = 0;
  self->page = -1;
  self->pending = place ? *place : (PdfPlace) { 0, -1, 0.5 };
  self->place_pending = TRUE;
  if (self->width > 0)
    {
      double x, y;

      self->place_pending = FALSE;
      pdf_layout_scroll_for (self->layout, &self->pending, &x, &y);
      self->sx = x;
      self->sy = y;
    }
  moved (self);
  reflow_soon (self);
}

void
pdf_view_set_text (PdfView *self, double em, const char *css)
{
  if (self->em == em && !g_strcmp0 (self->css, css))
    return;
  self->em = em;
  g_free (self->css);
  self->css = g_strdup (css);
  reflow_soon (self);
}

PdfDoc *
pdf_view_get_doc (PdfView *self)
{
  return self->doc;
}

void
pdf_view_set_paged (PdfView *self, gboolean paged)
{
  PdfPlace place;
  double x, y;

  if (pdf_layout_get_paged (self->layout) == !!paged)
    return;
  if (!has_pages (self) || self->place_pending)
    {
      pdf_layout_set_paged (self->layout, paged);
      return;
    }
  stop_anim (self);
  pdf_layout_get_place (self->layout, self->sx, self->sy, &place);
  pdf_layout_set_paged (self->layout, paged);
  pdf_layout_set_zoom (self->layout, 1);
  pdf_layout_scroll_for (self->layout, &place, &x, &y);
  self->sx = x;
  self->sy = y;
  g_hash_table_remove_all (self->details);
  moved (self);
}

void
pdf_view_set_spreads (PdfView *self, gboolean spreads)
{
  PdfPlace place;
  double x, y;

  if (pdf_layout_get_spreads (self->layout) == !!spreads)
    return;
  reflow_soon (self);
  if (!has_pages (self) || self->place_pending)
    {
      pdf_layout_set_spreads (self->layout, spreads);
      return;
    }
  stop_anim (self);
  pdf_layout_get_place (self->layout, self->sx, self->sy, &place);
  pdf_layout_set_spreads (self->layout, spreads);
  pdf_layout_scroll_for (self->layout, &place, &x, &y);
  self->sx = x;
  self->sy = y;
  g_hash_table_remove_all (self->details);
  moved (self);
}

gboolean
pdf_view_get_spreads (PdfView *self)
{
  return pdf_layout_get_spreads (self->layout);
}

void
pdf_view_set_colors (PdfView *self, PdfColors colors)
{
  self->colors = colors;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
pdf_view_set_insets (PdfView *self, int top, int bottom)
{
  if (top == self->inset_top && bottom == self->inset_bottom)
    return;
  self->inset_top = top;
  self->inset_bottom = bottom;
  reflow_soon (self);
  if (self->width > 0)
    relayout (self, self->width, self->height, top, bottom);
}

void
pdf_view_get_place (PdfView *self, PdfPlace *place)
{
  if (self->place_pending)
    *place = self->pending;
  else
    pdf_layout_get_place (self->layout, self->sx, self->sy, place);
}

void
pdf_view_set_place (PdfView *self, const PdfPlace *place)
{
  double x, y;

  if (self->place_pending || !has_pages (self))
    {
      self->pending = *place;
      self->place_pending = TRUE;
      return;
    }
  stop_anim (self);
  pdf_layout_scroll_for (self->layout, place, &x, &y);
  scroll_to (self, x, y);
  settle_soon (self);
}

int
pdf_view_get_page (PdfView *self)
{
  if (self->place_pending)
    return self->pending.page;
  return MAX (self->page, 0);
}

void
pdf_view_go_to (PdfView *self, int page, double y)
{
  PdfPlace place;
  double ph;

  if (!self->doc || pdf_doc_get_n_pages (self->doc) == 0)
    return;
  page = CLAMP (page, 0, pdf_doc_get_n_pages (self->doc) - 1);
  pdf_doc_get_page_size (self->doc, page, NULL, &ph);
  pdf_view_get_place (self, &place);
  place.page = page;
  if (y >= 0)
    place.y = y / ph;
  else
    {
      PdfBox b;

      /* the page's top, with the gap over it */
      pdf_layout_get_box (self->layout, page, &b);
      place.y = b.height > 0 ? -PDF_LAYOUT_GAP * pdf_layout_get_zoom (self->layout) / b.height : 0;
    }
  if (pdf_layout_get_paged (self->layout))
    place.y = 0;
  pdf_view_set_place (self, &place);
}

void
pdf_view_step (PdfView *self, int direction)
{
  int slot, n, first;

  if (!has_pages (self))
    return;
  n = pdf_layout_get_n_slots (self->layout);
  slot = CLAMP (slot_now (self) + direction, 0, n - 1);
  pdf_layout_get_slot_pages (self->layout, slot, &first, NULL);
  if (pdf_layout_get_paged (self->layout))
    animate_scroll (self, pdf_layout_get_slot_x (self->layout, slot), self->sy, SNAP_MS, SPONGY_FAST_OUT_SLOW_IN);
  else
    pdf_view_go_to (self, first, -1);
}

double
pdf_view_get_zoom (PdfView *self)
{
  return pdf_layout_get_zoom (self->layout);
}

void
pdf_view_zoom (PdfView *self, double factor)
{
  double zoom = pdf_layout_get_zoom (self->layout);

  if (!has_pages (self))
    return;
  animate_zoom (self, factor > 0 ? zoom * factor : 1, self->width / 2.0,
                self->inset_top + (self->height - self->inset_top - self->inset_bottom) / 2.0, ZOOM_MS);
}

void
pdf_view_set_hits (PdfView *self, int page, GPtrArray *hits)
{
  if (hits && hits->len > 0)
    g_hash_table_insert (self->hits, GINT_TO_POINTER (page), g_ptr_array_ref (hits));
  else
    g_hash_table_remove (self->hits, GINT_TO_POINTER (page));
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
pdf_view_clear_hits (PdfView *self)
{
  g_hash_table_remove_all (self->hits);
  self->hit_page = self->hit_index = -1;
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
pdf_view_set_current_hit (PdfView *self, int page, int index)
{
  GPtrArray *hits = g_hash_table_lookup (self->hits, GINT_TO_POINTER (page));
  GArray *rects;
  PdfRect *r;
  PdfBox b;
  double pw, ph, x0, y0, x1, y1, x = self->sx, y = self->sy;
  /* clear of the bar, and of the page number at the bottom */
  double top = self->inset_top + 8, bottom = self->height - self->inset_bottom - 64;

  self->hit_page = page;
  self->hit_index = index;
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (!hits || index < 0 || (guint) index >= hits->len || !has_pages (self))
    return;
  rects = hits->pdata[index];
  r = &g_array_index (rects, PdfRect, 0);
  pdf_doc_get_page_size (self->doc, page, &pw, &ph);
  stop_anim (self);
  if (pdf_layout_get_paged (self->layout))
    {
      int slot = pdf_layout_get_slot (self->layout, page);

      if (slot != slot_now (self))
        {
          x = pdf_layout_get_slot_x (self->layout, slot);
          self->sx = x;
        }
    }
  pdf_layout_get_box (self->layout, page, &b);
  x0 = b.x + r->x / pw * b.width;
  y0 = b.y + r->y / ph * b.height;
  x1 = b.x + (r->x + r->width) / pw * b.width;
  y1 = b.y + (r->y + r->height) / ph * b.height;
  /* not on the screen: brought to its upper third */
  if (y0 < self->sy + top || y1 > self->sy + bottom)
    y = y0 - top - (bottom - top) / 3;
  if (x0 < self->sx || x1 > self->sx + self->width)
    x = (x0 + x1) / 2 - self->width / 2.0;
  if (pdf_layout_get_paged (self->layout))
    pdf_layout_clamp_to_slot (self->layout, pdf_layout_get_slot (self->layout, page), &x, &y);
  scroll_to (self, x, y);
  settle_soon (self);
}

gboolean
pdf_view_is_ready (PdfView *self)
{
  int first, last;

  if (!has_pages (self) || self->requests_idle || self->detail_timeout || self->dragging || self->pinching
      || vibeos_anim_is_running (self->anim) || self->reflow_timeout || pdf_doc_is_laying_out (self->doc))
    return FALSE;
  if (!pdf_layout_get_visible (self->layout, self->sx, self->sy, &first, &last))
    return TRUE;
  for (int i = first; i <= last; i++)
    {
      Base *base = g_hash_table_lookup (self->bases, GINT_TO_POINTER (i));
      Detail *detail = g_hash_table_lookup (self->details, GINT_TO_POINTER (i));

      int w, h;

      if (!base || !base->texture || base->pending || (detail && detail->pending))
        return FALSE;
      base_size (self, i, &w, &h);
      if (abs (base->width - w) > 2 || abs (base->height - h) > 2)
        return FALSE;
    }
  return TRUE;
}
