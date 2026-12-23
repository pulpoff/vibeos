/* pod-add: see pod-add.h.
 *
 * Left out of what the original offers here: adding a local folder of audio files as a podcast (the app reads feeds
 * only), and the search of a directory that needs a key or an account (Podcast Index). The directories used are
 * Apple's iTunes Search API (its search, its lookup and its top charts), fyyd and gpodder.net, none of them with an
 * account; with POD_DIRECTORY_URL set (the tests), every request to them goes to POD_DIRECTORY_URL/KIND?QUERY.
 *
 * A directory's podcast whose feed cannot be had where it is listed (Apple lists some without one, Radio France's;
 * gpodder.net's and fyyd's listings are often years old) is looked for under its title and author in the directories
 * before the preview gives up, and the feeds found are tried in turn. */
#include "pod-add.h"
#include "pod-actions.h"
#include "pod-feed-page.h"
#include "pod-net.h"
#include "pod-parse.h"
#include "pod-refresh.h"
#include "pod-settings.h"
#include "pod-store.h"
#include "pod-widgets.h"
#include "pod-window.h"

#include <glib/gi18n.h>
#include <glib/gstdio.h>
#include <string.h>
#include <vibeos.h>

#define DIRECTORY_MAX_BYTES (4 * 1024 * 1024)
#define CHART_SIZE          50                  /* the top podcasts asked for: Discover's; Add podcast shows a few */
#define CHART_MAX_AGE       (24 * 3600)         /* the chart is kept in the cache for a day */
#define PREVIEW_EPISODES    25
#define IMPORT_AT_ONCE      3

/* ---- small helpers ---------------------------------------------------------------------------------------------- */

/* what an answer from the network comes back to: the page, while it is there (a weak reference), and a number */
typedef struct {
  GWeakRef ref;
  int      tag;
} Weak;

static Weak *
weak_new (gpointer object, int tag)
{
  Weak *weak = g_new0 (Weak, 1);

  g_weak_ref_init (&weak->ref, object);
  weak->tag = tag;
  return weak;
}

/* the object (a reference to drop), or NULL when it has gone; `weak` is freed */
static gpointer
weak_take (Weak *weak, int *tag)
{
  gpointer object = g_weak_ref_get (&weak->ref);

  if (tag)
    *tag = weak->tag;
  g_weak_ref_clear (&weak->ref);
  g_free (weak);
  return object;
}

static PodSearchResult *
result_copy (const PodSearchResult *r)
{
  PodSearchResult *copy = g_new0 (PodSearchResult, 1);

  copy->title = g_strdup (r->title);
  copy->author = g_strdup (r->author);
  copy->feed_url = g_strdup (r->feed_url);
  copy->image = g_strdup (r->image);
  copy->itunes_id = g_strdup (r->itunes_id);
  return copy;
}

static GtkWidget *
label_new (const char *text, const char *css_class, gboolean wrap)
{
  GtkWidget *label = gtk_label_new (text);

  gtk_label_set_xalign (GTK_LABEL (label), 0);
  if (css_class)
    gtk_widget_add_css_class (label, css_class);
  if (wrap)
    {
      gtk_label_set_wrap (GTK_LABEL (label), TRUE);
      gtk_label_set_wrap_mode (GTK_LABEL (label), PANGO_WRAP_WORD_CHAR);
    }
  return label;
}

/* a button filled with the primary colour (Subscribe, Import): libvibeos's, its label with no padding of its own, or
 * a phone's preview had room only for "Open pod…" */
static GtkWidget *
filled_button_new (const char *text, GtkWidget **label_out)
{
  GtkWidget *label = gtk_label_new (text), *button = gtk_button_new ();

  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_button_set_child (GTK_BUTTON (button), label);
  gtk_widget_add_css_class (button, "vibeos-filled-button");
  if (label_out)
    *label_out = label;
  return button;
}

/* a page's "loading", at the top of where its content will be */
static GtkWidget *
spinner_new (void)
{
  GtkWidget *spinner = gtk_spinner_new ();

  gtk_spinner_set_spinning (GTK_SPINNER (spinner), TRUE);
  gtk_widget_add_css_class (spinner, "pod-loading");
  gtk_widget_set_halign (spinner, GTK_ALIGN_CENTER);
  gtk_widget_set_valign (spinner, GTK_ALIGN_START);
  return spinner;
}

/* the pages here are boxes of their own type, top to bottom: a bar, then what scrolls */
static void
page_setup (GtkWidget *page)
{
  gtk_orientable_set_orientation (GTK_ORIENTABLE (gtk_widget_get_layout_manager (page)), GTK_ORIENTATION_VERTICAL);
  gtk_widget_add_css_class (page, "pod-page");
  gtk_widget_set_hexpand (page, TRUE);
  gtk_widget_set_vexpand (page, TRUE);
}

static void
page_append (GtkWidget *page, GtkWidget *child)
{
  gtk_widget_set_parent (child, page);
}

static void
page_clear (GtkWidget *page)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (page)))
    gtk_widget_unparent (child);
}

static GtkWidget *
page_bar (GtkWidget *page, const char *title)
{
  GtkWidget *bar = vibeos_top_bar_new (title);

  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (bar), TRUE);
  g_signal_connect_swapped (bar, "back", G_CALLBACK (pod_window_pop), page);
  return bar;
}

/* ---- the directories ---------------------------------------------------------------------------------------- */

typedef enum {
  DIR_ALL = -1,
  DIR_ITUNES,
  DIR_FYYD,
  DIR_GPODDER,
  N_DIRS,
} Directory;

/* their names, which are not translated */
static const char *const dir_names[N_DIRS] = { "Apple Podcasts", "fyyd", "gpodder.net" };
static const char *const dir_kinds[N_DIRS] = { "itunes", "fyyd", "gpodder" };

/* `url`, a directory's, or the tests' server in its place */
static char *
directory_url (const char *kind, const char *url)
{
  const char *test = g_getenv ("POD_DIRECTORY_URL");
  const char *query;

  if (!test || !*test)
    return g_strdup (url);
  query = strchr (url, '?');
  return g_strdup_printf ("%s/%s%s", test, kind, query ? query : "");
}

static char *
search_url (Directory dir, const char *text)
{
  g_autofree char *url = dir == DIR_ITUNES ? pod_search_itunes_url (text)
                         : dir == DIR_FYYD ? pod_search_fyyd_url (text)
                                           : pod_search_gpodder_url (text);

  return directory_url (dir_kinds[dir], url);
}

static GPtrArray *
search_parse (Directory dir, GBytes *body, GError **error)
{
  gsize size;
  const char *data = g_bytes_get_data (body, &size);

  switch (dir)
    {
    case DIR_ITUNES:
      return pod_search_parse_itunes (data, size, error);
    case DIR_FYYD:
      return pod_search_parse_fyyd (data, size, error);
    default:
      return pod_search_parse_gpodder (data, size, error);
    }
}

/* ---- the countries of Apple's charts ---- */

static const struct {
  const char *code, *name;
} countries[] = {
  { "ar", N_("Argentina") }, { "au", N_("Australia") }, { "at", N_("Austria") }, { "be", N_("Belgium") },
  { "br", N_("Brazil") }, { "ca", N_("Canada") }, { "cl", N_("Chile") }, { "cz", N_("Czechia") },
  { "dk", N_("Denmark") }, { "fi", N_("Finland") }, { "fr", N_("France") }, { "de", N_("Germany") },
  { "gr", N_("Greece") }, { "hu", N_("Hungary") }, { "in", N_("India") }, { "ie", N_("Ireland") },
  { "il", N_("Israel") }, { "it", N_("Italy") }, { "jp", N_("Japan") }, { "mx", N_("Mexico") },
  { "nl", N_("Netherlands") }, { "nz", N_("New Zealand") }, { "no", N_("Norway") }, { "pl", N_("Poland") },
  { "pt", N_("Portugal") }, { "ro", N_("Romania") }, { "za", N_("South Africa") }, { "kr", N_("South Korea") },
  { "es", N_("Spain") }, { "se", N_("Sweden") }, { "ch", N_("Switzerland") }, { "tr", N_("Türkiye") },
  { "ua", N_("Ukraine") }, { "gb", N_("United Kingdom") }, { "us", N_("United States") },
};

static const char *
country_name (const char *code)
{
  for (guint i = 0; i < G_N_ELEMENTS (countries); i++)
    if (!g_strcmp0 (countries[i].code, code))
      return _(countries[i].name);
  return code;
}

/* the country of a locale's name ("de_AT.UTF-8": "at"), or NULL */
static char *
country_of (const char *locale)
{
  const char *u = locale ? strchr (locale, '_') : NULL;

  if (!u || !g_ascii_isalpha (u[1]) || !g_ascii_isalpha (u[2]) || g_ascii_isalpha (u[3]))
    return NULL;
  return g_ascii_strdown (u + 1, 2);
}

/* the chart's country: the one chosen in Discover, else the user's locale's, else the United States' */
static char *
chart_country (void)
{
  static const char *const vars[] = { "LC_ALL", "LC_MESSAGES", "LANG" };
  g_autofree char *chosen = pod_store_get_meta (pod_store_get_default (), "directory-country");
  const char *const *names = g_get_language_names ();

  if (chosen && strlen (chosen) == 2)
    return g_steal_pointer (&chosen);
  for (guint i = 0; names[i]; i++)
    {
      char *country = country_of (names[i]);

      if (country)
        return country;
    }
  for (guint i = 0; i < G_N_ELEMENTS (vars); i++)
    {
      char *country = country_of (g_getenv (vars[i]));

      if (country)
        return country;
    }
  return g_strdup ("us");
}

/* ---- the chart: Apple's top podcasts of a country, their feeds looked up, kept a day ---- */

typedef struct {
  char   *country;
  GBytes *top;
} Chart;

static void
chart_free (gpointer data)
{
  Chart *c = data;

  g_free (c->country);
  g_clear_pointer (&c->top, g_bytes_unref);
  g_free (c);
}

static char *
chart_path (const char *country, const char *what)
{
  g_autofree char *name = g_strdup_printf ("chart-%s-%s.json", country, what);

  return g_build_filename (pod_cache_dir (), "directory", name, NULL);
}

static gboolean
fresh (const char *path)
{
  GStatBuf st;

  return g_stat (path, &st) == 0 && (gint64) st.st_mtime > g_get_real_time () / G_USEC_PER_SEC - CHART_MAX_AGE;
}

/* the chart's podcasts with their feeds' addresses and the lookup's larger pictures; those the lookup does not know
 * left out */
static GPtrArray *
chart_merge (GBytes *top, GBytes *lookup, GError **error)
{
  gsize n_top, n_lookup;
  const char *d_top = g_bytes_get_data (top, &n_top), *d_lookup = g_bytes_get_data (lookup, &n_lookup);
  g_autoptr (GPtrArray) chart = pod_search_parse_itunes_top (d_top, n_top, error);
  g_autoptr (GPtrArray) found = NULL;
  g_autoptr (GHashTable) by_id = g_hash_table_new (g_str_hash, g_str_equal);
  GPtrArray *out;

  if (!chart)
    return NULL;
  found = pod_search_parse_itunes (d_lookup, n_lookup, error);
  if (!found)
    return NULL;
  for (guint i = 0; i < found->len; i++)
    {
      PodSearchResult *r = found->pdata[i];

      if (r->itunes_id && r->feed_url)
        g_hash_table_insert (by_id, r->itunes_id, r);
    }
  out = g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free);
  for (guint i = 0; i < chart->len; i++)
    {
      PodSearchResult *c = chart->pdata[i], *l = c->itunes_id ? g_hash_table_lookup (by_id, c->itunes_id) : NULL;
      PodSearchResult *r;

      if (!l)
        continue;
      r = result_copy (c);
      g_free (r->feed_url);
      r->feed_url = g_strdup (l->feed_url);
      if (l->image)
        {
          g_free (r->image);
          r->image = g_strdup (l->image);
        }
      if (!r->author && l->author)
        r->author = g_strdup (l->author);
      g_ptr_array_add (out, r);
    }
  return out;
}

static void
on_chart_lookup (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  Chart *c = g_task_get_task_data (task);
  GError *error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  GPtrArray *chart = fetch && fetch->body ? chart_merge (c->top, fetch->body, &error) : NULL;

  if (!chart)
    {
      g_task_return_error (task, error ? error : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "empty"));
      g_object_unref (task);
      return;
    }
  /* kept for a day: both answers, read again as they came */
  {
    g_autofree char *top = chart_path (c->country, "top"), *lookup = chart_path (c->country, "lookup");
    g_autofree char *dir = g_path_get_dirname (top);

    if (g_mkdir_with_parents (dir, 0700) == 0)
      {
        g_file_set_contents (top, g_bytes_get_data (c->top, NULL), g_bytes_get_size (c->top), NULL);
        g_file_set_contents (lookup, g_bytes_get_data (fetch->body, NULL), g_bytes_get_size (fetch->body), NULL);
      }
  }
  g_task_return_pointer (task, chart, (GDestroyNotify) g_ptr_array_unref);
  g_object_unref (task);
}

static void
on_chart_top (GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = data;
  Chart *c = g_task_get_task_data (task);
  GError *error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  g_autoptr (GPtrArray) chart = NULL;
  g_autoptr (GString) ids = g_string_new (NULL);
  g_autofree char *lookup = NULL, *url = NULL;

  if (fetch && fetch->body)
    chart = pod_search_parse_itunes_top (g_bytes_get_data (fetch->body, NULL), g_bytes_get_size (fetch->body),
                                         &error);
  if (!chart)
    {
      g_task_return_error (task, error ? error : g_error_new_literal (G_IO_ERROR, G_IO_ERROR_FAILED, "empty"));
      g_object_unref (task);
      return;
    }
  for (guint i = 0; i < chart->len; i++)
    {
      PodSearchResult *r = chart->pdata[i];

      if (r->itunes_id)
        g_string_append_printf (ids, "%s%s", ids->len ? "," : "", r->itunes_id);
    }
  if (!ids->len)
    {
      g_task_return_pointer (task, g_ptr_array_new_with_free_func ((GDestroyNotify) pod_search_result_free),
                             (GDestroyNotify) g_ptr_array_unref);
      g_object_unref (task);
      return;
    }
  c->top = g_bytes_ref (fetch->body);
  lookup = pod_search_itunes_lookup_url (ids->str);
  url = directory_url ("itunes-lookup", lookup);
  pod_net_fetch (url, NULL, NULL, DIRECTORY_MAX_BYTES, g_task_get_cancellable (task), on_chart_lookup, task);
}

