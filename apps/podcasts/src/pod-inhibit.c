/* pod-inhibit: see pod-inhibit.h */
#include "pod-inhibit.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <unistd.h>

struct _PodInhibit {
  char    *why;
  gboolean wanted, pending;
  int      fd;
};

PodInhibit *
pod_inhibit_new (const char *why)
{
  PodInhibit *self = g_new0 (PodInhibit, 1);

  self->why = g_strdup (why);
  self->fd = -1;
  return self;
}

static void ask (PodInhibit *self);

static void
on_inhibited (GObject *source, GAsyncResult *result, gpointer data)
{
  PodInhibit *self = data;
  g_autoptr (GUnixFDList) fds = NULL;
  g_autoptr (GError) error = NULL;
  g_autoptr (GVariant) reply = g_dbus_connection_call_with_unix_fd_list_finish (G_DBUS_CONNECTION (source), &fds,
                                                                                 result, &error);
  int fd = -1;

  self->pending = FALSE;
  if (!reply)
    {
      g_debug ("no sleep inhibitor (%s): %s", self->why, error->message);
      return;
    }
  if (fds)
    {
      gint32 index;

      g_variant_get (reply, "(h)", &index);
      fd = g_unix_fd_list_get (fds, index, NULL);
    }
  if (fd < 0)
    return;
  /* no longer wanted while it was asked for: let go at once */
  if (self->wanted && self->fd < 0)
    self->fd = fd;
  else
    close (fd);
}

static void
ask (PodInhibit *self)
{
  GBusType type = g_strcmp0 (g_getenv ("POD_LOGIND_BUS"), "session") ? G_BUS_TYPE_SYSTEM : G_BUS_TYPE_SESSION;
  g_autoptr (GDBusConnection) bus = NULL;

  if (self->fd >= 0 || self->pending || g_getenv ("POD_NO_INHIBIT"))
    return;
  bus = g_bus_get_sync (type, NULL, NULL);
  if (!bus)
    return;
  self->pending = TRUE;
  g_dbus_connection_call_with_unix_fd_list (bus, "org.freedesktop.login1", "/org/freedesktop/login1",
                                            "org.freedesktop.login1.Manager", "Inhibit",
                                            g_variant_new ("(ssss)", "sleep", "Podcasts", self->why, "block"),
                                            G_VARIANT_TYPE ("(h)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL,
                                            on_inhibited, self);
}

void
pod_inhibit_set (PodInhibit *self, gboolean wanted)
{
  self->wanted = wanted;
  if (!wanted && self->fd >= 0)
    {
      close (self->fd);
      self->fd = -1;
    }
  if (wanted)
    ask (self);
}

gboolean
pod_inhibit_wanted (PodInhibit *self)
{
  return self->wanted;
}

gboolean
pod_inhibit_held (PodInhibit *self)
{
  return self->fd >= 0;
}
