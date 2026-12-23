/* pdf-layout: see pdf-layout.h. The boxes are worked out at zoom 1 when something changes and scaled on the way
 * out. */
#include "pdf-layout.h"

#include <math.h>

#define G PDF_LAYOUT_GAP

struct _PdfLayout {
  int n_pages;
  double *sizes;                 /* points: width, height */
  gboolean paged, spreads, natural, rtl;
  double width, height, top, bottom;
  double zoom;

  gboolean dirty;
  PdfBox *boxes;                 /* at zoom 1 */
  int *slot_of;                  /* page -> slot */
  int *slot_first;               /* slot -> its first page; one more for the end */
  int n_slots;
  double content_width, content_height;
};

PdfLayout *
pdf_layout_new (void)
{
  PdfLayout *self = g_new0 (PdfLayout, 1);

  self->zoom = 1;
  self->dirty = TRUE;
  return self;
}

void
pdf_layout_free (PdfLayout *self)
{
  if (!self)
    return;
  g_free (self->sizes);
  g_free (self->boxes);
  g_free (self->slot_of);
  g_free (self->slot_first);
  g_free (self);
}

void
pdf_layout_set_pages (PdfLayout *self, int n_pages, const double *sizes)
{
  g_free (self->sizes);
  self->n_pages = MAX (n_pages, 0);
  self->sizes = g_new (double, 2 * MAX (self->n_pages, 1));
  for (int i = 0; i < self->n_pages; i++)
    {
      /* a page with no size (a damaged one) as A4 */
      self->sizes[2 * i] = sizes[2 * i] > 1 ? sizes[2 * i] : 595;
      self->sizes[2 * i + 1] = sizes[2 * i + 1] > 1 ? sizes[2 * i + 1] : 842;
    }
  self->dirty = TRUE;
}

int
pdf_layout_get_n_pages (PdfLayout *self)
{
  return self->n_pages;
}

void
pdf_layout_set_paged (PdfLayout *self, gboolean paged)
{
  self->dirty |= self->paged != !!paged;
  self->paged = !!paged;
}

gboolean
pdf_layout_get_paged (PdfLayout *self)
{
  return self->paged;
}

void
pdf_layout_set_natural (PdfLayout *self, gboolean natural)
{
  self->dirty |= self->natural != !!natural;
  self->natural = !!natural;
}

gboolean
pdf_layout_get_natural (PdfLayout *self)
{
  return self->natural;
}

void
pdf_layout_set_spreads (PdfLayout *self, gboolean spreads)
{
  self->dirty |= self->spreads != !!spreads;
  self->spreads = !!spreads;
}

gboolean
pdf_layout_get_spreads (PdfLayout *self)
{
  return self->spreads;
}

void
pdf_layout_set_right_to_left (PdfLayout *self, gboolean rtl)
{
  self->dirty |= self->rtl != !!rtl;
  self->rtl = !!rtl;
}

gboolean
pdf_layout_get_right_to_left (PdfLayout *self)
{
  return self->rtl;
}

void
pdf_layout_set_viewport (PdfLayout *self, double width, double height, double top, double bottom)
{
  width = MAX (width, 1);
  height = MAX (height, 1);
  if (width == self->width && height == self->height && top == self->top && bottom == self->bottom)
    return;
  self->width = width;
  self->height = height;
  self->top = MAX (top, 0);
  self->bottom = MAX (bottom, 0);
  self->dirty = TRUE;
}

void
pdf_layout_set_zoom (PdfLayout *self, double zoom)
{
  self->zoom = CLAMP (zoom, PDF_LAYOUT_MIN_ZOOM, PDF_LAYOUT_MAX_ZOOM);
}

double
pdf_layout_get_zoom (PdfLayout *self)
{
  return self->zoom;
}

/* the screens or rows: with spreads, the first page alone (a cover) when there are more than two, then pairs; a
 * book laid out to the window pairs from its first page, text as the rest (its cover is not a page of it) */
static void
make_slots (PdfLayout *self)
{
  int slot = 0;

  g_free (self->slot_of);
  g_free (self->slot_first);
  self->slot_of = g_new (int, MAX (self->n_pages, 1));
  self->slot_first = g_new (int, self->n_pages + 2);
  for (int i = 0; i < self->n_pages; slot++)
    {
      int count = !self->spreads || (i == 0 && self->n_pages > 2 && !self->natural) ? 1 : 2;

      self->slot_first[slot] = i;
      for (int k = 0; k < count && i < self->n_pages; k++, i++)
        self->slot_of[i] = slot;
    }
  self->n_slots = slot;
  self->slot_first[slot] = self->n_pages;
}

