/* The home layout: the dock, the pages' icons and the widgets. The first start takes the default layout the system
 * ships (vibeos-launcher/layout.json in /etc/xdg or /usr/share) and, without one, fills the dock from GNOME's
 * favourites and the pages with every other app: the phone's own apps (vibeos.*) on the first page, then GNOME's and
 * the rest from the second page on, each A→Z; apps installed later go to the first free cell. A cell may be empty:
 * an icon removed or uninstalled leaves its cell empty, and a drag can drop an icon on any cell. The GJS VibeOS's
 * file, plus null for an empty cell, plus the grid its cells are on ("columns", "rows"; 5 × 5 without them).
 *
 * The grid is a setting. On another one the icons keep their cells where the new grid has them, and the rest move to
 * the first free cells, from their own page on (model_set_grid). Each grid's layout is kept (layout-COLSxROWS.json)
 * when the grid changes, and going back to a grid gives its layout back, less the icons taken off the home screen
 * meanwhile and plus the ones put on it.
 *
 * Widgets (version 2 of the file) take w × h cells of a page; the cells under one hold no icon. The pages' arrays
 * cover every cell from the first, the top row's too. A file of version 1 (no "version") is from before widgets,
 * when the launcher's clock took the first page's top row and that page's cells started after it: it is read with
 * the row back in its cells and the clock as a digital clock widget across it, in the style that draws it as it
 * was, and copied aside as layout.json.v1 (a launcher from before widgets can be given it back). On another grid
 * the widgets stay, never dropped: within the grid, where they were if they fit there, else on the first room from
 * their own page on; the icons under them move to the first free cells. */
#include "model.h"
#include "apps.h"
#include "widgets.h"

#include <gio/gio.h>
#include <json-glib/json-glib.h>

static gboolean read_only;

void
model_set_read_only (void)
{
  read_only = TRUE;
}

static char *
layout_file (void)
{
  return g_build_filename (g_get_user_config_dir (), "vibeos-launcher", "layout.json", NULL);
}

/* a grid's own layout, kept while another grid is in use */
static char *
grid_file (int cols, int rows)
{
  g_autofree char *name = g_strdup_printf ("layout-%dx%d.json", cols, rows);
  return g_build_filename (g_get_user_config_dir (), "vibeos-launcher", name, NULL);
}

static GPtrArray *
id_list (void)
{
  return g_ptr_array_new_with_free_func (g_free);
}

static GPtrArray *
page_new (void)
{
  return id_list ();
}

static void
widget_free (ModelWidget *w)
{
  g_free (w->id);
  g_free (w->kind);
  g_free (w->style);
  g_free (w);
}

Model *
model_new (int cols, int rows, int dock_size)
{
  Model *self = g_new0 (Model, 1);
  self->cols = cols;
  self->rows = rows;
  self->dock_size = dock_size;
  self->dock = id_list ();
  self->pages = g_ptr_array_new_with_free_func ((GDestroyNotify) g_ptr_array_unref);
  self->widgets = g_ptr_array_new_with_free_func ((GDestroyNotify) widget_free);
  self->next_widget = 1;
  self->hidden = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
  return self;
}

void
model_free (Model *self)
{
  if (!self)
    return;
  g_ptr_array_unref (self->dock);
  g_ptr_array_unref (self->pages);
  g_ptr_array_unref (self->widgets);
  g_hash_table_unref (self->hidden);
  g_free (self);
}

int
model_per_page (Model *self)
{
  return self->cols * self->rows;
}

int
model_capacity (Model *self, int page)
{
  return MAX (1, model_per_page (self));
}

/* no empty cells at the end */
static void
trim (GPtrArray *cells)
{
  guint n = cells->len;
  while (n && !cells->pdata[n - 1])
    n--;
  g_ptr_array_set_size (cells, n);
}

static const char *
cell_get (GPtrArray *cells, int i)
{
  return cells && i >= 0 && i < (int) cells->len ? cells->pdata[i] : NULL;
}

/* the cell takes `id` (owned), the array growing to it */
static void
cell_set (GPtrArray *cells, int i, char *id)
{
  if (i >= (int) cells->len)
    g_ptr_array_set_size (cells, i + 1);
  g_free (cells->pdata[i]);
  cells->pdata[i] = id;
}

static char *
cell_steal (GPtrArray *cells, int i)
{
  if (i < 0 || i >= (int) cells->len)
    return NULL;
  char *id = cells->pdata[i];
  cells->pdata[i] = NULL;
  return id;
}

/* every page up to `page` is there */
static GPtrArray *
page_ensure (Model *self, int page)
{
  while ((int) self->pages->len <= page)
    g_ptr_array_add (self->pages, page_new ());
  return self->pages->pdata[page];
}

void
model_set_hidden (Model *self, char **hidden)
{
  g_hash_table_remove_all (self->hidden);
  for (char **h = hidden; h && *h; h++)
    g_hash_table_add (self->hidden, g_strdup (*h));
}

/* ---- widgets: where they are ------------------------------------------------------------------------------------ */

static gboolean
widget_has (const ModelWidget *w, int page, int col, int row)
{
  return w->page == page && col >= w->col && col < w->col + w->w && row >= w->row && row < w->row + w->h;
}

static gboolean
rects_meet (int ac, int ar, int aw, int ah, int bc, int br, int bw, int bh)
{
  return ac < bc + bw && bc < ac + aw && ar < br + bh && br < ar + ah;
}

