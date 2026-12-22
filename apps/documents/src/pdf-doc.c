/* PdfDoc: see pdf-doc.h.
 *
 * Each request is a Job, sorted into the queue by priority and then by age. A job holds a reference to the document,
 * so the document lives until its last job has come back; jobs come back to the main loop even when cancelled (only
 * to be freed there), so the document is only ever finalized on the main thread, which then stops the worker and
 * joins it. Only the worker touches the engine. */
#include "pdf-doc.h"

#include <math.h>
#include <string.h>

#include "pdf-search.h"

typedef enum {
  JOB_QUIT,
  JOB_LOAD,
  JOB_RENDER,
  JOB_LINKS,
  JOB_TEXT,
  JOB_SEARCH,
  JOB_LAYOUT,
  JOB_COVER,
} JobKind;

#define PRIORITY_LAYOUT -1         /* before anything asked after it: what it asks for is of the new layout */

typedef struct {
  JobKind kind;
  int priority;
  guint64 seq;
  PdfDoc *doc;
  GCancellable *cancellable;
  gpointer callback, data;
  int page;
  /* load, layout */
  char *path, *password;
  PdfEngineStatus status;
  gboolean pictures, reflowable, rtl;
  PdfReflow reflow;              /* its css the job's own */
  int n_pages;
  double *sizes;
  char **labels;
  GPtrArray *outline;
  GArray *chapters;
  char *meta[PDF_META_PRODUCER + 1];
  GDateTime *created, *modified;
  /* render */
  int full_width, full_height, x, y, width, height;
  gsize stride;
  GBytes *pixels;
  /* links, text, search */
  GPtrArray *links;
  char *text, *query;
  GPtrArray *hits;
} Job;

struct _PdfDoc {
  GObject parent;
  GThread *thread;
  GAsyncQueue *queue;
  guint64 seq;
  PdfEngine *engine;             /* the worker's */

  char *path;
  gboolean loading, loaded, locked, pictures, reflowable, rtl;
  PdfReflow wanted;              /* the layout asked for last (its css this object's own) */
  int layouts;                   /* layouts asked for and not yet back */
  int n_pages;
  double *sizes;
  double max_width;
  char **labels;
  GPtrArray *outline;
  GArray *chapters;              /* of int: the first page of each */
  char *meta[PDF_META_PRODUCER + 1];
  GDateTime *created, *modified;
  GHashTable *links;             /* page -> GPtrArray of PdfLink */
};

G_DEFINE_FINAL_TYPE (PdfDoc, pdf_doc, G_TYPE_OBJECT)

enum {
  SIGNAL_LAYOUT_CHANGING,
  SIGNAL_LAYOUT_CHANGED,
  N_SIGNALS
};

static guint signals[N_SIGNALS];

static void
job_free (Job *job)
{
  g_clear_object (&job->doc);
  g_clear_object (&job->cancellable);
  g_free (job->path);
  if (job->password)
    {
      memset (job->password, 0, strlen (job->password));
      g_free (job->password);
    }
  g_free (job->sizes);
  g_strfreev (job->labels);
  g_clear_pointer (&job->outline, g_ptr_array_unref);
  g_clear_pointer (&job->chapters, g_array_unref);
  g_free ((char *) job->reflow.css);
  for (guint i = 0; i < G_N_ELEMENTS (job->meta); i++)
    g_free (job->meta[i]);
  g_clear_pointer (&job->created, g_date_time_unref);
  g_clear_pointer (&job->modified, g_date_time_unref);
  g_clear_pointer (&job->pixels, g_bytes_unref);
  g_clear_pointer (&job->links, g_ptr_array_unref);
  g_free (job->text);
  g_free (job->query);
  g_clear_pointer (&job->hits, g_ptr_array_unref);
  g_free (job);
}

static int
job_compare (gconstpointer a, gconstpointer b, gpointer unused)
{
  const Job *ja = a, *jb = b;

  if (ja->priority != jb->priority)
    return ja->priority < jb->priority ? -1 : 1;
  return ja->seq < jb->seq ? -1 : ja->seq > jb->seq;
}

/* ---- the worker ---------------------------------------------------------------------------------------------- */

