/* The empty list: see empty-view.h. */
#include "empty-view.h"

#include <vibeos.h>

#define IMAGE_SIZE      108     /* the picture's height; an icon is scaled up to it */

typedef struct
{
  EmptyAction callback;
  gpointer data;
} Action;

static void
on_clicked (GtkWidget *button, Action *action)
{
  action->callback (action->data);
}

GtkWidget *
empty_view_new (const char *icon_name, const char *message, const char *action, EmptyAction callback,
                gpointer data)
{
  GtkWidget *box = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *text = gtk_label_new (message);
  GtkWidget *space = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *image;

  gtk_widget_set_valign (box, GTK_ALIGN_CENTER);
  gtk_widget_add_css_class (box, "dialer-empty");
  if (icon_name[0] == '/')
    {
      /* a bitmap, fitted into a full-width box IMAGE_SIZE tall. The picture floats over a space of that height and
       * leaves the measuring to it: measured itself, it would ask for the height its aspect ratio gives at the
       * whole width (over twice IMAGE_SIZE for the speed-dial picture) */
      GtkWidget *picture = gtk_picture_new_for_resource (icon_name);
      GtkWidget *space = gtk_box_new (GTK_ORIENTATION_VERTICAL, 0);

      gtk_picture_set_content_fit (GTK_PICTURE (picture), GTK_CONTENT_FIT_CONTAIN);
      gtk_picture_set_can_shrink (GTK_PICTURE (picture), TRUE);
      gtk_widget_set_size_request (space, -1, IMAGE_SIZE);
      image = gtk_overlay_new ();
      gtk_overlay_set_child (GTK_OVERLAY (image), space);
      gtk_overlay_add_overlay (GTK_OVERLAY (image), picture);
    }
  else
    {
      /* a symbolic icon, tinted by dialer.css */
      image = gtk_image_new_from_icon_name (icon_name);
      gtk_image_set_pixel_size (GTK_IMAGE (image), IMAGE_SIZE);
      gtk_widget_add_css_class (image, "dialer-empty-image");
    }
  gtk_box_append (GTK_BOX (box), image);

  /* the message, wrapped and centred */
  gtk_label_set_wrap (GTK_LABEL (text), TRUE);
  gtk_label_set_justify (GTK_LABEL (text), GTK_JUSTIFY_CENTER);
  gtk_widget_add_css_class (text, "dialer-empty-text");
  vibeos_label_set_font_padding_sp (text, 16);
  gtk_box_append (GTK_BOX (box), text);

  if (action)
    {
      /* the action: every app's filled button (vibeos.css) */
      GtkWidget *button = gtk_button_new_with_label (action);
      Action *what = g_new (Action, 1);

      gtk_widget_add_css_class (button, "vibeos-filled-button");
      gtk_widget_set_halign (button, GTK_ALIGN_CENTER);
      gtk_widget_set_margin_top (button, 16);
      what->callback = callback;
      what->data = data;
      g_object_set_data_full (G_OBJECT (button), "empty-action", what, g_free);
      g_signal_connect (button, "clicked", G_CALLBACK (on_clicked), what);
      gtk_box_append (GTK_BOX (box), button);
    }
  gtk_widget_set_size_request (space, -1, 40);
  gtk_box_append (GTK_BOX (box), space);
  return box;
}