ModelWidget *
model_widget_find (Model *self, const char *id)
{
  for (guint i = 0; id && i < self->widgets->len; i++) {
    ModelWidget *w = self->widgets->pdata[i];
    if (!g_strcmp0 (w->id, id))
      return w;
  }
  return NULL;
}

ModelWidget *
model_widget_at (Model *self, int page, int col, int row)
{
  for (guint i = 0; i < self->widgets->len; i++) {
    ModelWidget *w = self->widgets->pdata[i];
    if (widget_has (w, page, col, row))
      return w;
  }
  return NULL;
}

gboolean
model_covered (Model *self, int page, int index)
{
  if (index < 0 || self->cols < 1 || index >= model_per_page (self))
    return FALSE;
  return model_widget_at (self, page, index % self->cols, index / self->cols) != NULL;
}

/* inside the grid and over none of the first `upto` widgets but `except` */
static gboolean
fits_among (Model *self, guint upto, int page, int col, int row, int w, int h, const ModelWidget *except)
{
  if (page < 0 || col < 0 || row < 0 || w < 1 || h < 1 || col + w > self->cols || row + h > self->rows)
    return FALSE;
  for (guint i = 0; i < upto && i < self->widgets->len; i++) {
    ModelWidget *o = self->widgets->pdata[i];
    if (o != except && o->page == page && rects_meet (col, row, w, h, o->col, o->row, o->w, o->h))
      return FALSE;
  }
  return TRUE;
}

gboolean
model_widget_fits (Model *self, int page, int col, int row, int w, int h, const ModelWidget *except)
{
  return fits_among (self, self->widgets->len, page, col, row, w, h, except);
}

/* a page's cell, free for an icon: no icon, no widget but `except`, not in the rect (w 0: none) */
static gboolean
free_for_icon (Model *self, GPtrArray *cells, int page, int i, int col, int row, int w, int h,
               const ModelWidget *except)
{
  int c = i % self->cols, r = i / self->cols;
  if (cell_get (cells, i) || (w && rects_meet (c, r, 1, 1, col, row, w, h)))
    return FALSE;
  ModelWidget *o = model_widget_at (self, page, c, r);
  return !o || o == except;
}

/* each icon in the rect to the free cell nearest it, nearest first; to[i] -1 for one with no free cell left */
static gboolean
displace (Model *self, int page, int col, int row, int w, int h, const ModelWidget *except, int *to)
{
  int n = model_per_page (self);
  GPtrArray *cells = page >= 0 && page < (int) self->pages->len ? self->pages->pdata[page] : NULL;
  g_autofree gboolean *free_cell = g_new0 (gboolean, n);
  for (int i = 0; i < n; i++) {
    to[i] = i;
    free_cell[i] = free_for_icon (self, cells, page, i, col, row, w, h, except);
  }
  gboolean ok = TRUE;
  for (int i = 0; i < n; i++) {
    int c = i % self->cols, r = i / self->cols;
    if (!cell_get (cells, i) || !rects_meet (c, r, 1, 1, col, row, w, h))
      continue;
    int best = -1, best_d = G_MAXINT;
    for (int k = 0; k < n; k++) {
      if (!free_cell[k])
        continue;
      int dc = k % self->cols - c, dr = k / self->cols - r, d = dc * dc + dr * dr;
      if (d < best_d) {
        best = k;
        best_d = d;
      }
    }
    to[i] = best;
    if (best < 0)
      ok = FALSE;
    else
      free_cell[best] = FALSE;
  }
  return ok;
}

gboolean
model_widget_displace (Model *self, int page, int col, int row, int w, int h, const ModelWidget *except, int *to)
{
  return displace (self, page, col, row, w, h, except, to);
}

static void place_from (Model *self, const char *id, guint first);

/* the icons under the widget go aside (displace), those the page has no room for to the next pages */
static void
make_room (Model *self, ModelWidget *widget)
{
  int n = model_per_page (self);
  GPtrArray *cells = page_ensure (self, widget->page);
  g_autofree int *to = g_new (int, n);
  displace (self, widget->page, widget->col, widget->row, widget->w, widget->h, widget, to);
  g_autofree char **moving = g_new0 (char *, n);
  GPtrArray *homeless = g_ptr_array_new_with_free_func (g_free);
  for (int i = 0; i < n; i++)
    if (to[i] != i) {
      char *id = cell_steal (cells, i);
      if (to[i] >= 0)
        moving[to[i]] = id;
      else if (id)
        g_ptr_array_add (homeless, id);
    }
  for (int k = 0; k < n; k++)
    if (moving[k])
      cell_set (cells, k, moving[k]);
  trim (cells);
  for (guint i = 0; i < homeless->len; i++)
    place_from (self, homeless->pdata[i], widget->page + 1);
  g_ptr_array_unref (homeless);
}

/* within the grid: as large as it fits, where it fits */
static void
clamp_to_grid (Model *self, ModelWidget *w)
{
  w->w = CLAMP (w->w, 1, MAX (1, self->cols));
  w->h = CLAMP (w->h, 1, MAX (1, self->rows));
  w->col = CLAMP (w->col, 0, self->cols - w->w);
  w->row = CLAMP (w->row, 0, self->rows - w->h);
  w->page = MAX (0, w->page);
}

