/* gal-exif (gal-exif.h). */
#include "gal-exif.h"

#include <libexif/exif-data.h>
#include <libexif/exif-loader.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

/* the file's EXIF block, as written (no entries added or "fixed" to the specification: a reader only) */
static ExifData *
load (const char *path)
{
  ExifLoader *loader = exif_loader_new ();
  const unsigned char *buf = NULL;
  unsigned int size = 0;
  ExifData *data = NULL;

  if (!loader)
    return NULL;
  exif_loader_write_file (loader, path);
  exif_loader_get_buf (loader, &buf, &size);
  if (buf && size)
    {
      data = exif_data_new ();
      exif_data_unset_option (data, EXIF_DATA_OPTION_FOLLOW_SPECIFICATION);
      exif_data_load_data (data, buf, size);
      if (!data->ifd[EXIF_IFD_0]->count && !data->ifd[EXIF_IFD_EXIF]->count)
        g_clear_pointer (&data, exif_data_unref);
    }
  exif_loader_unref (loader);
  return data;
}

static ExifEntry *
entry (ExifData *data, ExifIfd ifd, ExifTag tag)
{
  return exif_content_get_entry (data->ifd[ifd], tag);
}

/* an ASCII entry's text, trimmed; NULL when empty */
static char *
ascii (ExifEntry *e)
{
  g_autofree char *text = NULL;

  if (!e || e->format != EXIF_FORMAT_ASCII || !e->size || !e->data)
    return NULL;
  text = g_strndup ((const char *) e->data, e->size);
  g_strstrip (text);
  if (!*text || !g_utf8_validate (text, -1, NULL))
    return NULL;
  return g_steal_pointer (&text);
}

/* the n-th number of a rational, short or long entry; NAN when there is none */
static double
number (ExifData *data, ExifEntry *e, guint n)
{
  ExifByteOrder order = exif_data_get_byte_order (data);
  guint size;

  if (!e || n >= e->components)
    return NAN;
  size = exif_format_get_size (e->format);
  if (!size || (n + 1) * size > e->size)
    return NAN;
  switch (e->format)
    {
    case EXIF_FORMAT_RATIONAL:
      {
        ExifRational r = exif_get_rational (e->data + n * size, order);
        return r.denominator ? (double) r.numerator / r.denominator : NAN;
      }
    case EXIF_FORMAT_SRATIONAL:
      {
        ExifSRational r = exif_get_srational (e->data + n * size, order);
        return r.denominator ? (double) r.numerator / r.denominator : NAN;
      }
    case EXIF_FORMAT_SHORT:
      return exif_get_short (e->data + n * size, order);
    case EXIF_FORMAT_SSHORT:
      return exif_get_sshort (e->data + n * size, order);
    case EXIF_FORMAT_LONG:
      return exif_get_long (e->data + n * size, order);
    case EXIF_FORMAT_SLONG:
      return exif_get_slong (e->data + n * size, order);
    case EXIF_FORMAT_BYTE:
      return e->data[n];
    default:
      return NAN;
    }
}

static double
positive (double value)
{
  return isfinite (value) && value > 0 ? value : 0;
}

gboolean
gal_exif_parse_time (const char *text, const char *offset, gint64 *time)
{
  int y, mo, d, h, mi, s;
  g_autoptr(GTimeZone) zone = NULL;
  g_autoptr(GDateTime) dt = NULL;

  if (!text || sscanf (text, "%4d:%2d:%2d %2d:%2d:%2d", &y, &mo, &d, &h, &mi, &s) != 6)
    return FALSE;
  /* cameras with no clock set write zeros, or 1970 */
  if (y < 1980 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60)
    return FALSE;
  if (offset && (offset[0] == '+' || offset[0] == '-') && strlen (offset) >= 6)
    zone = g_time_zone_new_identifier (offset);
  if (!zone)
    zone = g_time_zone_new_local ();
  dt = g_date_time_new (zone, y, mo, d, h, mi, s);
  if (!dt)
    return FALSE;
  *time = g_date_time_to_unix (dt);
  return TRUE;
}

static gboolean
taken_of (ExifData *data, gint64 *time, char **text_out, char **offset_out)
{
  g_autofree char *text = ascii (entry (data, EXIF_IFD_EXIF, EXIF_TAG_DATE_TIME_ORIGINAL));
  g_autofree char *offset = NULL;

  if (text)
    offset = ascii (entry (data, EXIF_IFD_EXIF, EXIF_TAG_OFFSET_TIME_ORIGINAL));
  else if ((text = ascii (entry (data, EXIF_IFD_EXIF, EXIF_TAG_DATE_TIME_DIGITIZED))))
    offset = ascii (entry (data, EXIF_IFD_EXIF, EXIF_TAG_OFFSET_TIME_DIGITIZED));
  else if ((text = ascii (entry (data, EXIF_IFD_0, EXIF_TAG_DATE_TIME))))
    offset = ascii (entry (data, EXIF_IFD_EXIF, EXIF_TAG_OFFSET_TIME));
  if (!gal_exif_parse_time (text, offset, time))
    return FALSE;
  if (text_out)
    *text_out = g_steal_pointer (&text);
  if (offset_out)
    *offset_out = g_steal_pointer (&offset);
  return TRUE;
}

gboolean
gal_exif_read_taken (const char *path, gint64 *taken)
{
  ExifData *data = load (path);
  gboolean found;

  if (!data)
    return FALSE;
  found = taken_of (data, taken, NULL, NULL);
  exif_data_unref (data);
  return found;
}

