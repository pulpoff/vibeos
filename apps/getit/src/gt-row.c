/* gt-row: one torrent in the list (gt-row.h). */
#include "gt-row.h"

#include "gt-format.h"
#include "gt-ui.h"

#include <glib/gi18n.h>
#include <vibeos.h>

typedef struct {
  char             *id;
  const GtRowFuncs *funcs;
  gpointer          data;
  GVariant         *torrent;
  GtkWidget        *pressable, *name, *bar, *state, *amount, *speeds, *eta, *peers, *button, *check;
  gboolean          selecting, selected, resume;
} Row;

/* ---- a pair of labels on one line, or the second under the first when the line is too narrow for both ---------- */

#define GT_TYPE_PAIR (gt_pair_get_type ())
G_DECLARE_FINAL_TYPE (GtPair, gt_pair, GT, PAIR, GtkWidget)

struct _GtPair {
  GtkWidget parent;
};

G_DEFINE_FINAL_TYPE (GtPair, gt_pair, GTK_TYPE_WIDGET)

#define PAIR_GAP 8

/* both side by side at their natural widths, as far as the shown ones go */
static gboolean
pair_fits (GtkWidget *widget, int width)
{
  int need = 0, shown = 0;

  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    if (gtk_widget_should_layout (c))
      {
        int nat;
        gtk_widget_measure (c, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &nat, NULL, NULL);
        need += nat + (shown++ ? PAIR_GAP : 0);
      }
  return width < 0 || need <= width;
}

static void
gt_pair_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_baseline,
                 int *nat_baseline)
{
  gboolean side = orientation == GTK_ORIENTATION_VERTICAL && pair_fits (widget, for_size);
  int shown = 0;

  *min = *nat = 0;
  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    {
      int cmin, cnat;
      if (!gtk_widget_should_layout (c))
        continue;
      gtk_widget_measure (c, orientation, orientation == GTK_ORIENTATION_VERTICAL ? for_size : -1, &cmin, &cnat,
                          NULL, NULL);
      if (orientation == GTK_ORIENTATION_HORIZONTAL)
        {
          /* narrowest: one under the other; natural: side by side */
          *min = MAX (*min, cmin);
          *nat += cnat + (shown ? PAIR_GAP : 0);
        }
      else if (side)
        {
          *min = MAX (*min, cmin);
          *nat = MAX (*nat, cnat);
        }
      else
        {
          *min += cmin;
          *nat += cnat;
        }
      shown++;
    }
}

static void
gt_pair_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GtkWidget *first = NULL, *second = NULL;

  for (GtkWidget *c = gtk_widget_get_first_child (widget); c; c = gtk_widget_get_next_sibling (c))
    if (gtk_widget_should_layout (c))
      {
        if (!first)
          first = c;
        else if (!second)
          second = c;
      }
  if (!first)
    return;
  if (!second)
    {
      gtk_widget_allocate (first, width, height, -1, NULL);
      return;
    }
  if (pair_fits (widget, width))
    {
      int nat;
      gtk_widget_measure (second, GTK_ORIENTATION_HORIZONTAL, -1, NULL, &nat, NULL, NULL);
      gtk_widget_allocate (first, width - nat - PAIR_GAP, height, -1, NULL);
      gtk_widget_allocate (second, nat, height, -1,
                           gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (width - nat, 0)));
    }
  else
    {
      int h1;
      gtk_widget_measure (first, GTK_ORIENTATION_VERTICAL, width, NULL, &h1, NULL, NULL);
      gtk_widget_allocate (first, width, h1, -1, NULL);
      gtk_widget_allocate (second, width, MAX (0, height - h1), -1,
                           gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (0, h1)));
    }
}