ModelWidget *
model_widget_add (Model *self, const char *kind, const char *style, int page, int col, int row, int w, int h)
{
  ModelWidget *widget = g_new0 (ModelWidget, 1);
  *widget = (ModelWidget) { g_strdup_printf ("w%d", self->next_widget++), g_strdup (kind), g_strdup (style), page,
                            col, row, w, h };
  clamp_to_grid (self, widget);
  g_ptr_array_add (self->widgets, widget);
  make_room (self, widget);
  return widget;
}

void
model_widget_move (Model *self, ModelWidget *widget, int page, int col, int row, int w, int h)
{
  widget->page = page;
  widget->col = col;
  widget->row = row;
  widget->w = w;
  widget->h = h;
  clamp_to_grid (self, widget);
  make_room (self, widget);
}

void
model_widget_remove (Model *self, ModelWidget *widget)
{
  g_ptr_array_remove (self->widgets, widget);
}

void
model_widget_set_style (Model *self, ModelWidget *widget, const char *style)
{
  g_free (widget->style);
  widget->style = g_strdup (style);
}

/* no icon in w × h cells from col, row of the page */
static gboolean
no_icons (Model *self, int page, int col, int row, int w, int h)
{
  GPtrArray *cells = page < (int) self->pages->len ? self->pages->pdata[page] : NULL;
  for (int r = row; r < row + h; r++)
    for (int c = col; c < col + w; c++)
      if (cell_get (cells, r * self->cols + c))
        return FALSE;
  return TRUE;
}

gboolean
model_widget_room (Model *self, int w, int h, int from, int *page, int *col, int *row)
{
  for (int p = MAX (0, from); p < (int) self->pages->len; p++)
    for (int r = 0; r + h <= self->rows; r++)
      for (int c = 0; c + w <= self->cols; c++)
        if (model_widget_fits (self, p, c, r, w, h, NULL) && no_icons (self, p, c, r, w, h)) {
          *page = p;
          *col = c;
          *row = r;
          return TRUE;
        }
  *page = MAX ((int) self->pages->len, from);
  *col = *row = 0;
  return FALSE;
}

/* the widgets within the grid and over none of each other: one that is not moves to the first place from its own
 * page on where it is (a new page after the last when none has room); then every icon under one goes to the first
 * free cell from its page on */
static void
settle (Model *self)
{
  for (guint i = 0; i < self->widgets->len; i++) {
    ModelWidget *w = self->widgets->pdata[i];
    clamp_to_grid (self, w);
    if (fits_among (self, i, w->page, w->col, w->row, w->w, w->h, w))
      continue;
    gboolean found = FALSE;
    for (int p = w->page; !found; p++)
      for (int r = 0; !found && r + w->h <= self->rows; r++)
        for (int c = 0; !found && c + w->w <= self->cols; c++)
          if (fits_among (self, i, p, c, r, w->w, w->h, w)) {
            w->page = p;
            w->col = c;
            w->row = r;
            found = TRUE;
          }
  }
  for (guint i = 0; i < self->widgets->len; i++)
    page_ensure (self, ((ModelWidget *) self->widgets->pdata[i])->page);
  GPtrArray *homeless = g_ptr_array_new_with_free_func (g_free);
  GArray *their_page = g_array_new (FALSE, FALSE, sizeof (int));
  for (guint p = 0; p < self->pages->len; p++) {
    GPtrArray *cells = self->pages->pdata[p];
    for (int i = 0; i < (int) cells->len; i++)
      if (cells->pdata[i] && (i >= model_per_page (self) || model_covered (self, p, i))) {
        g_ptr_array_add (homeless, cell_steal (cells, i));
        g_array_append_val (their_page, p);
      }
    trim (cells);
  }
  for (guint i = 0; i < homeless->len; i++)
    place_from (self, homeless->pdata[i], g_array_index (their_page, int, i));
  g_ptr_array_unref (homeless);
  g_array_unref (their_page);
}

/* ---- icons ------------------------------------------------------------------------------------------------------- */

static gboolean
list_has (GPtrArray *list, const char *id)
{
  for (guint i = 0; i < list->len; i++)
    if (!g_strcmp0 (list->pdata[i], id))
      return TRUE;
  return FALSE;
}

static guint
list_count (GPtrArray *list, const char *id)
{
  guint n = 0;
  for (guint i = 0; i < list->len; i++)
    n += !g_strcmp0 (list->pdata[i], id);
  return n;
}

/* every icon of `id` leaves its cell empty */
static void
list_clear_all (GPtrArray *list, const char *id)
{
  for (guint i = 0; i < list->len; i++)
    if (!g_strcmp0 (list->pdata[i], id))
      g_clear_pointer (&list->pdata[i], g_free);
  trim (list);
}

static void
list_replace_all (GPtrArray *list, const char *from, const char *to)
{
  for (guint i = 0; i < list->len; i++)
    if (!g_strcmp0 (list->pdata[i], from)) {
      g_free (list->pdata[i]);
      list->pdata[i] = g_strdup (to);
    }
}

gboolean
model_on_home (Model *self, const char *id)
{
  if (list_has (self->dock, id))
    return TRUE;
  for (guint p = 0; p < self->pages->len; p++)
    if (list_has (self->pages->pdata[p], id))
      return TRUE;
  return FALSE;
}

/* `id` in the first free cell (no icon, no widget) from page `first` on, on a new page when every page from there is
 * full */
static void
place_from (Model *self, const char *id, guint first)
{
  int n = model_per_page (self);
  for (guint p = first;; p++) {
    GPtrArray *page = page_ensure (self, p);
    for (int i = 0; i < n; i++)
      if (!cell_get (page, i) && !model_covered (self, p, i)) {
        cell_set (page, i, g_strdup (id));
        return;
      }
  }
}

