/* The details (gal-details.h). */
#include "gal-details.h"
#include "gal-dates.h"
#include "gal-exif.h"

#include <glib/gi18n.h>
#include <vibeos.h>

typedef struct {
  const char *icon;
  char       *title, *summary;
} Line;

static void
add (GArray *lines, const char *icon, char *title, char *summary)
{
  Line line = { icon, title, summary };

  g_array_append_val (lines, line);
}

static void
line_clear (Line *line)
{
  g_free (line->title);
  g_free (line->summary);
}

/* "JPEG", "MP4": the kind of file, as people say it */
static char *
kind_of (const char *path)
{
  const char *dot = strrchr (path, '.');

  return dot && dot[1] ? g_ascii_strup (dot + 1, -1) : g_strdup ("");
}

static void
join (GString *s, const char *part)
{
  if (!part || !*part)
    return;
  if (s->len)
    g_string_append (s, " • ");
  g_string_append (s, part);
}

static GArray *
collect (GalMedia *media)
{
  GArray *lines = g_array_new (FALSE, FALSE, sizeof (Line));
  g_autoptr(GalExif) exif = media->video ? NULL : gal_exif_read (media->path);
  g_autofree char *base = g_path_get_basename (media->path);
  g_autofree char *kind = kind_of (media->path);
  g_autofree char *size = gal_format_size (media->size);
  g_autoptr(GString) file = g_string_new (NULL);
  int w = 0, h = 0;

  g_array_set_clear_func (lines, (GDestroyNotify) line_clear);
  /* when: the day in full, and the time (with the camera's offset from UTC, when it wrote one) */
  {
    char *date = gal_format_long_date (media->taken);
    char *time = gal_format_time (media->taken);

    if (exif && exif->offset)
      {
        char *with = g_strdup_printf ("%s (UTC%s)", time, exif->offset);

        g_free (time);
        time = with;
      }
    add (lines, "gal-time-symbolic", date, time);
  }
  /* the file: its name; its kind, its size in pixels and in bytes */
  if (!media->video && gdk_pixbuf_get_file_info (media->path, &w, &h))
    {
      g_autofree char *pixels = NULL;

      /* upright, as it is shown */
      if (exif && exif->orientation >= 5)
        {
          int t = w;

          w = h;
          h = t;
        }
      /* TRANSLATORS: a picture's size in pixels, "4000 × 3000" */
      pixels = g_strdup_printf (_("%d × %d"), w, h);
      join (file, kind);
      join (file, pixels);
    }
  else
    join (file, kind);
  join (file, size);
  add (lines, media->video ? "gal-video-symbolic" : "gal-image-symbolic", g_strdup (base),
       g_string_free (g_steal_pointer (&file), FALSE));
  /* the folder */
  {
    g_autofree char *home = NULL;
    const char *dir = media->dir;
    char *shown;

    /* in the home folder: from there, "~/Pictures/Camera" as Files would name it */
    home = g_strdup (g_get_home_dir ());
    if (g_str_has_prefix (dir, home) && (dir[strlen (home)] == '/' || !dir[strlen (home)]))
      shown = g_strconcat ("~", dir + strlen (home), NULL);
    else
      shown = g_strdup (dir);
    add (lines, "gal-albums-symbolic", shown, NULL);
  }
  if (exif)
    {
      g_autoptr(GString) camera = g_string_new (NULL);
      g_autoptr(GString) settings = g_string_new (NULL);

      /* the camera: its maker and model ("Samsung SM-G970F"; a model that starts with its maker's name, once) */
      if (exif->model && exif->make && !g_str_has_prefix (exif->model, exif->make))
        g_string_printf (camera, "%s %s", exif->make, exif->model);
      else if (exif->model || exif->make)
        g_string_assign (camera, exif->model ? exif->model : exif->make);
      if (exif->fnumber > 0)
        {
          g_autofree char *t = gal_exif_format_fnumber (exif->fnumber);
          join (settings, t);
        }
      if (exif->exposure > 0)
        {
          g_autofree char *t = gal_exif_format_exposure (exif->exposure);
          join (settings, t);
        }
      if (exif->focal_length > 0)
        {
          g_autofree char *t = gal_exif_format_focal (exif->focal_length);
          join (settings, t);
        }
      if (exif->iso > 0)
        {
          g_autofree char *t = g_strdup_printf ("ISO %d", exif->iso);
          join (settings, t);
        }
      if (exif->flash)
        join (settings, _("Flash"));
      if (camera->len || settings->len)
        add (lines, "gal-camera-symbolic", g_strdup (camera->len ? camera->str : _("Camera")),
             settings->len ? g_strdup (settings->str) : NULL);
      if (exif->has_location)
        {
          char *where = gal_exif_format_location (exif->latitude, exif->longitude);
          /* TRANSLATORS: the height a photo was taken at, "34 m" */
          char *altitude = exif->has_altitude ? g_strdup_printf (_("%.0f m above sea level"), exif->altitude) : NULL;

          add (lines, "gal-location-symbolic", where, altitude);
        }
      if (exif->description)
        add (lines, "gal-info-symbolic", g_strdup (exif->description), NULL);
    }
  return lines;
}

char **
gal_details_lines (GalMedia *media)
{
  g_autoptr(GArray) lines = collect (media);
  GStrvBuilder *b = g_strv_builder_new ();
  char **out;

  for (guint i = 0; i < lines->len; i++)
    {
      Line *line = &g_array_index (lines, Line, i);

      g_strv_builder_add (b, line->title);
      g_strv_builder_add (b, line->summary ? line->summary : "");
    }
  out = g_strv_builder_end (b);
  g_strv_builder_unref (b);
  return out;
}

GtkWidget *
gal_details_present (GtkWidget *parent, GalMedia *media)
{
  g_autoptr(GArray) lines = collect (media);
  GtkWidget *sheet = vibeos_sheet_new (_("Details"));
  GtkWidget *list = vibeos_card_list_new ();

  for (guint i = 0; i < lines->len; i++)
    {
      Line *line = &g_array_index (lines, Line, i);
      GtkWidget *row = vibeos_list_row_new (line->title, line->summary);

      vibeos_list_row_set_icon (VIBEOS_LIST_ROW (row), line->icon);
      vibeos_card_list_append (VIBEOS_CARD_LIST (list), row);
    }
  vibeos_card_list_set_margins (VIBEOS_CARD_LIST (list), 8, 24);
  vibeos_sheet_set_content (VIBEOS_SHEET (sheet), list);
  vibeos_sheet_present (VIBEOS_SHEET (sheet), parent);
  return sheet;
}
