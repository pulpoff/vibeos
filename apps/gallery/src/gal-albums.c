/* GalAlbums (gal-albums.h). */
#include "gal-albums.h"
#include "gal-grid-layout.h"
#include "gal-thumbs.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>
#include <vibeos.h>

#define COVER_RADIUS 12.0

/* ---- a cover --------------------------------------------------------------------------------------------------- */

#define GAL_TYPE_COVER (gal_cover_get_type ())
G_DECLARE_FINAL_TYPE (GalCover, gal_cover, GAL, COVER, GtkWidget)

struct _GalCover {
  GtkWidget  parent;
  GalMedia  *media;
  int        size;
};

G_DEFINE_FINAL_TYPE (GalCover, gal_cover, GTK_TYPE_WIDGET)

static void
gal_cover_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  GalCover *self = GAL_COVER (widget);
  double w = gtk_widget_get_width (widget), h = gtk_widget_get_height (widget);
  graphene_rect_t box = GRAPHENE_RECT_INIT (0, 0, w, h);
  GskRoundedRect clip;
  GdkTexture *texture = self->media ? gal_thumbs_lookup (gal_thumbs_get_default (), self->media) : NULL;

  gsk_rounded_rect_init_from_rect (&clip, &box, COVER_RADIUS);
  gtk_snapshot_push_rounded_clip (snapshot, &clip);
  if (texture)
    gtk_snapshot_append_scaled_texture (snapshot, texture, GSK_SCALING_FILTER_LINEAR, &box);
  else
    {
      GdkRGBA fill = vibeos_color (VIBEOS_SURFACE_CONTAINER_HIGH);

      gtk_snapshot_append_color (snapshot, &fill, &box);
      if (self->media)
        gal_thumbs_request (gal_thumbs_get_default (), self->media, self->size);
    }
  gtk_snapshot_pop (snapshot);
}

static void
gal_cover_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GalCover *self = GAL_COVER (widget);

  self->size = CLAMP ((int) ceil (width * vibeos_device_scale (widget) / 32) * 32, 64, 512);
}

/* a square as wide as it is given */
static GtkSizeRequestMode
gal_cover_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
gal_cover_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
                   int *nat_base)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *min = 48;
      *nat = 96;
    }
  else
    *min = *nat = for_size > 0 ? for_size : 96;
}

static void
gal_cover_dispose (GObject *object)
{
  g_clear_pointer (&GAL_COVER (object)->media, gal_media_unref);
  G_OBJECT_CLASS (gal_cover_parent_class)->dispose (object);
}

static void
gal_cover_class_init (GalCoverClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = gal_cover_dispose;
  GTK_WIDGET_CLASS (klass)->snapshot = gal_cover_snapshot;
  GTK_WIDGET_CLASS (klass)->size_allocate = gal_cover_size_allocate;
  GTK_WIDGET_CLASS (klass)->measure = gal_cover_measure;
  GTK_WIDGET_CLASS (klass)->get_request_mode = gal_cover_get_request_mode;
}

static void
gal_cover_init (GalCover *self)
{
  self->size = 256;
}

/* ---- the grid -------------------------------------------------------------------------------------------------- */

struct _GalAlbums {
  GtkWidget  parent;
  GPtrArray *albums;
  GPtrArray *cards;         /* VibeosPressable, one per album */
  double     target;
  GalGridLayout layout;
};

G_DEFINE_FINAL_TYPE (GalAlbums, gal_albums, GTK_TYPE_WIDGET)

enum { SIG_ACTIVATE, N_SIGNALS };
static guint signals[N_SIGNALS];

char *
gal_album_title (GalAlbum *album)
{
  /* TRANSLATORS: the album of what the Camera took */
  return g_strdup (album->name ? album->name : _("Camera"));
}

static void
columns (GalAlbums *self, double width, int *n, double *tile)
{
  self->layout.target = self->target;
  self->layout.min_columns = 2;
  gal_grid_layout_columns (&self->layout, width, n, tile);
}