static void read_pages (PdfDoc *doc, Job *job);

static void
run_load (PdfDoc *doc, Job *job)
{
  PdfEngine *engine;

  /* a second try (with a password) replaces a first that failed */
  g_clear_pointer (&doc->engine, pdf_engine_free);
  engine = pdf_engine_open (job->path, job->password, &job->status);
  if (!engine)
    return;
  doc->engine = engine;
  job->pictures = pdf_engine_is_pictures (engine);
  job->reflowable = pdf_engine_is_reflowable (engine);
  /* a book is laid out before its pages are counted: to the reader's page, or MuPDF's own size if none was given */
  if (job->reflowable && job->reflow.width > 0)
    pdf_engine_layout (engine, &job->reflow);
  read_pages (doc, job);
  for (int m = PDF_META_TITLE; m <= PDF_META_PRODUCER; m++)
    job->meta[m] = pdf_engine_metadata (engine, m);
  job->created = pdf_engine_date (engine, FALSE);
  job->modified = pdf_engine_date (engine, TRUE);
}

/* the pages' number, sizes and labels, the outline and the chapters, as the document is laid out now */
static void
read_pages (PdfDoc *doc, Job *job)
{
  PdfEngine *engine = doc->engine;

  job->n_pages = pdf_engine_n_pages (engine);
  job->sizes = g_new (double, 2 * MAX (job->n_pages, 1));
  job->labels = g_new0 (char *, job->n_pages + 1);
  for (int i = 0; i < job->n_pages; i++)
    {
      pdf_engine_page_size (engine, i, &job->sizes[2 * i], &job->sizes[2 * i + 1]);
      job->labels[i] = pdf_engine_page_label (engine, i);
      /* a label that is only the page's number says nothing more */
      if (job->labels[i])
        {
          g_autofree char *number = g_strdup_printf ("%d", i + 1);

          if (!*job->labels[i] || !strcmp (job->labels[i], number))
            g_clear_pointer (&job->labels[i], g_free);
        }
    }
  job->outline = pdf_engine_outline (engine);
  job->chapters = pdf_engine_chapters (engine);
  job->rtl = pdf_engine_is_right_to_left (engine);
}

static void
run_layout (PdfDoc *doc, Job *job)
{
  pdf_engine_layout (doc->engine, &job->reflow);
  read_pages (doc, job);
}

static void
run_search (PdfDoc *doc, Job *job)
{
  g_autoptr (PdfQuery) query = pdf_query_new (job->query);
  g_autofree gunichar *chars = NULL;
  g_autoptr (GArray) found = NULL;
  gsize length = 0;

  job->hits = g_ptr_array_new_with_free_func ((GDestroyNotify) g_array_unref);
  if (!query)
    return;
  chars = pdf_engine_page_chars (doc->engine, job->page, &length);
  if (!chars)
    return;
  found = pdf_search_find (query, chars, length);
  for (guint i = 0; i < found->len; i++)
    {
      PdfMatch *m = &g_array_index (found, PdfMatch, i);
      GArray *rects = pdf_engine_text_rects (doc->engine, job->page, m->start, m->length);

      if (rects && rects->len > 0)
        g_ptr_array_add (job->hits, rects);
      else if (rects)
        g_array_unref (rects);
    }
}

/* the pages read on the worker (a load's, a layout's) made the document's */
static void
take_pages (PdfDoc *doc, Job *job)
{
  g_free (doc->sizes);
  g_strfreev (doc->labels);
  g_clear_pointer (&doc->outline, g_ptr_array_unref);
  g_clear_pointer (&doc->chapters, g_array_unref);
  doc->n_pages = job->n_pages;
  doc->sizes = g_steal_pointer (&job->sizes);
  doc->labels = g_steal_pointer (&job->labels);
  doc->outline = g_steal_pointer (&job->outline);
  doc->chapters = g_steal_pointer (&job->chapters);
  doc->rtl = job->rtl;
  doc->max_width = 1;
  for (int i = 0; i < doc->n_pages; i++)
    doc->max_width = MAX (doc->max_width, doc->sizes[2 * i]);
  /* the links were the old pages' */
  g_hash_table_remove_all (doc->links);
}

