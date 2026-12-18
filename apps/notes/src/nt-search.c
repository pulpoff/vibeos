/* The search (nt-search.h). */
#include "nt-search.h"
#include "nt-card.h"
#include "nt-grid.h"
#include "nt-palette.h"
#include "nt-query.h"
#include "nt-widgets.h"
#include "nt-window.h"

#include <glib/gi18n.h>
#include <spongy-gtk.h>
#include <vibeos.h>

typedef struct {
  NtApp *app;
  GtkWidget *view, *stack, *categories, *cats_page, *results, *grid, *filter_row, *empty;
  NtQuery query;
  char *text, *label;
  guint refresh_id;
} Search;

static void refresh (Search *s);

static void
search_free (Search *s)
{
  g_clear_handle_id (&s->refresh_id, g_source_remove);
  g_signal_handlers_disconnect_by_data (s->app->store, s);
  g_free (s->text);
  g_free (s->label);
  g_free (s);
}

static void
queue_refresh (Search *s)
{
  if (!s->refresh_id)
    s->refresh_id = g_idle_add_once ((GSourceOnceFunc) refresh, s);
}

static gboolean
filtered (Search *s)
{
  return s->query.kind != NT_KIND_ANY || s->query.color >= 0 || s->label;
}

static void
on_card_tapped (NtCard *card, Search *s)
{
  nt_window_open_note (s->view, nt_card_get_note (card));
}

static void
on_clear_filter (GtkWidget *button, Search *s)
{
  s->query.kind = NT_KIND_ANY;
  s->query.color = -1;
  g_clear_pointer (&s->label, g_free);
  refresh (s);
}

static const char *
kind_name (NtKind kind, const char **icon)
{
  static const struct { const char *icon, *name; } kinds[NT_N_KINDS] = {
    { NULL, NULL },
    { "nt-fa-bell-symbolic", N_ ("Reminders") },
    { "nt-fa-square-check-symbolic", N_ ("Lists") },
    { "nt-fa-image-symbolic", N_ ("Images") },
    { "nt-fa-paintbrush-symbolic", N_ ("Drawings") },
    { "nt-fa-microphone-symbolic", N_ ("Recordings") },
    { "nt-fa-link-symbolic", N_ ("URLs") },
  };

  *icon = kinds[kind].icon;
  return kinds[kind].name ? _(kinds[kind].name) : NULL;
}

static void
refresh (Search *s)
{
  g_autoptr(GPtrArray) notes = NULL;
  g_autoptr(GPtrArray) cards = g_ptr_array_new ();
  GtkWidget *child;

  s->refresh_id = 0;
  if (!filtered (s) && (!s->text || !*s->text))
    {
      gtk_stack_set_visible_child (GTK_STACK (s->stack), s->cats_page);
      return;
    }
  s->query.view = NT_VIEW_SEARCH;
  s->query.text = s->text;
  s->query.label = s->label;
  notes = nt_query_run (&s->query, s->app->store);
  for (guint i = 0; i < notes->len; i++)
    {
      GtkWidget *card;

      if (nt_note_is_empty (notes->pdata[i]))
        continue;
      card = nt_card_new (s->app->store, notes->pdata[i]);
      g_signal_connect (card, "tapped", G_CALLBACK (on_card_tapped), s);
      g_ptr_array_add (cards, card);
    }
  nt_grid_set_children (NT_GRID (s->grid), cards);
  /* the filter picked, as a chip with × */
  while ((child = gtk_widget_get_first_child (s->filter_row)))
    gtk_box_remove (GTK_BOX (s->filter_row), child);
  if (filtered (s))
    {
      const char *icon = NULL, *name = NULL;
      GtkWidget *chip, *box, *x;

      if (s->query.kind != NT_KIND_ANY)
        name = kind_name (s->query.kind, &icon);
      else if (s->query.color >= 0)
        {
          icon = "nt-fa-palette-symbolic";
          name = nt_palette_color_name (s->query.color);
        }
      else
        {
          NtLabel *label = nt_store_find_label (s->app->store, s->label);

          icon = "nt-fa-tag-symbolic";
          name = label ? label->name : "";
        }
      box = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 0);
      gtk_box_append (GTK_BOX (box), nt_chip_new (icon, name, FALSE));
      x = gtk_image_new_from_icon_name ("nt-fa-xmark-symbolic");
      gtk_image_set_pixel_size (GTK_IMAGE (x), 12);
      gtk_widget_set_margin_start (x, 6);
      gtk_box_append (GTK_BOX (gtk_widget_get_first_child (box)), x);
      chip = vibeos_pressable_new (box);
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (chip), VIBEOS_RIPPLE_BOUNDED, 8);
      {
        /* TRANSLATORS: the search's filter chip, to a screen reader; %s is what it keeps ("Lists", "Red") */
        g_autofree char *a11y = g_strdup_printf (_ ("Remove the filter %s"), name);

        gtk_accessible_update_property (GTK_ACCESSIBLE (chip), GTK_ACCESSIBLE_PROPERTY_LABEL, a11y, -1);
      }
      g_signal_connect (chip, "clicked", G_CALLBACK (on_clear_filter), s);
      gtk_box_append (GTK_BOX (s->filter_row), chip);
    }
  gtk_widget_set_visible (s->filter_row, filtered (s));
  gtk_widget_set_visible (s->empty, cards->len == 0);
  gtk_stack_set_visible_child (GTK_STACK (s->stack), s->results);
}