/* the chart of `country`: from the cache while it is a day old at most, else from Apple */
static void
chart_get (const char *country, GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
  GTask *task = g_task_new (NULL, cancellable, callback, data);
  Chart *c = g_new0 (Chart, 1);
  g_autofree char *top_path = chart_path (country, "top"), *lookup_path = chart_path (country, "lookup");
  g_autofree char *top = NULL, *url = NULL;

  c->country = g_strdup (country);
  g_task_set_task_data (task, c, chart_free);
  if (fresh (top_path) && fresh (lookup_path))
    {
      g_autofree char *a = NULL, *b = NULL;
      gsize na, nb;

      if (g_file_get_contents (top_path, &a, &na, NULL) && g_file_get_contents (lookup_path, &b, &nb, NULL))
        {
          g_autoptr (GBytes) ba = g_bytes_new_take (g_steal_pointer (&a), na);
          g_autoptr (GBytes) bb = g_bytes_new_take (g_steal_pointer (&b), nb);
          GPtrArray *chart = chart_merge (ba, bb, NULL);

          if (chart)
            {
              g_task_return_pointer (task, chart, (GDestroyNotify) g_ptr_array_unref);
              g_object_unref (task);
              return;
            }
        }
    }
  top = pod_search_itunes_top_url (country, CHART_SIZE);
  url = directory_url ("itunes-top", top);
  pod_net_fetch (url, NULL, NULL, DIRECTORY_MAX_BYTES, cancellable, on_chart_top, task);
}

static GPtrArray *
chart_get_finish (GAsyncResult *result, GError **error)
{
  return g_task_propagate_pointer (G_TASK (result), error);
}

/* ---- a grid of covers ------------------------------------------------------------------------------------------ *
 *
 * As many columns as cells of about `cell` dp fit (`cell_wide` from 600 dp), never fewer than two. Add podcast's
 * ("few") shows three rows of them, two once there are six columns or more, and leaves the rest out; Discover's shows
 * them all. While the chart loads, grey squares stand in for the covers. */

#define POD_TYPE_ADD_GRID (pod_add_grid_get_type ())
G_DECLARE_FINAL_TYPE (PodAddGrid, pod_add_grid, POD, ADD_GRID, GtkWidget)

struct _PodAddGrid {
  GtkWidget parent_instance;
  int       cell, cell_wide, gap;
  gboolean  few, placeholders;
};

G_DEFINE_FINAL_TYPE (PodAddGrid, pod_add_grid, GTK_TYPE_WIDGET)

static void
grid_shape (PodAddGrid *self, int width, int *columns, int *shown, double *cell)
{
  int n = 0, target = width >= 600 ? self->cell_wide : self->cell, cols;

  for (GtkWidget *c = gtk_widget_get_first_child (GTK_WIDGET (self)); c; c = gtk_widget_get_next_sibling (c))
    n++;
  cols = MAX (2, (width + self->gap) / (target + self->gap));
  if (self->placeholders && !n)
    n = cols * 3;
  *columns = cols;
  *shown = self->few ? MIN (n, cols * (cols <= 5 ? 3 : 2)) : n;
  *cell = MAX (1.0, (width - (cols - 1) * self->gap) / (double) cols);
}

/* the rows' heights at `width` (each its tallest cell's), and their sum with the gaps */
static int
grid_rows (PodAddGrid *self, int width, GArray *heights)
{
  int columns, shown, total = 0, row = 0, i = 0;
  double cell;
  GtkWidget *c = gtk_widget_get_first_child (GTK_WIDGET (self));

  grid_shape (self, width, &columns, &shown, &cell);
  for (i = 0; i < shown; i++)
    {
      int min = 0, nat = (int) cell;

      if (c)
        {
          gtk_widget_measure (c, GTK_ORIENTATION_VERTICAL, (int) cell, &min, &nat, NULL, NULL);
          c = gtk_widget_get_next_sibling (c);
        }
      row = MAX (row, MAX (min, nat));
      if (i % columns == columns - 1 || i == shown - 1)
        {
          if (heights)
            g_array_append_val (heights, row);
          total += row + (total ? self->gap : 0);
          row = 0;
        }
    }
  return total;
}

static void
pod_add_grid_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                      int *minimum_baseline, int *natural_baseline)
{
  PodAddGrid *self = POD_ADD_GRID (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *minimum = *natural = 2 * 48 + self->gap;
  else
    *minimum = *natural = grid_rows (self, for_size > 0 ? for_size : 360, NULL);
}

static GtkSizeRequestMode
pod_add_grid_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
pod_add_grid_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  PodAddGrid *self = POD_ADD_GRID (widget);
  g_autoptr (GArray) heights = g_array_new (FALSE, FALSE, sizeof (int));
  gboolean rtl = gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL;
  int columns, shown, y = 0, i = 0;
  double cell;

  grid_rows (self, width, heights);
  grid_shape (self, width, &columns, &shown, &cell);
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c), i++)
    {
      int col = i % columns, row = i / columns;
      int x0 = (int) round (col * (cell + self->gap)), x1 = (int) round ((col + 1) * (cell + self->gap) - self->gap);
      GtkAllocation box;

      gtk_widget_set_child_visible (c, i < shown);
      if (i < shown)
        {
          if (col == 0 && row > 0)
            y += g_array_index (heights, int, row - 1) + self->gap;
          box = (GtkAllocation) { rtl ? width - x1 : x0, y, x1 - x0, g_array_index (heights, int, row) };
        }
      else
        {
          int min, nat;

          /* left out: below the grid, where nothing shows it */
          gtk_widget_measure (c, GTK_ORIENTATION_VERTICAL, x1 - x0, &min, &nat, NULL, NULL);
          box = (GtkAllocation) { 0, height, x1 - x0, MAX (min, nat) };
        }
      gtk_widget_size_allocate (c, &box, -1);
    }
}

static void
pod_add_grid_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodAddGrid *self = POD_ADD_GRID (widget);

  if (self->placeholders && !gtk_widget_get_first_child (widget))
    {
      int columns, shown, width = gtk_widget_get_width (widget);
      double cell;
      GdkRGBA fill = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGH);

      grid_shape (self, width, &columns, &shown, &cell);
      for (int i = 0; i < shown; i++)
        {
          GskRoundedRect box;

          gsk_rounded_rect_init_from_rect (&box, &GRAPHENE_RECT_INIT (round ((i % columns) * (cell + self->gap)),
                                                                      (i / columns) * (cell + self->gap), cell, cell),
                                           8);
          gtk_snapshot_push_rounded_clip (snapshot, &box);
          gtk_snapshot_append_color (snapshot, &fill, &box.bounds);
          gtk_snapshot_pop (snapshot);
        }
      return;
    }
  GTK_WIDGET_CLASS (pod_add_grid_parent_class)->snapshot (widget, snapshot);
}

static void
pod_add_grid_dispose (GObject *object)
{
  page_clear (GTK_WIDGET (object));
  G_OBJECT_CLASS (pod_add_grid_parent_class)->dispose (object);
}

static void
pod_add_grid_class_init (PodAddGridClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_add_grid_dispose;
  widget_class->measure = pod_add_grid_measure;
  widget_class->get_request_mode = pod_add_grid_get_request_mode;
  widget_class->size_allocate = pod_add_grid_size_allocate;
  widget_class->snapshot = pod_add_grid_snapshot;
  gtk_widget_class_set_css_name (widget_class, "podaddgrid");
}

static void
pod_add_grid_init (PodAddGrid *self)
{
  gtk_widget_set_overflow (GTK_WIDGET (self), GTK_OVERFLOW_HIDDEN);
  gtk_widget_set_hexpand (GTK_WIDGET (self), TRUE);
}

static GtkWidget *
pod_add_grid_new (int cell, int cell_wide, int gap, gboolean few)
{
  PodAddGrid *self = g_object_new (POD_TYPE_ADD_GRID, NULL);

  self->cell = cell;
  self->cell_wide = cell_wide;
  self->gap = gap;
  self->few = few;
  return GTK_WIDGET (self);
}

static void
pod_add_grid_set_placeholders (PodAddGrid *self, gboolean placeholders)
{
  self->placeholders = placeholders;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static GtkWidget *preview_page_new (const char *url, const char *title, const char *author, const char *image);

/* the grid's covers: the chart's podcasts, a tap opening each one's preview */
static void
on_chart_item (GtkWidget *press, gpointer data)
{
  PodSearchResult *r = g_object_get_data (G_OBJECT (press), "pod-result");

  pod_window_push_from (press, preview_page_new (r->feed_url, r->title, r->author, r->image), press);
}

static void
pod_add_grid_set (PodAddGrid *self, GPtrArray *chart, gboolean titles)
{
  page_clear (GTK_WIDGET (self));
  self->placeholders = FALSE;
  for (guint i = 0; chart && i < chart->len; i++)
    {
      PodSearchResult *r = chart->pdata[i];
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 6), *cover = pod_cover_new (0), *press;

      pod_cover_set (POD_COVER (cover), r->image, r->title);
      pod_cover_set_radius (POD_COVER (cover), 6);
      gtk_box_append (GTK_BOX (box), cover);
      if (titles)
        {
          GtkWidget *title = label_new (r->title, "pod-grid-title", TRUE);

          gtk_label_set_lines (GTK_LABEL (title), 2);
          gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
          gtk_widget_set_valign (title, GTK_ALIGN_START);
          gtk_box_append (GTK_BOX (box), title);
        }
      press = vibeos_pressable_new (box);
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (press), VIBEOS_RIPPLE_BOUNDED, 8);
      gtk_accessible_update_property (GTK_ACCESSIBLE (press), GTK_ACCESSIBLE_PROPERTY_LABEL, r->title, -1);
      g_object_set_data_full (G_OBJECT (press), "pod-result", result_copy (r),
                              (GDestroyNotify) pod_search_result_free);
      g_signal_connect (press, "clicked", G_CALLBACK (on_chart_item), NULL);
      gtk_widget_set_parent (press, GTK_WIDGET (self));
    }
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

/* ---- a blurred cover behind a card (the preview's header) ------------------------------------------------------ */

#define POD_TYPE_ADD_BACKDROP (pod_add_backdrop_get_type ())
G_DECLARE_FINAL_TYPE (PodAddBackdrop, pod_add_backdrop, POD, ADD_BACKDROP, GtkWidget)

struct _PodAddBackdrop {
  GtkWidget     parent_instance;
  GtkWidget    *child;
  GdkTexture   *texture;
  GdkRGBA       tint;
  char         *url;
  GCancellable *cancellable;
  int           band;           /* the darker band at its foot, dp */
};

G_DEFINE_FINAL_TYPE (PodAddBackdrop, pod_add_backdrop, GTK_TYPE_WIDGET)

static void
pod_add_backdrop_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                          int *minimum_baseline, int *natural_baseline)
{
  PodAddBackdrop *self = POD_ADD_BACKDROP (widget);

  gtk_widget_measure (self->child, orientation, for_size, minimum, natural, NULL, NULL);
}

static void
pod_add_backdrop_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  gtk_widget_size_allocate (POD_ADD_BACKDROP (widget)->child, &(GtkAllocation) { 0, 0, width, height }, -1);
}

static void
pod_add_backdrop_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  PodAddBackdrop *self = POD_ADD_BACKDROP (widget);
  float w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  graphene_rect_t all = GRAPHENE_RECT_INIT (0, 0, w, h);
  GdkRGBA dim = vibeos_color_alpha (VIBEOS_SCRIM, 0.42), band = vibeos_color_alpha (VIBEOS_SCRIM, 0.25);
  GskRoundedRect clip;

  gsk_rounded_rect_init_from_rect (&clip, &all, 16);
  gtk_snapshot_push_rounded_clip (snapshot, &clip);
  gtk_snapshot_append_color (snapshot, &self->tint, &all);
  if (self->texture)
    {
      float side = MAX (w, h) * 1.2f;

      gtk_snapshot_push_blur (snapshot, 24);
      gtk_snapshot_append_scaled_texture (snapshot, self->texture, GSK_SCALING_FILTER_LINEAR,
                                          &GRAPHENE_RECT_INIT ((w - side) / 2, (h - side) / 2, side, side));
      gtk_snapshot_pop (snapshot);
    }
  gtk_snapshot_append_color (snapshot, &dim, &all);
  if (self->band > 0 && self->band < h)
    gtk_snapshot_append_color (snapshot, &band, &GRAPHENE_RECT_INIT (0, h - self->band, w, self->band));
  gtk_snapshot_pop (snapshot);
  gtk_widget_snapshot_child (widget, self->child, snapshot);
}

static void
pod_add_backdrop_dispose (GObject *object)
{
  PodAddBackdrop *self = POD_ADD_BACKDROP (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_object (&self->texture);
  g_clear_pointer (&self->child, gtk_widget_unparent);
  g_clear_pointer (&self->url, g_free);
  G_OBJECT_CLASS (pod_add_backdrop_parent_class)->dispose (object);
}

static void
pod_add_backdrop_class_init (PodAddBackdropClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_add_backdrop_dispose;
  widget_class->measure = pod_add_backdrop_measure;
  widget_class->size_allocate = pod_add_backdrop_size_allocate;
  widget_class->snapshot = pod_add_backdrop_snapshot;
  gtk_widget_class_set_css_name (widget_class, "podaddbackdrop");
}

static void
pod_add_backdrop_init (PodAddBackdrop *self)
{
  self->tint = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGHEST);
}

static GtkWidget *
pod_add_backdrop_new (GtkWidget *child, int band)
{
  PodAddBackdrop *self = g_object_new (POD_TYPE_ADD_BACKDROP, NULL);

  self->child = child;
  self->band = band;
  gtk_widget_set_parent (child, GTK_WIDGET (self));
  return GTK_WIDGET (self);
}

