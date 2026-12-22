/* VgAvatar: a chat's round picture (vg-avatar.h). */
#include "vg-avatar.h"

#include "vg-app.h"
#include "vg-draw.h"
#include "vg-format.h"

struct _VgAvatar {
  GtkWidget      parent;
  int            size;
  VgChat        *chat;
  int            file;
  GdkTexture    *texture;
  VgMediaHandle *handle;
  PangoLayout   *initials;
};

G_DEFINE_FINAL_TYPE (VgAvatar, vg_avatar, GTK_TYPE_WIDGET)

static void
on_texture (GdkTexture *texture, gpointer data)
{
  VgAvatar *self = data;

  self->handle = NULL;
  g_set_object (&self->texture, texture);
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

void
vg_avatar_set_chat (VgAvatar *self, VgChat *chat)
{
  g_autofree char *initials = NULL;

  g_set_object (&self->chat, chat);
  if (!self->initials)
    self->initials = vg_draw_layout (GTK_WIDGET (self), self->size * 0.36, 500);
  initials = vg_format_initials (chat ? chat->title : "");
  pango_layout_set_text (self->initials, initials, -1);
  if (!chat || chat->photo.id != self->file)
    {
      GdkTexture *texture;

      vg_media_cancel (&self->handle);
      g_clear_object (&self->texture);
      self->file = chat ? chat->photo.id : 0;
      if (self->file)
        {
          texture = vg_media_get (vg_app ()->media, &chat->photo, 0, VG_MEDIA_AVATAR, on_texture, self,
                                  &self->handle);
          if (texture)
            self->texture = g_object_ref (texture);
        }
    }
  gtk_widget_queue_draw (GTK_WIDGET (self));
}

static void
vg_avatar_snapshot (GtkWidget *widget, GtkSnapshot *snapshot)
{
  VgAvatar *self = VG_AVATAR (widget);

  if (!self->chat)
    return;
  vg_draw_avatar (snapshot, 0, 0, self->size, self->texture,
                  self->texture ? NULL : vg_media_mini (vg_app ()->media, self->chat->photo_mini), self->initials,
                  self->chat->id);
}

static void
vg_avatar_measure (GtkWidget *widget, GtkOrientation orientation, int for_size, int *minimum, int *natural,
                   int *minimum_baseline, int *natural_baseline)
{
  *minimum = *natural = VG_AVATAR (widget)->size;
}

static void
vg_avatar_dispose (GObject *object)
{
  VgAvatar *self = VG_AVATAR (object);

  vg_media_cancel (&self->handle);
  g_clear_object (&self->texture);
  g_clear_object (&self->chat);
  g_clear_object (&self->initials);
  G_OBJECT_CLASS (vg_avatar_parent_class)->dispose (object);
}

static void
vg_avatar_class_init (VgAvatarClass *klass)
{
  G_OBJECT_CLASS (klass)->dispose = vg_avatar_dispose;
  GTK_WIDGET_CLASS (klass)->snapshot = vg_avatar_snapshot;
  GTK_WIDGET_CLASS (klass)->measure = vg_avatar_measure;
}

static void
vg_avatar_init (VgAvatar *self)
{
}

GtkWidget *
vg_avatar_new (int size)
{
  VgAvatar *self = g_object_new (VG_TYPE_AVATAR, NULL);

  self->size = size;
  return GTK_WIDGET (self);
}