static GtkSizeRequestMode
gt_pair_get_request_mode (GtkWidget *widget)
{
  /* its height depends on its width: one line or two */
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
gt_pair_dispose (GObject *object)
{
  GtkWidget *c;

  while ((c = gtk_widget_get_first_child (GTK_WIDGET (object))))
    gtk_widget_unparent (c);
  G_OBJECT_CLASS (gt_pair_parent_class)->dispose (object);
}

static void
gt_pair_class_init (GtPairClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = gt_pair_dispose;
  GTK_WIDGET_CLASS (klass)->get_request_mode = gt_pair_get_request_mode;
  GTK_WIDGET_CLASS (klass)->measure = gt_pair_measure;
  GTK_WIDGET_CLASS (klass)->size_allocate = gt_pair_size_allocate;
}

static void
gt_pair_init (GtPair *self)
{
}

static GtkWidget *
pair_new (GtkWidget *first, GtkWidget *second)
{
  GtkWidget *pair = g_object_new (GT_TYPE_PAIR, NULL);

  gtk_widget_set_parent (first, pair);
  gtk_widget_set_parent (second, pair);
  return pair;
}

/* ---- the row --------------------------------------------------------------------------------------------------- */

static Row *
row_of (GtkWidget *w)
{
  return g_object_get_data (G_OBJECT (w), "gt-row");
}

static void
row_free (Row *r)
{
  g_free (r->id);
  g_clear_pointer (&r->torrent, g_variant_unref);
  g_free (r);
}

static void
on_clicked (GtkWidget *pressable, Row *r)
{
  if (r->funcs->activate)
    r->funcs->activate (pressable, r->id, r->data);
}

static void
on_long_pressed (GtkWidget *pressable, Row *r)
{
  if (r->funcs->long_press)
    r->funcs->long_press (pressable, r->id, r->data);
}

static void
on_button (GtkWidget *button, Row *r)
{
  if (r->funcs->toggle)
    r->funcs->toggle (r->pressable, r->id, r->resume, r->data);
}

static GtkWidget *
line_label (const char *css, float xalign)
{
  GtkWidget *label = gtk_label_new (NULL);

  gtk_label_set_xalign (GTK_LABEL (label), xalign);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (label, css);
  return label;
}

GtkWidget *
gt_row_new (const char *id, const GtRowFuncs *funcs, gpointer data)
{
  Row *r = g_new0 (Row, 1);
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *text = gtk_box_new (GTK_ORIENTATION_VERTICAL, 2);
  GtkWidget *line1, *line2;

  r->id = g_strdup (id);
  r->funcs = funcs;
  r->data = data;
  r->name = gtk_label_new (NULL);
  gtk_label_set_xalign (GTK_LABEL (r->name), 0);
  gtk_label_set_wrap (GTK_LABEL (r->name), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (r->name), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (r->name), 2);
  gtk_label_set_ellipsize (GTK_LABEL (r->name), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class (r->name, "gt-row-name");
  r->bar = gtk_progress_bar_new ();
  gtk_widget_add_css_class (r->bar, "gt-row-bar");
  r->state = line_label ("gt-row-state", 0);
  r->amount = line_label ("gt-row-detail", 1);
  r->speeds = line_label ("gt-row-detail", 0);
  r->eta = line_label ("gt-row-detail", 1);
  r->peers = line_label ("gt-row-detail", 0);
  /* "Downloading · 57%" and "39.1 MB of 67.5 MB" on one line where there is room (a phone), the amount under the
   * state where there is not (the list pane of a tablet held upright) */
  line1 = pair_new (r->state, r->amount);
  line2 = pair_new (r->speeds, r->eta);
  gtk_box_append (GTK_BOX (text), r->name);
  gtk_box_append (GTK_BOX (text), r->bar);
  gtk_box_append (GTK_BOX (text), line1);
  gtk_box_append (GTK_BOX (text), line2);
  gtk_box_append (GTK_BOX (text), r->peers);
  gtk_widget_set_hexpand (text, TRUE);
  gtk_box_append (GTK_BOX (box), text);

  r->button = gt_ui_icon_button ("gt-pause-symbolic", _("Pause"));
  gtk_widget_add_css_class (r->button, "gt-row-button");
  gtk_widget_set_valign (r->button, GTK_ALIGN_CENTER);
  g_signal_connect (r->button, "clicked", G_CALLBACK (on_button), r);
  gtk_box_append (GTK_BOX (box), r->button);
  r->check = gtk_image_new_from_icon_name ("gt-check-symbolic");
  gtk_image_set_pixel_size (GTK_IMAGE (r->check), GT_UI_FA_SIZE);
  gtk_widget_add_css_class (r->check, "gt-row-check");
  gtk_widget_set_valign (r->check, GTK_ALIGN_CENTER);
  gtk_widget_set_size_request (r->check, 48, 48);
  gtk_widget_set_visible (r->check, FALSE);
  gtk_box_append (GTK_BOX (box), r->check);

  gtk_widget_add_css_class (box, "gt-row-box");
  r->pressable = vibeos_pressable_new (box);
  gtk_widget_add_css_class (r->pressable, "gt-row");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (r->pressable), VIBEOS_RIPPLE_BOUNDED, 16);
  g_signal_connect (r->pressable, "clicked", G_CALLBACK (on_clicked), r);
  g_signal_connect (r->pressable, "long-pressed", G_CALLBACK (on_long_pressed), r);
  g_object_set_data_full (G_OBJECT (r->pressable), "gt-row", r, (GDestroyNotify) row_free);
  return r->pressable;
}

const char *
gt_row_get_id (GtkWidget *row)
{
  return row_of (row)->id;
}

GVariant *
gt_row_get_torrent (GtkWidget *row)
{
  return row_of (row)->torrent;
}

static void
set_text (GtkWidget *label, const char *text)
{
  gtk_label_set_text (GTK_LABEL (label), text ? text : "");
  gtk_widget_set_visible (label, text && *text);
}

static void
show_end (Row *r)
{
  gtk_widget_set_visible (r->button, !r->selecting);
  gtk_widget_set_visible (r->check, r->selecting);
  gtk_widget_set_opacity (r->check, r->selected ? 1 : 0.25);
  if (r->selecting && r->selected)
    gtk_widget_add_css_class (r->pressable, "gt-row-selected");
  else
    gtk_widget_remove_css_class (r->pressable, "gt-row-selected");
  gtk_accessible_update_state (GTK_ACCESSIBLE (r->pressable), GTK_ACCESSIBLE_STATE_SELECTED,
                               r->selecting && r->selected, -1);
}

void
gt_row_set_selecting (GtkWidget *row, gboolean selecting, gboolean selected)
{
  Row *r = row_of (row);

  r->selecting = selecting;
  r->selected = selected;
  show_end (r);
}

void
gt_row_set_current (GtkWidget *row, gboolean current)
{
  if (current)
    gtk_widget_add_css_class (row, "gt-row-current");
  else
    gtk_widget_remove_css_class (row, "gt-row-current");
}

void
gt_row_update (GtkWidget *row, GVariant *torrent)
{
  Row *r = row_of (row);
  const char *name = "", *state = "", *error = "", *kind = "";
  double progress = 0, ratio = 0;
  guint64 size = 0, done = 0, total = 0;
  guint32 down = 0, up = 0;
  gint64 eta = -1;
  int seeds = 0, peers = 0, seeds_total = 0, peers_total = 0;
  gboolean meta = TRUE;

  g_clear_pointer (&r->torrent, g_variant_unref);
  r->torrent = g_variant_ref (torrent);
  g_variant_lookup (torrent, "name", "&s", &name);
  g_variant_lookup (torrent, "state", "&s", &state);
  g_variant_lookup (torrent, "error", "&s", &error);
  g_variant_lookup (torrent, "error-kind", "&s", &kind);
  g_variant_lookup (torrent, "progress", "d", &progress);
  g_variant_lookup (torrent, "ratio", "d", &ratio);
  g_variant_lookup (torrent, "size", "t", &size);
  g_variant_lookup (torrent, "done", "t", &done);
  g_variant_lookup (torrent, "total", "t", &total);
  g_variant_lookup (torrent, "down", "u", &down);
  g_variant_lookup (torrent, "up", "u", &up);
  g_variant_lookup (torrent, "eta", "x", &eta);
  g_variant_lookup (torrent, "seeds", "i", &seeds);
  g_variant_lookup (torrent, "peers", "i", &peers);
  g_variant_lookup (torrent, "seeds-total", "i", &seeds_total);
  g_variant_lookup (torrent, "peers-total", "i", &peers_total);
  g_variant_lookup (torrent, "has-metadata", "b", &meta);

  gtk_label_set_text (GTK_LABEL (r->name), name);
  gtk_progress_bar_set_fraction (GTK_PROGRESS_BAR (r->bar), CLAMP (progress, 0, 1));

  g_autofree char *percent = gt_format_percent (progress);
  g_autofree char *state_line = NULL;
  gboolean running = g_str_equal (state, "downloading") || g_str_equal (state, "seeding")
                     || g_str_equal (state, "metadata") || g_str_equal (state, "checking");
  if (g_str_equal (state, "error"))
    state_line = g_str_equal (kind, "disk-full") ? g_strdup (_("Error: the storage is full"))
               : g_str_equal (kind, "permission") ? g_strdup (_("Error: the folder cannot be written"))
               : g_strdup_printf (_("Error: %s"), error);
  else if (g_str_equal (state, "metadata") || g_str_equal (state, "seeding") || g_str_equal (state, "finished"))
    state_line = g_strdup (gt_ui_state_text (state));
  else
    /* TRANSLATORS: a torrent's state and how far it is: "Downloading · 45%" */
    state_line = g_strdup_printf (_("%s · %s"), gt_ui_state_text (state), percent);
  set_text (r->state, state_line);
  for (const char *const *c = (const char *const[]) { "gt-state-downloading", "gt-state-seeding", "gt-state-paused",
                                                      "gt-state-error", "gt-state-finished", NULL }; *c; c++)
    gtk_widget_remove_css_class (r->state, *c);
  gtk_widget_add_css_class (r->state, g_str_equal (state, "error") ? "gt-state-error"
                                    : g_str_equal (state, "seeding") ? "gt-state-seeding"
                                    : g_str_equal (state, "finished") ? "gt-state-finished"
                                    : running ? "gt-state-downloading" : "gt-state-paused");
  gtk_widget_remove_css_class (r->bar, "gt-bar-done");
  gtk_widget_remove_css_class (r->bar, "gt-bar-paused");
  gtk_widget_remove_css_class (r->bar, "gt-bar-error");
  if (g_str_equal (state, "error"))
    gtk_widget_add_css_class (r->bar, "gt-bar-error");
  else if (progress >= 1.0)
    gtk_widget_add_css_class (r->bar, "gt-bar-done");
  else if (!running)
    gtk_widget_add_css_class (r->bar, "gt-bar-paused");

  g_autofree char *amount = NULL;
  if (!meta)
    amount = g_strdup ("");
  else if (progress >= 1.0)
    amount = gt_format_size (size);
  else
    amount = gt_format_progress (done, size);
  set_text (r->amount, amount);

  g_autofree char *speeds = NULL, *eta_text = NULL;
  if (running)
    {
      g_autofree char *d = gt_format_speed (down), *u = gt_format_speed (up);
      if (g_str_equal (state, "seeding"))
        {
          g_autofree char *rt = gt_format_ratio (ratio);
          /* TRANSLATORS: a seeding torrent: its upload speed and share ratio, "↑ 30 kB/s · Ratio 1.25" */
          speeds = g_strdup_printf (_("↑ %s · Ratio %s"), u, rt);
        }
      else
        speeds = g_strdup_printf ("↓ %s · ↑ %s", d, u);
      if (g_str_equal (state, "downloading"))
        {
          g_autofree char *e = gt_format_eta (eta);
          /* TRANSLATORS: the time left: "ETA 3 min" */
          eta_text = g_strdup_printf (_("ETA %s"), e);
        }
    }
  else if (progress >= 1.0)
    {
      g_autofree char *rt = gt_format_ratio (ratio);
      speeds = g_strdup_printf (_("Ratio %s"), rt);
    }
  set_text (r->speeds, speeds);
  set_text (r->eta, eta_text);

  g_autofree char *peers_line = NULL;
  if (running && !g_str_equal (state, "checking"))
    /* TRANSLATORS: connected (and known to the trackers): "Seeds 3 (10) · Peers 5 (20)" */
    peers_line = g_strdup_printf (_("Seeds %d (%d) · Peers %d (%d)"), seeds, MAX (seeds, seeds_total), peers,
                                  MAX (peers, peers_total));
  set_text (r->peers, peers_line);

  r->resume = !running && !g_str_equal (state, "queued");
  GtkWidget *glyph = vibeos_pressable_get_child (VIBEOS_PRESSABLE (r->button));
  if (GTK_IS_IMAGE (glyph))
    gtk_image_set_from_icon_name (GTK_IMAGE (glyph), r->resume ? "gt-play-symbolic" : "gt-pause-symbolic");
  gtk_accessible_update_property (GTK_ACCESSIBLE (r->button), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                  r->resume ? _("Resume") : _("Pause"), -1);
  gtk_widget_set_tooltip_text (r->button, r->resume ? _("Resume") : _("Pause"));
  g_autofree char *described = g_strdup_printf ("%s. %s. %s", name, state_line, amount);
  gtk_accessible_update_property (GTK_ACCESSIBLE (r->pressable), GTK_ACCESSIBLE_PROPERTY_LABEL, described, -1);
  show_end (r);
}