static void
on_backdrop_texture (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GdkTexture) texture = pod_texture_load_finish (result, &error);
  g_autoptr (PodAddBackdrop) self = weak_take (data, NULL);

  if (!self || !texture)
    return;
  g_set_object (&self->texture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

/* the picture blurred behind, and meanwhile (or without one) a dark shade of the podcast's tint */
static void
pod_add_backdrop_set (PodAddBackdrop *self, const char *url, const char *title)
{
  GdkRGBA tint = pod_tint_for (title);

  self->tint = (GdkRGBA) { tint.red * 0.55f, tint.green * 0.55f, tint.blue * 0.55f, 1 };
  gtk_widget_queue_draw (GTK_WIDGET (self));
  if (!url || !g_strcmp0 (url, self->url))
    return;
  g_free (self->url);
  self->url = g_strdup (url);
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  /* small: it is blurred anyway */
  pod_texture_load (url, 96, self->cancellable, on_backdrop_texture, weak_new (self, 0));
}

/* ---- the preview -------------------------------------------------------------------------------------------- */

#define POD_TYPE_PREVIEW_PAGE (pod_preview_page_get_type ())
G_DECLARE_FINAL_TYPE (PodPreviewPage, pod_preview_page, POD, PREVIEW_PAGE, GtkWidget)

struct _PodPreviewPage {
  GtkWidget     parent_instance;
  char         *url, *final_url, *hint_title, *hint_author, *hint_image, *link;
  PodParsed    *parsed;
  gint64        feed_id;
  guint         hops;             /* web pages followed to their one feed: a few at most */
  gboolean      subscribing;      /* its episodes going into the library */
  /* a directory's podcast whose feed is not where it lists it (or Apple's, listed without its feed): the feeds the
   * directories list under its title, by its author, tried in turn */
  char         *listed_url;       /* where the directory listed it (NULL: nowhere) */
  gboolean      looked;           /* looked for in them */
  guint         looking;          /* their searches still to answer */
  GPtrArray    *elsewhere;        /* char *: the next to try */
  GPtrArray    *looked_in[N_DIRS];
  GHashTable   *tried;            /* pod_search_feed_key ()s of the feeds tried */
  GError       *listed_error;     /* why its listed feed failed: said if none of the others does better */
  GCancellable *cancellable;
  GtkWidget    *backdrop, *cover, *title, *author, *button, *button_label;
  GtkWidget    *stack, *description, *episodes, *error_title, *error_text, *retry, *choices, *progress;
};

G_DEFINE_FINAL_TYPE (PodPreviewPage, pod_preview_page, GTK_TYPE_WIDGET)

static void preview_load (PodPreviewPage *self);
static void preview_look_elsewhere (PodPreviewPage *self, gboolean apple);

/* the podcast at its address subscribed to already: its id, or 0 */
static gint64
subscribed_id (const char *url)
{
  g_autoptr (PodFeed) feed = url ? pod_store_feed_by_url (pod_store_get_default (), url) : NULL;

  return feed ? feed->id : 0;
}

/* feeds compared as pod_search_feed_key compares them (http and https, a slash at the end) */
static guint
pod_feed_key_hash (gconstpointer url)
{
  g_autofree char *key = pod_search_feed_key (url);

  return g_str_hash (key);
}

static gboolean
pod_feed_key_equal (gconstpointer a, gconstpointer b)
{
  g_autofree char *ka = pod_search_feed_key (a), *kb = pod_search_feed_key (b);

  return !strcmp (ka, kb);
}

/* A directory's listing of a podcast that is out of date: its feed is not there (any more), the server will not give
 * it, its host is gone, or what is there is no feed. Not a server's or the network's passing trouble */
static gboolean
listing_gone (const GError *error)
{
  if (!error)
    return FALSE;
  if (error->domain == POD_FEED_ERROR || error->domain == G_RESOLVER_ERROR)
    return error->domain == POD_FEED_ERROR
           || g_network_monitor_get_network_available (g_network_monitor_get_default ());
  return g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA)
         || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS);
}

/* Why a podcast could not be loaded, in plain words: `retry` says whether trying again may help (the server or the
 * network, not the address). The error's own message goes to the log (pod_preview). */
static char *
error_words (const GError *error, gboolean *retry)
{
  guint status = error ? pod_net_error_status (error) : 0;
  GNetworkMonitor *monitor = g_network_monitor_get_default ();

  *retry = TRUE;
  if (!error)
    return g_strdup (_("The podcast could not be loaded."));
  if (g_error_matches (error, POD_FEED_ERROR, POD_FEED_ERROR_EMPTY))
    return g_strdup (_("The podcast's server sent back nothing. Try again later."));
  if (error->domain == POD_FEED_ERROR)
    {
      *retry = FALSE;
      if (error->code == POD_FEED_ERROR_HTML)
        return g_strdup (_("This is a web page, and it names no podcast feed."));
      return g_strdup (_("What is at this address is not a podcast feed."));
    }
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND))
    {
      *retry = FALSE;
      return g_strdup (_("The podcast's feed is no longer at this address. The podcast may have moved or ended."));
    }
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED))
    {
      *retry = FALSE;
      return g_strdup (_("The podcast's server does not let this app read the feed."));
    }
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT))
    {
      *retry = FALSE;
      return g_strdup (_("This is not a web address."));
    }
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE))
    {
      *retry = FALSE;
      return g_strdup (_("The podcast's feed is too large for this app."));
    }
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_LINKS)
      || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA))
    {
      *retry = FALSE;
      return g_strdup (_("The podcast's server sends the app on to an address that leads nowhere."));
    }
  if (status == 429)
    return g_strdup (_("The podcast's server is busy. Try again later."));
  if (status >= 500)
    return g_strdup (_("The podcast's server has a problem right now. Try again later."));
  if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return g_strdup (_("The podcast could not be loaded."));
  /* the network's fault, or the server's */
  if (error->domain == G_RESOLVER_ERROR || error->domain == G_IO_ERROR || error->domain == G_TLS_ERROR)
    {
      if (!g_network_monitor_get_network_available (monitor))
        return g_strdup (_("There is no internet connection. Connect to a network and try again."));
      if (error->domain == G_RESOLVER_ERROR)
        return g_strdup (_("There is no server at this podcast's address. Check the address, or try again later."));
      if (error->domain == G_TLS_ERROR)
        return g_strdup (_("The podcast's server could not prove who it is, so the app did not trust it. Check that "
                           "the phone's date and time are right."));
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
        return g_strdup (_("The podcast's server did not answer in time. Try again later."));
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_PARTIAL_INPUT)
          || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED)
          || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_BROKEN_PIPE))
        return g_strdup (_("The connection to the podcast's server broke off. Try again."));
      if (g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED)
          || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_HOST_UNREACHABLE)
          || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_NETWORK_UNREACHABLE))
        return g_strdup (_("The podcast's server could not be reached. Try again later."));
    }
  /* TRANSLATORS: %s is the network's or the server's own message */
  return g_strdup_printf (_("The podcast could not be loaded: %s"), error->message);
}

static void
preview_update_button (PodPreviewPage *self)
{
  if (!self->subscribing)
    gtk_label_set_text (GTK_LABEL (self->button_label), self->feed_id ? _("Open podcast") : _("Subscribe"));
  gtk_widget_set_sensitive (self->button, !self->subscribing && (self->feed_id || self->parsed));
  gtk_widget_set_visible (self->button, self->subscribing || self->feed_id || self->parsed);
}

/* a big podcast's episodes go in a slice at a time: how far */
static void
on_subscribe_progress (guint done, guint total, gpointer data)
{
  g_autoptr (PodPreviewPage) self = g_weak_ref_get (&((Weak *) data)->ref);
  g_autofree char *text = NULL;

  if (!self || !self->subscribing || !total)
    return;
  /* TRANSLATORS: on the Subscribe button while a podcast's episodes go into the library: "Subscribing… 40%" */
  text = g_strdup_printf (_("Subscribing… %u%%"), (guint) ((guint64) done * 100 / total));
  gtk_label_set_text (GTK_LABEL (self->button_label), text);
}

static void preview_subscribe (PodPreviewPage *self);

static void
on_subscribe_retry (gpointer data)
{
  g_autoptr (PodPreviewPage) self = g_weak_ref_get (&((Weak *) data)->ref);

  if (self && !self->feed_id && !self->subscribing)
    preview_subscribe (self);
}

static void
weak_free (gpointer data)
{
  g_autoptr (GObject) object = weak_take (data, NULL);
}

static void
on_subscribed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  gint64 id = pod_subscribe_finish (result, &error);
  g_autoptr (PodPreviewPage) self = weak_take (data, NULL);

  if (!self)
    return;
  self->subscribing = FALSE;
  if (id)
    self->feed_id = id;
  else
    pod_window_toast_action (GTK_WIDGET (self), _("Subscribing to the podcast failed"), _("Try again"),
                             on_subscribe_retry, weak_new (self, 0), weak_free);
  preview_update_button (self);
}

static void
preview_subscribe (PodPreviewPage *self)
{
  Weak *weak;

  if (!self->parsed)
    return;
  weak = weak_new (self, 0);
  self->subscribing = TRUE;
  gtk_label_set_text (GTK_LABEL (self->button_label), _("Subscribing…"));
  preview_update_button (self);
  /* the progress and the end come back to the page while it is there (the same Weak, freed at the end) */
  pod_subscribe_async (self->final_url ? self->final_url : self->url, self->parsed, on_subscribe_progress, weak,
                       on_subscribed, weak);
}

static void
on_preview_button (GtkWidget *button, PodPreviewPage *self)
{
  if (self->feed_id)
    {
      /* the preview becomes the podcast's own page */
      pod_window_replace (GTK_WIDGET (self), pod_feed_page_new (self->feed_id));
      return;
    }
  if (!self->subscribing)
    preview_subscribe (self);
}

static void
preview_copy_address (gpointer data)
{
  PodPreviewPage *self = data;

  if (!self->url)
    return;
  gdk_clipboard_set_text (gtk_widget_get_clipboard (GTK_WIDGET (self)), self->final_url ? self->final_url : self->url);
  pod_window_toast (GTK_WIDGET (self), _("The podcast's address is copied"));
}

static void
preview_open_website (gpointer data)
{
  PodPreviewPage *self = data;

  if (self->link)
    pod_action_open_url (GTK_WIDGET (self), self->link);
}

static void
on_preview_more (GtkWidget *button, PodPreviewPage *self)
{
  VibeosMenu *menu = vibeos_menu_new ();

  if (self->link)
    vibeos_menu_append (menu, _("Visit website"), preview_open_website, self);
  if (self->url)
    vibeos_menu_append (menu, _("Copy address"), preview_copy_address, self);
  vibeos_menu_present (menu, button);
}

static void
on_description_pressed (GtkGestureClick *gesture, int n, double x, double y, GtkLabel *label)
{
  gboolean open = gtk_label_get_lines (label) < 0;

  gtk_label_set_lines (label, open ? 3 : -1);
  gtk_label_set_ellipsize (label, open ? PANGO_ELLIPSIZE_END : PANGO_ELLIPSIZE_NONE);
}

static gboolean
on_notes_link (GtkLabel *label, const char *uri, gpointer data)
{
  pod_action_open_url (GTK_WIDGET (label), uri);
  return TRUE;
}

/* an episode of the preview: its show notes in a sheet */
static void
on_preview_episode (GtkWidget *row, PodPreviewPage *self)
{
  guint index = GPOINTER_TO_UINT (g_object_get_data (G_OBJECT (row), "pod-index"));
  PodItem *item;
  GtkWidget *sheet, *box, *title, *meta, *notes;
  g_autofree char *date = NULL, *markup = NULL, *length = NULL, *line = NULL;

  if (!self->parsed || index >= self->parsed->items->len)
    return;
  item = self->parsed->items->pdata[index];
  date = pod_format_date (item->pub_date);
  length = pod_format_duration (item->duration_ms);
  line = g_strjoin (*date && *length ? " · " : "", date, length, NULL);
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (box, "pod-notes-sheet");
  title = label_new (item->title, "pod-add-notes-title", TRUE);
  gtk_box_append (GTK_BOX (box), title);
  meta = label_new (line, "pod-caption", TRUE);
  gtk_widget_set_visible (meta, *line);
  gtk_box_append (GTK_BOX (box), meta);
  markup = pod_html_to_markup (item->description ? item->description : "", FALSE);
  /* (its links the app's own: a drag on the notes scrolls the sheet) */
  notes = label_new (NULL, "pod-body", TRUE);
  g_signal_connect (notes, "activate-link", G_CALLBACK (on_notes_link), NULL);
  pod_text_set_markup (GTK_LABEL (notes), markup);
  gtk_widget_set_margin_top (notes, 8);
  gtk_box_append (GTK_BOX (box), notes);
  sheet = vibeos_sheet_new (NULL);
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), pod_scroll_new (box));
  vibeos_sheet_present (VIBEOS_SHEET (sheet), GTK_WIDGET (self));
}

static GtkWidget *
preview_episode_row (PodPreviewPage *self, PodItem *item, guint index)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *cover = pod_cover_new (56), *press;
  g_autofree char *date = pod_format_date (item->pub_date), *size = pod_format_size (item->size);
  g_autofree char *meta = g_strjoin (*date && *size ? " · " : "", date, size, NULL);
  g_autofree char *length = item->duration_ms > 0 ? pod_format_time (item->duration_ms) : g_strdup ("");
  GtkWidget *label;

  gtk_widget_add_css_class (row, "pod-preview-episode");
  pod_cover_set (POD_COVER (cover), item->image ? item->image : (self->parsed->image ? self->parsed->image
                                                                                     : self->hint_image),
                 self->parsed->title ? self->parsed->title : self->hint_title);
  pod_cover_set_radius (POD_COVER (cover), 6);
  gtk_widget_set_valign (cover, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), cover);
  label = label_new (meta, "pod-caption", FALSE);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_visible (label, *meta);
  gtk_box_append (GTK_BOX (text), label);
  label = label_new (item->title ? item->title : _("Untitled episode"), "pod-preview-episode-title", TRUE);
  gtk_label_set_lines (GTK_LABEL (label), 3);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), label);
  label = label_new (length, "pod-caption", FALSE);
  gtk_widget_add_css_class (label, "vibeos-tabular");
  gtk_widget_set_visible (label, *length);
  gtk_box_append (GTK_BOX (text), label);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), text);
  press = vibeos_pressable_new (row);
  g_object_set_data (G_OBJECT (press), "pod-index", GUINT_TO_POINTER (index));
  g_signal_connect (press, "clicked", G_CALLBACK (on_preview_episode), self);
  return press;
}

static void
preview_show (PodPreviewPage *self)
{
  PodParsed *p = self->parsed;
  const char *title = p->title && *p->title ? p->title : self->hint_title;
  const char *image = p->image ? p->image : self->hint_image;
  g_autofree char *about = pod_html_to_text (p->description ? p->description : "");
  GtkWidget *child;
  guint shown = 0;

  gtk_label_set_text (GTK_LABEL (self->title), title ? title : "");
  gtk_label_set_text (GTK_LABEL (self->author), p->author ? p->author : "");
  gtk_widget_set_visible (self->author, p->author && *p->author);
  pod_cover_set (POD_COVER (self->cover), image, title);
  pod_add_backdrop_set (POD_ADD_BACKDROP (self->backdrop), image, title);
  g_free (self->link);
  self->link = g_strdup (p->link);
  gtk_label_set_text (GTK_LABEL (self->description), *about ? about : _("This podcast has no description."));
  while ((child = gtk_widget_get_first_child (self->episodes)))
    gtk_box_remove (GTK_BOX (self->episodes), child);
  for (guint i = 0; i < p->items->len && shown < PREVIEW_EPISODES; i++)
    {
      PodItem *item = p->items->pdata[i];

      /* what can be played: an episode with its audio or video */
      if (!item->enclosure_url)
        continue;
      gtk_box_append (GTK_BOX (self->episodes), preview_episode_row (self, item, i));
      shown++;
    }
  if (!shown)
    gtk_box_append (GTK_BOX (self->episodes), label_new (_("This podcast has no episodes yet."), "pod-body", TRUE));
  if (!self->feed_id)
    self->feed_id = subscribed_id (self->final_url);
  preview_update_button (self);
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "ready");
}

