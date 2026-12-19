/* What Info's window knows (info-env.h) */
#include "info-env.h"

#include <epoxy/gl.h>
#include <math.h>
#include <vibeos.h>

/* ---- OpenGL, the monitor, the versions ------------------------------------------------------------------------ */

static char *
gl_string (GLenum name)
{
  const GLubyte *s = glGetString (name);

  return s && *s ? g_strdup ((const char *) s) : NULL;
}

void
info_env_read_gl (InfoEnv *env, GdkDisplay *display)
{
  g_autoptr(GdkGLContext) context = NULL;
  g_autoptr(GError) error = NULL;

  g_clear_pointer (&env->gl_vendor, g_free);
  g_clear_pointer (&env->gl_renderer, g_free);
  g_clear_pointer (&env->gl_version, g_free);
  context = display ? gdk_display_create_gl_context (display, &error) : NULL;
  if (!context || !gdk_gl_context_realize (context, &error))
    {
      g_debug ("No OpenGL: %s", error ? error->message : "no display");
      return;
    }
  gdk_gl_context_make_current (context);
  env->gl_vendor = gl_string (GL_VENDOR);
  env->gl_renderer = gl_string (GL_RENDERER);
  env->gl_version = gl_string (GL_VERSION);
  env->gl_es = gdk_gl_context_get_use_es (context);
  gdk_gl_context_clear_current ();
}

void
info_env_read_monitor (InfoEnv *env, GtkWidget *window)
{
  GdkDisplay *display = gtk_widget_get_display (window);
  GtkNative *native = gtk_widget_get_native (window);
  GdkSurface *surface = native ? gtk_native_get_surface (native) : NULL;
  GdkMonitor *monitor = surface ? gdk_display_get_monitor_at_surface (display, surface) : NULL;
  GdkRectangle geometry;
  double scale;

  if (!monitor)
    {
      GListModel *monitors = gdk_display_get_monitors (display);
      g_autoptr(GdkMonitor) first = monitors ? g_list_model_get_item (monitors, 0) : NULL;

      if (!first)
        return;
      monitor = first;
      /* (the list keeps it) */
    }
  gdk_monitor_get_geometry (monitor, &geometry);
  scale = gdk_monitor_get_scale (monitor);
  env->scale = scale;
  env->px_width = (int) lround (geometry.width * scale);
  env->px_height = (int) lround (geometry.height * scale);
  env->width_mm = gdk_monitor_get_width_mm (monitor);
  env->height_mm = gdk_monitor_get_height_mm (monitor);
  env->refresh_mhz = gdk_monitor_get_refresh_rate (monitor);
}

void
info_env_read_versions (InfoEnv *env)
{
  g_free (env->gtk_version);
  env->gtk_version = g_strdup_printf ("%u.%u.%u", gtk_get_major_version (), gtk_get_minor_version (),
                                      gtk_get_micro_version ());
  g_free (env->vibeos_release);
  env->vibeos_release = g_strdup (vibeos_release ());
}