static void
layout_continuous (PdfLayout *self)
{
  double widest = 1, column, y = self->top + G;
  int columns = self->spreads ? 2 : 1;

  for (int i = 0; i < self->n_pages; i++)
    widest = MAX (widest, self->sizes[2 * i]);
  column = (self->width - (columns - 1) * G) / columns;
  for (int slot = 0; slot < self->n_slots; slot++)
    {
      int first = self->slot_first[slot], last = self->slot_first[slot + 1] - 1;
      double scale = self->natural ? 1 : column / widest, row = 0;

      for (int i = first; i <= last; i++)
        row = MAX (row, self->sizes[2 * i + 1] * scale);
      for (int i = first; i <= last; i++)
        {
          PdfBox *b = &self->boxes[i];

          b->width = self->sizes[2 * i] * scale;
          b->height = self->sizes[2 * i + 1] * scale;
          if (first == last)
            b->x = (self->width - b->width) / 2;
          else if (i == first)
            /* a spread lies as a book does: the pages meet in the middle */
            b->x = column - b->width;
          else
            b->x = column + G;
          b->y = y + (row - b->height) / 2;
        }
      y += row + G;
    }
  self->content_width = self->width;
  self->content_height = MAX (y + self->bottom, self->height);
}

static void
layout_paged (PdfLayout *self)
{
  double avail_w = MAX (self->width - 2 * G, 1), avail_h = MAX (self->height - self->top - self->bottom - 2 * G, 1);

  for (int slot = 0; slot < self->n_slots; slot++)
    {
      int first = self->slot_first[slot], last = self->slot_first[slot + 1] - 1;
      double sum_w = 0, max_h = 1, scale, x;

      for (int i = first; i <= last; i++)
        {
          sum_w += self->sizes[2 * i];
          max_h = MAX (max_h, self->sizes[2 * i + 1]);
        }
      scale = self->natural ? 1 : MIN ((avail_w - (last - first) * G) / sum_w, avail_h / max_h);
      x = slot * self->width + (self->width - (sum_w * scale + (last - first) * G)) / 2;
      for (int i = first; i <= last; i++)
        {
          PdfBox *b = &self->boxes[i];

          b->width = self->sizes[2 * i] * scale;
          b->height = self->sizes[2 * i + 1] * scale;
          b->x = x;
          b->y = self->top + G + (avail_h - b->height) / 2;
          x += b->width + G;
        }
    }
  self->content_width = MAX (self->n_slots, 1) * self->width;
  self->content_height = self->height;
}

static void
update (PdfLayout *self)
{
  if (!self->dirty)
    return;
  self->dirty = FALSE;
  g_free (self->boxes);
  self->boxes = g_new0 (PdfBox, MAX (self->n_pages, 1));
  make_slots (self);
  if (self->width <= 0 || self->height <= 0)
    {
      self->content_width = self->content_height = 0;
      return;
    }
  if (self->paged)
    layout_paged (self);
  else
    layout_continuous (self);
  /* right to left: all of it as in a mirror, so the first screen is the rightmost, and a spread's first page on the
   * right */
  if (self->rtl)
    for (int i = 0; i < self->n_pages; i++)
      self->boxes[i].x = self->content_width - self->boxes[i].x - self->boxes[i].width;
}

void
pdf_layout_get_size (PdfLayout *self, double *width, double *height)
{
  update (self);
  if (width)
    *width = self->content_width * self->zoom;
  if (height)
    *height = self->content_height * self->zoom;
}

void
pdf_layout_get_box (PdfLayout *self, int page, PdfBox *box)
{
  update (self);
  if (page < 0 || page >= self->n_pages)
    {
      *box = (PdfBox) { 0, 0, 0, 0 };
      return;
    }
  box->x = self->boxes[page].x * self->zoom;
  box->y = self->boxes[page].y * self->zoom;
  box->width = self->boxes[page].width * self->zoom;
  box->height = self->boxes[page].height * self->zoom;
}

int
pdf_layout_get_slot (PdfLayout *self, int page)
{
  update (self);
  return self->n_pages > 0 ? self->slot_of[CLAMP (page, 0, self->n_pages - 1)] : 0;
}

int
pdf_layout_get_n_slots (PdfLayout *self)
{
  update (self);
  return self->n_slots;
}

void
pdf_layout_get_slot_pages (PdfLayout *self, int slot, int *first, int *last)
{
  update (self);
  slot = CLAMP (slot, 0, MAX (self->n_slots - 1, 0));
  if (first)
    *first = self->n_slots ? self->slot_first[slot] : 0;
  if (last)
    *last = self->n_slots ? self->slot_first[slot + 1] - 1 : -1;
}

int
pdf_layout_get_screen (PdfLayout *self, int slot)
{
  update (self);
  slot = CLAMP (slot, 0, MAX (self->n_slots - 1, 0));
  return self->rtl ? MAX (self->n_slots - 1, 0) - slot : slot;
}

double
pdf_layout_get_slot_x (PdfLayout *self, int slot)
{
  update (self);
  return self->paged ? pdf_layout_get_screen (self, slot) * self->width * self->zoom : 0;
}

void
pdf_layout_clamp (PdfLayout *self, double *x, double *y)
{
  double w, h;

  pdf_layout_get_size (self, &w, &h);
  if (x)
    *x = CLAMP (*x, 0, MAX (w - self->width, 0));
  if (y)
    *y = CLAMP (*y, 0, MAX (h - self->height, 0));
}