static void
on_changed (VibeosSearchView *view, const char *text, Search *s)
{
  g_free (s->text);
  s->text = g_strdup (text);
  queue_refresh (s);
}

static void
on_closed (VibeosSearchView *view, Search *s)
{
}

/* ---- the categories ------------------------------------------------------------------------------------------- */

static void
on_kind (GtkWidget *tile, Search *s)
{
  s->query.kind = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (tile), "nt-kind"));
  refresh (s);
}

static void
on_label (GtkWidget *tile, Search *s)
{
  g_free (s->label);
  s->label = g_strdup (g_object_get_data (G_OBJECT (tile), "nt-label"));
  refresh (s);
}

static void
on_color (GtkWidget *swatch, Search *s)
{
  s->query.color = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (swatch), "nt-color"));
  refresh (s);
}

static GtkWidget *
tile_new (const char *icon, const char *name)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *image = gtk_image_new_from_icon_name (icon);
  GtkWidget *label = nt_label_new (name, "nt-tile-text", FALSE);
  GtkWidget *tile;

  gtk_image_set_pixel_size (GTK_IMAGE (image), 28);
  gtk_label_set_xalign (GTK_LABEL (label), 0.5);
  gtk_label_set_ellipsize (GTK_LABEL (label), PANGO_ELLIPSIZE_END);
  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_box_append (GTK_BOX (box), image);
  gtk_box_append (GTK_BOX (box), label);
  tile = vibeos_pressable_new (box);
  gtk_widget_add_css_class (tile, "nt-tile");
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (tile), VIBEOS_RIPPLE_BOUNDED, 12);
  gtk_accessible_update_property (GTK_ACCESSIBLE (tile), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
  return tile;
}

static GtkWidget *
tiles (void)
{
  GtkWidget *flow = gtk_flow_box_new ();

  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous (GTK_FLOW_BOX (flow), TRUE);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 3);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 6);
  gtk_flow_box_set_column_spacing (GTK_FLOW_BOX (flow), 8);
  gtk_flow_box_set_row_spacing (GTK_FLOW_BOX (flow), 8);
  gtk_widget_add_css_class (flow, "nt-tiles");
  return flow;
}