static void
on_preview_choice (GtkWidget *row, PodPreviewPage *self)
{
  g_free (self->url);
  self->url = g_strdup (g_object_get_data (G_OBJECT (row), "pod-url"));
  preview_load (self);
}

/* a web page naming several feeds: the user chooses */
static void
preview_choose (PodPreviewPage *self, GPtrArray *found)
{
  GtkWidget *child;

  while ((child = gtk_widget_get_first_child (self->choices)))
    gtk_box_remove (GTK_BOX (self->choices), child);
  gtk_box_append (GTK_BOX (self->choices),
                  label_new (_("This web page offers more than one feed. Choose the one to preview."), "pod-body", TRUE));
  for (guint i = 0; i < found->len; i++)
    {
      PodLink *link = found->pdata[i];
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2), *press;
      GtkWidget *title = label_new (link->text && *link->text ? link->text : link->url, "pod-title", TRUE);
      GtkWidget *url = label_new (link->url, "pod-caption", FALSE);

      gtk_label_set_ellipsize (GTK_LABEL (url), PANGO_ELLIPSIZE_MIDDLE);
      gtk_box_append (GTK_BOX (box), title);
      gtk_box_append (GTK_BOX (box), url);
      gtk_widget_add_css_class (box, "pod-add-choice");
      press = vibeos_pressable_new (box);
      g_object_set_data_full (G_OBJECT (press), "pod-url", g_strdup (link->url), g_free);
      g_signal_connect (press, "clicked", G_CALLBACK (on_preview_choice), self);
      gtk_box_append (GTK_BOX (self->choices), press);
    }
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "choose");
}

/* the page's error: a title, why in plain words, and Try again where it may help */
static void
preview_error (PodPreviewPage *self, const char *title, const char *text, gboolean retry)
{
  gtk_label_set_text (GTK_LABEL (self->error_title), title);
  gtk_label_set_text (GTK_LABEL (self->error_text), text);
  gtk_widget_set_visible (self->retry, retry);
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "error");
}

/* what the loading is doing, under its spinner: a big feed takes a while */
static void
on_preview_progress (PodPreviewStage stage, guint page, gsize bytes, goffset total, gpointer data)
{
  PodPreviewPage *self = data;
  g_autofree char *text = NULL;

  if (stage == POD_PREVIEW_CONNECTING && page == 1)
    text = g_strdup (_("Asking the podcast's server…"));
  else if (stage == POD_PREVIEW_READING)
    text = g_strdup (_("Reading the episodes…"));
  else if (page > 1)
    /* TRANSLATORS: a feed in pages: "Loading more episodes (page 2)…" */
    text = g_strdup_printf (_("Loading more episodes (page %u)…"), page);
  else if (bytes && total > 0)
    {
      g_autofree char *got = g_format_size (bytes), *all = g_format_size (total);

      /* TRANSLATORS: "Loading the feed… 1.2 MB of 3.4 MB" */
      text = g_strdup_printf (_("Loading the feed… %s of %s"), got, all);
    }
  else if (bytes)
    {
      g_autofree char *got = g_format_size (bytes);

      /* TRANSLATORS: "Loading the feed… 1.2 MB" (its size not known) */
      text = g_strdup_printf (_("Loading the feed… %s"), got);
    }
  else
    text = g_strdup (_("Loading the feed…"));
  gtk_label_set_text (GTK_LABEL (self->progress), text);
}

static void
on_preview_loaded (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *final = NULL;
  g_autoptr (GPtrArray) found = NULL;
  g_autoptr (PodParsed) parsed = pod_preview_finish (result, &final, &found, &error);
  g_autoptr (PodPreviewPage) self = weak_take (data, NULL);

  if (!self || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (!parsed && found && found->len == 1 && self->hops < 3)
    {
      self->hops++;
      /* a web page naming its feed: that feed */
      g_free (self->url);
      self->url = g_strdup (((PodLink *) found->pdata[0])->url);
      preview_load (self);
      return;
    }
  if (!parsed && found && found->len > 1)
    {
      preview_choose (self, found);
      return;
    }
  if (!parsed && self->elsewhere && self->elsewhere->len)
    {
      /* found in another directory, but not there: the next it was found at */
      g_free (self->url);
      self->url = g_ptr_array_steal_index (self->elsewhere, 0);
      self->hops = 0;
      preview_load (self);
      return;
    }
  if (!parsed && !self->looked && self->hint_title && *self->hint_title && listing_gone (error))
    {
      /* the directory's listing is out of date: the podcast looked for under its title, its feed maybe moved */
      g_clear_error (&self->listed_error);
      self->listed_error = g_error_copy (error);
      preview_look_elsewhere (self, TRUE);
      return;
    }
  if (!parsed)
    {
      gboolean retry;
      /* (the listed feed's failure rather than the last of those found elsewhere, which may be another's) */
      g_autofree char *text = error_words (self->listed_error ? self->listed_error : error, &retry);

      preview_error (self, retry ? _("The podcast could not be loaded") : _("No podcast here"), text, retry);
      return;
    }
  g_clear_pointer (&self->parsed, pod_parsed_free);
  self->parsed = g_steal_pointer (&parsed);
  g_free (self->final_url);
  self->final_url = g_steal_pointer (&final);
  preview_show (self);
}

static void
on_looked_elsewhere (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  int d;
  g_autoptr (PodPreviewPage) self = weak_take (data, &d);
  GPtrArray *found = NULL;
  g_autoptr (GPtrArray) feeds = NULL;
  gboolean answered = FALSE;

  if (!self || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (fetch && fetch->body)
    found = search_parse (d, fetch->body, &error);
  if (found)
    self->looked_in[d] = found;
  else
    g_warning ("Looking for \"%s\" in %s failed: %s", self->hint_title, dir_names[d],
               error ? error->message : "no answer");
  if (--self->looking)
    return;
  feeds = pod_search_find (self->looked_in, G_N_ELEMENTS (self->looked_in), self->hint_title, self->hint_author);
  g_clear_pointer (&self->elsewhere, g_ptr_array_unref);
  self->elsewhere = g_ptr_array_new_with_free_func (g_free);
  for (guint i = 0; i < feeds->len; i++)
    {
      const char *url = ((PodSearchResult *) feeds->pdata[i])->feed_url;

      /* (not the one that failed) */
      if (!g_hash_table_contains (self->tried, url))
        g_ptr_array_add (self->elsewhere, g_strdup (url));
    }
  for (guint i = 0; i < G_N_ELEMENTS (self->looked_in); i++)
    {
      answered |= self->looked_in[i] != NULL;
      g_clear_pointer (&self->looked_in[i], g_ptr_array_unref);
    }
  if (self->elsewhere->len)
    {
      g_message ("\"%s\": %s; the podcast is listed at %s too", self->hint_title,
                 self->listed_url ? "its listed feed failed" : "Apple Podcasts gives no feed",
                 (char *) self->elsewhere->pdata[0]);
      g_free (self->url);
      self->url = g_ptr_array_steal_index (self->elsewhere, 0);
      self->hops = 0;
      preview_load (self);
      return;
    }
  if (self->listed_error)
    {
      gboolean retry;
      g_autofree char *text = error_words (self->listed_error, &retry);

      /* found nowhere else: why its own feed failed */
      preview_error (self, retry ? _("The podcast could not be loaded") : _("No podcast here"), text, retry);
      return;
    }
  if (!answered)
    {
      /* neither could be asked: not known to be Apple's alone. Try again asks again */
      self->looked = FALSE;
      preview_error (self, _("The podcast could not be loaded"),
                     g_network_monitor_get_network_available (g_network_monitor_get_default ())
                       ? _("Apple Podcasts gives no feed for this podcast, and the other podcast directories did not "
                           "answer. Try again later.")
                       : _("There is no internet connection. Connect to a network and try again."),
                     TRUE);
      return;
    }
  preview_load (self);
}

/* The podcast looked for under its title in the directories: when Apple lists it without its feed, in the others
 * (`apple` FALSE); when its listed feed is gone, in all of them. The feeds tried are not tried again. */
static void
preview_look_elsewhere (PodPreviewPage *self, gboolean apple)
{
  self->looked = TRUE;
  self->looking = 0;
  gtk_label_set_text (GTK_LABEL (self->progress), _("Looking for the podcast's feed in other directories…"));
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "loading");
  for (Directory d = apple ? DIR_ITUNES : DIR_FYYD; d < N_DIRS; d++)
    {
      g_autofree char *url = search_url (d, self->hint_title);

      self->looking++;
      pod_net_fetch (url, NULL, NULL, DIRECTORY_MAX_BYTES, self->cancellable, on_looked_elsewhere, weak_new (self, d));
    }
}

static void
preview_load (PodPreviewPage *self)
{
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  g_clear_pointer (&self->parsed, pod_parsed_free);
  g_clear_pointer (&self->final_url, g_free);
  if (!self->url && !self->looked && self->hint_title && *self->hint_title)
    {
      preview_update_button (self);
      preview_look_elsewhere (self, FALSE);
      return;
    }
  /* a podcast Apple lists without its feed, which no other directory has: there is no feed to load */
  if (!self->url)
    {
      if (self->hint_title)
        g_message ("\"%s\" cannot be subscribed to: Apple Podcasts gives no feed, and no other directory lists it",
                   self->hint_title);
      preview_update_button (self);
      preview_error (self, _("Only on Apple Podcasts"),
                     _("Apple Podcasts does not give out this podcast's feed, and no other directory lists it, so "
                       "it cannot be subscribed to here."), FALSE);
      return;
    }
  if (!self->feed_id)
    self->feed_id = subscribed_id (self->url);
  preview_update_button (self);
  g_hash_table_add (self->tried, g_strdup (self->url));
  gtk_label_set_text (GTK_LABEL (self->progress), "");
  gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "loading");
  /* (the progress comes to the page only until its cancellable is cancelled, at the latest when it goes) */
  pod_preview_full (self->url, self->cancellable, on_preview_progress, self, on_preview_loaded, weak_new (self, 0));
}

static void
on_preview_retry (GtkWidget *button, PodPreviewPage *self)
{
  /* from the start: its listed feed first, then the others */
  self->hops = 0;
  self->looked = FALSE;
  g_clear_error (&self->listed_error);
  g_clear_pointer (&self->elsewhere, g_ptr_array_unref);
  g_hash_table_remove_all (self->tried);
  g_free (self->url);
  self->url = g_strdup (self->listed_url);
  preview_load (self);
}

