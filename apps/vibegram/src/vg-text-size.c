/* vg-text-size: Telegram's message text size and corners (vg-text-size.h). */
#include "vg-text-size.h"

#include <math.h>

double
vg_text_size_scale (int size)
{
  return CLAMP (size, VG_TEXT_SIZE_MIN, VG_TEXT_SIZE_MAX) / (double) VG_TEXT_SIZE_DEFAULT;
}

int
vg_text_size_from_scale (double scale)
{
  double size = round (scale * VG_TEXT_SIZE_DEFAULT);

  if (!isfinite (size))
    return VG_TEXT_SIZE_DEFAULT;
  return (int) CLAMP (size, VG_TEXT_SIZE_MIN, VG_TEXT_SIZE_MAX);
}

double
vg_text_size_px (double px, double scale)
{
  return px * CLAMP (scale, vg_text_size_scale (VG_TEXT_SIZE_MIN), vg_text_size_scale (VG_TEXT_SIZE_MAX));
}

double
vg_text_size_smaller (double size)
{
  return (2 * size + 10) / 3;
}

double
vg_text_size_action (double size)
{
  return MAX (16, size) - 2;
}