/* `id` in the first free cell, on a new page when every page is full */
static void
place (Model *self, const char *id)
{
  place_from (self, id, 0);
}

static gboolean
ours (const char *id)
{
  return g_str_has_prefix (id, "vibeos.");
}

static gboolean
widget_on_page (Model *self, int page)
{
  for (guint i = 0; i < self->widgets->len; i++)
    if (((ModelWidget *) self->widgets->pdata[i])->page == page)
      return TRUE;
  return FALSE;
}

/* a page with neither an icon nor a widget, the first never: a page after it is taken out, the widgets after it
 * coming one page nearer */
static void
drop_empty_pages (Model *self)
{
  for (guint p = self->pages->len; p-- > 1;) {
    GPtrArray *page = self->pages->pdata[p];
    trim (page);
    if (page->len || widget_on_page (self, p))
      continue;
    g_ptr_array_remove_index (self->pages, p);
    for (guint i = 0; i < self->widgets->len; i++) {
      ModelWidget *w = self->widgets->pdata[i];
      if (w->page > (int) p)
        w->page--;
    }
  }
}

/* ids and nulls (empty cells) */
static GPtrArray *
json_ids (JsonArray *arr)
{
  GPtrArray *list = id_list ();
  for (guint i = 0; arr && i < json_array_get_length (arr); i++) {
    JsonNode *n = json_array_get_element (arr, i);
    const char *id = JSON_NODE_HOLDS_VALUE (n) ? json_node_get_string (n) : NULL;
    g_ptr_array_add (list, g_strdup (id));
  }
  trim (list);
  return list;
}

/* Every installed app the layout does not have yet, A→Z: the phone's own apps (vibeos.*) from the first free cell
 * on, then the others from the page after theirs, so GNOME's many apps do not crowd them. */
static void
place_rest (Model *self, GHashTable *apps)
{
  GList *rest = NULL;
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init (&it, apps);
  while (g_hash_table_iter_next (&it, &key, &value))
    if (!model_on_home (self, key) && !g_hash_table_contains (self->hidden, key))
      rest = g_list_prepend (rest, value);
  rest = g_list_sort (rest, app_compare);

  for (GList *l = rest; l; l = l->next)
    if (ours (g_app_info_get_id (l->data)))
      place (self, g_app_info_get_id (l->data));
  guint others = self->pages->len;
  for (GList *l = rest; l; l = l->next)
    if (!ours (g_app_info_get_id (l->data)))
      place_from (self, g_app_info_get_id (l->data), others);
  g_list_free (rest);
}

/* the clock as the launcher's own clock row was: a digital clock across the first page's top row, drawn as it was */
static void
add_clock_row (Model *self)
{
  page_ensure (self, 0);
  model_widget_add (self, WIDGET_CLOCK_DIGITAL, WIDGET_STYLE_VIBEOS, 0, 0, 0, self->cols, 1);
}

static void
fresh (Model *self, GHashTable *apps)
{
  /* the dock starts with GNOME's favourites (the ones the shell's dash shows) */
  g_auto (GStrv) favs = NULL;
  GSettingsSchemaSource *source = g_settings_schema_source_get_default ();
  GSettingsSchema *schema = source ? g_settings_schema_source_lookup (source, "org.gnome.shell", TRUE) : NULL;
  if (schema) {
    g_autoptr (GSettings) shell = g_settings_new ("org.gnome.shell");
    favs = g_settings_get_strv (shell, "favorite-apps");
    g_settings_schema_unref (schema);
  }
  g_ptr_array_set_size (self->dock, 0);
  for (char **f = favs; f && *f && (int) self->dock->len < self->dock_size; f++) {
    g_autofree char *id = g_strdup (*f);
    if (g_hash_table_contains (apps, id) && !g_ptr_array_find_with_equal_func (self->dock, id, g_str_equal, NULL))
      g_ptr_array_add (self->dock, g_steal_pointer (&id));
  }

  g_ptr_array_set_size (self->pages, 0);
  g_ptr_array_set_size (self->widgets, 0);
  add_clock_row (self);
  place_rest (self, apps);
  if (!self->pages->len)
    g_ptr_array_add (self->pages, page_new ());
}

static int
json_int (JsonObject *o, const char *name, int dflt)
{
  JsonNode *n = json_object_get_member (o, name);
  return n && JSON_NODE_HOLDS_VALUE (n) && json_node_get_value_type (n) == G_TYPE_INT64 ? (int) json_node_get_int (n)
                                                                                         : dflt;
}

static const char *
json_str (JsonObject *o, const char *name)
{
  JsonNode *n = json_object_get_member (o, name);
  return n && JSON_NODE_HOLDS_VALUE (n) && json_node_get_value_type (n) == G_TYPE_STRING ? json_node_get_string (n)
                                                                                          : NULL;
}

