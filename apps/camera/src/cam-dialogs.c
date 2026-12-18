/* cam-dialogs: see cam-dialogs.h. */
#include "cam-dialogs.h"
#include "cam-location-art.h"

#include <glib/gi18n.h>
#include <vibeos.h>

typedef struct {
  GCallback done;
  gpointer  data;
} Answer;

static void
answer_free (gpointer data, GClosure *closure)
{
  g_free (data);
}

/* ---- the location prompt --------------------------------------------------------------------------------------- */

/* the header: the vector scaled to the card's width, its height following */
#define CAM_TYPE_LOCATION_ART (cam_location_art_get_type ())
G_DECLARE_FINAL_TYPE (CamLocationArt, cam_location_art, CAM, LOCATION_ART, GtkWidget)

struct _CamLocationArt {
  GtkWidget parent;
};

G_DEFINE_FINAL_TYPE (CamLocationArt, cam_location_art, GTK_TYPE_WIDGET)

static void
cam_location_art_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *min, int *nat,
                          int *min_base, int *nat_base)
{
  if (orientation == GTK_ORIENTATION_HORIZONTAL)
    *min = 0, *nat = CAM_ART_W;
  else
    *min = *nat = (int) ((for_size > 0 ? for_size : CAM_ART_W) * CAM_ART_H / (double) CAM_ART_W + 0.5);
}

static void
cam_location_art_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  int width = gtk_widget_get_width (widget), height = gtk_widget_get_height (widget);
  double scale = width / (double) CAM_ART_W;
  GdkRGBA outline = vibeos_color (VIBEOS_OUTLINE_VARIANT), accent = vibeos_color (VIBEOS_SECONDARY);

  gtk_snapshot_push_clip (snapshot, &GRAPHENE_RECT_INIT (0, 0, width, height));
  gtk_snapshot_save (snapshot);
  gtk_snapshot_scale (snapshot, scale, scale);
  for (guint i = 0; i < G_N_ELEMENTS (cam_location_art); i++)
    {
      const CamArtPath *part = &cam_location_art[i];
      g_autoptr(GskPath) path = gsk_path_parse (part->path);

      if (!path)
        continue;
      if (part->stroke > 0)
        {
          g_autoptr(GskStroke) stroke = gsk_stroke_new (part->stroke);

          if (part->round_cap)
            gsk_stroke_set_line_cap (stroke, GSK_LINE_CAP_ROUND);
          gtk_snapshot_append_stroke (snapshot, path, stroke, part->accent ? &accent : &outline);
        }
      else
        gtk_snapshot_append_fill (snapshot, path, GSK_FILL_RULE_WINDING, part->accent ? &accent : &outline);
    }
  gtk_snapshot_restore (snapshot);
  gtk_snapshot_pop (snapshot);
}

static GtkSizeRequestMode
height_for_width (GtkWidget *widget)
{
  return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH;
}

static void
cam_location_art_class_init (CamLocationArtClass *klass)
{
  GTK_WIDGET_CLASS (klass)->get_request_mode = height_for_width;
  GTK_WIDGET_CLASS (klass)->measure = cam_location_art_measure;
  GTK_WIDGET_CLASS (klass)->snapshot = cam_location_art_snapshot;
}

static void
cam_location_art_init (CamLocationArt *self)
{
  gtk_widget_set_can_target (GTK_WIDGET (self), FALSE);
}

static void
on_location_response (VibeosDialog *dialog, int response, Answer *answer)
{
  ((CamLocationDone) answer->done) (response == VIBEOS_RESPONSE_OK, answer->data);
}

static void
on_later (VibeosPressable *button, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_CANCEL);
}

static void
on_turn_on (VibeosPressable *button, VibeosDialog *dialog)
{
  vibeos_dialog_respond (dialog, VIBEOS_RESPONSE_OK);
}

void
cam_location_dialog (GtkWidget *parent, CamLocationDone done, gpointer data)
{
  VibeosDialog *dialog = vibeos_dialog_new (NULL);
  GtkWidget *card = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *art = g_object_new (CAM_TYPE_LOCATION_ART, NULL);
  GtkWidget *texts = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *title = gtk_label_new (_("Add photo and video locations"));
  GtkWidget *body = gtk_label_new (_("Map your memories by including location metadata with each capture."));
  GtkWidget *buttons = gtk_center_box_new ();
  GtkWidget *later = vibeos_text_button_new (_("Later"));
  GtkWidget *turn_on = vibeos_text_button_new (_("Turn on"));
  Answer *answer = g_new0 (Answer, 1);

  /* a card of fixed width; its background is in camera.css */
  gtk_widget_set_size_request (card, 320, -1);
  gtk_box_append (GTK_BOX (card), art);
  gtk_widget_set_margin_start (texts, 24);
  gtk_widget_set_margin_end (texts, 24);
  gtk_widget_set_margin_top (texts, 24);
  gtk_widget_set_margin_bottom (texts, 24);
  /* the labels wrap to the card, never widen it: its width is fixed */
  gtk_label_set_wrap (GTK_LABEL (title), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (title), 1);
  gtk_label_set_justify (GTK_LABEL (title), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (title, "cam-location-title");
  vibeos_label_set_font_padding_sp (title, 24);
  gtk_box_append (GTK_BOX (texts), title);
  gtk_label_set_wrap (GTK_LABEL (body), TRUE);
  gtk_label_set_max_width_chars (GTK_LABEL (body), 1);
  gtk_label_set_justify (GTK_LABEL (body), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (body, "cam-location-body");
  vibeos_label_set_font_padding_sp (body, 14);
  gtk_widget_set_margin_top (body, gtk_widget_get_margin_top (body) + 16);
  gtk_box_append (GTK_BOX (texts), body);
  gtk_widget_set_margin_top (buttons, 24);
  gtk_widget_add_css_class (later, "cam-location-button");
  gtk_widget_add_css_class (turn_on, "cam-location-button");
  gtk_center_box_set_start_widget (GTK_CENTER_BOX (buttons), later);
  gtk_center_box_set_end_widget (GTK_CENTER_BOX (buttons), turn_on);
  gtk_box_append (GTK_BOX (texts), buttons);
  gtk_box_append (GTK_BOX (card), texts);
  g_signal_connect (later, "clicked", G_CALLBACK (on_later), dialog);
  g_signal_connect (turn_on, "clicked", G_CALLBACK (on_turn_on), dialog);

  gtk_widget_add_css_class (GTK_WIDGET (dialog), "cam-location");
  vibeos_dialog_set_flush (dialog, TRUE);
  vibeos_dialog_set_content (dialog, card);
  answer->done = G_CALLBACK (done);
  answer->data = data;
  g_signal_connect_data (dialog, "response", G_CALLBACK (on_location_response), answer, answer_free, 0);
  vibeos_dialog_present (dialog, parent);
}