static void
pod_preview_page_dispose (GObject *object)
{
  PodPreviewPage *self = POD_PREVIEW_PAGE (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  g_clear_pointer (&self->parsed, pod_parsed_free);
  page_clear (GTK_WIDGET (self));
  G_OBJECT_CLASS (pod_preview_page_parent_class)->dispose (object);
}

static void
pod_preview_page_finalize (GObject *object)
{
  PodPreviewPage *self = POD_PREVIEW_PAGE (object);

  g_free (self->url);
  g_free (self->final_url);
  g_free (self->hint_title);
  g_free (self->hint_author);
  g_free (self->hint_image);
  g_free (self->link);
  g_free (self->listed_url);
  g_clear_pointer (&self->elsewhere, g_ptr_array_unref);
  for (guint i = 0; i < G_N_ELEMENTS (self->looked_in); i++)
    g_clear_pointer (&self->looked_in[i], g_ptr_array_unref);
  g_clear_pointer (&self->tried, g_hash_table_unref);
  g_clear_error (&self->listed_error);
  G_OBJECT_CLASS (pod_preview_page_parent_class)->finalize (object);
}

static void
pod_preview_page_class_init (PodPreviewPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_preview_page_dispose;
  G_OBJECT_CLASS (klass)->finalize = pod_preview_page_finalize;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podpreview");
}

static void
pod_preview_page_init (PodPreviewPage *self)
{
  page_setup (GTK_WIDGET (self));
}

/* a button on the card: its glyph white, over the blurred cover */
static GtkWidget *
card_button (const char *icon_name, const char *label)
{
  GtkWidget *button = vibeos_icon_button_new (icon_name);

  gtk_widget_add_css_class (button, "pod-card-button");
  gtk_accessible_update_property (GTK_ACCESSIBLE (button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  return button;
}

/* (`author`: to find a podcast that Apple lists without its feed by, in the other directories) */
static GtkWidget *
preview_page_new (const char *url, const char *title, const char *author, const char *image)
{
  PodPreviewPage *self = g_object_new (POD_TYPE_PREVIEW_PAGE, NULL);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *top = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *main = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16);
  GtkWidget *side = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2), *button, *box, *empty, *retry;

  self->url = g_strdup (url);
  self->listed_url = g_strdup (url);
  self->tried = g_hash_table_new_full (pod_feed_key_hash, pod_feed_key_equal, g_free, NULL);
  self->hint_title = g_strdup (title);
  self->hint_author = g_strdup (author);
  self->hint_image = g_strdup (image);

  /* the card: back and ⋮, the cover, the title and author, Subscribe; the cover blurred behind */
  button = card_button ("pod-cancel-symbolic", _("Close"));
  g_signal_connect_swapped (button, "clicked", G_CALLBACK (pod_window_pop), self);
  gtk_box_append (GTK_BOX (top), button);
  box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand (box, TRUE);
  gtk_box_append (GTK_BOX (top), box);
  button = card_button ("vibeos-more-symbolic", _("More options"));
  g_signal_connect (button, "clicked", G_CALLBACK (on_preview_more), self);
  gtk_box_append (GTK_BOX (top), button);
  gtk_widget_add_css_class (top, "pod-card-top");
  gtk_box_append (GTK_BOX (card), top);

  self->cover = pod_cover_new (112);
  pod_cover_set_radius (POD_COVER (self->cover), 12);
  pod_cover_set (POD_COVER (self->cover), image, title);
  gtk_widget_set_valign (self->cover, GTK_ALIGN_START);
  gtk_widget_set_margin_top (self->cover, 16);
  gtk_widget_set_margin_bottom (self->cover, 16);
  gtk_box_append (GTK_BOX (main), self->cover);
  self->title = label_new (title, "pod-preview-title", TRUE);
  gtk_label_set_lines (GTK_LABEL (self->title), 3);
  gtk_label_set_ellipsize (GTK_LABEL (self->title), PANGO_ELLIPSIZE_END);
  gtk_widget_set_vexpand (self->title, TRUE);
  gtk_widget_set_valign (self->title, GTK_ALIGN_END);
  gtk_box_append (GTK_BOX (side), self->title);
  self->author = label_new (NULL, "pod-preview-author", TRUE);
  gtk_label_set_lines (GTK_LABEL (self->author), 2);
  gtk_label_set_ellipsize (GTK_LABEL (self->author), PANGO_ELLIPSIZE_END);
  gtk_widget_set_visible (self->author, FALSE);
  gtk_box_append (GTK_BOX (side), self->author);
  self->button = filled_button_new (_("Subscribe"), &self->button_label);
  gtk_widget_set_halign (self->button, GTK_ALIGN_START);
  gtk_widget_set_margin_top (self->button, 16);
  g_signal_connect (self->button, "clicked", G_CALLBACK (on_preview_button), self);
  gtk_box_append (GTK_BOX (side), self->button);
  gtk_widget_set_hexpand (side, TRUE);
  gtk_box_append (GTK_BOX (main), side);
  gtk_widget_add_css_class (main, "pod-card-main");
  gtk_box_append (GTK_BOX (card), main);
  gtk_widget_add_css_class (card, "pod-preview-card");
  self->backdrop = pod_add_backdrop_new (card, 56);
  gtk_widget_add_css_class (self->backdrop, "pod-preview-backdrop");
  pod_add_backdrop_set (POD_ADD_BACKDROP (self->backdrop), image, title);
  gtk_box_append (GTK_BOX (column), self->backdrop);

  /* under it: loading, an error, a choice of feeds, or the description and the first episodes */
  self->stack = gtk_stack_new ();
  gtk_stack_set_vhomogeneous (GTK_STACK (self->stack), FALSE);
  gtk_stack_set_interpolate_size (GTK_STACK (self->stack), FALSE);
  /* loading: the spinner, and under it what it is doing */
  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  button = spinner_new ();
  gtk_widget_add_css_class (button, "pod-loading-progress");
  gtk_box_append (GTK_BOX (box), button);
  self->progress = label_new (NULL, "pod-caption", TRUE);
  gtk_widget_add_css_class (self->progress, "pod-loading-text");
  gtk_label_set_xalign (GTK_LABEL (self->progress), 0.5);
  gtk_label_set_justify (GTK_LABEL (self->progress), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (box), self->progress);
  gtk_stack_add_named (GTK_STACK (self->stack), box, "loading");

  empty = pod_empty_new ("pod-error-symbolic", _("No podcast here"), NULL);
  /* (pod_empty_new's title: after its icon) */
  self->error_title = gtk_widget_get_next_sibling (gtk_widget_get_first_child (empty));
  self->error_text = label_new (NULL, "pod-empty-text", TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->error_text), 0.5);
  gtk_label_set_justify (GTK_LABEL (self->error_text), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (empty), self->error_text);
  retry = vibeos_text_button_new (_("Try again"));
  gtk_widget_set_halign (retry, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top (retry, 8);
  g_signal_connect (retry, "clicked", G_CALLBACK (on_preview_retry), self);
  gtk_box_append (GTK_BOX (empty), retry);
  self->retry = retry;
  gtk_stack_add_named (GTK_STACK (self->stack), empty, "error");

  self->choices = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->choices, "pod-add-choices");
  gtk_stack_add_named (GTK_STACK (self->stack), self->choices, "choose");

  box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append (GTK_BOX (box), label_new (_("Description"), "pod-preview-header", FALSE));
  self->description = label_new (NULL, "pod-preview-description", TRUE);
  gtk_label_set_lines (GTK_LABEL (self->description), 3);
  gtk_label_set_ellipsize (GTK_LABEL (self->description), PANGO_ELLIPSIZE_END);
  {
    GtkGesture *click = gtk_gesture_click_new ();

    g_signal_connect (click, "released", G_CALLBACK (on_description_pressed), self->description);
    gtk_widget_add_controller (self->description, GTK_EVENT_CONTROLLER (click));
  }
  gtk_box_append (GTK_BOX (box), self->description);
  gtk_box_append (GTK_BOX (box), label_new (_("Episode preview"), "pod-preview-header", FALSE));
  self->episodes = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_add_css_class (self->episodes, "pod-preview-episodes");
  gtk_box_append (GTK_BOX (box), self->episodes);
  gtk_stack_add_named (GTK_STACK (self->stack), box, "ready");
  gtk_box_append (GTK_BOX (column), self->stack);
  gtk_widget_add_css_class (column, "pod-preview-column");

  page_append (GTK_WIDGET (self), pod_scroll_new (pod_clamp (column)));
  preview_load (self);
  return GTK_WIDGET (self);
}

GtkWidget *
pod_preview_page_new (const char *url, const char *title, const char *image)
{
  return preview_page_new (url, title, NULL, image);
}

/* ---- the search ------------------------------------------------------------------------------------------------ */

/* a podcast found, for the results' list */
#define POD_TYPE_ADD_RESULT (pod_add_result_get_type ())
G_DECLARE_FINAL_TYPE (PodAddResult, pod_add_result, POD, ADD_RESULT, GObject)

struct _PodAddResult {
  GObject          parent_instance;
  PodSearchResult *r;
  Directory        from;
};

G_DEFINE_FINAL_TYPE (PodAddResult, pod_add_result, G_TYPE_OBJECT)

static void
pod_add_result_finalize (GObject *object)
{
  pod_search_result_free (POD_ADD_RESULT (object)->r);
  G_OBJECT_CLASS (pod_add_result_parent_class)->finalize (object);
}

static void
pod_add_result_class_init (PodAddResultClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = pod_add_result_finalize;
}

static void
pod_add_result_init (PodAddResult *self)
{
}

#define POD_TYPE_SEARCH_PAGE (pod_search_page_get_type ())
G_DECLARE_FINAL_TYPE (PodSearchPage, pod_search_page, POD, SEARCH_PAGE, GtkWidget)

struct _PodSearchPage {
  GtkWidget     parent_instance;
  GtkWidget    *bar, *entry, *clear, *stack, *list, *errors, *errors_text, *failed_text, *spinner, *searching;
  GtkWidget    *sources;
  GListStore   *model;
  Directory     only;
  char         *text;
  GCancellable *cancellable;
  GPtrArray    *found[N_DIRS];
  char         *failed[N_DIRS];
  gboolean      pending[N_DIRS];
};

G_DEFINE_FINAL_TYPE (PodSearchPage, pod_search_page, GTK_TYPE_WIDGET)

static void
search_update (PodSearchPage *self)
{
  g_autoptr (GArray) picks = NULL;
  g_autoptr (GPtrArray) items = g_ptr_array_new_with_free_func (g_object_unref);
  g_autoptr (GString) errors = g_string_new (NULL);
  g_autoptr (GString) sources = g_string_new (NULL);
  gboolean pending = FALSE, any_ok = FALSE, any_failed = FALSE;

  for (int d = 0; d < N_DIRS; d++)
    {
      pending |= self->pending[d];
      if (self->failed[d])
        {
          any_failed = TRUE;
          if (errors->len)
            g_string_append_c (errors, '\n');
          /* TRANSLATORS: "fyyd did not answer: Could not connect" (a directory's name, then the error) */
          g_string_append_printf (errors, _("%s did not answer: %s"), dir_names[d], self->failed[d]);
        }
      if (!self->found[d])
        continue;
      any_ok = TRUE;
      if (self->found[d]->len)
        g_string_append_printf (sources, "%s%s", sources->len ? ", " : "", dir_names[d]);
    }
  /* one list: each podcast once, as the first directory lists it (another's older listings of it, whose feeds
   * are often gone, left out); one that Apple has alone is there too, and says so when it is opened */
  picks = pod_search_merge (self->found, N_DIRS);
  for (guint i = 0; i < picks->len; i++)
    {
      PodSearchPick *pick = &g_array_index (picks, PodSearchPick, i);
      PodAddResult *item = g_object_new (POD_TYPE_ADD_RESULT, NULL);

      item->r = result_copy (self->found[pick->list]->pdata[pick->index]);
      item->from = pick->list;
      g_ptr_array_add (items, item);
    }
  g_list_store_splice (self->model, 0, g_list_model_get_n_items (G_LIST_MODEL (self->model)), items->pdata,
                       items->len);
  if (!self->text || !*self->text)
    gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "hint");
  else if (items->len)
    gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "list");
  else if (pending)
    gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "loading");
  else if (!any_ok)
    {
      gtk_label_set_text (GTK_LABEL (self->failed_text), errors->str);
      gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "failed");
    }
  else
    gtk_stack_set_visible_child_name (GTK_STACK (self->stack), "none");
  /* the others' results stay while one directory failed */
  gtk_label_set_text (GTK_LABEL (self->errors_text), errors->str);
  gtk_widget_set_visible (self->errors, any_failed && items->len);
  gtk_widget_set_visible (self->spinner, pending && items->len);
  gtk_spinner_set_spinning (GTK_SPINNER (self->spinner), pending);
  gtk_widget_set_visible (self->searching, pending && items->len);
  if (sources->len)
    {
      /* TRANSLATORS: %s lists the directories searched: "Apple Podcasts, fyyd, gpodder.net" */
      g_autofree char *text = g_strdup_printf (_("Results from %s"), sources->str);

      gtk_label_set_text (GTK_LABEL (self->sources), text);
    }
  gtk_widget_set_visible (self->sources, sources->len && items->len);
}

static void
on_search_fetched (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (PodFetch) fetch = pod_net_fetch_finish (result, &error);
  int d;
  g_autoptr (PodSearchPage) self = weak_take (data, &d);
  GPtrArray *found = NULL;

  if (!self || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (fetch && fetch->body)
    found = search_parse (d, fetch->body, &error);
  self->pending[d] = FALSE;
  g_clear_pointer (&self->found[d], g_ptr_array_unref);
  g_clear_pointer (&self->failed[d], g_free);
  if (found)
    self->found[d] = found;
  else
    self->failed[d] = g_strdup (error ? error->message : _("no answer"));
  search_update (self);
}

static void
search_directory (PodSearchPage *self, Directory d)
{
  g_autofree char *url = search_url (d, self->text);

  self->pending[d] = TRUE;
  g_clear_pointer (&self->failed[d], g_free);
  pod_net_fetch (url, NULL, NULL, DIRECTORY_MAX_BYTES, self->cancellable, on_search_fetched, weak_new (self, d));
}

static void
search_start (PodSearchPage *self, const char *text)
{
  g_free (self->text);
  self->text = g_strstrip (g_strdup (text ? text : ""));
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  for (int d = 0; d < N_DIRS; d++)
    {
      g_clear_pointer (&self->found[d], g_ptr_array_unref);
      g_clear_pointer (&self->failed[d], g_free);
      self->pending[d] = FALSE;
      if (*self->text && (self->only == DIR_ALL || self->only == (Directory) d))
        search_directory (self, d);
    }
  search_update (self);
}

/* those that did not answer, asked again */
static void
on_search_retry (GtkWidget *button, PodSearchPage *self)
{
  for (int d = 0; d < N_DIRS; d++)
    if (self->failed[d])
      search_directory (self, d);
  search_update (self);
}

static void
on_search_activate (GtkEntry *entry, PodSearchPage *self)
{
  search_start (self, gtk_editable_get_text (GTK_EDITABLE (entry)));
}

static void
on_search_changed (GtkEditable *entry, PodSearchPage *self)
{
  gtk_widget_set_visible (self->clear, *gtk_editable_get_text (entry));
}

static void
on_search_clear (GtkWidget *button, PodSearchPage *self)
{
  gtk_editable_set_text (GTK_EDITABLE (self->entry), "");
  gtk_widget_grab_focus (self->entry);
}

static void
on_result_clicked (GtkWidget *press, GtkListItem *item)
{
  PodAddResult *result = gtk_list_item_get_item (item);

  if (result)
    pod_window_push_from (press,
                          preview_page_new (result->r->feed_url, result->r->title, result->r->author,
                                            result->r->image),
                          press);
}

static void
setup_result (GtkSignalListItemFactory *factory, GtkListItem *item, PodSearchPage *self)
{
  GtkWidget *row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8), *cover = pod_cover_new (56);
  GtkWidget *title = label_new (NULL, "pod-result-title", TRUE), *author = label_new (NULL, "pod-result-author", FALSE);
  GtkWidget *source = label_new (NULL, "pod-result-source", FALSE), *press;

  pod_cover_set_radius (POD_COVER (cover), 4);
  gtk_widget_set_valign (cover, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), cover);
  gtk_label_set_lines (GTK_LABEL (title), 2);
  gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (text), title);
  gtk_label_set_ellipsize (GTK_LABEL (author), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand (author, TRUE);
  gtk_box_append (GTK_BOX (line), author);
  gtk_widget_set_valign (source, GTK_ALIGN_BASELINE_FILL);
  gtk_box_append (GTK_BOX (line), source);
  gtk_box_append (GTK_BOX (text), line);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (row), text);
  gtk_widget_add_css_class (row, "pod-result");
  press = vibeos_pressable_new (row);
  g_object_set_data (G_OBJECT (press), "pod-cover", cover);
  g_object_set_data (G_OBJECT (press), "pod-title", title);
  g_object_set_data (G_OBJECT (press), "pod-author", author);
  g_object_set_data (G_OBJECT (press), "pod-source", source);
  g_signal_connect (press, "clicked", G_CALLBACK (on_result_clicked), item);
  gtk_list_item_set_activatable (item, FALSE);
  gtk_list_item_set_focusable (item, FALSE);
  gtk_list_item_set_child (item, pod_clamp (press));
}

static void
bind_result (GtkSignalListItemFactory *factory, GtkListItem *item, PodSearchPage *self)
{
  GtkWidget *press = vibeos_clamp_get_child (VIBEOS_CLAMP (gtk_list_item_get_child (item)));
  PodAddResult *result = gtk_list_item_get_item (item);
  PodSearchResult *r = result->r;

  pod_cover_set (POD_COVER (g_object_get_data (G_OBJECT (press), "pod-cover")), r->image, r->title);
  gtk_label_set_text (g_object_get_data (G_OBJECT (press), "pod-title"), r->title ? r->title : "");
  gtk_label_set_text (g_object_get_data (G_OBJECT (press), "pod-author"), r->author ? r->author : "");
  /* the directory that found it, when there are several */
  gtk_label_set_text (g_object_get_data (G_OBJECT (press), "pod-source"),
                      self->only == DIR_ALL ? dir_names[result->from] : "");
  gtk_accessible_update_property (GTK_ACCESSIBLE (press), GTK_ACCESSIBLE_PROPERTY_LABEL, r->title ? r->title : "",
                                  -1);
}