/* a layout file's widgets: the kinds this launcher draws, within the grid */
static void
read_widgets (Model *self, JsonArray *arr)
{
  g_ptr_array_set_size (self->widgets, 0);
  int next = 1;
  for (guint i = 0; arr && i < json_array_get_length (arr); i++) {
    JsonNode *n = json_array_get_element (arr, i);
    JsonObject *o = JSON_NODE_HOLDS_OBJECT (n) ? json_node_get_object (n) : NULL;
    const char *id = o ? json_str (o, "id") : NULL, *kind = o ? json_str (o, "kind") : NULL;
    if (!id || !widget_info (kind) || model_widget_find (self, id))
      continue;
    ModelWidget *w = g_new0 (ModelWidget, 1);
    *w = (ModelWidget) { g_strdup (id), g_strdup (kind), g_strdup (json_str (o, "style")), json_int (o, "page", 0),
                         json_int (o, "column", 0), json_int (o, "row", 0), json_int (o, "width", 1),
                         json_int (o, "height", 1) };
    g_ptr_array_add (self->widgets, w);
    if (g_str_has_prefix (id, "w"))
      next = MAX (next, (int) g_ascii_strtoll (id + 1, NULL, 10) + 1);
  }
  self->next_widget = MAX (next, self->next_widget);
}

/* the dock, the pages and the widgets from a layout file, a version 1 file's clock row put back as a widget (its
 * version in *version); FALSE when it is missing or not a layout */
static gboolean
read_layout (Model *self, const char *file, int *version)
{
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_file (parser, file, NULL))
    return FALSE;
  JsonNode *root = json_parser_get_root (parser);
  JsonObject *obj = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  if (!obj || !json_object_has_member (obj, "dock") || !json_object_has_member (obj, "pages"))
    return FALSE;
  int v = json_int (obj, "version", 1);
  if (version)
    *version = v;
  g_ptr_array_unref (self->dock);
  self->dock = json_ids (json_object_get_array_member (obj, "dock"));
  int cols = json_object_get_int_member_with_default (obj, "columns", MODEL_LEGACY_COLS);
  int rows = json_object_get_int_member_with_default (obj, "rows", MODEL_LEGACY_ROWS);
  self->cols = CLAMP (cols, 1, 16);
  self->rows = CLAMP (rows, 1, 16);
  g_ptr_array_set_size (self->pages, 0);
  JsonArray *pages = json_object_get_array_member (obj, "pages");
  for (guint p = 0; pages && p < json_array_get_length (pages); p++) {
    JsonNode *n = json_array_get_element (pages, p);
    g_ptr_array_add (self->pages, json_ids (JSON_NODE_HOLDS_ARRAY (n) ? json_node_get_array (n) : NULL));
  }
  if (v >= 2) {
    JsonNode *w = json_object_get_member (obj, "widgets");
    read_widgets (self, w && JSON_NODE_HOLDS_ARRAY (w) ? json_node_get_array (w) : NULL);
  } else {
    /* the clock row: the first page's cells began after it */
    GPtrArray *first = page_ensure (self, 0);
    if (first->len)
      for (int i = 0; i < self->cols; i++)
        g_ptr_array_insert (first, 0, NULL);
    g_ptr_array_set_size (self->widgets, 0);
    add_clock_row (self);
  }
  if (!self->pages->len)
    g_ptr_array_add (self->pages, page_new ());
  settle (self);
  return TRUE;
}

/* a version 1 file copied aside before it is written as version 2, once */
static void
keep_v1 (const char *file)
{
  if (read_only)
    return;
  g_autofree char *aside = g_strconcat (file, ".v1", NULL);
  if (g_file_test (aside, G_FILE_TEST_EXISTS))
    return;
  g_autoptr (GFile) from = g_file_new_for_path (file);
  g_autoptr (GFile) to = g_file_new_for_path (aside);
  g_autoptr (GError) err = NULL;
  if (!g_file_copy (from, to, G_FILE_COPY_NONE, NULL, NULL, NULL, &err))
    g_warning ("keeping %s: %s", aside, err->message);
}

/* The first start's layout: vibeos-launcher/layout.json in the system config dirs (/etc/xdg, for a device or a
 * distribution), then in the data dirs (/usr/share, which vibeos-launcher ships). */
static gboolean
read_default_layout (Model *self)
{
  const char *const *config = g_get_system_config_dirs ();
  const char *const *data = g_get_system_data_dirs ();
  const char *const *dirs[] = { config, data };
  for (guint d = 0; d < G_N_ELEMENTS (dirs); d++)
    for (const char *const *dir = dirs[d]; dir && *dir; dir++) {
      g_autofree char *file = g_build_filename (*dir, "vibeos-launcher", "layout.json", NULL);
      if (read_layout (self, file, NULL))
        return TRUE;
    }
  return FALSE;
}

gboolean
model_layout_predates_grid (void)
{
  g_autofree char *file = layout_file ();
  g_autoptr (JsonParser) parser = json_parser_new ();
  if (!json_parser_load_from_file (parser, file, NULL))
    return FALSE;
  JsonNode *root = json_parser_get_root (parser);
  JsonObject *obj = root && JSON_NODE_HOLDS_OBJECT (root) ? json_node_get_object (root) : NULL;
  return obj && json_object_has_member (obj, "pages") && !json_object_has_member (obj, "columns");
}

/* The layout on the grid model_new was given: the file's (or the default's) is read on the grid it was made for, then
 * laid out on that one */
void
model_load (Model *self, GHashTable *apps)
{
  g_autofree char *file = layout_file ();
  int cols = self->cols, rows = self->rows, version = MODEL_VERSION;
  gboolean old = model_layout_predates_grid ();
  gboolean first = !read_layout (self, file, &version);

  if (first) {
    if (read_default_layout (self))
      place_rest (self, apps); /* the installed apps the default does not name; its missing ones leave empty cells */
    else
      fresh (self, apps);
  } else if (version < MODEL_VERSION) {
    keep_v1 (file);
  }
  /* read only (a TV's launcher): the phone's home as it is, on the grid the phone laid it out on */
  if (read_only) {
    cols = self->cols;
    rows = self->rows;
  }
  model_set_grid (self, cols, rows);
  gboolean saved = model_reconcile (self, apps);
  model_tidy (self);
  /* the user's own from now on: a later default does not move their icons; a file from before the grid was a
   * setting says its grid from now on, and one from before widgets has its clock as one */
  if ((first || old || version < MODEL_VERSION) && !saved)
    model_save (self);
}

