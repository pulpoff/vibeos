/* gal-exif: what a photo's EXIF data says, for its time and the details sheet, read with libexif (LGPL-2.1+).
 * libexif reads a JPEG's EXIF block only, not the whole picture. No GTK. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef struct {
  gboolean has_taken;
  gint64   taken;            /* DateTimeOriginal (or DateTime), Unix time */
  char    *taken_text;       /* as written: "2026:12:09 14:05:00" */
  char    *offset;           /* OffsetTimeOriginal: "+01:00", or NULL */
  char    *make, *model;     /* the camera */
  double   fnumber;          /* 0: none */
  double   exposure;         /* seconds; 0: none */
  int      iso;              /* 0: none */
  double   focal_length;     /* mm; 0: none */
  int      width, height;    /* PixelXDimension and PixelYDimension; 0: none */
  int      orientation;      /* 1-8; 0: none */
  gboolean has_location;
  double   latitude, longitude;   /* degrees, south and west negative */
  gboolean has_altitude;
  double   altitude;              /* metres */
  char    *description;      /* ImageDescription or UserComment */
  gboolean flash;            /* the flash fired */
} GalExif;

/* NULL when the file has no EXIF data libexif can read */
GalExif *gal_exif_read (const char *path);
void     gal_exif_free (GalExif *exif);
G_DEFINE_AUTOPTR_CLEANUP_FUNC (GalExif, gal_exif_free)

/* only the time the photo was taken, for the scan; FALSE when the EXIF data does not say */
gboolean gal_exif_read_taken (const char *path, gint64 *taken);

/* "2026:12:09 14:05:00" and an offset ("+01:00", or NULL for the local time zone) as Unix time; FALSE if not a time */
gboolean gal_exif_parse_time (const char *text, const char *offset, gint64 *time);

/* the parts of the camera row: "ƒ/1.8", "1/120 s" (or "2.5 s"), "ISO 100", "4.3 mm"; newly allocated */
char    *gal_exif_format_fnumber  (double fnumber);
char    *gal_exif_format_exposure (double seconds);
char    *gal_exif_format_focal    (double mm);
/* "52.52000° N, 13.40500° E" */
char    *gal_exif_format_location (double latitude, double longitude);

G_END_DECLS