static void
pod_search_page_dispose (GObject *object)
{
  PodSearchPage *self = POD_SEARCH_PAGE (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  page_clear (GTK_WIDGET (self));
  g_clear_object (&self->model);
  for (int d = 0; d < N_DIRS; d++)
    {
      g_clear_pointer (&self->found[d], g_ptr_array_unref);
      g_clear_pointer (&self->failed[d], g_free);
    }
  G_OBJECT_CLASS (pod_search_page_parent_class)->dispose (object);
}

static void
pod_search_page_finalize (GObject *object)
{
  g_free (POD_SEARCH_PAGE (object)->text);
  G_OBJECT_CLASS (pod_search_page_parent_class)->finalize (object);
}

static void
pod_search_page_class_init (PodSearchPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_search_page_dispose;
  G_OBJECT_CLASS (klass)->finalize = pod_search_page_finalize;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podsearch");
}

static void
pod_search_page_init (PodSearchPage *self)
{
  page_setup (GTK_WIDGET (self));
}

static void
focus_entry (GtkWidget *entry)
{
  gtk_widget_grab_focus (entry);
}

static GtkWidget *
search_page_new (const char *text, Directory only)
{
  PodSearchPage *self = g_object_new (POD_TYPE_SEARCH_PAGE, NULL);
  GtkWidget *overlay = gtk_overlay_new (), *field = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12), *icon;
  GtkWidget *empty, *retry, *footer;
  GtkListItemFactory *factory = gtk_signal_list_item_factory_new ();
  g_autofree char *hint = NULL;

  self->only = only;
  /* TRANSLATORS: the search field's hint, %s a directory's name: "Search fyyd…" */
  hint = only == DIR_ALL ? g_strdup (_("Search podcasts…")) : g_strdup_printf (_("Search %s…"), dir_names[only]);

  /* the bar: back, and the search in place of the title, as the original has it */
  self->bar = vibeos_top_bar_new (NULL);
  vibeos_top_bar_set_back (VIBEOS_TOP_BAR (self->bar), TRUE);
  g_signal_connect_swapped (self->bar, "back", G_CALLBACK (pod_window_pop), self);
  self->clear = vibeos_top_bar_add_action (VIBEOS_TOP_BAR (self->bar), "pod-cancel-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (self->clear), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Clear"), -1);
  g_signal_connect (self->clear, "clicked", G_CALLBACK (on_search_clear), self);
  gtk_overlay_set_child (GTK_OVERLAY (overlay), self->bar);
  icon = gtk_image_new_from_icon_name ("pod-search-symbolic");
  gtk_widget_add_css_class (icon, "pod-search-icon");
  gtk_box_append (GTK_BOX (field), icon);
  self->entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->entry), hint);
  gtk_entry_set_input_hints (GTK_ENTRY (self->entry), GTK_INPUT_HINT_NO_EMOJI);
  gtk_widget_add_css_class (self->entry, "vibeos-search-entry");
  gtk_widget_set_hexpand (self->entry, TRUE);
  gtk_editable_set_text (GTK_EDITABLE (self->entry), text ? text : "");
  g_signal_connect (self->entry, "activate", G_CALLBACK (on_search_activate), self);
  g_signal_connect (self->entry, "changed", G_CALLBACK (on_search_changed), self);
  gtk_box_append (GTK_BOX (field), self->entry);
  gtk_widget_set_valign (field, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (field, "pod-bar-search");
  gtk_overlay_add_overlay (GTK_OVERLAY (overlay), field);
  /* the row as a phone's: on a wide window 360 dp in the middle, the header free on both sides (vibeos-search.h) */
  page_append (GTK_WIDGET (self), vibeos_search_clamp_new (overlay));

  /* a directory that did not answer, over the others' results */
  self->errors = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (self->errors, "pod-search-errors");
  self->errors_text = label_new (NULL, "pod-error-text", TRUE);
  gtk_widget_set_hexpand (self->errors_text, TRUE);
  gtk_box_append (GTK_BOX (self->errors), self->errors_text);
  retry = vibeos_text_button_new (_("Try again"));
  gtk_widget_set_valign (retry, GTK_ALIGN_CENTER);
  g_signal_connect (retry, "clicked", G_CALLBACK (on_search_retry), self);
  gtk_box_append (GTK_BOX (self->errors), retry);
  gtk_widget_set_visible (self->errors, FALSE);
  page_append (GTK_WIDGET (self), pod_clamp (self->errors));

  /* each state as tall as it needs, and in a scroll: a phone held sideways is short */
  self->stack = gtk_stack_new ();
  gtk_stack_set_vhomogeneous (GTK_STACK (self->stack), FALSE);
  gtk_stack_set_hhomogeneous (GTK_STACK (self->stack), FALSE);
  gtk_widget_set_vexpand (self->stack, TRUE);
  self->model = g_list_store_new (POD_TYPE_ADD_RESULT);
  g_signal_connect (factory, "setup", G_CALLBACK (setup_result), self);
  g_signal_connect (factory, "bind", G_CALLBACK (bind_result), self);
  self->list = gtk_list_view_new (GTK_SELECTION_MODEL (gtk_no_selection_new (g_object_ref (G_LIST_MODEL (self->model)))),
                                  factory);
  gtk_widget_add_css_class (self->list, "pod-results");
  gtk_stack_add_named (GTK_STACK (self->stack), pod_scroll_new (self->list), "list");
  gtk_stack_add_named (GTK_STACK (self->stack), spinner_new (), "loading");
  gtk_stack_add_named (GTK_STACK (self->stack),
                       pod_scroll_new (pod_empty_new ("pod-search-symbolic",
                                                      only == DIR_ALL ? _("Find a podcast") : dir_names[only],
                                                      _("Type its name, its author or what it is about, then "
                                                        "search."))),
                       "hint");
  gtk_stack_add_named (GTK_STACK (self->stack),
                       pod_scroll_new (pod_empty_new ("pod-search-symbolic", _("No podcasts found"),
                                                      _("Try other words, or add the podcast by its address."))),
                       "none");
  empty = pod_empty_new ("pod-error-symbolic", _("The search did not work"), NULL);
  self->failed_text = label_new (NULL, "pod-empty-text", TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->failed_text), 0.5);
  gtk_label_set_justify (GTK_LABEL (self->failed_text), GTK_JUSTIFY_CENTER);
  gtk_box_append (GTK_BOX (empty), self->failed_text);
  retry = vibeos_text_button_new (_("Try again"));
  gtk_widget_set_halign (retry, GTK_ALIGN_CENTER);
  gtk_widget_set_margin_top (retry, 8);
  g_signal_connect (retry, "clicked", G_CALLBACK (on_search_retry), self);
  gtk_box_append (GTK_BOX (empty), retry);
  gtk_stack_add_named (GTK_STACK (self->stack), pod_scroll_new (empty), "failed");
  page_append (GTK_WIDGET (self), self->stack);

  /* at the foot: still searching, and where the results come from */
  footer = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (footer, "pod-search-footer");
  self->spinner = gtk_spinner_new ();
  gtk_box_append (GTK_BOX (footer), self->spinner);
  self->searching = label_new (_("Searching…"), "pod-caption", FALSE);
  gtk_box_append (GTK_BOX (footer), self->searching);
  self->sources = label_new (NULL, "pod-caption", TRUE);
  gtk_label_set_xalign (GTK_LABEL (self->sources), 1);
  gtk_widget_set_hexpand (self->sources, TRUE);
  gtk_box_append (GTK_BOX (footer), self->sources);
  page_append (GTK_WIDGET (self), pod_clamp (footer));

  search_start (self, text);
  /* nothing to search for yet: the keyboard comes up for it */
  if (!text || !*text)
    g_signal_connect_object (self, "map", G_CALLBACK (focus_entry), self->entry,
                             G_CONNECT_SWAPPED | G_CONNECT_AFTER);
  return GTK_WIDGET (self);
}

GtkWidget *
pod_add_search_new (const char *text)
{
  return search_page_new (text, DIR_ALL);
}

/* ---- Discover: the whole chart, its country chosen ------------------------------------------------------------- */

#define POD_TYPE_DISCOVER_PAGE (pod_discover_page_get_type ())
G_DECLARE_FINAL_TYPE (PodDiscoverPage, pod_discover_page, POD, DISCOVER_PAGE, GtkWidget)

struct _PodDiscoverPage {
  GtkWidget     parent_instance;
  GtkWidget    *grid, *country, *status, *status_text;
  GCancellable *cancellable;
  char         *code;
};

G_DEFINE_FINAL_TYPE (PodDiscoverPage, pod_discover_page, GTK_TYPE_WIDGET)

static void discover_load (PodDiscoverPage *self);

static void
on_discover_chart (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) chart = chart_get_finish (result, &error);
  g_autoptr (PodDiscoverPage) self = weak_take (data, NULL);

  if (!self || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  pod_add_grid_set (POD_ADD_GRID (self->grid), chart, TRUE);
  gtk_label_set_text (GTK_LABEL (self->status_text), chart ? _("Apple Podcasts has no top podcasts for this country.")
                                                          : _("The top podcasts could not be loaded."));
  gtk_widget_set_visible (self->status, !chart || !chart->len);
}

static void
discover_load (PodDiscoverPage *self)
{
  g_free (self->code);
  self->code = chart_country ();
  gtk_label_set_text (GTK_LABEL (self->country), country_name (self->code));
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  pod_add_grid_set (POD_ADD_GRID (self->grid), NULL, TRUE);
  pod_add_grid_set_placeholders (POD_ADD_GRID (self->grid), TRUE);
  gtk_widget_set_visible (self->status, FALSE);
  chart_get (self->code, self->cancellable, on_discover_chart, weak_new (self, 0));
}

static void
on_discover_retry (GtkWidget *button, PodDiscoverPage *self)
{
  discover_load (self);
}

static void
on_country_picked (GtkWidget *picker, guint index, gpointer data)
{
  PodDiscoverPage *self = data;

  pod_store_set_meta (pod_store_get_default (), "directory-country", countries[index].code);
  discover_load (self);
  pod_window_pop (picker);
}

static void
on_country_clicked (GtkWidget *chip, PodDiscoverPage *self)
{
  g_autoptr (GPtrArray) labels = g_ptr_array_new ();
  guint selected = G_MAXUINT;
  GtkWidget *picker;

  for (guint i = 0; i < G_N_ELEMENTS (countries); i++)
    {
      g_ptr_array_add (labels, (gpointer) _(countries[i].name));
      if (!g_strcmp0 (countries[i].code, self->code))
        selected = i;
    }
  g_ptr_array_add (labels, NULL);
  picker = vibeos_settings_picker_new (_("Country"), (const char *const *) labels->pdata, selected, on_country_picked,
                                       self);
  g_signal_connect_swapped (vibeos_settings_page_get_bar (picker), "back", G_CALLBACK (pod_window_pop), picker);
  pod_window_push (GTK_WIDGET (self), picker);
}

static void
pod_discover_page_dispose (GObject *object)
{
  PodDiscoverPage *self = POD_DISCOVER_PAGE (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  page_clear (GTK_WIDGET (self));
  g_clear_pointer (&self->code, g_free);
  G_OBJECT_CLASS (pod_discover_page_parent_class)->dispose (object);
}

static void
pod_discover_page_class_init (PodDiscoverPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_discover_page_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "poddiscover");
}

static void
pod_discover_page_init (PodDiscoverPage *self)
{
  page_setup (GTK_WIDGET (self));
}

static GtkWidget *
discover_page_new (void)
{
  PodDiscoverPage *self = g_object_new (POD_TYPE_DISCOVER_PAGE, NULL);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *chip = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 6), *press, *icon, *retry;

  page_append (GTK_WIDGET (self), page_bar (GTK_WIDGET (self), _("Discover")));
  gtk_box_append (GTK_BOX (line), label_new (_("Top podcasts in"), "pod-body", FALSE));
  icon = gtk_image_new_from_icon_name ("pod-website-symbolic");
  gtk_box_append (GTK_BOX (chip), icon);
  self->country = label_new (NULL, NULL, FALSE);
  gtk_label_set_ellipsize (GTK_LABEL (self->country), PANGO_ELLIPSIZE_END);
  gtk_box_append (GTK_BOX (chip), self->country);
  gtk_box_append (GTK_BOX (chip), gtk_image_new_from_icon_name ("pod-collapse-symbolic"));
  gtk_widget_add_css_class (chip, "vibeos-chip");
  gtk_widget_add_css_class (chip, "pod-country");
  press = vibeos_pressable_new (chip);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (press), VIBEOS_RIPPLE_BOUNDED, 8);
  gtk_accessible_update_property (GTK_ACCESSIBLE (press), GTK_ACCESSIBLE_PROPERTY_LABEL, _("Country"), -1);
  g_signal_connect (press, "clicked", G_CALLBACK (on_country_clicked), self);
  gtk_widget_set_valign (press, GTK_ALIGN_CENTER);
  gtk_widget_set_hexpand (press, FALSE);
  gtk_box_append (GTK_BOX (line), press);
  gtk_widget_add_css_class (line, "pod-discover-line");
  gtk_box_append (GTK_BOX (column), line);

  self->status = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  self->status_text = label_new (NULL, "pod-body", TRUE);
  gtk_box_append (GTK_BOX (self->status), self->status_text);
  retry = vibeos_text_button_new (_("Try again"));
  gtk_widget_set_halign (retry, GTK_ALIGN_START);
  g_signal_connect (retry, "clicked", G_CALLBACK (on_discover_retry), self);
  gtk_box_append (GTK_BOX (self->status), retry);
  gtk_widget_add_css_class (self->status, "pod-add-status");
  gtk_box_append (GTK_BOX (column), self->status);

  self->grid = pod_add_grid_new (96, 128, 12, FALSE);
  gtk_widget_add_css_class (self->grid, "pod-discover-grid");
  gtk_box_append (GTK_BOX (column), self->grid);
  gtk_box_append (GTK_BOX (column), label_new (_("Suggestions from Apple Podcasts"), "pod-powered", TRUE));
  page_append (GTK_WIDGET (self), pod_scroll_new (pod_clamp (column)));
  discover_load (self);
  return GTK_WIDGET (self);
}