gboolean
model_reconcile (Model *self, GHashTable *apps)
{
  gboolean changed = FALSE;

  /* an app that was replaced by another keeps its places (the dock slot, the home cells) */
  for (guint r = 0; r < apps_n_replaced; r++) {
    const char *from = apps_replaced[r][0], *to = apps_replaced[r][1];
    if (!model_on_home (self, from) || g_hash_table_contains (apps, from) || !g_hash_table_contains (apps, to))
      continue;
    /* the new app's own icon (put on a free cell when it was installed) gives way to the old one's places */
    list_clear_all (self->dock, to);
    for (guint p = 0; p < self->pages->len; p++)
      list_clear_all (self->pages->pdata[p], to);
    list_replace_all (self->dock, from, to);
    for (guint p = 0; p < self->pages->len; p++)
      list_replace_all (self->pages->pdata[p], from, to);
    changed = TRUE;
  }

  /* uninstalled and hidden apps leave their cells empty */
  GPtrArray *lists[1 + self->pages->len];
  lists[0] = self->dock;
  for (guint p = 0; p < self->pages->len; p++)
    lists[1 + p] = self->pages->pdata[p];
  for (guint l = 0; l < G_N_ELEMENTS (lists); l++) {
    for (guint i = 0; i < lists[l]->len; i++) {
      const char *id = lists[l]->pdata[i];
      if (id && (!g_hash_table_contains (apps, id) || g_hash_table_contains (self->hidden, id))) {
        g_clear_pointer (&lists[l]->pdata[i], g_free);
        changed = TRUE;
      }
    }
    trim (lists[l]);
  }

  /* a smaller dock (dock-num-icons) loses its extra icons; they come back on the pages below */
  if ((int) self->dock->len > self->dock_size) {
    g_ptr_array_set_size (self->dock, self->dock_size);
    changed = TRUE;
  }

  /* new apps: the first free cell, A→Z among themselves */
  GList *fresh_apps = NULL;
  GHashTableIter it;
  gpointer key, value;
  g_hash_table_iter_init (&it, apps);
  while (g_hash_table_iter_next (&it, &key, &value))
    if (!model_on_home (self, key) && !g_hash_table_contains (self->hidden, key))
      fresh_apps = g_list_prepend (fresh_apps, value);
  fresh_apps = g_list_sort (fresh_apps, app_compare);
  for (GList *l = fresh_apps; l; l = l->next) {
    place (self, g_app_info_get_id (l->data));
    changed = TRUE;
  }
  g_list_free (fresh_apps);

  /* a page it emptied stays until the caller tidies (home_tidy_pages keeps the page on show where it is) */
  if (!self->pages->len)
    g_ptr_array_add (self->pages, page_new ());
  if (changed)
    model_save (self);
  return changed;
}

/* Takes one icon away, leaving its cell empty: the one at `from` when it is `id`, else every icon of `id`. An app
 * may sit in several places (a home shortcut of a dock app). */
static void
take (Model *self, const char *id, ModelPos from)
{
  GPtrArray *cells = model_cells (self, from);
  int i = from.dock >= 0 ? from.dock : from.index;
  if (cells && i >= 0 && i < (int) cells->len && !g_strcmp0 (cells->pdata[i], id)) {
    g_clear_pointer (&cells->pdata[i], g_free);
    trim (cells);
    return;
  }
  list_clear_all (self->dock, id);
  for (guint p = 0; p < self->pages->len; p++)
    list_clear_all (self->pages->pdata[p], id);
}

gboolean
model_remove_one (Model *self, const char *id, ModelPos from)
{
  guint count = list_count (self->dock, id);
  for (guint p = 0; p < self->pages->len; p++)
    count += list_count (self->pages->pdata[p], id);
  if (count < 2)
    return FALSE;
  take (self, id, from);
  model_save (self);
  return TRUE;
}

ModelPos
model_restore (Model *self, const char *id, ModelPos pos, gboolean page_dropped)
{
  int n = model_per_page (self);

  if (pos.dock >= 0) {
    if (pos.dock < self->dock_size && !cell_get (self->dock, pos.dock)) {
      cell_set (self->dock, pos.dock, g_strdup (id));
      model_save (self);
      return pos;
    }
    pos = (ModelPos) { -1, 0, 0 };
  }
  int page = MAX (pos.page, 0);
  /* the page it left empty, taken out since, back where it was: the widgets from there on one page further */
  if (page_dropped && page > 0 && page <= (int) self->pages->len) {
    g_ptr_array_insert (self->pages, page, page_new ());
    for (guint i = 0; i < self->widgets->len; i++) {
      ModelWidget *w = self->widgets->pdata[i];
      if (w->page >= page)
        w->page++;
    }
  }
  GPtrArray *cells = page_ensure (self, page);
  int at = pos.index;
  /* its own cell; taken since (an icon, a widget over it), the page's first free one, else the next free one on */
  if (at < 0 || at >= n || cell_get (cells, at) || model_covered (self, page, at)) {
    at = -1;
    for (int i = 0; i < n && at < 0; i++)
      if (!cell_get (cells, i) && !model_covered (self, page, i))
        at = i;
  }
  if (at < 0) {
    place_from (self, id, page + 1);
    model_save (self);
    for (guint p = page + 1; p < self->pages->len; p++)
      for (int i = 0; i < n; i++)
        if (!g_strcmp0 (cell_get (self->pages->pdata[p], i), id))
          return (ModelPos) { -1, (int) p, i };
    return MODEL_POS_NONE;
  }
  cell_set (cells, at, g_strdup (id));
  model_save (self);
  return (ModelPos) { -1, page, at };
}