/* a row's height: its tallest card's at the tile's width (a name on one line or two, the text as large as it is set) */
static int
row_height (GalAlbums *self, guint first, int n, double tile)
{
  int height = 0;

  for (guint i = first; i < first + n && i < self->cards->len; i++)
    {
      int nat;

      gtk_widget_measure (self->cards->pdata[i], GTK_ORIENTATION_VERTICAL, (int) tile, NULL, &nat, NULL, NULL);
      height = MAX (height, nat);
    }
  return height;
}

static void
gal_albums_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat, int *min_base,
                    int *nat_base)
{
  GalAlbums *self = GAL_ALBUMS (widget);

  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    {
      *min = 2 * 80 + 2 * (int) self->layout.margin + (int) self->layout.gap;
      *nat = *min;
    }
  else
    {
      int n, height = 8 + 24;
      double tile;

      columns (self, for_size > 0 ? for_size : 360, &n, &tile);
      for (guint i = 0; i < self->cards->len; i += n)
        height += row_height (self, i, n, tile) + (i ? (int) self->layout.gap : 0);
      *min = *nat = height;
    }
}

static GtkSizeRequestMode
gal_albums_get_request_mode (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
gal_albums_size_allocate (GtkWidget *widget, int width, int height, int baseline)
{
  GalAlbums *self = GAL_ALBUMS (widget);
  int n, rh = 0;
  double tile, y = 8;

  columns (self, width, &n, &tile);
  for (guint i = 0; i < self->cards->len; i++)
    {
      int col = i % n;
      double x = self->layout.margin + col * (tile + self->layout.gap);
      GtkWidget *card = self->cards->pdata[i];

      if (col == 0)
        {
          if (i)
            y += rh + self->layout.gap;
          rh = row_height (self, i, n, tile);
        }
      if (gtk_widget_get_direction (widget) == GTK_TEXT_DIR_RTL)
        x = width - x - tile;
      gtk_widget_allocate (card, (int) tile, rh, -1, gsk_transform_translate (NULL, &GRAPHENE_POINT_INIT (x, y)));
    }
}

static void
on_card_clicked (GtkWidget *card, GalAlbums *self)
{
  GalAlbum *album = g_object_get_data (G_OBJECT (card), "gal-album");

  g_signal_emit (self, signals[SIG_ACTIVATE], 0, album, card);
}

static void
on_thumb_ready (GalThumbs *thumbs, const char *path, GalAlbums *self)
{
  for (guint i = 0; i < self->cards->len; i++)
    {
      GalCover *cover = g_object_get_data (G_OBJECT (self->cards->pdata[i]), "gal-cover");

      if (cover->media && !strcmp (cover->media->path, path))
        gtk_widget_queue_draw (GTK_WIDGET (cover));
    }
}

static GtkWidget *
card_new (GalAlbums *self, GalAlbum *album)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GalCover *cover = g_object_new (GAL_TYPE_COVER, NULL);
  g_autofree char *title = gal_album_title (album);
  g_autofree char *count = g_strdup_printf (ngettext ("%u item", "%u items", album->items->len), album->items->len);
  g_autofree char *label = g_strdup_printf ("%s, %s", title, count);
  GtkWidget *name = gtk_label_new (title), *number = gtk_label_new (count), *card;

  cover->media = gal_media_ref (album->items->pdata[0]);
  gtk_widget_add_css_class (name, "gal-album-name");
  gtk_widget_add_css_class (name, "vibeos-title-medium");
  gtk_widget_add_css_class (number, "gal-album-count");
  gtk_widget_add_css_class (number, "vibeos-body-medium");
  gtk_label_set_xalign (GTK_LABEL (name), 0);
  gtk_label_set_xalign (GTK_LABEL (number), 0);
  /* a long name on two lines, broken anywhere if it must be ("VibeOS-test-Ra|ndom") */
  gtk_label_set_wrap (GTK_LABEL (name), TRUE);
  gtk_label_set_wrap_mode (GTK_LABEL (name), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines (GTK_LABEL (name), 2);
  gtk_label_set_ellipsize (GTK_LABEL (name), PANGO_ELLIPSIZE_END);
  gtk_label_set_natural_wrap_mode (GTK_LABEL (name), GTK_NATURAL_WRAP_WORD);
  gtk_label_set_ellipsize (GTK_LABEL (number), PANGO_ELLIPSIZE_END);
  gtk_widget_set_valign (box, GTK_ALIGN_START);
  gtk_widget_set_margin_top (name, 8);
  gtk_box_append (GTK_BOX (box), GTK_WIDGET (cover));
  gtk_box_append (GTK_BOX (box), name);
  gtk_box_append (GTK_BOX (box), number);
  card = vibeos_pressable_new (box);
  vibeos_pressable_set_ripple (VIBEOS_PRESSABLE (card), VIBEOS_RIPPLE_BOUNDED, COVER_RADIUS);
  gtk_accessible_update_property (GTK_ACCESSIBLE (card), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
  g_object_set_data (G_OBJECT (card), "gal-cover", cover);
  g_object_set_data (G_OBJECT (card), "gal-album", album);
  g_signal_connect (card, "clicked", G_CALLBACK (on_card_clicked), self);
  gtk_widget_set_parent (card, GTK_WIDGET (self));
  return card;
}

void
gal_albums_set_albums (GalAlbums *self, GPtrArray *albums)
{
  for (guint i = 0; i < self->cards->len; i++)
    gtk_widget_unparent (self->cards->pdata[i]);
  g_ptr_array_set_size (self->cards, 0);
  g_clear_pointer (&self->albums, g_ptr_array_unref);
  self->albums = albums ? g_ptr_array_ref (albums) : NULL;
  for (guint i = 0; self->albums && i < self->albums->len; i++)
    g_ptr_array_add (self->cards, card_new (self, self->albums->pdata[i]));
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

void
gal_albums_set_target_size (GalAlbums *self, double target)
{
  self->target = target;
  gtk_widget_queue_resize (GTK_WIDGET (self));
}

static void
gal_albums_dispose (GObject *object)
{
  GalAlbums *self = GAL_ALBUMS (object);

  g_signal_handlers_disconnect_by_data (gal_thumbs_get_default (), self);
  for (guint i = 0; self->cards && i < self->cards->len; i++)
    gtk_widget_unparent (self->cards->pdata[i]);
  g_clear_pointer (&self->cards, g_ptr_array_unref);
  g_clear_pointer (&self->albums, g_ptr_array_unref);
  gal_grid_layout_clear (&self->layout);
  G_OBJECT_CLASS (gal_albums_parent_class)->dispose (object);
}

static void
gal_albums_class_init (GalAlbumsClass *klass)
{
  GtkWidgetClass *wc = GTK_WIDGET_CLASS (klass);

  G_OBJECT_CLASS (klass)->dispose = gal_albums_dispose;
  wc->measure = gal_albums_measure;
  wc->size_allocate = gal_albums_size_allocate;
  wc->get_request_mode = gal_albums_get_request_mode;
  gtk_widget_class_set_css_name (wc, "gal-albums");
  signals[SIG_ACTIVATE] = g_signal_new ("activate", G_TYPE_FROM_CLASS (klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                                        NULL, G_TYPE_NONE, 2, G_TYPE_POINTER, GTK_TYPE_WIDGET);
}

static void
gal_albums_init (GalAlbums *self)
{
  gal_grid_layout_init (&self->layout);
  self->layout.margin = 16;
  self->layout.gap = 12;
  self->target = 100;
  self->cards = g_ptr_array_new ();
  g_signal_connect_object (gal_thumbs_get_default (), "ready", G_CALLBACK (on_thumb_ready), self, 0);
}

GtkWidget *
gal_albums_new (void)
{
  return g_object_new (GAL_TYPE_ALBUMS, NULL);
}