/* ---- importing a podcast list (OPML) ------------------------------------------------------------------------ */

#define POD_TYPE_IMPORT_PAGE (pod_import_page_get_type ())
G_DECLARE_FINAL_TYPE (PodImportPage, pod_import_page, POD, IMPORT_PAGE, GtkWidget)

typedef struct {
  PodOpmlEntry *entry;
  GtkWidget    *row, *check, *detail, *spinner, *status;
} ImportRow;

struct _PodImportPage {
  GtkWidget     parent_instance;
  GPtrArray    *entries;          /* PodOpmlEntry */
  GArray       *rows;             /* ImportRow */
  GtkWidget    *summary, *select_all, *select_none, *progress, *button, *button_label;
  GCancellable *cancellable;
  guint         next, running, added, failed, known, total;
  gboolean      importing, done;
};

G_DEFINE_FINAL_TYPE (PodImportPage, pod_import_page, GTK_TYPE_WIDGET)

static guint
import_selected (PodImportPage *self)
{
  guint n = 0;

  for (guint i = 0; i < self->rows->len; i++)
    n += gtk_check_button_get_active (GTK_CHECK_BUTTON (g_array_index (self->rows, ImportRow, i).check));
  return n;
}

static void
import_update (PodImportPage *self)
{
  guint n = import_selected (self);
  g_autofree char *text = NULL;

  if (self->done)
    {
      text = g_strdup (_("Done"));
      gtk_widget_set_sensitive (self->button, TRUE);
    }
  else if (self->importing)
    {
      guint finished = self->added + self->failed + self->known;

      /* TRANSLATORS: while importing: "Adding 3 of 12…" */
      text = g_strdup_printf (_("Adding %u of %u…"), MIN (finished + 1, self->total), self->total);
      gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (self->progress),
                                     self->total ? (double) finished / self->total : 0);
      gtk_widget_set_sensitive (self->button, FALSE);
    }
  else
    {
      text = n ? g_strdup_printf (ngettext ("Import %u podcast", "Import %u podcasts", n), n)
               : g_strdup (_("Import"));
      gtk_widget_set_sensitive (self->button, n > 0);
    }
  gtk_label_set_text (GTK_LABEL (self->button_label), text);
  gtk_widget_set_visible (self->progress, self->importing && !self->done);
}

static void
import_row_status (ImportRow *row, const char *icon, const char *detail, gboolean error)
{
  gtk_spinner_set_spinning (GTK_SPINNER (row->spinner), FALSE);
  gtk_widget_set_visible (row->spinner, FALSE);
  gtk_image_set_from_icon_name (GTK_IMAGE (row->status), icon);
  gtk_widget_set_visible (row->status, TRUE);
  if (error)
    gtk_widget_add_css_class (row->status, "pod-error-icon");
  gtk_label_set_text (GTK_LABEL (row->detail), detail);
  if (error)
    gtk_widget_add_css_class (row->detail, "pod-error-text");
}

static void import_next (PodImportPage *self);

static void
on_import_subscribed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  gint64 id = pod_subscribe_finish (result, &error);
  int index;
  g_autoptr (PodImportPage) self = weak_take (data, &index);
  ImportRow *row;

  if (!self)
    return;
  row = &g_array_index (self->rows, ImportRow, index);
  self->running--;
  if (id)
    {
      self->added++;
      import_row_status (row, "pod-check-symbolic", _("Added"), FALSE);
    }
  else
    {
      self->failed++;
      import_row_status (row, "pod-error-symbolic", _("Subscribing to the podcast failed"), TRUE);
    }
  import_next (self);
}

static void
on_import_previewed (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autofree char *final = NULL;
  g_autoptr (PodParsed) parsed = pod_preview_finish (result, &final, NULL, &error);
  int index;
  g_autoptr (PodImportPage) self = weak_take (data, &index);
  ImportRow *row;

  if (!self || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  row = &g_array_index (self->rows, ImportRow, index);
  if (parsed)
    {
      /* its episodes in a slice at a time, the window going on meanwhile; the next one asked for at the end */
      pod_subscribe_async (final, parsed, NULL, NULL, on_import_subscribed, weak_new (self, index));
      return;
    }
  self->running--;
  {
    gboolean retry;
    g_autofree char *text = error_words (error, &retry);

    self->failed++;
    import_row_status (row, "pod-error-symbolic", text, TRUE);
  }
  import_next (self);
}

/* the podcasts chosen, a few at a time; those subscribed to already are left as they are */
static void
import_next (PodImportPage *self)
{
  PodStore *store = pod_store_get_default ();

  while (self->running < IMPORT_AT_ONCE && self->next < self->rows->len)
    {
      guint index = self->next++;
      ImportRow *row = &g_array_index (self->rows, ImportRow, index);
      g_autofree char *url = NULL;
      g_autoptr (PodFeed) known = NULL;

      if (!gtk_check_button_get_active (GTK_CHECK_BUTTON (row->check)))
        continue;
      url = pod_normalize_feed_url (row->entry->url);
      known = url ? pod_store_feed_by_url (store, url) : NULL;
      if (!url)
        {
          self->failed++;
          import_row_status (row, "pod-error-symbolic", _("Not a web address"), TRUE);
          continue;
        }
      if (known)
        {
          self->known++;
          import_row_status (row, "pod-check-symbolic", _("Subscribed already"), FALSE);
          continue;
        }
      self->running++;
      gtk_widget_set_visible (row->spinner, TRUE);
      gtk_spinner_set_spinning (GTK_SPINNER (row->spinner), TRUE);
      pod_preview (url, self->cancellable, on_import_previewed, weak_new (self, index));
    }
  if (!self->running && self->next >= self->rows->len && !self->done)
    {
      g_autoptr (GString) text = g_string_new (NULL);

      self->done = TRUE;
      g_string_append_printf (text, ngettext ("%u podcast added", "%u podcasts added", self->added), self->added);
      if (self->known)
        {
          g_string_append (text, " · ");
          g_string_append_printf (text, ngettext ("%u subscribed already", "%u subscribed already", self->known),
                                  self->known);
        }
      if (self->failed)
        {
          g_string_append (text, " · ");
          g_string_append_printf (text, ngettext ("%u not added", "%u not added", self->failed), self->failed);
        }
      gtk_label_set_text (GTK_LABEL (self->summary), text->str);
      pod_window_toast (GTK_WIDGET (self), text->str);
    }
  import_update (self);
}

static void
on_import_button (GtkWidget *button, PodImportPage *self)
{
  if (self->done)
    {
      pod_window_pop (GTK_WIDGET (self));
      return;
    }
  if (self->importing)
    return;
  self->importing = TRUE;
  self->total = import_selected (self);
  self->next = 0;
  gtk_widget_set_sensitive (self->select_all, FALSE);
  gtk_widget_set_sensitive (self->select_none, FALSE);
  for (guint i = 0; i < self->rows->len; i++)
    gtk_widget_set_sensitive (g_array_index (self->rows, ImportRow, i).row, FALSE);
  import_next (self);
}

static void
import_select (PodImportPage *self, gboolean all)
{
  for (guint i = 0; i < self->rows->len; i++)
    {
      ImportRow *row = &g_array_index (self->rows, ImportRow, i);

      /* a podcast subscribed to already stays as it is */
      if (gtk_widget_get_sensitive (row->row))
        gtk_check_button_set_active (GTK_CHECK_BUTTON (row->check), all);
    }
  import_update (self);
}

static void
on_import_all (GtkWidget *button, PodImportPage *self)
{
  import_select (self, TRUE);
}

static void
on_import_none (GtkWidget *button, PodImportPage *self)
{
  import_select (self, FALSE);
}

static void
on_import_row (GtkWidget *press, PodImportPage *self)
{
  GtkCheckButton *check = g_object_get_data (G_OBJECT (press), "pod-check");

  gtk_check_button_set_active (check, !gtk_check_button_get_active (check));
  import_update (self);
}

static void
pod_import_page_dispose (GObject *object)
{
  PodImportPage *self = POD_IMPORT_PAGE (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  page_clear (GTK_WIDGET (self));
  g_clear_pointer (&self->rows, g_array_unref);
  g_clear_pointer (&self->entries, g_ptr_array_unref);
  G_OBJECT_CLASS (pod_import_page_parent_class)->dispose (object);
}

static void
pod_import_page_class_init (PodImportPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_import_page_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podimport");
}

static void
pod_import_page_init (PodImportPage *self)
{
  page_setup (GTK_WIDGET (self));
  self->cancellable = g_cancellable_new ();
  self->rows = g_array_new (FALSE, TRUE, sizeof (ImportRow));
}

/* the podcasts of a list, each with a check, all checked; Import subscribes to those checked */
static GtkWidget *
import_page_new (GPtrArray *entries)
{
  PodImportPage *self = g_object_new (POD_TYPE_IMPORT_PAGE, NULL);
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *list = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *foot = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  g_autofree char *count = g_strdup_printf (ngettext ("%u podcast in this list", "%u podcasts in this list",
                                                      entries->len), entries->len);

  self->entries = g_ptr_array_ref (entries);
  page_append (GTK_WIDGET (self), page_bar (GTK_WIDGET (self), _("Import podcasts")));
  self->summary = label_new (count, "pod-caption", TRUE);
  gtk_widget_set_hexpand (self->summary, TRUE);
  gtk_box_append (GTK_BOX (line), self->summary);
  self->select_all = vibeos_text_button_new (_("All"));
  g_signal_connect (self->select_all, "clicked", G_CALLBACK (on_import_all), self);
  gtk_box_append (GTK_BOX (line), self->select_all);
  self->select_none = vibeos_text_button_new (_("None"));
  g_signal_connect (self->select_none, "clicked", G_CALLBACK (on_import_none), self);
  gtk_box_append (GTK_BOX (line), self->select_none);
  gtk_widget_add_css_class (line, "pod-import-line");
  gtk_box_append (GTK_BOX (column), line);
  for (guint i = 0; i < entries->len; i++)
    {
      PodOpmlEntry *entry = entries->pdata[i];
      ImportRow row = { .entry = entry };
      g_autofree char *url = pod_normalize_feed_url (entry->url);
      g_autoptr (PodFeed) known = url ? pod_store_feed_by_url (pod_store_get_default (), url) : NULL;
      GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 16), *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
      GtkWidget *title = label_new (entry->title && *entry->title ? entry->title : entry->url, "pod-title", TRUE);

      /* those subscribed to already: shown so, not checked */
      row.check = gtk_check_button_new ();
      gtk_check_button_set_active (GTK_CHECK_BUTTON (row.check), !known);
      gtk_widget_set_can_target (row.check, FALSE);
      gtk_widget_set_can_focus (row.check, FALSE);
      gtk_widget_set_valign (row.check, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), row.check);
      gtk_label_set_lines (GTK_LABEL (title), 2);
      gtk_label_set_ellipsize (GTK_LABEL (title), PANGO_ELLIPSIZE_END);
      gtk_box_append (GTK_BOX (text), title);
      row.detail = label_new (known ? _("Subscribed already") : entry->url, "pod-caption", FALSE);
      gtk_label_set_ellipsize (GTK_LABEL (row.detail), PANGO_ELLIPSIZE_MIDDLE);
      gtk_box_append (GTK_BOX (text), row.detail);
      gtk_widget_set_hexpand (text, TRUE);
      gtk_widget_set_valign (text, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), text);
      row.spinner = gtk_spinner_new ();
      gtk_widget_set_visible (row.spinner, FALSE);
      gtk_widget_set_valign (row.spinner, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), row.spinner);
      row.status = gtk_image_new ();
      gtk_widget_add_css_class (row.status, "pod-import-status");
      gtk_widget_set_visible (row.status, FALSE);
      gtk_widget_set_valign (row.status, GTK_ALIGN_CENTER);
      gtk_box_append (GTK_BOX (box), row.status);
      gtk_widget_add_css_class (box, "pod-import-row");
      row.row = vibeos_pressable_new (box);
      g_object_set_data (G_OBJECT (row.row), "pod-check", row.check);
      gtk_accessible_update_property (GTK_ACCESSIBLE (row.row), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      entry->title ? entry->title : entry->url, -1);
      g_signal_connect (row.row, "clicked", G_CALLBACK (on_import_row), self);
      gtk_widget_set_sensitive (row.row, !known);
      gtk_box_append (GTK_BOX (list), row.row);
      g_array_append_val (self->rows, row);
    }
  gtk_box_append (GTK_BOX (column), list);
  page_append (GTK_WIDGET (self), pod_scroll_new (pod_clamp (column)));

  /* at the foot, out of the list: the progress, and Import (then Done) */
  self->progress = gtk_progress_bar_new ();
  gtk_widget_add_css_class (self->progress, "pod-progress");
  gtk_box_append (GTK_BOX (foot), self->progress);
  self->button = filled_button_new (NULL, &self->button_label);
  gtk_widget_set_halign (self->button, GTK_ALIGN_END);
  g_signal_connect (self->button, "clicked", G_CALLBACK (on_import_button), self);
  gtk_box_append (GTK_BOX (foot), self->button);
  gtk_widget_add_css_class (foot, "pod-import-foot");
  page_append (GTK_WIDGET (self), pod_clamp (foot));
  import_update (self);
  return GTK_WIDGET (self);
}

static void
on_opml_loaded (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) from = data;
  g_autoptr (GError) error = NULL;
  g_autofree char *contents = NULL;
  gsize length;
  g_autoptr (GPtrArray) entries = NULL;

  if (!g_file_load_contents_finish (G_FILE (source), result, &contents, &length, NULL, &error))
    {
      /* TRANSLATORS: %s is the system's message */
      g_autofree char *text = g_strdup_printf (_("The file could not be read: %s"), error->message);

      pod_window_toast (from, text);
      return;
    }
  entries = pod_opml_parse (contents, length, NULL);
  if (!entries)
    pod_window_toast (from, _("This file is not a podcast list (OPML)"));
  else if (!entries->len)
    pod_window_toast (from, _("This list has no podcasts in it"));
  else
    pod_window_push (from, import_page_new (entries));
}

static void
import_file (GtkWidget *from, GFile *file)
{
  g_file_load_contents_async (file, NULL, on_opml_loaded, g_object_ref (from));
}

static void
on_opml_chosen (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GtkWidget) from = data;
  g_autoptr (GFile) file = gtk_file_dialog_open_finish (GTK_FILE_DIALOG (source), result, NULL);

  if (file)
    import_file (from, file);
}