static gboolean
deliver (gpointer data)
{
  Job *job = data;

  /* a layout is the document's whoever asked for it, and whether they still want to hear of it or not */
  if (job->kind == JOB_LAYOUT)
    {
      job->doc->layouts--;
      if (job->sizes && job->doc->loaded)
        {
          g_signal_emit (job->doc, signals[SIGNAL_LAYOUT_CHANGING], 0);
          take_pages (job->doc, job);
          g_signal_emit (job->doc, signals[SIGNAL_LAYOUT_CHANGED], 0);
        }
      job_free (job);
      return G_SOURCE_REMOVE;
    }

  if (job->callback && !g_cancellable_is_cancelled (job->cancellable))
    switch (job->kind)
      {
      case JOB_LOAD:
        {
          PdfDoc *doc = job->doc;

          doc->loading = FALSE;
          if (job->status == PDF_ENGINE_OK)
            {
              doc->loaded = TRUE;
              doc->locked = job->password != NULL && *job->password;
              doc->pictures = job->pictures;
              doc->reflowable = job->reflowable;
              take_pages (doc, job);
              for (guint i = 0; i < G_N_ELEMENTS (job->meta); i++)
                doc->meta[i] = g_steal_pointer (&job->meta[i]);
              doc->created = g_steal_pointer (&job->created);
              doc->modified = g_steal_pointer (&job->modified);
            }
          ((PdfDocLoaded) job->callback) (doc, job->status, job->data);
          break;
        }
      case JOB_RENDER:
      case JOB_COVER:
        {
          g_autoptr (GdkTexture) texture = NULL;

          if (job->pixels)
            texture = gdk_memory_texture_new (job->width, job->height, GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
                                              job->pixels, job->stride);
          ((PdfDocRendered) job->callback) (texture, job->data);
          break;
        }
      case JOB_LINKS:
        if (!g_hash_table_contains (job->doc->links, GINT_TO_POINTER (job->page)))
          g_hash_table_insert (job->doc->links, GINT_TO_POINTER (job->page), g_ptr_array_ref (job->links));
        ((PdfDocLinks) job->callback) (job->doc, job->page,
                                       g_hash_table_lookup (job->doc->links, GINT_TO_POINTER (job->page)), job->data);
        break;
      case JOB_TEXT:
        ((PdfDocText) job->callback) (job->doc, job->page, job->text ? job->text : "", job->data);
        break;
      case JOB_SEARCH:
        ((PdfDocFound) job->callback) (job->doc, job->page, job->hits, job->data);
        break;
      case JOB_QUIT:
      case JOB_LAYOUT:
        break;
      }
  else if (job->kind == JOB_LOAD)
    job->doc->loading = FALSE;
  job_free (job);
  return G_SOURCE_REMOVE;
}

static gpointer
worker (gpointer data)
{
  GAsyncQueue *queue = data;

  for (;;)
    {
      Job *job = g_async_queue_pop (queue);
      PdfDoc *doc = job->doc;

      if (job->kind == JOB_QUIT)
        {
          job_free (job);
          break;
        }
      if (!g_cancellable_is_cancelled (job->cancellable))
        switch (job->kind)
          {
          case JOB_LOAD:
            run_load (doc, job);
            break;
          case JOB_RENDER:
            if (doc->engine)
              job->pixels = pdf_engine_render (doc->engine, job->page, job->full_width, job->full_height, job->x,
                                               job->y, job->width, job->height, &job->stride);
            break;
          case JOB_LINKS:
            job->links = doc->engine ? pdf_engine_links (doc->engine, job->page) : NULL;
            if (!job->links)
              job->links = g_ptr_array_new ();
            break;
          case JOB_TEXT:
            job->text = doc->engine ? pdf_engine_page_text (doc->engine, job->page) : NULL;
            break;
          case JOB_SEARCH:
            if (doc->engine)
              run_search (doc, job);
            else
              job->hits = g_ptr_array_new ();
            break;
          case JOB_LAYOUT:
            if (doc->engine)
              run_layout (doc, job);
            break;
          case JOB_COVER:
            if (doc->engine)
              {
                int height = 0;

                job->pixels = pdf_engine_render_cover (doc->engine, job->width, &height, &job->stride);
                /* none of its own: the first page */
                if (!job->pixels && pdf_engine_n_pages (doc->engine) > 0)
                  {
                    double w, h;

                    pdf_engine_page_size (doc->engine, 0, &w, &h);
                    height = MAX (1, (int) (job->width * h / MAX (w, 1) + 0.5));
                    job->pixels = pdf_engine_render (doc->engine, 0, job->width, height, 0, 0, job->width, height,
                                                     &job->stride);
                  }
                job->height = height;
              }
            break;
          case JOB_QUIT:
            break;
          }
      /* answered (or freed) on the main loop, where the document's last reference may go. Always through an idle
       * source: g_main_context_invoke () would call it right here, on this thread, whenever the main loop is not
       * running at that moment (the default context is this thread's default too) */
      {
        GSource *source = g_idle_source_new ();

        g_source_set_priority (source, G_PRIORITY_DEFAULT);
        g_source_set_callback (source, deliver, job, NULL);
        g_source_set_static_name (source, "pdf-doc: deliver");
        g_source_attach (source, NULL);
        g_source_unref (source);
      }
    }
  g_async_queue_unref (queue);
  return NULL;
}