void
pdf_layout_clamp_to_slot (PdfLayout *self, int slot, double *x, double *y)
{
  double left = pdf_layout_get_slot_x (self, slot), span = self->width * self->zoom;

  if (self->paged && x)
    *x = CLAMP (*x, left, left + span - self->width);
  pdf_layout_clamp (self, x, y);
}

gboolean
pdf_layout_get_visible (PdfLayout *self, double x, double y, int *first, int *last)
{
  int f = -1, l = -1;

  update (self);
  for (int i = 0; i < self->n_pages; i++)
    {
      PdfBox b;

      pdf_layout_get_box (self, i, &b);
      if (b.x < x + self->width && b.x + b.width > x && b.y < y + self->height && b.y + b.height > y)
        {
          if (f < 0)
            f = i;
          l = i;
        }
      /* past the window: the boxes only go further down (continuous) or across (page by page; to the left, right to
       * left) */
      else if (f >= 0 && (!self->paged ? b.y >= y + self->height
                          : self->rtl ? b.x + b.width <= x : b.x >= x + self->width))
        break;
    }
  if (first)
    *first = f;
  if (last)
    *last = l;
  return f >= 0;
}

int
pdf_layout_page_at (PdfLayout *self, double x, double y)
{
  update (self);
  for (int i = 0; i < self->n_pages; i++)
    {
      PdfBox b;

      pdf_layout_get_box (self, i, &b);
      if (x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height)
        return i;
    }
  return -1;
}

/* page by page: the slot of the screen across the window's middle */
static int
slot_across (PdfLayout *self, double x)
{
  double span = self->width * self->zoom;
  int screen = CLAMP ((int) floor ((x + self->width / 2) / span), 0, MAX (self->n_slots - 1, 0));

  return pdf_layout_get_screen (self, screen);
}

int
pdf_layout_get_current (PdfLayout *self, double x, double y)
{
  double middle = y + self->top + (self->height - self->top - self->bottom) / 2;
  int best = 0;
  double best_distance = G_MAXDOUBLE;

  update (self);
  if (self->n_pages == 0)
    return 0;
  if (self->paged)
    return self->slot_first[slot_across (self, x)];
  /* the row the middle line crosses, else the nearest one: its first page */
  for (int slot = 0; slot < self->n_slots; slot++)
    {
      PdfBox b;
      double distance;

      pdf_layout_get_box (self, self->slot_first[slot], &b);
      distance = middle < b.y ? b.y - middle : middle > b.y + b.height ? middle - b.y - b.height : 0;
      if (distance < best_distance)
        {
          best_distance = distance;
          best = self->slot_first[slot];
        }
      if (b.y > middle)
        break;
    }
  return best;
}

void
pdf_layout_get_place (PdfLayout *self, double x, double y, PdfPlace *place)
{
  double line = y + self->top;   /* the bars cover the window, not the content: their height is not zoomed */
  PdfBox b;

  update (self);
  *place = (PdfPlace) { 0, 0, 0.5 };
  if (self->n_pages == 0)
    return;
  if (self->paged)
    place->page = self->slot_first[slot_across (self, x)];
  else
    {
      /* the first row whose bottom is under the line the bars leave free */
      place->page = self->slot_first[self->n_slots - 1];
      for (int slot = 0; slot < self->n_slots; slot++)
        {
          pdf_layout_get_box (self, self->slot_first[slot], &b);
          for (int i = self->slot_first[slot]; i < self->slot_first[slot + 1]; i++)
            {
              PdfBox o;

              pdf_layout_get_box (self, i, &o);
              b.height = MAX (b.height, o.y + o.height - b.y);
            }
          if (b.y + b.height > line)
            {
              place->page = self->slot_first[slot];
              break;
            }
        }
    }
  pdf_layout_get_box (self, place->page, &b);
  place->y = b.height > 0 ? (line - b.y) / b.height : 0;
  place->x = b.width > 0 ? (x + self->width / 2 - b.x) / b.width : 0.5;
  /* at a side, stay there; in the gap above a page, at its top */
  place->y = CLAMP (place->y, -0.05, 1);
}

void
pdf_layout_scroll_for (PdfLayout *self, const PdfPlace *place, double *x, double *y)
{
  int page;
  PdfBox b;
  double sx, sy;

  update (self);
  if (self->n_pages == 0)
    {
      *x = *y = 0;
      return;
    }
  page = CLAMP (place->page, 0, self->n_pages - 1);
  pdf_layout_get_box (self, page, &b);
  sx = b.x + place->x * b.width - self->width / 2;
  sy = b.y + place->y * b.height - self->top;
  if (self->paged)
    pdf_layout_clamp_to_slot (self, self->slot_of[page], &sx, &sy);
  else
    pdf_layout_clamp (self, &sx, &sy);
  *x = sx;
  *y = sy;
}