void
pod_add_import_opml (GtkWidget *from)
{
  g_autoptr (GtkFileDialog) dialog = gtk_file_dialog_new ();
  g_autoptr (GtkFileFilter) opml = gtk_file_filter_new ();
  g_autoptr (GtkFileFilter) any = gtk_file_filter_new ();
  g_autoptr (GListStore) filters = g_list_store_new (GTK_TYPE_FILE_FILTER);
  GtkRoot *root = gtk_widget_get_root (from);

  gtk_file_dialog_set_title (dialog, _("Import podcast list"));
  gtk_file_filter_set_name (opml, _("Podcast lists (OPML)"));
  gtk_file_filter_add_pattern (opml, "*.opml");
  gtk_file_filter_add_pattern (opml, "*.xml");
  gtk_file_filter_add_mime_type (opml, "text/x-opml");
  gtk_file_filter_add_mime_type (opml, "text/x-opml+xml");
  g_list_store_append (filters, opml);
  gtk_file_filter_set_name (any, _("All files"));
  gtk_file_filter_add_pattern (any, "*");
  g_list_store_append (filters, any);
  gtk_file_dialog_set_filters (dialog, G_LIST_MODEL (filters));
  gtk_file_dialog_set_default_filter (dialog, opml);
  gtk_file_dialog_open (dialog, GTK_IS_WINDOW (root) ? GTK_WINDOW (root) : NULL, NULL, on_opml_chosen,
                        g_object_ref (from));
}

/* ---- the address dialog ---------------------------------------------------------------------------------------- */

static void
on_address_response (VibeosDialog *dialog, int response, GtkWidget *entry)
{
  GtkWidget *from = g_object_get_data (G_OBJECT (dialog), "pod-from");
  g_autofree char *url = NULL;

  if (response != VIBEOS_RESPONSE_OK || !from)
    return;
  url = pod_normalize_feed_url (gtk_editable_get_text (GTK_EDITABLE (entry)));
  if (!url)
    {
      pod_window_toast (from, _("That is not a web address"));
      return;
    }
  pod_window_push (from, pod_preview_page_new (url, NULL, NULL));
}

static void
on_address_enter (GtkEntry *entry, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

/* an address on the clipboard fills the field, while it is empty */
static void
on_clipboard_text (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autofree char *text = gdk_clipboard_read_text_finish (GDK_CLIPBOARD (source), result, NULL);
  g_autoptr (GtkWidget) entry = weak_take (data, NULL);
  g_autofree char *url = NULL;

  if (!entry || !text)
    return;
  g_strstrip (text);
  if (!strstr (text, "://") && !g_str_has_prefix (text, "feed:"))
    return;
  url = pod_normalize_feed_url (text);
  if (url && !*gtk_editable_get_text (GTK_EDITABLE (entry)))
    {
      gtk_editable_set_text (GTK_EDITABLE (entry), url);
      gtk_editable_select_region (GTK_EDITABLE (entry), 0, -1);
    }
}

static void
address_dialog (GtkWidget *from)
{
  VibeosDialog *dialog = vibeos_dialog_new (_("Add podcast by its address"));
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 12), *entry = gtk_entry_new ();

  gtk_box_append (GTK_BOX (box), label_new (_("The address of the podcast's feed (RSS), or of its web page."),
                                            "vibeos-dialog-message", TRUE));
  gtk_entry_set_placeholder_text (GTK_ENTRY (entry), "https://");
  gtk_entry_set_input_purpose (GTK_ENTRY (entry), GTK_INPUT_PURPOSE_URL);
  gtk_entry_set_input_hints (GTK_ENTRY (entry), GTK_INPUT_HINT_NO_SPELLCHECK | GTK_INPUT_HINT_LOWERCASE);
  gtk_widget_add_css_class (entry, "vibeos-entry");
  g_signal_connect (entry, "activate", G_CALLBACK (on_address_enter), dialog);
  gtk_box_append (GTK_BOX (box), entry);
  vibeos_dialog_set_content (dialog, box);
  vibeos_dialog_add_button (dialog, _("Cancel"), VIBEOS_RESPONSE_CANCEL);
  vibeos_dialog_add_button (dialog, _("Add"), VIBEOS_RESPONSE_OK);
  g_object_set_data_full (G_OBJECT (dialog), "pod-from", g_object_ref (from), g_object_unref);
  g_signal_connect (dialog, "response", G_CALLBACK (on_address_response), entry);
  gdk_clipboard_read_text_async (gtk_widget_get_clipboard (from), NULL, on_clipboard_text, weak_new (entry, 0));
  vibeos_dialog_present (dialog, from);
}

/* ---- Add podcast ---------------------------------------------------------------------------------------------- */

#define POD_TYPE_ADD_PAGE (pod_add_page_get_type ())
G_DECLARE_FINAL_TYPE (PodAddPage, pod_add_page, POD, ADD_PAGE, GtkWidget)

struct _PodAddPage {
  GtkWidget     parent_instance;
  GtkWidget    *entry, *grid, *status, *status_text;
  GCancellable *cancellable;
  char         *country;
};

G_DEFINE_FINAL_TYPE (PodAddPage, pod_add_page, GTK_TYPE_WIDGET)

static void
on_add_chart (GObject *source, GAsyncResult *result, gpointer data)
{
  g_autoptr (GError) error = NULL;
  g_autoptr (GPtrArray) chart = chart_get_finish (result, &error);
  g_autoptr (PodAddPage) self = weak_take (data, NULL);

  if (!self || g_error_matches (error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  pod_add_grid_set (POD_ADD_GRID (self->grid), chart, FALSE);
  gtk_label_set_text (GTK_LABEL (self->status_text), chart ? _("Apple Podcasts has no suggestions for this country.")
                                                          : _("The suggestions could not be loaded."));
  gtk_widget_set_visible (self->status, !chart || !chart->len);
  gtk_widget_set_visible (self->grid, chart && chart->len);
}

static void
add_load_chart (PodAddPage *self)
{
  g_free (self->country);
  self->country = chart_country ();
  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  self->cancellable = g_cancellable_new ();
  pod_add_grid_set (POD_ADD_GRID (self->grid), NULL, FALSE);
  pod_add_grid_set_placeholders (POD_ADD_GRID (self->grid), TRUE);
  gtk_widget_set_visible (self->grid, TRUE);
  gtk_widget_set_visible (self->status, FALSE);
  chart_get (self->country, self->cancellable, on_add_chart, weak_new (self, 0));
}

/* back from Discover, where another country may have been chosen */
static void
on_add_map (PodAddPage *self)
{
  g_autofree char *country = chart_country ();

  if (g_strcmp0 (country, self->country))
    add_load_chart (self);
}

static void
on_add_retry (GtkWidget *button, PodAddPage *self)
{
  add_load_chart (self);
}

static void
on_add_search (GtkEntry *entry, PodAddPage *self)
{
  g_autofree char *text = g_strstrip (g_strdup (gtk_editable_get_text (GTK_EDITABLE (entry))));

  if (!*text)
    return;
  pod_window_push (GTK_WIDGET (self), pod_add_search_new (text));
  gtk_editable_set_text (GTK_EDITABLE (entry), "");
}

static void
on_discover (GtkWidget *button, PodAddPage *self)
{
  pod_window_push (GTK_WIDGET (self), discover_page_new ());
}

static void
on_way (GtkWidget *row, PodAddPage *self)
{
  int way = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (row), "pod-way"));

  switch (way)
    {
    case 0:
      address_dialog (GTK_WIDGET (self));
      break;
    case 1:
    case 2:
    case 3:
      pod_window_push_from (GTK_WIDGET (self), search_page_new (NULL, way - 1), row);
      break;
    default:
      pod_add_import_opml (GTK_WIDGET (self));
      break;
    }
}

/* one of the ways to a podcast: a glyph and a line */
static void
add_way (PodAddPage *self, GtkWidget *column, int way, const char *icon_name, const char *text)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0), *icon = gtk_image_new_from_icon_name (icon_name);
  GtkWidget *label = label_new (text, "pod-add-way-label", TRUE), *press;

  gtk_widget_add_css_class (icon, "pod-add-way-icon");
  gtk_box_append (GTK_BOX (box), icon);
  gtk_widget_set_hexpand (label, TRUE);
  gtk_box_append (GTK_BOX (box), label);
  gtk_widget_add_css_class (box, "pod-add-way");
  press = vibeos_pressable_new (box);
  g_object_set_data (G_OBJECT (press), "pod-way", GINT_TO_POINTER (way));
  g_signal_connect (press, "clicked", G_CALLBACK (on_way), self);
  gtk_box_append (GTK_BOX (column), press);
}

static gboolean
add_step (GtkWidget *page, const char *step, const char *arg)
{
  if (!strcmp (step, "search"))
    pod_window_push (page, pod_add_search_new (arg));
  else if (!strcmp (step, "preview"))
    /* (no address: a podcast Apple lists without its feed, nothing to look for it by) */
    pod_window_push (page, pod_preview_page_new (*arg ? arg : NULL, NULL, NULL));
  else if (!strcmp (step, "result"))
    {
      /* a directory's podcast, "TITLE|AUTHOR|URL" (no URL: Apple's, listed without its feed) */
      g_auto (GStrv) parts = g_strsplit (arg, "|", 3);
      guint n = g_strv_length (parts);

      pod_window_push (page, preview_page_new (n > 2 && *parts[2] ? parts[2] : NULL, n > 0 ? parts[0] : NULL,
                                               n > 1 ? parts[1] : NULL, NULL));
    }
  else if (!strcmp (step, "url"))
    address_dialog (page);
  else if (!strcmp (step, "discover"))
    pod_window_push (page, discover_page_new ());
  else if (!strcmp (step, "opml"))
    {
      g_autoptr (GFile) file = g_file_new_for_path (arg);

      import_file (page, file);
    }
  else
    return FALSE;
  return TRUE;
}

static void
pod_add_page_dispose (GObject *object)
{
  PodAddPage *self = POD_ADD_PAGE (object);

  g_cancellable_cancel (self->cancellable);
  g_clear_object (&self->cancellable);
  page_clear (GTK_WIDGET (self));
  g_clear_pointer (&self->country, g_free);
  G_OBJECT_CLASS (pod_add_page_parent_class)->dispose (object);
}

static void
pod_add_page_class_init (PodAddPageClass *klass)
{
  GtkWidgetClass *widget_class = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = pod_add_page_dispose;
  gtk_widget_class_set_layout_manager_type (widget_class, GTK_TYPE_BOX_LAYOUT);
  gtk_widget_class_set_css_name (widget_class, "podadd");
}

static void
pod_add_page_init (PodAddPage *self)
{
  page_setup (GTK_WIDGET (self));
}

GtkWidget *
pod_add_page_new (void)
{
  PodAddPage *self = g_object_new (POD_TYPE_ADD_PAGE, NULL);
  /* the pill's glyph and text where libvibeos's search bar has them: the glyph 16 dp in, the text 12 dp after it */
  GtkWidget *column = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0), *pill = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *line = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8), *icon, *more, *retry;

  page_append (GTK_WIDGET (self), page_bar (GTK_WIDGET (self), _("Add podcast")));

  /* the search: Enter searches every directory */
  icon = gtk_image_new_from_icon_name ("pod-search-symbolic");
  gtk_widget_add_css_class (icon, "pod-search-icon");
  gtk_box_append (GTK_BOX (pill), icon);
  self->entry = gtk_entry_new ();
  gtk_entry_set_placeholder_text (GTK_ENTRY (self->entry), _("Search podcasts…"));
  gtk_entry_set_input_hints (GTK_ENTRY (self->entry), GTK_INPUT_HINT_NO_EMOJI);
  gtk_widget_add_css_class (self->entry, "vibeos-search-entry");
  gtk_widget_set_hexpand (self->entry, TRUE);
  g_signal_connect (self->entry, "activate", G_CALLBACK (on_add_search), self);
  gtk_box_append (GTK_BOX (pill), self->entry);
  gtk_widget_add_css_class (pill, "vibeos-search-field");
  gtk_widget_add_css_class (pill, "pod-search-pill");
  /* with the room at its sides, as a phone's: on a wide window 360 dp in the middle (vibeos-search.h) */
  gtk_box_append (GTK_BOX (column), vibeos_search_clamp_new (pill));

  /* Apple's top podcasts here, and Discover for the rest */
  self->grid = pod_add_grid_new (76, 96, 8, TRUE);
  gtk_widget_add_css_class (self->grid, "pod-add-grid");
  gtk_box_append (GTK_BOX (column), self->grid);
  self->status = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  self->status_text = label_new (NULL, "pod-body", TRUE);
  gtk_widget_set_hexpand (self->status_text, TRUE);
  gtk_box_append (GTK_BOX (self->status), self->status_text);
  retry = vibeos_text_button_new (_("Try again"));
  gtk_widget_set_valign (retry, GTK_ALIGN_CENTER);
  g_signal_connect (retry, "clicked", G_CALLBACK (on_add_retry), self);
  gtk_box_append (GTK_BOX (self->status), retry);
  gtk_widget_add_css_class (self->status, "pod-add-status");
  gtk_box_append (GTK_BOX (column), self->status);
  {
    GtkWidget *powered = label_new (_("Suggestions from Apple Podcasts"), "pod-powered", TRUE);

    gtk_widget_set_hexpand (powered, TRUE);
    gtk_widget_set_valign (powered, GTK_ALIGN_CENTER);
    gtk_box_append (GTK_BOX (line), powered);
  }
  more = vibeos_text_button_new (_("Discover more"));
  gtk_widget_set_valign (more, GTK_ALIGN_CENTER);
  g_signal_connect (more, "clicked", G_CALLBACK (on_discover), self);
  gtk_box_append (GTK_BOX (line), more);
  gtk_widget_add_css_class (line, "pod-add-powered-line");
  gtk_box_append (GTK_BOX (column), line);

  /* the other ways in */
  add_way (self, column, 0, "pod-feed-symbolic", _("Add podcast by its address"));
  add_way (self, column, 1, "pod-search-symbolic", _("Search Apple Podcasts"));
  add_way (self, column, 2, "pod-search-symbolic", _("Search fyyd"));
  add_way (self, column, 3, "pod-search-symbolic", _("Search gpodder.net"));
  add_way (self, column, 4, "pod-import-symbolic", _("Import podcast list (OPML)"));
  gtk_widget_add_css_class (column, "pod-add-column");
  page_append (GTK_WIDGET (self), pod_scroll_new (pod_clamp (column)));

  g_object_set_data (G_OBJECT (self), "pod-step", (gpointer) add_step);
  g_signal_connect (self, "map", G_CALLBACK (on_add_map), NULL);
  add_load_chart (self);
  return GTK_WIDGET (self);
}