static Job *
job_new (PdfDoc *self, JobKind kind, int priority, int page, GCancellable *cancellable, gpointer callback,
         gpointer data)
{
  Job *job = g_new0 (Job, 1);

  job->kind = kind;
  job->priority = priority;
  job->seq = ++self->seq;
  job->doc = g_object_ref (self);
  job->cancellable = cancellable ? g_object_ref (cancellable) : NULL;
  job->page = page;
  job->callback = callback;
  job->data = data;
  return job;
}

static void
push (PdfDoc *self, Job *job)
{
  if (!self->thread)
    self->thread = g_thread_new ("pdf-doc", worker, g_async_queue_ref (self->queue));
  g_async_queue_push_sorted (self->queue, job, job_compare, NULL);
}

/* ---- the object ------------------------------------------------------------------------------------------------ */

static void
pdf_doc_finalize (GObject *object)
{
  PdfDoc *self = PDF_DOC (object);

  if (self->thread)
    {
      Job *quit = g_new0 (Job, 1);

      /* before anything: every job holds a reference, so none is left */
      quit->kind = JOB_QUIT;
      quit->priority = -1;
      g_async_queue_push_sorted (self->queue, quit, job_compare, NULL);
      g_thread_join (self->thread);
    }
  g_async_queue_unref (self->queue);
  g_clear_pointer (&self->engine, pdf_engine_free);
  g_free (self->path);
  g_free (self->sizes);
  g_strfreev (self->labels);
  g_clear_pointer (&self->outline, g_ptr_array_unref);
  g_clear_pointer (&self->chapters, g_array_unref);
  g_free ((char *) self->wanted.css);
  for (guint i = 0; i < G_N_ELEMENTS (self->meta); i++)
    g_free (self->meta[i]);
  g_clear_pointer (&self->created, g_date_time_unref);
  g_clear_pointer (&self->modified, g_date_time_unref);
  g_hash_table_unref (self->links);
  G_OBJECT_CLASS (pdf_doc_parent_class)->finalize (object);
}