void
model_add_shortcut (Model *self, const char *id)
{
  place (self, id);
  model_save (self);
}

GPtrArray *
model_cells (Model *self, ModelPos pos)
{
  if (pos.dock >= 0)
    return self->dock;
  return pos.page >= 0 && pos.page < (int) self->pages->len ? self->pages->pdata[pos.page] : NULL;
}

const char *
model_at (Model *self, ModelPos pos)
{
  GPtrArray *cells = model_cells (self, pos);
  int i = pos.dock >= 0 ? pos.dock : pos.index;
  return cells && i >= 0 && i < (int) cells->len ? cells->pdata[i] : NULL;
}

void
model_drop (Model *self, const char *id, ModelPos from, gboolean copy, int page, char **cells, int n)
{
  g_autofree char *moving = g_strdup (id);
  if (!copy)
    take (self, moving, from);
  GPtrArray *to;
  if (page < 0)
    to = self->dock;
  else
    to = page_ensure (self, page);
  g_ptr_array_set_size (to, 0);
  for (int i = 0; i < n; i++)
    g_ptr_array_add (to, g_strdup (cells[i]));
  trim (to);
  model_save (self);
}

gboolean
model_page_empty (Model *self, int page)
{
  if (page < 1 || page >= (int) self->pages->len)
    return FALSE;
  GPtrArray *cells = self->pages->pdata[page];
  for (guint i = 0; i < cells->len; i++)
    if (cells->pdata[i])
      return FALSE;
  return !widget_on_page (self, page);
}

void
model_tidy (Model *self)
{
  guint before = self->pages->len;
  drop_empty_pages (self);
  if (self->pages->len != before)
    model_save (self);
}

static void
add_ids (JsonBuilder *b, GPtrArray *list)
{
  json_builder_begin_array (b);
  for (guint i = 0; i < list->len; i++)
    if (list->pdata[i])
      json_builder_add_string_value (b, list->pdata[i]);
    else
      json_builder_add_null_value (b);
  json_builder_end_array (b);
}

static void
add_int (JsonBuilder *b, const char *name, int v)
{
  json_builder_set_member_name (b, name);
  json_builder_add_int_value (b, v);
}

static void
write_layout (Model *self, const char *file)
{
  if (read_only)
    return;
  g_autoptr (JsonBuilder) b = json_builder_new ();
  json_builder_begin_object (b);
  add_int (b, "version", MODEL_VERSION);
  add_int (b, "columns", self->cols);
  add_int (b, "rows", self->rows);
  json_builder_set_member_name (b, "dock");
  add_ids (b, self->dock);
  json_builder_set_member_name (b, "pages");
  json_builder_begin_array (b);
  for (guint p = 0; p < self->pages->len; p++)
    add_ids (b, self->pages->pdata[p]);
  json_builder_end_array (b);
  json_builder_set_member_name (b, "widgets");
  json_builder_begin_array (b);
  for (guint i = 0; i < self->widgets->len; i++) {
    ModelWidget *w = self->widgets->pdata[i];
    json_builder_begin_object (b);
    json_builder_set_member_name (b, "id");
    json_builder_add_string_value (b, w->id);
    json_builder_set_member_name (b, "kind");
    json_builder_add_string_value (b, w->kind);
    if (w->style) {
      json_builder_set_member_name (b, "style");
      json_builder_add_string_value (b, w->style);
    }
    add_int (b, "page", w->page);
    add_int (b, "column", w->col);
    add_int (b, "row", w->row);
    add_int (b, "width", w->w);
    add_int (b, "height", w->h);
    json_builder_end_object (b);
  }
  json_builder_end_array (b);
  json_builder_end_object (b);

  g_autoptr (JsonGenerator) gen = json_generator_new ();
  g_autoptr (JsonNode) root = json_builder_get_root (b);
  json_generator_set_root (gen, root);
  json_generator_set_pretty (gen, TRUE);
  json_generator_set_indent (gen, 1);
  g_autofree char *data = json_generator_to_data (gen, NULL);
  g_autofree char *dir = g_path_get_dirname (file);
  g_autoptr (GError) err = NULL;
  g_mkdir_with_parents (dir, 0755);
  if (!g_file_set_contents (file, data, -1, &err))
    g_warning ("saving the layout: %s", err->message);
}

void
model_save (Model *self)
{
  g_autofree char *file = layout_file ();
  write_layout (self, file);
}

/* ---- another grid --------------------------------------------------------------------------------------------- */

/* a widget across the whole grid (the clock row a layout from before widgets had) stays across the whole of another
 * grid, wider or narrower */
static void
widen (Model *self, ModelWidget *w, int cols)
{
  if (w->col == 0 && w->w == self->cols)
    w->w = cols;
}