/* a colour's dot, outlined (the default one is the page's own) */
static void
draw_dot (GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer data)
{
  GdkRGBA fill = nt_palette_fill (GPOINTER_TO_INT (data)), line = vibeos_color (VIBEOS_OUTLINE_VARIANT);
  double r = MIN (width, height) / 2.0 - 4;

  cairo_arc (cr, width / 2.0, height / 2.0, r, 0, 2 * G_PI);
  gdk_cairo_set_source_rgba (cr, &fill);
  cairo_fill_preserve (cr);
  gdk_cairo_set_source_rgba (cr, &line);
  cairo_set_line_width (cr, 1);
  cairo_stroke (cr);
}

static void
build_categories (Search *s)
{
  GPtrArray *labels = nt_store_get_labels (s->app->store);
  GtkWidget *box = s->categories, *flow, *child;
  g_autoptr(GPtrArray) all = nt_store_get_notes (s->app->store);

  while ((child = gtk_widget_get_first_child (box)))
    gtk_box_remove (GTK_BOX (box), child);
  /* the kinds there are notes of */
  flow = tiles ();
  for (int k = NT_KIND_REMINDERS; k < NT_N_KINDS; k++)
    {
      const char *icon;
      const char *name = kind_name (k, &icon);
      gboolean any = FALSE;
      GtkWidget *tile;

      for (guint i = 0; i < all->len && !any; i++)
        any = !((NtNote *) all->pdata[i])->trashed && nt_note_is_kind (all->pdata[i], k);
      if (!any)
        continue;
      tile = tile_new (icon, name);
      g_object_set_data (G_OBJECT (tile), "nt-kind", GINT_TO_POINTER (k));
      g_signal_connect (tile, "clicked", G_CALLBACK (on_kind), s);
      gtk_flow_box_append (GTK_FLOW_BOX (flow), tile);
    }
  if (gtk_widget_get_first_child (flow))
    {
      gtk_box_append (GTK_BOX (box), nt_label_new (_ ("Types"), "nt-search-head", FALSE));
      gtk_box_append (GTK_BOX (box), flow);
    }
  else
    g_object_ref_sink (flow), g_object_unref (flow);
  if (labels->len)
    {
      flow = tiles ();
      for (guint i = 0; i < labels->len; i++)
        {
          NtLabel *label = labels->pdata[i];
          GtkWidget *tile = tile_new ("nt-fa-tag-symbolic", label->name);

          g_object_set_data_full (G_OBJECT (tile), "nt-label", g_strdup (label->id), g_free);
          g_signal_connect (tile, "clicked", G_CALLBACK (on_label), s);
          gtk_flow_box_append (GTK_FLOW_BOX (flow), tile);
        }
      gtk_box_append (GTK_BOX (box), nt_label_new (_ ("Labels"), "nt-search-head", FALSE));
      gtk_box_append (GTK_BOX (box), flow);
    }
  /* the colours there are notes of */
  flow = gtk_flow_box_new ();
  gtk_flow_box_set_selection_mode (GTK_FLOW_BOX (flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_max_children_per_line (GTK_FLOW_BOX (flow), 12);
  gtk_flow_box_set_min_children_per_line (GTK_FLOW_BOX (flow), 6);
  gtk_widget_add_css_class (flow, "nt-tiles");
  for (int c = NT_COLOR_DEFAULT; c < NT_N_COLORS; c++)
    {
      gboolean any = FALSE;
      GtkWidget *dot, *swatch;

      for (guint i = 0; i < all->len && !any; i++)
        any = !((NtNote *) all->pdata[i])->trashed && (int) ((NtNote *) all->pdata[i])->color == c;
      if (!any)
        continue;
      dot = gtk_drawing_area_new ();
      gtk_drawing_area_set_draw_func (GTK_DRAWING_AREA (dot), draw_dot, GINT_TO_POINTER (c), NULL);
      gtk_widget_set_size_request (dot, 48, 48);
      swatch = vibeos_pressable_new (dot);
      vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (swatch), VIBEOS_RIPPLE_CIRCLE, 24);
      gtk_accessible_update_property (GTK_ACCESSIBLE (swatch), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                      nt_palette_color_name (c), -1);
      gtk_widget_set_tooltip_text (swatch, nt_palette_color_name (c));
      g_object_set_data (G_OBJECT (swatch), "nt-color", GINT_TO_POINTER (c));
      g_signal_connect (swatch, "clicked", G_CALLBACK (on_color), s);
      gtk_flow_box_append (GTK_FLOW_BOX (flow), swatch);
    }
  if (gtk_widget_get_first_child (flow))
    {
      gtk_box_append (GTK_BOX (box), nt_label_new (_ ("Colours"), "nt-search-head", FALSE));
      gtk_box_append (GTK_BOX (box), flow);
    }
  else
    g_object_ref_sink (flow), g_object_unref (flow);
}

static void
on_store_changed (Search *s)
{
  if (gtk_stack_get_visible_child (GTK_STACK (s->stack)) == s->cats_page)
    build_categories (s);
  else
    queue_refresh (s);
}

void
nt_search_open (GtkWidget *parent, NtApp *app)
{
  Search *s = g_new0 (Search, 1);
  GtkWidget *scroll, *results_box, *clamp, *cats_scroll;

  s->app = app;
  s->query = (NtQuery) NT_QUERY_INIT;
  s->view = vibeos_search_view_new (_ ("Search your notes"));
  g_object_set_data_full (G_OBJECT (s->view), "nt-search", s, (GDestroyNotify) search_free);
  s->stack = gtk_stack_new ();
  gtk_stack_set_transition_type (GTK_STACK (s->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);

  s->categories = gtk_box_new (GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class (s->categories, "nt-search-categories");
  clamp = vibeos_clamp_new (s->categories, 720);
  cats_scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (cats_scroll), clamp);
  gtk_stack_add_child (GTK_STACK (s->stack), cats_scroll);
  s->cats_page = cats_scroll;
  build_categories (s);

  results_box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  s->filter_row = gtk_box_new (GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_widget_add_css_class (s->filter_row, "nt-filter-row");
  gtk_box_append (GTK_BOX (results_box), s->filter_row);
  s->grid = nt_grid_new ();
  scroll = spongy_scroll_view_new ();
  spongy_scroll_view_set_child (SPONGY_SCROLL_VIEW (scroll), s->grid);
  gtk_widget_set_vexpand (scroll, TRUE);
  {
    GtkWidget *overlay = gtk_overlay_new ();

    s->empty = nt_empty_new ("nt-fa-magnifying-glass-symbolic", _ ("No matching results"));
    gtk_widget_set_can_target (s->empty, FALSE);
    gtk_overlay_set_child (GTK_OVERLAY (overlay), scroll);
    gtk_overlay_add_overlay (GTK_OVERLAY (overlay), s->empty);
    gtk_widget_set_vexpand (overlay, TRUE);
    gtk_box_append (GTK_BOX (results_box), overlay);
  }
  s->results = results_box;
  gtk_stack_add_child (GTK_STACK (s->stack), results_box);
  vibeos_search_view_set_content (VIBEOS_SEARCH_VIEW (s->view), s->stack);
  g_signal_connect (s->view, "search-changed", G_CALLBACK (on_changed), s);
  g_signal_connect (s->view, "closed", G_CALLBACK (on_closed), s);
  g_signal_connect_swapped (app->store, "note-added", G_CALLBACK (on_store_changed), s);
  g_signal_connect_swapped (app->store, "note-changed", G_CALLBACK (on_store_changed), s);
  g_signal_connect_swapped (app->store, "note-removed", G_CALLBACK (on_store_changed), s);
  g_signal_connect_swapped (app->store, "labels-changed", G_CALLBACK (on_store_changed), s);
  gtk_stack_set_visible_child (GTK_STACK (s->stack), cats_scroll);
  vibeos_search_view_open_in (VIBEOS_SEARCH_VIEW (s->view), nt_window_get_home (parent));
}