static void
pdf_doc_class_init (PdfDocClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = pdf_doc_finalize;
  signals[SIGNAL_LAYOUT_CHANGING] = g_signal_new ("layout-changing", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                                  NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIGNAL_LAYOUT_CHANGED] = g_signal_new ("layout-changed", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0,
                                                 NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void
pdf_doc_init (PdfDoc *self)
{
  self->queue = g_async_queue_new ();
  self->links = g_hash_table_new_full (NULL, NULL, NULL, (GDestroyNotify) g_ptr_array_unref);
}

PdfDoc *
pdf_doc_new (void)
{
  return g_object_new (PDF_TYPE_DOC, NULL);
}

void
pdf_doc_load (PdfDoc *self, const char *path, const char *password, PdfDocLoaded loaded, gpointer data)
{
  Job *job;

  g_return_if_fail (!self->loaded && !self->loading);
  self->loading = TRUE;
  g_free (self->path);
  self->path = g_strdup (path);
  job = job_new (self, JOB_LOAD, PDF_PRIORITY_VISIBLE, 0, NULL, loaded, data);
  job->path = g_strdup (path);
  job->password = g_strdup (password);
  job->reflow = self->wanted;
  job->reflow.css = g_strdup (self->wanted.css);
  push (self, job);
}

static void
set_wanted (PdfDoc *self, const PdfReflow *reflow)
{
  char *css = g_strdup (reflow->css ? reflow->css : "");

  g_free ((char *) self->wanted.css);
  self->wanted = *reflow;
  self->wanted.css = css;
}

void
pdf_doc_set_reflow (PdfDoc *self, const PdfReflow *reflow)
{
  g_return_if_fail (!self->loaded && !self->loading);
  set_wanted (self, reflow);
}

const PdfReflow *
pdf_doc_get_reflow (PdfDoc *self)
{
  return &self->wanted;
}

gboolean
pdf_doc_is_laying_out (PdfDoc *self)
{
  return self->layouts > 0;
}

gboolean
pdf_doc_is_reflowable (PdfDoc *self)
{
  return self->reflowable;
}

gboolean
pdf_doc_is_right_to_left (PdfDoc *self)
{
  return self->rtl;
}

void
pdf_doc_relayout (PdfDoc *self, const PdfReflow *reflow)
{
  Job *job;

  if (!self->loaded || !self->reflowable)
    return;
  if (fabs (reflow->width - self->wanted.width) < 0.5 && fabs (reflow->height - self->wanted.height) < 0.5
      && fabs (reflow->em - self->wanted.em) < 0.01 && !g_strcmp0 (reflow->css ? reflow->css : "", self->wanted.css))
    return;
  set_wanted (self, reflow);
  job = job_new (self, JOB_LAYOUT, PRIORITY_LAYOUT, 0, NULL, NULL, NULL);
  self->layouts++;
  job->reflow = self->wanted;
  job->reflow.css = g_strdup (self->wanted.css);
  push (self, job);
}

/* the chapter page `page` is in, its first page and how many it has */
static int
chapter_of (PdfDoc *self, int page, int *first, int *count)
{
  int n = self->chapters ? (int) self->chapters->len : 0, c = 0;

  while (c + 1 < n && g_array_index (self->chapters, int, c + 1) <= page)
    c++;
  *first = n ? g_array_index (self->chapters, int, c) : 0;
  *count = (c + 1 < n ? g_array_index (self->chapters, int, c + 1) : self->n_pages) - *first;
  if (*count < 1)
    *count = 1;
  return c;
}

double
pdf_doc_position (PdfDoc *self, int page, double y)
{
  int first, count, c;

  if (self->n_pages < 1)
    return 0;
  page = CLAMP (page, 0, self->n_pages - 1);
  c = chapter_of (self, page, &first, &count);
  return c + MIN ((page - first + CLAMP (y, 0, 1)) / count, 0.999999);
}

void
pdf_doc_find_position (PdfDoc *self, double position, int *page, double *y)
{
  int n = self->chapters ? (int) self->chapters->len : 1, c, first, count;
  double x;

  if (self->n_pages < 1)
    {
      *page = 0;
      *y = 0;
      return;
    }
  c = CLAMP ((int) floor (MAX (position, 0)), 0, MAX (n - 1, 0));
  first = self->chapters && self->chapters->len ? g_array_index (self->chapters, int, c) : 0;
  chapter_of (self, first, &first, &count);
  /* the share through the chapter as pages; a whole page a hair under its number is that page */
  x = CLAMP (position - c, 0, 1) * count + 1e-7;
  *page = CLAMP (first + (int) floor (x), first, MIN (first + count, self->n_pages) - 1);
  *y = CLAMP (x - floor (x) - 1e-7, 0, 1);
  if (first + (int) floor (x) > *page)
    *y = 1;
}

void
pdf_doc_cover (PdfDoc *self, int width, PdfDocRendered done, gpointer data)
{
  Job *job = job_new (self, JOB_COVER, PDF_PRIORITY_BACKGROUND, 0, NULL, done, data);

  job->width = width;
  push (self, job);
}

gboolean
pdf_doc_is_loaded (PdfDoc *self)
{
  return self->loaded;
}

gboolean
pdf_doc_is_locked (PdfDoc *self)
{
  return self->locked;
}

const char *
pdf_doc_get_path (PdfDoc *self)
{
  return self->path;
}

gboolean
pdf_doc_is_pictures (PdfDoc *self)
{
  return self->pictures;
}

int
pdf_doc_get_n_pages (PdfDoc *self)
{
  return self->n_pages;
}

void
pdf_doc_get_page_size (PdfDoc *self, int page, double *width, double *height)
{
  gboolean ok = page >= 0 && page < self->n_pages;

  if (width)
    *width = ok ? self->sizes[2 * page] : 595;
  if (height)
    *height = ok ? self->sizes[2 * page + 1] : 842;
}

double
pdf_doc_get_max_width (PdfDoc *self)
{
  return self->max_width;
}

const char *
pdf_doc_get_page_label (PdfDoc *self, int page)
{
  return page >= 0 && page < self->n_pages && self->labels ? self->labels[page] : NULL;
}

char *
pdf_doc_page_name (PdfDoc *self, int page)
{
  const char *label = pdf_doc_get_page_label (self, page);

  return label ? g_strdup (label) : g_strdup_printf ("%d", page + 1);
}

int
pdf_doc_find_page (PdfDoc *self, const char *name)
{
  g_autofree char *text = g_strstrip (g_strdup (name ? name : ""));
  char *end = NULL;
  gint64 number;

  if (!*text)
    return -1;
  /* the labels first: a book's "iv" or "A-3" (and a label that is a number other than the page's own) */
  for (int i = 0; self->labels && i < self->n_pages; i++)
    if (self->labels[i] && !g_utf8_collate (self->labels[i], text))
      return i;
  for (int i = 0; self->labels && i < self->n_pages; i++)
    if (self->labels[i] && !g_ascii_strcasecmp (self->labels[i], text))
      return i;
  number = g_ascii_strtoll (text, &end, 10);
  if (end && !*end && number >= 1 && number <= self->n_pages)
    return (int) number - 1;
  return -1;
}

GPtrArray *
pdf_doc_get_outline (PdfDoc *self)
{
  return self->outline;
}

const char *
pdf_doc_get_metadata (PdfDoc *self, PdfMeta field)
{
  return field >= 0 && (guint) field < G_N_ELEMENTS (self->meta) ? self->meta[field] : NULL;
}

GDateTime *
pdf_doc_get_date (PdfDoc *self, gboolean modified)
{
  return modified ? self->modified : self->created;
}

void
pdf_doc_render (PdfDoc *self, int page, int full_width, int full_height, int x, int y, int width, int height,
                PdfPriority priority, GCancellable *cancellable, PdfDocRendered done, gpointer data)
{
  Job *job = job_new (self, JOB_RENDER, priority, page, cancellable, done, data);

  job->full_width = full_width;
  job->full_height = full_height;
  job->x = x;
  job->y = y;
  job->width = width;
  job->height = height;
  push (self, job);
}

GPtrArray *
pdf_doc_peek_links (PdfDoc *self, int page)
{
  return g_hash_table_lookup (self->links, GINT_TO_POINTER (page));
}

void
pdf_doc_links (PdfDoc *self, int page, GCancellable *cancellable, PdfDocLinks done, gpointer data)
{
  GPtrArray *links = pdf_doc_peek_links (self, page);

  if (links)
    {
      done (self, page, links, data);
      return;
    }
  push (self, job_new (self, JOB_LINKS, PDF_PRIORITY_NEAR, page, cancellable, done, data));
}

void
pdf_doc_text (PdfDoc *self, int page, PdfPriority priority, GCancellable *cancellable, PdfDocText done,
              gpointer data)
{
  push (self, job_new (self, JOB_TEXT, priority, page, cancellable, done, data));
}

void
pdf_doc_search (PdfDoc *self, int page, const char *query, GCancellable *cancellable, PdfDocFound done,
                gpointer data)
{
  Job *job = job_new (self, JOB_SEARCH, PDF_PRIORITY_SEARCH, page, cancellable, done, data);

  job->query = g_strdup (query);
  push (self, job);
}