/* the pages laid out on cols × rows: every icon keeps its column and row when the new grid has them; the others, in
 * reading order, take the first free cells from their own page on, then new pages after the last (an icon is never
 * lost). Then the widgets settle on the new grid, and the icons under them move to the first free cells. */
static void
regrid (Model *self, int cols, int rows)
{
  for (guint i = 0; i < self->widgets->len; i++)
    widen (self, self->widgets->pdata[i], cols);
  GPtrArray *pages = g_ptr_array_new_with_free_func ((GDestroyNotify) g_ptr_array_unref);
  GQueue left = G_QUEUE_INIT;      /* ids off the new grid, owned */
  int cap = MAX (1, cols * rows);
  for (guint p = 0; p < self->pages->len || !g_queue_is_empty (&left); p++) {
    GPtrArray *old = p < self->pages->len ? self->pages->pdata[p] : NULL;
    GPtrArray *page = page_new ();
    g_ptr_array_set_size (page, cap);
    for (guint i = 0; old && i < old->len; i++) {
      if (!old->pdata[i])
        continue;
      int col = (int) i % self->cols, row = (int) i / self->cols, k = row * cols + col;
      if (col < cols && row < rows && k < cap)
        page->pdata[k] = g_strdup (old->pdata[i]);
      else
        g_queue_push_tail (&left, g_strdup (old->pdata[i]));
    }
    for (int k = 0; k < cap && !g_queue_is_empty (&left); k++)
      if (!page->pdata[k])
        page->pdata[k] = g_queue_pop_head (&left);
    trim (page);
    g_ptr_array_add (pages, page);
  }
  g_ptr_array_unref (self->pages);
  self->pages = pages;
  self->cols = cols;
  self->rows = rows;
  settle (self);
}

/* how many icons of each app the pages hold (an app may sit in several cells) */
static GHashTable *
page_counts (Model *self)
{
  GHashTable *n = g_hash_table_new (g_str_hash, g_str_equal);
  for (guint p = 0; p < self->pages->len; p++) {
    GPtrArray *page = self->pages->pdata[p];
    for (guint i = 0; i < page->len; i++)
      if (page->pdata[i])
        g_hash_table_insert (n, page->pdata[i],
                             GINT_TO_POINTER (GPOINTER_TO_INT (g_hash_table_lookup (n, page->pdata[i])) + 1));
  }
  return n;
}

static gboolean
count_take (GHashTable *n, const char *id)
{
  int c = GPOINTER_TO_INT (g_hash_table_lookup (n, id));
  if (c > 0)
    g_hash_table_insert (n, (gpointer) id, GINT_TO_POINTER (c - 1));
  return c > 0;
}

/* The grid's own layout from when it was last used, brought up to date: its icons that the pages no longer hold go, and
 * the ones the pages hold beyond it take the first free cells, in the pages' reading order. The widgets are the ones
 * there are now, each where that layout had it (if it had it), else where it is now. FALSE when there is none. */
static gboolean
restore (Model *self, int cols, int rows)
{
  g_autofree char *file = grid_file (cols, rows);
  Model *kept = model_new (cols, rows, self->dock_size);
  int version = MODEL_VERSION;
  if (!read_layout (kept, file, &version) || kept->cols != cols || kept->rows != rows) {
    model_free (kept);
    return FALSE;
  }
  if (version < MODEL_VERSION)
    keep_v1 (file);
  /* the widgets there are now, where the kept layout had them */
  for (guint i = 0; i < self->widgets->len; i++) {
    ModelWidget *w = self->widgets->pdata[i], *k = model_widget_find (kept, w->id);
    if (k && !g_strcmp0 (k->kind, w->kind)) {
      w->page = k->page;
      w->col = k->col;
      w->row = k->row;
      w->w = k->w;
      w->h = k->h;
    } else {
      widen (self, w, cols);
    }
  }
  GPtrArray *kept_widgets = kept->widgets;
  kept->widgets = self->widgets;
  settle (kept);
  g_autoptr (GHashTable) now = page_counts (self);
  for (guint p = 0; p < kept->pages->len; p++) {
    GPtrArray *page = kept->pages->pdata[p];
    for (guint i = 0; i < page->len; i++)
      if (page->pdata[i] && !count_take (now, page->pdata[i]))
        g_clear_pointer (&page->pdata[i], g_free);
    trim (page);
  }
  for (guint p = 0; p < self->pages->len; p++) {
    GPtrArray *page = self->pages->pdata[p];
    for (guint i = 0; i < page->len; i++)
      if (page->pdata[i] && count_take (now, page->pdata[i]))
        place (kept, page->pdata[i]);
  }
  kept->widgets = kept_widgets;
  GPtrArray *pages = kept->pages;
  kept->pages = self->pages;
  self->pages = pages;
  self->cols = cols;
  self->rows = rows;
  self->next_widget = MAX (self->next_widget, kept->next_widget);
  model_free (kept);
  drop_empty_pages (self);
  if (!self->pages->len)
    g_ptr_array_add (self->pages, page_new ());
  return TRUE;
}

void
model_set_grid (Model *self, int cols, int rows)
{
  if (cols < 1 || rows < 1 || (cols == self->cols && rows == self->rows))
    return;
  /* this grid's layout, for when it comes back */
  g_autofree char *file = grid_file (self->cols, self->rows);
  write_layout (self, file);
  if (!restore (self, cols, rows))
    regrid (self, cols, rows);
  /* a page with no icon left is dropped, as after a drag (never the first) */
  drop_empty_pages (self);
  model_save (self);
}