/* degrees from GPS's degrees, minutes and seconds and its N/S or E/W */
static gboolean
coordinate (ExifData *data, ExifTag tag, ExifTag ref_tag, char negative, double *out)
{
  ExifEntry *e = entry (data, EXIF_IFD_GPS, tag);
  g_autofree char *ref = ascii (entry (data, EXIF_IFD_GPS, ref_tag));
  double d = number (data, e, 0), m = number (data, e, 1), s = number (data, e, 2);

  if (!isfinite (d))
    return FALSE;
  *out = d + (isfinite (m) ? m / 60 : 0) + (isfinite (s) ? s / 3600 : 0);
  if (ref && g_ascii_toupper (ref[0]) == negative)
    *out = -*out;
  return TRUE;
}

/* a UserComment: its 8-byte character code, then the text */
static char *
user_comment (ExifEntry *e)
{
  g_autofree char *text = NULL;

  if (!e || e->size <= 8 || !e->data)
    return NULL;
  if (memcmp (e->data, "ASCII\0\0\0", 8) && memcmp (e->data, "\0\0\0\0\0\0\0\0", 8))
    return NULL;
  text = g_strndup ((const char *) e->data + 8, e->size - 8);
  g_strstrip (text);
  if (!*text || !g_utf8_validate (text, -1, NULL))
    return NULL;
  return g_steal_pointer (&text);
}

GalExif *
gal_exif_read (const char *path)
{
  ExifData *data = load (path);
  GalExif *exif;
  double v;

  if (!data)
    return NULL;
  exif = g_new0 (GalExif, 1);
  exif->has_taken = taken_of (data, &exif->taken, &exif->taken_text, &exif->offset);
  exif->make = ascii (entry (data, EXIF_IFD_0, EXIF_TAG_MAKE));
  exif->model = ascii (entry (data, EXIF_IFD_0, EXIF_TAG_MODEL));
  exif->fnumber = positive (number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_FNUMBER), 0));
  exif->exposure = positive (number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_EXPOSURE_TIME), 0));
  exif->iso = (int) positive (number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_ISO_SPEED_RATINGS), 0));
  exif->focal_length = positive (number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_FOCAL_LENGTH), 0));
  exif->width = (int) positive (number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_PIXEL_X_DIMENSION), 0));
  exif->height = (int) positive (number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_PIXEL_Y_DIMENSION), 0));
  v = number (data, entry (data, EXIF_IFD_0, EXIF_TAG_ORIENTATION), 0);
  exif->orientation = isfinite (v) && v >= 1 && v <= 8 ? (int) v : 0;
  v = number (data, entry (data, EXIF_IFD_EXIF, EXIF_TAG_FLASH), 0);
  exif->flash = isfinite (v) && ((int) v & 1);
  exif->has_location = coordinate (data, EXIF_TAG_GPS_LATITUDE, EXIF_TAG_GPS_LATITUDE_REF, 'S', &exif->latitude)
                       && coordinate (data, EXIF_TAG_GPS_LONGITUDE, EXIF_TAG_GPS_LONGITUDE_REF, 'W',
                                      &exif->longitude);
  v = number (data, entry (data, EXIF_IFD_GPS, EXIF_TAG_GPS_ALTITUDE), 0);
  if (exif->has_location && isfinite (v))
    {
      double below = number (data, entry (data, EXIF_IFD_GPS, EXIF_TAG_GPS_ALTITUDE_REF), 0);

      exif->has_altitude = TRUE;
      exif->altitude = isfinite (below) && below == 1 ? -v : v;
    }
  exif->description = ascii (entry (data, EXIF_IFD_0, EXIF_TAG_IMAGE_DESCRIPTION));
  if (!exif->description)
    exif->description = user_comment (entry (data, EXIF_IFD_EXIF, EXIF_TAG_USER_COMMENT));
  exif_data_unref (data);
  return exif;
}

void
gal_exif_free (GalExif *exif)
{
  if (!exif)
    return;
  g_free (exif->taken_text);
  g_free (exif->offset);
  g_free (exif->make);
  g_free (exif->model);
  g_free (exif->description);
  g_free (exif);
}

char *
gal_exif_format_fnumber (double fnumber)
{
  /* "ƒ/1.8", "ƒ/11" */
  return fabs (fnumber - round (fnumber)) < 0.05 ? g_strdup_printf ("ƒ/%.0f", fnumber)
                                                : g_strdup_printf ("ƒ/%.1f", fnumber);
}

char *
gal_exif_format_exposure (double seconds)
{
  /* "1/120 s" under half a second, "0.5 s", "2 s", "2.5 s" */
  if (seconds < 0.4)
    return g_strdup_printf ("1/%.0f s", 1 / seconds);
  if (fabs (seconds - round (seconds)) < 0.05)
    return g_strdup_printf ("%.0f s", seconds);
  return g_strdup_printf ("%.1f s", seconds);
}

char *
gal_exif_format_focal (double mm)
{
  return fabs (mm - round (mm)) < 0.05 ? g_strdup_printf ("%.0f mm", mm) : g_strdup_printf ("%.1f mm", mm);
}

char *
gal_exif_format_location (double latitude, double longitude)
{
  char lat[G_ASCII_DTOSTR_BUF_SIZE], lon[G_ASCII_DTOSTR_BUF_SIZE];

  g_ascii_formatd (lat, sizeof lat, "%.5f", fabs (latitude));
  g_ascii_formatd (lon, sizeof lon, "%.5f", fabs (longitude));
  /* the compass letters are the same in every language VibeOS has (ISO 6709's) */
  return g_strdup_printf ("%s° %s, %s° %s", lat, latitude < 0 ? "S" : "N", lon, longitude < 0 ? "W" : "E");
}
