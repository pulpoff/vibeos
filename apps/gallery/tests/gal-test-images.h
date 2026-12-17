/* Test images, made on the spot: JPEGs of one colour (or two halves) with the EXIF the tests need. */
#pragma once

#include <glib.h>

typedef struct {
  const char *taken;          /* DateTimeOriginal, "2026:12:09 14:05:00", or NULL */
  const char *offset;         /* OffsetTimeOriginal, "+01:00", or NULL */
  const char *date_time;      /* IFD0's DateTime, or NULL */
  const char *make, *model, *description;
  int         orientation;    /* 0: none */
  gboolean    gps;
  double      latitude, longitude, altitude;
  double      fnumber, exposure, focal;
  int         iso;
} GalTestExif;

/* a w×h JPEG at `path`: its left half `left`, its right half `right` (0xRRGGBB), with `exif` (or none) */
void gal_test_write_jpeg (const char *path, int width, int height, guint32 left, guint32 right,
                          const GalTestExif *exif);
/* a PNG, no EXIF */
void gal_test_write_png  (const char *path, int width, int height, guint32 colour);
/* sets a file's modification time */
void gal_test_set_mtime  (const char *path, gint64 mtime);
/* a new temporary directory (removed by gal_test_rmdir) */
char *gal_test_mkdtemp   (void);
void  gal_test_rmdir     (const char *dir);
